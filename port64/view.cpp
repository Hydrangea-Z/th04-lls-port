#include "pc98_palette.hpp"
#include "extra_dialog.hpp"
#include "super_wave.hpp"
#include "view.hpp"
#include "application_state.hpp"
#include "maine_ending.hpp"
#include "maine_score_route.hpp"
#include "maine_extra_route.hpp"
#include "cdg_image.hpp"
#include "menu_state.hpp"
#include "selection_state.hpp"
#include "main_state.hpp"
#include "stage4.hpp"
#include "stage5.hpp"
#include "sprite_sheet.hpp"
#include "stage_background.hpp"
#include "host_score.hpp"
#include "configuration.hpp"
#include "op_score.hpp"
#include "gameover_render.hpp"
#include "audio_device.hpp"
#include "host_window.hpp"
#include "host_joystick.hpp"
#include "route_advice.hpp"
#include "demo_pool_wire.hpp"
#include "native_replay.hpp"
#include "practice_menu.hpp"

#include <algorithm>
#include <cstddef>
#include <cmath>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <memory>
#include <sstream>
#include <iomanip>
#include <random>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <cstring>
#include <fcntl.h>
#include <io.h>
#include "win32_frame_timer.hpp"
#else
#include <SDL.h>
#endif

namespace {
namespace pause=th04::portable::pause;
namespace native_replay=th04::portable::native_replay;
namespace practice=th04::portable::practice;
namespace pc98_input=th04::portable::pc98_input;
namespace bomb=th04::portable::bomb;
namespace playfield=th04::portable::playfield;

namespace menu = th04::portable::menu;
namespace application = th04::portable::application;
namespace demo = th04::portable::demo;
namespace selection = th04::portable::selection;
namespace gameplay = th04::portable::gameplay;
namespace sprite = th04::portable::sprite;
namespace player = th04::portable::player;
namespace sound = th04::portable::sound;
namespace audio = th04::portable::audio;
namespace host_window = th04::portable::host_window;
namespace host_joystick = th04::portable::host_joystick;
namespace stage = th04::portable::stage;
namespace shot = th04::portable::shot;
namespace bullet = th04::portable::bullet;
namespace item = th04::portable::item;
namespace motion = th04::portable::motion;
namespace spark = th04::portable::spark;
namespace gather = th04::portable::gather;
namespace orange = th04::portable::orange;
namespace circle = th04::portable::circle;
namespace dialog = th04::portable::dialog;
namespace cutscene = th04::portable::cutscene;
namespace maine = th04::portable::maine;
namespace verdict = th04::portable::verdict;
namespace registration = th04::portable::registration;
namespace score_file = th04::portable::score_file;
namespace op_score = th04::portable::op_score;
namespace op_ranking = th04::portable::op_ranking;
namespace op_music = th04::portable::op_music;
namespace gameover = th04::portable::gameover;
namespace transition = th04::portable::transition;

using Clock = std::chrono::steady_clock;
// PC-98 640x400 cadence. Advance simulation independently of host redraw or
// key-repeat delivery. At most four overdue ticks are run before resync.
constexpr auto frame_period = std::chrono::nanoseconds(host_window::period_ns);
constexpr unsigned fps_hundredths(unsigned frames,std::uint64_t elapsed_ns) {
    return unsigned((std::uint64_t(frames)*100'000'000'000ull+elapsed_ns/2)/elapsed_ns);
}
std::string format_hundredths(unsigned value) {
    return std::to_string(value/100)+"."+(value%100<10 ? "0" : "")+std::to_string(value%100);
}

constexpr unsigned choice_count = unsigned(menu::MainChoice::count);
constexpr unsigned option_count = unsigned(menu::OptionChoice::count);
constexpr int label_width = 96;
constexpr int label_height = 16;
constexpr int cursor_width = 32;
constexpr int menu_top = 216;
constexpr int command_height = 20;
constexpr int option_height = 16;
constexpr int command_left = (640 - label_width) / 2;
constexpr int cursor_left = command_left - cursor_width / 2;
constexpr int cursor_right = command_left + label_width - cursor_width / 2;
constexpr int option_left = (640 - label_width * 2) / 2;
constexpr int option_value_left = option_left + label_width;
constexpr int option_cursor_right = option_value_left + label_width - cursor_width;
constexpr unsigned color_inactive = 1;
constexpr unsigned color_active = 8;
constexpr unsigned color_locked = 12;
constexpr int portrait_width = 256;
constexpr int portrait_height = 244;
constexpr int portrait_top = 52;
constexpr int reimu_left = 48;
constexpr int marisa_left = 336;
constexpr int raised = 8;

void require_view(bool condition, const char* reason) {
    if (!condition) {
        throw std::runtime_error(reason);
    }
}

void put16(Bytes& bytes, size_t offset, uint16_t value) {
    bytes[offset] = uint8_t(value);
    bytes[offset + 1] = uint8_t(value >> 8);
}

void put32(Bytes& bytes, size_t offset, uint32_t value) {
    put16(bytes, offset, uint16_t(value));
    put16(bytes, offset + 2, uint16_t(value >> 16));
}

struct Frame {
    unsigned width{};
    unsigned height{};
    std::vector<uint32_t> pixels;
    // Kept for partial-plane sprite writes; RGB cannot recover duplicate colors.
    Bytes indices;
    std::optional<std::array<std::uint8_t,48>> graphics_palette;
    std::array<std::uint32_t,16> colors{};
    bool colors_ready=false;
    // Temporary RGB-only presentation override for a single grazed bullet.
    bool tint_grazed_bullet=false;
    Frame()=default;
    Frame(unsigned w,unsigned h,std::vector<uint32_t> p):width(w),height(h),pixels(std::move(p)) {}
};


uint32_t palette_color(const PiImage& image, unsigned index) {
    require_view(index < 16, "palette index outside image");
    const auto component = [&](unsigned channel) {
        return uint32_t(th04::portable::pc98_palette::analog_rgb8(image.palette[index * 3 + channel] >> 4));
    };
    return 0xff000000u | (component(0) << 16) | (component(1) << 8) |
        component(2);
}

std::array<std::uint32_t,16> palette_colors(const PiImage& image) {
    std::array<std::uint32_t,16> colors{};
    for(unsigned i=0;i<colors.size();++i)colors[i]=palette_color(image,i);
    return colors;
}

std::array<std::uint8_t,48> mpn_palette(const Bytes& bytes) {
    require_view(bytes.size()>=54 && bytes[0]=='M' && bytes[1]=='P' &&
                 bytes[2]=='T' && bytes[3]=='N',"invalid MPN palette header");
    std::array<std::uint8_t,48> palette{};
    // MPN has a six-byte header followed by the final stage palette in RGB.
    // Its load follows stage setup's temporary BFNT palette installation.
    std::copy_n(bytes.begin()+6,palette.size(),palette.begin());
    return palette;
}

Frame background_frame(const PiImage& image) {
    require_view(
        image.width && image.height && image.width % 2 == 0 &&
            image.pixels.size() == size_t(image.width) * image.height / 2,
        "invalid decoded PI image"
    );
    Frame frame{image.width, image.height,
                std::vector<uint32_t>(size_t(image.width) * image.height)};
    frame.indices.resize(frame.pixels.size());
    const auto colors=palette_colors(image);
    for(size_t at=0;at<image.pixels.size();++at) {
        const auto packed=image.pixels[at];
        frame.indices[at*2]=packed>>4;
        frame.indices[at*2+1]=packed&15;
        frame.pixels[at*2]=colors[packed>>4];
        frame.pixels[at*2+1]=colors[packed&15];
    }
    return frame;
}

constexpr std::uint32_t grazed_bullet_color=0xffffc45c;
std::uint32_t bullet_ink(std::uint32_t rgb) {
    // Recolor the sprite mask without changing its original palette index or silhouette.
    const auto peak=std::max({(rgb>>16)&255u,(rgb>>8)&255u,rgb&255u});
    return peak>=128 ? grazed_bullet_color : 0xffbe762c;
}

void put_indexed_pixel(
    Frame& frame, const PiImage& palette, int left, int top,
    unsigned x, unsigned y, unsigned color
) {
    const int screen_x = left + int(x);
    const int screen_y = top + int(y);
    if (
        screen_x >= 0 && screen_y >= 0 &&
        screen_x < int(frame.width) && screen_y < int(frame.height)
    ) {
        const auto at=size_t(screen_y)*frame.width+screen_x;
        require_view(color<16,"palette index outside image");
        const auto rgb=frame.colors_ready ? frame.colors[color] : palette_color(palette,color);
        frame.pixels[at]=frame.tint_grazed_bullet ? bullet_ink(rgb) : rgb;
        if(!frame.indices.empty()) frame.indices[at]=static_cast<std::uint8_t>(color);
    }
}

void put_monochrome(
    Frame& frame, const PiImage& palette, const CdgSheet& sheet,
    unsigned image, int left, int top, unsigned color
) {
    require_view(sheet.layout == CdgSheet::alpha_only, "CD2 is not a mask sheet");
    for (unsigned y = 0; y < sheet.height; ++y) {
        for (unsigned x = 0; x < sheet.width; ++x) {
            if (sheet.bit(image, 0, x, y)) {
                put_indexed_pixel(frame, palette, left, top, x, y, color);
            }
        }
    }
}

void put_combined(
    Frame& frame, const PiImage& palette, const CdgSheet& sheet,
    unsigned image, int left, int top
) {
    require_view(
        sheet.layout == CdgSheet::alpha_and_colors,
        "CD2 is not an alpha/color sheet"
    );
    for (unsigned y = 0; y < sheet.height; ++y) {
        for (unsigned x = 0; x < sheet.width; ++x) {
            if (!sheet.bit(image, 0, x, y)) {
                continue;
            }
            unsigned color = 0;
            for (unsigned plane = 0; plane < 4; ++plane) {
                if (sheet.bit(image, plane + 1, x, y)) {
                    color |= (1u << plane);
                }
            }
            put_indexed_pixel(frame, palette, left, top, x, y, color);
        }
    }
}

void put_opaque(
    Frame& frame, const PiImage& palette, const CdgSheet& sheet,
    unsigned image, int left, int top
) {
    const auto* decoded=sheet.opaque_pixels(image);
    const int x0=int(std::max<std::int64_t>(0,-std::int64_t(left)));
    const int y0=int(std::max<std::int64_t>(0,-std::int64_t(top)));
    const int x1=int(std::min<std::int64_t>(sheet.width,std::int64_t(frame.width)-left));
    const int y1=int(std::min<std::int64_t>(sheet.height,std::int64_t(frame.height)-top));
    if(x0>=x1 || y0>=y1)return;
    const auto colors=frame.colors_ready ? frame.colors : palette_colors(palette);
    for(int y=y0;y<y1;++y) {
        const auto* source=decoded+size_t(y)*sheet.width+x0;
        const auto at=size_t(top+y)*frame.width+unsigned(left+x0);
        if(!frame.indices.empty())std::copy_n(source,x1-x0,frame.indices.data()+at);
        for(int x=0;x<x1-x0;++x)frame.pixels[at+x]=colors[source[x]];
    }
}

void fill_rect(
    Frame& frame, const PiImage& palette, int left, int top,
    int width, int height, unsigned color
) {
    if(width<=0 || height<=0)return;
    const auto x0=std::max<std::int64_t>(0,left), y0=std::max<std::int64_t>(0,top);
    const auto x1=std::min<std::int64_t>(frame.width,std::int64_t(left)+width);
    const auto y1=std::min<std::int64_t>(frame.height,std::int64_t(top)+height);
    if(x0>=x1 || y0>=y1)return;
    require_view(color<16,"palette index outside image");
    const auto rgb=frame.colors_ready ? frame.colors[color] : palette_color(palette,color);
    for(auto y=y0;y<y1;++y) {
        const auto at=size_t(y)*frame.width+size_t(x0);
        std::fill_n(frame.pixels.begin()+at,x1-x0,rgb);
        if(!frame.indices.empty())std::fill_n(frame.indices.begin()+at,x1-x0,std::uint8_t(color));
    }
}

std::array<std::uint8_t, 7> glyph(char ch) {
    if(ch>='a' && ch<='z') ch=char(ch-'a'+'A');
    switch (ch) {
    case 'G': return {14,17,16,23,17,17,14};
    case 'K': return {17,18,20,24,20,18,17};
    case 'J': return {7,2,2,2,18,18,12};
    case 'Q': return {14,17,17,17,21,18,13};
    case 'V': return {17,17,17,17,17,10,4};
    case 'W': return {17,17,17,21,21,27,17};
    case 'X': return {17,17,10,4,10,17,17};
    case 'Z': return {31,1,2,4,8,16,31};
    case '*': return {0,21,14,31,14,21,0};
    case '\'': return {4,4,8,0,0,0,0};
    case '-': return {0,0,0,31,0,0,0};
    case 'A': return {14, 17, 17, 31, 17, 17, 17};
    case 'B': return {30, 17, 17, 30, 17, 17, 30};
    case 'C': return {14, 17, 16, 16, 16, 17, 14};
    case 'D': return {30, 17, 17, 17, 17, 17, 30};
    case 'E': return {31, 16, 16, 30, 16, 16, 31};
    case 'F': return {31, 16, 16, 30, 16, 16, 16};
    case 'H': return {17, 17, 17, 31, 17, 17, 17};
    case 'I': return {14, 4, 4, 4, 4, 4, 14};
    case 'L': return {16, 16, 16, 16, 16, 16, 31};
    case 'M': return {17, 27, 21, 21, 17, 17, 17};
    case 'N': return {17, 25, 21, 19, 17, 17, 17};
    case 'O': return {14, 17, 17, 17, 17, 17, 14};
    case 'P': return {30, 17, 17, 30, 16, 16, 16};
    case 'R': return {30, 17, 17, 30, 20, 18, 17};
    case 'S': return {15, 16, 16, 14, 1, 1, 30};
    case 'T': return {31, 4, 4, 4, 4, 4, 4};
    case 'U': return {17, 17, 17, 17, 17, 17, 14};
    case 'Y': return {17, 17, 10, 4, 4, 4, 4};
    default: return {0, 0, 0, 0, 0, 0, 0};
    }
}

void put_text(
    Frame& frame, const PiImage& palette, int left, int top,
    const char* text, unsigned color, int scale = 2
) {
    for (const char* p = text; *p; ++p, left += 6 * scale) {
        const auto rows = glyph(*p);
        for (unsigned y = 0; y < rows.size(); ++y) {
            for (unsigned x = 0; x < 5; ++x) {
                if ((rows[y] & (1u << (4 - x))) == 0) continue;
                fill_rect(frame, palette, left + int(x) * scale,
                          top + int(y) * scale, scale, scale, color);
            }
        }
    }
}

void put_shadow(Frame& frame, const PiImage& palette, int left, int top) {
    fill_rect(frame, palette, left + portrait_width, top + raised,
              raised, portrait_height, 1);
    fill_rect(frame, palette, left + raised, top + portrait_height,
              portrait_width, raised, 1);
}

void darken_portrait(
    Frame& frame, const PiImage& palette, int left, int top
) {
    for (int y = 0; y < portrait_height; ++y) {
        for (int x = (y & 1); x < portrait_width; x += 2) {
            put_indexed_pixel(frame, palette, left, top,
                              unsigned(x), unsigned(y), 1);
        }
    }
}

int option_top(unsigned choice) {
    return 140 + int(choice) * option_height;
}

// Glyphs cut directly from SFT2.CD2, at their original row and scale.
// A small number missing from the artwork are assembled on the same grid.
struct OptionGlyph {unsigned image,left,width;};
constexpr OptionGlyph option_glyph(char c) {
    switch(c) {
    case 'B':return {8,27,11}; case 'D':return {17,19,11}; case 'E':return {11,28,10};
    case 'H':return {13,28,11}; case 'I':return {17,17,1}; case 'M':return {9,24,15};
    case 'O':return {4,23,12}; case 'S':return {0,27,11}; case 'V':return {0,0,11};
    case 'a':return {6,41,9}; case 'b':return {8,61,9}; case 'c':return {9,62,9};
    case 'd':return {22,77,9}; case 'e':return {2,71,9}; case 'f':return {18,43,6};
    case 'i':return {4,52,1}; case 'l':return {12,74,1}; case 'n':return {6,51,9};
    case 'o':return {2,52,9}; case 'p':return {19,58,9}; case 'r':return {12,43,8};
    case 's':return {21,47,9}; case 't':return {21,66,6}; case 'u':return {5,45,9};
    case 'v':return {7,47,9}; case 'w':return {23,31,12}; case 'x':return {1,11,10};
    case 'y':return {11,59,9};
    case ' ':return {0,0,4};
    default:return {0,0,c=='z' ? 9u : c=='h' || c=='g' ? 9u : c=='W' ? 13u : 11u};
    }
}
bool option_ink(const CdgSheet& sheet,char c,OptionGlyph g,unsigned x,unsigned y) {
    if(g.image || c=='S')return sheet.bit(g.image,0,g.left+x,y);
    switch(c) {
    case 'V':return y>=1 && y<=14 && (x==(y-1)*5/13 || x==10-(y-1)*5/13);
    case 'h':return (x==0 && y>=1 && y<=14) || (x>0 && sheet.bit(6,0,51+x,y));
    case 'F':return y<14 ? sheet.bit(11,0,28+x,y) : x==0;
    case 'g':return (y>=5 && y<=12 && sheet.bit(2,0,52+x,y+(y>=9 ? 2 : 0))) ||
        (x==8 && y>=5 && y<=13) || (y==15 && x>=2 && x<=7) || (y==14 && (x==1 || x==8));
    case 'G':return (sheet.bit(4,0,23+x,y) && !(x>=9 && y>=6 && y<=8)) ||
        (y==8 && x>=6) || (x==11 && y>=8 && y<=10);
    case 'W':return y>=1 && y<=14 && (x==(y-1)*3/13 || x==12-(y-1)*3/13 ||
        (y>=5 && (x==6-(y-5)*3/9 || x==6+(y-5)*3/9)));
    case 'A':return y>=1 && y<=14 && (x==5-(y-1)*5/13 || x==5+(y-1)*5/13 ||
        (y==9 && x>=2 && x<=8));
    case 'z':return y>=5 && y<=14 && (y==5 || y==14 || x==8-(y-5)*8/9);
    default:return false;
    }
}
void option_text(Frame& frame,const PiImage& palette,const CdgSheet& sheet,int center,int top,std::string_view text,unsigned color) {
    int ink_width=0;for(char c:text)ink_width+=int(option_glyph(c).width);
    const int gap=ink_width+int(text.size())-1<=label_width ? 1 : 0;
    const int width=ink_width+gap*(int(text.size())-1);
    require_view(width>0 && width<=label_width,"Option label exceeds native cell");
    int x=center-width/2;
    for(char c:text) {
        const auto g=option_glyph(c);
        for(unsigned y=0;y<16;++y)for(unsigned col=0;col<g.width;++col)
            if(option_ink(sheet,c,g,col,y))put_indexed_pixel(frame,palette,x,top,col,y,color);
        x+=int(g.width)+gap;
    }
}

int menu_text_width(const char* text) {
    int width=0;
    while(*text) {
        if(static_cast<unsigned char>(*text++)>=0x80 && *text) { ++text; width+=16; }
        else width+=8;
    }
    return width;
}

void menu_text(Frame& frame,const PiImage& palette,const dialog::Font* font,
               int left,int top,const char* text,unsigned color,bool centered=false) {
    if(centered)left-=menu_text_width(text)/2;
    while(*text) {
        const unsigned lead=static_cast<unsigned char>(*text++);
        const bool wide=lead>=0x80 && *text;
        const auto code=wide ? (lead<<8)|static_cast<unsigned char>(*text++) : lead;
        if(font && font->present()) {
            for(unsigned y=0;y<16;++y) {
                const unsigned row=wide ? font->row(std::uint16_t(code),y) : font->ank_row(std::uint8_t(code),y);
                const unsigned width=wide ? 16 : 8;
                for(unsigned x=0;x<width;++x)if(row&(1u<<(width-1-x)))
                    put_indexed_pixel(frame,palette,left,top,x,y,color);
            }
        } else if(!wide) {
            const char letter[]={char(code),0};
            put_text(frame,palette,left+1,top+4,letter,color,1);
        }
        left+=wide ? 16 : 8;
    }
}

// Azinn's pause overlay uses the PC-98 text plane, not the proportional
// menu font. Positions are in 8x16 cells; a full-width character uses two.
registration::TextPlane patched_pause_text(menu::Language language,unsigned selected,bool save_enabled) {
    registration::TextPlane text;
    const auto line=[&](int row,std::string_view value,std::uint16_t attribute) {
        int column=28-int(value.size()/2);
        for(std::size_t i=0;i<value.size();) {
            std::uint16_t code=static_cast<unsigned char>(value[i++]);
            const bool wide=code>=0x80 && i<value.size();
            if(wide)code=std::uint16_t((code<<8)|static_cast<unsigned char>(value[i++]));
            text.put_character(column,row,code,attribute);
            column+=wide ? 2 : 1;
        }
    };
    static constexpr const char* en[]={"Resume","Restart","Save and Exit","Exit Without Saving"};
    static constexpr const char* ja[]={"\215\304\212\112", "\215\305\217\211\202\251\202\347",
        "\225\333\221\266\202\265\202\304\217\111\227\271", "\225\333\221\266\202\271\202\270\217\111\227\271"};
    const bool japanese=language==menu::Language::japanese;
    if(japanese)text.put_string(26,10,"\xf0\xf1",0xc1);
    else line(10,"PAUSED",0xc1);
    for(unsigned i=0;i<4;++i)
        line(12+int(i),(japanese ? ja : en)[i],i==2 && !save_enabled ? 0x21 : selected==i ? 0xe9 : 0xc1);
    return text;
}

void selection_box(Frame& frame,const PiImage& palette,int x,int y,int w,int h) {
    const auto draw=[&](int dx,int dy,unsigned color) {
        constexpr int corner=8;
        for(int row=0;row<h;++row) {
            const int distance=std::min(row,h-1-row);
            int inset=corner;
            while(inset && (corner-inset+1)*(corner-inset+1)+(corner-distance)*(corner-distance)<=corner*corner) --inset;
            if(distance>=corner)inset=0;
            fill_rect(frame,palette,x+dx+inset,y+dy+row,w-2*inset,1,color);
        }
    };
    draw(8,8,1);
    draw(0,0,2);
}

Frame render_title(
    const PiImage& background, const CdgSheet& labels,
    const CdgSheet& cursors, const menu::State& state, const dialog::Font* font,
    const CdgSheet* patch_labels
) {
    require_view(
        background.width == 640 && background.height == 400,
        "OP1.PI is not a 640x400 title background"
    );
    require_view(
        labels.width == label_width && labels.height == label_height &&
            labels.image_count >= 6,
        "SFT2.CD2 lacks main-menu labels"
    );
    require_view(
        cursors.width == cursor_width && cursors.height == label_height &&
            cursors.image_count >= 2,
        "CAR.CD2 lacks menu cursors"
    );
    require_view(
        state.screen() == menu::Screen::main &&
            state.selection() < choice_count,
        "main-menu selection out of range"
    );

    Frame frame = background_frame(background);
    for (unsigned choice = 0; choice < choice_count; ++choice) {
        const int top = menu_top + int(choice) * command_height;
        // Match the retail TH04 locked-Extra palette slot (12).
        const bool locked=choice==unsigned(menu::MainChoice::extra) && !state.extra_unlocked();
        const unsigned color = locked ? color_locked : choice==state.selection() ? color_active : color_inactive;
        // The retail commands are pre-drawn 96x16 masks, not text composed
        // from the patch's proportional font. Keep the original thin strokes.
        static constexpr int art[]={0,1,-1,2,3,-1,4,5};
        if(art[choice]>=0) {
            put_monochrome(frame,background,labels,unsigned(art[choice]),command_left,top,color);
        } else {
            const bool practice=choice==unsigned(menu::MainChoice::practice);
            if(patch_labels)put_monochrome(frame,background,*patch_labels,practice ? 0 : 1,command_left,top,color);
            else menu_text(frame,background,font,320,top,practice ? "Practice" : "Replay",color,true);
        }
    }
    const int top = menu_top + int(state.selection()) * command_height;
    put_combined(frame, background, cursors, 0, cursor_left, top);
    put_combined(frame, background, cursors, 1, cursor_right, top);
    static constexpr const char* descriptions[]={
        "Start the game", "Start the Extra stage", "Configure a practice run",
        "Show the current Hi-score", "Go to Music Room", "Watch a recorded run",
        "Change settings here", "Return to DOS"
    };
    static constexpr const char* start[]={"Start the game (Easy mode)","Start the game (Normal mode)",
        "Start the game (Hard mode)","Start the game (Lunatic mode)"};
    static constexpr const char* descriptions_ja[]={
        "\203\121\201\133\203\200\202\360\212\112\216\156\202\265\202\334\202\267",
        "\203\107\203\114\203\130\203\147\203\211\203\130\203\145\201\133\203\127\202\360\212\112\216\156\202\265\202\334\202\267",
        "Configure a practice run",
        "\214\273\215\335\202\314\203\156\203\103\203\130\203\122\203\101\202\360\225\134\216\246\202\265\202\334\202\267",
        "\211\271\212\171\216\272\202\311\223\374\202\350\202\334\202\267",
        "Watch a recorded run",
        "\212\145\216\355\220\335\222\350\202\360\225\317\215\130\217\157\227\210\202\334\202\267",
        "\202\143\202\156\202\162\202\311\226\337\202\350\202\334\202\267"
    };
    const bool japanese=state.language()==menu::Language::japanese && font && font->present();
    const char* help=japanese ? descriptions_ja[state.selection()] :
        state.selection()==unsigned(menu::MainChoice::game) && state.options().rank<4
            ? start[state.options().rank] : descriptions[state.selection()];
    menu_text(frame,background,font,624-menu_text_width(help),384,help,15);
    return frame;
}

Frame render_options(
    const PiImage& background, const CdgSheet& numerals,
    const CdgSheet& labels, const CdgSheet& cursors, const menu::State& state,
    const dialog::Font* font, const CdgSheet* patch_labels
) {
    require_view(
        state.screen() == menu::Screen::options &&
            state.selection() < option_count,
        "option-menu selection out of range"
    );
    require_view(
        numerals.layout == CdgSheet::alpha_only &&
            numerals.width == label_width && numerals.height == label_height &&
            numerals.image_count >= 10,
        "SFT1.CD2 lacks option numerals"
    );
    require_view(labels.image_count >= 24, "SFT2.CD2 lacks option labels");

    Frame frame = background_frame(background);
    const auto& options = state.options();
    for (unsigned choice = 0; choice < option_count; ++choice) {
        const int top = option_top(choice);
        const unsigned color = (choice == state.selection())
            ? color_active : color_inactive;
        switch (menu::OptionChoice(choice)) {
        case menu::OptionChoice::language:
            if(patch_labels) {
                put_monochrome(frame,background,*patch_labels,2,option_left,top,color);
                put_monochrome(frame,background,*patch_labels,state.language()==menu::Language::japanese ? 3 : 4,option_value_left,top,color);
            } else {
                menu_text(frame,background,font,272,top,"Language",color,true);
                menu_text(frame,background,font,368,top,
                    state.language()==menu::Language::japanese && font && font->present()
                        ? "\223\372\226\173\214\352" : state.language()==menu::Language::japanese ? "Japanese" : "English",color,true);
            }
            break;
        case menu::OptionChoice::rank:
            put_monochrome(frame, background, labels, 6, option_left, top, color);
            put_monochrome(
                frame, background, labels, 11 + options.rank,
                option_value_left, top, color
            );
            break;
        case menu::OptionChoice::lives:
            put_monochrome(frame, background, labels, 7, option_left, top, color);
            put_monochrome(
                frame, background, numerals, options.lives,
                option_value_left, top, color
            );
            break;
        case menu::OptionChoice::bombs:
            put_monochrome(frame, background, labels, 8, option_left, top, color);
            put_monochrome(
                frame, background, numerals, options.bombs,
                option_value_left, top, color
            );
            break;
        case menu::OptionChoice::bgm: {
            put_monochrome(frame, background, labels, 9, option_left, top, color);
            const unsigned value = (options.bgm_mode == 0)
                ? 18 : 14 + options.bgm_mode;
            put_monochrome(
                frame, background, labels, value, option_value_left, top, color
            );
            break;
        }
        case menu::OptionChoice::sound_effects: {
            put_monochrome(frame, background, labels, 10, option_left, top, color);
            const unsigned value = (options.se_mode == 0)
                ? 18 : 21 - options.se_mode;
            put_monochrome(
                frame, background, labels, value, option_value_left, top, color
            );
            break;
        }
        case menu::OptionChoice::turbo:
            put_monochrome(
                frame, background, labels, options.turbo ? 22 : 23,
                command_left, top, color
            );
            break;
        case menu::OptionChoice::more_info:
        case menu::OptionChoice::hitboxes:
        case menu::OptionChoice::display: {
            const auto row=menu::OptionChoice(choice);
            const char* names[]{"Off","On Focus","All"};
            const char* modes[]{"Windowed","Borderless","Exclusive"};
            const auto& v=state.visual();
            const auto label=row==menu::OptionChoice::more_info ? "More Info" :
                row==menu::OptionChoice::hitboxes ? "Hitboxes" : "Display Mode";
            const auto value=row==menu::OptionChoice::more_info ? (v.more_info ? "On" : "Off") :
                row==menu::OptionChoice::hitboxes ? names[unsigned(v.hitboxes)] : modes[unsigned(v.display)];
            option_text(frame,background,labels,option_left+label_width/2,top,label,color);
            if(std::string_view(value)=="Off")put_monochrome(frame,background,labels,18,option_value_left,top,color);
            else option_text(frame,background,labels,option_value_left+label_width/2,top,value,color);
            break;
        }
        case menu::OptionChoice::reset:
            put_monochrome(frame, background, labels, 21, command_left, top, color);
            break;
        case menu::OptionChoice::quit:
            put_monochrome(frame, background, labels, 5, command_left, top, color);
            break;
        case menu::OptionChoice::count:
            break;
        }
    }

    const int top = option_top(state.selection());
    const bool visual_row=state.selection()>=unsigned(menu::OptionChoice::more_info) &&
        state.selection()<unsigned(menu::OptionChoice::reset);
    const bool two_column = state.selection() < unsigned(menu::OptionChoice::turbo) || visual_row;
    put_combined(
        frame, background, cursors, 0,
        two_column ? option_left : cursor_left, top
    );
    put_combined(
        frame, background, cursors, 1,
        two_column ? option_cursor_right : cursor_right, top
    );
    if(state.selection()==unsigned(menu::OptionChoice::language)) {
        const char* help=state.language()==menu::Language::japanese && font && font->present()
            ? "\225\134\216\246\214\276\214\352\202\360\225\317\215\130\202\265\202\334\202\267"
            : "Change display language";
        menu_text(frame,background,font,624-menu_text_width(help),384,help,15);
    }
    return frame;
}

Frame render_menu(
    const PiImage& background, const CdgSheet& numerals,
    const CdgSheet& labels, const CdgSheet& cursors, const menu::State& state,
    const dialog::Font* font=nullptr, const CdgSheet* patch_labels=nullptr
) {
    if(patch_labels)require_view(patch_labels->width==label_width && patch_labels->height==label_height &&
        patch_labels->layout==CdgSheet::alpha_only && patch_labels->image_count>=5,"invalid RPYTTL.CD2 menu labels");
    switch(state.screen()) {
    case menu::Screen::main: return render_title(background,labels,cursors,state,font,patch_labels);
    case menu::Screen::options: return render_options(background,numerals,labels,cursors,state,font,patch_labels);
    case menu::Screen::practice: case menu::Screen::replay:
        return Frame{640,400,std::vector<std::uint32_t>(256000,0xff000000u)};
    }
    throw std::logic_error("invalid menu screen");
}

int portrait_left(application::Playchar playchar) {
    return (playchar == application::Playchar::reimu) ? reimu_left : marisa_left;
}

unsigned portrait_image(application::Playchar playchar) {
    return (playchar == application::Playchar::reimu) ? 0u : 1u;
}

Frame render_character_selection(
    const PiImage& background, const CdgSheet& portraits,
    const selection::State& state, menu::Language language=menu::Language::japanese,
    const dialog::Font* font=nullptr
) {
    require_view(background.width == 640 && background.height == 400,
                 "SLB1.PI is not a 640x400 selection background");
    require_view(portraits.width == portrait_width &&
                     portraits.height == portrait_height &&
                     portraits.image_count >= 2,
                 "SL.CD2 lacks character portraits");
    Frame frame = background_frame(background);
    const auto selected = state.playchar();
    const auto other = (selected == application::Playchar::reimu)
        ? application::Playchar::marisa
        : application::Playchar::reimu;
    const int selected_left = portrait_left(selected) - raised;
    const int selected_top = portrait_top - raised;
    put_opaque(frame, background, portraits, portrait_image(selected),
               selected_left, selected_top);
    put_opaque(frame, background, portraits, portrait_image(other),
               portrait_left(other), portrait_top);
    darken_portrait(frame, background, portrait_left(other), portrait_top);
    put_shadow(frame, background, selected_left, selected_top);

    static constexpr const char* en[2][2]={{"Reimu Hakurei","Wide Shot Type"},{"Marisa Kirisame","Power-Oriented Type"}};
    static constexpr const char* ja[2][2]={
        {"\224\216\227\355\350\313\226\262\201i\233\336\217\227\202\263\202\361\201j", "\215L\224\315\210\315\215U\214\202\214^"},
        {"\226\266\211J\226\202\227\235\215\271\201i\226\202\226@\216g\202\242\201j", "\215U\214\202\227\315\217d\216\213\214^"},
    };
    const auto& text=language==menu::Language::japanese && font && font->present() ? ja : en;
    for(unsigned i=0;i<2;++i) {
        const int left=portrait_left(application::Playchar(i))+32;
        const unsigned color=unsigned(selected)==i ? 15 : 3;
        selection_box(frame,background,left,312,193,65);
        for(unsigned line=0;line<2;++line)
            menu_text(frame,background,font,left+96,320+int(line)*32,text[i][line],color,true);
    }
    return frame;
}

Frame render_shot_selection(
    const PiImage& background, const CdgSheet& portraits,
    const selection::State& state, menu::Language language=menu::Language::japanese,
    const dialog::Font* font=nullptr, unsigned cleared=0
) {
    Frame frame = background_frame(background);
    constexpr int left = 184;
    constexpr int top = 44;
    put_opaque(frame, background, portraits, portrait_image(state.playchar()),
               left, top);
    put_shadow(frame, background, left, top);
    static constexpr const char* en[2][2]={{"Search Shot","Wide Shot"},{"Illusion Laser","Rapid Shot"}};
    static constexpr const char* ja[2][2]={
        {"\203T\201[\203`\203V\203\207\203b\203g","\203\217\203C\203h\203V\203\207\203b\203g"},
        {"\203C\203\212\203\205\201[\203W\203\207\203\223\203\214\201[\203U\201[","\203\211\203s\203b\203h\203V\203\207\203b\203g"},
    };
    const bool japanese=language==menu::Language::japanese && font && font->present();
    selection_box(frame,background,128,312,192,24);
    menu_text(frame,background,font,224,316,japanese ? "\203T\203u\203E\203F\203|\203\223\202\314\221I\221\360" : "Choose Subweapon",3,true);

    constexpr int box_left = 320;
    constexpr int box_top = 312;
    constexpr int box_width = 192;
    constexpr int box_height = 24;
    for (unsigned shot = 0; shot < 2; ++shot) {
        const auto shot_type = shot == 0
            ? application::ShotType::a : application::ShotType::b;
        const int top_at = box_top + int(shot) * 24;
        selection_box(frame,background,box_left,top_at,box_width,box_height);
        const unsigned color = !state.available(state.playchar(), shot_type)
            ? color_locked
            : (state.shot_type() == shot_type ? 15 : 3);
        const auto& names=japanese ? ja : en;
        menu_text(frame,background,font,box_left+96,top_at+4,names[portrait_image(state.playchar())][shot],color,true);
        if(cleared&(1u<<shot))
            menu_text(frame,background,font,box_left-8,top_at+4,
                      font && font->present() ? "\201\231" : "*",15);
    }
    return frame;
}

Frame render_main_handoff(
    const PiImage& background, const CdgSheet& portraits,
    const application::State& application_state
) {
    Frame frame = background_frame(background);
    const auto playchar = application_state.resident().playchar;
    put_opaque(frame, background, portraits, portrait_image(playchar), 192, 52);
    fill_rect(frame, background, 128, 320, 384, 48, 2);
    put_text(frame, background, 200, 330, "MAIN HANDOFF READY", 15);
    return frame;
}

void write_bmp(const std::string& path, const Frame& frame) {
    const size_t stride = (size_t(frame.width) * 3 + 3) & ~size_t(3);
    require_view(
        stride * frame.height <= UINT32_MAX - 54,
        "title screenshot is too large"
    );
    Bytes bmp(54 + stride * frame.height);
    bmp[0] = 'B';
    bmp[1] = 'M';
    put32(bmp, 2, uint32_t(bmp.size()));
    put32(bmp, 10, 54);
    put32(bmp, 14, 40);
    put32(bmp, 18, frame.width);
    put32(bmp, 22, frame.height);
    put16(bmp, 26, 1);
    put16(bmp, 28, 24);
    put32(bmp, 34, uint32_t(stride * frame.height));
    for (size_t y = 0; y < frame.height; ++y) {
        const size_t row = 54 + (frame.height - y - 1) * stride;
        for (size_t x = 0; x < frame.width; ++x) {
            const uint32_t color = frame.pixels[y * frame.width + x];
            bmp[row + x * 3 + 0] = uint8_t(color);
            bmp[row + x * 3 + 1] = uint8_t(color >> 8);
            bmp[row + x * 3 + 2] = uint8_t(color >> 16);
        }
    }
    std::ofstream output(path, std::ios::binary);
    require_view(bool(output), "cannot open title screenshot");
    output.write(reinterpret_cast<const char*>(bmp.data()), std::streamsize(bmp.size()));
    require_view(bool(output), "cannot write title screenshot");
}

// Heap-owned stage resources keep CDG references and sprite-slot pointers
// stable. Validate a complete candidate before changing MAIN's live actors.
struct StageSprites {
    StageAssets assets;
    sprite::Sheet stage;
    std::unique_ptr<sprite::Sheet> boss;
    std::unique_ptr<th04::portable::stage5::StarPlane> star_plane;
    th04::portable::stage5::Stars stars;
    std::vector<th04::portable::stage5::StarDraw> star_draws;
    CdgSheet backdrop,faces;
    stage::TileImages tiles;
    stage::Background background;
    th04::portable::stage4::CarpetState carpet;
    std::optional<th04::portable::stage4::Ring> carpet_draw_ring;
    unsigned carpet_copy_top=0,carpet_copy_height=0;
    StageSprites(const StageSprites&)=delete;
    StageSprites& operator=(const StageSprites&)=delete;
    explicit StageSprites(const StageAssets& source,unsigned resource_stage=1):assets(source),stage(assets.stage_tiles),
        backdrop(assets.backdrop),faces(assets.boss_faces),tiles(assets.map_tiles),background(assets.map,assets.standard) {
        require_view(resource_stage>=1 && resource_stage<=6,"unsupported stage resource identity");
        const bool fifth=resource_stage==4,sixth=resource_stage==5,extra=resource_stage==6;
        if(!fifth && !sixth && !extra) boss=std::make_unique<sprite::Sheet>(assets.boss_tiles);
        else {
            require_view(assets.boss_tiles.empty(),"Stage5/6 must not append a BMT bank");
            if(fifth) star_plane=std::make_unique<th04::portable::stage5::StarPlane>(assets.stars);
            else require_view(assets.stars.empty(),"Stage6 has null stage render/invalidate callbacks");
        }
        require_view(stage.count()==(extra ? 24u : (sixth ? 16u : (fifth ? 12u : (resource_stage==1 ? 18u : (resource_stage==2 ? 16u : 28u))))) && stage.width()==32 && stage.height()==32,
                     "stage BFT append contract changed");
        require_view((fifth || sixth || extra) ? stage.has_palette() : (boss && boss->count()==(resource_stage==1 ? 16u : (resource_stage==2 ? 4u : 8u)) && boss->width()==64 && boss->height()==64 && boss->has_palette()),
                     "stage palette/BMT append contract changed");
        require_view(tiles.count()==(extra ? 64u : (sixth ? 14u : (fifth ? 84u : (resource_stage==1 ? 75u : (resource_stage==2 ? 84u : 89u))))) && background.required_image_count()<=tiles.count(),"stage MAP references absent MPN tile");
        require_view(backdrop.width==((fifth || sixth) ? 288u : (resource_stage==3 ? 256u : 384u)) && backdrop.height==(extra ? 192u : ((fifth || sixth || resource_stage==3) ? 256u : 112u)) && backdrop.image_count==1 &&
                     backdrop.layout==CdgSheet::colors_only && assets.transition.size()==2048 &&
                     faces.width==128 && faces.height==128 && (faces.image_count==(extra ? 1u : (sixth ? 2u : 4u)) || (resource_stage==3 && faces.image_count==3)) && faces.layout==CdgSheet::alpha_and_colors,
                     "stage backdrop/portrait contract changed");
        require_view(!assets.dialog_scripts[0].empty() && !assets.dialog_scripts[1].empty(),"Stage2 dialog script missing");
    }
};

struct BombCapture {
    Bytes before,after,final,rgb;
    std::array<std::uint8_t,48> palette{};
    unsigned display_line=0,page=0;
};
void copy_rolled_page(const Bytes& source,Bytes& dest,unsigned line) {
    constexpr unsigned width=640,height=400;
    const auto split=(line%height)*width;
    dest.resize(width*height);
    std::copy(source.data()+split,source.data()+source.size(),dest.data());
    std::copy_n(source.data(),split,dest.data()+source.size()-split);
}
void copy_physical_page(const Bytes& visible,Bytes& physical,unsigned line) {
    copy_rolled_page(visible,physical,400-line%400);
}
struct MainSprites {
    sprite::Sheet reimu, marisa, items, stage_tiles, boss_tiles, enemies,explosion;
    th04::portable::pointnum::Font point_number_font;
    Bytes backdrop_bytes,transition;
    CdgSheet backdrop;
    std::array<Bytes,2> scripts,face_bytes;
    Bytes boss_face_bytes,gaiji;
    CdgSheet reimu_faces,marisa_faces,boss_faces;
    dialog::Font font;
    th04::portable::titles::Graphics title_dissolve;
    std::map<std::string,Bytes> dialog_files;
    struct Slot { const sprite::Sheet* sheet=nullptr;unsigned image=0; };
    std::array<Slot,256> stage_slots{};
    std::vector<std::unique_ptr<sprite::Sheet>> loaded_sheets;
    unsigned stage_end=152;
    // Archive bytes may stay cached, but a released original CDG handle is
    // unusable. This prevents host pointers from reviving freed portraits.
    std::array<bool,32> cdg_released{};
    Bytes standard;
    std::unique_ptr<StageSprites> second;
    std::unique_ptr<CdgSheet> extra_faces,extra_backdrop;
    PiImage palette;
    std::array<std::unique_ptr<bomb::Graphics>,2> bombs;
    mutable std::optional<std::uint32_t> bomb_cache_frame;
    mutable std::array<Bytes,2> bomb_pages;
    mutable Bytes bomb_base,bomb_work_page;
    bool capture_bomb=false;
    mutable BombCapture bomb_capture;
    stage::TileImages reimu_tiles, marisa_tiles;
    stage::Background background;
    explicit MainSprites(const MainAssets& assets)
        : reimu(assets.reimu), marisa(assets.marisa), items(assets.items), stage_tiles(assets.stage_tiles),
          boss_tiles(assets.boss_tiles),enemies(assets.enemies),explosion(assets.explosion_sprite),point_number_font(assets.point_number_main),
          backdrop_bytes(assets.orange_background),transition(assets.orange_transition),backdrop(backdrop_bytes),
          scripts(assets.dialog_scripts),face_bytes(assets.player_faces),boss_face_bytes(assets.boss_faces),gaiji(assets.gaiji),
          reimu_faces(face_bytes[0]),marisa_faces(face_bytes[1]),boss_faces(boss_face_bytes),font(assets.font_bitmap),title_dissolve(assets.title_dissolve_out,assets.title_dissolve_in),dialog_files(assets.dialog_sprites),standard(assets.standard),
          reimu_tiles(assets.reimu_map_tiles), marisa_tiles(assets.marisa_map_tiles),
          background(assets.map, assets.standard) {
        require_view(background.required_image_count() <= reimu_tiles.count() &&
                     background.required_image_count() <= marisa_tiles.count(), "MAP references absent MPN tile");
        // stage1_setup appends ST00.BMT after the 12 ST00.BFT slots. The
        // following MPN load replaces its temporary palette and color zero.
        // The two sheets have different widths (32 and 64 pixels).
        require_view(stage_tiles.count()==12 && boss_tiles.count()==12 &&
                     boss_tiles.width()==64 && boss_tiles.height()==32 && boss_tiles.has_palette(),
                     "Stage 1 BFNT append contract changed");
        for(unsigned c=0;c<2;++c)
            bombs[c]=std::make_unique<bomb::Graphics>(assets.bomb_tiles[c],assets.bomb_pictures[c],assets.items);
        palette.palette = mpn_palette(assets.reimu_map_tiles);
        for(unsigned i=0;i<12;++i) { stage_slots[128+i]={&stage_tiles,i};stage_slots[140+i]={&boss_tiles,i}; }
        require_view(explosion.width()==48 && explosion.height()==48 && explosion.count()==1 &&
                     backdrop.width==384 && backdrop.height==128 && backdrop.image_count==1 &&
                     backdrop.layout==CdgSheet::colors_only && transition.size()==2048,
                     "Orange resource geometry changed");
        require_view(reimu.width() == 32 && reimu.height() == 48 && reimu.count() >= 3 &&
                     marisa.width() == 32 && marisa.height() == 48 && marisa.count() >= 3 &&
                     items.width() == 16 && items.height() == 16 && items.count() == 100 &&
                     enemies.width() == 32 && enemies.height() == 32 && enemies.count() == 24,
                     "MAIN sprite resource geometry changed");
    }
    void reset_stage_bank(const Bytes& map_tiles) {
        clean_stage();extra_faces.reset();extra_backdrop.reset();
        cdg_released.fill(false);palette.palette=mpn_palette(map_tiles);
        if(second) {
            for(unsigned i=0;i<second->stage.count();++i)stage_slots[stage_end++]={&second->stage,i};
            if(second->boss)for(unsigned i=0;i<second->boss->count();++i)stage_slots[stage_end++]={second->boss.get(),i};
        } else {
            for(unsigned i=0;i<12;++i){stage_slots[128+i]={&stage_tiles,i};stage_slots[140+i]={&boss_tiles,i};}
            stage_end=152;
        }
    }
    void install_stage(std::unique_ptr<StageSprites> next) {
        background=std::move(next->background);
        second=std::move(next);
        reset_stage_bank(second->assets.map_tiles);
    }
    void reset_practice_graphics() {
        bomb_cache_frame.reset();bomb_pages={};bomb_base.clear();bomb_work_page.clear();bomb_capture={};
        if(second) {
            second->carpet={};second->carpet_draw_ring.reset();second->carpet_copy_top=second->carpet_copy_height=0;
            second->stars={};second->star_draws.clear();
        }
    }
    const CdgSheet& boss_portraits() const { return extra_faces ? *extra_faces : (second ? second->faces : boss_faces); }
    void free_cdg(unsigned slot) { require_view(slot<cdg_released.size(),"invalid CDG release slot");cdg_released[slot]=true; }
    void require_cdg(unsigned slot) const { require_view(slot<cdg_released.size() && !cdg_released[slot],"released CDG handle used"); }
    const CdgSheet& boss_backdrop() const { require_cdg(16);return extra_backdrop ? *extra_backdrop : (second ? second->backdrop : backdrop); }
    void clean_stage() { for(unsigned i=128;i<256;++i) stage_slots[i]={};loaded_sheets.clear();stage_end=128; }
    bool load_dialog_sprites(std::string name) {
        for(auto& c:name) if(c>='a' && c<='z') c=static_cast<char>(c-'a'+'A');
        const auto it=dialog_files.find(name);require_view(it!=dialog_files.end(),"dialog references absent sprite file");
        auto sheet=std::make_unique<sprite::Sheet>(it->second);
        require_view(sheet->count()<=256-stage_end,"dialog sprite bank overflow");
        for(unsigned i=0;i<sheet->count();++i) stage_slots[stage_end++]={sheet.get(),i};
        const bool palette_loaded=sheet->has_palette();
        if(palette_loaded) palette.palette=sheet->palette();
        loaded_sheets.push_back(std::move(sheet));
        return palette_loaded;
    }
    void diagnostic_boss_sprites() { clean_stage();load_dialog_sprites("ST00.BB1");load_dialog_sprites("ST00.BB2"); }
};

void put_sprite(Frame& frame, const PiImage& palette, const sprite::Sheet& sheet,
                unsigned image, int left, int top, bool white = false,unsigned scale=1) {
    if(scale==1) {
        require_view(image<sheet.count(),"BFNT sprite image outside sheet");
        const int x0=int(std::max<std::int64_t>(0,-std::int64_t(left)));
        const int y0=int(std::max<std::int64_t>(0,-std::int64_t(top)));
        const int x1=int(std::min<std::int64_t>(sheet.width(),std::int64_t(frame.width)-left));
        const int y1=int(std::min<std::int64_t>(sheet.height(),std::int64_t(frame.height)-top));
        if(x0>=x1 || y0>=y1)return;
        const auto colors=frame.colors_ready ? frame.colors : palette_colors(palette);
        for(int y=y0;y<y1;++y) {
            const auto* source=sheet.packed_row(image,unsigned(y));
            const auto at=size_t(top+y)*frame.width+unsigned(left+x0);
            for(int x=x0;x<x1;++x) {
                const auto packed=source[unsigned(x)/2];
                unsigned color=(x&1) ? packed&15 : packed>>4;
                if(!color)continue;
                if(white)color=15;
                frame.pixels[at+unsigned(x-x0)]=frame.tint_grazed_bullet ? bullet_ink(colors[color]) : colors[color];
                if(!frame.indices.empty())frame.indices[at+unsigned(x-x0)]=std::uint8_t(color);
            }
        }
        return;
    }
    for (unsigned y = 0; y < sheet.height(); ++y) {
        for (unsigned x = 0; x < sheet.width(); ++x) {
            const auto color = sheet.pixel(image, x, y);
            if (!color) continue;
            for (unsigned dy=0;dy<scale;++dy) for (unsigned dx=0;dx<scale;++dx)
                put_indexed_pixel(frame, palette, left, top, x*scale+dx, y*scale+dy, white ? 15 : color);
        }
    }
}

void put_reimu_sprite(Frame& frame,const PiImage& palette,const sprite::Sheet& sheet,
                      unsigned image,int left,int top,orange::DrawKind kind) {
    require_view(!frame.indices.empty(),"Reimu sprite requires palette indices");
    th04::portable::reimu::raster_sprite(sheet,image,left,top,kind,
        [&](int x,int y) { return frame.indices[unsigned(y)*frame.width+unsigned(x)]; },
        [&](int x,int y,std::uint8_t color) { put_indexed_pixel(frame,palette,x,y,0,0,color); });
}

// Slot history belongs to the presenter. Only interpolate an entity whose
// motion started at the position displayed by the preceding logic step.
struct RenderMotion {
    std::array<std::optional<motion::Point>,bullet::pool_size> bullets{};
    std::array<std::optional<motion::Point>,shot::pool_size> shots{};
    std::array<std::optional<motion::Point>,item::pool_size> items{};

    static bool flying(const bullet::Entity& entity) {
        return entity.flag==1 && entity.phase<bullet::Phase::cloud_backward &&
            entity.movement<bullet::Movement::decay;
    }

    explicit RenderMotion(const gameplay::State& state) {
        const auto& enemy=state.bullets().snapshot();
        for(unsigned i=0;i<bullets.size();++i)
            if(flying(enemy.entities[i]) && (i>=bullet::pellet_count || enemy.pellet_visible[i]))
                bullets[i]=enemy.entities[i].position.current;
        const auto& player_shots=state.shots().snapshot().entities;
        for(unsigned i=0;i<shots.size();++i)
            if(player_shots[i].flag==shot::alive)shots[i]=player_shots[i].position.current;
        const auto& drops=state.items().entities();
        for(unsigned i=0;i<items.size();++i)
            if(drops[i].flag==item::Flag::alive)items[i]=drops[i].position.current;
    }

    static motion::Point at(const motion::Motion& object,const std::optional<motion::Point>& prior,double progress) {
        if(!prior || prior->x!=object.previous.x || prior->y!=object.previous.y)
            return object.current;
        const int dx=int(object.current.x)-prior->x,dy=int(object.current.y)-prior->y;
        // Reject discontinuities and 16-bit wraps before converting to pixels.
        if(std::abs(dx)>32*16 || std::abs(dy)>32*16)return object.current;
        return {motion::Subpixel(prior->x+std::lround(dx*progress)),
                motion::Subpixel(prior->y+std::lround(dy*progress))};
    }
};

struct FocusIndicator {
    static constexpr unsigned fade_frames=6;
    // 338 logic frames are approximately six seconds.
    static constexpr unsigned rotation_frames=338;
    unsigned release_frame=fade_frames;
    unsigned rotation_frame=0;

    void update(bool focused) {
        if(focused)
            release_frame=0;
        else if(release_frame<fade_frames)
            ++release_frame;
        if(release_frame==fade_frames)
            rotation_frame=0;
        else
            rotation_frame=(rotation_frame+1)%rotation_frames;
    }
    unsigned halo_opacity() const {
        constexpr unsigned opacity[]{100,83,67,50,33,17,0};
        return opacity[release_frame];
    }
    unsigned marker_opacity() const {
        constexpr unsigned opacity[]{100,100,100,90,66,33,0};
        return opacity[release_frame];
    }
};

void blend_focus_pixel(Frame& frame,int x,int y,std::uint32_t color,unsigned opacity) {
    if(x<32 || x>=416 || y<16 || y>=384 || !opacity)return;
    auto& destination=frame.pixels[y*640+x];
    if(opacity==100) {
        destination=color;
        return;
    }
    const auto blend=[&](unsigned shift) {
        const unsigned bg=(destination>>shift)&255u,fg=(color>>shift)&255u;
        return (bg*(100-opacity)+fg*opacity+50)/100;
    };
    destination=0xff000000u|(blend(16)<<16)|(blend(8)<<8)|blend(0);
}

void draw_focus_halo(Frame& frame,int center_x,int center_y,const FocusIndicator& focus) {
    constexpr int radius=31,diameter=2*radius+1;
    std::array<std::uint8_t,diameter*diameter> mask{};
    const auto plot=[&](int x,int y,unsigned intensity) {
        if(std::abs(x)>radius || std::abs(y)>radius)return;
        auto& at=mask[(y+radius)*diameter+x+radius];
        at=std::max(at,static_cast<std::uint8_t>(intensity));
    };
    constexpr double eighth_turn=0.7853981633974483;
    for(unsigned ray=0;ray<8;++ray) {
        const double angle=eighth_turn*(ray+8.0*focus.rotation_frame/FocusIndicator::rotation_frames)-0.12;
        const double c=std::cos(angle),s=std::sin(angle);
        const auto line=[&](int a,int b,int z,int w,unsigned intensity) {
            const int steps=std::max(std::abs(z-a),std::abs(w-b));
            for(int step=0;step<=steps;++step) {
                const double u=steps ? double(step)/steps : 0;
                const double r=a+(z-a)*u,t=b+(w-b)*u;
                const int x=int(std::lround(c*r-s*t)),y=int(std::lround(s*r+c*t));
                plot(x,y,intensity);
                for(int j=-1;j<=1;++j)for(int i=-1;i<=1;++i)
                    if(i || j)plot(x+i,y+j,intensity/5);
            }
        };
        line(14,-5,15,0,15);line(15,0,14,5,15);
        if(ray%2==0) {
            line(14,0,29,0,26);
            line(20,0,24,1,35);line(24,1,28,0,35);
            line(20,0,24,-1,35);line(24,-1,28,0,35);
            line(23,0,26,0,66);
        } else {
            line(15,0,24,0,16);
            line(18,-3,24,3,49);line(18,3,24,-3,49);
            line(21,0,21,0,63);
        }
    }
    const unsigned opacity=focus.halo_opacity();
    for(int y=-radius;y<=radius;++y)for(int x=-radius;x<=radius;++x) {
        const unsigned intensity=mask[(y+radius)*diameter+x+radius];
        const auto color=intensity>=35 ? 0xffffe1dbu : 0xffff8fa7u;
        blend_focus_pixel(frame,center_x+x,center_y+y,color,(intensity*opacity+50)/100);
    }
}

void draw_focus_marker(Frame& frame,int x,int y,unsigned opacity,bool center_dot) {
    for(int dy=-3;dy<=3;++dy)for(int dx=-3;dx<=3;++dx) {
        const int distance=dx*dx+dy*dy;
        if(distance>13)continue;
        const auto color=distance==0 && center_dot ? 0xff0041ebu :
            distance<=5 ? 0xffffffffu :
            distance==8 ? 0xff62df8eu :
            distance==13 ? 0xff125730u : 0xff1caa56u;
        blend_focus_pixel(frame,x+dx,y+dy,color,distance==13 ? opacity*45/100 : opacity);
    }
}

Frame render_main(const MainSprites& sprites, const gameplay::State& state,
                  application::Playchar playchar,std::optional<int> displayed_tone={},const Bytes* retained_background=nullptr,
                  bool show_graze=false,const RenderMotion* motion_history=nullptr,double progress=1,
                  const FocusIndicator* focus=nullptr) {
    Frame frame{640, 400, std::vector<std::uint32_t>(640 * 400, 0xff000000u)};
    const bool npc_active=state.reimu_active() || state.marisa_active();
    PiImage palette=sprites.palette;
    if(state.bomb_frame().active)sprites.require_cdg(0);
    if(state.boss_active()) for(unsigned i=0;i<3;++i)palette.palette[i]=state.boss_snapshot().palette_zero[i];
    for(unsigned i=0;i<3;++i)palette.palette[42+i]=state.life().palette14[i];
    // The blank graphics beneath HUD text still use the live palette.
    // Select a black source entry before applying fades or explosion flashes.
    unsigned background_index=0;bool has_black=false;
    for(unsigned color=0;color<16;++color)if(!(palette.palette[color*3]>>4) &&
        !(palette.palette[color*3+1]>>4) && !(palette.palette[color*3+2]>>4)) {
        background_index=color;has_black=true;break;
    }
    require_view(has_black,"MAIN palette has no black graphics entry");
    frame.indices.assign(640*400,std::uint8_t(background_index));
    palette.palette=th04::portable::pc98_palette::shown_palette(palette.palette,
        displayed_tone.value_or(state.life().palette_tone));
    frame.graphics_palette=palette.palette;
    frame.colors=palette_colors(palette);
    frame.colors_ready=true;
    std::fill(frame.pixels.begin(),frame.pixels.end(),frame.colors[background_index]);
    const auto& bomb_frame=state.bomb_frame();
    const unsigned display_line=sprites.background.display_line();
    const unsigned bomb_page=state.frames()%2;
    if(bomb_frame.active && sprites.bomb_cache_frame!=state.frames()) {
        sprites.bomb_cache_frame=state.frames();
        sprites.bomb_base=sprites.bomb_pages[bomb_page];
    }
    if(bomb_frame.active && bomb_frame.retain_background) {
        require_view(sprites.bomb_base.size()==640*400,"Bomb retained page has not been rendered");
        copy_rolled_page(sprites.bomb_base,frame.indices,display_line);
        // A Bomb graphics pass below will map the final indices to RGB.
        if(bomb_frame.pixels==bomb::Pixels::none && !sprites.capture_bomb)
            for(unsigned at=0;at<frame.indices.size();++at)frame.pixels[at]=frame.colors[frame.indices[at]];
    }
    if(!bomb_frame.active || !bomb_frame.retain_background) {
    const auto background_phase=state.orange_background_phase();
    const auto npc_background=th04::portable::reimu::backdrop(background_phase,state.orange_background_frame());
    const bool npc_picture=npc_active && (npc_background.kind==th04::portable::reimu::BackdropKind::picture || npc_background.kind==th04::portable::reimu::BackdropKind::picture_and_mask);
    const auto yuuka_background=th04::portable::yuuka5::backdrop(background_phase,state.orange_background_frame());
    const bool yuuka_picture=state.yuuka5_active() && (yuuka_background.kind==th04::portable::yuuka5::BackdropKind::picture || yuuka_background.kind==th04::portable::yuuka5::BackdropKind::picture_and_mask);
    const bool extra_battle=state.mugetsu_active() || state.gengetsu_active();
    const auto extra_background=extra_battle ? th04::portable::mugetsu::background(background_phase,state.orange_background_frame()) : std::vector<th04::portable::mugetsu::BackgroundDraw>{};
    const bool extra_tiles=std::any_of(extra_background.begin(),extra_background.end(),[](const auto& d){return d.kind==0 || d.kind==1;});
    const bool backdrop=yuuka_picture || npc_picture || (!extra_battle && !state.yuuka6_active() && !state.yuuka5_active() && !npc_active && state.boss_active() && background_phase>=(state.elly_active() ? 2 : 1) && background_phase<254);
    if (backdrop) {
        if(state.yuuka5_active()) {
            require_view(bool(sprites.second),"Yuuka5 backdrop has no Stage5 owner");
            // Preserve the original phase-specific filler/CDG call order.
            for(const auto d:th04::portable::yuuka5::backdrop_requests(background_phase,state.orange_background_frame())) {
                if(d.kind==2) put_opaque(frame,palette,sprites.boss_backdrop(),0,d.x,d.y);
                else if(d.kind==4) {
                    // Same two opaque regions, without building a point per pixel.
                    fill_rect(frame,palette,32,128,96,256,0);
                    fill_rect(frame,palette,32,16,384,112,0);
                }
            }
        } else if(npc_active) {
            require_view(bool(sprites.second),"NPC backdrop has no Stage4 owner");
            fill_rect(frame,palette,32,16,384,56,1);fill_rect(frame,palette,32,328,384,56,1);
            fill_rect(frame,palette,32,72,64,256,1);fill_rect(frame,palette,352,72,64,256,1);
            put_opaque(frame,palette,sprites.boss_backdrop(),0,96,72);
        } else if(state.elly_active()) {
            require_view(bool(sprites.second),"Elly backdrop has no Stage3 owner");
            fill_rect(frame,palette,32,128,384,256,0);
            put_opaque(frame,palette,sprites.boss_backdrop(),0,32,16);
        } else if(state.kurumi_active()) {
            require_view(bool(sprites.second),"Kurumi backdrop has no Stage2 owner");
            fill_rect(frame,palette,32,16,384,80,0);
            fill_rect(frame,palette,32,208,384,192,0);
            put_opaque(frame,palette,sprites.boss_backdrop(),0,32,96);
        } else {
            fill_rect(frame,palette,32,16,384,120,1);
            fill_rect(frame,palette,32,264,384,120,0);
            put_opaque(frame,palette,sprites.backdrop,0,32,136);
        }
    }
    const auto& tiles = sprites.second ? sprites.second->tiles :
        (playchar == application::Playchar::reimu ? sprites.reimu_tiles : sprites.marisa_tiles);
    // Ordinary tiles occupy all 400 physical rows (MAIN 0AAF:20C8).
    // Preserve them beyond the visible playfield before shake/scroll copies.
    // Boss transition masks address only the 23 visible tile rows.
    const unsigned tile_top=backdrop ? 16 : 0;
    const unsigned tile_bottom=backdrop ? 384 : 400;
    const bool draw_tiles=!state.yuuka6_active() && (!extra_battle || extra_tiles) &&
        (!backdrop || (!npc_active && !state.yuuka5_active() &&
            background_phase==(state.elly_active() ? 2 : 1)));
    const int mask_cel=state.orange_background_frame()/2;
    if(draw_tiles && backdrop)require_view(mask_cel>=0 && mask_cel<16,"Orange BB cel outside resource");
    if(draw_tiles)for(unsigned y=tile_top;y<tile_bottom;++y) {
        // Ring lookup, scroll wrapping and transition masks are invariant
        // across each 16-pixel scanline. Decoded tiles contain indices 0..15.
        const unsigned physical_y=(y+display_line)%400;
        const bool carpet_copy=sprites.second &&
            (physical_y+400-sprites.second->carpet_copy_top)%400<sprites.second->carpet_copy_height;
        for(unsigned column=0;column<24;++column) {
            if(backdrop) {
                const auto& mask=(state.kurumi_active() || state.elly_active())
                    ? sprites.second->assets.transition : sprites.transition;
                if(mask[unsigned(mask_cel)*128+((y-16)/16)*4+column/8] &
                    (0x80u>>(column&7)))continue;
            }
            // Preserve the prefix ring before actor callbacks and scroll tail.
            const auto image=sprites.second && sprites.second->carpet_draw_ring && !carpet_copy
                ? (*sprites.second->carpet_draw_ring)[physical_y/16][column]
                : sprites.background.draw_image_at(column*16,y);
            const auto* source=tiles.row(image,physical_y%16);
            const auto at=size_t(y)*frame.width+32+column*16;
            for(unsigned x=0;x<16;++x) {
                frame.indices[at+x]=source[x];
                frame.pixels[at+x]=frame.colors[source[x]];
            }
        }
    }
    if(npc_active && (npc_background.kind==th04::portable::reimu::BackdropKind::tiles_and_mask || npc_background.kind==th04::portable::reimu::BackdropKind::picture_and_mask)) {
        const unsigned cel=npc_background.cel;require_view(cel<16,"NPC BB cel outside resource");
        for(unsigned row=0;row<23;++row) for(unsigned column=0;column<24;++column)
            if(sprites.second->assets.transition[cel*128+row*4+column/8]&(0x80u>>(column&7)))
                fill_rect(frame,palette,32+int(column*16),16+int(row*16),16,16,15);
    }
    if(state.yuuka5_active() && (yuuka_background.kind==th04::portable::yuuka5::BackdropKind::tiles_and_mask || yuuka_background.kind==th04::portable::yuuka5::BackdropKind::picture_and_mask)) {
        const unsigned cel=yuuka_background.cel;require_view(cel<16,"Yuuka5 BB cel outside resource");
        for(unsigned row=0;row<23;++row) for(unsigned column=0;column<24;++column)
            if(sprites.second->assets.transition[cel*128+row*4+column/8]&(0x80u>>(column&7)))
                fill_rect(frame,palette,32+int(column*16),16+int(row*16),16,16,15);
    }
    if(extra_battle)for(const auto& d:extra_background) {
        if(d.kind==2)put_opaque(frame,palette,sprites.boss_backdrop(),0,d.x,d.y);
        else if(d.kind==4)fill_rect(frame,palette,32,208,384,176,1);
        else if(d.kind==3) {
            require_view(d.x>=0 && d.x<16,"Extra BB cel outside resource");
            for(unsigned row=0;row<23;++row)for(unsigned column=0;column<24;++column)
                if(sprites.second->assets.transition[unsigned(d.x)*128+row*4+column/8]&(0x80u>>(column&7)))
                    fill_rect(frame,palette,32+int(column*16),16+int(row*16),16,16,15);
        }
    }
    if(state.yuuka6_active()) {
        using Kind=th04::portable::yuuka6::BackgroundKind;
        const auto& owner=state.yuuka6_background();unsigned color=0;
        const auto write=[&](int x,int y,std::uint8_t value) { put_indexed_pixel(frame,palette,x,y,0,0,value); };
        for(const auto& d:owner.draws()) {
            if(d.kind==Kind::color) color=d.value;
            else if(d.kind==Kind::fill) fill_rect(frame,palette,32,16,384,368,color&15);
            else if(d.kind==Kind::checkerboard) {
                for(const auto store:owner.checkerboard().stores()) for(int byte=0;byte<4;++byte) {
                    const int at=store.offset+byte;if(at<0 || at>=32000)continue;
                    for(int bit=0;bit<8;++bit) write((at*8+bit)%640,(at*8+bit)/640,store.color);
                }
            } else if(d.kind==Kind::entrance) {
                require_view(bool(sprites.second) && d.value<16,"Yuuka6 entrance BB cel outside resource");
                // Original1426 sets TDW from tile_column, then fills the ONE
                // bits. It does not use the released Stage5 CDG16 backdrop.
                for(unsigned row=0;row<23;++row) for(unsigned column=0;column<24;++column)
                    if(sprites.second->assets.transition[d.value*128+row*4+column/8]&(0x80u>>(column&7)))
                        fill_rect(frame,palette,32+int(column*16),16+int(row*16),16,16,state.boss_snapshot().tile_column&15);
            } else if(d.kind==Kind::mono) {
                require_view(d.value>=28 && d.value<128,"Yuuka6 particle pattern outside MIKO16");
                std::array<std::uint8_t,32> mask{};
                for(unsigned y=0;y<16;++y) for(unsigned x=0;x<16;++x)
                    if(sprites.items.pixel(d.value-28,x,y)) mask[y*2+x/8]|=static_cast<std::uint8_t>(128>>(x&7));
                th04::portable::yuuka6::raster_mono(mask,d.position.x,d.position.y,static_cast<std::uint8_t>(color),write);
            }
        }
    }
    }
    if(sprites.second && sprites.second->star_plane) {
        // Preserve plane-I OR against the freshly redrawn stage. These cached
        // requests do not mutate star centers when a dialog or repaint runs.
        for(const auto d:sprites.second->star_draws)
            sprites.second->star_plane->raster(d.left,d.physical_top,sprites.background.display_line(),
                [&](unsigned x,unsigned y) { return frame.indices[y*640+x]; },
                [&](unsigned x,unsigned y,std::uint8_t color) { put_indexed_pixel(frame,palette,int(x),int(y),0,0,color); });
    }
    // A dialogue can suspend after the background prefix. Its copied back
    // page remains the base for this suffix, before Bomb and actor drawing.
    if(retained_background) {
        require_view(retained_background->size()==640*400,"retained dialogue graphics extent");
        for(unsigned at=0;at<frame.indices.size();++at)if((*retained_background)[at]!=255) {
            frame.indices[at]=(*retained_background)[at];
            frame.pixels[at]=frame.colors[frame.indices[at]];
        }
    }
    if(bomb_frame.active && (bomb_frame.pixels!=bomb::Pixels::none || sprites.capture_bomb)) {
        auto& physical=sprites.bomb_work_page;
        copy_physical_page(frame.indices,physical,display_line);
        if(sprites.capture_bomb) {
            sprites.bomb_capture.before=physical;
            sprites.bomb_capture.display_line=display_line;
            sprites.bomb_capture.page=bomb_page;
            sprites.bomb_capture.palette=palette.palette;
        }
        const auto& graphics=*sprites.bombs[unsigned(playchar)];
        if(bomb_frame.pixels==bomb::Pixels::tiles)
            graphics.tiles(bomb_frame.cel,bomb_frame.scroll_line,
                playchar==application::Playchar::reimu ? 15 : 2,physical);
        else if(bomb_frame.pixels==bomb::Pixels::character)
            graphics.apply(state.bomb_effect().draws(),physical);
        if(sprites.capture_bomb)sprites.bomb_capture.after=physical;
        copy_rolled_page(physical,frame.indices,display_line);
        for(unsigned at=0;at<frame.indices.size();++at)frame.pixels[at]=frame.colors[frame.indices[at]];
    }
    const auto& shots = state.shots().snapshot();
    const auto pixels = th04::portable::motion::floor_pixel;
    if (state.boss_active() && !state.gengetsu_active() && !state.yuuka5_active() && !state.yuuka6_active()) for (const auto& draw:state.boss_draws()) {
        const auto pattern=draw.pattern_or_radius;
        if(draw.kind==orange::DrawKind::line) {
            const auto points=state.marisa_active() ? th04::portable::marisa::line_pixels({draw.left,draw.top},{draw.end_left,draw.end_top}) : th04::portable::kurumi::ray_pixels({draw.left,draw.top},{draw.end_left,draw.end_top});
            for(auto p:points)
                put_indexed_pixel(frame,palette,p.x,p.y,0,0,draw.color);
        } else if (draw.kind==orange::DrawKind::circle) {
            for (auto p:circle::raster({draw.left,draw.top},pattern,{32,16,415,383})) put_indexed_pixel(frame,palette,p.x,p.y,0,0,draw.color);
        } else if (pattern>=128 && pattern<256) {
            const auto& slot=sprites.stage_slots[pattern];require_view(slot.sheet,"Orange references an empty dynamic stage slot");
            if(state.marisa_active() && (draw.kind==orange::DrawKind::rolling_sprite || draw.kind==orange::DrawKind::white_rolling_sprite))
                th04::portable::marisa::raster_sprite(*slot.sheet,slot.image,draw.left,draw.top,draw.kind,
                    [&](int x,int y) {return frame.indices[unsigned(y)*frame.width+unsigned(x)];},
                    [&](int x,int y,std::uint8_t color) {put_indexed_pixel(frame,palette,x,y,0,0,color);});
            else if(state.mugetsu_active())
                th04::portable::yuuka5::raster_sprite(*slot.sheet,slot.image,draw.left,draw.top,
                    draw.kind==orange::DrawKind::white_sprite ? th04::portable::yuuka5::DrawKind::white_sprite : th04::portable::yuuka5::DrawKind::sprite,
                    [&](int x,int y) {return frame.indices[unsigned(y)*frame.width+unsigned(x)];},
                    [&](int x,int y,std::uint8_t color) {put_indexed_pixel(frame,palette,x,y,0,0,color);});
            else if(draw.kind==orange::DrawKind::plane_sprite || draw.kind==orange::DrawKind::rolling_sprite)
                put_reimu_sprite(frame,palette,*slot.sheet,slot.image,draw.left,draw.top,draw.kind);
            else put_sprite(frame,palette,*slot.sheet,slot.image,draw.left,draw.top,draw.kind==orange::DrawKind::white_sprite);
        }
        else if (pattern==3) put_sprite(frame,palette,sprites.explosion,0,draw.left,draw.top);
        else if (pattern>=4 && pattern<28) put_sprite(frame,palette,sprites.enemies,pattern-4,draw.left,draw.top,draw.kind==orange::DrawKind::white_rolling_sprite,draw.kind==orange::DrawKind::large_sprite ? 2 : 1);
        else if (pattern>=28 && pattern<128) put_sprite(frame,palette,sprites.items,pattern-28,draw.left,draw.top);
        else throw std::runtime_error("Orange references absent sprite");
    }
    if(state.gengetsu_active()) for(const auto& d:state.gengetsu()->draws()) {
        using Kind=th04::portable::yuuka5::DrawKind;
        const auto kind=static_cast<Kind>(d.kind);
        const auto write=[&](int x,int y,std::uint8_t color) {put_indexed_pixel(frame,palette,x,y,0,0,color);};
        const auto pixel=[&](th04::portable::motion::Point at){write(at.x,at.y,std::uint8_t(d.color&15));};
        if(kind==Kind::color || kind==Kind::disable)continue;
        if(kind==Kind::circle) {for(auto at:circle::raster({d.x,d.y},d.value))pixel(at);}
        else if(kind==Kind::disc) {for(auto at:th04::portable::yuuka5::disc_pixels({d.x,d.y},d.value))pixel(at);}
        else if(kind==Kind::rectangle) {for(auto at:th04::portable::yuuka5::rectangle_pixels({d.x,d.y},{d.end_x,d.end_y}))pixel(at);}
        else if(kind==Kind::vertical_line) {for(auto at:th04::portable::yuuka5::vertical_line_pixels(d.x,d.y,d.end_y))pixel(at);}
        else {
            const sprite::Sheet* sheet=nullptr;unsigned image=0;
            if(d.value>=128 && d.value<256) {const auto slot=sprites.stage_slots[d.value];sheet=slot.sheet;image=slot.image;}
            else if(d.value==3)sheet=&sprites.explosion;
            else if(d.value>=4 && d.value<28){sheet=&sprites.enemies;image=d.value-4;}
            else if(d.value>=28 && d.value<128){sheet=&sprites.items;image=d.value-28;}
            require_view(sheet,"Gengetsu references absent sprite");
            if(d.kind==11)th04::portable::wave::raster(*sheet,image,d.x,d.y,d.wavelength,d.amplitude,d.phase,write);
            else if(kind==Kind::large_sprite || kind==Kind::tiny_sprite)
                put_sprite(frame,palette,*sheet,image,d.x,d.y,false,kind==Kind::large_sprite ? 2 : 1);
            else th04::portable::yuuka5::raster_sprite(*sheet,image,d.x,d.y,kind,
                [&](int x,int y){return frame.indices[unsigned(y)*frame.width+unsigned(x)];},write);
        }
    }
    if(state.yuuka5_active()) for(const auto& d:state.yuuka5()->draws()) {
        using Kind=th04::portable::yuuka5::DrawKind;
        const auto pixel=[&](th04::portable::motion::Point at) { put_indexed_pixel(frame,palette,at.x,at.y,0,0,static_cast<std::uint8_t>(d.color&15)); };
        if(d.kind==Kind::color || d.kind==Kind::disable) continue;
        if(d.kind==Kind::circle) { for(auto at:circle::raster({d.x,d.y},d.value)) pixel(at); }
        else if(d.kind==Kind::disc) { for(auto at:th04::portable::yuuka5::disc_pixels({d.x,d.y},d.value)) pixel(at); }
        else if(d.kind==Kind::rectangle) { for(auto at:th04::portable::yuuka5::rectangle_pixels({d.x,d.y},{d.end_x,d.end_y})) pixel(at); }
        else if(d.kind==Kind::vertical_line) { for(auto at:th04::portable::yuuka5::vertical_line_pixels(d.x,d.y,d.end_y)) pixel(at); }
        else {
            const sprite::Sheet* sheet=nullptr;unsigned image=0;
            if(d.value>=128 && d.value<256) { const auto slot=sprites.stage_slots[d.value];sheet=slot.sheet;image=slot.image; }
            else if(d.value==3) sheet=&sprites.explosion;
            else if(d.value>=4 && d.value<28) {sheet=&sprites.enemies;image=d.value-4;}
            else if(d.value>=28 && d.value<128) {sheet=&sprites.items;image=d.value-28;}
            require_view(sheet,"Yuuka5 references absent sprite");
            if(d.kind==Kind::large_sprite || d.kind==Kind::tiny_sprite)
                put_sprite(frame,palette,*sheet,image,d.x,d.y,false,d.kind==Kind::large_sprite ? 2 : 1);
            else {
                // In defeat this resolves4..11 to32x32 MIKO32, not entrance128.
                th04::portable::yuuka5::raster_sprite(*sheet,image,d.x,d.y,d.kind,
                    [&](int x,int y) {return frame.indices[unsigned(y)*frame.width+unsigned(x)];},
                    [&](int x,int y,std::uint8_t color) {put_indexed_pixel(frame,palette,x,y,0,0,color);});
            }
        }
    }
    if(state.yuuka6_active()) for(const auto& d:state.yuuka6_foreground().draws()) {
        using Kind=th04::portable::yuuka6::DrawKind;
        const auto pixel=[&](th04::portable::motion::Point at) { put_indexed_pixel(frame,palette,at.x,at.y,0,0,static_cast<std::uint8_t>(d.color&15)); };
        if(d.kind==Kind::color || d.kind==Kind::mode || d.kind==Kind::disable) continue;
        if(d.kind==Kind::circle) { for(auto at:circle::raster({d.x,d.y},d.value)) pixel(at); }
        else if(d.kind==Kind::disc) { for(auto at:th04::portable::yuuka5::disc_pixels({d.x,d.y},d.value)) pixel(at); }
        else if(d.kind==Kind::rectangle) { for(auto at:th04::portable::yuuka5::rectangle_pixels({d.x,d.y},{d.end_x,d.end_y})) pixel(at); }
        else if(d.kind==Kind::vertical_line) { for(auto at:th04::portable::yuuka5::vertical_line_pixels(d.x,d.y,d.end_y)) pixel(at); }
        else {
            const sprite::Sheet* sheet=nullptr;unsigned image=0;
            if(d.value>=128 && d.value<256) { const auto slot=sprites.stage_slots[d.value];sheet=slot.sheet;image=slot.image; }
            else if(d.value==3) sheet=&sprites.explosion;
            else if(d.value>=4 && d.value<28) {sheet=&sprites.enemies;image=d.value-4;}
            else if(d.value>=28 && d.value<128) {sheet=&sprites.items;image=d.value-28;}
            require_view(sheet,"Yuuka6 references absent sprite");
            if(d.kind==Kind::large_sprite || d.kind==Kind::tiny_sprite)
                put_sprite(frame,palette,*sheet,image,d.x,d.y,false,d.kind==Kind::large_sprite ? 2 : 1);
            else th04::portable::yuuka6::raster_sprite(*sheet,image,d.x,d.y,d.kind,
                [&](int x,int y) {return frame.indices[unsigned(y)*frame.width+unsigned(x)];},
                [&](int x,int y,std::uint8_t value) {put_indexed_pixel(frame,palette,x,y,0,0,value);});
        }
    }
    if (state.midboss_state().active) for (const auto& draw:state.midboss_draws()) {
        if (draw.pattern>=128) {
            require_view(draw.pattern<256,"midboss pattern outside stage bank");
            const auto& slot=sprites.stage_slots[draw.pattern];require_view(slot.sheet,"midboss references absent stage sprite");
            put_sprite(frame,palette,*slot.sheet,slot.image,draw.left,draw.top,draw.white);
        } else {
            require_view(draw.pattern>=4 && draw.pattern<28,"midboss references absent defeat sprite");
            put_sprite(frame,palette,sprites.enemies,draw.pattern-4,draw.left,draw.top,draw.white);
        }
    }
    for (const auto& draw:state.enemies().render_sprites()) {
        if (!draw.visible) continue;
        if (draw.pattern>=4 && draw.pattern<28) {
            put_sprite(frame,palette,sprites.enemies,draw.pattern-4,
                       16+pixels(draw.position.x),pixels(draw.position.y),draw.white);
        } else if (draw.pattern>=128) {
            const auto& slot=sprites.stage_slots[draw.pattern];require_view(slot.sheet,"enemy references absent stage sprite");
            put_sprite(frame,palette,*slot.sheet,slot.image,
                       16+pixels(draw.position.x),pixels(draw.position.y),draw.white);
        } else throw std::runtime_error("enemy references unsupported sprite sheet");
    }
    if (shots.laser.time > 32) {
        // MAIN 0AAF:3704 renders with stage_frame_mod2 before the update
        // tail increments it. State::frames() already includes that tail.
        const auto laser_color=8u+((state.frames()-1u)&1u);
        const auto dots = shots.laser.dots();
        const auto bottom = shots.laser.bottom.current;
        for (int side : {-24,24}) {
            const int left = 32+pixels(bottom.x)+side-4;
            for (int y=0;y<pixels(bottom.y);++y) for (unsigned x=0;x<8;++x) {
                if (dots & (0x80u >> x)) {
                    put_indexed_pixel(frame,palette,left,16,x,unsigned(y),laser_color);
                }
            }
        }
    }
    // Target shots_render draws the highest slot first, with the laser
    // underneath. Convert global patterns into the original MIKO16 sheet.
    for (unsigned i=shot::pool_size;i-- > 0;) {
        const auto& entity = shots.entities[i];
        if (entity.flag==shot::free || entity.flag>=shot::remove) continue;
        const auto pattern = static_cast<std::uint8_t>(entity.pattern+
            (entity.flag==shot::alive ? entity.age&1u : 0u));
        require_view(pattern>=28 && pattern<128,"shot references absent MIKO16 pattern");
        const auto point=motion_history && entity.flag==shot::alive
            ? RenderMotion::at(entity.position,motion_history->shots[i],progress) : entity.position.current;
        put_sprite(frame,palette,sprites.items,pattern-28,32+pixels(point.x)-8,16+pixels(point.y)-8);
    }
    for(const auto& draw:state.player_draws()) {
        const sprite::Sheet* sheet=playchar==application::Playchar::reimu ? &sprites.reimu : &sprites.marisa;
        unsigned image=draw.pattern;
        if(draw.kind==player::RenderKind::option) {sheet=&sprites.items;image=draw.pattern-28;}
        else if(draw.pattern==3) {sheet=&sprites.explosion;image=0;}
        for(unsigned y=0;y<sheet->height();++y)for(unsigned x=0;x<sheet->width();++x) {
            auto color=sheet->pixel(image,x,y);if(!color)continue;
            if(draw.kind==player::RenderKind::white)color=15;
            const auto row=(unsigned(draw.top)+y+400-sprites.background.display_line())%400;
            put_indexed_pixel(frame,palette,draw.left,int(row),x,0,color);
        }
    }
    for (const auto& point:state.gathers().points()) {
        const int left=28+pixels(point.position.x),top=12+pixels(point.position.y);
        for (unsigned y=0;y<8;++y) for (unsigned x=0;x<8;++x) {
            if (gather::pixel(x,y)) put_indexed_pixel(frame,palette,left,top,x,y,point.color);
        }
    }
    for (const auto& entity:state.sparks().snapshot().entities) {
        if (entity.flag!=1) continue;
        const int left=28+pixels(entity.center.current.x),top=12+pixels(entity.center.current.y);
        for (unsigned y=0;y<8;++y) for (unsigned x=0;x<8;++x) {
            if (spark::pixel(entity.age&7u,x,y)) put_indexed_pixel(frame,palette,left,top,x,y,12);
        }
    }
    // MAIN items_render calls the white spawn-splash dots before item sprites.
    for(const auto dot:state.items().splashes().dots())
        put_indexed_pixel(frame,palette,dot.x,dot.y,0,0,15);
    const auto& items=state.items().entities();
    for(unsigned i=0;i<items.size();++i) {
        const auto& entity=items[i];
        if (entity.flag != item::Flag::alive) continue;
        const auto point=motion_history
            ? RenderMotion::at(entity.position,motion_history->items[i],progress) : entity.position.current;
        const int x = point.x >= 0 ? point.x / 16 : -((-int(point.x) + 15) / 16);
        const int y = point.y >= 0 ? point.y / 16 : -((-int(point.y) + 15) / 16);
        // 3 player + 1 death + 24 MIKO32 patterns put MIKO16 at global
        // slot 28. IT_POWER is global slot 44, hence local index 16.
        put_sprite(frame, palette, sprites.items,
                   16u + static_cast<unsigned>(entity.type), 32 + x - 8, 16 + y - 8);
    }
    for(const auto& draw:state.point_numbers().draws())
        th04::portable::pointnum::raster(sprites.point_number_font,draw,
            [&](int x,int y,std::uint8_t color) {
                const int visible=(y+400-int(display_line))%400;
                put_indexed_pixel(frame,palette,x,visible,0,0,color);
            });
    // Draw the halo in RGB before bullets, which keep their original colors and silhouettes.
    if(focus && focus->halo_opacity()) {
        const auto p=state.player().position().current;
        draw_focus_halo(frame,32+pixels(p.x),16+pixels(p.y),*focus);
    }
    // Original foreground order puts enemy bullets after player and items.
    const auto& bullets=state.bullets().snapshot();
    const bool normal_pellets=!state.bullet_render_clear() && !state.bullet_render_zap();
    if(show_graze && !state.life().miss_time && !state.life().respawn_time) {
        const auto area=bullet::graze_area(state.player().position().current);
        const auto ceil16=[&](int v){return -pixels(-v);};
        const int x0=32+ceil16(area.left),x1=32+pixels(area.right);
        const int y0=16+ceil16(area.top),y1=16+pixels(area.bottom);
        for(int y=std::max(16,y0);y<=std::min(383,y1);++y)for(int x=std::max(32,x0);x<=std::min(415,x1);++x) {
            auto& rgb=frame.pixels[y*640+x];
            const bool edge=x==x0 || x==x1 || y==y0 || y==y1;
            const auto strength=edge ? 4u : 2u;
            const auto tint=[&](unsigned shift,unsigned target){return ((((rgb>>shift)&255u)*(8u-strength)+target*strength)/8u)<<shift;};
            rgb=0xff000000u|tint(16,218)|tint(8,195)|tint(0,255);
        }
    }
    const auto bullet_position=[&](const bullet::Entity& entity,unsigned index) {
        return motion_history && normal_pellets && RenderMotion::flying(entity)
            ? RenderMotion::at(entity.position,motion_history->bullets[index],progress) : entity.position.current;
    };
    for (unsigned index=bullet::pool_size;index;) {
        --index;const auto& b=bullets.entities[index];if (b.flag!=1) continue;
        if(index<bullet::pellet_count && normal_pellets) continue;
        frame.tint_grazed_bullet=show_graze && normal_pellets && b.phase==bullet::Phase::grazed;
        const auto p=bullet_position(b,index);
        if (index<bullet::pellet_count || b.phase<=bullet::Phase::cloud_backward) {
            if (b.pattern < 20) {
                const sprite::Sheet* raw = b.pattern < 3 ?
                    (playchar == application::Playchar::reimu ? &sprites.reimu : &sprites.marisa) :
                    (b.pattern == 3 ? &sprites.explosion : &sprites.enemies);
                const auto image = b.pattern < 3 ? b.pattern : (b.pattern == 3 ? 0 : b.pattern - 4);
                sprite::raster_unconverted_tiny16(*raw,image,[&](unsigned x,unsigned y,std::uint8_t color) {
                    put_indexed_pixel(frame,palette,24+pixels(p.x),8+pixels(p.y),x,y,color);
                });
                continue;
            }
            if(!(b.pattern>=28 && unsigned(b.pattern-28)<sprites.items.count()))throw std::runtime_error("bullet references absent 16px sprite: pattern="+std::to_string(b.pattern)+" slot="+std::to_string(index)+" phase="+std::to_string(unsigned(b.phase))+" movement="+std::to_string(unsigned(b.movement))+" clear="+std::to_string(bullets.clear_time)+" zap="+std::to_string(bullets.zap_frame)+" frame="+std::to_string(state.frames()));
            put_sprite(frame,palette,sprites.items,b.pattern-28,24+pixels(p.x),8+pixels(p.y));
        } else if (p.x>=0 && p.x<6144 && p.y>=0 && p.y<5888) {
            const bool blue=b.pattern==54 || b.pattern==55 || b.pattern==57 || (b.pattern>=76 && b.pattern<92);
            const unsigned pattern=(blue ? 19 : 23)+unsigned(b.phase)/4;
            put_sprite(frame,palette,sprites.enemies,pattern-4,16+pixels(p.x),pixels(p.y));
        }
    }
    // MAIN 0AAF:81F5 calls the complete white pass before the purple
    // pass. Cache their immutable masks without interleaving the passes.
    static constexpr unsigned pellet_colors[]{15,9};
    static const auto pellet_masks=[] {
        std::array<std::vector<unsigned>,2> masks;
        for(unsigned pass=0;pass<2;++pass)
            for(unsigned at=0;at<64;++at)
                if(bullet::pellet_pixel(at%8,at/8)==pellet_colors[pass])masks[pass].push_back(at);
        return masks;
    }();
    if(normal_pellets) for(unsigned pass=0;pass<2;++pass) {
        for(unsigned index=bullet::pellet_count;index;) {
            const auto& b=bullets.entities[--index];
            if(b.flag!=1 || !bullets.pellet_visible[index]) continue;
            const auto p=bullet_position(b,index);
            const int left=28+pixels(p.x),top=12+pixels(p.y);
            frame.tint_grazed_bullet=show_graze && b.phase==bullet::Phase::grazed;
            for(const auto at:pellet_masks[pass])
                put_indexed_pixel(frame,palette,left,top,at%8,at/8,pellet_colors[pass]);
        }
    }
    frame.tint_grazed_bullet=false;
    for (const auto& e:state.circles().snapshot().entities) {
        if (e.flag!=1) continue;
        for (auto p:circle::raster(e.center,static_cast<std::uint16_t>(e.radius)))
            put_indexed_pixel(frame,palette,p.x,p.y,0,0,state.circles().snapshot().color);
    }
    sprites.title_dissolve.raster(state.title_draws(),display_line,[&](unsigned x,unsigned y,std::uint8_t color) {
        put_indexed_pixel(frame,palette,int(x),int(y),0,0,color);
    });
    const auto shake=state.playfield_shift();
    if(shake.x || shake.y) {
        playfield::move(frame.indices,display_line,shake);
        playfield::move(frame.pixels,display_line,shake);
    }
    if(bomb_frame.active) {
        copy_physical_page(frame.indices,sprites.bomb_pages[bomb_page],display_line);
        if(sprites.capture_bomb) {
            sprites.bomb_capture.final=sprites.bomb_pages[bomb_page];
            sprites.bomb_capture.rgb.resize(640*400*3);
            for(unsigned at=0;at<frame.pixels.size();++at) {
                const auto color=frame.pixels[at];
                sprites.bomb_capture.rgb[at*3]=std::uint8_t(color>>16);
                sprites.bomb_capture.rgb[at*3+1]=std::uint8_t(color>>8);
                sprites.bomb_capture.rgb[at*3+2]=std::uint8_t(color);
            }
        }
    }
    return frame;
}

registration::TextPlane main_text_plane(const gameplay::State& state,unsigned demo_number=0,bool show_intro=true) {
    auto text=state.hud_text_plane();
    if(!demo_number && !show_intro && state.overlay().callback==transition::Callback::enter) {
        for(int row=1;row<24;++row)for(int col=4;col<52;++col)text.put_character(col,row,32,0xe1);
    }
    if(demo_number && state.overlay().callback==th04::portable::transition::Callback::titles) {
        // Original MAIN_01_TEXT0AAF:62B3 writes these nine gaiji at18,12
        // after the enter timer reaches72. Keep yellow/blink TRAM attribute.
        constexpr unsigned char label[]{0xad,0xae,0xb6,0xb8,2,0xb9,0xb5,0xaa,0xc2};
        for(unsigned i=0;i<sizeof(label);++i)text.put(18+int(i)*2,12,label[i],0xc3);
    }
    return text;
}
void put_main_text(Frame& frame,const MainSprites& sprites,const gameplay::State& state,unsigned demo_number,bool blink_visible,bool show_intro=true) {
    main_text_plane(state,demo_number,show_intro).overlay(frame.pixels,sprites.gaiji,sprites.font,blink_visible);
}

class DialogScene {
public:
    DialogScene(MainSprites& sprites,dialog::Script& script,const Frame& frame,unsigned character,sound::ActionSink audio={},std::function<void()> palette_loaded={})
        : sprites_(sprites),script_(script),character_(character),audio_(std::move(audio)),palette_loaded_(std::move(palette_loaded)),indices_(640*400,255) {
        require_view(sprites_.font.present(),"Dialog requires --font-bmp FILE or a local FREECG98.bmp");
        for(unsigned y=0;y<400;++y) for(unsigned x=0;x<640;++x) {
            const auto pixel=frame.pixels[y*640+x];
            if(pixel==0xff000000u && (x<32 || x>=416 || y<16 || y>=384)) continue;
            if(!frame.indices.empty()) { indices_[y*640+x]=frame.indices[y*640+x];continue; }
            bool found=false;
            for(unsigned color=0;color<16;++color) if(pixel==palette_color(sprites_.palette,color)) { indices_[y*640+x]=static_cast<std::uint8_t>(color);found=true;break; }
            require_view(found,"dialog snapshot pixel is outside the active palette");
        }
    }
    void advance(std::uint16_t held) {
        if(intro_<36) {
            boxes(intro_/12);++intro_;
            if(intro_==36) { back_=indices_;script_.begin(); }
            return;
        }
        script_.advance(held,[&](const dialog::Event& event) { events_.push_back(event);apply(event); });
    }
    void advance_sampled(const pc98_input::Poll& poll) {
        if(intro_<36) {
            boxes(intro_/12);++intro_;
            if(intro_==36){back_=indices_;script_.begin();}
            return; // The final box tile still waits its twelfth refresh.
        }
        script_.advance_sampled(poll,[&](const dialog::Event& event){events_.push_back(event);apply(event);});
    }
    // dialog_pre copies this page before portraits modify the visible front.
    const Bytes& copied_background() const { return back_; }
    bool finished() const { return intro_==36 && script_.status()==dialog::Status::stopped; }
    dialog::Status status() const { return intro_==36 ? script_.status() : dialog::Status::delay; }
    unsigned glyph_count() const { return static_cast<unsigned>(glyphs_.size()); }
    const std::vector<dialog::Event>& events() const { return events_; }
    bool boss_portrait_visible() const {
        return std::any_of(events_.begin(),events_.end(),[](const dialog::Event& e) {
            return e.kind==dialog::Kind::face && e.a==288;
        });
    }
    Frame render() const {
        Frame frame{640,400,std::vector<std::uint32_t>(640*400,0xff000000u)};
        PiImage palette=sprites_.palette;
        palette.palette=th04::portable::pc98_palette::shown_palette(palette.palette,script_.tone());
        const auto colors=palette_colors(palette);
        for(unsigned i=0;i<indices_.size();++i) if(indices_[i]!=255) frame.pixels[i]=colors[indices_[i]];
        // PC-98 TRAM text is a separate layer and does not follow the analog
        // graphics palette fade. All script text/gaiji uses TX_WHITE.
        for(const auto& glyph:glyphs_) for(unsigned y=0;y<16;++y) for(unsigned x=0;x<16;++x) {
            bool set=false;
            if(glyph.kind==dialog::Kind::text) set=sprites_.font.pixel(static_cast<std::uint16_t>(glyph.c),x,y);
            else {
                const auto& bytes=sprites_.gaiji;
                const unsigned base=32u+unsigned(bytes.at(28))+(unsigned(bytes.at(29))<<8);
                if(glyph.c>=0 && glyph.c<256) set=(bytes.at(base+unsigned(glyph.c)*32+y*2+x/8)&(0x80u>>(x&7)))!=0;
            }
            if(set && glyph.a+int(x)>=0 && glyph.a+int(x)<640 && glyph.b+int(y)>=0 && glyph.b+int(y)<400)
                frame.pixels[unsigned(glyph.b+int(y))*640+unsigned(glyph.a+int(x))]=0xffffffffu;
        }
        return frame;
    }
private:
    void pixel(int x,int y,unsigned color) { if(x>=0 && x<640 && y>=0 && y<400) indices_[unsigned(y)*640+unsigned(x)]=static_cast<std::uint8_t>(color); }
    void boxes(unsigned density) {
        for(auto origin:{std::pair<int,int>{48,192},{80,320}}) for(unsigned y=0;y<48;++y) for(unsigned x=0;x<320;++x)
            if(((x-y)&3u)<=density) pixel(origin.first+int(x),origin.second+int(y),1);
    }
    void apply(const dialog::Event& e) {
        switch(e.kind) {
        case dialog::Kind::box:
            glyphs_.erase(std::remove_if(glyphs_.begin(),glyphs_.end(),[&](const dialog::Event& glyph) { return glyph.a>=e.a && glyph.a<e.a+240 && glyph.b>=e.b && glyph.b<e.b+48; }),glyphs_.end());break;
        case dialog::Kind::text:case dialog::Kind::gaiji:glyphs_.push_back(e);break;
        case dialog::Kind::face_clear: {
            for(unsigned y=0;y<128;++y) for(unsigned x=0;x<128;++x) pixel(e.a+int(x),e.b+int(y),back_.at(unsigned(e.b+int(y))*640+unsigned(e.a+int(x))));
            break;
        }
        case dialog::Kind::face: {
            const auto& sheet=e.a==32 ? (character_ ? sprites_.marisa_faces : sprites_.reimu_faces) : sprites_.boss_portraits();
            const unsigned image=static_cast<unsigned>(e.c-(e.a==32 ? 2 : 8));
            require_view(image<sheet.image_count,"dialog references absent portrait");
            sprites_.require_cdg((e.a==32 ? 2u : 8u)+image);
            for(unsigned y=0;y<128;++y) for(unsigned x=0;x<128;++x) if(sheet.bit(image,0,x,y)) {
                unsigned color=0;for(unsigned plane=0;plane<4;++plane) if(sheet.bit(image,plane+1,x,y)) color|=1u<<plane;
                pixel(e.a+int(x),e.b+int(y),color);
            }break;
        }
        case dialog::Kind::sprite: {
            require_view(e.c>=128 && e.c<256,"dialog sprite is outside the current stage bank");const auto& slot=sprites_.stage_slots[unsigned(e.c)];require_view(slot.sheet,"dialog references absent sprite");
            for(unsigned y=0;y<slot.sheet->height();++y) for(unsigned x=0;x<slot.sheet->width();++x) {
                const auto color=slot.sheet->pixel(slot.image,x,y);if(color) pixel(e.a+int(x),(e.b+int(y))%400,color);
            }break;
        }
        case dialog::Kind::bgm_load:if(audio_)audio_({sound::ActionKind::load,std::uint16_t(e.a),e.name});break;
        case dialog::Kind::bgm_control:if(audio_)audio_({sound::ActionKind::command,std::uint16_t(e.a),{}});break;
        case dialog::Kind::se_force:if(audio_)audio_({sound::ActionKind::force,std::uint16_t(e.a),{}});break;
        case dialog::Kind::clean:sprites_.clean_stage();break;
        case dialog::Kind::sprite_load:
            if(sprites_.load_dialog_sprites(e.name) && palette_loaded_)palette_loaded_();
            break;
        case dialog::Kind::cdg_free:sprites_.free_cdg(static_cast<unsigned>(e.a));break;
        default:break; // Timing/palette is Script-owned; audio/overlay requests are retained.
        }
    }
    MainSprites& sprites_;dialog::Script& script_;unsigned character_,intro_=0;
    sound::ActionSink audio_;
    std::function<void()> palette_loaded_;
    Bytes indices_,back_;std::vector<dialog::Event> glyphs_,events_;
};

class FrontEnd {
public:
    FrontEnd(
        const PiImage& title_background, const CdgSheet& numerals,
        const CdgSheet& labels, const CdgSheet& cursors,
        const PiImage& selection_background, const CdgSheet& portraits,
        const MainAssets* main_assets = nullptr,
        gameplay::Mode mode=gameplay::Mode::ordinary
    ) : title_background_(title_background), numerals_(numerals), labels_(labels),
        cursors_(cursors), selection_background_(selection_background),
        portraits_(portraits), menu_font_(main_assets ? main_assets->font_bitmap : Bytes{}),
        pause_font_(main_assets ? main_assets->pause_font_bitmap : Bytes{}),
        patch_labels_(main_assets && !main_assets->menu_labels.empty() ? std::make_optional<CdgSheet>(main_assets->menu_labels) : std::nullopt), frame_(render()) {
        assets_=main_assets;mode_=mode;
        const auto resident=assets_ && assets_->pmd_profile ?
            std::make_shared<sound::ResidentPmd>(*assets_->pmd_profile) : nullptr;
        sound_timeline_=std::make_unique<sound::Timeline>(
            [this](const std::string& name)->std::optional<sound::Bytes> {
                if(assets_) {
                    auto upper=name;for(auto& c:upper)if(c>='a' && c<='z')c=char(c-'a'+'A');
                    const auto found=assets_->sound_resources.find(upper);
                    if(found!=assets_->sound_resources.end())return found->second;
                }
                if(name=="miko.efs" && assets_ && !assets_->main_effects.empty())return assets_->main_effects;
                return std::nullopt;
            },[this](const sound::SceneEvent& e) {
                if(e.kind==sound::SceneKind::enter)sound_=sound_timeline_->runtime();
                if(e.kind==sound::SceneKind::leave)sound_.reset();
                if(e.kind==sound::SceneKind::action && e.program==application::Program::main && sound_observer_)
                    sound_observer_(e.action);
                if(sound_scene_observer_)sound_scene_observer_(e);
            },[this](application::Program p,std::uint32_t generation,const std::vector<std::int16_t>& values) {
                if(p==application::Program::main && sound_samples_)sound_samples_(values);
                if(sound_scene_samples_)sound_scene_samples_(p,generation,values);
                if(audio_output_ && !sound_timeline_->resident())audio_output_->mono(values);
            },resident,[this](auto p,auto g,const auto& values){
                if(sound_stereo_samples_)sound_stereo_samples_(p,g,values);
                if(audio_output_)audio_output_->stereo(values);
            });
        if(mode_==gameplay::Mode::actor_control)std::cout<<"MAIN fixture mode=actor-control (hit consumption disabled)\n";
        if(assets_) {
            startup_clock_.advance(assets_->display_elapsed_ns);
            text_refreshes_+=assets_->display_elapsed_ns/std::uint64_t(frame_period.count());
            text_work_remainder_ns_=assets_->display_elapsed_ns%std::uint64_t(frame_period.count());
            for(const auto& work:assets_->installed_work)advance_work(work);
        }
        if (main_assets && !main_assets->reimu.empty()) {
            sprites_ = std::make_unique<MainSprites>(*main_assets);
        }
    }

    void enable_audio_output(audio::Factory factory=[] {return audio::platform_device();}) {
        require_view(assets_ && !audio_output_,"audio output requires one application owner");
        audio_output_=std::make_unique<audio::Output>(assets_->muted,std::move(factory),
            [](const std::string& message){std::cerr<<"Audio output disabled: "<<message<<'\n';});
    }
    const audio::Statistics& audio_statistics() const {return audio_output_->statistics();}
    void enable_ending() { enable_stage6();continue_ending_=true; }
    void enable_staff_roll() { enable_ending();continue_staff_=true; }
    void enable_verdict() { enable_staff_roll();continue_verdict_=true; }
    void enable_congratulations() { enable_verdict();continue_congratulations_=true; }
    void enable_registration() {
        require_view(assets_ && !assets_->registration.numerals.empty(),"registration assets missing");
        const auto directory=assets_->save_directory.empty() ?
            score_file::HostStore::default_directory() : std::filesystem::path(assets_->save_directory);
        if(assets_->full_startup)pending_op_scores_=true;
        else score_store_=std::make_unique<score_file::HostStore>(directory);
        if(!setup_ && !assets_->full_startup)read_op_scores();
        if(assets_->full_startup)ensure_op_sound();
        frame_=render();
        enable_congratulations();continue_registration_=true;
    }
    void enable_configuration() {
        require_view(assets_ && application_.program()==application::Program::op,"configuration requires OP assets");
        const auto directory=assets_->save_directory.empty() ? score_file::HostStore::default_directory() : std::filesystem::path(assets_->save_directory);
        configuration_store_=std::make_unique<th04::portable::configuration::HostStore>(directory);
        application_.apply_options(configuration_store_->options());
        menu_=menu::State(menu_.extra_unlocked(),configuration_store_->options(),configuration_store_->language(),configuration_store_->visual());frame_=render();
        if(configuration_store_->setup_required())begin_setup();
    }
    void close_window() {
        if(screen_==Screen::practice_setup)save_practice_preferences();
        if(application_.program()==application::Program::op) {
            application_.apply_options(menu_.options());save_configuration(true);
            application_.exit_from_op();
            release_sound();
        }
    }
    const th04::portable::op_setup::Scene* setup_scene() const {return setup_.get();}
    void set_setup_observer(th04::portable::op_setup::Sink sink) {setup_observer_=std::move(sink);}
    const registration::Scene* registration_scene() const {
        return extra_route_ ? extra_route_->registration_scene() : score_route_ ? score_route_->registration_scene() : registration_.get();
    }
    void enable_bomb_capture() {require_view(bool(sprites_),"Bomb capture needs MAIN assets");sprites_->capture_bomb=true;}
    const BombCapture& bomb_capture() const {return sprites_->bomb_capture;}
    const maine::ScoreRoute* score_route() const {return score_route_.get();}
    const maine::ExtraRoute* extra_route() const {return extra_route_.get();}
    const std::vector<maine::ExtraBoundary>& last_extra_boundaries() const {return last_extra_boundaries_;}
    // Retained v1307 component replay stops at the process request. Ordinary
    // GUI and score-route fixtures always consume that request.
    void retain_gameover_handoff_for_control() {gameover_handoff_control_=true;}
    // Explicit headless child-scene fixture. This publishes seeded run state
    // through the real process owner; it is not a natural gameplay route.
    void seed_registration_fixture(unsigned character,unsigned rank,unsigned mode) {
        require_view(continue_registration_ && application_.program()==application::Program::op,
                     "registration fixture requires fresh OP");
        menu::Options options;options.rank=std::uint8_t(rank==4 ? 1 : rank);options.turbo=mode!=2;
        application_.apply_options(options);
        for(unsigned i=0;i<318;++i)application_.advance_op_menu_frame();
        if(rank==4)application_.start_extra(application::Playchar(character),application::ShotType(character));
        else {
            application_.start_normal(application::Playchar(character),application::ShotType(character));
            for(unsigned stage=0;stage<5;++stage)application_.advance_main_stage();
        }
        application::RunStatistics statistics;statistics.score_digits[6]=1;
        application_.finish_main(statistics,rank==4 ? application::EndSequence::extra : application::EndSequence::good);
        begin_registration(0,2);
        frame_=render();
    }
    // Explicit muted, traced inspection entry; normal launches never seed a run.
    void seed_ui_window(const std::string& scene) {
        require_view(assets_ && assets_->muted && !assets_->window_trace.empty(),
                     "UI inspection requires a muted traced window");
        startup_.reset();startup_renderer_.reset();setup_.reset();setup_renderer_.reset();
        score_store_=std::make_unique<score_file::HostStore>(assets_->save_directory);pending_op_scores_=false;
        if(scene=="registration")seed_registration_fixture(0,1,0);
        else if(scene=="stage4-midboss") {
            const auto visual=menu_.visual();
            menu::Options options;
            options.rank=3;
            menu_=menu::State(menu_.extra_unlocked(),options,menu_.language(),visual);
            practice_character_=application::Playchar::marisa;
            practice_shot_=application::ShotType::b;
            practice::Settings settings;
            settings.lives=14;
            settings.power=128;
            settings.fixed_seed=true;
            settings.seed=429;
            start_practice({3,practice::TargetKind::midboss,5600},settings);
            require_view(live_main(),"Stage 4 inspection fixture did not start");
            repaint();
        } else if(scene=="replay") {
            require_view(!assets_->save_directory.empty() && !assets_->replay_directory.empty(),
                         "Traced replay fixture requires explicit save and replay directories");
            const auto files=native_replay::list(assets_->replay_directory);
            require_view(files.size()==1,"Traced replay fixture expects one recording");
            auto tape=native_replay::load(files.front());
            require_view(tape.assets==assets_->replay_assets && tape.steps.size()>2500,"Traced replay fixture differs or is too short");
            enable_stage_eyecatch(false);
            const auto first=tape.steps.size()-800; // Include the dense ending and the defeat animation.
            begin_replay(std::move(tape));
            for(unsigned i=0;i<40100 && practice_building_;++i)advance(0,false,false);
            while(playback_ && replay_step_<first)advance_replay(false);
            require_view(playback_ && replay_step_==first,"Traced replay could not seek to its sample");
            frame_=render();
        } else {
            require_view(scene=="ending","unknown UI inspection scene");
            menu::Options options;options.rank=1;application_.apply_options(options);
            for(unsigned i=0;i<318;++i)application_.advance_op_menu_frame();
            application_.start_normal(application::Playchar::reimu,application::ShotType::a);
            for(unsigned i=0;i<5;++i)application_.advance_main_stage();
            application::RunStatistics statistics;statistics.score_digits[6]=1;
            ending_=std::make_unique<maine::Ending>(application_,statistics,application::EndSequence::good,
                assets_->ending,[] {},false,sound_timeline_.get(),&startup_clock_);
            // The fixture starts at MAINE; MAIN graphics were deliberately not
            // constructed. Complete its existing fade clock without presenting.
            for(unsigned i=0;i<300 && ending_->phase()==maine::Phase::main_fade;++i)
                ending_->advance_elapsed(std::uint64_t(frame_period.count()),[]{return std::uint16_t(0);});
            require_view(ending_->phase()==maine::Phase::cutscene,"UI fixture did not enter Ending");
            screen_=Screen::maine;frame_=render();
        }
    }
    // Retained test adapter supplies Extra unlock/availability. Resident seeds,
    // resource installation and MAIN initialization use the ordinary path.
    void unlock_extra_for_control() {extra_selection_control_=true;menu_=menu::State(true,menu_.options(),menu_.language());}
    const op_score::State& op_scores() const {return op_scores_;}
    void retain_gengetsu_gate_for_control() {gengetsu_gate_control_=true;}
    void retain_extra_final_gate_for_control() {extra_final_gate_control_=true;}
    void retain_extra_gate_for_control() {extra_gate_control_=true;}
    bool gengetsu_dialog_pending() const {return main_ && main_->gengetsu_dialog_pending();}
    bool gengetsu_resources_valid() const {
        if(!sprites_->second || loaded_stage_!=6 || sprites_->stage_end!=138 || extra_dialog_resources_.calls()!=2 ||
           !gengetsu_pre_finished_ || sprites_->boss_portraits().image_count!=1 || sprites_->cdg_released[0] || sprites_->cdg_released[16])return false;
        for(unsigned i=128;i<136;++i){const auto slot=sprites_->stage_slots[i];if(!slot.sheet || slot.sheet->width()!=48 || slot.sheet->height()!=96)return false;}
        for(unsigned i=136;i<138;++i)if(!sprites_->stage_slots[i].sheet)return false;
        for(unsigned i=138;i<256;++i)if(sprites_->stage_slots[i].sheet)return false;
        for(unsigned i=2;i<8;++i)if(!sprites_->cdg_released[i])return false;
        return !sprites_->cdg_released[8] && sprites_->cdg_released[9] && sprites_->cdg_released[10] &&
            sprites_->second->assets.transition==assets_->gengetsu_transition;
    }
    bool mugetsu_resources_valid() const {
        if(!sprites_->second || loaded_stage_!=6 || sprites_->stage_end!=138 || extra_dialog_resources_.calls()!=1 ||
           !extra_pre_finished_ || sprites_->boss_portraits().image_count!=3 || sprites_->cdg_released[0])return false;
        for(unsigned i=128;i<138;++i)if(!sprites_->stage_slots[i].sheet)return false;
        for(unsigned i=138;i<256;++i)if(sprites_->stage_slots[i].sheet)return false;
        for(unsigned i=2;i<8;++i)if(!sprites_->cdg_released[i])return false;
        for(unsigned i=8;i<11;++i)if(sprites_->cdg_released[i])return false;
        return true;
    }
    const std::vector<th04::portable::extra_dialog::Resource>& extra_resource_events() const {return extra_resource_events_;}
    const std::vector<dialog::Event>& completed_dialog_events() const {return completed_dialog_events_;}
    bool extra_resources_valid() const {
        if(!sprites_->second || sprites_->stage_end!=152 || loaded_stage_!=6 ||
           application_.resident().resource_stage!=6 || sprites_->second->boss || sprites_->second->star_plane)return false;
        for(unsigned i=128;i<152;++i)if(!sprites_->stage_slots[i].sheet)return false;
        for(unsigned i=152;i<256;++i)if(sprites_->stage_slots[i].sheet)return false;
        return sprites_->second->faces.image_count==1;
    }
    bool extra_boss_pending() const {return main_ && main_->extra_dialog_ready(sprites_->background);}
    void enable_host_timing() { host_timing_=true; patched_pause_=true; enable_stage_eyecatch(); }
    void enable_stage_eyecatch(bool enabled=true) {stage_eyecatch_enabled_=enabled;}
    bool stage_eyecatch_active() const {return stage_eyecatch_frame_.has_value();}
    void enable_patched_pause() { patched_pause_=true; }
    void enable_native_replay() { replay_enabled_=true;patched_pause_=true; }
    void enable_practice(bool persist=true) { practice_enabled_=true;practice_persist_=persist;patched_pause_=true; }
    bool practicing() const {return practice_target_.has_value();}
    bool practice_setup() const {return screen_==Screen::practice_setup;}
    bool practice_result() const {return screen_==Screen::practice_result;}
    bool practice_building() const {return practice_building_;}
    unsigned practice_asset_loads() const {return practice_asset_loads_;}
    const practice::State& practice_menu() const {return practice_menu_;}
    bool watching_replay() const {return playback_.has_value();}
    bool replay_menu_owns_cancel() const {return playback_ || replay_terminal_prompt_ || replay_slot_picker_ || practice_building_;}
    bool replay_terminal_prompt() const {return replay_terminal_prompt_;}
    bool replay_slot_picker() const {return replay_slot_picker_;}
    bool pause_replay_available() const {return pause_ && pause_->replay_save_enabled();}
    const std::string& replay_status() const {return replay_status_;}
    std::uint64_t text_refreshes() const { return text_refreshes_; }
    bool text_blink_visible() const { return ((text_refreshes_/32)&3u)!=0; }
    bool observe_text_time(std::int64_t now) {
        const bool fps_changed=observe_logic_time(now);
        if(!text_time_origin_) {
            text_time_origin_=now;text_time_origin_refreshes_=text_refreshes_;
            text_time_origin_remainder_ns_=text_work_remainder_ns_;
        }
        require_view(now>=*text_time_origin_,"text refresh clock moved backwards");
        const bool before=text_blink_visible();
        const auto elapsed=std::uint64_t(now-*text_time_origin_);
        const auto period=std::uint64_t(frame_period.count());
        const auto refreshes=text_time_origin_refreshes_+elapsed/period+
            (elapsed%period+text_time_origin_remainder_ns_)/period;
        require_view(refreshes>=text_refreshes_,"text refresh counter moved backwards");
        text_refreshes_=refreshes;
        const bool changed=fps_changed || before!=text_blink_visible();
        if(changed)frame_=render();
        return changed;
    }
    bool measure_fps() const {
        return menu_.visual().more_info && live_main() && !pause_ && !replay_paused_ && !dialog_scene_ &&
            !main_->game_over() && !practice_building_ && !stage_eyecatch_active() && !replay_terminal_prompt_ && !replay_slot_picker_ &&
            (!playback_ || replay_step_>=replay_show_from_) && !application_.resident().demo_number;
    }
    bool live_logic_tick() const {
        return live_main() && !pause_ && !pause_quit_pending_ && !dialog_scene_ && !main_->game_over() &&
            !main_->next_stage_requested() && !practice_building_ && !(practice_target_ && practice_confirm_guard_) &&
            !stage_eyecatch_active() && !replay_terminal_prompt_ && !replay_slot_picker_ && !application_.resident().demo_number;
    }
    bool enhanced_keyboard_active() const {
        return menu_.visual().enhanced_input && !playback_ && live_logic_tick() &&
            !startup_ && !ending_ && !extra_route_ && !score_route_ && !demo_fade_;
    }
    struct LogicTick {unsigned generation,frame,stage;};
    std::optional<LogicTick> sample_recording_tick(bool focused) const {
        if(!focused || !recording_ || !live_logic_tick())return {};
        return LogicTick{application_.generation(),main_->completed_frames(),loaded_stage_};
    }
    void record_host_logic(const std::optional<LogicTick>& before,std::int64_t end_ns,unsigned pacing) {
        const auto after=sample_recording_tick(bool(before));
        if(!after || after->generation!=before->generation || after->stage!=before->stage || after->frame!=before->frame+1) {
            last_logic_end_.reset();return;
        }
        // Pair the real interval between completed logic frames with the host
        // scheduler's requested interval. Catch-up ticks use their actual short
        // intervals, so a temporary delay that is recovered does not accumulate.
        if(last_logic_end_ && end_ns>*last_logic_end_) {
            if(!recording_->logic_timing)recording_->logic_timing.emplace();
            auto& timing=*recording_->logic_timing;
            timing.elapsed_ns+=std::uint64_t(end_ns-*last_logic_end_);
            timing.scheduled_ns+=std::uint64_t(pacing)*host_window::period_ns;
        }
        last_logic_end_=end_ns;
    }
    void break_logic_sample() {last_logic_end_.reset();}
    bool observe_logic_time(std::int64_t now) {
        const bool active=measure_fps();
        return logic_fps_.sample(now,active,active ? main_->completed_frames() : 0);
    }
    unsigned logic_fps() const {return logic_fps_.hundredths();}
    void set_ending_observer(cutscene::Sink observer) { ending_observer_=std::move(observer); }
    const maine::Ending* ending() const { return ending_.get(); }
    bool animated() const { return bool(startup_) || bool(setup_) || bool(demo_fade_) || bool(music_) || bool(ranking_) || live_main() || bool(ending_) || bool(registration_) || bool(score_route_); }
    const th04::portable::op_startup::Scene* startup_scene() const {return startup_.get();}
    void set_startup_observer(th04::portable::op_startup::Sink observer) {startup_observer_=std::move(observer);}
    bool demo_active() const {return demo_fade_ || (main_ && application_.resident().demo_number);}
    const th04::portable::pc98_palette::Palette& demo_entry_palette() const {return demo_palette_;}
    int demo_entry_tone() const {return demo_fade_ ? demo_fade_->tone() : 100;}
    bool demo_entry_published() const {return demo_fade_ && demo_fade_->published();}
    int demo_idle_frames() const {return demo_idle_.count();}
    const op_music::Scene* music_scene() const {return music_.get();}
    const op_music::Renderer* music_renderer() const {return music_renderer_.get();}
    const op_music::State& music_state() const {return music_state_;}
    unsigned music_draws() const {return music_draws_;}
    void set_music_observer(op_music::Sink sink) {music_observer_=std::move(sink);}
    const std::vector<std::string>& music_return_requests() const {return music_return_requests_;}
    const menu::State& menu_state() const {return menu_;}
    void apply_display_mode(std::function<bool(menu::Display,bool)> apply) {apply_display_=std::move(apply);}
    void restore_windowed_display() {restore_display(menu::Display::windowed,false);}
    void restore_display(menu::Display display,bool sync) {
        auto visual=menu_.visual();visual.display=display;visual.vsync=sync;
        menu_.set_visual(visual);display_warning_=true;
        if(configuration_store_)configuration_store_->save_visual(visual);
        frame_=render();
    }
    const op_ranking::Scene* ranking_scene() const {return ranking_.get();}
    const op_ranking::Renderer* ranking_renderer() const {return ranking_renderer_.get();}
    void set_ranking_observer(op_ranking::Sink sink) {ranking_observer_=std::move(sink);}
    void set_stage_init_observer(std::function<void(const gameplay::State&)> observer) { stage_init_observer_=std::move(observer); }
    void enable_stage2() { continue_stage2_=true; }
    void enable_kurumi() { continue_stage2_=true;continue_kurumi_=true; }
    void enable_stage3() { enable_kurumi();continue_stage3_=true; }
    void enable_elly() { enable_stage3();continue_elly_=true; }
    void enable_stage4() { enable_elly();continue_stage4_=true; }
    void enable_reimu() { enable_stage4();continue_reimu_=true; }
    void enable_marisa() { enable_stage4();continue_marisa_=true; }
    void enable_stage5() { enable_reimu();enable_marisa();continue_stage5_=true; }
    void enable_yuuka5() { enable_stage5();continue_yuuka5_=true; }
    void enable_stage6() { enable_yuuka5();continue_stage6_=true; }
    bool stage6_dialog_complete() const { return sixth_pre_finished_; }
    bool stage6_resources_valid() const {
        if(!sprites_->second || sprites_->second->star_plane || sprites_->second->boss || sprites_->stage_end!=144 || application_.resident().resource_stage!=5) return false;
        for(unsigned i=128;i<144;++i) if(!sprites_->stage_slots[i].sheet) return false;
        for(unsigned i=144;i<256;++i) if(sprites_->stage_slots[i].sheet) return false;
        return sprites_->second->faces.image_count==2;
    }
    bool stage6_battle_resources_valid() const {
        // Inner '#' closes a box. The same pre-battle scene continues through
        // CDG releases and BB4/5/6/7/9; only the final outer '#' stops it.
        const auto a=sprites_->stage_slots[128],b=sprites_->stage_slots[136],c=sprites_->stage_slots[142];
        if(!(sprites_->stage_end==190 && a.sheet && b.sheet && c.sheet &&
            a.sheet->count()==8 && b.sheet->count()==6 && c.sheet->count()==8 &&
            a.sheet->width()==48 && b.sheet->width()==48 && c.sheet->width()==48 &&
            a.sheet->height()==96 && b.sheet->height()==96 && c.sheet->height()==96))return false;
        for(unsigned slot:{150u,158u,166u,174u,182u}) {
            const auto sheet=sprites_->stage_slots[slot].sheet;
            if(!sheet || sheet->count()!=8 || sheet->width()!=(slot==182 ? 32u : 48u) || sheet->height()!=(slot==182 ? 32u : 96u))return false;
        }
        for(unsigned slot=1;slot<32;++slot)if(!sprites_->cdg_released[slot])return false;
        return true;
    }
    bool stage5_dialog_complete() const { return fifth_pre_finished_; }
    const th04::portable::stage5::Stars& stage5_stars() const { require_view(bool(sprites_->second) && bool(sprites_->second->star_plane),"Stage5 stars are absent");return sprites_->second->stars; }
    bool stage5_resources_valid() const {
        if(!sprites_->second || !sprites_->second->star_plane || sprites_->second->boss || sprites_->stage_end!=140 || application_.resident().resource_stage!=4) return false;
        for(unsigned i=128;i<140;++i) if(!sprites_->stage_slots[i].sheet) return false;
        for(unsigned i=140;i<256;++i) if(sprites_->stage_slots[i].sheet) return false;
        return sprites_->second->faces.image_count==4;
    }
    bool stage5_battle_resources_valid() const {
        const auto first=sprites_->stage_slots[128],second=sprites_->stage_slots[129];
        return sprites_->stage_end==137 && first.sheet && second.sheet && first.sheet->count()==1 && first.sheet->width()==64 && first.sheet->height()==64 && second.sheet->count()==8 && second.sheet->width()==48 && second.sheet->height()==96;
    }
    bool stage4_dialog_complete() const { return fourth_pre_finished_; }
    bool stage3_dialog_complete() const { return third_pre_finished_; }
    unsigned resource_stage() const { return loaded_stage_; }
    bool stage2_dialog_complete() const { return second_pre_finished_; }
    bool boss_portrait_visible() const { return dialog_scene_ && dialog_scene_->boss_portrait_visible(); }
    bool stage2_resources_valid() const {
        if(!sprites_->second || sprites_->stage_end!=162 || application_.resident().resource_stage!=1) return false;
        for(unsigned i=128;i<162;++i) if(!sprites_->stage_slots[i].sheet) return false;
        for(unsigned i=162;i<256;++i) if(sprites_->stage_slots[i].sheet) return false;
        return true;
    }
    bool stage4_resources_valid() const {
        if(!sprites_->second || sprites_->stage_end!=164 || application_.resident().resource_stage!=3) return false;
        for(unsigned i=128;i<164;++i) if(!sprites_->stage_slots[i].sheet) return false;
        for(unsigned i=164;i<256;++i) if(sprites_->stage_slots[i].sheet) return false;
        return sprites_->second->faces.image_count==(application_.resident().playchar==application::Playchar::reimu ? 4u : 3u);
    }
    bool stage4_battle_resources_valid() const {
        const bool reimu=application_.resident().playchar==application::Playchar::reimu;
        const auto first=sprites_->stage_slots[128],second=sprites_->stage_slots[reimu ? 136 : 140];
        return sprites_->stage_end==(reimu ? 140u : 148u) && first.sheet && second.sheet &&
            first.sheet->width()==64 && first.sheet->height()==64 && first.sheet->count()==(reimu ? 8u : 12u) &&
            second.sheet->width()==32 && second.sheet->height()==32 && second.sheet->count()==(reimu ? 4u : 8u);
    }
    bool carpet_active() const { return sprites_->second && sprites_->second->carpet.active; }
    bool stage3_resources_valid() const {
        if(!sprites_->second || sprites_->stage_end!=148 || application_.resident().resource_stage!=2) return false;
        for(unsigned i=128;i<148;++i) if(!sprites_->stage_slots[i].sheet) return false;
        for(unsigned i=148;i<256;++i) if(sprites_->stage_slots[i].sheet) return false;
        return true;
    }
    bool stage3_battle_resources_valid() const {
        const auto first=sprites_->stage_slots[128],second=sprites_->stage_slots[134];
        return sprites_->stage_end==146 && first.sheet && second.sheet && first.sheet->count()==6 && first.sheet->width()==32 && first.sheet->height()==32 && second.sheet->count()==12 && second.sheet->width()==64 && second.sheet->height()==64;
    }
    host_window::Snapshot window_snapshot() const {
        host_window::Snapshot s;
        s.scene=startup_ ? "startup" : setup_ ? "setup" :
            screen_==Screen::menu ? (menu_.screen()==menu::Screen::options ? "options" : "menu") :
            screen_==Screen::selection ? (selection_.screen()==selection::Screen::playchar ? "character" : "shot") :
            registration_scene() ? "registration" : screen_==Screen::maine ? "maine" :
            music_ ? "music" : ranking_ ? "ranking" : main_ ?
            (pause_ ? "pause" : main_->game_over() ? "gameover" : dialog_scene_ ? "dialog" : "main") : "transition";
        s.program=unsigned(application_.program());s.generation=application_.generation();
        s.character=unsigned(application_.resident().playchar);s.shot_type=unsigned(application_.resident().shot_type);
        if(main_) {
            s.frame=main_->frames();s.stage=loaded_stage_;s.rank=main_->rank();
            const auto pos=main_->player().position().current;s.x=pos.x;s.y=pos.y;
            for(const auto& b:main_->bullets().snapshot().entities)s.bullets+=b.flag!=0;
            s.shots=main_->shots().snapshot().alive_count;s.lives=main_->score().remaining_lives;
            s.bombs=main_->score().remaining_bombs;s.misses=main_->life().misses;s.invincibility=main_->invincibility();
            s.score_units=main_->awarded_score_units();s.credits=main_->scoreboard().digits[0];
            s.power=main_->score().power;s.bombing=main_->life().bombing;s.respawn=main_->life().respawn_time;
            const auto stats=main_->run_statistics();s.slow_frames=stats.slow_frames;s.run_frames=stats.frames;
            s.score_digits_units=th04::portable::score::numeric_units(main_->scoreboard().digits);s.score_delta=main_->score().score_delta;
            if(assets_ && assets_->window_route_advice && live_main() && !pause_ && !main_->game_over() && !dialog_scene_) {
                const auto advice=th04::portable::route_advice::observe(*main_);
                s.advice_held=advice.held;s.advice_shift=advice.shift;
            }
        }
        if(const auto* registration=registration_scene()) {
            s.frame=registration->menu().ticks();
            s.x=registration->menu().alphabet_column();s.y=registration->menu().alphabet_row();
        }
        if(audio_output_) {const auto& a=audio_output_->statistics();s.audio_frames=a.generated;
            s.audio_opens=a.open_attempts;s.audio_failed=a.failed;}
        return s;
    }
    const Frame& frame() const { return frame_; }
    bool can_interpolate_motion() const {
        if(!live_logic_tick() || replay_paused_ || ending_ || extra_route_ ||
            score_route_ || !dialog_resume_indices_.empty() || slowdown()!=1 ||
            main_->bomb_frame().active || main_->life().miss_time ||
            main_->life().respawn_time || main_->bullet_render_clear() || main_->bullet_render_zap())
            return false;
        const auto shake=main_->playfield_shift();
        return !shake.x && !shake.y && (!playback_ || replay_step_>=replay_show_from_);
    }
    void advance_window(std::uint16_t held,bool shift,const pc98_input::ByteSource& source,
                        const pc98_input::Observer& observer,bool smooth,host_window::Keyboard& keyboard,bool focused) {
        window_render_pending_=false;
        window_motion_.reset();
        const auto stage=loaded_stage_;
        const auto generation=application_.generation();
        const bool track=smooth && can_interpolate_motion() &&
            !(playback_ && replay_fast_ready_ && (held&shot::input_shot));
        unsigned completed=0;
        if(track) {
            window_motion_.emplace(*main_);
            completed=main_->completed_frames();
        }
        defer_window_render_=track;
        const auto enhanced=enhanced_keyboard_active();
        if(!enhanced || !focused)keyboard.clear_gameplay_presses();
        advance_sampled(held,shift,source,true,observer,enhanced ? &keyboard : nullptr,focused);
        if(!enhanced_keyboard_active() || generation!=application_.generation() || stage!=loaded_stage_)
            keyboard.clear_gameplay_presses();
        defer_window_render_=false;
        if(track && (!can_interpolate_motion() || stage!=loaded_stage_ ||
            generation!=application_.generation() || main_->completed_frames()!=completed+1)) {
            window_motion_.reset();
            if(window_render_pending_)repaint();
            window_render_pending_=false;
        }
    }
    const Frame& window_frame() {
        if(window_render_pending_) {
            repaint();
            window_render_pending_=false;
        }
        return frame_;
    }
    bool has_window_motion() const {return window_motion_.has_value();}
    std::optional<Frame> interpolated_window_frame(double progress) const {
        if(!window_motion_ || !can_interpolate_motion() || progress>=1)return {};
        return render(&*window_motion_,progress);
    }
    bool live_main() const { return screen_ == Screen::main_handoff && bool(main_); }
    unsigned slowdown() const {
        if(stage_eyecatch_active())return 1;
        if(playback_ && !practice_building_ && replay_step_<playback_->steps.size()) {
            if(replay_step_<replay_show_from_)return 1;
            const auto pace=playback_->steps[replay_step_].pacing;
            if(pace)return pace;
        }
        return simulation_slowdown();
    }
    unsigned simulation_slowdown() const {
        return main_ && !pause_ && !main_->game_over() && !dialog_scene_ && !ending_ && !extra_route_ ? main_->slowdown() : 1;
    }
    bool pause_active() const {return bool(pause_);}
    unsigned pause_selected() const {return pause_ ? pause_->selected() : 0;}
    const registration::TextPlane& pause_text() const {return pause_text_;}
    const gameover::Renderer* gameover_renderer() const {return gameover_renderer_.get();}
    void set_gameover_observer(gameover::Sink sink) {gameover_observer_=std::move(sink);}
    bool dialog_active() const { return bool(dialog_scene_); }
    bool post_dialog_complete() const { return post_finished_; }
    bool post_dialog() const { return post_started_; }
    const application::ResidentState& resident() const { return application_.resident(); }
    std::uint32_t process_random_state() const { return application_.process_random_state(); }
    std::uint64_t process_random_draws() const { return application_.process_random_draws(); }
    unsigned renderer_display_line() const {return sprites_->background.display_line();}
    unsigned generation() const { return application_.generation(); }
    application::Program program() const { return application_.program(); }
    bool main_resources_alive() const { return bool(main_) && bool(sprites_); }
    unsigned dialog_glyphs() const { return dialog_scene_ ? dialog_scene_->glyph_count() : 0; }
    dialog::Status dialog_status() const { return dialog_scene_ ? dialog_scene_->status() : dialog::Status::idle; }
    std::size_t dialog_offset() const { return script_ ? script_->offset() : 0; }
    bool battle_resources_valid() const {
        const auto first=sprites_->stage_slots[128],second=sprites_->stage_slots[132];
        return sprites_->stage_end==140 && first.sheet && second.sheet && first.sheet->width()==32 && first.sheet->height()==48 && first.sheet->count()==4 && second.sheet->width()==64 && second.sheet->height()==80 && second.sheet->count()==8;
    }
    void advance_sampled(std::uint16_t held,bool shift,const pc98_input::SampleSource& source,bool repaint=true,const pc98_input::Observer& observer={}) {
        require_view(bool(source) && !input_source_ && !byte_source_,"invalid frontend input source");
        struct Restore {
            const pc98_input::SampleSource*& source;const pc98_input::Observer*& observer;
            ~Restore(){source=nullptr;observer=nullptr;}
        } restore{input_source_,input_observer_};
        input_source_=&source;input_observer_=&observer;advance(held,shift,repaint);
    }
    void advance_sampled(std::uint16_t held,bool shift,const pc98_input::ByteSource& source,bool repaint=true,
                         const pc98_input::Observer& observer={},host_window::Keyboard* keyboard=nullptr,bool focused=false) {
        require_view(bool(source) && !input_source_ && !byte_source_,"invalid frontend byte source");
        struct Restore {
            const pc98_input::ByteSource*& source;const pc98_input::Observer*& observer;
            host_window::Keyboard*& keyboard;
            ~Restore(){source=nullptr;observer=nullptr;keyboard=nullptr;}
        } restore{byte_source_,input_observer_,enhanced_keyboard_};
        byte_source_=&source;input_observer_=&observer;enhanced_keyboard_=keyboard;keyboard_focused_=focused;
        advance(held,shift,repaint);
    }
    pc98_input::Snapshot sampled_input() const {return input_latch_.snapshot();}
    void advance(std::uint16_t held,bool shift,bool repaint=true) {
        if(!(held&(0x20u|0x1000u)))replay_confirm_guard_=practice_confirm_guard_=false;
        if(replay_paused_)return;
        if(stage_eyecatch_frame_) {
            // The eyecatch is a host presentation interval. Do not advance
            // MAIN, its raster/audio clocks, or the replay's polls/steps.
            if(++*stage_eyecatch_frame_>=eyecatch_ticks)stage_eyecatch_frame_.reset();
            if(repaint)frame_=render();
            return;
        }
        if(screen_==Screen::practice_setup || screen_==Screen::practice_result) {
            if(sound_)sound_timeline_->advance_elapsed(std::uint64_t(frame_period.count()));
            return;
        }
        // A menu confirmation is not the first gameplay shot. Wait for its
        // physical release before polling either the host or the PC-98 latch.
        if(practice_target_ && !playback_ && practice_confirm_guard_)return;
        if(practice_building_) {
            // Use the regular dialog resource owners and sampled input path,
            // but never carry the player's keys into the hidden approach.
            pc98_input::Sample pulse;
            const pc98_input::SampleSource source=[&](pc98_input::Operation){return pulse;};
            struct Restore {
                FrontEnd& self;
                const pc98_input::SampleSource* source;
                const pc98_input::ByteSource* bytes;
                const pc98_input::Observer* observer;
                ~Restore(){self.input_source_=source;self.byte_source_=bytes;
                    self.input_observer_=observer;self.replay_skip_sound_time_=false;}
            } restore{*this,input_source_,byte_source_,input_observer_};
            input_source_=&source;byte_source_=nullptr;input_observer_=nullptr;
            replay_skip_sound_time_=true;
            try {
                // Use the time available, not an artificial 96-tick-per-display cap.
                const auto deadline=Clock::now()+std::chrono::milliseconds(9);
                for(unsigned i=0;i<1024 && practice_building_ && live_main();++i) {
                    if(i && !(i%32) && host_timing_ && Clock::now()>=deadline)break;
                    require_view(++practice_build_steps_<=40000,"Practice boss entry did not converge");
                    pulse.keys[5]=(practice_build_steps_%16<8 && dialog_scene_) ? 2 : 0;
                    advance_game(0,false,false);
                }
            } catch(const std::exception& e) {
                std::cerr<<"Practice boss entry: "<<e.what()<<'\n';
                const bool missed_pattern=practice_target_->attack &&
                    std::string_view(e.what())=="Boss entry passed the requested native phase";
                if(playback_) {
                    finish_replay("Replay stopped: practice entry differs");
                    return;
                }
                if(missed_pattern && !practice_settings_.fixed_seed && practice_seed_retries_<4) {
                    ++practice_seed_retries_;
                    restart_live_credit(true);
                } else {
                    leave_practice();
                    practice_message_=missed_pattern ? "Attack not reached with this seed. Try another." : "Could not reach this boss target";
                }
            }
            if(sound_)sound_timeline_->advance_elapsed(std::uint64_t(frame_period.count()));
            if(repaint)frame_=render();
            return;
        }
        if(playback_) {
            if(!(held&0x20u))replay_fast_ready_=true;
            const bool seeking=replay_step_<replay_show_from_;
            const unsigned batch=seeking ? 24 : replay_fast_ready_ && (held&0x20u) ? 4 : 1;
            // Extra simulation steps must not generate extra PCM or advance
            // the music sequencer faster than the host presents audio.
            const auto audio_ns=std::uint64_t(frame_period.count())*slowdown();
            {
                struct Reset { bool& flag; ~Reset() {flag=false;} } reset{replay_skip_sound_time_};
                replay_skip_sound_time_=batch>1;
                for(unsigned i=0;i<batch && playback_;++i) {
                    if(seeking && replay_step_>=replay_show_from_)break;
                    advance_replay(repaint && (!seeking || replay_step_+1>=replay_show_from_) &&
                        (i+1==batch || seeking || replay_step_+1==replay_stop_at_));
                    if(stage_eyecatch_active()) {
                        if(repaint)frame_=render();
                        break;
                    }
                }
            }
            if(batch>1 && !seeking && playback_ && sound_)
                sound_timeline_->advance_elapsed(audio_ns);
            return;
        }
        if(replay_terminal_prompt_ || replay_slot_picker_)return;
        if(recording_ && (!sampled_main() || !live_main()))discard_recording();
        if(recording_) {
            if(recording_->steps.size()>=native_replay::Tape::step_limit) {
                discard_recording();recording_notice_="Replay recording limit reached";
            }
            else {
                recording_->steps.push_back({held,shift,{}});
                recording_->steps.back().pacing=std::uint8_t(slowdown());
            }
        }
        advance_game(held,shift,repaint);
    }
private:
    void advance_game(std::uint16_t held_input, bool shift,bool repaint) {
        // Handle the host shortcut before the PC-98 latch or pause menu can
        // see it. R alone while paused is the same direct action; live R is inert.
        const bool restart_key=(held_input&pause::restart_chord)!=0;
        const bool restart=restart_key && (pause_ || (held_input&0x2000u));
        if(!playback_ && patched_pause_ && restart && !restart_held_ && live_main() &&
           !practice_building_ && !demo_active() && !main_->game_over() && !dialog_scene_) {
            restart_held_=restart_escape_guard_=true;
            restart_live_credit();
            if(repaint)frame_=render();
            return;
        }
        if(!practice_building_ && !restart_key && !(held_input&0x2000u))restart_held_=false;
        // GDC blink continues through OP, waits and MAIN process replacement.
        // Headless callers admit refreshes; windows supply elapsed time.
        // OP initialization completes before the first waited refresh.
        ensure_op_sound();
        if(!sampled_main()){input_initialized_=false;input_loop_active_=false;}
        begin_main_input();
        try_begin_pause(sampled_main() ? pause::input_to_host(input_latch_.actions()) : held_input);
        if(!text_time_origin_)text_refreshes_+=simulation_slowdown();
        if(startup_) {
            advance_tail(std::uint64_t(frame_period.count()),held_input);
            if(repaint)frame_=render();return;
        }
        if(ending_) {
            if(continue_staff_ && ending_->phase()==maine::Phase::staff_roll_pending) {
                require_view(assets_ && !assets_->staff_roll.sprites.empty(),"Staff Roll assets missing");
                ending_->start_staff_roll(assets_->staff_roll);
            }
            if(continue_verdict_ && ending_->phase()==maine::Phase::verdict_pending)ending_->start_verdict();
            if(continue_congratulations_ && ending_->phase()==maine::Phase::congratulations_pending)ending_->start_congratulations();
            if(continue_registration_ && ending_->phase()==maine::Phase::registration_pending && !registration_)
                begin_registration(held_input,ending_->registration_text_weight());
        }
        const bool elapsed_wait=bool(pause_) || (ending_ && ending_->timed_wait()) ||
            (score_route_ && score_route_->timed_wait()) || (extra_route_ && extra_route_->timed_wait()) ||
            (registration_ && registration_->timed()) ||
            (main_ && main_->game_over() && main_->game_over()->timed());
        const auto sound_owner=sound_;
        const auto refresh_ns=std::uint64_t(frame_period.count())*simulation_slowdown();
        if(!elapsed_wait)startup_clock_.advance(refresh_ns);
        sound::Refresh sound_refresh(elapsed_wait || replay_skip_sound_time_ ? nullptr : sound_owner.get(),refresh_ns);
        if(setup_) {
            setup_->advance(registration::input_from_main_actions(held_input));
            if(setup_->finished()) {
                configuration_store_->complete_setup(std::uint8_t(setup_->bgm()),std::uint8_t(setup_->se()));
                application_.apply_options(configuration_store_->options());
                startup_initial_palette_=setup_renderer_->canvas().palette();
                setup_.reset();setup_renderer_.reset();screen_=Screen::menu;
                ensure_op_sound();
                if(score_store_ && !assets_->full_startup)read_op_scores(false);
                menu_=menu::State(op_scores_.extra_unlocked(),configuration_store_->options(),configuration_store_->language(),configuration_store_->visual());
            }
            if(repaint)frame_=render();
            return;
        }
        if(demo_fade_) {
            demo_fade_->advance();
            if(demo_fade_->finished()) {
                const bool entering=screen_==Screen::demo_start;
                demo_fade_.reset();
                if(entering) {
                    save_configuration(false);
                    application_.start_prepared_demo();
                    install_main_scene();screen_=Screen::main_handoff;
                } else {
                    const auto statistics=main_->run_statistics();
                    main_.reset();release_sound();sprites_.reset();script_.reset();dialog_scene_.reset();gameover_renderer_.reset();
                    application_.return_from_main(statistics);restore_fresh_op();
                }
            }
            if(repaint)frame_=render();
            return;
        }
        if(music_) {
            music_->advance(registration::input_from_main_actions(held_input));
            if(music_->finished()) {
                music_.reset();music_renderer_.reset();restore_music_menu();
                application_.advance_op_menu_frame();
            }
            if(repaint)frame_=render();
            return;
        }
        if(ranking_) {
            ranking_->advance(registration::input_from_main_actions(held_input));
            if(ranking_->finished()) {
                ranking_.reset();ranking_renderer_.reset();screen_=Screen::menu;
                application_.advance_op_menu_frame();
            }
            if(repaint)frame_=render();
            return;
        }
        if(extra_route_) {
            const auto remaining=elapsed_wait ? extra_route_->advance_elapsed(refresh_ns,held_input) : (extra_route_->advance(held_input),0u);
            if(extra_route_->finished()) {
                last_extra_boundaries_=extra_route_->boundaries();
                extra_route_.reset();restore_fresh_op();
            }
            advance_tail(remaining,held_input);
            if(repaint)frame_=render();
            return;
        }
        if(score_route_) {
            const auto remaining=elapsed_wait ? score_route_->advance_elapsed(refresh_ns,held_input) : (score_route_->advance(held_input),0u);
            if(score_route_->finished()) {
                last_score_boundaries_=score_route_->boundaries();
                score_route_.reset();restore_fresh_op();
            }
            advance_tail(remaining,held_input);
            if(repaint)frame_=render();
            return;
        }
        if(registration_) {
            const auto remaining=advance_registration(refresh_ns,held_input);
            advance_tail(remaining,held_input);
            if(repaint)frame_=render();
            return;
        }
        if(ending_) {
            if(continue_registration_ && ending_->phase()==maine::Phase::registration_pending) {
                begin_registration(held_input,ending_->registration_text_weight());
                if(repaint)frame_=render();
                return;
            }
            if(continue_staff_ && ending_->phase()==maine::Phase::staff_roll_pending) {
                require_view(assets_ && !assets_->staff_roll.sprites.empty(),"Staff Roll assets missing");
                ending_->start_staff_roll(assets_->staff_roll);
            }
            if(continue_verdict_ && ending_->phase()==maine::Phase::verdict_pending)ending_->start_verdict();
            if(continue_congratulations_ && ending_->phase()==maine::Phase::congratulations_pending)ending_->start_congratulations();
            if(elapsed_wait) {
                auto remaining=ending_->advance_elapsed(refresh_ns,[held_input]{return maine::input_from_main_actions(held_input);},ending_observer_);
                if(continue_registration_ && ending_->phase()==maine::Phase::registration_pending) {
                    begin_registration(held_input,ending_->registration_text_weight());
                    remaining=advance_registration(remaining,held_input);
                }
                advance_tail(remaining,held_input);
            } else ending_->advance(maine::input_from_main_actions(held_input),ending_observer_);
            if(repaint) frame_=render();
            return;
        }
        std::uint64_t gameover_remaining=0;
        if(main_ && main_->game_over() && main_->game_over()->timed()) {
            const auto service=[this](std::uint64_t step){if(!replay_skip_sound_time_)sound_timeline_->advance_elapsed(step);};
            gameover_remaining=sampled_main() ? main_->advance_gameover_sampled(refresh_ns,main_poll(),service)
                : main_->advance_gameover_elapsed(refresh_ns,held_input,service);
            if(!main_->game_over()->finished()) {if(repaint)frame_=render();return;}
        }
        std::uint64_t pause_remaining=0;
        if(!practice_building_ && !(held_input&0x2000u))restart_escape_guard_=false;
        if(restart_escape_guard_)held_input&=~std::uint16_t(0x2000u);
        if(pause_) {
            const auto service=[this](std::uint64_t step){if(!replay_skip_sound_time_)sound_timeline_->advance_elapsed(step);};
            // Keep interpreting the old pause marker for legacy tapes only.
            // Live R has already gone directly to restart_live_credit().
            const auto restart_key=playback_ && patched_pause_ ? std::uint16_t(held_input&pause::restart_chord) : 0;
            pause_remaining=sampled_main() ? pause_->advance_elapsed_sampled(refresh_ns,[&](pc98_input::Operation op) {
                auto snapshot=poll_main(op);snapshot.actions|=restart_key;return snapshot;
            },service) : pause_->advance_elapsed(refresh_ns,[&]{return std::uint16_t(pause::input_from_host(held_input)|restart_key);},service);
            if(pause_->result()==pause::Result::pending){if(repaint)frame_=render();return;}
            if(pause_->result()==pause::Result::restart) {
                restart_live_credit();
                if(repaint)frame_=render();
                return;
            }
            if(pause_->result()==pause::Result::save_replay) {
                if(playback_) {
                    require_view(playback_->steps[replay_step_].save_failed,"Unexpected replay save command");
                    pause_->retry_save();
                } else open_replay_slots();
                if(repaint)frame_=render();
                return;
            }
            if(practice_target_ && pause_->result()==pause::Result::quit) {
                leave_practice();
                if(repaint)frame_=render();
                return;
            }
            pause_quit_pending_|=pause_->result()==pause::Result::quit;
            held_input=pause::input_to_host(pause_->key_det());pause_.reset();
        }
        const auto host_start=Clock::now();
        if (live_main()) {
            bool entered_stage=false;
            if(!main_->game_over() && ((gengetsu_gate_control_ && main_->gengetsu_dialog_pending()) || (extra_final_gate_control_ && main_->extra_final_dialog_pending()) ||
                (extra_gate_control_ && main_->extra_dialog_ready(sprites_->background)))) {
                if(repaint)frame_=render();
                return;
            }
            bool gameover_started_in_gate=false;
            // A blocking Game Over owns input and refreshes before any stage
            // transition or dialog gate can inspect the suspended MAIN frame.
            if(!main_->game_over()) {
            if(loaded_stage_==6 && !dialog_scene_ && main_->extra_final_dialog_pending()) {
                capture_gameover_graphics();update_main(held_input,shift,0);
                gameover_started_in_gate=bool(main_->game_over());
                if(!gameover_started_in_gate) {
                    require_view(main_->extra_final_dialog_blocked(),"third Extra dialogue did not suspend MAIN");
                    sprites_->clean_stage();begin_dialog(false);
                }
            }
            if(!practice_target_ && main_->next_stage_requested() && ((continue_stage2_ && loaded_stage_==0) || (continue_stage3_ && loaded_stage_==1) || (continue_stage4_ && loaded_stage_==2) || (continue_stage5_ && loaded_stage_==3) || (continue_stage6_ && loaded_stage_==4))) {
                const auto next_id=loaded_stage_+1;
                require_view(bool(assets_),"next-stage resources missing");
                auto resources=next_id==1 ? assets_->stage2 : (next_id==2 ? assets_->stage3 : (next_id==3 ? assets_->stage4[unsigned(application_.resident().playchar)] : (next_id==4 ? assets_->stage5 : assets_->stage6)));
                // Stage6 setup loads only ST05.BB; CDG slot16 retains Stage5's
                // picture. Carry its owned bytes before freeing the old bank.
                if(next_id==5) resources.backdrop=sprites_->second->assets.backdrop;
                auto next=std::make_unique<StageSprites>(resources,next_id);
                auto script=std::make_unique<dialog::Script>(next->assets.dialog_scripts[unsigned(application_.resident().playchar)]);
                main_->prepare_next_stage_actors(next->assets.standard);
                input_initialized_=false;input_loop_active_=false;
                sprites_->install_stage(std::move(next));script_=std::move(script);
                main_->set_player_palette({sprites_->palette.palette[42],sprites_->palette.palette[43],sprites_->palette.palette[44]});
                loaded_stage_=next_id;post_started_=post_finished_=false;
                application_.publish_main_resource_stage(static_cast<std::uint8_t>(next_id));
                const auto entry_score=main_->awarded_score_units();
                if(recording_)recording_->stages.push_back({std::uint8_t(next_id),std::uint32_t(recording_->steps.size()-1),entry_score});
                if(playback_ && !playback_->stages.empty()) {
                    const auto next=replay_stage_index_+1;
                    require_view(next<playback_->stages.size(),"Replay stage missing");
                    const auto& entry=playback_->stages[next];
                    require_view(entry.stage==next_id && entry.step==replay_step_ && entry.score==entry_score,"Replay stage differs");
                    replay_stage_index_=next;
                }
                load_stage_song();
                entered_stage=true;
                if(stage_init_observer_)stage_init_observer_(*main_);
                begin_main_input();
            }
            if(loaded_stage_==6 && !dialog_scene_ && main_->gengetsu_dialog_pending() &&
                (!practice_building_ || main_->extra_post_dialog_blocked())) {
                if(!practice_building_) {capture_gameover_graphics();update_main(held_input,shift,0);}
                gameover_started_in_gate=bool(main_->game_over());
                if(!gameover_started_in_gate) {
                    require_view(main_->extra_post_dialog_blocked(),"second Extra dialogue did not suspend MAIN");
                    sprites_->clean_stage();begin_dialog(false);
                }
            }
            if(loaded_stage_==6 && !dialog_scene_ && !extra_pre_finished_ && main_->extra_dialog_ready(sprites_->background)) {
                sprites_->free_cdg(31);main_->begin_extra_dialog(sprites_->background);begin_dialog(false);
            }
            if(loaded_stage_==5 && !dialog_scene_ && !sixth_pre_finished_ && main_->stage6_dialog_ready(sprites_->background)) {
                sprites_->free_cdg(31);main_->begin_stage6_dialog(sprites_->background);begin_dialog(false);
            }
            if(loaded_stage_==4 && !dialog_scene_ && !fifth_pre_finished_ && main_->stage5_dialog_ready(sprites_->background)) begin_dialog(false);
            if(loaded_stage_==3 && !dialog_scene_ && !fourth_pre_finished_ && main_->stage4_dialog_ready(sprites_->background)) begin_dialog(false);
            if(loaded_stage_==2 && !dialog_scene_ && !third_pre_finished_ && main_->stage3_dialog_ready(sprites_->background)) begin_dialog(false);
            if(loaded_stage_==1 && !dialog_scene_ && !second_pre_finished_ && main_->stage2_dialog_ready(sprites_->background)) begin_dialog(false);
            // The original STD callback blocks before player_update. Its
            // dialogue polls remain live input when that player prefix begins.
            if(!diagnostic_ && !dialog_scene_ && main_->stage1_dialog_ready(sprites_->background)) begin_dialog(false);
            if(!diagnostic_ && !dialog_scene_ && !post_started_ && !main_->yuuka6_active() && !main_->mugetsu_active() && !main_->gengetsu_active() && main_->boss_active() && main_->boss_snapshot().phase==255 && main_->boss_snapshot().phase_frame==0) {
                capture_gameover_graphics();
                const auto dialog_front=render_live_main();
                update_main(held_input,shift,0);
                gameover_started_in_gate=bool(main_->game_over());
                if(!gameover_started_in_gate)begin_dialog(true,&dialog_front);
            }
            if(dialog_scene_) {
                if(sampled_main())dialog_scene_->advance_sampled(main_poll());else dialog_scene_->advance(held_input);
                if(dialog_scene_->finished()) {
                    if(post_started_) {
                        // Original MAIN0AAF:2C19 saved the boxed front before
                        // dialog_run;2C29 returns drawing to that copied back.
                        dialog_resume_indices_=dialog_scene_->copied_background();
                        dialog_resume_frame_=main_->frames()+1;
                    }
                    completed_dialog_events_=dialog_scene_->events();
                    if(loaded_stage_==6)finish_extra_dialog_resources();
                    if(loaded_stage_==6 && main_->extra_final_dialog_blocked()) {
                        require_view(extra_dialog_resources_.calls()==3,"third Extra resource exit repeated");
                        main_->finish_extra_final_dialog();
                    }
                    else if(post_started_) { post_finished_=true;main_->finish_post_boss_dialog(); }
                    else if(loaded_stage_==6 && main_->extra_post_dialog_blocked()) {
                        gengetsu_pre_finished_=true;
                        sprites_->free_cdg(16);sprites_->second->assets.transition.clear();
                        sprites_->extra_backdrop=std::make_unique<CdgSheet>(assets_->gengetsu_backdrop);sprites_->cdg_released[16]=false;
                        sprites_->second->assets.transition=assets_->gengetsu_transition;
                        require_view(gengetsu_resources_valid(),"Gengetsu dialog battle bank invalid");
                        main_->start_gengetsu_after_dialog(static_cast<std::uint16_t>(script_->tone()));
                    }
                    else if(loaded_stage_==6) {
                        extra_pre_finished_=true;require_view(mugetsu_resources_valid(),"Mugetsu dialog battle bank invalid");
                        main_->start_mugetsu_after_dialog({sprites_->palette.palette[0],sprites_->palette.palette[1],sprites_->palette.palette[2]});
                    }
                    else if(loaded_stage_==5) {
                        sixth_pre_finished_=true;require_view(stage6_battle_resources_valid(),"Stage6 dialog battle bank invalid");
                        main_->start_yuuka6_after_dialog({sprites_->palette.palette[0],sprites_->palette.palette[1],sprites_->palette.palette[2]});
                    }
                    else if(loaded_stage_==4) {
                        fifth_pre_finished_=true;require_view(stage5_battle_resources_valid(),"Stage5 dialog battle bank invalid");
                        if(continue_yuuka5_) main_->start_yuuka5_after_dialog({sprites_->palette.palette[0],sprites_->palette.palette[1],sprites_->palette.palette[2]});
                    }
                    else if(loaded_stage_==3) { fourth_pre_finished_=true;if(continue_reimu_ && application_.resident().playchar==application::Playchar::marisa) {
                        require_view(stage4_battle_resources_valid(),"Reimu battle sprite bank invalid");
                        main_->start_reimu_after_dialog({sprites_->palette.palette[0],sprites_->palette.palette[1],sprites_->palette.palette[2]});
                    } else if(continue_marisa_ && application_.resident().playchar==application::Playchar::reimu) {
                        require_view(stage4_battle_resources_valid(),"Marisa battle sprite bank invalid");
                        main_->start_marisa_after_dialog({sprites_->palette.palette[0],sprites_->palette.palette[1],sprites_->palette.palette[2]});
                    } }
                    else if(loaded_stage_==2) { third_pre_finished_=true;if(continue_elly_) main_->start_elly_after_dialog({sprites_->palette.palette[0],sprites_->palette.palette[1],sprites_->palette.palette[2]}); }
                    else if(loaded_stage_==1) { second_pre_finished_=true;if(continue_kurumi_) main_->start_kurumi_after_dialog({sprites_->palette.palette[0],sprites_->palette.palette[1],sprites_->palette.palette[2]}); }
                    else { require_view(sprites_->stage_end==140,"Stage 1 dialog did not install the twelve battle sprites");main_->start_orange_after_dialog(); }
                    dialog_scene_.reset();
                } else { if(repaint) frame_=render();return; }
            }
            }
            if(main_->frames()==dialog_resume_frame_)dialog_resume_indices_.clear();
            const auto before=main_->frames();
            capture_gameover_graphics();
            if(practice_building_ && !gameover_started_in_gate) {
                using Status=gameplay::PracticeBossStatus;
                const bool clean_start=!playback_ || playback_->practice_entry->clean_boss_start;
                const auto status=main_->practice_boss_tick(*practice_target_,practice_settings_.timedown,&sprites_->background,clean_start);
                require_view(status!=Status::wrong,"Boss entry passed the requested native phase");
                if(status==Status::reached) {
                    main_->apply_practice_settings(practice_settings_);
                    input_latch_=pc98_input::Latch{};input_initialized_=input_loop_active_=false;
                    practice_building_=false;
                    if(repaint)frame_=render();
                    return;
                }
                if(status==Status::dialogue)return; // opens the real next dialogue on the next admission
            } else if(!gameover_started_in_gate)
                update_main(held_input,shift,sprites_->background.last_delta());
            if(gameover_renderer_ && !main_->game_over())gameover_renderer_.reset();
            if(main_->demo_exit_requested()) {
                // DemoPlay freed its replay before the blackout. Keep this
                // completed MAIN display/resources frozen through171 refreshes.
                demo_frozen_=render();demo_fade_.emplace(10);screen_=Screen::demo_end;
                if(repaint)frame_=render();return;
            }
            if(main_->frames()!=before && !main_->next_stage_requested()) {
                if(loaded_stage_==3) {
                    sprites_->second->carpet_draw_ring=sprites_->background.ring();
                    th04::portable::stage4::update_carpet(sprites_->second->carpet,
                        sprites_->background.mutable_ring(),static_cast<std::uint16_t>(before),sprites_->background.scroll_line());
                }
                if(loaded_stage_==4) sprites_->second->star_draws=sprites_->second->stars.update(main_->boss_snapshot().phase,int(sprites_->background.scroll_line()),true);
                for(const auto& event:main_->life_events())if(event.kind==player::LifeKind::scroll)
                    sprites_->background.set_display_line(unsigned(event.value));
                // Stage6 frees MAP/STD before the final battle. Its boss
                // background owns subsequent updates; a stopped, released
                // map must never be advanced or reconstructed on repaint.
                if(!sprites_->background.streams_released()) {
                    const auto previous_delta=sprites_->background.last_delta();
                    sprites_->background.update(main_->life().scroll_active!=0);
                    if(loaded_stage_==3) {
                        // MAIN's tail copier uses the refilled ring for the
                        // combined current/previous integer row advance.
                        sprites_->second->carpet_copy_top=sprites_->background.scroll_line();
                        sprites_->second->carpet_copy_height=main_->life().scroll_active && !sprites_->background.stopped()
                            ? unsigned(previous_delta+sprites_->background.last_delta())/16 : 0;
                    }
                }
            }
            // Retain both physical pages once for every completed Bomb frame,
            // even when a headless consumer postpones visible repainting.
            if(main_->frames()!=before && main_->bomb_frame().active)
                frame_=render();
            const bool ended=main_->score_registration_requested() || main_->extra_ending_requested() ||
                main_->good_ending_requested() || main_->bad_ending_requested();
            const bool cleared=(ended || (practice_target_ && main_->next_stage_requested())) && !main_->game_over();
            if(practice_target_ && (ended || main_->next_stage_requested()) && !playback_) {
                practice_completion_=main_->game_over() ? "Game Over" : "Stage Clear";
                if(recording_ && !recording_->steps.empty()) {
                    recording_->ending=main_->game_over() ? native_replay::Ending::game_over : native_replay::Ending::clear;
                    recording_->final_score=main_->awarded_score_units();
                    replay_terminal_prompt_=true;replay_terminal_selected_=0;pause_save_failed_=false;
                }
                screen_=Screen::practice_result;
                if(repaint)frame_=render();
                return;
            }
            if(playback_ && (ended || (practice_target_ && main_->next_stage_requested()))) {
                require_view(replay_step_+1==playback_->steps.size() &&
                    playback_->ending==(cleared ? native_replay::Ending::clear : native_replay::Ending::game_over) &&
                    playback_->final_score==main_->awarded_score_units(),"Replay result differs");
                replay_terminal_seen_=true;
                return;
            }
            if(playback_ && pause_quit_pending_)throw std::runtime_error("Unexpected live quit on replay");
            if(recording_ && ended) {
                recording_->ending=cleared ? native_replay::Ending::clear : native_replay::Ending::game_over;
                recording_->final_score=main_->awarded_score_units();
                replay_terminal_prompt_=true;replay_terminal_selected_=0;pause_save_failed_=false;
                if(repaint)frame_=render();
                return;
            }
            if(continue_registration_ && main_->extra_ending_requested()) {
                require_view(main_->gengetsu_active() && main_->boss_snapshot().phase_frame==416 && main_->clear_bonus(),
                             "Extra MAINE preceded the real all-clear/end_extra request");
                extra_route_=std::make_unique<maine::ExtraRoute>(application_,main_->run_statistics(),
                    assets_->registration,assets_->ending,*score_store_,[this] {
                        gameover_renderer_.reset();dialog_scene_.reset();script_.reset();main_.reset();release_sound();sprites_.reset();
                    },sound_timeline_.get(),&startup_clock_);
                screen_=Screen::maine;
            } else if(continue_registration_ && !gameover_handoff_control_ && main_->score_registration_requested()) {
                require_view(main_->game_over() && main_->game_over()->finished(),
                             "score-only MAINE preceded the Game Over blackout");
                score_route_=std::make_unique<maine::ScoreRoute>(application_,main_->run_statistics(),
                    assets_->registration,assets_->ending,*score_store_,[this] {
                        gameover_renderer_.reset();dialog_scene_.reset();script_.reset();main_.reset();release_sound();sprites_.reset();
                    },sound_timeline_.get(),&startup_clock_);
                screen_=Screen::maine;
            } else if(continue_ending_ && (main_->good_ending_requested() || main_->bad_ending_requested())) {
                const auto sequence=main_->good_ending_requested() ? application::EndSequence::good : application::EndSequence::bad;
                require_view(assets_ && !assets_->ending.scripts.empty(),"MAINE resources missing");
                ending_=std::make_unique<maine::Ending>(application_,main_->run_statistics(),sequence,
                    assets_->ending,[this] {
                        gameover_renderer_.reset();dialog_scene_.reset();script_.reset();main_.reset();release_sound();sprites_.reset();
                    },false,sound_timeline_.get(),&startup_clock_);
                screen_=Screen::maine;
            }
            if(gameover_remaining) {
                if(score_route_)gameover_remaining=score_route_->advance_elapsed(gameover_remaining,held_input);
                else if(ending_ && ending_->timed_wait())gameover_remaining=ending_->advance_elapsed(gameover_remaining,
                    [held_input]{return maine::input_from_main_actions(held_input);},ending_observer_);
                advance_tail(gameover_remaining,held_input);
            }
            if(pause_quit_pending_ && main_ && main_->frames()!=before && !ending_ && !score_route_ && !extra_route_) {
                const auto statistics=main_->run_statistics();
                application_.return_from_main(statistics);
                gameover_renderer_.reset();dialog_scene_.reset();script_.reset();main_.reset();release_sound();sprites_.reset();
                pause_quit_pending_=false;restore_fresh_op();
            }
            advance_tail(pause_remaining,held_input);
            if(repaint) {
                window_render_pending_=defer_window_render_ && can_interpolate_motion();
                if(!window_render_pending_)frame_=render();
            }
            if(!practice_building_ && (host_timing_ || playback_) && main_ && main_->frames()!=before) {
                const auto elapsed=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-host_start).count();
                const auto refreshes=playback_ ? playback_->steps[replay_step_].host_refreshes :
                    static_cast<std::uint16_t>(elapsed/frame_period.count());
                if(recording_ && !recording_->steps.empty())recording_->steps.back().host_refreshes=refreshes;
                main_->observe_refreshes(refreshes);
            }
            if(entered_stage) {
                begin_stage_eyecatch();
                if(repaint && stage_eyecatch_active())frame_=render();
            }
        }
        else if (screen_ == Screen::menu) {
            if(menu_.screen()==menu::Screen::practice || menu_.screen()==menu::Screen::replay) {
                demo_idle_=demo::Idle{};
                menu_frame_options_.reset();
                return;
            }
            const bool options=menu_frame_options_.value_or(menu_.screen()==menu::Screen::options);
            menu_frame_options_.reset();
            if(demo_idle_.tick(options,std::uint16_t(registration::input_from_main_actions(held_input)|(held_input&0x4000u)))) {
                require_view(assets_ && score_store_,"demo requires MAIN assets and OP storage");
                application_.apply_options(menu_.options());application_.prepare_next_demo();
                demo_frozen_=render();
                demo_palette_=title_resources_ ? title_resources_->background.palette : title_background_.palette;
                require_view(demo_frozen_.indices.size()==demo_frozen_.pixels.size(),"demo entry needs complete menu indices");
                demo_fade_.emplace(1,[this](unsigned,int tone) {
                    demo_colors_=th04::portable::pc98_palette::argb(demo_palette_,tone);
                });screen_=Screen::demo_start;
                if(repaint)frame_=render();
            } else application_.advance_op_menu_frame();
        }
    }
public:
    void set_sound_observer(sound::ActionSink observer,sound::Runtime::Samples samples={}) {
        sound_observer_=std::move(observer);sound_samples_=std::move(samples);
    }
    void set_sound_scene_observer(sound::SceneSink observer,sound::Timeline::Samples samples={}) {
        sound_scene_observer_=std::move(observer);sound_scene_samples_=std::move(samples);
    }
    const sound::Runtime* sound_runtime() const {return sound_.get();}
    const std::shared_ptr<sound::ResidentPmd>& resident_sound() const {return sound_timeline_->resident();}
    void set_stereo_observer(sound::Timeline::StereoSamples samples) {sound_stereo_samples_=std::move(samples);}
    void repaint() { frame_=render(); }
    static void verify_boss_guide() {
        using B=practice::Boss;
        const auto check=[](B actor,int phase,int mode,int clock,int max_hp,int next,int deadline,int elapsed,
                            bool rounds=false,int rage=0,int count=0,int stage=0,unsigned variant=0) {
            orange::Snapshot b{};
            b.phase=std::uint8_t(phase);b.mode=std::uint8_t(mode);b.phase_frame=std::int16_t(clock);
            b.end_hp=std::int16_t(next);b.patterns_or_bonus=b.additional[15]=std::uint8_t(count);
            const auto g=boss_guide(actor,b,stage,variant,variant,unsigned(count));
            require_view(g.maximum==max_hp && g.next==next && g.deadline==deadline && g.clock==elapsed &&
                g.rounds==rounds && g.rage==rage,"Boss HUD threshold or clock changed");
            require_view(std::all_of(g.cuts.begin(),g.cuts.end(),[&](int hp){return hp>0 && hp<max_hp;}) &&
                std::is_sorted(g.cuts.begin(),g.cuts.end(),std::greater<int>{}),"Boss HUD HP cuts out of order");
        };
        check(B::orange,2,0,0,3050,1950,15,0,true);
        check(B::orange,2,4,117,3050,1950,15,14,true,0,15);
        check(B::orange,3,0,128,3050,450,1630,128);
        check(B::orange,3,1,0,3050,450,1501,0);
        check(B::orange,4,0,128,3050,0,730,128,false,449);
        for(int clock:{319,320,600,601})check(B::orange,4,1,clock,3050,0,601,clock,false,320);
        check(B::kurumi,2,2,48,4800,3300,11,10,true,0,10);
        check(B::kurumi,3,0,127,4800,2050,2129,127);
        check(B::kurumi,3,1,2000,4800,2050,2001,2000);
        check(B::kurumi,4,3,22,4800,550,11,10,true,0,10);
        check(B::kurumi,5,0,64,4800,0,765,64);
        check(B::kurumi,5,1,699,4800,0,700,699);
        check(B::elly,1,0,12,6000,-1,9240,9239,false,0,0,9239);
        check(B::elly,2,0,31,6000,-1,32,31);
        check(B::elly,3,0,16,6000,3300,16,15,true,0,15,0,1);
        check(B::elly,3,0,16,6000,0,40,39,true,0,39,0,4);
        check(B::marisa,2,6,54,6000,1000,52,51,true,0,51,0,2);
        for(const auto& entry:std::array<std::array<int,3>,5>{{{{2,7900,9}},{{4,6300,18}},{{6,4500,11}},{{8,2700,10}},{{9,900,12}}}})
            check(B::reimu,entry[0],1,12,9100,entry[1],entry[2],entry[2]-1,true,0,entry[2]-1);
        check(B::reimu,11,0,999,9100,0,1000,999);
        check(B::yuuka5,2,0,0,9000,7900,4,3,true,0,3);
        for(int phase:{4,7,10})check(B::yuuka5,phase,0,500,9000,3300,501,500);
        for(int phase:{13,16})for(int clock:{191,192,287})check(B::yuuka5,phase,0,clock,9000,-1,288,clock,false,192);
        check(B::yuuka5,17,0,999,9000,0,1000,999);
        for(int phase:{2,4,8,12,14})check(B::yuuka6,phase,0,8,13300,3400,phase==14?18:10,9,true,0,9);
        check(B::yuuka6,16,0,2499,13300,0,2500,2499);
        for(int cycle:{31,32,35})check(B::mugetsu,2,3,30,9400,3700,36,cycle,true,32,cycle);
        for(int clock:{2999,3000,3999})check(B::mugetsu,6,0,clock,9400,0,4000,clock,false,3000);
        for(int phase:{2,3,4,5})for(int count:{17,18,21})check(B::gengetsu,phase,1,9,18700,5500,22,count,true,18,count);
        check(B::gengetsu,7,0,1499,18700,3000,1500,1499);
        for(int clock:{3000,3001,4999})check(B::gengetsu,8,0,clock,18700,0,5000,clock,false,3001);
    }
    void diagnostic_start_orange() {
        require_view(live_main(),"Orange fixture requires MAIN");
        diagnostic_=true;sprites_->diagnostic_boss_sprites();sprites_->background.set_speed(0);main_->start_orange_after_dialog();
    }
    gameplay::State& main_state() {
        require_view(bool(main_), "MAIN scene is not active");
        return *main_;
    }

public:
    bool practice_number_key(int digit) {
        if(screen_!=Screen::practice_setup || !practice_menu_.number_key(digit))return false;
        frame_=render();return true;
    }
    void practice_arm_repeat(menu::Input direction,std::int64_t now) {
        if(screen_==Screen::practice_setup)practice_menu_.arm_repeat(direction,now);
    }
    void practice_release_repeat(menu::Input direction) {practice_menu_.release_repeat(direction);}
    void practice_stop_repeat() {practice_menu_.stop_repeat();}
    bool practice_repeat(std::int64_t now,bool focused) {
        if(!focused || screen_!=Screen::practice_setup) {practice_stop_repeat();return false;}
        if(!practice_menu_.repeat(now))return false;
        frame_=render();return true;
    }
    bool input(menu::Input pressed) {
        if(pressed==menu::Input::replay_quick_exit) {
            if(playback_ && replay_paused_)finish_replay("Playback stopped");
            return false;
        }
        if(playback_) {
            if(!replay_paused_) {
                if(pressed==menu::Input::cancel) {
                    replay_pause_frame_=render();replay_paused_=true;replay_pause_choice_=0;
                    replay_fast_ready_=false;logic_fps_={};frame_=render();
                }
            } else if(pressed==menu::Input::cancel || (pressed==menu::Input::confirm && !replay_pause_choice_)) {
                replay_paused_=false;replay_pause_frame_={};frame_=render();
            } else if(pressed==menu::Input::confirm) {
                finish_replay("Playback stopped");
            } else {
                replay_pause_choice_^=1;frame_=render();
            }
            return false;
        }
        if(practice_building_) {
            if(pressed==menu::Input::cancel){leave_practice();frame_=render();}
            return false;
        }
        if(replay_slot_picker_) {input_replay_slots(pressed);frame_=render();return false;}
        if(replay_terminal_prompt_) {
            if(pressed==menu::Input::up || pressed==menu::Input::down || pressed==menu::Input::left || pressed==menu::Input::right)
                replay_terminal_selected_^=1;
            if(pressed==menu::Input::cancel || (pressed==menu::Input::confirm && replay_terminal_selected_)) {
                discard_recording();replay_terminal_prompt_=false;
            } else if(pressed==menu::Input::confirm) {
                open_replay_slots();
            }
            frame_=render();return false;
        }
        bool close = false;
        switch (screen_) {
        case Screen::startup:case Screen::setup:break; // These scenes sample held input at refreshes.
        case Screen::menu: {
            ensure_op_sound();
            const auto menu_screen=menu_.screen();
            if(menu_screen==menu::Screen::practice || menu_screen==menu::Screen::replay) {
                if(menu_screen==menu::Screen::replay && replay_enabled_)input_replay_list(pressed);
                else menu_.handle(pressed);
                frame_=render();
                break;
            }
            const bool options=menu_screen==menu::Screen::options;
            const auto previous_language=menu_.language();
            const auto selected=menu_.selection();const auto previous=menu_.options();
            const auto previous_visual=menu_.visual();
            if(!menu_frame_options_)menu_frame_options_=menu_.screen()==menu::Screen::options;
            const menu::Result result = menu_.handle(pressed);
            if(replay_enabled_ && menu_.screen()==menu::Screen::replay)refresh_replay_list();
            if(practice_enabled_ && menu_.screen()==menu::Screen::practice) {
                practice_selection_=true;extra_=false;
                selection_=selection::State{};screen_=Screen::selection;
            }
            const bool presentation_changed=previous_visual.display!=menu_.visual().display || previous_visual.vsync!=menu_.visual().vsync;
            if(presentation_changed && apply_display_ && !apply_display_(menu_.visual().display,menu_.visual().vsync)) {
                auto restored=menu_.visual();restored.display=previous_visual.display;restored.vsync=previous_visual.vsync;
                menu_.set_visual(restored);display_warning_=true;
            } else if(presentation_changed)display_warning_=false;
            if(configuration_store_ && !(previous_visual==menu_.visual()))configuration_store_->save_visual(menu_.visual());
            if(configuration_store_ && previous_language!=menu_.language())
                configuration_store_->save_language(menu_.language());
            if(pressed==menu::Input::up || pressed==menu::Input::down)
                sound_timeline_->handle({sound::ActionKind::force,1});
            else if(pressed==menu::Input::confirm && (!options || selected==unsigned(menu::OptionChoice::quit)))
                sound_timeline_->handle({sound::ActionKind::force,11});
            if(options && (previous.bgm_mode!=menu_.options().bgm_mode ||
                (pressed==menu::Input::confirm && selected==unsigned(menu::OptionChoice::reset))))
                sound_timeline_->op_restart(menu_.options());
            // TH04 SE-only option edits are deferred until a later mode
            // determination. BGM/reset restarts do not reload the EFS file.
            if (result.kind == menu::ResultKind::quit) {
                application_.apply_options(menu_.options());save_configuration(true);
                application_.exit_from_op();
                release_sound();
                close = true;
            } else if (result.kind == menu::ResultKind::choose_main) {
                if (result.choice == menu::MainChoice::game ||
                    result.choice == menu::MainChoice::extra) {
                    extra_ = result.choice == menu::MainChoice::extra;
                    selection_ = selection::State(extra_ && !extra_selection_control_ ? op_scores_.availability(true) : selection::State::all_available());
                    screen_ = Screen::selection;
                } else if(result.choice==menu::MainChoice::scores) {
                    require_view(assets_ && score_store_ && !assets_->ranking.numerals.empty(),"OP ranking assets/storage missing");
                    application_.apply_options(menu_.options());
                    // The file may have changed since startup. Reopen physical
                    // storage, retaining this OP's decoded buffers/LCG/flags.
                    score_store_=std::make_unique<score_file::HostStore>(score_store_->path().parent_path());
                    const auto initial=render();require_view(initial.indices.size()==256000,"OP menu indexed page missing");
                    ranking_renderer_=std::make_unique<op_ranking::Renderer>(assets_->ranking,
                        std::array<Bytes,2>{initial.indices,initial.indices});
                    ranking_=std::make_unique<op_ranking::Scene>(op_scores_,score_store_->file(),menu_.options().rank,
                        [this]{return application_.next_process_random();},
                        [this](const score_file::Operation& e){score_store_->apply(e);},
                        [this](const op_ranking::Event& e){ranking_renderer_->apply(e);sound_timeline_->ranking(e);if(ranking_observer_)ranking_observer_(e);});
                    screen_=Screen::ranking;
                } else if(result.choice==menu::MainChoice::music_room) {
                    require_view(assets_ && assets_->music.comments.size()==17600,"Music Room assets missing");
                    application_.apply_options(menu_.options());
                    music_return_requests_.clear();title_resources_.reset();music_draws_=0;
                    const auto initial=render();require_view(initial.indices.size()==256000,"Music Room initial indexed page missing");
                    music_renderer_=std::make_unique<op_music::Renderer>(assets_->music,
                        std::array<Bytes,2>{initial.indices,initial.indices});
                    music_=std::make_unique<op_music::Scene>(music_state_,assets_->music,
                        [this]{++music_draws_;return application_.next_process_random();},
                        [this](const op_music::Event& e){music_renderer_->apply(e);sound_timeline_->music(e);if(music_observer_)music_observer_(e);});
                    screen_=Screen::music;
                } else {
                    std::cout << "title selection=" << unsigned(result.choice)
                              << " (not ported yet)" << std::endl;
                }
            }
            break;
        }
        case Screen::selection: {
            ensure_op_sound();
            const bool character=selection_.screen()==selection::Screen::playchar;
            if((character && (pressed==menu::Input::left || pressed==menu::Input::right)) ||
               (!character && (pressed==menu::Input::up || pressed==menu::Input::down)))
                sound_timeline_->handle({sound::ActionKind::force,1});
            if(pressed==menu::Input::confirm)sound_timeline_->handle({sound::ActionKind::force,11});
            const selection::Result result = selection_.handle(pressed);
            if (result.kind == selection::ResultKind::canceled) {
                if(practice_selection_)menu_.handle(menu::Input::cancel);
                practice_selection_=false;screen_=Screen::menu;
            } else if (result.kind == selection::ResultKind::chosen && practice_selection_) {
                practice_character_=result.playchar;practice_shot_=result.shot_type;
                // Practice is independent of Story clear flags. Story's Extra
                // title/shot selection still uses the normal unlock rules.
                practice_menu_=practice::State(true,menu_.options(),unsigned(result.playchar),
                    menu_.visual().practice_advanced);
                restore_practice_preferences();
                practice_message_.clear();screen_=Screen::practice_setup;
            } else if (result.kind == selection::ResultKind::chosen) {
                application_.apply_options(menu_.options());
                save_configuration(false);
                sound_timeline_->handle({sound::ActionKind::command,0x20a});
                if (extra_) {
                    application_.start_extra(result.playchar, result.shot_type);
                } else {
                    application_.start_normal(result.playchar, result.shot_type);
                }
                screen_ = Screen::main_handoff;
                install_main_scene();
                std::cout << "MAIN handoff playchar="
                          << unsigned(result.playchar)
                          << " shot=" << unsigned(result.shot_type)
                          << " generation=" << application_.generation()
                          << std::endl;
            }
            break;
        }
        case Screen::practice_setup: {
            const auto result=practice_menu_.handle(pressed);
            if(result.kind==practice::ResultKind::back) {save_practice_preferences();screen_=Screen::selection;}
            else if(result.kind==practice::ResultKind::start && !practice_confirm_guard_) {
                save_practice_preferences();start_practice(result.target,result.settings);
            }
            break;
        }
        case Screen::practice_result:
            if(pressed==menu::Input::cancel)leave_practice();
            else if(pressed==menu::Input::confirm && !practice_confirm_guard_) {
                practice_confirm_guard_=true;restart_live_credit();
            }
            break;
        case Screen::maine:break; // Held keys belong to MAINE's blocking clock.
        case Screen::ranking:break; // Its caller owns samples, waits and repeats.
        case Screen::music:break; // Release waits continue polygon animation.
        case Screen::demo_start:case Screen::demo_end:break;
        case Screen::main_handoff:
            if (pressed == menu::Input::cancel && !pause_ && !demo_active() && !dialog_scene_ && !(main_ && main_->game_over())) {
                pause_requested_=true;
            }
            break;
        }
        frame_ = render();
        return close;
    }

private:
    struct ReplayEntry {
        std::filesystem::path path;
        std::string summary;
        std::string result{};
        std::vector<native_replay::Stage> stages{};
        std::uint32_t final_score=0;
        native_replay::Ending ending=native_replay::Ending::pause;
        std::optional<unsigned> logic_slowdown_tenths;
        bool playable=false;
    };
    static constexpr std::size_t replay_page_size=8;
    static std::string replay_stage_label(unsigned stage) {
        return stage==6 ? "Extra" : "Stage "+std::to_string(stage+1);
    }
    void describe_replay_page() {
        const auto first=replay_selection_/replay_page_size*replay_page_size;
        for(auto i=first;i<replay_list_.size() && i<first+replay_page_size;++i) {
            auto& entry=replay_list_[i];
            if(!entry.summary.empty())continue;
            try {
                auto tape=native_replay::load(entry.path);
                static constexpr const char* rank[]={"Easy","Normal","Hard","Lunatic"};
                std::uint64_t refreshes=0;
                for(const auto& step:tape.steps) {
                    refreshes+=step.pacing ? step.pacing : 1;
                }
                if(tape.logic_timing)entry.logic_slowdown_tenths=tape.logic_timing->slowdown_tenths();
                const auto seconds=refreshes*std::uint64_t(frame_period.count())/1000000000u;
                entry.summary=std::string(tape.character ? "Marisa " : "Reimu ")+(tape.shot ? "B   " : "A   ")+
                    (tape.practice_entry ? "Practice "+replay_stage_label(tape.practice_entry->target.stage) :
                        tape.extra ? "Extra" : rank[tape.options.rank])+"   "+std::to_string(seconds/60)+":"+
                    (seconds%60<10 ? "0" : "")+std::to_string(seconds%60);
                entry.playable=tape.assets==assets_->replay_assets && !tape.steps.empty();
                entry.stages=std::move(tape.stages);
                entry.final_score=tape.final_score;entry.ending=tape.ending;
                if(!entry.playable)entry.result="Incompatible";
                else if(entry.stages.empty())entry.result="No result data";
                else {
                    using native_replay::Ending;
                    entry.result=std::string(tape.ending==Ending::clear ? "Clear" :
                        tape.ending==Ending::game_over ? "Game Over" : "Saved in Pause")+
                        " / "+replay_stage_label(entry.stages.back().stage);
                }
            } catch(const std::exception&) {entry.summary="Unreadable replay";}
        }
    }
    Frame render_replay_list() const {
        Frame frame{640,400,std::vector<std::uint32_t>(640*400,0xff000000u)};
        PiImage ink;ink.palette.fill(255);ink.palette[15*3+2]=96;
        const auto text=[&](int left,int top,const std::string& s,bool selected=false) {
            menu_text(frame,ink,&menu_font_,left,top,s.c_str(),selected ? 15 : 7);
        };
        text(48,32,"Replay Browser",true);
        if(replay_list_.empty())text(48,96,"No saved replays");
        const auto first=replay_selection_/replay_page_size*replay_page_size;
        if(!replay_list_.empty()) {
            text(440,32,"Page "+std::to_string(first/replay_page_size+1)+" / "+
                std::to_string((replay_list_.size()-1)/replay_page_size+1));
            text(48,60,"No.");
            text(128,60,"Player / Difficulty / Time");
            text(400,60,"Result");
        }
        for(auto i=first;i<replay_list_.size() && i<first+replay_page_size;++i) {
            const bool selected=i==replay_selection_;
            const int top=82+int(i-first)*20;
            const auto& entry=replay_list_[i];
            const auto stem=entry.path.stem().string();
            const bool numbered=stem.size()==7 && stem.compare(0,5,"slot-")==0;
            const auto name=numbered ? stem.substr(5)+(entry.path.extension()==".rep" ? "" : " old") : "Old";
            text(48,top,(selected ? "> " : "  ")+name,selected);
            text(128,top,entry.summary,selected);
            text(400,top,entry.result,selected);
        }
        std::string controls="Esc: Back";
        if(replay_selection_<replay_list_.size()) {
            const auto& entry=replay_list_[replay_selection_];
            controls="Up/Down: File    "+controls;
            if(entry.playable && !entry.stages.empty()) {
                const bool whole=replay_stage_choice_==0;
                text(48,252,"Final Score: "+std::to_string(std::uint64_t(entry.final_score)*10));
                text(416,252,whole ? "> Whole Run" : "  Whole Run",whole);
                text(48,276,"Stage End Scores");
                text(352,276,"Logic Slowdown: "+(entry.logic_slowdown_tenths ?
                    std::to_string(*entry.logic_slowdown_tenths/10)+"."+
                    std::to_string(*entry.logic_slowdown_tenths%10)+"%" : std::string("N/A")));
                for(std::size_t i=0;i<entry.stages.size();++i) {
                    const auto& stage=entry.stages[i];
                    const bool selected=replay_stage_choice_==i+1;
                    const int left=48+int(i%3)*184, top=296+int(i/3)*16;
                    // Stage markers store the cumulative award carried into
                    // the next stage, including points still animating into the HUD.
                    const bool last=i+1==entry.stages.size();
                    const auto end_score=last ? entry.final_score : entry.stages[i+1].score;
                    const bool unfinished=last && entry.ending!=native_replay::Ending::clear;
                    text(left,top,(selected ? "> " : "  ")+replay_stage_label(stage.stage)+"  "+
                        std::to_string(std::uint64_t(end_score)*10)+(unfinished ? "*" : ""),selected);
                    if(unfinished)text(48,344,entry.ending==native_replay::Ending::pause ?
                        "* Saved mid-stage" : "* Game Over before clear");
                }
                controls="Up/Down: File    Left/Right: Segment    Z: Play    Esc: Back";
            } else if(entry.playable) {
                text(48,252,"Legacy replay: stage and score data unavailable");
                text(352,276,"Logic Slowdown: N/A");
                controls="Up/Down: File    Z: Play Whole Run    Esc: Back";
            }
        }
        text(48,360,replay_status_);
        text(48,380,controls);
        return frame;
    }
    std::filesystem::path replay_directory() const {
        return assets_->replay_directory.empty() ? op_save_directory()/"replay" : std::filesystem::path(assets_->replay_directory);
    }
    void discard_recording() {
        recording_.reset();break_logic_sample();record_polls_=0;pause_record_end_=0;
        if(pause_ && !playback_)pause_->allow_replay_save(false);
    }
    bool can_save_replay() const {return recording_ && pause_record_end_>0;}
    void begin_recording() {
        discard_recording();recording_notice_.clear();
        if(!replay_enabled_ || playback_ || !score_store_ || mode_!=gameplay::Mode::ordinary || application_.resident().demo_number)return;
        const auto& file=(practice_target_ ? practice_score_store_.get() : score_store_.get())->file();
        const auto& r=application_.resident();
        auto& tape=recording_.emplace();
        tape.options=r.config;tape.seed=r.random_seed_source;tape.assets=assets_->replay_assets;
        tape.character=std::uint8_t(r.playchar);tape.shot=std::uint8_t(r.shot_type);
        tape.extra=r.resource_stage==6;tape.clock_ns=startup_clock_.now();tape.restart_guard=restart_escape_guard_;
        tape.stages.push_back({r.resource_stage,0,practice_target_ ? practice_settings_.score/10 : 0});
        if(practice_target_)tape.practice_entry=native_replay::PracticeEntry{*practice_target_,practice_settings_,
            practice_target_->kind==practice::TargetKind::boss};
        // Keep only the selected, valid high-score digits. Other ranking
        // rows and player names are not part of this preview's simulation.
        if(file.present()) {
            const auto index=unsigned(r.playchar)*score_file::character_sections+(tape.extra ? 4 : tape.options.rank);
            score_file::Section original{},minimal{};
            std::copy_n(file.bytes().begin()+index*score_file::section_size,original.size(),original.begin());
            if(!score_file::decode(original)) {
                score_file::initialize_rows(minimal);
                std::copy_n(original.begin()+score_file::digits_offset,score_file::places*8,minimal.begin()+score_file::digits_offset);
                score_file::encode_main(minimal,[]{return std::uint16_t(0);});
                tape.scores.emplace(score_file::section_size*score_file::section_count);
                std::copy(minimal.begin(),minimal.end(),tape.scores->begin()+index*score_file::section_size);
            }
        }
    }
    void refresh_replay_list() {
        replay_list_.clear();replay_selection_=replay_stage_choice_=0;replay_status_.clear();
        try {
            const auto directory=replay_directory();
            const auto paths=native_replay::list(directory);
            for(unsigned slot=0;slot<native_replay::slot_count;++slot) {
                const auto path=native_replay::slot_path(directory,slot);
                if(std::find(paths.begin(),paths.end(),path)!=paths.end())replay_list_.push_back({path,{}});
            }
            for(const auto& path:paths) {
                if(std::none_of(replay_list_.begin(),replay_list_.end(),[&](const auto& row){return row.path==path;}))
                    replay_list_.push_back({path,{}});
            }
            describe_replay_page();
        } catch(const std::exception& e) {
            std::cerr<<"Replay list: "<<e.what()<<'\n';replay_status_="Cannot open replay directory";
        }
    }
    void input_replay_list(menu::Input pressed) {
        if(pressed==menu::Input::cancel) {menu_.handle(pressed);return;}
        if(replay_list_.empty())return;
        if(pressed==menu::Input::up || pressed==menu::Input::down) {
            const auto count=replay_list_.size();
            replay_selection_=(replay_selection_+(pressed==menu::Input::up ? count-1 : 1))%count;
            replay_stage_choice_=0;describe_replay_page();replay_status_.clear();return;
        }
        if(pressed==menu::Input::left || pressed==menu::Input::right) {
            const auto count=replay_list_[replay_selection_].stages.size()+1;
            replay_stage_choice_=(replay_stage_choice_+(pressed==menu::Input::left ? count-1 : 1))%count;
            replay_status_.clear();return;
        }
        if(pressed!=menu::Input::confirm || replay_confirm_guard_)return;
        try {
            auto tape=native_replay::load(replay_list_[replay_selection_].path);
            require_view(tape.assets==assets_->replay_assets && !tape.steps.empty(),"Replay resources differ or tape is empty");
            begin_replay(std::move(tape));
        } catch(const std::exception& e) {
            std::cerr<<"Replay open: "<<e.what()<<'\n';
            if(playback_)finish_replay("Cannot open this replay");else replay_status_="Cannot open this replay";
        }
    }
    void begin_replay(native_replay::Tape tape) {
        require_view(replay_stage_choice_<=tape.stages.size(),"Replay stage list changed");
        auto store=std::make_unique<score_file::HostStore>(tape.scores);
        discard_recording();saved_op_=application_;saved_clock_=startup_clock_;
        live_score_store_=std::move(score_store_);score_store_=std::move(store);
        replay_show_from_=replay_stage_choice_>1 ? std::size_t(tape.stages[replay_stage_choice_-1].step)+1 : 0;
        replay_stop_at_=replay_stage_choice_ && replay_stage_choice_<tape.stages.size() ?
            tape.stages[replay_stage_choice_].step : tape.steps.size();
        replay_terminal_seen_=replay_fast_ready_=false;replay_stage_index_=0;
        playback_=std::move(tape);replay_step_=replay_poll_=0;replay_status_.clear();
        startup_clock_=th04::portable::vsync::RasterClock{};startup_clock_.advance(playback_->clock_ns);
        application_.apply_options(playback_->options);application_.set_replay_seed(playback_->seed);
        const auto character=application::Playchar(playback_->character);
        const auto shot_type=application::ShotType(playback_->shot);
        if(playback_->practice_entry) {
            practice_target_=playback_->practice_entry->target;practice_settings_=playback_->practice_entry->settings;
            practice_seed_=playback_->seed;
            practice_score_store_=std::make_unique<score_file::HostStore>(playback_->scores);
            application_.start_practice(practice_target_->stage,character,shot_type);
        } else if(playback_->extra)application_.start_extra(character,shot_type);
        else application_.start_normal(character,shot_type);
        release_sound();sprites_.reset();restart_held_=restart_escape_guard_=playback_->restart_guard;
        screen_=Screen::main_handoff;install_main_scene();
    }
    void finish_replay(const char* status) {
        stage_eyecatch_frame_.reset();
        release_sound();pause_.reset();dialog_scene_.reset();gameover_renderer_.reset();script_.reset();main_.reset();sprites_.reset();
        score_store_=std::move(live_score_store_);application_=saved_op_;startup_clock_=saved_clock_;
        playback_.reset();practice_target_.reset();practice_score_store_.reset();practice_building_=false;
        replay_paused_=false;replay_pause_frame_={};logic_fps_={};
        pause_requested_=pause_quit_pending_=restart_held_=restart_escape_guard_=false;
        input_initialized_=input_loop_active_=false;loaded_stage_=0;
        dialog_resume_indices_.clear();dialog_resume_frame_=0;
        post_started_=post_finished_=second_pre_finished_=third_pre_finished_=false;
        fourth_pre_finished_=fifth_pre_finished_=sixth_pre_finished_=extra_pre_finished_=gengetsu_pre_finished_=false;
        extra_dialog_resources_=th04::portable::extra_dialog::Resources{};extra_resource_events_.clear();completed_dialog_events_.clear();
        demo_idle_=demo::Idle{};screen_=Screen::menu;replay_status_=status;replay_confirm_guard_=true;
        sound_timeline_->enter(application::Program::op,application_.generation(),application_.resident().config);
        sound_timeline_->op_title(application_.resident().demo_number!=0);
        frame_=render();
    }
    void advance_replay(bool repaint) {
        const auto& step=playback_->steps.at(replay_step_);
        replay_poll_=0;
        try {
            advance_game(step.held,step.shift,repaint);
            require_view(replay_poll_==step.polls.size(),"Replay did not consume all input polls");
            require_view(live_main(),"Replay left MAIN unexpectedly");
            if(++replay_step_==replay_stop_at_) {
                if(replay_stop_at_==playback_->steps.size())require_view(
                    replay_terminal_seen_==(playback_->ending!=native_replay::Ending::pause) &&
                    (playback_->stages.empty() || replay_stage_index_+1==playback_->stages.size()),"Replay ended at a different boundary");
                else {
                    const auto& next=playback_->stages.at(replay_stage_index_+1);
                    require_view(main_->next_stage_requested() && main_->awarded_score_units()==next.score,
                        "Replay segment ended at a different clear or score");
                }
                finish_replay("Playback complete");
            }
        } catch(const std::exception& e) {
            std::cerr<<"Replay stopped at step "<<replay_step_<<": "<<e.what()<<'\n';
            finish_replay("Replay stopped: input mismatch");
        }
    }
    static std::string replay_slot_label(unsigned slot) {
        return std::string(slot<10 ? "0" : "")+std::to_string(slot);
    }
    void open_replay_slots() {
        replay_slot_picker_=true;replay_overwrite_=false;pause_save_failed_=false;
        describe_save_slots();
    }
    static constexpr unsigned replay_slots_per_page=10;
    unsigned replay_slot_state(unsigned slot) const {
        std::error_code ec;
        const auto path=native_replay::existing_slot_path(replay_directory(),slot);
        if(!path)return 0;
        const auto status=std::filesystem::symlink_status(*path,ec);
        if(ec || !std::filesystem::is_regular_file(status))return 2;
        return 1;
    }
    void describe_save_slots() {
        const auto first=replay_save_slot_/replay_slots_per_page*replay_slots_per_page;
        for(unsigned i=0;i<replay_slots_per_page;++i) {
            auto& detail=replay_save_rows_[i];
            try {
                const auto state=replay_slot_state(first+i);
                detail=state==0 ? "Empty" : state==1 ? "Occupied" : "Unavailable";
                if(state!=1)continue;
                const auto path=native_replay::existing_slot_path(replay_directory(),first+i);
                if(!path)continue;
                const auto tape=native_replay::load(*path);
                detail=std::string(tape.character ? "Marisa " : "Reimu ")+(tape.shot ? "B   " : "A   ")+
                    (tape.ending==native_replay::Ending::clear ? "Clear" : tape.ending==native_replay::Ending::game_over ? "Game Over" : "Saved in Pause");
            } catch(const std::exception&) {
                if(detail=="Occupied")detail="Occupied (unreadable)";
                else detail="Unavailable";
            }
        }
    }
    void input_replay_slots(menu::Input pressed) {
        if(pressed==menu::Input::cancel) {
            if(replay_overwrite_) {replay_overwrite_=false;return;}
            replay_slot_picker_=false;pause_save_failed_=false;
            if(!replay_terminal_prompt_ && pause_) {
                if(recording_)recording_->steps.back().save_failed=true;
                pause_->retry_save();
            }
            return;
        }
        if(!replay_overwrite_) {
            int delta=0;
            if(pressed==menu::Input::up)delta=-1;
            if(pressed==menu::Input::down)delta=1;
            if(pressed==menu::Input::left)delta=-int(replay_slots_per_page);
            if(pressed==menu::Input::right)delta=int(replay_slots_per_page);
            if(delta) {
                const int count=int(native_replay::slot_count);
                const auto old_page=replay_save_slot_/replay_slots_per_page;
                replay_save_slot_=unsigned((int(replay_save_slot_)+delta+count)%count);
                if(replay_save_slot_/replay_slots_per_page!=old_page)describe_save_slots();
                pause_save_failed_=false;return;
            }
        }
        if(pressed!=menu::Input::confirm)return;
        try {
            const auto state=replay_slot_state(replay_save_slot_);
            if(state==2) {pause_save_failed_=true;replay_overwrite_=false;return;}
            if(state==1 && !replay_overwrite_) {replay_overwrite_=true;return;}
            if(replay_terminal_prompt_) {
                native_replay::save_slot(replay_directory(),replay_save_slot_,*recording_,replay_overwrite_);
                discard_recording();replay_terminal_prompt_=false;
            } else {
                if(!save_current_replay(replay_save_slot_,replay_overwrite_))return;
                if(practice_target_) {leave_practice();}
                else {pause_.reset();pause_quit_pending_=true;}
            }
            replay_slot_picker_=replay_overwrite_=pause_save_failed_=false;
        } catch(const std::exception& e) {
            std::cerr<<"Replay slots: "<<e.what()<<'\n';pause_save_failed_=true;
        }
    }
    Frame render_replay_slots() const {
        Frame frame{640,400,std::vector<std::uint32_t>(640*400,0xff000000u)};
        PiImage ink;ink.palette.fill(255);ink.palette[15*3+2]=96;
        const auto text=[&](int left,int top,const std::string& value,bool focus=false) {
            menu_text(frame,ink,&menu_font_,left,top,value.c_str(),focus ? 15 : 7);
        };
        const unsigned page=replay_save_slot_/replay_slots_per_page;
        text(48,32,"Save Replay - Select Slot",true);
        text(440,32,"Page "+std::to_string(page+1)+" / "+std::to_string(native_replay::slot_count/replay_slots_per_page));
        for(unsigned i=0;i<replay_slots_per_page;++i) {
            const unsigned slot=page*replay_slots_per_page+i;
            const bool selected=slot==replay_save_slot_;
            text(48,68+int(i)*24,(selected ? "> " : "  ")+replay_slot_label(slot)+"     "+replay_save_rows_[i],selected);
        }
        if(pause_save_failed_)text(48,326,"Save failed - select a slot or retry",true);
        else if(replay_overwrite_)text(48,326,"Overwrite slot "+replay_slot_label(replay_save_slot_)+"?  Z: Yes   Esc: No",true);
        text(48,368,"Up/Down: Slot    Left/Right: Page    Z: OK    Esc: Back");
        return frame;
    }
    bool save_current_replay(unsigned slot,bool overwrite) {
        if(!can_save_replay())return false;
        // Preserve the complete tape if publication fails; save only the prefix
        // before the final pause so pause-menu actions aren't part of playback.
        auto& steps=recording_->steps;
        std::vector<native_replay::Step> tail;
        try {
            tail.reserve(steps.size()-pause_record_end_);
            for(auto at=pause_record_end_;at<steps.size();++at)tail.push_back(std::move(steps[at]));
            steps.resize(pause_record_end_);
            const auto path=native_replay::save_slot(replay_directory(),slot,*recording_,overwrite);
            std::cout<<"Saved replay: "<<path.string()<<'\n';
            discard_recording();return true;
        } catch(const std::exception& e) {
            for(auto& step:tail)steps.push_back(std::move(step));
            std::cerr<<"Replay save: "<<e.what()<<'\n';pause_save_failed_=true;
            return false;
        }
    }
    bool sampled_main() const {return input_source_ || byte_source_ || playback_;}
    pc98_input::Snapshot poll_main(pc98_input::Operation operation,bool gameplay_sense=false) {
        require_view(sampled_main(),"MAIN input source missing");
        if(playback_ && !practice_building_) {
            const auto& polls=playback_->steps.at(replay_step_).polls;
            require_view(replay_poll_<polls.size() && polls[replay_poll_].operation==operation,"Replay input order differs");
            const auto value=polls[replay_poll_++].value;
            input_latch_.replay_input(value);
            return value;
        }
        const auto before=input_latch_.snapshot();pc98_input::Sample sample;
        if(byte_source_)sample=input_latch_.poll(operation,*byte_source_);
        else {
            sample=(*input_source_)(operation);
            if(operation==pc98_input::Operation::reset)input_latch_.reset_sense(sample);else input_latch_.sense(sample);
        }
        if(operation==pc98_input::Operation::reset)joystick_latch_=0;
        if(sample.joystick_enabled)joystick_latch_|=std::uint16_t((~sample.joystick_pins)&0x3f);
        if(gameplay_sense && enhanced_keyboard_ && enhanced_keyboard_active()) {
            const auto keyboard=enhanced_keyboard_->gameplay_input(keyboard_focused_);
            constexpr auto gameplay_actions=player::movement_mask|0x30;
            auto joystick=joystick_latch_;
            // Give keyboard movement precedence when the stick also drives that axis.
            if(keyboard.actions&3)joystick&=~3u;
            if(keyboard.actions&12)joystick&=~12u;
            input_latch_.replace_actions(gameplay_actions,{std::uint16_t(keyboard.actions|joystick),keyboard.shift});
        }
        const auto after=input_latch_.snapshot();
        if(recording_ && !recording_->steps.empty()) {
            auto& polls=recording_->steps.back().polls;
            if(polls.size()>=native_replay::Tape::step_poll_limit || record_polls_>=native_replay::Tape::poll_limit)discard_recording();
            else {polls.push_back({operation,after});++record_polls_;}
        }
        if(input_observer_ && *input_observer_)(*input_observer_)({operation,sample,before,after});
        return after;
    }
    pc98_input::Poll main_poll() {return [this](pc98_input::Operation op){return poll_main(op);};}
    void begin_main_input() {
        if(!sampled_main() || !live_main() || input_loop_active_ || startup_ || ending_ || score_route_ || extra_route_ || demo_fade_ ||
           main_->next_stage_requested() || main_->good_ending_requested() || main_->bad_ending_requested() ||
           main_->score_registration_requested() || main_->extra_ending_requested())return;
        if(!input_initialized_){poll_main(pc98_input::Operation::reset);input_initialized_=true;}
        poll_main(pc98_input::Operation::sense,true);input_loop_active_=true;
    }
    void update_main(std::uint16_t held,bool shift,th04::portable::motion::Subpixel delta) {
        main_->capture_contacts(menu_.visual().hitboxes==menu::Hitboxes::all && !application_.resident().demo_number);
        const auto before=main_->frames();
        if(sampled_main())main_->update(input_latch_.snapshot(),false,delta,&sprites_->background);
        else main_->update(held,shift,false,delta,&sprites_->background);
        if(main_->life().miss_time || main_->life().respawn_time || main_->game_over())
            focus_indicator_={};
        else if(main_->frames()!=before)
            focus_indicator_.update(main_->focused_shot());
    }
    void try_begin_pause(std::uint16_t held) {
        if(restart_escape_guard_ || (sampled_main() && !input_loop_active_))return;
        if(pause_ || pause_quit_pending_ || !live_main() || demo_active() || dialog_scene_ || main_->game_over() ||
           main_->good_ending_requested() || main_->bad_ending_requested() || main_->extra_ending_requested() ||
           main_->score_registration_requested() || main_->next_stage_requested())return;
        if(!pause_requested_ && !(held&0x2000u))return;
        pause_requested_=false;pause_save_failed_=false;
        pause_record_end_=recording_ && recording_->steps.size()>1 ? recording_->steps.size()-1 : 0;
        if(recording_)recording_->final_score=main_->awarded_score_units();
        pause_graphics_=render_live_main();
        pause_text_=main_text_plane(*main_,application_.resident().demo_number,menu_.visual().show_stage_intro);
        // Preserve the clean HUD in English mode; MAIN still receives the
        // original text events for its pause/resume state and trace.
        if(patched_pause_ || (menu_.language()==menu::Language::english && menu_font_.present()))
            pause_text_.overlay(pause_graphics_.pixels,sprites_->gaiji,sprites_->font,text_blink_visible());
        pause_.emplace(startup_clock_,sampled_main() ? input_latch_.actions() : std::uint16_t(pause::input_from_host(held)|0x1000u),[this](const pause::Event& event) {
            main_->apply_pause_text(event);
            if(event.kind==pause::Kind::gaiji)pause_text_.put_string(26,event.row,event.text,std::uint16_t(event.attribute));
            else if(event.kind==pause::Kind::ank)for(unsigned i=0;i<event.text.size();++i)
                pause_text_.put_character(26+int(i),event.row,std::uint8_t(event.text[i]),std::uint16_t(event.attribute));
        },patched_pause_);
        pause_->allow_replay_save(playback_ ? replay_step_>0 : can_save_replay());
    }
    std::filesystem::path op_save_directory() const {
        return assets_->save_directory.empty() ? score_file::HostStore::default_directory() : std::filesystem::path(assets_->save_directory);
    }
    void advance_tail(std::uint64_t ns,std::uint16_t held) {
        if(!ns)return;
        if(startup_) {
            startup_->advance_elapsed(ns,held,
                [this](std::uint64_t step){sound_timeline_->advance_elapsed(step);},
                [this]{const auto& resident=sound_timeline_->resident();
                    return resident ? resident->player().player().until_timer() : 0;});
            if(startup_->finished()) {
                application_.complete_op_startup(startup_->random_state(),startup_had_logo_);
                startup_.reset();startup_renderer_.reset();screen_=Screen::menu;
                if(pending_op_scores_) {
                    score_store_=std::make_unique<score_file::HostStore>(op_save_directory());pending_op_scores_=false;
                }
                if(score_store_)read_op_scores(false);
            }
        } else {
            startup_clock_.advance(ns);
            if(!replay_skip_sound_time_)sound_timeline_->advance_elapsed(ns);
        }
    }
    void advance_work(const sound::ElapsedWork& work) {
        // The sound owner rejects invalid work before either clock changes.
        sound_timeline_->advance_work(work);
        startup_clock_.advance(work.nanoseconds);
        // An external elapsed-time observer already covers completed work.
        // Logical headless admission retains sub-refresh time across calls.
        if(!text_time_origin_) {
            const auto elapsed=text_work_remainder_ns_+work.nanoseconds;
            const auto period=std::uint64_t(frame_period.count());
            text_refreshes_+=elapsed/period;text_work_remainder_ns_=elapsed%period;
        }
    }
    void ensure_op_sound() {
        if(application_.program()!=application::Program::op || setup_)return;
        if(sound_timeline_->program()!=application::Program::op ||
           sound_timeline_->generation()!=application_.generation()) {
            sound_timeline_->enter(application::Program::op,application_.generation(),application_.resident().config);
            startup_clock_.counter()=th04::portable::vsync::Counter{};
            startup_clock_.counter().start();
            if(assets_ && assets_->op_entry_work)
                for(const auto& work:assets_->op_entry_work(application_.generation()))advance_work(work);
            if(assets_ && assets_->full_startup)begin_startup();
            else sound_timeline_->op_title(application_.resident().demo_number!=0);
        }
    }
    void begin_startup() {
        namespace startup=th04::portable::op_startup;
        require_view(assets_ && !assets_->startup.logo.pixels.empty(),"startup resources missing");
        startup_had_logo_=!application_.resident().zunsoft_shown;
        startup_renderer_=std::make_unique<startup::Renderer>(assets_->startup);
        startup_=std::make_unique<startup::Scene>(assets_->startup,startup_had_logo_,application_.resident().demo_number!=0,
            [this](const startup::Event& e) {
                startup_renderer_->apply(e);
                sound_timeline_->startup(e);
                if(assets_->startup_work)
                    for(const auto& work:assets_->startup_work(e,application_.generation()))advance_work(work);
                if(e.kind==startup::Kind::logo_complete)application_.mark_op_logo_shown();
                if(startup_observer_)startup_observer_(e);
            },[this]{return sound_->song_measure();},application_.process_random_state(),0,startup_initial_palette_,&startup_clock_);
        screen_=Screen::startup;
    }
    void release_sound() {sound_timeline_->leave();sound_.reset();}
    void restore_practice_preferences() {
        if(!practice_persist_)return;
        std::ifstream in(op_save_directory()/"practice-settings.txt");
        if(!in)return;
        std::string magic;unsigned stage,kind,boss,phase,variant,attack=0,locked,late,fixed;std::uint32_t frame;
        practice::Settings s;
        if(!(in>>magic>>stage>>kind>>frame>>boss>>phase>>variant) || (magic!="TH04PRAC1" && magic!="TH04PRAC2"))return;
        if(magic=="TH04PRAC2" && !(in>>attack))return;
        if(!(in>>s.lives>>s.bombs>>s.power>>s.dream>>s.performance
            >>locked>>s.score>>s.continues>>s.extends>>s.misses>>s.bombs_used>>s.point_items>>s.graze>>s.power_overflow>>late>>fixed>>s.seed) ||
            stage>6 || kind>3 || boss>9 || phase>17 || variant>4 || attack>255 || (locked|late|fixed)>1)return;
        in>>std::ws;if(!in.eof())return;
        s.rank_lock=locked!=0;s.timedown=late!=0;s.fixed_seed=fixed!=0;
        const bool restored=practice_menu_.restore({std::uint8_t(stage),practice::TargetKind(kind),frame,
            std::uint8_t(boss),std::uint8_t(phase),std::uint8_t(variant),std::uint8_t(attack)},s);
        if(!restored)practice_menu_.restore({},s); // Route or Extra availability changed; keep valid numeric settings.
    }
    void save_practice_preferences() const {
        if(!practice_persist_)return;
        const auto& t=practice_menu_.target().target;const auto& s=practice_menu_.selected_settings();
        std::ostringstream out;
        out<<(t.attack ? "TH04PRAC2 " : "TH04PRAC1 ")<<unsigned(t.stage)<<' '<<unsigned(t.kind)<<' '<<t.frame<<' '<<unsigned(t.boss)<<' '
           <<unsigned(t.phase)<<' '<<unsigned(t.variant)<<' ';
        if(t.attack)out<<unsigned(t.attack)<<' ';
        out<<s.lives<<' '<<s.bombs<<' '<<s.power<<' '<<s.dream<<' '
           <<s.performance<<' '<<s.rank_lock<<' '<<s.score<<' '<<s.continues<<' '<<s.extends<<' '<<s.misses<<' '
           <<s.bombs_used<<' '<<s.point_items<<' '<<s.graze<<' '<<s.power_overflow<<' '<<s.timedown<<' '<<s.fixed_seed<<' '<<s.seed<<'\n';
        const auto line=out.str();
        try {th04::portable::configuration::HostStore::commit_file(op_save_directory()/"practice-settings.txt",Bytes(line.begin(),line.end()));}
        catch(const std::exception& e) {std::cerr<<"Practice settings: "<<e.what()<<'\n';}
    }
    void start_practice(practice::Target target,const practice::Settings& settings) {
        require_view(assets_ && score_store_ && practice::find_target(target,unsigned(practice_character_)),"Practice target/resources missing");
        saved_op_=application_;saved_clock_=startup_clock_;
        const auto& read_only=score_store_->file();
        practice_score_store_=std::make_unique<score_file::HostStore>(read_only.present() ?
            std::make_optional(read_only.bytes()) : std::nullopt);
        discard_recording();practice_target_=target;practice_settings_=settings;practice_confirm_guard_=true;practice_seed_retries_=0;
        application_.apply_options(menu_.options());
        try {
            resolve_practice_seed();
            application_.set_replay_seed(practice_seed_);
            application_.start_practice(target.stage,practice_character_,practice_shot_);
            release_sound();
            const bool warm=parked_practice_sprites_ && parked_practice_stage_==target.stage &&
                parked_practice_character_==practice_character_;
            if(warm)sprites_=std::move(parked_practice_sprites_);
            else {parked_practice_sprites_.reset();sprites_.reset();}
            screen_=Screen::main_handoff;install_main_scene(warm);
        } catch(const std::exception& e) {
            std::cerr<<"Practice start: "<<e.what()<<'\n';
            leave_practice();practice_message_="Cannot start this target";
        }
    }
    void leave_practice() {
        discard_recording();replay_terminal_prompt_=replay_slot_picker_=replay_overwrite_=false;
        release_sound();pause_.reset();dialog_scene_.reset();gameover_renderer_.reset();script_.reset();main_.reset();
        if(practice_target_ && sprites_ && loaded_stage_==practice_target_->stage) {
            parked_practice_stage_=loaded_stage_;parked_practice_character_=practice_character_;
            parked_practice_sprites_=std::move(sprites_);
        } else sprites_.reset();
        practice_score_store_.reset();practice_target_.reset();practice_building_=false;application_=saved_op_;startup_clock_=saved_clock_;
        pause_requested_=pause_quit_pending_=restart_held_=restart_escape_guard_=false;
        dialog_resume_indices_.clear();dialog_resume_frame_=0;
        input_initialized_=input_loop_active_=false;loaded_stage_=0;
        post_started_=post_finished_=second_pre_finished_=third_pre_finished_=false;
        fourth_pre_finished_=fifth_pre_finished_=sixth_pre_finished_=extra_pre_finished_=gengetsu_pre_finished_=false;
        extra_dialog_resources_={};extra_resource_events_.clear();completed_dialog_events_.clear();
        practice_completion_.clear();practice_confirm_guard_=true;screen_=Screen::practice_setup;
        sound_timeline_->enter(application::Program::op,application_.generation(),application_.resident().config);
        sound_timeline_->op_title(false);
    }
    void resolve_practice_seed() {
        if(practice_settings_.fixed_seed)practice_seed_=practice_settings_.seed;
        else {
            const auto previous=practice_seed_;
            practice_seed_=std::random_device{}();
            if(practice_seed_==previous)++practice_seed_;
        }
    }
    void restart_live_credit(bool internal_retry=false) {
        dialog_scene_.reset();gameover_renderer_.reset();script_.reset();main_.reset();
        release_sound();
        if(!practice_target_)sprites_.reset();
        post_started_=post_finished_=second_pre_finished_=third_pre_finished_=false;
        fourth_pre_finished_=fifth_pre_finished_=sixth_pre_finished_=extra_pre_finished_=gengetsu_pre_finished_=false;
        extra_dialog_resources_={};extra_resource_events_.clear();completed_dialog_events_.clear();
        if(practice_target_) {
            if(!internal_retry)practice_seed_retries_=0;
            resolve_practice_seed();
            application_.return_from_main({});
            application_.set_replay_seed(practice_seed_);
            application_.start_practice(practice_target_->stage,practice_character_,practice_shot_);
            const auto& file=score_store_->file();
            practice_score_store_=std::make_unique<score_file::HostStore>(file.present() ?
                std::make_optional(file.bytes()) : std::nullopt);
            screen_=Screen::main_handoff;
        } else application_.restart_credit();
        install_main_scene(practice_target_ && sprites_ && practice_scenery_cache_);
    }
    void install_main_scene(bool warm_practice=false) {
        input_latch_=pc98_input::Latch{};input_initialized_=false;input_loop_active_=false;
        dialog_resume_indices_.clear();dialog_resume_frame_=0;logic_fps_={};
        pause_.reset();pause_requested_=pause_quit_pending_=false;pause_graphics_=Frame{};pause_text_=registration::TextPlane{};
        if(!sprites_ && assets_ && !assets_->reimu.empty())sprites_=std::make_unique<MainSprites>(*assets_);
        if(!sprites_)return;
        loaded_stage_=application_.resident().resource_stage;
        const auto character=application_.resident().playchar;
        if(practice_target_ && !warm_practice)++practice_asset_loads_;
        if(warm_practice) {
            sprites_->reset_practice_graphics();
            if(loaded_stage_==6)sprites_->second->assets.transition=assets_->extra.transition;
            sprites_->reset_stage_bank(loaded_stage_ ? sprites_->second->assets.map_tiles :
                character==application::Playchar::reimu ? assets_->reimu_map_tiles : assets_->marisa_map_tiles);
            // seek_practice restores the prepared map and overlay below.
        } else if(loaded_stage_) {
            auto resource=loaded_stage_==1 ? assets_->stage2 : loaded_stage_==2 ? assets_->stage3 :
                loaded_stage_==3 ? assets_->stage4[unsigned(application_.resident().playchar)] :
                loaded_stage_==4 ? assets_->stage5 : loaded_stage_==5 ? assets_->stage6 : assets_->extra;
            // The normal Stage 6 process inherits CDG slot 16 from Stage 5.
            if(loaded_stage_==5)resource.backdrop=assets_->stage5.backdrop;
            require_view(!resource.standard.empty(),"first MAIN stage resources missing");
            sprites_->install_stage(std::make_unique<StageSprites>(resource,loaded_stage_));
            sprites_->standard=resource.standard;
        } else {
            sprites_->palette.palette=mpn_palette(application_.resident().playchar==application::Playchar::reimu ?
                assets_->reimu_map_tiles : assets_->marisa_map_tiles);
        }
        if(score_store_ && !playback_ && !practice_target_)score_store_=std::make_unique<score_file::HostStore>(score_store_->path().parent_path());
        auto* main_scores=practice_target_ ? practice_score_store_.get() : score_store_.get();
        begin_recording();
        main_=std::make_unique<gameplay::State>(application_,mode_,player::LifeState{},main_scores);
        main_->set_replay_input_writer([this](pc98_input::Snapshot value) {if(sampled_main())input_latch_.replay_input(value);});
        main_->set_input_tail([this]() -> std::optional<pc98_input::Snapshot> {
            if(!sampled_main())return std::nullopt;
            const auto value=poll_main(pc98_input::Operation::reset);input_loop_active_=false;return value;
        });
        // MAIN has its own counter BSS; process replacement keeps raster phase.
        startup_clock_.counter()=th04::portable::vsync::Counter{};
        startup_clock_.counter().start();
        main_->set_gameover_clock(&startup_clock_);
        const auto& r=application_.resident();
        if(r.demo_number)main_->set_demo_replay(assets_->replays[r.demo_number-1]);
        main_->set_gameover_sink([this](const gameover::Event& event) {
            if(gameover_renderer_) {
                gameover_renderer_->apply(event);
                if(event.kind==gameover::Kind::hud_score || event.kind==gameover::Kind::shot_level ||
                   event.kind==gameover::Kind::hud_lives || event.kind==gameover::Kind::hud_bombs)
                    gameover_renderer_->update_hud(main_->hud_text_plane());
            }
            if(gameover_observer_)gameover_observer_(event);
        });
        if(main_scores)main_->set_continue_save([this,main_scores](const auto& digits) {
            const auto& resident=application_.resident();
            main_scores->save_continue(std::uint8_t(resident.playchar),main_->rank(),
                resident.stage,main_->turbo(),digits,[this]{return application_.next_process_random();});
            if(recording_) {
                discard_recording();recording_notice_="Replay disabled after Continue";
            }
        });
        sound_timeline_->enter(application::Program::main,application_.generation(),r.config);
        main_->set_sound_sink([this](const sound::Action& a){sound_->handle(a);});
        focus_indicator_={};
        main_->load_stage(sprites_->standard);
        if(practice_target_) {
            practice_building_=practice_target_->kind==practice::TargetKind::boss;
            practice_build_steps_=0;
            // These are the first ticks after the verified final STD records;
            // the regular scroll/page/dialogue gates still decide boss entry.
            // Stage 3 is exceptional: Elly enters before the STD terminator.
            constexpr unsigned after_last_wave[]{5929,6831,7832,12389,5501,4901,10851};
            const auto frame=practice_building_ ? after_last_wave[loaded_stage_] : practice_target_->frame;
            if(warm_practice && (!practice_scenery_cache_ || practice_scenery_cache_->stage!=loaded_stage_ ||
               practice_scenery_cache_->character!=unsigned(character) || practice_scenery_cache_->frame!=frame)) {
                const auto& map=loaded_stage_ ? sprites_->second->assets.map : assets_->map;
                sprites_->background=stage::Background(map,sprites_->standard);
            }
            auto scenery=main_->seek_practice(sprites_->background,frame,&practice_scenery_cache_);
            main_->apply_practice_settings(practice_settings_);
            if(loaded_stage_==3)sprites_->second->carpet=scenery.carpet;
            if(loaded_stage_==4) {
                sprites_->second->stars=scenery.stars;
                sprites_->second->star_draws=std::move(scenery.star_draws);
            }
        }
        load_stage_song();
        main_->set_player_palette({sprites_->palette.palette[42],sprites_->palette.palette[43],sprites_->palette.palette[44]});
        const auto& scripts=loaded_stage_ ? sprites_->second->assets.dialog_scripts : sprites_->scripts;
        script_=std::make_unique<dialog::Script>(scripts[unsigned(r.playchar)]);
        if(practice_target_)stage_eyecatch_frame_.reset();
        else begin_stage_eyecatch();
    }
    // Original stage_session_init holds EYE until vsync_Count2 reaches 128,
    // then calls palette_black_out(1). The subsequent TRAM reveal is already
    // simulated by MAIN; only its visibility is conditional.
    static constexpr unsigned eyecatch_hold_end=128,eyecatch_ticks=146;
    void begin_stage_eyecatch() {
        stage_eyecatch_frame_.reset();
        if(!stage_eyecatch_enabled_ || !menu_.visual().show_stage_intro || !main_ ||
            application_.resident().demo_number || practice_building_ || main_->frames()>1 ||
            (playback_ && replay_show_from_ && replay_step_+1<replay_show_from_))return;
        const auto rank=main_->rank();
        const CdgSheet logo(assets_->stage_eyecatches.at(rank));
        require_view(logo.width==384 && logo.height==176 && assets_->stage_eyecatch_rgb.size()==48,
            "Invalid stage eyecatch assets");
        std::transform(assets_->stage_eyecatch_rgb.begin(),assets_->stage_eyecatch_rgb.end(),eyecatch_palette_.begin(),
            [](auto v){return std::uint8_t((v&15u)*17u);});
        // CDG contains an alpha plane, but the original loads and blits only
        // its four color planes. Decode once, independently of MAIN's pages.
        const unsigned first=logo.layout==CdgSheet::alpha_and_colors ? 1 : 0;
        eyecatch_pixels_.resize(logo.width*logo.height);
        for(unsigned y=0;y<logo.height;++y)for(unsigned x=0;x<logo.width;++x) {
            unsigned ink=0;
            for(unsigned bit=0;bit<4;++bit)if(logo.bit(0,first+bit,x,y))ink|=1u<<bit;
            eyecatch_pixels_[y*logo.width+x]=std::uint8_t(ink);
        }
        stage_eyecatch_frame_=0;
    }
    Frame render_stage_eyecatch() const {
        Frame frame{640,400,std::vector<std::uint32_t>(640*400,0xff000000u)};
        const auto tick=*stage_eyecatch_frame_;
        const auto tone=tick<=17 ? std::min(100,6*int(tick)) :
            tick<eyecatch_hold_end ? 100 : std::max(0,100-6*int(tick-eyecatch_hold_end));
        const auto colors=th04::portable::pc98_palette::argb(eyecatch_palette_,tone);
        for(unsigned y=0;y<176;++y)for(unsigned x=0;x<384;++x)
            frame.pixels[(112+y)*640+32+x]=colors[eyecatch_pixels_[y*384+x]];
        put_main_text(frame,*sprites_,*main_,0,text_blink_visible(),false);
        return frame;
    }
    void load_stage_song() {
        if(!sound_ || application_.resident().demo_number)return;
        const auto& r=application_.resident();std::string name="ST00";
        name[3]=char(r.stage_ascii);if(!loaded_stage_)name[2]=char('0'+unsigned(r.playchar));
        sound_->handle({sound::ActionKind::load,0x600,name});
        sound_->handle({sound::ActionKind::command,0,{}});
    }
    void capture_gameover_graphics() {
        if(gameover_renderer_ || main_->life().miss_time!=1 || main_->score().remaining_lives!=1)return;
        // Last completed software display, independently of repaint cadence,
        // before the player/STD prefix advances. Keep graphics and TRAM apart.
        auto frozen=render_live_main();
        auto palette=sprites_->palette.palette;
        if(main_->boss_active())for(unsigned channel=0;channel<3;++channel)
            palette[channel]=main_->boss_snapshot().palette_zero[channel];
        for(unsigned channel=0;channel<3;++channel)palette[42+channel]=main_->life().palette14[channel];
        gameover_renderer_=std::make_unique<gameover::Renderer>(sprites_->gaiji,assets_->font_bitmap,
            std::move(frozen.indices),palette,main_text_plane(*main_,application_.resident().demo_number));
    }
    void begin_registration(std::uint16_t held,unsigned weight) {
        require_view(application_.program()==application::Program::maine && bool(score_store_),
                     "registration requires MAINE and native storage");
        const auto& resident=application_.resident();
        if(sound_timeline_->program()!=application::Program::maine ||
           sound_timeline_->generation()!=application_.generation())
            sound_timeline_->enter(application::Program::maine,application_.generation(),resident.config);
        registration::Run run{resident.stage,resident.config.rank,
            std::uint8_t('0'+unsigned(resident.playchar)),std::uint8_t(resident.shot_type),
            std::uint8_t(resident.config.turbo),std::uint8_t(resident.end_sequence),resident.score_digits};
        registration_assets_=assets_->registration;registration_assets_.text_weight=weight;
        registration_=std::make_unique<registration::Scene>(registration_assets_,run,
            score_store_->file(),[this] {return application_.next_process_random();},
            registration::input_from_main_actions(held),
            [this](const score_file::Operation& operation) {score_store_->apply(operation);},
            [this](const registration::Event& e){sound_timeline_->registration(e);},&startup_clock_);
        screen_=Screen::maine;
    }
    std::uint64_t advance_registration(std::uint64_t ns,std::uint16_t held) {
        auto remaining=std::uint64_t(0);
        if(registration_->timed())remaining=registration_->advance_elapsed(ns,
            [held]{return registration::input_from_main_actions(held);},
            [this](std::uint64_t step){sound_timeline_->advance_elapsed(step);});
        else registration_->advance(registration::input_from_main_actions(held));
        if(registration_->finished()) {
            sound_timeline_->handle({sound::ActionKind::command,0x204});
            application_.finish_maine();
            registration_.reset();ending_.reset();restore_fresh_op();
        }
        return remaining;
    }
    void read_op_scores(bool reload_configuration=true) {
        require_view(application_.program()==application::Program::op && score_store_,"OP score reading requires its fresh process/storage");
        // Each OP process observes the closed physical file, not a preceding
        // process's retained File snapshot or already-decoded score buffers.
        const auto directory=score_store_->path().parent_path();
        if(configuration_store_ && reload_configuration) {
            configuration_store_=std::make_unique<th04::portable::configuration::HostStore>(directory);
            application_.apply_options(configuration_store_->options());
            if(configuration_store_->setup_required()) {begin_setup();return;}
        }
        ensure_op_sound();
        score_store_=std::make_unique<score_file::HostStore>(directory);
        op_scores_=op_score::State{};
        op_scores_.read(score_store_->file(),application_.resident().config.rank,
            [this]{return application_.next_process_random();});
        for(const auto& operation:score_store_->file().operations())score_store_->apply(operation);
        menu_=menu::State(op_scores_.extra_unlocked(),application_.resident().config,
            configuration_store_ ? configuration_store_->language() : menu_.language(),menu_.visual());
    }
    void save_configuration(bool exiting) {
        if(configuration_store_)configuration_store_->save(application_.resident().config,exiting);
    }
    void begin_setup() {
        require_view(assets_ && !assets_->setup.windows.empty() && configuration_store_ && configuration_store_->setup_required(),"setup assets/configuration missing");
        setup_renderer_=std::make_unique<th04::portable::op_setup::Renderer>(assets_->setup);
        setup_=std::make_unique<th04::portable::op_setup::Scene>([this](const th04::portable::op_setup::Event& e) {
            setup_renderer_->apply(e);if(setup_observer_)setup_observer_(e);
        });screen_=Screen::setup;frame_=render();
    }
    void restore_fresh_op() {
        require_view(!playback_,"Replay cannot hand off to live OP");
        discard_recording();
        pause_.reset();pause_requested_=pause_quit_pending_=false;pause_graphics_=Frame{};pause_text_=registration::TextPlane{};
        require_view(application_.program()==application::Program::op,"fresh OP requires completed process handoff");
        release_sound();
        // MAINE owners have already been released. Configuration loading can
        // repaint, so publish the OP screen before reloading its host file.
        screen_=Screen::menu;
        demo_idle_=demo::Idle{};menu_frame_options_.reset();demo_frozen_={};demo_palette_={};demo_colors_={};
        startup_initial_palette_={};
        sprites_.reset();extra_selection_control_=false;
        if(assets_->full_startup) {
            score_store_.reset();pending_op_scores_=true;
            if(configuration_store_)enable_configuration();
        } else read_op_scores();
        music_state_=op_music::State{};music_.reset();music_renderer_.reset();title_resources_.reset();music_return_requests_.clear();
        selection_=selection::State{};screen_=setup_ ? Screen::setup : Screen::menu;loaded_stage_=0;
        post_started_=post_finished_=second_pre_finished_=third_pre_finished_=false;
        fourth_pre_finished_=fifth_pre_finished_=sixth_pre_finished_=extra_pre_finished_=gengetsu_pre_finished_=false;extra_dialog_resources_=th04::portable::extra_dialog::Resources{};extra_resource_events_.clear();completed_dialog_events_.clear();
        if(assets_->full_startup)ensure_op_sound();
    }
public:
    const std::vector<maine::ScoreBoundary>& last_score_boundaries() const {return last_score_boundaries_;}
private:
    void apply_extra_dialog_resources(const std::vector<th04::portable::extra_dialog::Resource>& requests) {
        using Kind=th04::portable::extra_dialog::Kind;
        for(const auto& request:requests) {
            if(request.kind==Kind::free)sprites_->free_cdg(request.slot);
            else if(request.kind==Kind::faces) {
                if(request.slot==8) {
                    const unsigned file=request.name=="bss7.cd2" ? 0 : 1;
                    sprites_->extra_faces=std::make_unique<CdgSheet>(assets_->extra_defeat_faces[file]);
                    for(unsigned i=0;i<sprites_->boss_portraits().image_count;++i)sprites_->cdg_released[8+i]=false;
                } else for(unsigned i=2;i<8;++i)sprites_->cdg_released[i]=false;
            } else sprites_->cdg_released[0]=false; // Owned cached Bomb picture.
        }
        extra_resource_events_.insert(extra_resource_events_.end(),requests.begin(),requests.end());
    }
    void finish_extra_dialog_resources() {
        apply_extra_dialog_resources(extra_dialog_resources_.finish(unsigned(application_.resident().playchar)));
    }
    Frame render_live_main(std::optional<int> tone={},bool visual_aids=false,
                           const RenderMotion* motion_history=nullptr,double progress=1) const {
        const auto* retained=!dialog_resume_indices_.empty() && main_->frames()==dialog_resume_frame_
            ? &dialog_resume_indices_ : nullptr;
        const bool show_graze=visual_aids && menu_.visual().show_graze && !application_.resident().demo_number;
        const auto* focus=visual_aids && menu_.visual().hitboxes!=menu::Hitboxes::off &&
            !application_.resident().demo_number && !main_->life().miss_time && !main_->life().respawn_time
            ? &focus_indicator_ : nullptr;
        return render_main(*sprites_,*main_,application_.resident().playchar,tone,retained,show_graze,motion_history,progress,focus);
    }
    void begin_dialog(bool post,const Frame* front=nullptr) {
        focus_indicator_={};
        if(loaded_stage_==6)
            apply_extra_dialog_resources(extra_dialog_resources_.begin(unsigned(application_.resident().playchar)));
        // Easy uses a newly loaded _DM04B/_DM14B script, not the normal
        // post-dialogue tail retained after the pre-boss '#' terminator.
        if(post && main_->bad_yuuka5_dialog()) {
            require_view(assets_ && !assets_->stage5.bad_dialog_scripts[unsigned(application_.resident().playchar)].empty(),"Yuuka5 bad dialogue missing");
            script_=std::make_unique<dialog::Script>(assets_->stage5.bad_dialog_scripts[unsigned(application_.resident().playchar)]);
        }
        post_started_=post;dialog_scene_=std::make_unique<DialogScene>(*sprites_,*script_,front ? *front : render_live_main(main_->palette_tone_before_frame()),unsigned(application_.resident().playchar),[this](const sound::Action& a){if(sound_)sound_->handle(a);},[this] {
            // A palette-bearing BFNT replaces the live player color as well.
            main_->set_player_palette({sprites_->palette.palette[42],sprites_->palette.palette[43],sprites_->palette.palette[44]});
        });
    }
    // Immutable decoded archive inputs survive native scenes. Rebuild their
    // active menu owners after Music Room's original cdg_free_all boundary.
    struct TitleResources {
        Bytes numbers,commands,arrows,faces;
        CdgSheet numerals,labels,cursors,portraits;
        PiImage background;
        TitleResources(const FrontEnd& scene,const PiImage& picture)
            :numbers(scene.numerals_.bytes),commands(scene.labels_.bytes),arrows(scene.cursors_.bytes),faces(scene.portraits_.bytes),
             numerals(numbers),labels(commands),cursors(arrows),portraits(faces),background(picture) {}
    };
    void restore_music_menu() {
        require_view(assets_ && application_.program()==application::Program::op,"Music return requires retained OP");
        title_resources_=std::make_unique<TitleResources>(*this,assets_->ranking.graphics.pictures.at("OP1.PI"));
        music_return_requests_={"main_cdg_load","access 1","load op1.pi","palette","picture","free","copy 0","tone 100"};
        menu_=menu::State(op_scores_.extra_unlocked(),menu_.options(),menu_.language(),menu_.visual());screen_=Screen::menu;
    }
    struct BossGuide {
        int maximum=0,next=-1,deadline=0,clock=0,rage=0;
        bool rounds=false;
        std::vector<int> cuts;
    };
    static BossGuide boss_guide(practice::Boss actor,const orange::Snapshot& b,int stage_frame,
                                unsigned elly_group,unsigned marisa_variant,unsigned mugetsu_cycle) {
        using B=practice::Boss;
        const int p=b.phase;
        BossGuide g;g.clock=b.phase_frame;
        const auto hp=[&]{g.next=std::max(0,int(b.end_hp));};
        const auto rounds=[&](int limit,int count,int rage=0){g.deadline=limit;g.clock=count;g.rage=rage;g.rounds=true;};
        switch(actor) {
        case B::orange:
            g.maximum=3050;g.cuts={1950,450};
            if(p>=2&&p<=4)hp();
            // The 16th selection exits before firing; count the 15 playable rounds.
            if(p==2)rounds(15,std::max(0,int(b.additional[15])-1));
            if(p==3 || p==4) {
                g.deadline=(p==3 ? 1501 : 601)+(b.mode==0 ? 129 : 0);
                // The same phase clock resets once, when the setup ends.
                if(p==4)g.rage=320+(b.mode==0 ? 129 : 0);
            }
            break;
        case B::kurumi:
            g.maximum=4800;g.cuts={3300,2050,550};
            if(p>=2&&p<=5)hp();
            if(p==2||p==4)rounds(11,b.patterns_or_bonus);
            if(p==3||p==5)g.deadline=(p==3?2001:700)+(b.mode==0 ? (p==3?128:65) : 0);
            break;
        case B::elly: {
            g.maximum=6000;g.cuts={4700,3300,2100,700};
            if(p==1){g.deadline=9240;g.clock=stage_frame;}
            if(p==2)g.deadline=32;
            if(p==3) {
                const auto group=elly_group;
                g.next=group<4 ? g.cuts[group] : 0;
                rounds(int(std::min(unsigned(group),4u)+1)*8,b.patterns_or_bonus);
            }
            break;
        }
        case B::marisa: {
            g.maximum=6000;g.cuts={4500,2500,1000};
            if(p==2) {
                g.next=marisa_variant<3 ? g.cuts[marisa_variant] : 0;
                rounds(52,b.patterns_or_bonus);
            }
            break;
        }
        case B::reimu:
            g.maximum=9100;g.cuts={7900,6300,4500,2700,900};
            switch(p){case 2: hp();rounds(9,b.patterns_or_bonus);break;case 4:hp();rounds(18,b.patterns_or_bonus);break;
            case 6:hp();rounds(11,b.patterns_or_bonus);break;case 8:hp();rounds(10,b.patterns_or_bonus);break;
            case 9:hp();rounds(12,b.patterns_or_bonus);break;case 11:hp();g.deadline=1000;break;default:break;}
            break;
        case B::yuuka5:
            g.maximum=9000;g.cuts={7900,7100,6000,5200,4100,3300,2100,900};
            // The two laser interludes use fixed time, not an HP check.
            if(p==13||p==16){g.deadline=288;g.rage=192;}
            else if(p==4||p==7||p==10){hp();g.deadline=501;}
            else if(p==17){hp();g.deadline=1000;}
            else if(p==2||p==5||p==8||p==11||p==14){hp();rounds(4,b.patterns_or_bonus);}
            break;
        case B::yuuka6:
            g.maximum=13300;g.cuts={10600,7600,5400,3400,1200};
            if(p==2||p==4||p==8||p==12||p==14){hp();rounds(p==14?18:10,b.patterns_or_bonus);}
            if(p==16){hp();g.deadline=2500;}
            break;
        case B::mugetsu:
            g.maximum=9400;g.cuts={3700};
            if(p==2){hp();rounds(36,int(mugetsu_cycle),32);}
            if(p==6){hp();g.deadline=4000;g.rage=3000;}
            break;
        case B::gengetsu:
            g.maximum=18700;g.cuts={14700,12700,8900,5500,3000};
            if(p>=2&&p<=5){hp();rounds(22,b.patterns_or_bonus,18);}
            if(p==7||p==8){hp();g.deadline=p==7?1500:5000;if(p==8)g.rage=3001;}
            break;
        }
        return g;
    }
    void render_visual_aids(Frame& frame) const {
        if(application_.resident().demo_number)return;
        const auto& visual=menu_.visual();
        const auto shake=main_->playfield_shift();
        const auto floor16=th04::portable::motion::floor_pixel;
        const auto pixel=[&](int x,int y,std::uint32_t rgb) {
            x+=shake.x;y+=shake.y;
            if(x>=32 && x<416 && y>=16 && y<384)frame.pixels[y*640+x]=rgb;
        };
        // Draw shadows first so overlapping hazards cannot obscure cyan edges.
        if(visual.hitboxes==menu::Hitboxes::all)for(int margin:{1,0})for(const auto& b:main_->contacts()) {
            const auto r=th04::portable::motion::contact_pixels(b);
            const int x0=32+r.left-margin,x1=32+r.right+margin;
            const int y0=16+r.top-margin,y1=16+r.bottom+margin;
            const auto color=margin ? 0xff063342u : 0xff00ffffu;
            for(int x=std::max(32-int(shake.x),x0);x<=std::min(415-int(shake.x),x1);++x) {
                pixel(x,y0,color);pixel(x,y1,color);
            }
            for(int y=std::max(16-int(shake.y),y0+1);y<=std::min(383-int(shake.y),y1-1);++y) {
                pixel(x0,y,color);pixel(x1,y,color);
            }
        }
        if(visual.hitboxes!=menu::Hitboxes::off && !main_->life().miss_time && !main_->life().respawn_time) {
            const auto p=main_->player().position().current;
            const unsigned opacity=visual.hitboxes==menu::Hitboxes::all ? 100 : focus_indicator_.marker_opacity();
            draw_focus_marker(frame,32+floor16(p.x)+shake.x,16+floor16(p.y)+shake.y,opacity,visual.hitbox_center_dot);
        }
        const bool boss=main_->boss_active();
        const bool mid=!boss && main_->midboss_state().active;
        if(!visual.more_info && !(practice_target_ && (boss || mid)))return;
        PiImage ink;ink.palette.fill(255);ink.palette[15*3]=160;ink.palette[15*3+1]=220;
        // HUD labels use their own colors, independently of the stage's
        // indexed palette, and must not modify the retained graphics indices.
        const auto draw_label=[&](int x,int y,const std::string& s,unsigned color) {
            Bytes indices;indices.swap(frame.indices);
            const bool ready=frame.colors_ready;frame.colors_ready=false;
            menu_text(frame,ink,&menu_font_,x,y,s.c_str(),color);
            frame.colors_ready=ready;indices.swap(frame.indices);
        };
        const auto text=[&](int x,int y,const std::string& s){draw_label(x,y,s,15);};
        const auto right=[&](int y,const std::string& s){text(624-menu_text_width(s.c_str()),y,s);};
        if(visual.more_info) {
            text(448,8,"FRAME "+std::to_string(main_->frames()));
            if(practice_target_)text(448,24,"SEED "+std::to_string(practice_seed_));
            right(336,std::to_string(main_->score().power)+"  Lv "+std::to_string(shot::level_for_power(main_->score().power)));
            right(368,"RANK "+std::to_string(main_->performance()));
            if(measure_fps() && logic_fps_.hundredths())
                right(384,"FPS "+format_hundredths(logic_fps_.hundredths()));
        }
        if(boss) {
            const auto& b=main_->boss_snapshot();
            const auto actor=main_->gengetsu_active()?practice::Boss::gengetsu:main_->mugetsu_active()?practice::Boss::mugetsu:
                main_->yuuka6_active()?practice::Boss::yuuka6:main_->yuuka5_active()?practice::Boss::yuuka5:
                main_->marisa_active()?practice::Boss::marisa:main_->reimu_active()?practice::Boss::reimu:
                main_->elly_active()?practice::Boss::elly:main_->kurumi_active()?practice::Boss::kurumi:practice::Boss::orange;
            text(448,112,std::string(practice::boss_name(actor))+" P"+std::to_string(b.phase));
            if(b.phase>=254)right(128,"RETIRING");
            else {
                const auto g=boss_guide(actor,b,int(main_->frames()),
                    main_->elly_active() ? main_->elly()->snapshot().pattern_group : 0,
                    main_->marisa_active() ? main_->marisa()->snapshot().variant : 0,
                    main_->mugetsu_active() ? main_->mugetsu()->snapshot().cycle : 0);
                const auto hp=std::clamp(int(b.hp),0,g.maximum);
                if(visual.more_info) {
                    right(112,std::to_string(hp)+"/"+std::to_string(g.maximum));
                    if(g.next>0)right(128,"> "+std::to_string(g.next));
                    else if(g.next==0)right(128,"FINAL");
                    // Original GAMEFT health bar: eight 16px cells, column 56,
                    // row 9, ink on glyph rows 4..11. Do not redraw its fill.
                    const auto mark=[&](int cut,std::uint32_t color) {
                        if(cut<=0 || cut>=g.maximum)return;
                        const int x=448+cut*128/g.maximum;
                        for(int y=148;y<156;++y)frame.pixels[y*640+x]=color;
                    };
                    if(main_->hud_hp_previous()>0) {
                        for(int cut:g.cuts)if(cut!=g.next)mark(cut,0xff596579u);
                        mark(g.next,0xffffc45cu);
                    }
                } else right(128,"HP "+std::to_string(hp));
                const auto remaining=[&](int limit){
                    const int rest=std::max(0,limit-g.clock);
                    if(g.rounds)return std::to_string(rest)+"R";
                    const auto tenths=(std::uint64_t(rest)*host_window::period_ns+99'999'999)/100'000'000;
                    return std::to_string(tenths/10)+"."+std::to_string(tenths%10)+"s";
                };
                if(g.deadline)right(160,"TIME "+remaining(g.deadline));
                else right(160,"PHASE F "+std::to_string(b.phase_frame));
                if(g.rage) {
                    ink.palette[14*3]=255;ink.palette[14*3+1]=168;ink.palette[14*3+2]=80;
                    const auto s=g.clock>=g.rage ? std::string("ENRAGED") : "RAGE "+remaining(g.rage);
                    draw_label(448,160,s,14);
                } else if(main_->marisa_active())text(448,160,"BITS "+std::to_string(main_->marisa()->snapshot().alive));
            }
        } else if(mid) {
            const auto& m=main_->midboss_state();
            text(448,112,"Midboss P"+std::to_string(m.phase));
            if(loaded_stage_!=6)right(128,"HP "+std::to_string(std::max(0,int(m.hp))));
            right(160,"PHASE F "+std::to_string(m.phase_frame));
        }
    }
    Frame render_practice() const {
        Frame frame{640,400,std::vector<std::uint32_t>(256000,0xff101020u)};
        PiImage ink;ink.palette.fill(255);ink.palette[15*3+2]=96;
        const auto text=[&](int x,int y,const std::string& value,bool focus=false) {
            menu_text(frame,ink,&menu_font_,x,y,value.c_str(),focus ? 15 : 7);
        };
        const auto& target=practice_menu_.target();
        text(48,24,practice_menu_.advanced() ? "Practice - Advanced Settings" : "Practice Setup",true);
        text(480,24,std::string(practice_character_==application::Playchar::reimu ? "Reimu" : "Marisa")+
            (practice_shot_==application::ShotType::a ? " A" : " B"));
        if(screen_==Screen::practice_result) {
            text(48,118,practice_completion_,true);
            text(48,150,std::string(practice::stage_label(target.target.stage))+" / "+std::string(target.label));
            text(48,188,"Score: "+std::to_string(std::uint64_t(main_->awarded_score_units())*10));
            if(replay_terminal_prompt_) {
                text(48,236,replay_terminal_selected_==0 ? "> Save Replay" : "  Save Replay",replay_terminal_selected_==0);
                text(48,260,replay_terminal_selected_==1 ? "> Do Not Save" : "  Do Not Save",replay_terminal_selected_==1);
                text(48,360,"Up/Down: Select    Z: OK    Esc: Skip");
            } else text(48,360,"Z: Retry    Esc: Practice Setup");
            return frame;
        }
        int visible=0;
        for(std::size_t row=0;row<practice_menu_.row_count();++row) {
            if(!practice_menu_.row_visible(row))continue;
            const bool selected=practice_menu_.row()==row;
            const int y=(practice_menu_.advanced() ? 70 : 52)+visible++*16;
            text(48,y,std::string(selected ? "> " : "  ")+practice_menu_.label(row),selected);
            auto value=practice_menu_.value(row);
            if(!practice_menu_.advanced() && row==unsigned(practice::Row::power))
                value+="  Lv "+std::to_string(shot::level_for_power(std::uint8_t(practice_menu_.selected_settings().power)));
            text(270,y,value,selected);
        }
        text(48,348,practice_message_.empty() ? "Clean start. No Story scores or replays." : practice_message_,!practice_message_.empty());
        text(48,374,practice_menu_.editing_number() ? "0-9: Type   Backspace: Erase   Enter: Apply   Esc: Cancel" :
            practice_menu_.direct_entry() ? "0-9: Type   Hold Left/Right: Fast   Enter: Edit" :
            practice_menu_.repeats_number() ? "Up/Down: Row   Hold Left/Right: Fast   Esc: Back" :
            "Up/Down: Row   Left/Right: Change   Z: OK   Esc: Back");
        return frame;
    }
    enum class Screen { menu, selection, main_handoff, maine,ranking,music,demo_start,demo_end,setup,startup,practice_setup,practice_result };

    Frame render(const RenderMotion* motion_history=nullptr,double progress=1) const {
        switch (screen_) {
        case Screen::practice_setup:return render_practice();
        case Screen::practice_result:
            if(replay_slot_picker_)return render_replay_slots();
            return render_practice();
        case Screen::startup: {
            Frame frame{640,400,std::vector<std::uint32_t>(256000)};
            const auto rgb=startup_renderer_->rgb();frame.indices=startup_renderer_->page(startup_renderer_->shown());
            for(unsigned i=0;i<frame.pixels.size();++i)frame.pixels[i]=0xff000000u|(unsigned(rgb[i*3])<<16)|(unsigned(rgb[i*3+1])<<8)|rgb[i*3+2];
            return frame;
        }
        case Screen::setup: {
            Frame frame{640,400,std::vector<std::uint32_t>(256000)};
            const auto rgb=setup_renderer_->rgb(setup_->tone());const auto& canvas=setup_renderer_->canvas();
            frame.indices=canvas.page(canvas.shown_page());
            for(unsigned i=0;i<frame.pixels.size();++i)frame.pixels[i]=0xff000000u|(unsigned(rgb[i*3])<<16)|(unsigned(rgb[i*3+1])<<8)|rgb[i*3+2];
            return frame;
        }
        case Screen::demo_start: {
            auto frame=demo_frozen_;
            if(demo_fade_->published()) {
                for(unsigned at=0;at<frame.pixels.size();++at)frame.pixels[at]=demo_colors_.at(frame.indices[at]);
            }
            return frame;
        }
        case Screen::demo_end: {
            if(!demo_fade_->published())return demo_frozen_;
            auto frame=render_live_main(demo_fade_->tone());
            put_main_text(frame,*sprites_,*main_,application_.resident().demo_number,text_blink_visible());return frame;
        }
        case Screen::music: {
            Frame frame{640,400,std::vector<std::uint32_t>(256000)};
            const auto rgb=music_renderer_->rgb(music_->tone());const auto& canvas=music_renderer_->canvas();
            frame.indices=canvas.page(canvas.shown_page());
            for(unsigned i=0;i<frame.pixels.size();++i)frame.pixels[i]=0xff000000u|(unsigned(rgb[i*3])<<16)|(unsigned(rgb[i*3+1])<<8)|rgb[i*3+2];
            return frame;
        }
        case Screen::ranking: {
            Frame frame{640,400,std::vector<std::uint32_t>(256000)};
            const auto rgb=ranking_renderer_->rgb(0,ranking_->tone());
            frame.indices=ranking_renderer_->canvas().page(0);
            for(unsigned i=0;i<frame.pixels.size();++i)frame.pixels[i]=0xff000000u|(unsigned(rgb[i*3])<<16)|(unsigned(rgb[i*3+1])<<8)|rgb[i*3+2];
            return frame;
        }
        case Screen::menu: {
            if(replay_enabled_ && menu_.screen()==menu::Screen::replay)return render_replay_list();
            const auto* patch=patch_labels_ ? &*patch_labels_ : nullptr;
            const auto& bg=title_resources_ ? title_resources_->background : title_background_;
            auto frame=title_resources_ ? render_menu(bg,title_resources_->numerals,title_resources_->labels,title_resources_->cursors,menu_,&menu_font_,patch)
                : render_menu(bg,numerals_,labels_,cursors_,menu_,&menu_font_,patch);
            if(display_warning_ && menu_.screen()==menu::Screen::options && menu_.selection()!=unsigned(menu::OptionChoice::language))
                menu_text(frame,bg,&menu_font_,320,384,"Display mode unavailable",15,true);
            return frame;
        }
        case Screen::selection:
            return (selection_.screen() == selection::Screen::playchar)
                ? render_character_selection(
                    selection_background_, title_resources_ ? title_resources_->portraits : portraits_, selection_, menu_.language(), &menu_font_
                )
                : render_shot_selection(
                    selection_background_, title_resources_ ? title_resources_->portraits : portraits_, selection_, menu_.language(), &menu_font_,
                    op_scores_.snapshot().cleared[portrait_image(selection_.playchar())][extra_ ? 4 : std::min<unsigned>(menu_.options().rank,3)]
                );
        case Screen::maine:
            if(extra_route_) {
                if(extra_route_->phase()==maine::ExtraPhase::main_fade) {
                    auto frame=render_live_main(extra_route_->main_tone());
                    put_main_text(frame,*sprites_,*main_,application_.resident().demo_number,text_blink_visible());return frame;
                }
                Frame frame{640,400,std::vector<std::uint32_t>(640*400,0xff000000u)};
                if(const auto* registration=extra_route_->registration_scene()) {
                    const auto rgb=registration->renderer().rgb(0,registration->tone());
                    for(unsigned i=0;i<frame.pixels.size();++i)
                        frame.pixels[i]=0xff000000u|(unsigned(rgb[i*3])<<16)|(unsigned(rgb[i*3+1])<<8)|rgb[i*3+2];
                } else {
                    const auto* congratulations=extra_route_->congratulations_scene();
                    const auto* verdict=extra_route_->verdict_scene();
                    const auto* canvas=congratulations ? &congratulations->canvas() : verdict ? &verdict->canvas() : nullptr;
                    if(!canvas)return frame;
                    PiImage palette;palette.palette=canvas->palette();
                    palette.palette=th04::portable::pc98_palette::shown_palette(palette.palette,
                        congratulations ? congratulations->animation().tone() : verdict->tone());
                    const auto& page=canvas->page(canvas->shown_page());
                    const auto colors=palette_colors(palette);
                    for(unsigned y=0;y<400;++y)for(unsigned x=0;x<640;++x)
                        frame.pixels[y*640+x]=colors[page[((y+unsigned(canvas->scroll()))%400)*640+x]];
                }
                return frame;
            }
            if(score_route_) {
                Frame frame{640,400,std::vector<std::uint32_t>(640*400,0xff000000u)};
                if(const auto* registration=score_route_->registration_scene()) {
                    const auto rgb=registration->renderer().rgb(0,registration->tone());
                    for(unsigned i=0;i<frame.pixels.size();++i)
                        frame.pixels[i]=0xff000000u|(unsigned(rgb[i*3])<<16)|(unsigned(rgb[i*3+1])<<8)|rgb[i*3+2];
                } else if(const auto* verdict=score_route_->verdict_scene()) {
                    const auto& canvas=verdict->canvas();PiImage palette;palette.palette=canvas.palette();
                    palette.palette=th04::portable::pc98_palette::shown_palette(palette.palette,verdict->tone());
                    const auto& page=canvas.page(canvas.shown_page());
                    const auto colors=palette_colors(palette);
                    for(unsigned y=0;y<400;++y)for(unsigned x=0;x<640;++x)
                        frame.pixels[y*640+x]=colors[page[((y+unsigned(canvas.scroll()))%400)*640+x]];
                }
                return frame;
            }
            if(registration_) {
                const auto rgb=registration_->renderer().rgb(0,registration_->tone());
                Frame frame{640,400,std::vector<std::uint32_t>(640*400)};
                for(unsigned i=0;i<frame.pixels.size();++i)
                    frame.pixels[i]=0xff000000u|(unsigned(rgb[i*3])<<16)|(unsigned(rgb[i*3+1])<<8)|rgb[i*3+2];
                return frame;
            }
            if(ending_->phase()==maine::Phase::main_fade) {
                auto frame=render_live_main(ending_->main_tone());
                put_main_text(frame,*sprites_,*main_,application_.resident().demo_number,text_blink_visible());
                return frame;
            } else {
                const auto* staff=ending_->staff_scene();
                const auto* scene=ending_->scene();
                const auto* verdict=ending_->verdict_scene();
                const auto* congratulations=ending_->congratulations_scene();
                const auto* canvas=congratulations ? &congratulations->canvas() : verdict ? &verdict->canvas() : static_cast<const cutscene::Canvas*>(scene);
                Frame frame{640,400,std::vector<std::uint32_t>(640*400)};
                PiImage palette;palette.palette=staff ? staff->palette() : canvas->palette();
                palette.palette=th04::portable::pc98_palette::shown_palette(palette.palette,
                    staff ? staff->tone() : congratulations ? congratulations->animation().tone() : verdict ? verdict->tone() : scene->script().tone());
                const auto& page=staff ? staff->page(staff->shown_page()) : canvas->page(canvas->shown_page());
                const unsigned scroll=staff ? 0 : (unsigned(canvas->scroll())%400);
                const auto colors=palette_colors(palette);
                for(unsigned y=0;y<400;++y) for(unsigned x=0;x<640;++x)
                    frame.pixels[y*640+x]=colors[page[((y+scroll)%400)*640+x]];
                return frame;
            }
        case Screen::main_handoff:
            if(!replay_paused_ && stage_eyecatch_active())return render_stage_eyecatch();
            if(replay_paused_) {
                auto frame=replay_pause_frame_;
                for(int y=148;y<252;++y)std::fill_n(frame.pixels.begin()+y*640+96,256,0xff101020u);
                PiImage ink;ink.palette.fill(255);ink.palette[7*3+2]=96;
                frame.colors_ready=false;
                menu_text(frame,ink,&menu_font_,224,160,"REPLAY PAUSED",15,true);
                menu_text(frame,ink,&menu_font_,224,192,"Resume",replay_pause_choice_==0 ? 7 : 15,true);
                menu_text(frame,ink,&menu_font_,224,216,"Exit Replay (Q)",replay_pause_choice_==1 ? 7 : 15,true);
                return frame;
            }
            if(practice_building_) {
                Frame frame{640,400,std::vector<std::uint32_t>(256000,0xff101020u)};
                PiImage ink;ink.palette.fill(255);
                menu_text(frame,ink,&menu_font_,48,164,"Preparing boss entry...",15);
                menu_text(frame,ink,&menu_font_,48,196,"Esc: Cancel",7);
                return frame;
            }
            if(replay_slot_picker_)return render_replay_slots();
            if(replay_terminal_prompt_) {
                auto frame=render_live_main();
                put_main_text(frame,*sprites_,*main_,0,text_blink_visible());
                for(int y=136;y<264;++y)for(int x=96;x<352;++x)frame.pixels[y*640+x]=0xff101020u;
                PiImage ink;ink.palette.fill(255);ink.palette[7*3+2]=92;
                const bool jp=menu_.language()==menu::Language::japanese;
                const auto line=[&](int y,const char* s,unsigned color) {menu_text(frame,ink,&menu_font_,224,y,s,color,true);};
                line(152,recording_->ending==native_replay::Ending::clear ? "CLEAR" : "GAME OVER",15);
                line(176,jp ? "\203\212\203\166\203\214\201\133\202\360\225\333\221\266\202\265\202\334\202\267\202\251" : "Save Replay?",15);
                line(200,jp ? "\225\333\221\266" : "Save Replay",replay_terminal_selected_==0 ? 7 : 15);
                line(220,jp ? "\225\333\221\266\202\265\202\310\202\242" : "Do Not Save",replay_terminal_selected_==1 ? 7 : 15);
                if(pause_save_failed_)line(244,"Save failed - try again",15);
                return frame;
            }
            if(pause_) {
                auto frame=pause_graphics_;
                if(pause_->patched()) {
                    if(pause_->labels_visible()) {
                        const auto& font=pause_font_.present() ? pause_font_ : menu_font_;
                        patched_pause_text(menu_.language(),pause_->selected(),pause_->replay_save_enabled())
                            .overlay(frame.pixels,sprites_->gaiji,font,text_blink_visible());
                        if(pause_save_failed_)menu_text(frame,sprites_->palette,&font,224,272,"Save failed - try again",15,true);
                        else if(!playback_ && !recording_notice_.empty())
                            menu_text(frame,sprites_->palette,&font,224,272,recording_notice_.c_str(),15,true);
                    }
                } else if(menu_.language()!=menu::Language::english || !menu_font_.present()) {
                    pause_text_.overlay(frame.pixels,sprites_->gaiji,sprites_->font,text_blink_visible());
                } else {
                    // Keep the original two-action state machine. The patch's
                    // Restart and Save and Exit require separate features.
                    if(pause_->labels_visible()) {
                        const auto text=[&](int y,const char* s,bool selected) {
                            int left=224-menu_text_width(s)/2;
                            for(;*s;++s,left+=8)for(unsigned row=0;row<16;++row)for(unsigned col=0;col<8;++col)
                                if(menu_font_.ank_pixel(std::uint8_t(*s),col,row))
                                    frame.pixels[(y+row)*640+left+col]=selected ? 0xffffffffu : 0xffffff00u;
                        };
                        text(160,"PAUSED",false);
                        text(192,"Resume",pause_->selected()==0);
                        text(208,"Exit Without Saving",pause_->selected()==1);
                    }
                }
                return frame;
            }
            if(gameover_renderer_ && main_ && main_->game_over()) {
                const auto rgb=gameover_renderer_->rgb(main_->game_over()->tone());
                Frame frame{640,400,std::vector<std::uint32_t>(640*400)};
                frame.indices=gameover_renderer_->indexed();
                for(unsigned at=0;at<frame.pixels.size();++at)
                    frame.pixels[at]=0xff000000u|(unsigned(rgb[at*3])<<16)|(unsigned(rgb[at*3+1])<<8)|rgb[at*3+2];
                return frame;
            }
            if(dialog_scene_) { auto frame=dialog_scene_->render();put_main_text(frame,*sprites_,*main_,application_.resident().demo_number,text_blink_visible());return frame; }
            if(main_) {
                auto frame=render_live_main({},true,motion_history,progress);
                put_main_text(frame,*sprites_,*main_,application_.resident().demo_number,text_blink_visible(),menu_.visual().show_stage_intro);
                render_visual_aids(frame);
                return frame;
            }
            return render_main_handoff(
                selection_background_, portraits_, application_
            );
        }
        throw std::logic_error("invalid portable front-end screen");
    }

    FocusIndicator focus_indicator_{};
    bool stage_eyecatch_enabled_=false;
    std::optional<unsigned> stage_eyecatch_frame_;
    th04::portable::pc98_palette::Palette eyecatch_palette_{};
    Bytes eyecatch_pixels_;
    bool practice_enabled_=false,practice_persist_=true,practice_selection_=false,practice_confirm_guard_=false,practice_building_=false;
    unsigned practice_build_steps_=0,practice_seed_retries_=0;
    std::optional<gameplay::PracticeSceneryCache> practice_scenery_cache_;
    // One parked bank per frontend, never shared with Story or playback.
    std::unique_ptr<MainSprites> parked_practice_sprites_;
    unsigned parked_practice_stage_=0,practice_asset_loads_=0;
    application::Playchar parked_practice_character_=application::Playchar::reimu;
    practice::State practice_menu_;
    std::optional<practice::Target> practice_target_;
    practice::Settings practice_settings_;
    std::uint32_t practice_seed_=0;
    application::Playchar practice_character_=application::Playchar::reimu;
    application::ShotType practice_shot_=application::ShotType::a;
    std::unique_ptr<score_file::HostStore> practice_score_store_;
    std::string practice_completion_,practice_message_;
    bool replay_enabled_=false,replay_confirm_guard_=false,pause_save_failed_=false;
    bool replay_terminal_prompt_=false,replay_terminal_seen_=false,replay_fast_ready_=false,replay_skip_sound_time_=false;
    bool replay_slot_picker_=false,replay_overwrite_=false;
    bool replay_paused_=false;
    unsigned replay_pause_choice_=0;
    Frame replay_pause_frame_;
    unsigned replay_save_slot_=0;
    std::array<std::string,replay_slots_per_page> replay_save_rows_{};
    unsigned replay_terminal_selected_=0;
    std::size_t replay_stage_choice_=0,replay_stage_index_=0,replay_show_from_=0,replay_stop_at_=0;
    std::optional<native_replay::Tape> recording_,playback_;
    std::optional<std::int64_t> last_logic_end_;
    std::size_t replay_step_=0,replay_poll_=0,record_polls_=0,pause_record_end_=0,replay_selection_=0;
    std::vector<ReplayEntry> replay_list_;
    std::string replay_status_,recording_notice_;
    application::State saved_op_;
    th04::portable::vsync::RasterClock saved_clock_;
    std::unique_ptr<score_file::HostStore> live_score_store_;
    std::optional<pause::Scene> pause_;bool pause_requested_=false,pause_quit_pending_=false;
    bool patched_pause_=false,restart_held_=false,restart_escape_guard_=false;
    Frame pause_graphics_;registration::TextPlane pause_text_;
    Bytes dialog_resume_indices_;unsigned dialog_resume_frame_=0;
    const pc98_input::SampleSource* input_source_=nullptr;
    const pc98_input::ByteSource* byte_source_=nullptr;
    const pc98_input::Observer* input_observer_=nullptr;
    host_window::Keyboard* enhanced_keyboard_=nullptr;
    bool keyboard_focused_=false;
    std::uint16_t joystick_latch_=0;
    pc98_input::Latch input_latch_;
    bool input_initialized_=false,input_loop_active_=false;
    const MainAssets* assets_=nullptr;
    demo::Idle demo_idle_;
    std::optional<bool> menu_frame_options_;
    std::function<bool(menu::Display,bool)> apply_display_;
    bool display_warning_=false;
    host_window::LogicFps logic_fps_;
    std::optional<demo::Fade> demo_fade_;
    Frame demo_frozen_;
    th04::portable::pc98_palette::Palette demo_palette_{};
    std::array<std::uint32_t,16> demo_colors_{};
    gameplay::Mode mode_=gameplay::Mode::ordinary;
    bool continue_ending_=false,continue_staff_=false,continue_verdict_=false,continue_congratulations_=false,host_timing_=false;
    // Display initialization invokes the first GDC refresh immediately,
    // before the first waited interval. Keep this admission across processes.
    std::uint64_t text_refreshes_=1,text_time_origin_refreshes_=0;
    std::uint64_t text_work_remainder_ns_=0,text_time_origin_remainder_ns_=0;
    std::optional<std::int64_t> text_time_origin_;
    std::unique_ptr<maine::Ending> ending_;
    std::unique_ptr<registration::Scene> registration_;
    registration::GraphicsAssets registration_assets_;
    std::unique_ptr<score_file::HostStore> score_store_;
    op_score::State op_scores_;
    std::unique_ptr<op_ranking::Renderer> ranking_renderer_;
    std::unique_ptr<op_ranking::Scene> ranking_;
    op_ranking::Sink ranking_observer_;
    op_music::State music_state_;
    std::unique_ptr<op_music::Renderer> music_renderer_;
    std::unique_ptr<op_music::Scene> music_;
    op_music::Sink music_observer_;
    unsigned music_draws_=0;
    std::unique_ptr<TitleResources> title_resources_;
    std::vector<std::string> music_return_requests_;
    bool extra_selection_control_=false;
    bool continue_registration_=false;
    cutscene::Sink ending_observer_;
    std::function<void(const gameplay::State&)> stage_init_observer_;
    bool continue_stage2_=false,continue_kurumi_=false,second_pre_finished_=false;
    bool continue_stage3_=false,third_pre_finished_=false,continue_elly_=false;
    bool continue_stage4_=false,fourth_pre_finished_=false,continue_reimu_=false,continue_marisa_=false;
    bool continue_stage5_=false,fifth_pre_finished_=false,continue_yuuka5_=false;
    bool continue_stage6_=false,sixth_pre_finished_=false;
    bool extra_pre_finished_=false,gengetsu_pre_finished_=false,extra_gate_control_=false,gengetsu_gate_control_=false,extra_final_gate_control_=false;
    th04::portable::extra_dialog::Resources extra_dialog_resources_;
    std::vector<th04::portable::extra_dialog::Resource> extra_resource_events_;
    std::vector<dialog::Event> completed_dialog_events_;
    unsigned loaded_stage_=0;
    const PiImage& title_background_;
    const CdgSheet& numerals_;
    const CdgSheet& labels_;
    const CdgSheet& cursors_;
    const PiImage& selection_background_;
    const CdgSheet& portraits_;
    menu::State menu_;
    dialog::Font menu_font_;
    dialog::Font pause_font_;
    std::optional<CdgSheet> patch_labels_;
    selection::State selection_;
    application::State application_;
    std::unique_ptr<th04::portable::configuration::HostStore> configuration_store_;
    Screen screen_ = Screen::menu;
    bool extra_ = false;
    std::unique_ptr<MainSprites> sprites_;
    std::unique_ptr<gameplay::State> main_;
    std::unique_ptr<audio::Output> audio_output_;
    std::shared_ptr<sound::Runtime> sound_;
    std::unique_ptr<sound::Timeline> sound_timeline_;
    sound::SceneSink sound_scene_observer_;sound::Timeline::Samples sound_scene_samples_;
    sound::Timeline::StereoSamples sound_stereo_samples_;
    sound::ActionSink sound_observer_;sound::Runtime::Samples sound_samples_;
    std::unique_ptr<gameover::Renderer> gameover_renderer_;
    std::unique_ptr<maine::ScoreRoute> score_route_;
    std::unique_ptr<maine::ExtraRoute> extra_route_;
    std::vector<maine::ExtraBoundary> last_extra_boundaries_;
    std::vector<maine::ScoreBoundary> last_score_boundaries_;
    bool gameover_handoff_control_=false;
    gameover::Sink gameover_observer_;
    std::unique_ptr<th04::portable::op_setup::Scene> setup_;
    std::unique_ptr<th04::portable::op_setup::Renderer> setup_renderer_;
    std::unique_ptr<th04::portable::op_startup::Renderer> startup_renderer_;
    std::unique_ptr<th04::portable::op_startup::Scene> startup_;
    th04::portable::vsync::RasterClock startup_clock_;
    th04::portable::op_startup::Sink startup_observer_;
    bool startup_had_logo_=false;
    bool pending_op_scores_=false;
    th04::portable::op_startup::Palette startup_initial_palette_{};
    th04::portable::op_setup::Sink setup_observer_;
    std::unique_ptr<dialog::Script> script_;
    std::unique_ptr<DialogScene> dialog_scene_;
    bool diagnostic_=false,post_started_=false,post_finished_=false;
    Frame frame_;
    std::optional<RenderMotion> window_motion_;
    bool defer_window_render_=false,window_render_pending_=false;
};

// Both windows use these edges for menus. MAIN samples raw levels separately
// after Shift through its byte source.
bool joystick_menu(FrontEnd& front,const host_joystick::Joystick& joystick) {
    const std::array<std::pair<unsigned,menu::Input>,6> actions{{
        {1,menu::Input::up},{2,menu::Input::down},{4,menu::Input::left},
        {8,menu::Input::right},{0x20,menu::Input::confirm},{0x10,menu::Input::cancel}}};
    for(const auto& action:actions) {
        if(!(joystick.edges()&action.first))continue;
        if(action.second==menu::Input::cancel && front.live_main() && !front.replay_menu_owns_cancel())continue;
        if(front.input(action.second))return true;
    }
    return false;
}

#include "natural_route_probe.inl"
#include "ordinary_front_trace.inl"
#include "sampled_frontend_checks.inl"
#include "sound_frontend_checks.inl"
#include "sound_scene_frontend_checks.inl"
#include "resident_sound_frontend_checks.inl"
#include "gameover_frontend_checks.inl"
#include "score_route_frontend_checks.inl"
#include "bomb_frontend_checks.inl"
#include "extra_frontend_checks.inl"
#include "mugetsu_frontend_checks.inl"
#include "extra_maine_frontend_checks.inl"
#include "op_score_frontend_checks.inl"
#include "op_ranking_frontend_checks.inl"
#include "op_music_frontend_checks.inl"
#include "demo_picture_frontend_checks.inl"
#include "demo_frontend_checks.inl"
#include "configuration_frontend_checks.inl"
#include "op_setup_frontend_checks.inl"
#include "gengetsu_frontend_checks.inl"
#include "startup_frontend_checks.inl"

#ifdef _WIN32

RECT game_viewport(LONG width,LONG height,LONG source_width,LONG source_height) {
    const bool fit_width=std::int64_t(width)*source_height<=std::int64_t(height)*source_width;
    const LONG w=fit_width ? width : LONG(std::int64_t(height)*source_width/source_height);
    const LONG h=fit_width ? LONG(std::int64_t(width)*source_height/source_width) : height;
    const LONG x=(width-w)/2,y=(height-h)/2;
    return {x,y,x+w,y+h};
}

// GDI remains the unsynchronized windowed fallback. D3D9 owns the swap
// chain for exclusive mode and for synchronized windowed presentation.
struct D3DPresenter {
    IDirect3DDevice9* device=nullptr;
    IDirect3DSurface9* upload=nullptr;
    IDirect3DSurface9* image=nullptr;
    IDirect3DSwapChain9* chain=nullptr;
    UINT width=0,height=0;
    enum class PresentResult { shown, busy, failed };
    ~D3DPresenter(){close();}
    void close(){
        if(chain){chain->Release();chain=nullptr;}
        if(image){image->Release();image=nullptr;}
        if(upload){upload->Release();upload=nullptr;}
        if(device){device->Release();device=nullptr;}
    }
    bool open(HWND window,bool fullscreen,bool sync){
        close();
        RECT client{};
        if(!GetClientRect(window,&client) || client.right<=0 || client.bottom<=0)return false;
        auto* api=Direct3DCreate9(D3D_SDK_VERSION);
        if(!api)return false;
        const auto monitor=MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST);
        UINT adapter=D3DADAPTER_DEFAULT;
        for(UINT i=0;i<api->GetAdapterCount();++i)if(api->GetAdapterMonitor(i)==monitor){adapter=i;break;}
        D3DDISPLAYMODE mode{};
        bool ok=SUCCEEDED(api->GetAdapterDisplayMode(adapter,&mode));
        if(ok){
            D3DPRESENT_PARAMETERS p{};
            p.BackBufferWidth=fullscreen ? mode.Width : UINT(client.right);
            p.BackBufferHeight=fullscreen ? mode.Height : UINT(client.bottom);
            p.BackBufferFormat=fullscreen ? mode.Format : D3DFMT_UNKNOWN;
            p.BackBufferCount=1;p.SwapEffect=D3DSWAPEFFECT_DISCARD;p.hDeviceWindow=window;
            p.Windowed=!fullscreen;p.FullScreen_RefreshRateInHz=fullscreen ? mode.RefreshRate : 0;
            p.PresentationInterval=sync ? D3DPRESENT_INTERVAL_ONE : D3DPRESENT_INTERVAL_IMMEDIATE;
            width=p.BackBufferWidth;height=p.BackBufferHeight;
            ok=SUCCEEDED(api->CreateDevice(adapter,D3DDEVTYPE_HAL,window,D3DCREATE_SOFTWARE_VERTEXPROCESSING,&p,&device));
            if(ok)ok=SUCCEEDED(device->GetSwapChain(0,&chain)) &&
                     SUCCEEDED(device->CreateOffscreenPlainSurface(640,400,D3DFMT_X8R8G8B8,D3DPOOL_SYSTEMMEM,&upload,nullptr)) &&
                     SUCCEEDED(device->CreateOffscreenPlainSurface(640,400,D3DFMT_X8R8G8B8,D3DPOOL_DEFAULT,&image,nullptr));
        }
        api->Release();if(!ok)close();return ok;
    }
    bool needs_reopen() const {return device && device->TestCooperativeLevel()==D3DERR_DEVICENOTRESET;}
    PresentResult present(const Frame& frame,bool wait=false){
        using Result=PresentResult;
        if(!chain || frame.width!=640 || frame.height!=400)return Result::failed;
        D3DLOCKED_RECT lock{};
        const auto locked=upload->LockRect(&lock,nullptr,wait ? 0 : D3DLOCK_DONOTWAIT);
        if(locked==D3DERR_WASSTILLDRAWING)return Result::busy;
        if(FAILED(locked))return Result::failed;
        for(int y=0;y<400;++y)std::memcpy(static_cast<char*>(lock.pBits)+y*lock.Pitch,frame.pixels.data()+y*640,640*4);
        upload->UnlockRect();
        if(FAILED(device->UpdateSurface(upload,nullptr,image,nullptr)))return Result::failed;
        IDirect3DSurface9* back=nullptr;
        if(FAILED(chain->GetBackBuffer(0,D3DBACKBUFFER_TYPE_MONO,&back)))return Result::failed;
        const auto dest=game_viewport(LONG(width),LONG(height),640,400);
        if(dest.left || dest.top || dest.right!=LONG(width) || dest.bottom!=LONG(height))
            device->ColorFill(back,nullptr,0xff000000u);
        const auto copied=device->StretchRect(image,nullptr,back,&dest,D3DTEXF_NONE);
        back->Release();
        if(FAILED(copied))return Result::failed;
        // Do not wait for vblank on the thread that samples input and advances MAIN.
        const auto shown=chain->Present(nullptr,nullptr,nullptr,nullptr,wait ? 0 : D3DPRESENT_DONOTWAIT);
        return shown==D3DERR_WASSTILLDRAWING ? Result::busy : SUCCEEDED(shown) ? Result::shown : Result::failed;
    }
};

struct Win32Title {
    host_window::Trace trace;
    FrontEnd front_end;
    host_window::Schedule schedule{host_window::now_ns()};
    host_window::DisplaySchedule display_schedule;
    HMONITOR display_monitor=nullptr;
    std::int64_t motion_start=0;
    unsigned refresh_hz=0;
    bool refresh_changed=true;
    host_window::Keyboard keyboard{host_window::now_ns(),host_window::Keyboard::available_cpu};
    host_joystick::Joystick joystick{host_joystick::platform_device()};
    D3DPresenter presenter;
    menu::Display display=menu::Display::windowed;
    bool vsync=false;
    bool accelerated() const {return display==menu::Display::exclusive || vsync;}
    bool open_presenter(HWND window) {return presenter.open(window,display==menu::Display::exclusive,vsync);}

    void update_display_schedule(HWND window) {
        const auto monitor=MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST);
        if(refresh_changed || monitor!=display_monitor) {
            display_monitor=monitor;
            refresh_changed=false;
            MONITORINFOEXW info{};
            info.cbSize=sizeof(info);
            DEVMODEW mode{};
            mode.dmSize=sizeof(mode);
            refresh_hz=GetMonitorInfoW(monitor,&info) &&
                EnumDisplaySettingsW(info.szDevice,ENUM_CURRENT_SETTINGS,&mode) ? mode.dmDisplayFrequency : 0;
            display_schedule.reset(0,0);
        }
        const bool enabled=front_end.menu_state().visual().smooth_motion && !IsIconic(window) &&
            std::int64_t(refresh_hz)*host_window::period_ns>1'000'000'000;
        if(enabled!=display_schedule.active())
            display_schedule.reset(host_window::now_ns(),enabled ? refresh_hz : 0);
    }
    std::int64_t next_wake() const {
        return display_schedule.active() && front_end.has_window_motion()
            ? std::min(schedule.next(),display_schedule.next()) : schedule.next();
    }
    double motion_progress(std::int64_t now) const {
        return std::clamp(double(now-motion_start)/double(host_window::period_ns),0.0,1.0);
    }
    WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};
    LONG_PTR windowed_style=0;
    bool switching=false, replay_probe=false, present_retry_used=false;
    static constexpr UINT_PTR present_retry_timer=2;

    bool set_display(HWND window,menu::Display requested,bool sync) {
        if(switching)return false;
        if(requested==display && sync==vsync)return true;
        if(display==menu::Display::windowed) {
            if(!GetWindowPlacement(window,&placement))return false;
            windowed_style=GetWindowLongPtrW(window,GWL_STYLE);
        }
        MONITORINFO monitor{sizeof(MONITORINFO)};
        if(requested!=menu::Display::windowed &&
           !GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor))return false;
        switching=true;
        const auto old=display;
        const auto style=[&](LONG_PTR value){
            SetLastError(0);
            return SetWindowLongPtrW(window,GWL_STYLE,value)!=0 || GetLastError()==0;
        };
        constexpr UINT refresh=SWP_FRAMECHANGED|SWP_NOOWNERZORDER|SWP_NOACTIVATE;
        const auto position=[&](menu::Display mode){
            if(mode==menu::Display::windowed) {
                const bool changed=style(windowed_style);
                const bool placed=SetWindowPlacement(window,&placement)!=0;
                const bool refreshed=SetWindowPos(window,HWND_NOTOPMOST,0,0,0,0,refresh|SWP_NOMOVE|SWP_NOSIZE)!=0;
                return changed && placed && refreshed;
            }
            const auto& r=monitor.rcMonitor;
            if(!style(WS_POPUP|WS_VISIBLE))return false;
            return SetWindowPos(window,HWND_NOTOPMOST,r.left,r.top,r.right-r.left,r.bottom-r.top,refresh)!=0;
        };
        const bool old_sync=vsync;
        presenter.close();
        const auto install=[&](menu::Display mode,bool sync_on) {
            if(!position(mode))return false;
            if((mode==menu::Display::exclusive || sync_on) &&
                !presenter.open(window,mode==menu::Display::exclusive,sync_on))return false;
            display=mode;vsync=sync_on;return true;
        };
        const bool ok=install(requested,sync);
        if(!ok && !install(old,old_sync)) {
            position(menu::Display::windowed);display=menu::Display::windowed;vsync=false;
        }
        switching=false;
        refresh_changed=true;
        present_retry_used=false;
        KillTimer(window,present_retry_timer);
        InvalidateRect(window,nullptr,FALSE);
        return ok;
    }

    Win32Title(
        const PiImage& background_, const CdgSheet& numerals_,
        const CdgSheet& labels_, const CdgSheet& cursors_,
        const PiImage& selection_background_, const CdgSheet& portraits_,
        const MainAssets& main_assets
    ) : trace(main_assets.window_trace,main_assets.muted),front_end(background_, numerals_, labels_, cursors_,
                  selection_background_, portraits_, &main_assets) { front_end.enable_audio_output();front_end.enable_configuration();front_end.enable_registration();front_end.enable_host_timing();front_end.enable_native_replay();front_end.enable_practice();
        if(const auto scene=std::getenv("TH04_UI_TEST_SCENE")) {
            replay_probe=std::string_view(scene)=="replay";
            front_end.seed_ui_window(scene);
        }
    }

    bool input(menu::Input pressed) {
        if(pressed==menu::Input::cancel && front_end.live_main() && !front_end.replay_menu_owns_cancel())return false;
        return front_end.input(pressed);
    }
};

// Translate message identity before UI action aliases. The extended bit
// separates navigation/keypad keys and the two Return keys.
host_window::HostKey win32_host_key(WPARAM key,LPARAM data) {
    using K=host_window::HostKey;
    const bool extended=(data & (LPARAM(1)<<24))!=0;
    switch(key) {
    case VK_UP:return extended ? K::up : K::keypad_up;
    case VK_DOWN:return extended ? K::down : K::keypad_down;
    case VK_LEFT:return extended ? K::left : K::keypad_left;
    case VK_RIGHT:return extended ? K::right : K::keypad_right;
    case VK_NUMPAD8:return K::keypad_up;
    case VK_NUMPAD2:return K::keypad_down;
    case VK_NUMPAD4:return K::keypad_left;
    case VK_NUMPAD6:return K::keypad_right;
    case VK_NUMPAD7:return K::up_left;
    case VK_NUMPAD9:return K::up_right;
    case VK_NUMPAD1:return K::down_left;
    case VK_NUMPAD3:return K::down_right;
    case VK_HOME:return extended ? K::count : K::up_left;
    case VK_PRIOR:return extended ? K::count : K::up_right;
    case VK_END:return extended ? K::count : K::down_left;
    case VK_NEXT:return extended ? K::count : K::down_right;
    case VK_RETURN:return extended ? K::keypad_enter : K::enter;
    case VK_LSHIFT:return K::shift;
    case VK_RSHIFT:return K::right_shift;
    case VK_SHIFT:return ((data>>16)&0xff)==0x36 ? K::right_shift : K::shift;
    case 'Z':return K::shot;
    case 'X':return K::bomb;
    case 'Q':return K::quit;
    case 'R':return K::restart;
    case VK_ESCAPE:return K::escape;
    case VK_SPACE:return K::space;
    default:return K::count;
    }
}

LRESULT CALLBACK title_window_proc(
    HWND window, UINT message, WPARAM wparam, LPARAM lparam
) {
    Win32Title* title = reinterpret_cast<Win32Title*>(
        GetWindowLongPtrW(window, GWLP_USERDATA)
    );
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        title = static_cast<Win32Title*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(title));
    }
    if(title && (message==WM_KEYDOWN || message==WM_KEYUP ||
                 message==WM_SYSKEYDOWN || message==WM_SYSKEYUP)) {
        const auto key=win32_host_key(wparam,lparam);
        if(key!=host_window::HostKey::count)
            title->keyboard.key(key,message==WM_KEYDOWN || message==WM_SYSKEYDOWN,host_window::now_ns(),
                title->front_end.enhanced_keyboard_active() && !IsIconic(window));
    }
    if(title && (message==WM_SETFOCUS || message==WM_KILLFOCUS)) {
        title->keyboard.focus(message==WM_SETFOCUS,host_window::now_ns());
        title->front_end.break_logic_sample();
        title->front_end.practice_stop_repeat();
    }
    if(title && message==WM_KEYUP) {
        if(wparam==VK_LEFT)title->front_end.practice_release_repeat(menu::Input::left);
        if(wparam==VK_RIGHT)title->front_end.practice_release_repeat(menu::Input::right);
    }
    switch (message) {
    case WM_DISPLAYCHANGE:
        if(title)title->refresh_changed=true;
        break;
    case WM_SIZE:
        if(title && wparam!=SIZE_MINIMIZED)InvalidateRect(window,nullptr,FALSE);
        break;
    case WM_TIMER:
        if(wparam==Win32Title::present_retry_timer) {
            KillTimer(window,Win32Title::present_retry_timer);
            if(title && !title->switching && !IsIconic(window))InvalidateRect(window,nullptr,FALSE);
            return 0;
        }
        if (title && !title->switching) {
            const bool monitor_changed=MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST)!=title->display_monitor;
            const bool refresh_changed=title->refresh_changed;
            title->update_display_schedule(window);
            if(title->accelerated() && !IsIconic(window)) {
                RECT client{};GetClientRect(window,&client);
                const bool resized=title->display!=menu::Display::exclusive && client.right>0 && client.bottom>0 &&
                    (UINT(client.right)!=title->presenter.width || UINT(client.bottom)!=title->presenter.height);
                if((resized || monitor_changed || refresh_changed ||
                    (title->presenter.needs_reopen() && GetForegroundWindow()==window)) &&
                    !title->open_presenter(window)) {
                    title->set_display(window,menu::Display::windowed,false);
                    title->front_end.restore_windowed_display();
                }
            }
            const auto now = host_window::now_ns();
            title->schedule.wake();
            bool dirty=false;
            if(title->schedule.due(now)) {
                dirty=title->front_end.observe_text_time(now);
                dirty|=title->front_end.practice_repeat(now,GetForegroundWindow()==window);
            }
            while(title->schedule.due(now)) {
                const bool active=GetForegroundWindow()==window;
                title->joystick.update(active);
                if(joystick_menu(title->front_end,title->joystick)){DestroyWindow(window);return 0;}
                dirty|=title->joystick.edges()!=0;
                auto in=host_window::input(title->keyboard.keys(),active);
                in.held|=title->joystick.host_actions();
                std::int64_t sample_begin=0;bool sample_focused=false;
                auto source=title->keyboard.elapsed_source([&] {
                    sample_focused=GetForegroundWindow()==window;
                    return host_window::now_ns();
                },[&](pc98_input::Operation) {if(title->trace)sample_begin=host_window::now_ns();});
                source=title->joystick.source(std::move(source),[&]{sample_focused=GetForegroundWindow()==window;return sample_focused;});
                const pc98_input::Observer observer=[&](const pc98_input::Observation& sample) {
                    title->trace.input_poll(title->schedule.total()+1,sample_begin,host_window::now_ns(),
                        sample,sample_focused,title->front_end.window_snapshot());
                };
                const auto before=title->front_end.slowdown();const auto deadline=title->schedule.next();
                const auto logic=title->front_end.sample_recording_tick(active && !IsIconic(window));
                const auto begin=title->trace ? host_window::now_ns() : 0;
                const bool was_animated=title->front_end.animated();
                title->front_end.advance_window(in.held,in.shift,source,
                    title->trace ? observer : pc98_input::Observer{},title->display_schedule.active(),
                    title->keyboard,active && !IsIconic(window));
                title->motion_start=deadline;
                const auto end=(title->trace || logic) ? host_window::now_ns() : 0;
                title->front_end.record_host_logic(logic,end,before);
                dirty|=was_animated || title->front_end.animated();
                title->schedule.completed(title->front_end.slowdown());
                if(title->trace)title->trace.refresh(title->schedule.total(),begin,end,deadline,in,active,
                    before,title->front_end.slowdown(),title->front_end.window_snapshot());
            }
            const auto discarded=title->schedule.resync(now,title->front_end.slowdown());
            if(title->trace)title->trace.resync(now,discarded,title->front_end.slowdown());
            if(title->replay_probe && !title->front_end.watching_replay()) {
                require_view(title->front_end.replay_status()=="Playback complete","Traced replay failed to finish");
                DestroyWindow(window);return 0;
            }
            const auto display_due=title->display_schedule.consume(host_window::now_ns());
            const bool interpolating=title->display_schedule.active() && title->front_end.has_window_motion();
            if(interpolating ? display_due : dirty) {
                title->present_retry_used=false;
                InvalidateRect(window,nullptr,FALSE);
            }
            return 0;
        }
        break;
    case WM_KEYDOWN: {
        if (!title) break;
        if (lparam & (LPARAM(1) << 30)) return 0;
        title->present_retry_used=false;
        bool handled = true;
        bool close = false;
        if ((wparam >= '0' && wparam <= '9' && title->front_end.practice_number_key(int(wparam-'0'))) ||
            (wparam >= VK_NUMPAD0 && wparam <= VK_NUMPAD9 && title->front_end.practice_number_key(int(wparam-VK_NUMPAD0))) ||
            (wparam == VK_BACK && title->front_end.practice_number_key(-1))) {
            InvalidateRect(window,nullptr,FALSE);return 0;
        }
        if (wparam == VK_UP) title->input(menu::Input::up);
        else if (wparam == VK_DOWN) title->input(menu::Input::down);
        else if (wparam == VK_LEFT || wparam == VK_RIGHT) {
            const auto direction=wparam==VK_LEFT ? menu::Input::left : menu::Input::right;
            title->input(direction);
            title->front_end.practice_arm_repeat(direction,host_window::now_ns());
        }
        else if (wparam == VK_RETURN || wparam == 'Z') close = title->input(menu::Input::confirm);
        else if (wparam == VK_ESCAPE) close = title->input(menu::Input::cancel);
        else if (wparam == 'Q' && title->front_end.watching_replay()) title->input(menu::Input::replay_quick_exit);
        else handled = false;
        if (!handled) break;
        if (close) {
            DestroyWindow(window);
            return 0;
        }
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    }
    case WM_PAINT:
        if (title) {
            const auto begin=title->trace ? host_window::now_ns() : 0;
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(window, &paint);
            RECT client{};
            GetClientRect(window, &client);
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            const double progress=title->display_schedule.active() && !IsIconic(window) && !title->switching
                ? title->motion_progress(host_window::now_ns()) : 1.0;
            const auto motion_frame=title->front_end.interpolated_window_frame(progress);
            const Frame& frame=motion_frame ? *motion_frame : title->front_end.window_frame();
            info.bmiHeader.biWidth = LONG(frame.width);
            info.bmiHeader.biHeight = -LONG(frame.height);
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            info.bmiHeader.biCompression = BI_RGB;
            bool presented=false, retry=false;
            if(!title->switching && !IsIconic(window) && title->accelerated()) {
                using Result=D3DPresenter::PresentResult;
                const auto result=title->presenter.present(frame);
                presented=result==Result::shown;
                retry=result==Result::busy;
            } else if(!title->switching && !IsIconic(window) && frame.width && frame.height && client.right>0 && client.bottom>0) {
                const auto dest=game_viewport(client.right,client.bottom,LONG(frame.width),LONG(frame.height));
                const RECT bars[]={{0,0,client.right,dest.top},
                    {0,dest.bottom,client.right,client.bottom},
                    {0,dest.top,dest.left,dest.bottom},
                    {dest.right,dest.top,client.right,dest.bottom}};
                const auto black=static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
                for(const auto& bar:bars)if(!IsRectEmpty(&bar))FillRect(dc,&bar,black);
                if(!IsRectEmpty(&dest) && RectVisible(dc,&dest)) {
                    SetStretchBltMode(dc,COLORONCOLOR);
                    const int lines=StretchDIBits(dc,dest.left,dest.top,dest.right-dest.left,dest.bottom-dest.top,
                        0,0,int(frame.width),int(frame.height),frame.pixels.data(),&info,DIB_RGB_COLORS,SRCCOPY);
                    presented=lines!=0 && lines!=int(GDI_ERROR);
                    retry=!presented;
                }
            }
            EndPaint(window, &paint);
            // Retry the latest visible frame once. A new logical frame can
            // schedule its own retry if the presenter is still unavailable.
            if(retry && !motion_frame && !title->present_retry_used)
                title->present_retry_used=SetTimer(window,Win32Title::present_retry_timer,10,nullptr)!=0;
            else if(presented)KillTimer(window,Win32Title::present_retry_timer);
            if(title->trace) {
                if(motion_frame)title->trace.interpolated_present(title->schedule.total(),progress);
                title->trace.present(title->schedule.total(),begin,host_window::now_ns(),presented);
            }
            return 0;
        }
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

void show_window(
    const PiImage& background, const CdgSheet& numerals,
    const CdgSheet& labels, const CdgSheet& cursors,
    const PiImage& selection_background, const CdgSheet& portraits,
    const MainAssets& main_assets
) {
    Win32Title title(
        background, numerals, labels, cursors, selection_background, portraits, main_assets
    );
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    const wchar_t class_name[] = L"TH04Port64Title";
    constexpr auto app_icon_id=101;
    const auto load_icon=[&](int size_x,int size_y){
        const auto icon=static_cast<HICON>(LoadImageW(instance,MAKEINTRESOURCEW(app_icon_id),IMAGE_ICON,
            GetSystemMetrics(size_x),GetSystemMetrics(size_y),LR_SHARED));
        return icon ? icon : LoadIconW(nullptr,MAKEINTRESOURCEW(32512)); // IDI_APPLICATION
    };
    WNDCLASSEXW window_class{};
    window_class.cbSize=sizeof(window_class);
    window_class.lpfnWndProc = title_window_proc;
    window_class.hInstance = instance;
    window_class.hIcon=load_icon(SM_CXICON,SM_CYICON);
    window_class.hIconSm=load_icon(SM_CXSMICON,SM_CYSMICON);
    require_view(window_class.hIcon && window_class.hIconSm,"cannot load embedded TH04 icon");
    window_class.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    window_class.lpszClassName = class_name;
    require_view(
        RegisterClassExW(&window_class) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS,
        "cannot register Win32 title class"
    );
    RECT rectangle{0, 0, 1280, 800};
    AdjustWindowRect(&rectangle, WS_OVERLAPPEDWINDOW, FALSE);
    HWND window = CreateWindowExW(
        0, class_name, L"TH04 native x64 reconstruction",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,
        rectangle.right - rectangle.left, rectangle.bottom - rectangle.top,
        nullptr, nullptr, instance, &title
    );
    require_view(window != nullptr, "cannot create Win32 title window");
    SendMessageW(window,WM_SETICON,ICON_BIG,reinterpret_cast<LPARAM>(window_class.hIcon));
    SendMessageW(window,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(window_class.hIconSm));
    title.front_end.apply_display_mode([&](menu::Display display,bool sync){return title.set_display(window,display,sync);});
    const auto visual=title.front_end.menu_state().visual();
    if(!title.set_display(window,visual.display,visual.vsync))title.front_end.restore_display(title.display,title.vsync);
    if(main_assets.muted && !main_assets.window_trace.empty() && std::getenv("TH04_TEST_DISPLAY_MODES")) {
        const bool icons=SendMessageW(window,WM_GETICON,ICON_BIG,0)==reinterpret_cast<LRESULT>(window_class.hIcon) &&
            SendMessageW(window,WM_GETICON,ICON_SMALL,0)==reinterpret_cast<LRESULT>(window_class.hIconSm);
        const bool baseline=title.set_display(window,menu::Display::windowed,false);
        const auto before=GetWindowLongPtrW(window,GWL_STYLE);
        const auto synced=[&](menu::Display mode) {
            return title.set_display(window,mode,true) && title.vsync &&
                title.presenter.present(title.front_end.frame(),true)==D3DPresenter::PresentResult::shown;
        };
        const bool windowed=baseline && synced(menu::Display::windowed);
        const bool borderless=synced(menu::Display::borderless) &&
            (GetWindowLongPtrW(window,GWL_STYLE)&WS_POPUP)!=0;
        const bool exclusive=synced(menu::Display::exclusive);
        const bool restored=title.set_display(window,menu::Display::windowed,false) && !title.vsync &&
            !title.accelerated() && GetWindowLongPtrW(window,GWL_STYLE)==before;
        DestroyWindow(window);
        std::cout<<"Display smoke: windowed_vsync="<<windowed<<" borderless_vsync="<<borderless
            <<" exclusive_vsync="<<exclusive<<" window_restored="<<restored<<" icons="<<icons<<'\n';
        require_view(windowed && borderless && exclusive && restored && icons,"Win32 display or window icon smoke failed");
        return;
    }
    // Resource loading and device creation precede the first admitted tick.
    // Do not start the window by catching up those unplayable milliseconds.
    title.schedule=host_window::Schedule(host_window::now_ns());
    host_window::FrameTimer frame_timer;
    bool precise=frame_timer.arm(title.next_wake());
    if(!precise)require_view(SetTimer(window,1,4,nullptr)!=0,"cannot create MAIN frame timer");
    MSG message{};
    bool running=true;
    while(running) {
        if(!precise) {
            const int result=GetMessageW(&message,nullptr,0,0);
            require_view(result>=0,"Win32 message retrieval failed");
            if(!result)break;
            TranslateMessage(&message);DispatchMessageW(&message);
            continue;
        }
        const HANDLE timer=frame_timer.handle();
        const auto wake=MsgWaitForMultipleObjectsEx(1,&timer,INFINITE,
                                                   QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        require_view(wake!=WAIT_FAILED,"Win32 frame wait failed");
        if(wake==WAIT_OBJECT_0) {
            SendMessageW(window,WM_TIMER,1,0);
            if(!frame_timer.arm(title.next_wake())) {
                precise=false;
                require_view(SetTimer(window,1,4,nullptr)!=0,"cannot restore MAIN frame timer");
            }
        } else {
            // Bound input draining so a busy queue cannot starve rendering.
            for(unsigned count=0;count<64 && PeekMessageW(&message,nullptr,0,0,PM_REMOVE);++count) {
                if(message.message==WM_QUIT) {running=false;break;}
                TranslateMessage(&message);DispatchMessageW(&message);
            }
        }
    }
    title.front_end.close_window();
    title.trace.finish(title.front_end.window_snapshot());
}

#else

void show_window(
    const PiImage& background, const CdgSheet& numerals,
    const CdgSheet& labels, const CdgSheet& cursors,
    const PiImage& selection_background, const CdgSheet& portraits,
    const MainAssets& main_assets
) {
    require_view(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) == 0, SDL_GetError());
    struct SdlQuit { ~SdlQuit() { SDL_Quit(); } } quit;
    SDL_Window* window = SDL_CreateWindow(
        "TH04 native x64 reconstruction", SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED, 1280, 800, SDL_WINDOW_RESIZABLE
    );
    require_view(window != nullptr, SDL_GetError());
    struct WindowOwner {
        SDL_Window* value;
        ~WindowOwner() { SDL_DestroyWindow(value); }
    } window_owner{window};
    SDL_Renderer* renderer = SDL_CreateRenderer(
        window, -1, SDL_RENDERER_ACCELERATED
    );
    if (!renderer) {
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    }
    require_view(renderer != nullptr, SDL_GetError());
    struct RendererOwner {
        SDL_Renderer* value;
        ~RendererOwner() { SDL_DestroyRenderer(value); }
    } renderer_owner{renderer};
    SDL_Texture* texture = SDL_CreateTexture(
        renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
        int(background.width), int(background.height)
    );
    require_view(texture != nullptr, SDL_GetError());
    struct TextureOwner {
        SDL_Texture* value;
        ~TextureOwner() { SDL_DestroyTexture(value); }
    } texture_owner{texture};

    const auto physical_key=[](SDL_Scancode key) {
        using K=host_window::HostKey;
        switch(key) {
        case SDL_SCANCODE_UP:return K::up;
        case SDL_SCANCODE_DOWN:return K::down;
        case SDL_SCANCODE_LEFT:return K::left;
        case SDL_SCANCODE_RIGHT:return K::right;
        case SDL_SCANCODE_KP_8:return K::keypad_up;
        case SDL_SCANCODE_KP_2:return K::keypad_down;
        case SDL_SCANCODE_KP_4:return K::keypad_left;
        case SDL_SCANCODE_KP_6:return K::keypad_right;
        case SDL_SCANCODE_KP_7:return K::up_left;
        case SDL_SCANCODE_KP_9:return K::up_right;
        case SDL_SCANCODE_KP_1:return K::down_left;
        case SDL_SCANCODE_KP_3:return K::down_right;
        case SDL_SCANCODE_RETURN:return K::enter;
        case SDL_SCANCODE_KP_ENTER:return K::keypad_enter;
        case SDL_SCANCODE_LSHIFT:return K::shift;
        case SDL_SCANCODE_RSHIFT:return K::right_shift;
        case SDL_SCANCODE_Z:return K::shot;
        case SDL_SCANCODE_X:return K::bomb;
        case SDL_SCANCODE_Q:return K::quit;
        case SDL_SCANCODE_R:return K::restart;
        case SDL_SCANCODE_ESCAPE:return K::escape;
        case SDL_SCANCODE_SPACE:return K::space;
        default:return K::count;
        }
    };
    host_window::Trace trace(main_assets.window_trace,main_assets.muted);
    FrontEnd front_end(
        background, numerals, labels, cursors, selection_background, portraits, &main_assets
    );
    front_end.enable_audio_output();front_end.enable_configuration();front_end.enable_registration();front_end.enable_host_timing();front_end.enable_native_replay();front_end.enable_practice();
    const auto switch_display=[&](menu::Display mode,bool sync) {
        const auto flags=mode==menu::Display::exclusive ? SDL_WINDOW_FULLSCREEN :
            mode==menu::Display::borderless ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0u;
        const auto previous=SDL_GetWindowFlags(window)&SDL_WINDOW_FULLSCREEN_DESKTOP;
        if(SDL_SetWindowFullscreen(window,flags)!=0)return false;
#if SDL_VERSION_ATLEAST(2,0,18)
        if(SDL_RenderSetVSync(renderer,sync ? 1 : 0)==0 || !sync)return true;
#else
        if(!sync)return true;
#endif
        SDL_SetWindowFullscreen(window,previous);
        return false;
    };
    front_end.apply_display_mode(switch_display);
    const auto visual=front_end.menu_state().visual();
    if(!switch_display(visual.display,visual.vsync))front_end.restore_windowed_display();
    host_window::Schedule schedule(host_window::now_ns());
    host_window::Keyboard keyboard(host_window::now_ns(),host_window::Keyboard::available_cpu);
    host_joystick::Joystick joystick(host_joystick::platform_device());
    bool running = true;
    bool dirty = true;
    Frame frame;
    while (running) {
        SDL_Event event{};
        // Process the waited event in place. Pushing it back would move it
        // behind later key events and could invert rapid menu confirmations.
        for (bool available = SDL_PollEvent(&event) ||
                 (!dirty && SDL_WaitEventTimeout(&event, 4));
             available; available = SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) running = false;
            if(event.type==SDL_WINDOWEVENT && (event.window.event==SDL_WINDOWEVENT_FOCUS_LOST ||
               event.window.event==SDL_WINDOWEVENT_FOCUS_GAINED)) {
                keyboard.focus(event.window.event==SDL_WINDOWEVENT_FOCUS_GAINED,host_window::now_ns());
                front_end.break_logic_sample();
                front_end.practice_stop_repeat();
            }
            if(event.type==SDL_KEYUP) {
                if(event.key.keysym.sym==SDLK_LEFT)front_end.practice_release_repeat(menu::Input::left);
                if(event.key.keysym.sym==SDLK_RIGHT)front_end.practice_release_repeat(menu::Input::right);
            }
            if(event.type==SDL_KEYDOWN || event.type==SDL_KEYUP) {
                const auto key=physical_key(event.key.keysym.scancode);
                if(key!=host_window::HostKey::count)
                    keyboard.key(key,event.type==SDL_KEYDOWN,host_window::now_ns(),
                        front_end.enhanced_keyboard_active() && !(SDL_GetWindowFlags(window)&SDL_WINDOW_MINIMIZED));
            }
            if (event.type != SDL_KEYDOWN || event.key.repeat) continue;
            const auto digit_key=event.key.keysym.sym;
            int digit=-2;
            if(digit_key>=SDLK_0 && digit_key<=SDLK_9)digit=int(digit_key-SDLK_0);
            else if(digit_key>=SDLK_KP_1 && digit_key<=SDLK_KP_9)digit=int(digit_key-SDLK_KP_1)+1;
            else if(digit_key==SDLK_KP_0)digit=0;
            else if(digit_key==SDLK_BACKSPACE)digit=-1;
            if(digit>=-1 && front_end.practice_number_key(digit)){dirty=true;continue;}
            switch (event.key.keysym.sym) {
            case SDLK_UP:
                front_end.input(menu::Input::up);
                dirty = true;
                break;
            case SDLK_DOWN:
                front_end.input(menu::Input::down);
                dirty = true;
                break;
            case SDLK_LEFT:
            case SDLK_RIGHT: {
                const auto direction=event.key.keysym.sym==SDLK_LEFT ? menu::Input::left : menu::Input::right;
                front_end.input(direction);
                front_end.practice_arm_repeat(direction,host_window::now_ns());
                dirty = true;
                break;
            }
            case SDLK_RETURN:
            case SDLK_KP_ENTER:
            case SDLK_z:
                if (front_end.input(menu::Input::confirm)) running = false;
                dirty = true;
                break;
            case SDLK_ESCAPE:
                if ((!front_end.live_main() || front_end.replay_menu_owns_cancel()) && front_end.input(menu::Input::cancel)) running = false;
                dirty = true;
                break;
            case SDLK_q:
                if(front_end.watching_replay()){front_end.input(menu::Input::replay_quick_exit);dirty=true;}
                break;
            default:
                break;
            }
        }
        if (!running) break;
        const auto now=host_window::now_ns();schedule.wake();dirty|=front_end.observe_text_time(now);
        dirty|=front_end.practice_repeat(now,(SDL_GetWindowFlags(window)&SDL_WINDOW_INPUT_FOCUS)!=0);
        while(schedule.due(now)) {
            const bool focused=(SDL_GetWindowFlags(window)&SDL_WINDOW_INPUT_FOCUS)!=0;
            joystick.update(focused);
            if(joystick_menu(front_end,joystick)){running=false;break;}
            dirty|=joystick.edges()!=0;
            auto in=host_window::input(keyboard.keys(),focused);in.held|=joystick.host_actions();
            std::int64_t sample_begin=0;bool sample_focused=false;
            auto source=keyboard.elapsed_source([&] {
                sample_focused=(SDL_GetWindowFlags(window)&SDL_WINDOW_INPUT_FOCUS)!=0;
                return host_window::now_ns();
            },[&](pc98_input::Operation) {if(trace)sample_begin=host_window::now_ns();});
            source=joystick.source(std::move(source),[&]{sample_focused=(SDL_GetWindowFlags(window)&SDL_WINDOW_INPUT_FOCUS)!=0;return sample_focused;});
            const pc98_input::Observer observer=[&](const pc98_input::Observation& sample) {
                trace.input_poll(schedule.total()+1,sample_begin,host_window::now_ns(),sample,
                    sample_focused,front_end.window_snapshot());
            };
            const auto before=front_end.slowdown();const auto deadline=schedule.next();
            const auto logic=front_end.sample_recording_tick(focused && !(SDL_GetWindowFlags(window)&SDL_WINDOW_MINIMIZED));
            const auto begin=trace ? host_window::now_ns() : 0;
            const bool was_animated=front_end.animated();
            front_end.advance_window(in.held,in.shift,source,trace ? observer : pc98_input::Observer{},false,
                keyboard,focused && !(SDL_GetWindowFlags(window)&SDL_WINDOW_MINIMIZED));
            const auto end=(trace || logic) ? host_window::now_ns() : 0;
            front_end.record_host_logic(logic,end,before);
            dirty|=was_animated || front_end.animated();schedule.completed(front_end.slowdown());
            if(trace)trace.refresh(schedule.total(),begin,end,deadline,in,focused,before,
                front_end.slowdown(),front_end.window_snapshot());
        }
        const auto discarded=schedule.resync(now,front_end.slowdown());
        if(trace)trace.resync(now,discarded,front_end.slowdown());
        const auto present_begin=trace ? host_window::now_ns() : 0;const bool updated=dirty;
        if (dirty) {
            frame = front_end.frame();
            SDL_UpdateTexture(
                texture, nullptr, frame.pixels.data(), int(frame.width * 4)
            );
            dirty = false;
        }
        int output_width = 0;
        int output_height = 0;
        SDL_GetRendererOutputSize(renderer, &output_width, &output_height);
        const double scale = std::min(
            double(output_width) / frame.width,
            double(output_height) / frame.height
        );
        SDL_Rect destination{
            int((output_width - frame.width * scale) / 2),
            int((output_height - frame.height * scale) / 2),
            int(frame.width * scale), int(frame.height * scale)
        };
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        SDL_RenderCopy(renderer, texture, nullptr, &destination);
        SDL_RenderPresent(renderer);
        if(trace)trace.present(schedule.total(),present_begin,host_window::now_ns(),updated);
    }
    front_end.close_window();
    trace.finish(front_end.window_snapshot());
}

#endif

} // namespace

void run_title(
    const PiImage& background, const Bytes& numeral_bytes,
    const Bytes& label_bytes, const Bytes& cursor_bytes,
    const PiImage& selection_background, const Bytes& portrait_bytes,
    const MainAssets& main_assets,
    const std::string& screenshot, const std::string& options_screenshot,
    const std::string& character_screenshot,
    const std::string& shot_screenshot,
    const std::string& handoff_screenshot,
    const std::string& main_screenshot, const std::string& shooting_screenshots,
    const std::string& combat_screenshots,const std::string& midboss_screenshots,
    const std::string& orange_screenshots,const std::string& dialog_screenshots,
    const std::string& stage2_screenshots,const std::string& kurumi_screenshots,const std::string& stage3_screenshots,const std::string& elly_screenshots,const std::string& stage4_screenshots,const std::string& reimu_screenshots,const std::string& marisa_screenshots,const std::string& stage5_screenshots,const std::string& yuuka5_screenshots,const std::string& stage6_screenshots,const std::string& ending_screenshots,const std::string& registration_checks,const std::string& gameover_checks,const std::string& score_route_checks,const std::string& bomb_checks,const std::string& extra_checks,const std::string& mugetsu_checks,const std::string& gengetsu_checks,const std::string& extra_clear_checks,const std::string& extra_maine_checks,const std::string& op_score_checks,const std::string& op_ranking_checks,const std::string& op_music_checks,const std::string& demo_checks, bool window
) {
    const CdgSheet numerals(numeral_bytes);
    const CdgSheet labels(label_bytes);
    const CdgSheet cursors(cursor_bytes);
    const CdgSheet portraits(portrait_bytes);
    if(!main_assets.ordinary_trace_checks.empty()) {
        require_view(!window && main_assets.muted && !main_assets.full_startup, "ordinary trace requires a muted headless component start");
        run_ordinary_front_trace(background,numerals,labels,cursors,selection_background,portraits,main_assets);return;
    }
    if(!main_assets.sampled_input_checks.empty()) {
        require_view(!window,"sampled frontend checks require a headless run");
        run_sampled_frontend_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets);return;
    }
    if(!main_assets.natural_route_checks.empty()) {
        require_view(!window && main_assets.muted && main_assets.full_startup,
                     "natural routes require a headless muted full startup");
        run_natural_route_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,main_assets.natural_route_checks);return;
    }
    if(!main_assets.startup_checks.empty()) {
        require_view(!window,"startup controls require a headless muted run");
        run_startup_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,main_assets.startup_checks);return;
    }
    if(!main_assets.resident_sound_checks.empty()) {
        require_view(!window,"resident sound controls require a headless run");
        run_resident_sound_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,main_assets.resident_sound_checks);return;
    }
    const dialog::Font preview_font(main_assets.font_bitmap);
    const auto preview_patch_labels=main_assets.menu_labels.empty() ? std::nullopt : std::make_optional<CdgSheet>(main_assets.menu_labels);
    menu::State initial_state;
    if(!main_assets.save_directory.empty()) {
        std::ifstream language(std::filesystem::path(main_assets.save_directory)/"menu-language.txt",std::ios::binary);
        std::string value;
        if(std::getline(language,value) && value=="en" && language.peek()==std::char_traits<char>::eof())
            initial_state=menu::State(false,{},menu::Language::english);
    }
    const Frame initial = render_menu(background,numerals,labels,cursors,initial_state,&preview_font,preview_patch_labels ? &*preview_patch_labels : nullptr);
    if(!main_assets.sound_scene_checks.empty()) {
        require_view(!window && main_assets.muted,"sound scene controls require a headless muted run");
        auto observed=main_assets;observed.capture_sound_scenes=true;
        run_sound_option_checks(background,numerals,labels,cursors,selection_background,portraits,observed,main_assets.sound_scene_checks+"/options");
        run_sound_menu_checks(background,numerals,labels,cursors,selection_background,portraits,observed,main_assets.sound_scene_checks+"/menus");
        run_score_route_checks(background,numerals,labels,cursors,selection_background,portraits,observed,main_assets.sound_scene_checks+"/score");
        return;
    }
    if(!main_assets.sound_checks.empty()) {
        require_view(!window,"sound controls require a headless muted run");
        run_sound_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,main_assets.sound_checks);return;
    }
    if(!main_assets.configuration_checks.empty()) {
        require_view(!window,"configuration controls require a headless run");
        run_configuration_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,main_assets.configuration_checks);return;
    }
    if(!main_assets.setup_checks.empty()) {
        require_view(!window,"setup controls require a headless run");
        run_setup_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,main_assets.setup_checks);return;
    }
    if(!demo_checks.empty()) {
        if(main_assets.demo_entry_palette) {
            require_view(!window,"demo palette capture requires headless execution");
            run_demo_entry_palette_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,demo_checks);return;
        }
        if(main_assets.demo_pictures) {
            require_view(!window,"demo picture capture requires headless execution");
            run_demo_picture_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,demo_checks);return;
        }
        run_demo_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,demo_checks);return;
    }
    if(!op_music_checks.empty()) {
        run_op_music_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,op_music_checks);return;
    }
    if(!op_ranking_checks.empty()) {
        run_op_ranking_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,op_ranking_checks);return;
    }
    if(!op_score_checks.empty()) {
        run_op_score_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,op_score_checks);return;
    }
    if(!extra_maine_checks.empty()) {
        require_view(main_assets.muted,"Extra MAINE checks must remain muted");
        run_gengetsu_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,extra_maine_checks,true,true);
        return;
    }
    if(!extra_clear_checks.empty()) {
        require_view(main_assets.muted,"Extra clear checks must remain muted");
        run_gengetsu_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,extra_clear_checks,true);
        return;
    }
    if(!gengetsu_checks.empty()) {
        require_view(!window,"Gengetsu controls require a headless run");
        run_gengetsu_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,gengetsu_checks);
        return;
    }
    if(!mugetsu_checks.empty()) {
        require_view(!window,"Mugetsu controls require a headless run");
        run_mugetsu_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,mugetsu_checks);
        return;
    }
    if(!extra_checks.empty()) {
        require_view(!window,"Extra controls require a headless run");
        run_extra_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,extra_checks);
        return;
    }
    if(!bomb_checks.empty()) {
        require_view(!window,"Bomb controls require a headless run");
        run_bomb_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,bomb_checks);
        return;
    }
    if(!score_route_checks.empty()) {
        require_view(!window,"score-route controls require a headless run");
        run_score_route_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,score_route_checks);
        return;
    }
    if(!main_assets.practice_checks.empty()) {
        namespace fs=std::filesystem;
        const fs::path out(main_assets.practice_checks);
        require_view(!window && main_assets.muted && fs::create_directory(out),"practice checks require fresh muted outputs");
        FrontEnd::verify_boss_guide();
        auto assets=main_assets;assets.save_directory=(out/"save").string();
        fs::create_directory(assets.save_directory);
        {
            namespace cfg=th04::portable::configuration;
            const auto dir=fs::path(assets.save_directory);
            cfg::HostStore::commit_file(dir/"MIKO.CFG",cfg::save(cfg::Bytes(10),cfg::encode(menu::Options{}),true).file);
            cfg::HostStore store(dir);
            auto options=store.visual();options.more_info=true;store.save_visual(options);
        }
        const auto path=fs::path(assets.save_directory)/"GENSOU.SCR";
        const auto read=[&] {std::ifstream in(path,std::ios::binary);return Bytes(std::istreambuf_iterator<char>(in),{});};
        { // Valid local fixture: only Reimu A has an Extra unlock.
            std::ofstream file(path,std::ios::binary);
            for(unsigned i=0;i<score_file::section_count;++i) {
                score_file::Section section{};score_file::initialize_rows(section);
                section[score_file::cleared_offset]=i==1 ? 1 : 0;
                score_file::encode_main(section,[]{return std::uint16_t(0);});
                file.write(reinterpret_cast<const char*>(section.data()),std::streamsize(section.size()));
            }
            require_view(bool(file),"Practice score fixture write failed");
        }
        const auto initial=read();
        using menu::Input;
        const auto key=[](FrontEnd& scene,unsigned held,unsigned count=1) {
            pc98_input::Sample sample;
            sample.keys[0]=(held&0x2000) ? 1 : 0;
            sample.keys[7]=std::uint8_t((held&1 ? 4 : 0)|(held&2 ? 0x20 : 0)|(held&4 ? 8 : 0)|(held&8 ? 0x10 : 0));
            sample.keys[5]=std::uint8_t((held&0x20 ? 2 : 0)|(held&0x800 ? 4 : 0));
            const pc98_input::SampleSource source=[&](pc98_input::Operation){return sample;};
            for(unsigned i=0;i<count;++i)scene.advance_sampled(std::uint16_t(held),false,source,false);
        };
        const auto row=[](FrontEnd& scene,std::size_t expected) {
            for(std::size_t i=0;i<scene.practice_menu().row_count() && scene.practice_menu().row()!=expected;++i)
                scene.input(Input::down);
            require_view(scene.practice_menu().row()==expected,"Practice menu row not reachable");
        };
        const auto start=[&](FrontEnd& scene) {row(scene,unsigned(practice::Row::start));scene.input(Input::confirm);};
        const auto setup=[&](FrontEnd& scene,unsigned character,unsigned shot,bool persist=false) {
            scene.enable_registration();scene.enable_native_replay();scene.enable_practice(persist);
            for(unsigned i=0;i<8 && scene.menu_state().selection()!=unsigned(menu::MainChoice::practice);++i)
                scene.input(Input::down);
            scene.input(Input::confirm);
            if(character)scene.input(Input::right);
            scene.input(Input::confirm);
            if(shot)scene.input(Input::down);
            scene.input(Input::confirm);
            require_view(scene.practice_setup(),"Title Practice did not reach Setup after shot select");
        };
        {
            namespace cfg=th04::portable::configuration;
            auto visual_assets=assets;visual_assets.save_directory=(out/"visual-save").string();
            const auto cfg_path=fs::path(visual_assets.save_directory)/"MIKO.CFG";
            cfg::HostStore::commit_file(cfg_path,cfg::save(cfg::Bytes(10),cfg::encode(menu::Options{}),true).file);
            const auto file=cfg_path.parent_path()/"visual-options.txt";
            const auto set_file=[&](const std::string& text) {
                cfg::HostStore::commit_file(file,Bytes(text.begin(),text.end()));
            };
            const auto load_visual=[&]{return cfg::HostStore(cfg_path.parent_path()).visual();};
            require_view(load_visual()==menu::VisualOptions{} && fs::exists(file),"Missing first-run visual defaults");
            set_file("TH04VIS4 0 1 0 0 1 1\n");
            auto custom=menu::VisualOptions{};custom.vsync=true;
            require_view(load_visual()==custom && load_visual()==custom,"Legacy VSync or new defaults lost during migration");
            set_file("TH04VIS6 0 1 0 0 1 1 0 1\n");
            custom.smooth_motion=false;
            require_view(load_visual()==custom && load_visual()==custom,"Explicit legacy Smooth Motion override lost");
            set_file("TH04VIS7\r\nVSync=1\r\nSmoothMotion=0\r\nEnhancedInput=0\r\nHitboxes=9\r\nDisplay=-1\r\n"
                "StageIntro=0\r\nShowGraze=1\r\nPracticeAdvanced=1\r\nHitboxCenterDot=1\r\n");
            custom.enhanced_input=false;custom.show_stage_intro=false;custom.show_graze=true;
            custom.practice_advanced=true;custom.hitbox_center_dot=true;
            require_view(load_visual()==custom,"File-only overrides or invalid value fallback failed");
            set_file("TH04VIS1 1 0 0\n");
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&visual_assets);
            scene.enable_configuration();scene.enable_registration();
            require_view(scene.menu_state().visual()==menu::VisualOptions{true,menu::Hitboxes::off,menu::Display::windowed,false},
                "Previous visual configuration was not migrated");
            while(scene.menu_state().selection()!=unsigned(menu::MainChoice::options))scene.input(Input::down);
            scene.input(Input::confirm);
            while(scene.menu_state().selection()!=unsigned(menu::OptionChoice::more_info))scene.input(Input::down);
            scene.input(Input::down);scene.input(Input::right);
            scene.input(Input::down);
            unsigned attempts=0;
            scene.apply_display_mode([&](menu::Display mode,bool){++attempts;return mode!=menu::Display::exclusive;});
            scene.input(Input::right);scene.input(Input::right);
            require_view(attempts==2 && scene.menu_state().visual()==menu::VisualOptions{true,menu::Hitboxes::focus,menu::Display::borderless},
                "Option display failure did not roll back");
            scene.input(Input::left);
            scene.input(Input::down);
            require_view(scene.menu_state().selection()==unsigned(menu::OptionChoice::reset) && attempts==3,
                "Display Mode must lead directly to Reset without switching display modes");
            while(scene.menu_state().selection()!=unsigned(menu::OptionChoice::hitboxes))scene.input(Input::up);
            write_bmp((out/"visual-options.bmp").string(),scene.frame());
            const auto expected=scene.menu_state().visual();
            scene.input(Input::cancel);
            cfg::HostStore reload(visual_assets.save_directory);
            require_view(reload.visual()==expected,"visual options did not persist");
            while(scene.menu_state().selection())scene.input(Input::down);
            scene.input(Input::confirm);scene.input(Input::confirm);scene.input(Input::confirm);
            for(unsigned i=0;i<80;++i)scene.advance(0,false,false);
            const auto has_marker=[](FrontEnd& view,std::uint32_t center=0xffffffffu) {
                const auto p=view.main_state().player().position().current;
                const auto shake=view.main_state().playfield_shift();
                const int x=32+motion::floor_pixel(p.x)+shake.x,y=16+motion::floor_pixel(p.y)+shake.y;
                const auto& pixels=view.frame().pixels;
                return pixels[y*640+x]==center && pixels[y*640+x+2]==0xffffffffu &&
                    pixels[y*640+x+3]==0xff1caa56u && pixels[(y-3)*640+x]==0xff1caa56u;
            };
            scene.repaint();require_view(!has_marker(scene),"focus marker visible with Shift released");
            scene.advance(0,true);require_view(has_marker(scene),"focus marker missing with Shift held");
            write_bmp((out/"focus-hitbox.bmp").string(),scene.frame());
            for(unsigned frame=1;frame<=FocusIndicator::fade_frames;++frame) {
                scene.advance(0,false);
                if(frame<=2)require_view(has_marker(scene),"Focus marker dimmed in the first two release frames");
                if(frame==3)write_bmp((out/"focus-fade.bmp").string(),scene.frame());
                if(frame==FocusIndicator::fade_frames)
                    require_view(!has_marker(scene),"Focus marker remained after the six-frame fade");
            }
            scene.advance(0,true);scene.advance(0,false);
            for(unsigned i=0;i<8;++i)scene.repaint();
            require_view(has_marker(scene),"Repainting consumed the release delay");
            scene.advance(0,false);scene.advance(0,false);scene.advance(0,true);
            require_view(has_marker(scene),"Refocusing failed to restore the marker mid-fade");
            auto all_settings=reload.visual();
            all_settings.hitboxes=menu::Hitboxes::all;
            all_settings.hitbox_center_dot=true;
            reload.save_visual(all_settings);
            FrontEnd all(background,numerals,labels,cursors,selection_background,portraits,&visual_assets);
            all.enable_configuration();all.enable_registration();
            all.input(Input::confirm);all.input(Input::confirm);all.input(Input::confirm);
            const auto cyan_count=[&] {
                const auto& pixels=all.frame().pixels;
                std::size_t count=0;
                for(int y=16;y<384;++y)count+=std::count(pixels.begin()+y*640+32,pixels.begin()+y*640+416,0xff00ffffu);
                return count;
            };
            all.repaint();const auto before=cyan_count();
            constexpr auto max_ticks=1500u;
            bool drew_hazard=false;
            for(unsigned i=0;i<max_ticks && !drew_hazard;++i) {
                all.advance(0,false,false);
                if(!all.main_state().contacts().empty() && i%8==0) {
                    all.repaint();
                    drew_hazard=cyan_count()>before+20 && has_marker(all,0xff0041ebu);
                }
            }
            require_view(drew_hazard,"All mode did not draw visible cyan hazards and the player marker");
            write_bmp((out/"all-hitboxes.bmp").string(),all.frame());
        }
        unsigned checks=0;
        unsigned boss_checks=0,enrage_checks=0;
        for(unsigned character=0;character<2;++character)for(unsigned stage_id=0;stage_id<7;++stage_id) {
            if(character && stage_id!=3)continue; // Alternate Stage 4 boss only.
            const auto entries=practice::catalog(stage_id,character);
            for(unsigned index=0;index<entries.size();++index) {
                const auto target=entries[index].target;
                const bool boss=target.kind==practice::TargetKind::boss;
                if((character && !boss) || !practice::visible_start(target))continue;
                const bool enraged=practice::enraged_start(target);
                FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&assets);
                if(boss)scene.enable_configuration();
                setup(scene,character,0);
                for(unsigned i=0;i<stage_id;++i)scene.input(Input::right);
                if(boss) {
                    row(scene,unsigned(practice::Row::category));scene.input(Input::right);
                    if(stage_id==6 && scene.practice_menu().target().target.boss!=target.boss) {
                        row(scene,unsigned(practice::Row::boss));scene.input(Input::right);
                    }
                    row(scene,unsigned(practice::Row::group));
                    for(unsigned i=0;i<entries.size() && practice::attack_group(scene.practice_menu().target().target)!=practice::attack_group(target);++i)
                        scene.input(Input::right);
                }
                row(scene,unsigned(practice::Row::target));
                for(unsigned i=0;i<entries.size() && !(scene.practice_menu().target().target==target);++i)scene.input(Input::right);
                require_view(scene.practice_menu().target().target==target,"Practice selection did not identify its target");
                if(stage_id==2 && target.frame==8900)write_bmp((out/"setup-stage3.bmp").string(),scene.frame());
                if(enraged)require_view(!scene.practice_menu().selected_settings().timedown,"Enraged entry aliased the legacy Timedown flag");
                if(boss) {
                    // Keep regression fixtures reproducible: some existing
                    // randomized sub-attacks may not appear before timeout.
                    row(scene,unsigned(practice::Row::seed));
                    const auto seed=std::to_string(0x4d41494fu);
                    for(char digit:seed)require_view(scene.practice_number_key(digit-'0'),"Practice fixture seed input failed");
                    scene.input(Input::confirm);
                }
                start(scene);
                if(boss) {
                    for(unsigned i=0;i<450 && scene.practice_building();++i)key(scene,0);
                    if(!scene.live_main() || scene.practice_building()) {
                        std::cerr<<"Practice failed Boss target stage="<<stage_id<<" character="<<character
                            <<" boss="<<unsigned(target.boss)<<" phase="<<unsigned(target.phase)
                            <<" variant="<<unsigned(target.variant)<<" attack="<<unsigned(target.attack)<<'\n';
                        throw std::runtime_error("Practice boss target did not start");
                    }
                    const auto& main=scene.main_state();
                    const bool orange_opening=stage_id==0 && target.phase==2 && !target.attack;
                    require_view(main.boss_active() && main.boss_snapshot().phase==(orange_opening ? 1 : target.phase),
                        "Boss started on a different phase");
                    const auto any=[](const auto& slots){return std::any_of(slots.begin(),slots.end(),[](const auto& p){return p.flag!=0;});};
                    require_view(!any(main.bullets().snapshot().entities) && !any(main.gathers().snapshot().entities) &&
                        !any(main.thick_lasers().snapshot().beams) && !main.life().hit,
                        "Practice published old hazards at handoff");
                    if(stage_id==6)require_view(target.boss==unsigned(practice::Boss::gengetsu) ? main.gengetsu_active() : main.mugetsu_active(),
                        "Extra Boss target used the wrong actor");
                    if(main.gengetsu_active()) {
                        require_view(main.life().palette_tone==100 && main.boss_snapshot().palette_tone==100,
                            "Gengetsu practice entry carried the prior dialogue dimming into battle");
                        if(target.phase==2 && !target.attack) {
                            scene.repaint();write_bmp((out/"gengetsu-practice-entry.bmp").string(),scene.frame());
                        }
                    }
                    if(main.elly_active()) {
                        if(target.phase==0)require_view(main.frames()==7834,"Elly dialogue no longer opens at the original scroll gate");
                        if(target.frame) {
                            require_view(main.frames()==target.frame && target.phase==1 && main.boss_snapshot().hp==6000,
                                "Elly overlapping entrance did not start at the specified wave");
                            key(scene,0);
                            const auto& wave=main.enemies().snapshot().entities;
                            require_view(main.frames()==target.frame+1 && main.boss_snapshot().phase==1 &&
                                std::any_of(wave.begin(),wave.end(),[](const auto& e){return e.flag!=th04::portable::enemy::free;}),
                                "Elly entrance suppressed the corresponding real STD wave");
                        }
                        if(target.phase==3)require_view(main.elly()->snapshot().pattern_group==target.variant,"Wrong Elly attack group");
                    }
                    if(main.marisa_active() && target.phase==2)
                        require_view(main.marisa()->snapshot().variant==target.variant,"Wrong Marisa attack variant");
                    if(enraged) {
                        require_view(!scene.stage_eyecatch_active(),"Enraged start played the story eyecatch");
                        scene.repaint();
                        write_bmp((out/(std::string("clean-")+std::string(practice::boss_name(practice::Boss(target.boss)))+
                            "-p"+std::to_string(target.phase)+".bmp")).string(),scene.frame());
                        const auto x=main.player().position().current.x;
                        key(scene,4);
                        require_view(main.player().position().current.x<x && !main.life().hit,"Enraged lead-in did not accept immediate safe movement");
                        key(scene,0,stage_id==4 ? 164u : 44u);
                        require_view(main.boss_snapshot().phase==target.phase,"Enraged lead-in did not reach its live phase");
                        scene.repaint();
                        const auto& pixels=scene.frame().pixels;
                        PiImage ink;ink.palette[14*3]=255;ink.palette[14*3+1]=168;ink.palette[14*3+2]=80;
                        const auto amber=palette_color(ink,14);
                        bool has_rage=false;
                        for(int y=160;y<176;++y)has_rage|=std::find(pixels.begin()+y*640+448,pixels.begin()+y*640+512,amber)!=pixels.begin()+y*640+512;
                        require_view(has_rage,"Timedown HUD lost the amber ENRAGED label");
                        write_bmp((out/(std::string("enraged-")+std::string(practice::boss_name(practice::Boss(target.boss)))+
                            "-p"+std::to_string(target.phase)+".bmp")).string(),scene.frame());
                    }
                    if(stage_id==2 && target.phase==3 && target.variant==1) {
                        scene.repaint();write_bmp((out/"elly-attack.bmp").string(),scene.frame());
                    }
                    if(enraged)++enrage_checks;else ++boss_checks;
                    key(scene,0,8);
                    require_view(scene.live_main(),"Playable Boss target exited its stage on resume");
                    continue;
                }
                require_view(scene.practicing() && scene.live_main() && scene.resource_stage()==stage_id &&
                    scene.main_state().frames()==target.frame && !scene.main_state().midboss_state().active,
                    "Practice logical start frame or actor identity changed");
                key(scene,0x20,2);
                require_view(scene.main_state().frames()==target.frame,"Practice launch confirmation leaked into game");
                key(scene,0);
                require_view(scene.main_state().frames()==target.frame+1 && !scene.dialog_active(),"Practice first tick did not run");
                if(target.kind==practice::TargetKind::midboss) {
                    const auto& mid=scene.main_state().midboss_state();
                    require_view(mid.active && mid.start_frame==target.frame,"Practice midboss did not activate on its real tick");
                } else if(target.kind==practice::TargetKind::chapter) {
                    const auto& actors=scene.main_state().enemies().snapshot().entities;
                    require_view(std::any_of(actors.begin(),actors.end(),[](const auto& e){return e.flag!=th04::portable::enemy::free;}),
                        "Practice chapter did not dispatch its first wave");
                }
                if(stage_id==3 && target.frame==5600) {
                    scene.repaint();write_bmp((out/"second-midboss.bmp").string(),scene.frame());
                    const auto seed_before=scene.resident().random_seed_source;
                    const auto loads_before=scene.practice_asset_loads();
                    const auto generation=scene.generation();
                    key(scene,0xa000);key(scene,0xa000,2);key(scene,0);
                    require_view(scene.practicing() && scene.resource_stage()==3 && scene.main_state().frames()==5603 &&
                        scene.main_state().midboss_state().start_frame==5600 && !scene.pause_active() &&
                        scene.generation()==generation+2 && scene.resident().random_seed_source!=seed_before &&
                        scene.practice_asset_loads()==loads_before,"Held Practice shortcut lost its target, new seed, or warm resources");
                    key(scene,0x2000,6);key(scene,0,8);
                    require_view(scene.pause_active() && scene.pause_replay_available(),"Practice recording was not available after restart");
                    key(scene,1,2);key(scene,0,6);key(scene,0x20,4);key(scene,0,8);
                    require_view(scene.practice_setup() && !scene.practicing() && scene.practice_menu().target().target==target,
                        "Pause exit did not restore Practice Setup and selected target");
                    row(scene,unsigned(practice::Row::target));scene.input(Input::right);
                    const auto next=scene.practice_menu().target().target;
                    require_view(next.frame!=target.frame,"Practice re-entry fixture did not change its start");
                    key(scene,0);start(scene);
                    require_view(scene.live_main() && scene.main_state().frames()==next.frame &&
                        scene.practice_asset_loads()==loads_before,"Re-entry from setup reloaded the same stage's assets");
                    key(scene,0);key(scene,0x2000,6);key(scene,0,8);
                    key(scene,1,2);key(scene,0,6);key(scene,0x20,4);key(scene,0,8);
                    require_view(scene.practice_setup(),"Warm re-entry did not return to setup");
                    scene.input(Input::cancel);scene.input(Input::cancel);scene.input(Input::cancel);
                    require_view(scene.menu_state().screen()==menu::Screen::main && scene.program()==application::Program::op,
                        "Cancel chain did not restore ordinary title");
                }
                ++checks;
            }
        }
        {
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&assets);
            setup(scene,0,1);scene.input(Input::left);
            require_view(scene.practice_menu().stage()==6,"Extra Practice must not require a Story clear");
            // Real Game Over via sampled input, including one accepted Continue.
            scene.input(Input::right);start(scene);
            bool continued=false;
            bool saw_game_over=false,resumed=false;
            for(unsigned i=0;i<30000 && scene.live_main();++i) {
                const auto* gameover=scene.main_state().game_over();
                saw_game_over|=gameover!=nullptr;
                continued|=scene.main_state().scoreboard().digits[0]!=0;
                resumed|=continued && !gameover;
                const bool pulse=i%20<10;
                unsigned held=0;
                if(gameover)held=pulse ? (resumed ? 0x2000 : (continued ? 0 : 0x20)) : 0;
                else if(scene.dialog_active())held=pulse ? 0x20 : 0;
                else if(resumed)held=0x20;
                key(scene,held);
            }
            if(!scene.practice_result() && scene.live_main()) {
                const auto& state=scene.main_state();
                std::cerr<<"Practice game-over fixture final frame="<<state.frames()<<" over="<<bool(state.game_over())
                    <<" phase="<<(state.game_over() ? int(state.game_over()->phase()) : -1)
                    <<" dialog="<<scene.dialog_active()<<" pause="<<scene.pause_active()
                    <<" lives="<<unsigned(state.score().remaining_lives)<<'\n';
            }
            require_view(saw_game_over,"Practice Game Over fixture did not lose its lives");
            require_view(continued,"Practice Game Over fixture did not accept Continue");
            require_view(scene.practice_result() && !scene.replay_terminal_prompt(),"Practice did not end at isolated Game Over result");
            scene.repaint();write_bmp((out/"game-over.bmp").string(),scene.frame());
            key(scene,0);scene.input(Input::confirm);
            require_view(scene.live_main() && scene.main_state().frames()==0 && scene.main_state().scoreboard().digits[0]==0,
                "Practice retry retained previous run statistics");
        }
        {
            namespace cfg=th04::portable::configuration;
            auto input=assets;
            input.save_directory=(out/"advanced-save").string();
            const auto save=fs::path(input.save_directory);
            cfg::HostStore::commit_file(save/"MIKO.CFG",cfg::save(cfg::Bytes(10),cfg::encode(menu::Options{}),true).file);
            cfg::HostStore store(save);
            auto options=store.visual();
            options.practice_advanced=true;
            store.save_visual(options);
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&input);
            scene.enable_configuration();setup(scene,0,0,true);
            for(const auto setting:{practice::Row::lives,practice::Row::bombs,practice::Row::power,
                practice::Row::dream,practice::Row::rank,practice::Row::rank_lock,practice::Row::score,
                practice::Row::point_items,practice::Row::graze,practice::Row::seed}) {
                row(scene,unsigned(setting));scene.input(Input::right);
            }
            row(scene,unsigned(practice::Row::advanced));scene.input(Input::confirm);
            for(const auto setting:{practice::AdvancedRow::continues,practice::AdvancedRow::extends,
                practice::AdvancedRow::misses,practice::AdvancedRow::bombs_used,practice::AdvancedRow::power_overflow}) {
                row(scene,unsigned(setting));scene.input(Input::right);
            }
            scene.repaint();write_bmp((out/"advanced.bmp").string(),scene.frame());
            scene.input(Input::cancel);
            const auto expected=scene.practice_menu().selected_settings();
            start(scene);
            auto& main=scene.main_state();
            require_view(scene.practicing() && main.score().remaining_lives==expected.lives &&
                main.score().remaining_bombs==expected.bombs && main.score().power==expected.power &&
                main.score().dream_items_collected==expected.dream && main.score().power_overflow==expected.power_overflow &&
                main.score().stage_point_items_collected==expected.point_items && main.bullets().snapshot().graze==expected.graze &&
                main.scoreboard().digits[0]==expected.continues && main.scoreboard().extends==expected.extends &&
                main.life().misses==expected.misses && main.life().bombs_used==expected.bombs_used &&
                main.scoreboard().performance==expected.performance && main.scoreboard().minimum==expected.performance &&
                main.scoreboard().maximum==expected.performance && main.awarded_score_units()*10==expected.score &&
                expected.fixed_seed && scene.resident().random_seed_source==expected.seed,
                "Practice options did not reach gameplay state");

            options.practice_advanced=false;
            store.save_visual(options);
            FrontEnd hidden(background,numerals,labels,cursors,selection_background,portraits,&input);
            hidden.enable_configuration();setup(hidden,0,0,true);
            require_view(!hidden.practice_menu().row_visible(unsigned(practice::Row::advanced)) &&
                hidden.practice_menu().selected_settings().misses==expected.misses,"Saved Practice counters lost while hidden");
            row(hidden,unsigned(practice::Row::graze));hidden.input(Input::right);
            start(hidden);
            const auto& clean=hidden.main_state();
            require_view(!clean.life().misses && !clean.life().bombs_used && !clean.scoreboard().digits[0] &&
                !clean.scoreboard().extends && !clean.score().power_overflow &&
                clean.score().stage_point_items_collected==expected.point_items &&
                clean.bullets().snapshot().graze==expected.graze+1,"Advanced visibility changed the wrong starting values");

            options.practice_advanced=true;
            store.save_visual(options);
            FrontEnd restored(background,numerals,labels,cursors,selection_background,portraits,&input);
            restored.enable_configuration();setup(restored,0,0,true);
            require_view(restored.practice_menu().row_visible(unsigned(practice::Row::advanced)) &&
                restored.practice_menu().selected_settings().misses==expected.misses &&
                restored.practice_menu().selected_settings().power_overflow==expected.power_overflow &&
                restored.practice_menu().selected_settings().graze==expected.graze+1,"Reopening Advanced Settings lost saved counters");
            restored.input(Input::left);
            row(restored,unsigned(practice::Row::category));restored.input(Input::right);
            row(restored,unsigned(practice::Row::start));
            write_bmp((out/"extra-practice-setup.bmp").string(),restored.frame());
        }
        {
            FrontEnd first(background,numerals,labels,cursors,selection_background,portraits,&assets);
            setup(first,0,1,true);
            first.input(Input::left);
            row(first,unsigned(practice::Row::category));first.input(Input::right);
            row(first,unsigned(practice::Row::power));first.input(Input::right);
            first.practice_arm_repeat(Input::right,1'000'000'000);
            require_view(!first.practice_repeat(1'299'999'999,true) && first.practice_repeat(1'300'000'000,true) &&
                first.practice_menu().selected_settings().power==12,"Practice frontend repeat delay or step changed");
            require_view(!first.practice_repeat(1'350'000'000,false) && !first.practice_repeat(1'400'000'000,true),
                "Practice repeat survived focus loss");
            for(int digit:{1,2,8})require_view(first.practice_number_key(digit),"Power keyboard entry not accepted");
            first.input(Input::confirm);
            row(first,unsigned(practice::Row::score));
            for(int digit:{1,2,3,4,5,6,7,8,0})require_view(first.practice_number_key(digit),"Score keyboard entry not accepted");
            first.input(Input::confirm);
            row(first,unsigned(practice::Row::seed));first.input(Input::confirm);
            for(int digit:{4,2,7,-1,9})require_view(first.practice_number_key(digit),"Seed keyboard entry not accepted");
            first.input(Input::confirm);
            first.input(Input::cancel); // Store before leaving, with no run started.
            FrontEnd reopened(background,numerals,labels,cursors,selection_background,portraits,&assets);
            setup(reopened,0,1,true);
            const auto& restored=reopened.practice_menu();
            require_view(restored.stage()==6 && restored.boss_category() && restored.selected_settings().power==128 &&
                restored.selected_settings().score==123456780 && restored.selected_settings().fixed_seed && restored.selected_settings().seed==429,
                "Practice settings, category, or numeric input were not restored in a fresh frontend");
            write_bmp((out/"practice-restored.bmp").string(),reopened.frame());
            row(reopened,unsigned(practice::Row::group));reopened.input(Input::right);
            row(reopened,unsigned(practice::Row::target));reopened.input(Input::right);
            const auto saved_attack=reopened.practice_menu().target().target;
            require_view(saved_attack.attack!=0 && practice::attack_group(saved_attack)==9400,
                "Practice did not select a new Mugetsu child attack");
            write_bmp((out/"boss-group-menu.bmp").string(),reopened.frame());
            reopened.input(Input::cancel);
            FrontEnd latest(background,numerals,labels,cursors,selection_background,portraits,&assets);
            setup(latest,0,1,true);
            require_view(latest.practice_menu().target().target==saved_attack && latest.practice_menu().selected_settings().seed==429,
                "Saved group child did not restore from TH04PRAC2");
        }
        // Record field, regular boss and Enraged entries through the real
        // pause picker, then play them in a fresh OP.
        for(unsigned fixture:{0u,1u,2u}) {
            const bool boss_entry=fixture!=0,enraged=fixture==2;
            const std::string name=enraged ? "enraged" : boss_entry ? "boss" : "field";
            namespace cfg=th04::portable::configuration;
            auto input=assets;
            input.save_directory=(out/(name+"-replay-save")).string();
            input.replay_directory=(out/(name+"-replays")).string();
            const auto save=fs::path(input.save_directory);
            cfg::HostStore::commit_file(save/"MIKO.CFG",cfg::save(cfg::Bytes(10),cfg::encode(menu::Options{}),true).file);
            std::uint32_t frame_at=0,rng_at=0;int hp_at=0;
            std::vector<std::uint32_t> reveal_on,titles_on;
            if(!boss_entry) {
                cfg::HostStore store(save);auto options=store.visual();
                options.practice_advanced=true;store.save_visual(options);
            }
            {
                FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&input);
                scene.enable_configuration();scene.enable_stage_eyecatch();setup(scene,0,0);
                if(boss_entry) {
                    row(scene,unsigned(practice::Row::category));scene.input(Input::right);
                    row(scene,unsigned(practice::Row::group));scene.input(Input::right);
                    if(enraged) {
                        scene.input(Input::right);scene.input(Input::right);
                        row(scene,unsigned(practice::Row::target));scene.input(Input::right);
                        require_view(practice::enraged_start(scene.practice_menu().target().target),"Enraged replay fixture selected the wrong target");
                    }
                }
                if(!boss_entry) {
                    row(scene,unsigned(practice::Row::advanced));scene.input(Input::confirm);
                    row(scene,unsigned(practice::AdvancedRow::misses));scene.input(Input::right);
                    scene.input(Input::cancel);
                }
                row(scene,unsigned(practice::Row::seed));
                for(char digit:std::to_string(0x4d41494fu))require_view(scene.practice_number_key(digit-'0'),"Practice replay seed input");
                scene.input(Input::confirm);start(scene);
                for(unsigned i=0;i<450 && scene.practice_building();++i)key(scene,0);
                require_view(scene.live_main() && !scene.practice_building(),"Practice replay recording entry failed");
                require_view(!scene.stage_eyecatch_active(),"Practice must skip the story eyecatch");
                if(!boss_entry) {
                    key(scene,0,35);scene.repaint();reveal_on=scene.frame().pixels;
                    write_bmp((out/"stage-reveal-on.bmp").string(),scene.frame());
                    key(scene,0,72);scene.repaint();titles_on=scene.frame().pixels;
                    write_bmp((out/"stage-title-on.bmp").string(),scene.frame());
                    key(scene,0);
                } else {
                    const auto entry_frame=scene.main_state().frames();
                    const auto entry_rng=scene.process_random_state();
                    const auto entry_ring=scene.main_state().random_ring_bytes();
                    const auto entry_cursor=scene.main_state().random_cursor();
                    const auto loads=scene.practice_asset_loads();
                    key(scene,0,20);key(scene,0x2000,6);key(scene,0,8);
                    require_view(scene.pause_active() && scene.pause_selected()==0,"Fixed-seed fixture did not pause on Resume");
                    key(scene,0x8000);
                    require_view(!scene.pause_active(),"Practice R did not restart directly from Resume");
                    for(unsigned i=0;i<450 && scene.practice_building();++i)key(scene,0);
                    require_view(scene.live_main() && !scene.practice_building() && scene.resident().random_seed_source==0x4d41494fu &&
                        scene.main_state().frames()==entry_frame && scene.process_random_state()==entry_rng &&
                        scene.main_state().random_ring_bytes()==entry_ring && scene.main_state().random_cursor()==entry_cursor &&
                        scene.practice_asset_loads()==loads,"Warm fixed-seed restart diverged from the cold boss entry");
                    key(scene,0,108);
                }
                frame_at=scene.main_state().frames();rng_at=scene.process_random_state();
                if(boss_entry)hp_at=scene.main_state().boss_snapshot().hp;
                key(scene,0x2000,6);key(scene,0,8);
                require_view(scene.pause_active() && scene.pause_replay_available(),"Practice cannot save from pause");
                key(scene,2,2);key(scene,0,6);key(scene,2,2);key(scene,0,6);
                key(scene,0x20,4);key(scene,0,12);
                require_view(scene.replay_slot_picker(),"Practice save picker did not open");
                scene.input(Input::confirm);
                require_view(scene.practice_setup(),"Practice save did not return to setup");
            }
            const auto tape=native_replay::load(native_replay::slot_path(input.replay_directory,0));
            require_view(tape.practice_entry && tape.seed==0x4d41494fu &&
                (tape.practice_entry->target.kind==practice::TargetKind::boss)==boss_entry,"Practice replay metadata missing");
            cfg::HostStore store(save);auto options=store.visual();options.show_stage_intro=false;
            options.practice_advanced=false;store.save_visual(options);
            FrontEnd viewer(background,numerals,labels,cursors,selection_background,portraits,&input);
            viewer.enable_configuration();viewer.enable_registration();viewer.enable_native_replay();viewer.enable_stage_eyecatch();
            while(viewer.menu_state().selection()!=unsigned(menu::MainChoice::replay))viewer.input(Input::down);
            viewer.input(Input::confirm);viewer.input(Input::confirm);
            require_view(viewer.watching_replay() && !viewer.stage_eyecatch_active(),"Practice replay must skip the disabled eyecatch");
            for(unsigned i=0;i<450 && viewer.practice_building();++i)key(viewer,0);
            require_view(viewer.watching_replay() && !viewer.practice_building(),"Practice replay reconstruction failed");
            if(!boss_entry)require_view(viewer.main_state().life().misses==1,
                "Hidden Advanced Settings overrode replayed Practice counters");
            for(std::size_t i=0;i+1<tape.steps.size();++i) {
                key(viewer,0);
                if(!boss_entry && (i+1==35 || i+1==107)) {
                    viewer.repaint();
                    if(i+1==35) {
                        require_view(viewer.frame().pixels!=reveal_on,"Stage Intro Off still draws the reveal mask");
                        write_bmp((out/"stage-reveal-off.bmp").string(),viewer.frame());
                    } else {
                        require_view(viewer.frame().pixels==titles_on,"Stage Intro changed the stage titles after the reveal");
                        write_bmp((out/"stage-title-off.bmp").string(),viewer.frame());
                    }
                }
            }
            require_view(viewer.watching_replay() && viewer.main_state().frames()+1==frame_at &&
                viewer.process_random_state()==rng_at && (!boss_entry || viewer.main_state().boss_snapshot().hp==hp_at),
                "Practice replay state diverged before the last step");
            if(!boss_entry) {viewer.repaint();write_bmp((out/"stage-intro-off.bmp").string(),viewer.frame());}
            key(viewer,0);
            require_view(!viewer.watching_replay() && viewer.replay_status()=="Playback complete", "Practice replay did not complete");
        }
        for(bool clear:{false,true}) {
            namespace cfg=th04::portable::configuration;
            const std::string label=clear ? "practice-clear" : "practice-terminal-game-over";
            auto input=assets;input.save_directory=(out/(label+"-save")).string();
            input.replay_directory=(out/(label+"-replays")).string();
            const auto save=fs::path(input.save_directory);
            menu::Options easy;easy.rank=0;
            cfg::HostStore::commit_file(save/"MIKO.CFG",cfg::save(cfg::Bytes(10),cfg::encode(easy),true).file);
            const auto expected=clear ? native_replay::Ending::clear : native_replay::Ending::game_over;
            std::uint32_t final_score=0;
            const auto story_score=[&] {
                std::ifstream file(save/"GENSOU.SCR",std::ios::binary);
                return file ? std::make_optional(Bytes(std::istreambuf_iterator<char>(file),{})) : std::nullopt;
            };
            std::optional<Bytes> initialized_score;
            {
                FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&input);
                scene.enable_configuration();setup(scene,0,0);
                initialized_score=story_score(); // OP may initialize its normal score file before entering Practice.
                if(clear) {
                    row(scene,unsigned(practice::Row::category));scene.input(Input::right);
                    row(scene,unsigned(practice::Row::group));scene.input(Input::right);
                    row(scene,unsigned(practice::Row::lives));scene.input(Input::right);
                }
                row(scene,unsigned(practice::Row::seed));
                for(char digit:std::to_string(0x4d41494fu))require_view(scene.practice_number_key(digit-'0'),"Terminal replay seed input");
                scene.input(Input::confirm);start(scene);
                for(unsigned i=0;i<450 && scene.practice_building();++i)key(scene,0);
                for(unsigned i=0;i<22000 && scene.live_main();++i) {
                    const bool pulse=i%20<10;
                    if(scene.main_state().game_over())key(scene,pulse ? 0x2000 : 0);
                    else if(scene.dialog_active())key(scene,pulse ? 0x20 : 0);
                    else if(clear) {
                        const auto advice=th04::portable::route_advice::observe(scene.main_state());
                        key(scene,advice.held);
                    } else key(scene,0);
                }
                require_view(scene.practice_result() && scene.replay_terminal_prompt() &&
                    bool(scene.main_state().game_over())!=clear,"Practice terminal reached the wrong result");
                final_score=scene.main_state().awarded_score_units();
                scene.repaint();write_bmp((out/(label+".bmp")).string(),scene.frame());
                scene.input(Input::confirm);require_view(scene.replay_slot_picker(),"Practice result did not open replay slots");
                scene.input(Input::confirm);
                require_view(scene.practice_result() && !scene.replay_terminal_prompt() && !scene.replay_slot_picker(),
                    "Practice result did not return after saving");
            }
            const auto tape=native_replay::load(native_replay::slot_path(input.replay_directory,0));
            require_view(tape.practice_entry && tape.ending==expected && tape.final_score==final_score && tape.stages.size()==1,
                "Practice terminal replay metadata differs");
            FrontEnd viewer(background,numerals,labels,cursors,selection_background,portraits,&input);
            viewer.enable_configuration();viewer.enable_registration();viewer.enable_native_replay();
            while(viewer.menu_state().selection()!=unsigned(menu::MainChoice::replay))viewer.input(Input::down);
            viewer.input(Input::confirm);viewer.input(Input::confirm);
            require_view(viewer.watching_replay(),"Practice terminal replay did not open");
            for(unsigned i=0;i<450 && viewer.practice_building();++i)key(viewer,0);
            require_view(!viewer.practice_building() && viewer.watching_replay(),"Practice terminal entry did not reconstruct");
            for(std::size_t i=0;i<tape.steps.size() && viewer.watching_replay();++i)key(viewer,0);
            require_view(!viewer.watching_replay() && viewer.replay_status()=="Playback complete",
                "Practice terminal replay did not reproduce the result");
            require_view(story_score()==initialized_score,"Practice terminal changed the Story score file");
            std::cout<<label<<": "<<tape.steps.size()<<" steps, score "<<final_score<<", playback passed\n";
        }
        require_view(read()==initial && !fs::exists(fs::path(assets.save_directory)/"replay") &&
            fs::exists(fs::path(assets.save_directory)/"MIKO.CFG"),"Practice changed Story files");
        require_view(enrage_checks==10,"Missing Enraged starts");
        std::cout<<"Practice: "<<checks<<" field starts, "<<boss_checks<<" boss targets, "<<enrage_checks
            <<" Enraged starts, restart, Continue, Game Over and save isolation passed\n";
        return;
    }
    if(!main_assets.replay_checks.empty()) {
        namespace fs=std::filesystem;
        const fs::path out(main_assets.replay_checks);
        require_view(!window && main_assets.muted && fs::create_directory(out),"replay checks require fresh muted outputs");
        auto assets=main_assets;assets.save_directory=(out/"save").string();assets.replay_directory.clear();
        const auto key=[](FrontEnd& scene,unsigned held,unsigned ticks=1,bool shift=false) {
            pc98_input::Sample sample;
            sample.keys[0]=(held&0x2000) ? 1 : 0;
            sample.keys[7]=std::uint8_t((held&1 ? 4 : 0)|(held&2 ? 0x20 : 0)|(held&4 ? 8 : 0)|(held&8 ? 0x10 : 0));
            sample.keys[5]=std::uint8_t((held&0x20 ? 2 : 0)|(held&0x800 ? 4 : 0));sample.shift=shift;
            const pc98_input::SampleSource source=[&](pc98_input::Operation){return sample;};
            for(unsigned i=0;i<ticks;++i)scene.advance_sampled(std::uint16_t(held),shift,source,false);
        };
        const auto browse=[](FrontEnd& scene) {
            for(unsigned i=0;i<8 && scene.menu_state().selection()!=unsigned(menu::MainChoice::replay);++i)scene.input(menu::Input::down);
            scene.input(menu::Input::confirm);
            require_view(scene.menu_state().screen()==menu::Screen::replay,"Replay list did not open");
        };
        { // Record and close the first frontend before opening the file again.
            namespace cfg=th04::portable::configuration;
            const auto dir=fs::path(assets.save_directory);
            cfg::HostStore::commit_file(dir/"MIKO.CFG",cfg::save(cfg::Bytes(10),cfg::encode(menu::Options{}),true).file);
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&assets);
            scene.enable_configuration();
            require_view(scene.menu_state().visual().enhanced_input,"New profiles must default to Enhanced input");
            scene.enable_registration();scene.enable_native_replay();
            for(unsigned i=0;i<3;++i)scene.input(menu::Input::confirm);
            std::int64_t now=0;
            constexpr auto period=host_window::period_ns;
            host_window::Keyboard keyboard(0,host_window::Keyboard::available_cpu);
            for(unsigned i=0;i<73;++i) {
                const auto logic=scene.sample_recording_tick(true);
                const unsigned pace=i==12 ? 2 : 1;
                // One planned double interval, one real overrun, and an
                // offsetting long/short catch-up pair. Only the overrun counts.
                now+=pace*period+(i==25 ? period : i==40 ? period/2 : i==41 ? -period/2 : 0);
                if(i>=16 && i<=18) {
                    using K=host_window::HostKey;
                    const auto x=scene.main_state().player().position().current.x;
                    if(i==16 || i==17) {
                        // A between-poll tap, then a tap spanning the tail reset.
                        const auto up=i==16 ? now-3'000'000 : now+500'000;
                        keyboard.key(K::left,true,up-4'000'000,scene.enhanced_keyboard_active());
                        if(i==16)keyboard.key(K::left,false,up,true);
                    } else keyboard.key(K::left,false,now-period+500'000,true);
                    const auto in=host_window::input(keyboard.keys(),true);
                    scene.advance_window(in.held,in.shift,keyboard.elapsed_source([&]{return now;}),{},false,keyboard,true);
                    require_view(scene.main_state().player().position().current.x==x-(i==18 ? 0 : 64),
                        "Enhanced short tap did not move the player exactly once");
                } else key(scene,i<20 ? 0 : i<43 ? 8 : 0x20,1,i>=20 && i<43);
                scene.record_host_logic(logic,now,pace);
            }
            for(unsigned i=0;i<14;++i) {
                const auto logic=scene.sample_recording_tick(true);
                now+=(scene.pause_active() ? 20 : 1)*period;
                key(scene,i<6 ? 0x2000 : 0);
                scene.record_host_logic(logic,now,1);
            }
            require_view(scene.pause_active(),"Replay check did not reach pause");
            key(scene,2,2);key(scene,0,6);key(scene,2,2);key(scene,0,6);
            require_view(scene.pause_selected()==2,"Save and Exit was not selectable");
            scene.repaint();write_bmp((out/"pause-save.bmp").string(),scene.frame());
            key(scene,0x20,4);key(scene,0,12);
            require_view(scene.replay_slot_picker(),"Pause did not open replay slots");
            scene.input(menu::Input::right);scene.input(menu::Input::down);
            scene.repaint();write_bmp((out/"save-slot.bmp").string(),scene.frame());
            scene.input(menu::Input::confirm);key(scene,0,12);
            require_view(!scene.live_main(),"Save and Exit did not return to title");
        }
        const auto files=native_replay::list(fs::path(assets.save_directory)/"replay");
        require_view(files.size()==1 && files.front().filename()=="slot-11.rep","pause save did not use the chosen slot");
        const auto tape=native_replay::load(files.front());
        require_view(tape.steps.size()>=70 && tape.steps.size()<=74,"unexpected replay cut point");
        require_view(tape.steps[16].held==0 && !tape.steps[16].polls.empty() &&
            tape.steps[16].polls.front().value.actions==player::left,
            "Replay did not record the gameplay input from the released key");
        require_view(tape.logic_timing && tape.logic_timing->scheduled_ns==tape.steps.size()*host_window::period_ns &&
            tape.logic_timing->elapsed_ns==tape.logic_timing->scheduled_ns+host_window::period_ns &&
            tape.logic_timing->slowdown_tenths()==14,"Replay logic timing counted intentional delay, catch-up, or pause");
        const auto score=fs::path(assets.save_directory)/"GENSOU.SCR";
        const auto read_score=[&]{std::ifstream in(score,std::ios::binary);return Bytes(std::istreambuf_iterator<char>(in),{});};
        th04::portable::configuration::HostStore playback_settings(assets.save_directory);
        auto playback_visual=playback_settings.visual();
        playback_visual.enhanced_input=false;
        playback_settings.save_visual(playback_visual);
        FrontEnd viewer(background,numerals,labels,cursors,selection_background,portraits,&assets);
        viewer.enable_configuration();
        require_view(!viewer.menu_state().visual().enhanced_input,"File-only Original input override was ignored");
        viewer.enable_registration();viewer.enable_native_replay();
        const auto before=read_score();
        std::uint64_t replay_pcm=0;
        viewer.set_sound_scene_observer({},[&](auto program,auto,const auto& samples) {
            if(program==application::Program::main)replay_pcm+=samples.size();
        });
        browse(viewer);viewer.repaint();write_bmp((out/"replay-menu.bmp").string(),viewer.frame());
        viewer.input(menu::Input::confirm);
        require_view(viewer.watching_replay(),"saved replay did not open");
        for(std::size_t i=0;i<tape.steps.size();++i) {
            require_view(viewer.watching_replay(),"replay exited before recorded end");
            const bool check_tap=i>=16 && i<=18;
            const auto x=check_tap ? viewer.main_state().player().position().current.x : 0;
            key(viewer,0);
            if(check_tap)require_view(viewer.main_state().player().position().current.x==x-(i==18 ? 0 : 64),
                "Original input mode did not replay Enhanced movement");
        }
        require_view(!viewer.watching_replay() && viewer.replay_status()=="Playback complete" &&
            viewer.menu_state().screen()==menu::Screen::replay && before==read_score(),
            "playback changed the score file or failed to return to the list");
        const auto normal_pcm=replay_pcm;
        key(viewer,0);
        viewer.input(menu::Input::confirm);
        require_view(viewer.watching_replay(),"replay could not be reopened");
        key(viewer,0); // Release the Z press that entered playback.
        const auto fast_begin=replay_pcm;
        const auto frame_before=viewer.main_state().frames();
        key(viewer,0x20,8);
        const auto audio_for_eight=8*std::uint64_t(frame_period.count())*48000/1000000000u;
        require_view(normal_pcm>audio_for_eight && viewer.main_state().frames()==frame_before+32 &&
            replay_pcm-fast_begin>=audio_for_eight-1 && replay_pcm-fast_begin<=audio_for_eight+1,
            "Fast-forward did not advance four gameplay steps per one audio interval");
        const auto audio_after_fast=replay_pcm;
        key(viewer,0,8);
        require_view(viewer.main_state().frames()==frame_before+40 &&
            replay_pcm-audio_after_fast>=audio_for_eight-1 && replay_pcm-audio_after_fast<=audio_for_eight+1,
            "Releasing fast-forward changed the normal audio cadence");
        std::cout<<"Replay audio: normal 1x, gameplay 4x while holding Z\n";
        const auto paused_frame=viewer.main_state().frames();
        const auto paused_rng=viewer.process_random_state();const auto paused_audio=replay_pcm;
        viewer.input(menu::Input::cancel);
        write_bmp((out/"replay-paused.bmp").string(),viewer.frame());
        key(viewer,0x20,120);
        require_view(viewer.watching_replay() && viewer.main_state().frames()==paused_frame &&
            viewer.process_random_state()==paused_rng && replay_pcm==paused_audio,"Replay pause advanced recorded state or audio");
        viewer.input(menu::Input::cancel);
        key(viewer,0x20);
        require_view(viewer.watching_replay() && viewer.main_state().frames()==paused_frame+1,
            "Resuming with the confirm key held triggered fast-forward");
        viewer.input(menu::Input::replay_quick_exit);
        require_view(viewer.watching_replay(),"Q must not exit an unpaused replay");
        viewer.input(menu::Input::cancel);
        viewer.input(menu::Input::replay_quick_exit);
        require_view(!viewer.watching_replay() && viewer.replay_status()=="Playback stopped" && before==read_score(),
            "Paused Q exit did not leave playback isolated");
        viewer.input(menu::Input::cancel);
        for(unsigned i=0;i<8 && viewer.menu_state().selection()!=unsigned(menu::MainChoice::game);++i)viewer.input(menu::Input::down);
        for(unsigned i=0;i<3;++i)viewer.input(menu::Input::confirm);
        key(viewer,0,12);key(viewer,0xa000);key(viewer,0,18);
        key(viewer,0x2000,6);key(viewer,0,8);key(viewer,1,2);key(viewer,0,6);
        require_view(viewer.pause_selected()==3,"Exit Without Saving was not selectable");
        key(viewer,0x20,4);key(viewer,0,12);
        require_view(!viewer.live_main() && native_replay::list(fs::path(assets.save_directory)/"replay")==files,
            "Restart or Exit Without Saving wrote a replay");
        {
            auto continued=assets;continued.save_directory=(out/"continued-save").string();
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&continued);
            scene.enable_registration();scene.enable_native_replay();
            for(unsigned i=0;i<3;++i)scene.input(menu::Input::confirm);
            bool accepted=false;
            for(unsigned i=0;i<18000 && scene.live_main();++i) {
                if(!scene.main_state().game_over() && scene.main_state().scoreboard().digits[0]) {accepted=true;break;}
                key(scene,(scene.main_state().game_over() || scene.dialog_active()) && i%20>=10 ? 0 : 0x20);
            }
            require_view(accepted,"Continue fixture did not accept a credit");
            key(scene,0,6);key(scene,0x2000,6);key(scene,0,8);
            require_view(scene.pause_active() && !scene.pause_replay_available(),"Continued run could still save in pause");
            scene.repaint();write_bmp((out/"continue-no-save.bmp").string(),scene.frame());
            key(scene,0x20,4);key(scene,0,8);
            for(unsigned i=0;i<22000 && scene.live_main();++i) {
                require_view(!scene.replay_terminal_prompt(),"Continued run offered a terminal replay save");
                const bool pulse=i%20<10;
                key(scene,scene.main_state().game_over() ? (pulse ? 0x2000 : 0) : scene.dialog_active() && !pulse ? 0 : 0x20);
            }
            require_view(!scene.live_main() && !scene.replay_terminal_prompt() &&
                native_replay::list(fs::path(continued.save_directory)/"replay").empty(),"Continued run did not reach its unsavable terminal");
            std::cout<<"Continue: pause save and terminal save both disabled\n";
        }
        {
            // Both routes use real assets and input only: one short Game Over
            // and one multi-stage run which declines every Continue.
            for(bool multi_stage:{false,true}) {
            const std::string prefix=multi_stage ? "multi-stage" : "terminal";
            auto terminal_assets=assets;terminal_assets.save_directory=(out/(prefix+"-save")).string();
            if(multi_stage) {
                namespace cfg=th04::portable::configuration;
                fs::create_directories(terminal_assets.save_directory);
                menu::Options options;options.rank=0;options.lives=6;
                const auto bytes=cfg::save(cfg::Bytes(10),cfg::encode(options),true).file;
                std::ofstream file(fs::path(terminal_assets.save_directory)/"MIKO.CFG",std::ios::binary);
                file.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
                require_view(bool(file),"Cannot prepare clear fixture configuration");
            }
            FrontEnd player(background,numerals,labels,cursors,selection_background,portraits,&terminal_assets);
            if(multi_stage)player.enable_configuration();
            player.enable_registration();player.enable_native_replay();
            for(unsigned i=0;i<3;++i)player.input(menu::Input::confirm);
            for(unsigned i=0;i<(multi_stage ? 140000u : 18000u) && player.live_main() && !player.replay_terminal_prompt();++i) {
                const bool pulse=i%20<10;
                if(player.main_state().game_over())key(player,pulse ? 0x2000 : 0);
                else if(player.dialog_active())key(player,pulse ? 0x20 : 0);
                else if(multi_stage) {
                    const auto a=th04::portable::route_advice::observe(player.main_state());
                    key(player,a.held,1,a.shift);
                } else key(player,0x20);
            }
            if(player.live_main())std::cout<<"Terminal fixture stage="<<player.resource_stage()<<" frame="<<player.main_state().frames()
                <<" dialog="<<player.dialog_active()<<" game_over="<<bool(player.main_state().game_over())<<'\n';
            require_view(player.replay_terminal_prompt(),"Real credit did not reach terminal save");
            player.repaint();write_bmp((out/(prefix+"-save.bmp")).string(),player.frame());
            player.input(menu::Input::confirm);
            require_view(player.replay_slot_picker(),"Terminal save did not open slots");
            player.input(menu::Input::left);player.input(menu::Input::up);
            const auto directory=fs::path(terminal_assets.save_directory)/"replay";
            if(!multi_stage) {
                const auto existing=native_replay::save_slot(directory,89,tape);
                player.input(menu::Input::confirm);
                require_view(player.replay_slot_picker() && native_replay::load(existing).ending==native_replay::Ending::pause,
                    "First confirm replaced the occupied slot");
                player.repaint();write_bmp((out/"overwrite-confirm.bmp").string(),player.frame());
                player.input(menu::Input::cancel);
                require_view(player.replay_slot_picker() && native_replay::load(existing).ending==native_replay::Ending::pause,
                    "Cancel changed the occupied slot");
                player.input(menu::Input::confirm);
            }
            player.input(menu::Input::confirm);
            const auto saved=native_replay::list(directory);
            require_view(saved.size()==1 && saved.front().filename()=="slot-89.rep","Terminal save did not publish the selected slot");
            const auto run=native_replay::load(saved.front());
            require_view(run.ending==native_replay::Ending::game_over &&
                run.stages.size()>=(multi_stage ? 3u : 1u),"Unexpected terminal result or missing stages");
            require_view(std::all_of(run.steps.begin(),run.steps.end(),[](const auto& step){return step.pacing>=1 && step.pacing<=3;}),
                "Saved replay missed pacing data");
            const auto slowed=std::count_if(run.steps.begin(),run.steps.end(),[](const auto& step){return step.pacing>1;});
            std::cout<<prefix<<" embedded slowdown steps="<<slowed<<'\n';
            FrontEnd review(background,numerals,labels,cursors,selection_background,portraits,&terminal_assets);
            review.enable_registration();review.enable_native_replay();
            browse(review);review.repaint();write_bmp((out/(prefix+"-list.bmp")).string(),review.frame());
            const auto play=[&] {
                review.input(menu::Input::confirm);
                require_view(review.watching_replay(),"Terminal replay did not open");
                key(review,0);
                std::size_t advances=1;
                for(;advances<=run.steps.size() && review.watching_replay();++advances)key(review,0x20);
                require_view(!review.watching_replay() && review.replay_status()=="Playback complete","Accelerated terminal replay did not match");
                key(review,0);
                return advances;
            };
            if(multi_stage) {
                // This tape was recorded without the host eyecatch. Turn it on
                // for playback, including each in-run stage transition.
                review.enable_stage_eyecatch();review.input(menu::Input::confirm);
                unsigned intros=0;
                for(const auto& step:run.steps) {
                    if(review.stage_eyecatch_active()) {
                        const auto frame=review.main_state().frames();
                        const auto rng=review.process_random_state();
                        key(review,0,146);
                        require_view(!review.stage_eyecatch_active() && review.main_state().frames()==frame &&
                            review.process_random_state()==rng,"Stage eyecatch advanced replay simulation");
                        ++intros;
                    }
                    require_view(review.watching_replay() && review.slowdown()==step.pacing,
                        "Normal-speed replay did not use the recorded cadence");
                    key(review,0);
                }
                require_view(intros==run.stages.size() && !review.watching_replay() && review.replay_status()=="Playback complete",
                    "Normal-speed multi-stage replay with eyecatches did not match");
                std::cout<<"Eyecatch: "<<intros<<" visual intervals; replay cadence and result unchanged\n";
                review.enable_stage_eyecatch(false);
                key(review,0);
            }
            const auto whole=play();
            require_view(whole<=run.steps.size()/4+2,"Z did not accelerate whole run");
            review.input(menu::Input::right);
            if(multi_stage)review.input(menu::Input::right); // Stage 2 must re-simulate the prefix.
            review.repaint();write_bmp((out/(prefix+"-segment.bmp")).string(),review.frame());
            const auto segment=play();
            if(multi_stage)require_view(segment<whole && slowed>0,"Stage playback boundary or recorded slowdown missing");
            std::cout<<prefix<<" replay: "<<run.steps.size()<<" steps / "<<run.stages.size()
                <<" stage(s); accelerated advances whole="<<whole<<" segment="<<segment<<'\n';
            }
        }
        if(!main_assets.replay_directory.empty() || !main_assets.save_directory.empty()) {
            // Copy the supplied library into a separate save/rep layout. Never
            // open user configuration for writing during the playback fixture.
            auto legacy=assets;legacy.save_directory=(out/"imported-save").string();
            const auto target=out/"imported-rep";
            legacy.replay_directory=target.string();
            fs::create_directories(target);
            const auto files=native_replay::list(main_assets.replay_directory.empty() ?
                main_assets.save_directory : main_assets.replay_directory);
            require_view(!files.empty(),"No imported replay fixtures supplied");
            for(const auto& file:files) fs::copy_file(file,target/file.filename());
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&legacy);
            scene.enable_registration();scene.enable_native_replay();browse(scene);
            for(std::size_t i=0;i<files.size();++i) {
                scene.input(menu::Input::confirm);
                require_view(scene.watching_replay(),"Legacy replay did not open");
                key(scene,0);
                for(unsigned steps=0;steps<500000 && scene.watching_replay();++steps)key(scene,0x20);
                require_view(scene.replay_status()=="Playback complete","Legacy replay failed to complete");
                key(scene,0);scene.input(menu::Input::down);
            }
            std::cout<<"Legacy replay files played: "<<files.size()<<'\n';
        }
        std::cout<<"Native Replay: "<<tape.steps.size()<<" steps, save/list/playback passed\n";
        return;
    }
    if(!main_assets.pause_checks.empty()) {
        namespace fs=std::filesystem;const fs::path directory(main_assets.pause_checks);
        require_view(!window && !fs::exists(directory),"pause checks require fresh headless outputs");fs::create_directories(directory);
        for(unsigned character=0;character<2;++character)for(unsigned mode=0;mode<8;++mode) {
            const auto name=std::to_string(character)+"-"+std::to_string(mode);
            MainAssets assets=main_assets;assets.save_directory=(directory/name).string();
            fs::create_directories(assets.save_directory);
            const auto cfg=th04::portable::configuration::save(th04::portable::configuration::Bytes(10),th04::portable::configuration::encode(menu::Options{}),true).file;
            {std::ofstream out(fs::path(assets.save_directory)/"MIKO.CFG",std::ios::binary);out.write(reinterpret_cast<const char*>(cfg.data()),std::streamsize(cfg.size()));require_view(bool(out),"pause fixture CFG write failed");}
            // Capture both language paths through the installed pause renderer.
            if(mode==4 && character==1) {
                th04::portable::configuration::HostStore config(assets.save_directory);
                config.save_language(menu::Language::english);
            }
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&assets);
            scene.enable_registration();scene.enable_configuration();scene.input(menu::Input::confirm);
            if(character)scene.input(menu::Input::right);scene.input(menu::Input::confirm);scene.input(menu::Input::confirm);
            for(unsigned frame=0;frame<80;++frame)scene.advance(0,false,false);
            const auto before=scene.main_state().frames(),generation=scene.generation();
            const auto score=scene.main_state().awarded_score_units(),random=scene.process_random_state();
            const auto ring=scene.main_state().random_ring_bytes();
            if(mode>=4) {
                scene.enable_patched_pause();
                if(mode==4) {
                    scene.advance(0x2000,false,false);
                    scene.repaint();write_bmp((directory/(name+"-frozen.bmp")).string(),scene.frame());
                    for(unsigned i=0;i<8;++i)scene.advance(0,false,false);
                    require_view(scene.pause_active(),"patched pause did not open");
                    scene.repaint();write_bmp((directory/(name+"-menu.bmp")).string(),scene.frame());
                    for(unsigned i=0;i<3;++i)scene.advance(2,false,false);
                    for(unsigned i=0;i<3;++i)scene.advance(0,false,false);
                    require_view(scene.pause_selected()==1,"Restart is not the second row");
                    for(unsigned i=0;i<4;++i)scene.advance(0x20,false,false);
                    for(unsigned i=0;i<4 && scene.pause_active();++i)scene.advance(0,false,false);
                } else if(mode==5) {
                    scene.advance(0x2000|pause::restart_chord,false,false);
                } else {
                    host_window::Keyboard keyboard(0,host_window::Keyboard::available_cpu);
                    std::int64_t now=0;
                    using K=host_window::HostKey;
                    const auto advance=[&](unsigned count) {
                        for(unsigned i=0;i<count;++i) {
                            now+=host_window::period_ns;
                            const auto in=host_window::input(keyboard.keys(),true);
                            const auto source=keyboard.elapsed_source([&]{return now;});
                            scene.advance_sampled(in.held,in.shift,source,false);
                        }
                    };
                    if(mode==6) {
                        keyboard.key(K::escape,true,now);advance(6);
                        keyboard.key(K::escape,false,now);advance(6);
                        require_view(scene.pause_active(),"physical Esc did not enter pause");
                        require_view(scene.pause_selected()==0,"fixture should start on Resume");
                        keyboard.key(K::restart,true,now);advance(1);
                        require_view(!scene.pause_active() && scene.generation()==generation+1 && scene.main_state().frames()==0,
                            "pause R did not immediately restart without changing selection");
                        keyboard.key(K::restart,false,now);
                    } else {
                        keyboard.key(K::restart,true,now);advance(4);
                        require_view(!scene.pause_active() && scene.generation()==generation,"R alone restarted a running credit");
                        keyboard.key(K::escape,true,now);advance(1);
                        require_view(scene.main_state().frames()==0 && scene.generation()==generation+1,"sampled chord did not restart");
                        advance(12);
                        require_view(!scene.pause_active() && scene.generation()==generation+1,"held sampled chord reopened pause or repeated restart");
                        keyboard.key(K::escape,false,now);keyboard.key(K::restart,false,now);advance(6);
                    }
                }
                require_view(scene.live_main() && !scene.pause_active() && scene.generation()==generation+1 &&
                    (mode==7 || scene.main_state().frames()==0) && scene.resident().stage==0 && unsigned(scene.resident().playchar)==character &&
                    scene.main_state().score().remaining_lives==3 && scene.main_state().score().remaining_bombs==2,
                    "restart failed to recreate the original credit");
                if(mode==5) {
                    for(unsigned i=0;i<5;++i)scene.advance(0x2000|pause::restart_chord,false,false);
                    scene.advance(0,false,false);
                    require_view(!scene.pause_active() && scene.generation()==generation+1,
                        "held restart chord repeated or reopened pause");
                }
                std::cout<<"PAUSE restart fixture="<<name<<" frame=0\n";
                continue;
            }
            require_view(!scene.input(menu::Input::cancel),"Esc closed MAIN");
            scene.advance(0x2000,false,false);
            for(unsigned tick=0;tick<8;++tick)scene.advance(0x2000,false,false);
            require_view(scene.pause_active() && scene.main_state().frames()==before,"held Esc advanced actors");
            for(unsigned tick=0;tick<8;++tick)scene.advance(0,false,false);
            require_view(scene.pause_active() && scene.main_state().frames()==before && scene.main_state().awarded_score_units()==score && scene.process_random_state()==random && scene.main_state().random_ring_bytes()==ring,"pause changed actor/score/RNG state");
            scene.repaint();write_bmp((directory/(name+"-menu.bmp")).string(),scene.frame());
            const auto raw=scene.pause_text().bytes();std::ofstream tram(directory/(name+"-tram.bin"),std::ios::binary);tram.write(reinterpret_cast<const char*>(raw.data()),std::streamsize(raw.size()));tram.close();
            if(mode==2) {
                for(unsigned tick=0;tick<3;++tick)scene.advance(2,false,false);
                for(unsigned tick=0;tick<3;++tick)scene.advance(0,false,false);
                require_view(scene.pause_selected()==1,"pause selection did not toggle once");
                scene.repaint();write_bmp((directory/(name+"-quit-selected.bmp")).string(),scene.frame());
            }
            const std::uint16_t confirm=mode==0 ? 0x2000 : mode==3 ? 0x4000 : 0x20;
            for(unsigned tick=0;tick<4 && scene.pause_active();++tick)scene.advance(confirm,false,false);
            if(mode!=3) {
                require_view(scene.pause_active(),"pause skipped final release");
                for(unsigned tick=0;tick<4 && scene.pause_active();++tick)scene.advance(0,false,false);
            }
            require_view(!scene.pause_active(),"pause did not return");
            const bool quit=mode>=2;
            if(quit) {
                require_view(scene.program()==application::Program::op && scene.generation()==generation+1 && !scene.main_resources_alive(),"pause Quit did not replace MAIN with fresh OP");
                scene.input(menu::Input::confirm);scene.input(menu::Input::confirm);scene.input(menu::Input::confirm);
                require_view(scene.live_main() && scene.generation()==generation+2,"pause Quit did not permit second MAIN");
                scene.advance(0,false,false);require_view(!scene.pause_active(),"second MAIN retained pause state");
            } else {
                require_view(scene.live_main() && scene.generation()==generation && scene.main_state().frames()==before+1,"pause resumed frame more than once");
            }
            std::cout<<"PAUSE fixture="<<name<<" quit="<<quit<<" frozen_frame="<<before<<" generation="<<scene.generation()<<" actor_rng_frozen=1 muted=1"<<std::endl;
        }
        return;
    }
    if(!gameover_checks.empty()) {
        require_view(!window,"Game Over controls require a headless run");
        run_gameover_checks(background,numerals,labels,cursors,selection_background,portraits,main_assets,gameover_checks);
        return;
    }
    if(!registration_checks.empty() && ending_screenshots.empty()) {
        namespace fs=std::filesystem;
        const fs::path directory(registration_checks);
        require_view(!fs::exists(directory),"registration checks need a fresh output directory");
        fs::create_directories(directory);
        for(unsigned character=0;character<2;++character)for(unsigned rank=0;rank<5;++rank)
            for(unsigned mode=0;mode<3;++mode) {
                const auto name=std::to_string(character)+"-"+std::to_string(rank)+"-"+std::to_string(mode);
                MainAssets assets=main_assets;assets.save_directory=(directory/name).string();
                FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&assets);
                scene.enable_registration();scene.seed_registration_fixture(character,rank,mode);
                const auto generation=scene.generation();
                for(unsigned tick=0;tick<35;++tick)scene.advance(0,false,false);
                scene.repaint();write_bmp((directory/(name+"-table.bmp")).string(),scene.frame());
                const auto press=[&](std::uint16_t held) {
                    scene.advance(0,false,false);scene.advance(0,false,false);scene.advance(held,false,false);
                };
                if(scene.registration_scene()->status()==registration::Status::editing) {
                    for(unsigned i=0;i<(mode==1 ? 8u : 1u);++i)press(shot::input_shot);
                    scene.repaint();write_bmp((directory/(name+"-name.bmp")).string(),scene.frame());
                    press(mode==1 ? shot::input_shot : 0x2000);
                } else {
                    require_view(scene.registration_scene()->status()==registration::Status::release,
                                 "non-entry scene did not wait for acknowledgement");
                    press(0x1000);
                }
                require_view(scene.registration_scene()->status()==registration::Status::fade_out,
                             "fixture did not save and start final blackout");
                for(unsigned i=0;i<17;++i)scene.advance(0,false,false);
                require_view(scene.program()==application::Program::maine,"fresh OP entered before blackout");
                scene.advance(0,false,false);
                require_view(scene.program()==application::Program::op && scene.generation()==generation+1 &&
                    scene.process_random_state()==1 && !scene.registration_scene() && !scene.main_resources_alive(),
                    "registration did not release owners and enter fresh OP");
                write_bmp((directory/(name+"-op.bmp")).string(),scene.frame());
                score_file::HostStore restart(directory/name);score_file::Section section{};
                th04::portable::rng::Lcg32 random;
                require_view(!score_file::load_for(section,restart.file(),std::uint8_t(character),std::uint8_t(rank),
                    [&] {return random.next15();}),"host score failed checksum on independent reopen");
                if(mode!=2 || rank==4)require_view(section[score_file::names_offset]==0xaa,
                    "partial/full name missing after host reopen");
                // Start a second run through the actual menu/selection path.
                scene.input(menu::Input::confirm);scene.input(menu::Input::confirm);scene.input(menu::Input::confirm);
                require_view(scene.live_main() && scene.main_resources_alive() &&
                    scene.generation()==generation+2 && scene.resource_stage()==0,
                    "fresh OP could not start a new MAIN with fresh resources");
                std::cout<<"REGISTRATION fixture="<<name<<" generation="<<generation
                    <<" save_bytes="<<restart.file().bytes().size()<<" fresh_op=1 second_main=1 muted=1\n";
            }
    }
    const auto continue_ending=[&](FrontEnd& scene,const std::string& prefix) {
        const auto stats=scene.main_state().run_statistics();
        const auto generation=scene.generation();
        const auto process=scene.process_random_state();
        const bool bad=scene.main_state().bad_ending_requested();
        const auto script=cutscene::script_name(unsigned(scene.resident().playchar),unsigned(scene.resident().shot_type),bad);
        std::ifstream positions(ending_screenshots+"/"+script+"-checkpoints.txt");
        require_view(bool(positions),"Ending route checkpoints missing");
        std::vector<unsigned> captures;unsigned index;
        while(positions>>index)captures.push_back(index);
        require_view(captures.size()==12,"Ending route requires twelve independent page checkpoints");
        std::ofstream states(ending_screenshots+"/"+prefix+"states.txt");
        require_view(bool(states),"Ending route state output cannot open");
        const auto write_bytes=[&](const std::string& suffix,const cutscene::Bytes& bytes) {
            std::ofstream output(ending_screenshots+"/"+prefix+suffix,std::ios::binary);
            require_view(bool(output),"Ending route byte output cannot open");
            output.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
            require_view(bool(output),"Ending route byte output failed");
        };
        unsigned captured=0;
        scene.set_ending_observer([&](const cutscene::Event&) {
            const auto& current=*scene.ending()->scene();
            const auto event=unsigned(current.event_count()-1);
            if(std::find(captures.begin(),captures.end(),event)==captures.end())return;
            const auto stem=std::to_string(event);
            write_bytes(stem+"-0.bin",current.page(0));write_bytes(stem+"-1.bin",current.page(1));
            write_bytes(stem+".pal",cutscene::Bytes(current.palette().begin(),current.palette().end()));
            states<<event<<' '<<current.shown_page()<<' '<<current.access_page()<<' '<<current.scroll()<<' '<<current.script().tone()<<'\n';
            scene.repaint();const auto once=scene.frame().pixels;scene.repaint();
            require_view(scene.frame().pixels==once && current.event_count()==event+1,
                "Ending repaint advanced script or graphics state");
            write_bmp(ending_screenshots+"/"+prefix+stem+".bmp",scene.frame());
            ++captured;
        });
        scene.enable_ending();scene.advance(0,false,false);
        require_view(scene.ending() && scene.program()==application::Program::main &&
            scene.generation()==generation && scene.process_random_state()==process,"Ending replaced MAIN before fade");
        unsigned fade_admissions=0;
        while(scene.ending()->phase()==maine::Phase::main_fade && ++fade_admissions<1000) {
            // Stress cancellation early, then release before the final fade
            // group so the independent ordinary Ending gallery receives no
            // Escape on the same-admission MAINE handoff.
            scene.advance(scene.ending()->fade_ticks()<240 ? 0x2000 : 0,false,false);
            if(scene.ending()->phase()==maine::Phase::main_fade)require_view(scene.main_resources_alive() && scene.generation()==generation &&
                scene.process_random_state()==process,"MAIN fade freed resources or advanced RNG early");
        }
        require_view(scene.ending()->fade_ticks()==273,"MAIN fade omitted original counted waits");
        const auto& published=scene.resident().statistics;
        require_view(!scene.main_resources_alive() && scene.program()==application::Program::maine &&
            scene.generation()==generation+1 && scene.process_random_state()==1 &&
            published.score_digits==stats.score_digits && scene.resident().score_digits==stats.score_digits &&
            published.std_frames==stats.std_frames && published.items_spawned==stats.items_spawned &&
            published.items_collected==stats.items_collected && published.point_items_collected==stats.point_items_collected &&
            published.max_valued_point_items_collected==stats.max_valued_point_items_collected &&
            published.enemies_gone==stats.enemies_gone && published.enemies_killed==stats.enemies_killed &&
            published.slow_frames==stats.slow_frames && published.frames==stats.frames,"MAIN-to-MAINE publication/lifetime differs");
        unsigned ticks=0;
        while(scene.ending()->phase()!=maine::Phase::staff_roll_pending && ++ticks<100000) {
            const auto status=scene.ending()->scene()->script().status();
            scene.advance(status==cutscene::Status::press ? 0x1000 : 0,false,false);
        }
        require_view(scene.ending()->phase()==maine::Phase::staff_roll_pending && captured==captures.size(),
            "ordinary Ending did not reach all page checkpoints and Staff Roll");
        scene.set_ending_observer({});
        for(unsigned i=0;i<5;++i)scene.advance(0x2010,false,false);
        require_view(scene.generation()==generation+1 && scene.process_random_state()==1,
            "completed Ending repeated process replacement or random draws");
        std::cout<<"MAINE Ending route="<<prefix<<" script="<<script<<" ticks="<<ticks<<" fade="<<scene.ending()->fade_ticks()
            <<" captures="<<captured<<" generation="<<scene.generation()<<" std="<<stats.std_frames<<" spawned="<<stats.items_spawned
            <<" collected="<<stats.items_collected<<" point="<<stats.point_items_collected<<" max_point="<<stats.max_valued_point_items_collected
            <<" gone="<<stats.enemies_gone<<" killed="<<stats.enemies_killed<<" slow="<<stats.slow_frames<<" total="<<stats.frames<<" digits=";
        for(auto digit:stats.score_digits)std::cout<<unsigned(digit)<<',';
        std::cout<<" progression=staff_roll_pending\n";
        scene.enable_staff_roll();
        unsigned staff_ticks=0;
        while(scene.ending()->phase()!=maine::Phase::verdict_pending && ++staff_ticks<10000)
            scene.advance(0x2000,false,false);
        require_view(scene.ending()->phase()==maine::Phase::verdict_pending &&
            !scene.ending()->scene() && scene.generation()==generation+1 && scene.process_random_state()==1,
            "Staff Roll failed to reach verdict or retained the Ending owner");
        const auto& staff=*scene.ending()->staff_scene();
        require_view(!staff.background_alive() && !staff.live_slots() && staff.tone()==0,
            "Staff Roll retained background/sprite slots or incomplete fade");
        write_bytes("staff-final-0.bin",staff.page(0));write_bytes("staff-final-1.bin",staff.page(1));
        write_bytes("staff-final.pal",Bytes(staff.palette().begin(),staff.palette().end()));
        scene.repaint();const auto completed=scene.frame().pixels;
        for(unsigned i=0;i<5;++i)scene.advance(0x2010,false,false);
        scene.repaint();require_view(scene.frame().pixels==completed && scene.generation()==generation+1,
            "verdict frontier advanced the completed Staff Roll or replaced MAINE");
        std::cout<<"MAINE Staff Roll route="<<prefix<<" ticks="<<staff_ticks<<" events="<<staff.event_count()
            <<" generation="<<scene.generation()<<" progression=verdict_pending\n";

        const auto before_verdict=scene.resident();
        std::ofstream verdict_input(ending_screenshots+"/"+prefix+"verdict-input.txt");
        require_view(bool(verdict_input),"verdict route input output missing");
        const auto& vs=before_verdict.statistics;
        verdict_input<<unsigned(before_verdict.config.rank)<<' '<<unsigned(before_verdict.stage)<<' '
            <<unsigned(before_verdict.end_sequence)<<' '<<unsigned(before_verdict.credit_lives)<<' '
            <<unsigned(before_verdict.credit_bombs)<<' '<<before_verdict.config.turbo<<' '
            <<before_verdict.graze<<' '<<before_verdict.random_seed_source<<' '<<vs.std_frames<<' '
            <<vs.items_spawned<<' '<<vs.items_collected<<' '<<vs.point_items_collected<<' '
            <<vs.max_valued_point_items_collected<<' '<<vs.enemies_gone<<' '<<vs.enemies_killed<<' '
            <<vs.slow_frames<<' '<<vs.frames<<' '<<unsigned(before_verdict.miss_count)<<' '
            <<unsigned(before_verdict.bombs_used)<<" 0 0";
        for(auto digit:before_verdict.score_digits)verdict_input<<' '<<unsigned(digit);
        verdict_input<<'\n';verdict_input.close();
        scene.enable_verdict();scene.advance(0x1000,false,false);
        require_view(scene.ending()->verdict_scene() && !scene.ending()->staff_scene() &&
            scene.process_random_state()==1,"verdict failed to transfer Staff Roll or seeded too early");
        const auto& assessment=*scene.ending()->verdict_scene();
        while(assessment.status()!=verdict::Status::release && assessment.ticks()<1000) {
            scene.advance(0x1000,false,false);
            if(assessment.tone()!=100)require_view(scene.process_random_state()==1 &&
                scene.resident().statistics.std_frames==vs.std_frames,"verdict published state during background fade");
        }
        require_view(assessment.status()==verdict::Status::release && assessment.tone()==100 &&
            scene.generation()==generation+1 && scene.resident().statistics.std_frames==assessment.result().std_frames &&
            scene.process_random_state()==assessment.result().random_state,
            "verdict graphics/wait/resident/random publication differs");
        const auto& canvas=assessment.canvas();
        write_bytes("verdict-0.bin",canvas.page(0));write_bytes("verdict-1.bin",canvas.page(1));
        write_bytes("verdict.pal",Bytes(canvas.palette().begin(),canvas.palette().end()));
        scene.repaint();write_bmp(ending_screenshots+"/"+prefix+"verdict.bmp",scene.frame());
        const auto ready_pixels=scene.frame().pixels;const auto ready_events=assessment.event_count();
        for(unsigned i=0;i<10;++i) { scene.repaint();scene.advance(0x1000,false,false); }
        scene.repaint();require_view(scene.frame().pixels==ready_pixels && assessment.event_count()==ready_events,
            "verdict held key or repaint advanced its graphics/wait");
        scene.advance(0,false,false);scene.advance(0,false,false);
        require_view(assessment.status()==verdict::Status::press,"verdict did not release the held route key");
        scene.advance(0x1000,false,false);
        while(scene.ending()->phase()==maine::Phase::verdict && assessment.ticks()<1000)scene.advance(0x1000,false,false);
        require_view(scene.ending()->phase()==maine::Phase::congratulations_pending && assessment.tone()==0 &&
            scene.process_random_state()==assessment.result().random_state && scene.generation()==generation+1,
            "verdict completion restarted MAINE/random or failed congratulations handoff");
        const auto& after_verdict=scene.resident().statistics;
        require_view(after_verdict.score_digits==vs.score_digits && after_verdict.items_spawned==vs.items_spawned &&
            after_verdict.items_collected==vs.items_collected && after_verdict.point_items_collected==vs.point_items_collected &&
            after_verdict.max_valued_point_items_collected==vs.max_valued_point_items_collected &&
            after_verdict.enemies_gone==vs.enemies_gone && after_verdict.enemies_killed==vs.enemies_killed &&
            after_verdict.slow_frames==vs.slow_frames && after_verdict.frames==vs.frames &&
            scene.resident().random_seed_source==before_verdict.random_seed_source,
            "verdict overwrote unrelated resident counters or menu seed");
        std::cout<<"MAINE Verdict route="<<prefix<<" ticks="<<assessment.ticks()<<" skill="<<assessment.result().skill
            <<" std="<<assessment.result().std_frames<<" random="<<assessment.result().random_state
            <<" line="<<assessment.result().commentary_line<<" generation="<<scene.generation()
            <<" progression=congratulations_pending\n";

        // Preserve the preceding verdict outputs before releasing that owner.
        // Congratulations borrows the same immutable assets but owns its pages
        // and refresh/key clock; registration's100-refresh delay is separate.
        const auto random_before_congratulations=scene.process_random_state();
        const auto counters_before_congratulations=scene.resident().statistics;
        scene.enable_congratulations();scene.advance(0x1000,false,false);
        require_view(scene.ending()->congratulations_scene() && !scene.ending()->verdict_scene(),
            "congratulations did not transfer and release the verdict owner");
        const auto& congratulations=*scene.ending()->congratulations_scene();
        while(congratulations.animation().status()!=maine::AnimationStatus::release && congratulations.animation().ticks()<1000)
            scene.advance(0x1000,false,false);
        require_view(congratulations.animation().status()==maine::AnimationStatus::release && congratulations.animation().tone()==100,
            "congratulations did not reach its visible wait");
        const auto& congratulation_canvas=congratulations.canvas();
        write_bytes("congratulations-0.bin",congratulation_canvas.page(0));
        write_bytes("congratulations-1.bin",congratulation_canvas.page(1));
        write_bytes("congratulations.pal",Bytes(congratulation_canvas.palette().begin(),congratulation_canvas.palette().end()));
        scene.repaint();write_bmp(ending_screenshots+"/"+prefix+"congratulations.bmp",scene.frame());
        const auto congratulations_pixels=scene.frame().pixels;
        for(unsigned i=0;i<10;++i) {scene.advance(0x1000,false,false);scene.repaint();}
        require_view(scene.frame().pixels==congratulations_pixels && congratulations.animation().status()==maine::AnimationStatus::release,
            "congratulations held input or repaint changed its picture/wait");
        scene.advance(0,false,false);scene.advance(0,false,false);scene.advance(0x1000,false,false);
        while(scene.ending()->phase()==maine::Phase::congratulations && congratulations.animation().ticks()<1000)
            scene.advance(0x1000,false,false);
        require_view(scene.ending()->phase()==maine::Phase::registration_delay && congratulations.animation().tone()==0,
            "congratulations did not finish its blackout before registration delay");
        for(unsigned i=0;i<99;++i)scene.advance(0x1000,false,false);
        require_view(scene.ending()->phase()==maine::Phase::registration_delay,"registration started before100 refreshes");
        scene.advance(0x1000,false,false);
        const auto& counters_after_congratulations=scene.resident().statistics;
        require_view(scene.ending()->phase()==maine::Phase::registration_pending && scene.generation()==generation+1 &&
            scene.process_random_state()==random_before_congratulations &&
            counters_after_congratulations.score_digits==counters_before_congratulations.score_digits &&
            counters_after_congratulations.std_frames==counters_before_congratulations.std_frames &&
            counters_after_congratulations.frames==counters_before_congratulations.frames &&
            counters_after_congratulations.slow_frames==counters_before_congratulations.slow_frames &&
            scene.ending()->maine_sound_requests().size()==1 && scene.ending()->maine_sound_requests().front().a==0x204,
            "congratulations/delay changed MAINE state or skipped the original sound request");
        std::cout<<"MAINE Congratulations route="<<prefix<<" picture="<<congratulations.picture_name()
            <<" ticks="<<congratulations.animation().ticks()<<" delay=100 generation="<<scene.generation()
            <<" progression=registration_pending\n";

        if(!registration_checks.empty()) {
            require_view(scene.registration_scene() && scene.registration_scene()->timed(),
                "normal Ending did not construct registration on its completion admission");
            unsigned admissions=0;
            while(scene.registration_scene()->status()==registration::Status::fade_in && ++admissions<1000)
                scene.advance(0,false,false);
            const auto press=[&](std::uint16_t held) {
                scene.advance(0,false,false);scene.advance(0,false,false);scene.advance(held,false,false);
            };
            if(scene.registration_scene()->menu().editable()) {
                const bool full=prefix.find("shot-")!=std::string::npos;
                for(unsigned i=0;i<(full ? 8u : 1u);++i)press(shot::input_shot);
                press(full ? shot::input_shot : 0x2000);
            } else press(shot::input_shot);
            while(scene.registration_scene() && ++admissions<1000)scene.advance(0,false,false);
            require_view(admissions<1000 && scene.program()==application::Program::op &&
                scene.generation()==generation+2 && !scene.main_resources_alive(),
                "normal Ending registration failed writer-close/blackout/fresh OP");
            score_file::HostStore reopened(std::filesystem::path(registration_checks)/prefix);
            require_view(reopened.file().bytes().size()==1960,"normal Ending did not close complete score file");
            for(unsigned section=0;section<10;++section) {
                score_file::Section row{};
                require_view(!score_file::load_for(row,reopened.file(),std::uint8_t(section/5),std::uint8_t(section%5),[]{return std::uint16_t(0);}),
                    "normal Ending score failed independent checksum/reopen");
            }
            scene.input(menu::Input::confirm);scene.input(menu::Input::confirm);scene.input(menu::Input::confirm);
            require_view(scene.live_main() && scene.generation()==generation+3 && scene.main_state().frames()==0 &&
                scene.resident().miss_count==0,"normal Ending fresh OP failed second MAIN");
            std::cout<<"REGISTRATION_JOIN route="<<prefix<<" save_bytes=1960 fresh_op=1 second_main=1 muted=1\n";
        }

    };
    if (!screenshot.empty()) {
        write_bmp(screenshot, initial);
        std::cout << "title 640x400 screenshot=" << screenshot << std::endl;
    }
    if (!options_screenshot.empty()) {
        auto options_state = initial_state;
        options_state.handle(menu::Input::up);
        options_state.handle(menu::Input::up);
        options_state.handle(menu::Input::confirm);
        write_bmp(
            options_screenshot,
            render_menu(background, numerals, labels, cursors, options_state, &preview_font, preview_patch_labels ? &*preview_patch_labels : nullptr)
        );
        std::cout << "options 640x400 screenshot=" << options_screenshot
                  << std::endl;
    }
    if (!character_screenshot.empty() || !shot_screenshot.empty()) {
        selection::State selection_state;
        if (!character_screenshot.empty()) {
            write_bmp(
                character_screenshot,
                render_character_selection(
                    selection_background, portraits, selection_state, initial_state.language(), &preview_font
                )
            );
            std::cout << "character selection 640x400 screenshot="
                      << character_screenshot << std::endl;
        }
        if (!shot_screenshot.empty()) {
            selection_state.handle(menu::Input::confirm);
            write_bmp(
                shot_screenshot,
                render_shot_selection(
                    selection_background, portraits, selection_state, initial_state.language(), &preview_font
                )
            );
            std::cout << "shot selection 640x400 screenshot="
                      << shot_screenshot << std::endl;
        }
    }
    if (!handoff_screenshot.empty()) {
        FrontEnd front_end(
            background, numerals, labels, cursors,
            selection_background, portraits
        );
        front_end.input(menu::Input::confirm);
        front_end.input(menu::Input::confirm);
        front_end.input(menu::Input::confirm);
        write_bmp(handoff_screenshot, front_end.frame());
        std::cout << "MAIN handoff 640x400 screenshot="
                  << handoff_screenshot << std::endl;
    }
    if (!main_screenshot.empty()) {
        FrontEnd front_end(background, numerals, labels, cursors,
                           selection_background, portraits, &main_assets,gameplay::Mode::actor_control);
        front_end.input(menu::Input::confirm);
        front_end.input(menu::Input::confirm);
        front_end.input(menu::Input::confirm);
        // Only this explicitly requested inspection fixture injects items.
        // Interactive MAIN has no substitute enemy or drop schedule.
        for (unsigned i = 0; i < 7; ++i) {
            front_end.main_state().add_item(
                {static_cast<std::int16_t>((64 + i * 40) * 16), 160 * 16},
                static_cast<th04::portable::item::Type>(i)
            );
        }
        for (unsigned frame = 0; frame < 60; ++frame) {
            front_end.advance(player::right | player::up, frame >= 30);
        }
        write_bmp(main_screenshot, front_end.frame());
        const auto& position = front_end.main_state().player().position().current;
        std::cout << "MAIN scene frames=60 player=" << position.x << ',' << position.y
                  << " screenshot=" << main_screenshot << std::endl;
    }
    if (!shooting_screenshots.empty()) {
        for (unsigned character=0;character<2;++character) for (unsigned type=0;type<2;++type) {
            FrontEnd front_end(background,numerals,labels,cursors,
                               selection_background,portraits,&main_assets,gameplay::Mode::actor_control);
            front_end.input(menu::Input::confirm);
            if (character) front_end.input(menu::Input::right);
            front_end.input(menu::Input::confirm);
            if (type) front_end.input(menu::Input::down);
            front_end.input(menu::Input::confirm);
            // Explicit inspection fixture: collect an actual full-power
            // item, then fire. Ordinary gameplay does not inject this item.
            front_end.main_state().add_item(front_end.main_state().player().position().current,
                                           th04::portable::item::Type::full_power);
            front_end.advance(0,false);
            for (unsigned frame=0;frame<66;++frame) front_end.advance(shot::input_shot,false);
            const auto path = shooting_screenshots+"/"+
                (std::string(character ? "marisa-" : "reimu-")+(type ? "b.bmp" : "a.bmp"));
            write_bmp(path,front_end.frame());
            std::cout << "MAIN shooting power=" << +front_end.main_state().score().power
                      << " screenshot=" << path << '\n';
        }
    }
    if (!combat_screenshots.empty()) {
        for (unsigned character=0;character<2;++character) {
            FrontEnd front_end(background,numerals,labels,cursors,
                               selection_background,portraits,&main_assets,gameplay::Mode::actor_control);
            front_end.input(menu::Input::confirm);
            if (character) front_end.input(menu::Input::right);
            front_end.input(menu::Input::confirm);
            front_end.input(menu::Input::confirm);
            // Original Stage 1 waves and normal initial power; no injected
            // enemies, pickups or score. Exercise the complete native chain.
            for (unsigned frame=0;frame<1200;++frame) front_end.advance(shot::input_shot,false);
            const auto& state=front_end.main_state();
            const auto path=combat_screenshots+"/"+(character ? "marisa.bmp" : "reimu.bmp");
            write_bmp(path,front_end.frame());
            require_view(state.enemies().snapshot().killed_count>0,"combat fixture killed no enemies");
            std::cout << "MAIN combat frames=1200 killed=" << state.enemies().snapshot().killed_count
                      << " score=" << state.awarded_score_units() << " power=" << +state.score().power
                      << " screenshot=" << path << '\n';
            FrontEnd barrage(background,numerals,labels,cursors,
                             selection_background,portraits,&main_assets,gameplay::Mode::actor_control);
            barrage.input(menu::Input::up);barrage.input(menu::Input::up);
            barrage.input(menu::Input::confirm);barrage.input(menu::Input::down);
            barrage.input(menu::Input::right);barrage.input(menu::Input::right);
            barrage.input(menu::Input::cancel);
            barrage.input(menu::Input::down);barrage.input(menu::Input::down);
            barrage.input(menu::Input::confirm);
            if (character) barrage.input(menu::Input::right);
            barrage.input(menu::Input::confirm);barrage.input(menu::Input::confirm);
            // Select Lunatic through OP, then let real enemies fire. No
            // shooting or injected entities suppresses this barrage fixture.
            for (unsigned frame=0;frame<900;++frame) barrage.advance(0,false);
            unsigned alive=0;
            for (const auto& b:barrage.main_state().bullets().snapshot().entities) alive+=b.flag==1;
            require_view(alive>0,"Lunatic STD fixture produced no bullets");
            const auto bullet_path=combat_screenshots+"/"+(character ? "marisa-bullets.bmp" : "reimu-bullets.bmp");
            write_bmp(bullet_path,barrage.frame());
            std::cout << "MAIN barrage rank=Lunatic frames=900 bullets=" << alive
                      << " screenshot=" << bullet_path << '\n';
        }
    }
    if (!midboss_screenshots.empty()) {
        for (unsigned character=0;character<2;++character) for (unsigned shooting=0;shooting<2;++shooting) {
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&main_assets,gameplay::Mode::actor_control);
            scene.input(menu::Input::confirm);
            if (character) scene.input(menu::Input::right);
            scene.input(menu::Input::confirm);scene.input(menu::Input::confirm);
            bool appeared=false,unfolded=false,attacked=false,finished=false;
            for (unsigned frame=0;frame<4500;++frame) {
                scene.advance(shooting ? shot::input_shot : 0,false);
                const auto& state=scene.main_state();const auto& boss=state.midboss().snapshot();
                appeared|=boss.active;unfolded|=boss.active && boss.phase==1;
                attacked|=boss.active && boss.phase==3;finished|=appeared && !boss.active;
                if (frame==3100 || frame==3387 || frame==3483 || frame==3516 || frame==3999 || frame==4499) {
                    const auto name=std::string(character ? "marisa" : "reimu")+(shooting ? "-shot-" : "-idle-")+std::to_string(frame+1);
                    const auto path=midboss_screenshots+"/"+name+".bmp";write_bmp(path,scene.frame());
                    unsigned alive=0;for (const auto& bullet:state.bullets().snapshot().entities) alive+=bullet.flag==1;
                    std::cout << "MAIN midboss case=" << name << " active=" << boss.active << " phase=" << +boss.phase
                              << " hp=" << boss.hp << " bullets=" << alive << " score=" << state.awarded_score_units()
                              << " screenshot=" << path << '\n';
                }
            }
            require_view(appeared && unfolded && attacked,"Stage 1 midboss progression was not reached");
            require_view(finished,"Stage 1 midboss did not leave the scene");
            require_view(scene.main_state().midboss().score_delta()==(shooting ? 6400u : 0u),
                         "Stage 1 shooting/timeout outcome differs");
        }
    }
    if (!orange_screenshots.empty()) {
        for (unsigned lunatic=0;lunatic<2;++lunatic) for (unsigned character=0;character<2;++character) for (unsigned shooting=0;shooting<2;++shooting) {
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&main_assets,gameplay::Mode::actor_control);
            if (lunatic) {
                scene.input(menu::Input::up);scene.input(menu::Input::up);
                scene.input(menu::Input::confirm);scene.input(menu::Input::down);scene.input(menu::Input::right);scene.input(menu::Input::right);
                scene.input(menu::Input::cancel);
                scene.input(menu::Input::down);scene.input(menu::Input::down);
            }
            scene.input(menu::Input::confirm);
            if (character) scene.input(menu::Input::right);
            scene.input(menu::Input::confirm);scene.input(menu::Input::confirm);
            // Explicit diagnostic boundary: no ordinary pre-boss dialog is
            // claimed. Keep normal initial power, real shots/items/RNG, and
            // stopped scrolling; only bypass the unported dialog consumer.
            scene.diagnostic_start_orange();std::array<bool,256> seen{};
            const std::array<std::pair<unsigned,int>,7> checkpoints{{{0,192},{1,16},{2,96},{3,256},{4,160},{254,8},{254,16}}};
            std::array<bool,7> captured{};
            for (unsigned frame=0;frame<6000;++frame) {
                scene.advance(shooting ? shot::input_shot : 0,false,false);
                const auto& state=scene.main_state();const auto& boss=state.boss_snapshot();
                const bool first=!seen[boss.phase];
                int checkpoint=-1;
                for (unsigned i=0;i<checkpoints.size();++i) {
                    if (!captured[i] && boss.phase==checkpoints[i].first && boss.phase_frame==checkpoints[i].second) {
                        checkpoint=static_cast<int>(i);captured[i]=true;break;
                    }
                }
                if (first || checkpoint>=0) {
                    seen[boss.phase]=true;
                    const auto age=boss.big.age;const auto clock=boss.big_frame;const auto simulation=state.frames();
                    scene.repaint();scene.repaint();
                    require_view(age==state.boss_snapshot().big.age && clock==state.boss_snapshot().big_frame && simulation==state.frames(),"repaint advanced Orange simulation");
                    const auto name=std::string(lunatic ? "lunatic-" : "normal-")+(character ? "marisa-" : "reimu-")+(shooting ? "shot-" : "idle-")+std::to_string(boss.phase)+(first ? "" : "-at-"+std::to_string(boss.phase_frame));
                    const auto path=orange_screenshots+"/"+name+".bmp";write_bmp(path,scene.frame());
                    unsigned alive=0;for (const auto& b:state.bullets().snapshot().entities) alive+=b.flag==1;
                    std::cout << "MAIN Orange fixture=" << name << " frame=" << state.frames() << " hp=" << boss.hp
                              << " bullets=" << alive << " bonus=" << boss.score_delta << " screenshot=" << path << '\n';
                }
                if (state.post_boss_dialog_pending()) break;
            }
            for (unsigned phase:{0,1,2,3,4,5,254,255}) require_view(seen[phase],"Orange fixture missed a Boss phase");
            for (bool capture:captured) require_view(capture,"Orange fixture missed an attack/explosion checkpoint");
            require_view(scene.main_state().post_boss_dialog_pending(),"Orange fixture did not stop at post-boss dialog");
            const auto bonus=scene.main_state().orange().snapshot().score_delta;
            require_view(shooting ? bonus>0 : bonus==0,"Orange shot/timeout reward differs");
            const auto stopped_frame=scene.main_state().frames();
            for (unsigned i=0;i<3;++i) scene.advance(shot::input_shot,false,false);
            require_view(scene.main_state().frames()==stopped_frame && scene.main_state().orange().snapshot().phase_frame==0,
                         "pending post-boss dialog advanced simulation");
            std::cout << "MAIN Orange stopped rank=" << (lunatic ? "Lunatic" : "Normal") << " character=" << character
                      << " shooting=" << shooting << " frames=" << scene.main_state().frames() << " bonus=" << bonus << " dialog=pending\n";
        }
    }
    if (!dialog_screenshots.empty()) {
        for(unsigned lunatic=0;lunatic<2;++lunatic) for(unsigned character=0;character<2;++character) for(unsigned shooting=0;shooting<2;++shooting) {
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&main_assets,gameplay::Mode::actor_control);
            if(lunatic) {
                scene.input(menu::Input::up);scene.input(menu::Input::up);
                scene.input(menu::Input::confirm);scene.input(menu::Input::down);scene.input(menu::Input::right);scene.input(menu::Input::right);scene.input(menu::Input::cancel);
                scene.input(menu::Input::down);scene.input(menu::Input::down);
            }
            scene.input(menu::Input::confirm);if(character) scene.input(menu::Input::right);
            scene.input(menu::Input::confirm);scene.input(menu::Input::confirm);
            std::array<bool,8> seen{};std::uint32_t start_frame=0,clear_frame=0;unsigned frozen_ticks=0,bonuses=0,fades=0,next=0;
            const auto process_random=scene.process_random_state();
            const auto actor_stamp=[&]() {
                const auto& state=scene.main_state();const auto& shots=state.shots().snapshot();
                std::vector<int> stamp{state.player().position().current.x,state.player().position().current.y,shots.time,shots.reimu_cycle,shots.laser.time,shots.laser.bottom.current.x,shots.laser.bottom.current.y};
                for(const auto& e:shots.entities) { stamp.push_back(e.flag);stamp.push_back(e.age);stamp.push_back(e.position.current.x);stamp.push_back(e.position.current.y); }
                return stamp;
            };
            for(unsigned tick=0;tick<20000;++tick) {
                const bool blocked=scene.dialog_active();const auto before=scene.main_state().frames();const auto random=scene.main_state().random_cursor();const auto actors=actor_stamp();const bool post=scene.post_dialog();
                const std::uint16_t input=blocked ? (scene.dialog_status()==dialog::Status::press ? 0x1000 : 0) : (shooting ? shot::input_shot : 0);
                scene.advance(input,false,false);
                if(blocked && scene.dialog_active()) {
                    require_view(scene.main_state().frames()==before && scene.main_state().random_cursor()==random,"dialog advanced game frame or shared RNG");require_view(actor_stamp()==actors,"dialog updated player or shot actors");++frozen_ticks;
                }
                if(blocked && post && !scene.dialog_active()) require_view(actor_stamp()==actors,"resumed post-dialog frame repeated its actor prefix");
                const auto& state=scene.main_state();int checkpoint=-1;
                if(state.frames()!=before) for(const auto& e:state.orange_events()) {
                    if(e.type==orange::EventType::stage_bonus) ++bonuses;
                    if(e.type==orange::EventType::fade) { ++fades;require_view(state.boss_snapshot().phase_frame==417 && state.overlay().time==71,"fade did not start at416 before overlay decrement"); }
                    if(e.type==orange::EventType::next_stage) { ++next;require_view(state.boss_snapshot().phase_frame==489,"next-stage request did not complete frame488"); }
                }
                if(!seen[0] && scene.dialog_active() && !scene.post_dialog() && scene.dialog_status()==dialog::Status::release) { checkpoint=0;start_frame=state.frames(); }
                else if(!seen[1] && state.boss_active()) { checkpoint=1;require_view(seen[0] && scene.battle_resources_valid(),"ordinary Boss activated before dialog/resources completed"); }
                else if(!seen[2] && state.boss_active() && state.boss_snapshot().phase==2) checkpoint=2;
                else if(!seen[3] && scene.dialog_active() && scene.post_dialog() && scene.dialog_status()==dialog::Status::release) checkpoint=3;
                else if(!seen[4] && scene.post_dialog_complete()) { checkpoint=4;clear_frame=state.frames(); }
                else if(!seen[5] && scene.post_dialog_complete() && state.boss_snapshot().phase==255 && state.boss_snapshot().phase_frame==417) checkpoint=5;
                else if(!seen[6] && scene.post_dialog_complete() && state.boss_snapshot().phase==255 && state.boss_snapshot().phase_frame==481) checkpoint=6;
                else if(!seen[7] && state.next_stage_requested()) checkpoint=7;
                if(checkpoint>=0) {
                    seen[unsigned(checkpoint)]=true;scene.repaint();
                    const auto name=std::string(lunatic ? "lunatic-" : "normal-")+(character ? "marisa-" : "reimu-")+(shooting ? "shot-" : "idle-")+std::to_string(checkpoint);
                    const auto path=dialog_screenshots+"/"+name+".bmp";write_bmp(path,scene.frame());
                    std::cout<<"MAIN dialog fixture="<<name<<" frame="<<state.frames()<<" offset="<<scene.dialog_offset()<<" power="<<+state.score().power<<" bonus="<<state.boss_snapshot().score_delta<<" screenshot="<<path<<'\n';
                }
                if(state.next_stage_requested()) break;
            }
            for(bool capture:seen) require_view(capture,"natural Stage 1 dialog fixture missed progression");
            require_view(start_frame>4500 && !(start_frame&1) && frozen_ticks>100,"dialog was not naturally gated by stopped scroll/back page");
            require_view(bool(scene.main_state().clear_bonus()),"Post-dialog did not consume stage-clear bonus");
            require_view(bonuses==1 && fades==1 && next==1,"departure callback consumed more than once");
            const auto stopped=scene.main_state().frames();const auto actors=actor_stamp();const auto random=scene.main_state().random_cursor();
            const auto pending=scene.main_state().score().score_delta;
            for(unsigned i=0;i<3;++i) scene.advance(shot::input_shot|player::left,false,false);
            require_view(scene.main_state().frames()==stopped && actor_stamp()==actors && scene.main_state().random_cursor()==random && scene.main_state().score().score_delta==pending,"unloaded Stage2 request repeated simulation");
            require_view(stopped-clear_frame==488 && scene.resident().stage==1 && scene.resident().stage_ascii=='1',"departure frame or resident stage/ascii differs");
            require_view(scene.resident().resource_stage==0 && scene.process_random_state()==process_random,"next-stage request replaced resources or reseeded MAIN early");
            require_view(scene.main_state().overlay().callback==th04::portable::transition::Callback::none && !scene.main_state().bonus_text_visible(),"final leave did not replace bonus TRAM with black cells");
            require_view(scene.resident().remaining_lives==scene.main_state().score().remaining_lives && scene.resident().remaining_bombs==scene.main_state().score().remaining_bombs,"resident resources did not follow completed-frame awards");
            std::cout<<"MAIN dialog stopped character="<<character<<" rank="<<(lunatic ? "Lunatic" : "Normal")<<" shooting="<<shooting<<" entry_frame="<<start_frame<<" frames="<<stopped<<" frozen_ticks="<<frozen_ticks<<" stage_clear=bonus_complete awarded="<<scene.main_state().clear_bonus()->awarded<<" bombs="<<+scene.main_state().score().remaining_bombs<<" departure_frames="<<stopped-clear_frame<<" pending="<<pending<<" stage="<<+scene.resident().stage<<" graze="<<scene.resident().graze<<" progression=next_stage_resources_pending\n";
        }
    }
    if (!stage2_screenshots.empty()) {
        for(unsigned lunatic=0;lunatic<2;++lunatic) for(unsigned character=0;character<2;++character) {
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&main_assets,gameplay::Mode::actor_control);
            scene.enable_stage2();
            if(lunatic) {
                scene.input(menu::Input::up);scene.input(menu::Input::up);
                scene.input(menu::Input::confirm);scene.input(menu::Input::down);scene.input(menu::Input::right);scene.input(menu::Input::right);
                scene.input(menu::Input::cancel);scene.input(menu::Input::down);scene.input(menu::Input::down);
            }
            scene.input(menu::Input::confirm);if(character) scene.input(menu::Input::right);
            scene.input(menu::Input::confirm);scene.input(menu::Input::confirm);
            std::array<bool,8> seen{};unsigned frozen=0,loads=0,draws=0;
            const auto generation=scene.generation();
            const auto actor_stamp=[&]() {
                const auto& state=scene.main_state();const auto& shots=state.shots().snapshot();
                std::vector<int> result{state.player().position().current.x,state.player().position().current.y,shots.time,shots.reimu_cycle,shots.laser.time};
                for(const auto& s:shots.entities) { result.push_back(s.flag);result.push_back(s.age);result.push_back(s.position.current.x);result.push_back(s.position.current.y); }
                return result;
            };
            for(unsigned tick=0;tick<30000 && !scene.stage2_dialog_complete();++tick) {
                const auto resource=scene.resource_stage();const auto before=scene.main_state().frames();
                const auto random=scene.main_state().random_cursor();const auto actors=actor_stamp();
                const auto process=scene.process_random_state();const bool blocked=scene.dialog_active();
                scene.advance(blocked ? (scene.dialog_status()==dialog::Status::press ? 0x1000 : 0) : shot::input_shot,false,false);
                const auto& state=scene.main_state();
                if(blocked && (scene.dialog_active() || scene.stage2_dialog_complete())) {
                    require_view(state.frames()==before && state.random_cursor()==random && actor_stamp()==actors,"Stage2 dialog changed gameplay actors/clock/RNG");++frozen;
                }
                if(resource==0 && scene.resource_stage()==1) {
                    ++loads;th04::portable::rng::Lcg32 expected(process);
                    for(unsigned i=0;i<353;++i) expected.next_byte();
                    require_view(scene.process_random_state()==expected.state() && scene.generation()==generation,
                                 "Stage2 resource installation restarted MAIN or consumed the wrong process RNG draws");
                }
                if(scene.resource_stage()!=1) continue;
                require_view(scene.stage2_resources_valid(),"Stage2 retained old sprite slots or published inconsistent resources");
                if(state.frames()!=before && state.midboss_state().active) draws+=static_cast<unsigned>(state.midboss_draws().size());
                const auto& boss=state.midboss_state();int checkpoint=-1;
                if(!seen[0] && state.frames()==1) checkpoint=0;
                else if(!seen[1] && state.frames()==80) checkpoint=1;
                else if(!seen[2] && boss.active && boss.phase==0 && boss.phase_frame==64) checkpoint=2;
                else if(!seen[3] && boss.active && boss.phase==1 && boss.phase_frame==32) checkpoint=3;
                else if(!seen[4] && boss.active && boss.phase==2 && boss.phase_frame==8) checkpoint=4;
                else if(!seen[5] && scene.dialog_active() && scene.dialog_status()==dialog::Status::release) checkpoint=5;
                else if(!seen[6] && scene.dialog_active() && scene.dialog_status()==dialog::Status::release && scene.boss_portrait_visible()) checkpoint=6;
                else if(!seen[7] && scene.stage2_dialog_complete()) checkpoint=7;
                if(checkpoint>=0) {
                    seen[unsigned(checkpoint)]=true;scene.repaint();
                    if(checkpoint>=5) require_view(state.frames()==6982u,"Stage2 dialog did not stop at its natural STD gate");
                    const auto name=std::string(lunatic ? "lunatic-" : "normal-")+(character ? "marisa-" : "reimu-")+std::to_string(checkpoint);
                    const auto path=stage2_screenshots+"/"+name+".bmp";write_bmp(path,scene.frame());
                    std::cout<<"MAIN Stage2 fixture="<<name<<" frame="<<state.frames()<<" phase="<<+boss.phase<<" hp="<<boss.hp
                             <<" offset="<<scene.dialog_offset()<<" power="<<+state.score().power<<" pending="<<state.score().score_delta
                             <<" rng="<<scene.process_random_state()<<" screenshot="<<path<<'\n';
                }
            }
            for(bool capture:seen) require_view(capture,"natural Stage2 fixture missed a visual progression checkpoint");
            require_view(loads==1 && draws>500 && frozen>100 && scene.stage2_dialog_complete(),"Stage2 load/midboss/dialog progression missing");
            const auto frames=scene.main_state().frames();const auto random=scene.main_state().random_cursor();
            const auto actors=actor_stamp();const auto offset=scene.dialog_offset();
            for(unsigned i=0;i<3;++i) scene.advance(shot::input_shot|player::left,false,false);
            require_view(scene.main_state().frames()==frames && scene.main_state().random_cursor()==random && actor_stamp()==actors &&
                         scene.dialog_offset()==offset && !scene.dialog_active(),"unported Kurumi frontier restarted dialog or gameplay");
            std::cout<<"MAIN Stage2 stopped character="<<character<<" rank="<<(lunatic ? "Lunatic" : "Normal")<<" frames="<<frames
                     <<" frozen_ticks="<<frozen<<" loads="<<loads<<" midboss_draws="<<draws<<" generation="<<scene.generation()
                     <<" sprite_end=162 progression=kurumi_battle_pending\n";
        }
    }
    if (!kurumi_screenshots.empty()) {
        for(unsigned lunatic=0;lunatic<2;++lunatic) for(unsigned character=0;character<2;++character) for(unsigned shooting=0;shooting<2;++shooting) {
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&main_assets,gameplay::Mode::actor_control);
            scene.enable_kurumi();
            if(lunatic) {
                scene.input(menu::Input::up);scene.input(menu::Input::up);
                scene.input(menu::Input::confirm);scene.input(menu::Input::down);scene.input(menu::Input::right);scene.input(menu::Input::right);
                scene.input(menu::Input::cancel);scene.input(menu::Input::down);scene.input(menu::Input::down);
            }
            scene.input(menu::Input::confirm);if(character) scene.input(menu::Input::right);
            scene.input(menu::Input::confirm);scene.input(menu::Input::confirm);
            std::array<bool,9> seen{};unsigned frozen=0,bonuses=0,fades=0,next=0,ray_frames=0;
            std::uint32_t clear_frame=0;
            const auto generation=scene.generation();
            const auto actor_stamp=[&]() {
                const auto& state=scene.main_state();const auto& shots=state.shots().snapshot();
                std::vector<int> result{state.player().position().current.x,state.player().position().current.y,shots.time,shots.reimu_cycle,shots.laser.time,state.invincibility()};
                for(const auto& e:shots.entities) { result.push_back(e.flag);result.push_back(e.age);result.push_back(e.position.current.x);result.push_back(e.position.current.y); }
                return result;
            };
            for(unsigned tick=0;tick<45000;++tick) {
                const auto before=scene.main_state().frames();const auto random=scene.main_state().random_cursor();
                const auto actors=actor_stamp();const bool blocked=scene.dialog_active(),post=scene.post_dialog();
                const bool shoot=scene.resource_stage()==0 || !scene.main_state().kurumi_active() || shooting;
                scene.advance(blocked ? (scene.dialog_status()==dialog::Status::press ? 0x1000 : 0) : (shoot ? shot::input_shot : 0),false,false);
                const auto& state=scene.main_state();
                if(scene.resource_stage()!=1) continue;
                if(blocked && scene.dialog_active()) {
                    require_view(state.frames()==before && state.random_cursor()==random && actor_stamp()==actors,"Kurumi dialog changed game actors/clock/RNG");++frozen;
                }
                if(blocked && post && !scene.dialog_active()) require_view(actor_stamp()==actors,"Kurumi post-dialog repeated actor prefix");
                if(!state.kurumi_active()) continue;
                const auto& boss=state.boss_snapshot();
                if(state.frames()!=before) for(const auto& e:state.orange_events()) {
                    if(e.type==orange::EventType::stage_bonus) ++bonuses;
                    if(e.type==orange::EventType::fade) { ++fades;require_view(boss.phase_frame==417 && state.overlay().time==71,"Kurumi fade did not start at416"); }
                    if(e.type==orange::EventType::next_stage) { ++next;require_view(boss.phase_frame==489,"Kurumi departure did not complete frame488"); }
                }
                bool rays=false;for(const auto& ray:state.kurumi()->snapshot().rays) rays|=ray.flag!=0;
                if(rays) ++ray_frames;
                int checkpoint=-1;
                if(!seen[0] && boss.phase==0) checkpoint=0;
                else if(!seen[1] && boss.phase==1 && boss.phase_frame==16) checkpoint=1;
                else if(!seen[2] && boss.phase==2) checkpoint=2;
                else if(!seen[3] && (rays || (shooting && boss.phase==3))) checkpoint=3;
                else if(!seen[4] && (boss.phase==254 || boss.phase==255)) checkpoint=4;
                else if(!seen[5] && scene.dialog_active() && scene.post_dialog() && scene.dialog_status()==dialog::Status::release) checkpoint=5;
                else if(!seen[6] && scene.post_dialog_complete()) { checkpoint=6;clear_frame=state.frames(); }
                else if(!seen[7] && scene.post_dialog_complete() && boss.phase_frame==417) checkpoint=7;
                else if(!seen[8] && state.next_stage_requested()) checkpoint=8;
                if(checkpoint>=0) {
                    seen[unsigned(checkpoint)]=true;scene.repaint();
                    const auto name=std::string(lunatic ? "lunatic-" : "normal-")+(character ? "marisa-" : "reimu-")+(shooting ? "shot-" : "idle-")+std::to_string(checkpoint);
                    const auto path=kurumi_screenshots+"/"+name+".bmp";write_bmp(path,scene.frame());
                    std::cout<<"MAIN Kurumi fixture="<<name<<" frame="<<state.frames()<<" phase="<<+boss.phase<<" clock="<<boss.phase_frame<<" offset="<<scene.dialog_offset()<<" hp="<<boss.hp<<" pending="<<state.score().score_delta<<" ring="<<state.random_cursor()<<" screenshot="<<path<<'\n';
                }
                if(state.next_stage_requested()) break;
            }
            for(bool capture:seen) require_view(capture,"natural Kurumi fixture missed a progression checkpoint");
            const auto& state=scene.main_state();
            require_view(bonuses==1 && fades==1 && next==1 && frozen>100,"Kurumi dialog/departure consumers differ");
            require_view(shooting || ray_frames>100,"Kurumi timeout did not exercise spawnrays");
            require_view(state.frames()-clear_frame==488 && scene.resident().stage==2 && scene.resident().stage_ascii=='2' && scene.resident().resource_stage==1,"Kurumi departure/resident stage differs");
            require_view(scene.generation()==generation && state.clear_bonus(),"Kurumi clear restarted MAIN or omitted bonus");
            require_view(state.overlay().callback==th04::portable::transition::Callback::none && !state.bonus_text_visible(),"Kurumi final leave retained bonus text");
            const auto actors=actor_stamp();const auto random=state.random_cursor();const auto pending=state.score().score_delta;
            const auto process=scene.process_random_state(),stopped=state.frames();
            for(unsigned i=0;i<3;++i) scene.advance(shot::input_shot|player::left,false,false);
            require_view(state.frames()==stopped && actor_stamp()==actors && state.random_cursor()==random && state.score().score_delta==pending && scene.process_random_state()==process,"pending Stage3 request repeated simulation");
            std::cout<<"MAIN Kurumi stopped character="<<character<<" rank="<<(lunatic ? "Lunatic" : "Normal")<<" shooting="<<shooting<<" frames="<<stopped<<" frozen_ticks="<<frozen<<" ray_frames="<<ray_frames<<" generation="<<generation<<" departure_frames="<<stopped-clear_frame<<" awarded="<<state.clear_bonus()->awarded<<" pending="<<pending<<" progression=stage3_resources_pending\n";
        }
    }
    if (!stage3_screenshots.empty()) {
        for(unsigned lunatic=0;lunatic<2;++lunatic) for(unsigned character=0;character<2;++character) for(unsigned shooting=0;shooting<2;++shooting) {
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&main_assets,gameplay::Mode::actor_control);
            scene.enable_stage3();
            if(lunatic) {
                scene.input(menu::Input::up);scene.input(menu::Input::up);
                scene.input(menu::Input::confirm);scene.input(menu::Input::down);scene.input(menu::Input::right);scene.input(menu::Input::right);
                scene.input(menu::Input::cancel);scene.input(menu::Input::down);scene.input(menu::Input::down);
            }
            scene.input(menu::Input::confirm);if(character) scene.input(menu::Input::right);
            scene.input(menu::Input::confirm);scene.input(menu::Input::confirm);
            std::array<bool,9> seen{};unsigned frozen=0,loads=0,draws=0;bool activated=false;
            const auto generation=scene.generation();
            const auto actor_stamp=[&]() {
                const auto& state=scene.main_state();const auto& shots=state.shots().snapshot();
                std::vector<int> result{state.player().position().current.x,state.player().position().current.y,shots.time,shots.reimu_cycle,shots.laser.time,state.invincibility()};
                for(const auto& e:shots.entities) { result.push_back(e.flag);result.push_back(e.age);result.push_back(e.position.current.x);result.push_back(e.position.current.y); }
                return result;
            };
            for(unsigned tick=0;tick<60000 && !scene.stage3_dialog_complete();++tick) {
                const auto resource=scene.resource_stage();const auto before=scene.main_state().frames();
                const auto random=scene.main_state().random_cursor();const auto actors=actor_stamp();
                const auto process=scene.process_random_state();const bool blocked=scene.dialog_active();
                const bool shoot=resource<2 || shooting;
                scene.advance(blocked ? (scene.dialog_status()==dialog::Status::press ? 0x1000 : 0) : (shoot ? shot::input_shot : 0),false,false);
                const auto& state=scene.main_state();
                if(scene.resource_stage()!=2) continue;
                if(resource==1) {
                    require_view(scene.stage3_resources_valid(),"Stage3 retained preceding sprite bank");
                    ++loads;th04::portable::rng::Lcg32 expected(process);for(unsigned i=0;i<353;++i) expected.next_byte();
                    require_view(scene.process_random_state()==expected.state() && scene.generation()==generation && state.invincibility()==63,"Stage3 changed MAIN generation/RNG or reset invincibility incorrectly");
                }
                if(blocked && (scene.dialog_active() || scene.stage3_dialog_complete())) {
                    require_view(state.frames()==before && state.random_cursor()==random && actor_stamp()==actors,"Stage3 dialog changed actors/clock/RNG");++frozen;
                }
                const auto& boss=state.midboss_state();if(boss.active) { activated=true;draws+=static_cast<unsigned>(state.midboss_draws().size()); }
                int checkpoint=-1;
                if(!seen[0] && state.frames()==1) checkpoint=0;
                else if(!seen[1] && state.frames()==80) checkpoint=1;
                else if(!seen[2] && boss.active && boss.phase==0 && boss.phase_frame==12) checkpoint=2;
                else if(!seen[3] && boss.active && boss.phase==1 && boss.phase_frame==8) checkpoint=3;
                else if(!seen[4] && boss.active && ((shooting && boss.phase==254 && boss.phase_frame==8) || (!shooting && boss.phase==1 && boss.sprite==1 && boss.phase_frame==16))) checkpoint=4;
                else if(!seen[5] && activated && !boss.active) checkpoint=5;
                else if(!seen[6] && scene.dialog_active() && scene.dialog_status()==dialog::Status::release) checkpoint=6;
                else if(!seen[7] && scene.dialog_active() && scene.dialog_status()==dialog::Status::release && scene.boss_portrait_visible()) checkpoint=7;
                else if(!seen[8] && scene.stage3_dialog_complete()) checkpoint=8;
                if(checkpoint>=0) {
                    seen[unsigned(checkpoint)]=true;scene.repaint();
                    if(checkpoint>=7) require_view(scene.stage3_battle_resources_valid(),"Stage3 dialog did not install its eighteen battle slots");
                    const auto name=std::string(lunatic ? "lunatic-" : "normal-")+(character ? "marisa-" : "reimu-")+(shooting ? "shot-" : "idle-")+std::to_string(checkpoint);
                    const auto path=stage3_screenshots+"/"+name+".bmp";write_bmp(path,scene.frame());
                    std::cout<<"MAIN Stage3 fixture="<<name<<" frame="<<state.frames()<<" phase="<<+boss.phase<<" clock="<<boss.phase_frame<<" hp="<<boss.hp<<" offset="<<scene.dialog_offset()<<" power="<<+state.score().power<<" pending="<<state.score().score_delta<<" rng="<<scene.process_random_state()<<" screenshot="<<path<<'\n';
                }
            }
            for(bool capture:seen) require_view(capture,"natural Stage3 fixture missed progression");
            require_view(loads==1 && draws>100 && frozen>100,"Stage3 reset/midboss/dialog missing");
            const auto& state=scene.main_state();const auto frames=state.frames(),process=scene.process_random_state();
            const auto actors=actor_stamp();const auto random=state.random_cursor();const auto offset=scene.dialog_offset();
            for(unsigned i=0;i<3;++i) scene.advance(shot::input_shot|player::left,false,false);
            require_view(state.frames()==frames && actor_stamp()==actors && state.random_cursor()==random && scene.dialog_offset()==offset && scene.process_random_state()==process && !state.boss_active(),"unported Elly frontier advanced gameplay");
            require_view(scene.resident().stage==2 && scene.resident().resource_stage==2 && scene.generation()==generation,"Stage3 resident/resource identity differs");
            std::cout<<"MAIN Stage3 stopped character="<<character<<" rank="<<(lunatic ? "Lunatic" : "Normal")<<" shooting="<<shooting<<" frames="<<frames<<" frozen_ticks="<<frozen<<" loads="<<loads<<" midboss_draws="<<draws<<" generation="<<generation<<" progression=elly_battle_pending\n";
        }
    }
    if (!elly_screenshots.empty()) {
        for(unsigned lunatic=0;lunatic<2;++lunatic) for(unsigned character=0;character<2;++character) for(unsigned shooting=0;shooting<2;++shooting) {
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&main_assets,gameplay::Mode::actor_control);
            scene.enable_elly();
            if(lunatic) {
                scene.input(menu::Input::up);scene.input(menu::Input::up);
                scene.input(menu::Input::confirm);scene.input(menu::Input::down);scene.input(menu::Input::right);scene.input(menu::Input::right);
                scene.input(menu::Input::cancel);scene.input(menu::Input::down);scene.input(menu::Input::down);
            }
            scene.input(menu::Input::confirm);if(character) scene.input(menu::Input::right);
            scene.input(menu::Input::confirm);scene.input(menu::Input::confirm);
            std::array<bool,12> seen{};unsigned frozen=0,bonuses=0,fades=0,next=0,ray_frames=0;
            std::uint32_t clear_frame=0;
            const auto generation=scene.generation();
            const auto actor_stamp=[&]() {
                const auto& state=scene.main_state();const auto& shots=state.shots().snapshot();
                std::vector<int> result{state.player().position().current.x,state.player().position().current.y,shots.time,shots.reimu_cycle,shots.laser.time,state.invincibility()};
                for(const auto& e:shots.entities) { result.push_back(e.flag);result.push_back(e.age);result.push_back(e.position.current.x);result.push_back(e.position.current.y); }
                return result;
            };
            for(unsigned tick=0;tick<65000;++tick) {
                const auto before=scene.main_state().frames();const auto random=scene.main_state().random_cursor();
                const auto actors=actor_stamp();const bool blocked=scene.dialog_active(),post=scene.post_dialog();
                const bool shoot=scene.resource_stage()<2 || !scene.main_state().elly_active() || shooting;
                scene.advance(blocked ? (scene.dialog_status()==dialog::Status::press ? 0x1000 : 0) : (shoot ? shot::input_shot : 0),false,false);
                const auto& state=scene.main_state();
                if(scene.resource_stage()!=2) continue;
                if(blocked && scene.dialog_active()) {
                    require_view(state.frames()==before && state.random_cursor()==random && actor_stamp()==actors,"Elly dialog changed game actors/clock/RNG");++frozen;
                }
                if(blocked && post && !scene.dialog_active()) require_view(actor_stamp()==actors,"Elly post-dialog repeated actor prefix");
                if(!state.elly_active()) continue;
                const auto& boss=state.boss_snapshot();
                if(state.frames()!=before) for(const auto& e:state.orange_events()) {
                    if(e.type==orange::EventType::stage_bonus) ++bonuses;
                    if(e.type==orange::EventType::fade) { ++fades;require_view(boss.phase_frame==417 && state.overlay().time==71,"Elly fade did not start at416"); }
                    if(e.type==orange::EventType::next_stage) { ++next;require_view(boss.phase_frame==489,"Elly departure did not complete frame488"); }
                }
                const auto& elly=state.elly()->snapshot();
                if(elly.scythe.flag==1) ++ray_frames;
                int checkpoint=-1;
                if(!seen[0] && boss.phase==1 && boss.phase_frame==0) checkpoint=0;
                else if(!seen[1] && boss.phase==1 && elly.scythe.mode==1 && elly.scythe.frame==16) checkpoint=1;
                else if(!seen[2] && boss.phase==2 && boss.phase_frame==16) checkpoint=2;
                else if(!seen[3] && boss.phase==3 && boss.mode==0 && boss.phase_frame==16) checkpoint=3;
                else if(!seen[4] && boss.phase==3 && elly.scythe.mode==2 && elly.scythe.flag==1) checkpoint=4;
                else if(!seen[5] && boss.phase==3 && elly.pattern_group>=1) checkpoint=5;
                else if(!seen[6] && boss.phase==3 && elly.pattern_group>=2) checkpoint=6;
                else if(!seen[7] && boss.phase==254 && boss.phase_frame==8) checkpoint=7;
                else if(!seen[8] && scene.dialog_active() && scene.post_dialog() && scene.dialog_status()==dialog::Status::release) checkpoint=8;
                else if(!seen[9] && scene.post_dialog_complete()) { checkpoint=9;clear_frame=state.frames(); }
                else if(!seen[10] && scene.post_dialog_complete() && boss.phase_frame==417) checkpoint=10;
                else if(!seen[11] && state.next_stage_requested()) checkpoint=11;
                if(checkpoint>=0) {
                    seen[unsigned(checkpoint)]=true;scene.repaint();
                    const auto name=std::string(lunatic ? "lunatic-" : "normal-")+(character ? "marisa-" : "reimu-")+(shooting ? "shot-" : "idle-")+std::to_string(checkpoint);
                    const auto path=elly_screenshots+"/"+name+".bmp";write_bmp(path,scene.frame());
                    std::cout<<"MAIN Elly fixture="<<name<<" frame="<<state.frames()<<" phase="<<+boss.phase<<" clock="<<boss.phase_frame<<" group="<<+elly.pattern_group<<" scythe="<<+elly.scythe.mode<<" flag="<<+elly.scythe.flag<<" hit="<<+elly.player_hit<<" offset="<<scene.dialog_offset()<<" hp="<<boss.hp<<" pending="<<state.score().score_delta<<" ring="<<state.random_cursor()<<" screenshot="<<path<<'\n';
                }
                if(state.next_stage_requested()) break;
            }
            for(bool capture:seen) require_view(capture,"natural Elly fixture missed a progression checkpoint");
            const auto& state=scene.main_state();
            require_view(bonuses==1 && fades==1 && next==1 && frozen>100,"Elly dialog/departure consumers differ");
            require_view(shooting || ray_frames>100,"Elly timeout did not exercise the scythe");
            require_view(state.frames()-clear_frame==488 && scene.resident().stage==3 && scene.resident().stage_ascii=='3' && scene.resident().resource_stage==2,"Elly departure/resident stage differs");
            require_view(scene.generation()==generation && state.clear_bonus(),"Elly clear restarted MAIN or omitted bonus");
            require_view(state.overlay().callback==th04::portable::transition::Callback::none && !state.bonus_text_visible(),"Elly final leave retained bonus text");
            const auto actors=actor_stamp();const auto random=state.random_cursor();const auto pending=state.score().score_delta;
            const auto process=scene.process_random_state(),stopped=state.frames();
            for(unsigned i=0;i<3;++i) scene.advance(shot::input_shot|player::left,false,false);
            require_view(state.frames()==stopped && actor_stamp()==actors && state.random_cursor()==random && state.score().score_delta==pending && scene.process_random_state()==process,"pending Stage4 request repeated simulation");
            std::cout<<"MAIN Elly stopped character="<<character<<" rank="<<(lunatic ? "Lunatic" : "Normal")<<" shooting="<<shooting<<" frames="<<stopped<<" frozen_ticks="<<frozen<<" ray_frames="<<ray_frames<<" generation="<<generation<<" departure_frames="<<stopped-clear_frame<<" awarded="<<state.clear_bonus()->awarded<<" pending="<<pending<<" progression=stage4_resources_pending\n";
        }
    }
    if (!stage4_screenshots.empty()) {
        for(unsigned lunatic=0;lunatic<2;++lunatic) for(unsigned character=0;character<2;++character) for(unsigned shooting=0;shooting<2;++shooting) {
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&main_assets,gameplay::Mode::actor_control);
            scene.enable_stage4();
            if(lunatic) {
                scene.input(menu::Input::up);scene.input(menu::Input::up);
                scene.input(menu::Input::confirm);scene.input(menu::Input::down);scene.input(menu::Input::right);scene.input(menu::Input::right);
                scene.input(menu::Input::cancel);scene.input(menu::Input::down);scene.input(menu::Input::down);
            }
            scene.input(menu::Input::confirm);if(character) scene.input(menu::Input::right);
            scene.input(menu::Input::confirm);scene.input(menu::Input::confirm);
            std::array<bool,12> seen{};unsigned activations=0,awards=0,frozen=0,loads=0;
            const auto generation=scene.generation();
            for(unsigned tick=0;tick<85000 && !scene.stage4_dialog_complete();++tick) {
                const auto before=scene.main_state().frames();const auto random=scene.main_state().random_cursor();
                const auto process=scene.process_random_state();const bool blocked=scene.dialog_active();
                const auto previous=scene.main_state().midboss_state();
                std::uint16_t held=blocked ? (scene.dialog_status()==dialog::Status::press ? 0x1000 : 0) : shot::input_shot;
                if(!blocked && scene.resource_stage()==3) {
                    held=shooting ? shot::input_shot : 0;
                    // Recorded player inputs follow the actor; no injected hit,
                    // phase change, spawn or score enters these natural routes.
                    if(shooting && previous.active) {
                        const int dx=previous.position.current.x-scene.main_state().player().position().current.x;
                        if(dx>64) held|=player::right;else if(dx<-64) held|=player::left;
                    }
                }
                scene.advance(held,false,false);
                const auto& state=scene.main_state();if(scene.resource_stage()!=3) continue;
                const auto& actor=state.midboss_state();
                if(state.frames()==1 && !seen[0]) { ++loads;require_view(scene.stage4_resources_valid(),"Stage4 sprite/portrait bank invalid"); }
                if(!previous.active && actor.active) ++activations;
                if(state.frames()!=before) for(const auto& e:state.midboss_events()) if(e.type==th04::portable::midboss::EventType::item) {
                    require_view(e.value==(awards==0 ? 4u : 5u),"Stage4 encounter reward ordering");++awards;
                }
                if(blocked && scene.dialog_active()) {
                    require_view(state.frames()==before && state.random_cursor()==random && scene.process_random_state()==process,"Stage4 dialog advanced simulation/RNG");++frozen;
                }
                int checkpoint=-1;
                const bool first=actor.start_frame==2800;
                if(!seen[0] && state.frames()==1) checkpoint=0;
                else if(!seen[1] && state.frames()==1730) { require_view(!scene.carpet_active(),"carpet callback remained active after lighting");checkpoint=1; }
                else if(!seen[2] && first && actor.active && actor.phase==0 && actor.phase_frame==24) checkpoint=2;
                else if(!seen[3] && first && actor.active && actor.phase==1 && actor.phase_frame==16) checkpoint=3;
                else if(!seen[4] && first && actor.active && ((shooting && actor.phase==254 && actor.phase_frame==8) || (!shooting && actor.phase==1 && actor.phase_frame==128))) checkpoint=4;
                else if(!seen[5] && !first && !actor.active && actor.hp==1200) checkpoint=5;
                else if(!seen[6] && !first && actor.active && actor.phase==0 && actor.phase_frame==24) checkpoint=6;
                else if(!seen[7] && !first && actor.active && actor.phase==1 && actor.phase_frame==16) checkpoint=7;
                else if(!seen[8] && !first && actor.active && ((shooting && actor.phase==254 && actor.phase_frame==8) || (!shooting && actor.phase==1 && actor.phase_frame==128))) checkpoint=8;
                else if(!seen[9] && activations==2 && !actor.active && actor.hp==0) checkpoint=9;
                else if(!seen[10] && scene.dialog_active() && scene.boss_portrait_visible() && scene.dialog_status()==dialog::Status::release) checkpoint=10;
                else if(!seen[11] && scene.stage4_dialog_complete()) checkpoint=11;
                if(checkpoint>=0) {
                    seen[unsigned(checkpoint)]=true;scene.repaint();
                    if(checkpoint>=10) require_view(scene.stage4_battle_resources_valid(),"Stage4 dialog sprite append failed");
                    const auto name=std::string(lunatic ? "lunatic-" : "normal-")+(character ? "marisa-" : "reimu-")+(shooting ? "shot-" : "idle-")+std::to_string(checkpoint);
                    const auto path=stage4_screenshots+"/"+name+".bmp";write_bmp(path,scene.frame());
                    std::cout<<"MAIN Stage4 fixture="<<name<<" frame="<<state.frames()<<" start="<<actor.start_frame<<" active="<<actor.active<<" phase="<<+actor.phase<<" clock="<<actor.phase_frame<<" hp="<<actor.hp<<" ring="<<state.random_cursor()<<" awards="<<awards<<" screenshot="<<path<<'\n';
                }
            }
            for(bool capture:seen) require_view(capture,"natural Stage4 fixture missed a progression checkpoint");
            const auto& state=scene.main_state();require_view(activations==2 && loads==1 && frozen>100,"Stage4 lifecycle/dialog incomplete");
            require_view(shooting ? awards==2 : awards==0,"Stage4 defeat/timeout rewards differ");
            require_view(scene.generation()==generation && scene.resident().stage==3 && scene.resident().resource_stage==3,"Stage4 restarted MAIN or lost resource identity");
            const auto frame=state.frames();const auto random=state.random_cursor();const auto pending=state.score().score_delta;
            for(unsigned i=0;i<3;++i) scene.advance(shot::input_shot|player::left,false,false);
            require_view(state.frames()==frame && state.random_cursor()==random && state.score().score_delta==pending,"Stage4 frontier repeated simulation");
            std::cout<<"MAIN Stage4 stopped character="<<character<<" rank="<<(lunatic ? "Lunatic" : "Normal")<<" shooting="<<shooting<<" frames="<<frame<<" activations="<<activations<<" awards="<<awards<<" frozen_ticks="<<frozen<<" generation="<<generation<<" progression=npc_battle_pending\n";
        }
    }
    if(!reimu_screenshots.empty()) {
        for(unsigned lunatic=0;lunatic<2;++lunatic) for(unsigned shot_type=0;shot_type<2;++shot_type) for(unsigned shooting=0;shooting<2;++shooting) {
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&main_assets,gameplay::Mode::actor_control);
            scene.enable_reimu();
            if(lunatic) {
                scene.input(menu::Input::up);scene.input(menu::Input::up);
                scene.input(menu::Input::confirm);scene.input(menu::Input::down);scene.input(menu::Input::right);scene.input(menu::Input::right);
                scene.input(menu::Input::cancel);scene.input(menu::Input::down);scene.input(menu::Input::down);
            }
            scene.input(menu::Input::confirm);scene.input(menu::Input::right);scene.input(menu::Input::confirm);
            if(shot_type) scene.input(menu::Input::down);
            scene.input(menu::Input::confirm);
            const auto generation=scene.generation();std::array<bool,18> seen{};unsigned frozen=0,bonus=0,fades=0,next=0,orb_checks=0;
            for(unsigned tick=0;tick<150000;++tick) {
                const auto before=scene.main_state().frames();const auto random=scene.main_state().random_cursor();
                const auto process=scene.process_random_state();const bool blocked=scene.dialog_active();
                std::uint16_t held=blocked ? (scene.dialog_status()==dialog::Status::press ? 0x1000 : 0) : shot::input_shot;
                if(!blocked && scene.resource_stage()==3) {
                    held=shooting ? shot::input_shot : 0;
                    if(shooting && scene.main_state().boss_active()) {
                        const int dx=scene.main_state().boss_snapshot().position.current.x-scene.main_state().player().position().current.x;
                        if(dx>64) held|=player::right;else if(dx<-64) held|=player::left;
                    }
                }
                scene.advance(held,false,false);const auto& state=scene.main_state();
                if(scene.resource_stage()!=3 || !state.reimu_active()) continue;
                require_view(scene.stage4_battle_resources_valid(),"Reimu battle resources lost");
                const auto& npc=state.reimu()->snapshot();const auto& boss=npc.boss;
                if(blocked && scene.dialog_active()) {
                    require_view(state.frames()==before && state.random_cursor()==random && scene.process_random_state()==process,"Reimu dialog advanced simulation/RNG");++frozen;
                }
                if(state.frames()!=before) for(const auto& e:state.orange_events()) {
                    if(e.type==orange::EventType::stage_bonus) ++bonus;
                    if(e.type==orange::EventType::fade) { ++fades;require_view(boss.phase_frame==417,"Reimu fade did not start at416"); }
                    if(e.type==orange::EventType::next_stage) { ++next;require_view(boss.phase_frame==489,"Reimu departure did not complete frame488"); }
                    if(e.type==orange::EventType::hit && e.value==192 && e.count==192) ++orb_checks;
                }
                int checkpoint=-1;
                if(boss.phase<=12 && !seen[boss.phase]) checkpoint=boss.phase;
                else if(!seen[13] && boss.phase==254 && boss.phase_frame==8) checkpoint=13;
                else if(!seen[14] && scene.post_dialog() && scene.dialog_active() && scene.boss_portrait_visible() && scene.dialog_status()==dialog::Status::release) checkpoint=14;
                else if(!seen[15] && state.clear_bonus() && state.bonus_text_visible()) checkpoint=15;
                else if(!seen[16] && scene.post_dialog_complete() && boss.phase_frame==417) checkpoint=16;
                else if(!seen[17] && state.next_stage_requested()) checkpoint=17;
                if(checkpoint>=0) {
                    seen[unsigned(checkpoint)]=true;scene.repaint();
                    const auto name=std::string(lunatic ? "lunatic-" : "normal-")+(shot_type ? "b-" : "a-")+(shooting ? "shot-" : "idle-")+std::to_string(checkpoint);
                    const auto path=reimu_screenshots+"/"+name+".bmp";write_bmp(path,scene.frame());
                    unsigned orbs=0;for(const auto& q:npc.orbs) orbs+=q.flag!=0;
                    std::cout<<"MAIN Reimu fixture="<<name<<" frame="<<state.frames()<<" phase="<<+boss.phase<<" clock="<<boss.phase_frame<<" hp="<<boss.hp<<" orbs="<<orbs<<" pending="<<state.score().score_delta<<" ring="<<state.random_cursor()<<" screenshot="<<path<<'\n';
                }
                if(state.next_stage_requested()) break;
            }
            const auto& state=scene.main_state();
            for(unsigned i:{0u,1u,2u,13u,14u,15u,16u,17u}) require_view(seen[i],"natural Reimu route missed a required checkpoint");
            if(!shooting) for(unsigned i=0;i<=12;++i) require_view(seen[i],"idle Reimu route skipped an attack phase");
            require_view(bonus==1 && fades==1 && next==1 && frozen>100 && scene.post_dialog_complete(),"Reimu clear/dialog/departure lifecycle incomplete");
            require_view(scene.generation()==generation && scene.resident().stage==4 && scene.resident().resource_stage==3,"Reimu departure lost MAIN or resource identity");
            const auto frame=state.frames();const auto random=state.random_cursor();const auto pending=state.score().score_delta;
            for(unsigned i=0;i<3;++i) scene.advance(shot::input_shot|player::left,false,false);
            require_view(state.frames()==frame && state.random_cursor()==random && state.score().score_delta==pending,"Stage5 frontier repeated simulation");
            std::cout<<"MAIN Reimu stopped rank="<<(lunatic ? "Lunatic" : "Normal")<<" shot_type="<<shot_type<<" shooting="<<shooting<<" frames="<<frame<<" frozen_ticks="<<frozen<<" orb_checks="<<orb_checks<<" generation="<<generation<<" progression=stage5_pending\n";
        }
    }
    if(!marisa_screenshots.empty()) {
        for(unsigned lunatic=0;lunatic<2;++lunatic) for(unsigned shot_type=0;shot_type<2;++shot_type) for(unsigned shooting=0;shooting<2;++shooting) {
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&main_assets,gameplay::Mode::actor_control);
            scene.enable_marisa();
            if(lunatic) {
                scene.input(menu::Input::up);scene.input(menu::Input::up);
                scene.input(menu::Input::confirm);scene.input(menu::Input::down);scene.input(menu::Input::right);scene.input(menu::Input::right);
                scene.input(menu::Input::cancel);scene.input(menu::Input::down);scene.input(menu::Input::down);
            }
            scene.input(menu::Input::confirm);scene.input(menu::Input::confirm);
            if(shot_type) scene.input(menu::Input::down);
            scene.input(menu::Input::confirm);
            const auto generation=scene.generation();std::array<bool,21> seen{};unsigned frozen=0,bonus=0,fades=0,next=0,bit_checks=0;
            for(unsigned tick=0;tick<150000;++tick) {
                const auto before=scene.main_state().frames();const auto random=scene.main_state().random_cursor();
                const auto process=scene.process_random_state();const bool blocked=scene.dialog_active();
                std::uint16_t held=blocked ? (scene.dialog_status()==dialog::Status::press ? 0x1000 : 0) : shot::input_shot;
                if(!blocked && scene.resource_stage()==3) {
                    held=shooting ? shot::input_shot : 0;
                    if(shooting && scene.main_state().boss_active()) {
                        const int dx=scene.main_state().boss_snapshot().position.current.x-scene.main_state().player().position().current.x;
                        if(dx>64) held|=player::right;else if(dx<-64) held|=player::left;
                    }
                }
                scene.advance(held,false,false);const auto& state=scene.main_state();
                if(scene.resource_stage()!=3 || !state.marisa_active()) continue;
                require_view(scene.stage4_battle_resources_valid(),"Marisa battle resources lost");
                const auto& npc=state.marisa()->snapshot();const auto& boss=npc.boss;
                if(blocked && scene.dialog_active()) {
                    require_view(state.frames()==before && state.random_cursor()==random && scene.process_random_state()==process,"Marisa dialog advanced simulation/RNG");++frozen;
                }
                if(state.frames()!=before) for(const auto& e:state.orange_events()) {
                    if(e.type==orange::EventType::stage_bonus) ++bonus;
                    if(e.type==orange::EventType::fade) { ++fades;require_view(boss.phase_frame==417,"Marisa fade did not start at416"); }
                    if(e.type==orange::EventType::next_stage) { ++next;require_view(boss.phase_frame==489,"Marisa departure did not complete frame488"); }
                    if(e.type==orange::EventType::hit && e.value==192 && e.count==192) ++bit_checks;
                }
                int checkpoint=-1;
                if(boss.phase<=3 && !seen[boss.phase]) checkpoint=boss.phase;
                else if(!seen[4] && boss.phase==254 && boss.phase_frame==8) checkpoint=4;
                else if(!seen[5] && scene.post_dialog() && scene.dialog_active() && scene.boss_portrait_visible() && scene.dialog_status()==dialog::Status::release) checkpoint=5;
                else if(!seen[6] && state.clear_bonus() && state.bonus_text_visible()) checkpoint=6;
                else if(!seen[7] && scene.post_dialog_complete() && boss.phase_frame==417) checkpoint=7;
                else if(!seen[8] && state.next_stage_requested()) checkpoint=8;
                else if(boss.phase==2) {
                    const unsigned attack=boss.mode<=7 ? boss.mode : (boss.mode==10 ? 8 : (boss.mode==11 ? 9 : 10));
                    if(attack<10 && !seen[9+attack]) checkpoint=int(9+attack);
                    else if(npc.alive==4 && !seen[19]) checkpoint=19;
                    else if(npc.alive==0 && !seen[20]) checkpoint=20;
                }
                if(checkpoint>=0) {
                    seen[unsigned(checkpoint)]=true;scene.repaint();
                    const auto name=std::string(lunatic ? "lunatic-" : "normal-")+(shot_type ? "b-" : "a-")+(shooting ? "shot-" : "idle-")+std::to_string(checkpoint);
                    const auto path=marisa_screenshots+"/"+name+".bmp";write_bmp(path,scene.frame());
                    unsigned bits=0;for(const auto& q:npc.bits) bits+=q.flag!=0;
                    std::cout<<"MAIN Marisa fixture="<<name<<" frame="<<state.frames()<<" phase="<<+boss.phase<<" clock="<<boss.phase_frame<<" hp="<<boss.hp<<" mode="<<+boss.mode<<" alive="<<+npc.alive<<" bits="<<bits<<" pending="<<state.score().score_delta<<" ring="<<state.random_cursor()<<" screenshot="<<path<<'\n';
                }
                if(state.next_stage_requested()) break;
            }
            const auto& state=scene.main_state();
            for(unsigned i:{0u,1u,2u,3u,4u,5u,6u,7u,8u}) require_view(seen[i],"natural Marisa route missed a required checkpoint");
            if(!shooting) require_view(seen[19] && seen[20],"idle Marisa route missed bit ownership transitions");
            require_view(bonus==1 && fades==1 && next==1 && frozen>100 && scene.post_dialog_complete(),"Marisa clear/dialog/departure lifecycle incomplete");
            require_view(scene.generation()==generation && scene.resident().stage==4 && scene.resident().resource_stage==3,"Marisa departure lost MAIN or resource identity");
            const auto frame=state.frames();const auto random=state.random_cursor();const auto pending=state.score().score_delta;
            for(unsigned i=0;i<3;++i) scene.advance(shot::input_shot|player::left,false,false);
            require_view(state.frames()==frame && state.random_cursor()==random && state.score().score_delta==pending,"Stage5 frontier repeated simulation");
            std::cout<<"MAIN Marisa stopped rank="<<(lunatic ? "Lunatic" : "Normal")<<" shot_type="<<shot_type<<" shooting="<<shooting<<" frames="<<frame<<" frozen_ticks="<<frozen<<" bit_checks="<<bit_checks<<" generation="<<generation<<" progression=stage5_pending\n";
        }
    }
    if(!stage5_screenshots.empty()) {
        for(unsigned character=0;character<2;++character) for(bool lunatic:{false,true}) for(unsigned shot_type=0;shot_type<2;++shot_type) for(bool shooting:{false,true}) {
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&main_assets,gameplay::Mode::actor_control);scene.enable_stage5();
            if(lunatic) {
                scene.input(menu::Input::up);scene.input(menu::Input::up);
                scene.input(menu::Input::confirm);scene.input(menu::Input::down);scene.input(menu::Input::right);scene.input(menu::Input::right);
                scene.input(menu::Input::cancel);scene.input(menu::Input::down);scene.input(menu::Input::down);
            }
            scene.input(menu::Input::confirm);if(character)scene.input(menu::Input::right);scene.input(menu::Input::confirm);
            if(shot_type)scene.input(menu::Input::down);
            scene.input(menu::Input::confirm);
            const auto generation=scene.generation();std::array<bool,7> seen{};unsigned loads=0,frozen=0,stars_updated=0,enemy_frames=0,bullet_frames=0;
            for(unsigned tick=0;tick<200000 && !scene.stage5_dialog_complete();++tick) {
                const auto before=scene.main_state().frames();const auto random=scene.main_state().random_cursor();const auto process=scene.process_random_state();
                const bool blocked=scene.dialog_active();
                std::uint16_t held=blocked ? (scene.dialog_status()==dialog::Status::press ? 0x1000 : 0) : shot::input_shot;
                if(!blocked && scene.resource_stage()==4) held=shooting ? shot::input_shot : 0;
                if(!blocked && scene.resource_stage()<4 && scene.main_state().boss_active()) {
                    const int dx=scene.main_state().boss_snapshot().position.current.x-scene.main_state().player().position().current.x;
                    if(dx>64)held|=player::right;else if(dx<-64)held|=player::left;
                }
                scene.advance(held,false,false);const auto& state=scene.main_state();if(scene.resource_stage()!=4)continue;
                require_view(state.stage5_setup() && !state.boss_active() && !state.midboss_state().active && state.midboss_draws().empty() && state.midboss_events().empty(),"Stage5 dispatched a preceding boss callback");
                require_view(state.midboss_state().start_frame==60000 && state.midboss_state().hp==0 && scene.generation()==generation,"Stage5 setup/session ownership");
                if(state.frames()==1 && !seen[0]) {++loads;require_view(scene.stage5_resources_valid(),"Stage5 bank retained preceding sprites");}
                if(blocked && scene.dialog_active()) {
                    require_view(state.frames()==before && state.random_cursor()==random && scene.process_random_state()==process,"Stage5 dialog advanced simulation/RNG");++frozen;
                }
                const auto& centers=scene.stage5_stars().centers;
                constexpr int initial[]{5120,640,3040};
                for(unsigned i=0;i<3;++i) require_view(centers[i]==(initial[i]+int(state.frames()%100)*64)%6400,"Stage5 stars advanced outside completed gameplay frames");
                if(!blocked && state.frames()!=before)++stars_updated;
                if(std::any_of(state.enemies().snapshot().entities.begin(),state.enemies().snapshot().entities.end(),[](const auto& e){return e.flag!=0;}))++enemy_frames;
                if(std::any_of(state.bullets().snapshot().entities.begin(),state.bullets().snapshot().entities.end(),[](const auto& e){return e.flag!=0;}))++bullet_frames;
                int checkpoint=-1;
                if(state.frames()==1 && !seen[0])checkpoint=0;
                else if(state.frames()==100 && !seen[1])checkpoint=1;
                else if(state.frames()==400 && !seen[2])checkpoint=2;
                else if(state.frames()==800 && !seen[3])checkpoint=3;
                else if(!seen[4] && scene.dialog_active() && scene.dialog_glyphs() && !scene.boss_portrait_visible() && scene.dialog_status()==dialog::Status::press)checkpoint=4;
                else if(!seen[5] && scene.dialog_active() && scene.boss_portrait_visible() && scene.dialog_status()==dialog::Status::release)checkpoint=5;
                else if(!seen[6] && scene.stage5_dialog_complete())checkpoint=6;
                if(checkpoint>=0) {
                    seen[unsigned(checkpoint)]=true;
                    if(checkpoint==6)require_view(scene.stage5_battle_resources_valid(),"Stage5 dialogue omitted the nine battle sprites");
                    scene.repaint();const auto name=std::string(lunatic ? "lunatic-" : "normal-")+(character ? "marisa-" : "reimu-")+(shot_type ? "b-" : "a-")+(shooting ? "shot-" : "idle-")+std::to_string(checkpoint);
                    const auto path=stage5_screenshots+"/"+name+".bmp";write_bmp(path,scene.frame());
                    std::cout<<"MAIN Stage5 fixture="<<name<<" frame="<<state.frames()<<" stars="<<centers[0]<<','<<centers[1]<<','<<centers[2]<<" glyphs="<<scene.dialog_glyphs()<<" offset="<<scene.dialog_offset()<<" pending="<<state.score().score_delta<<" ring="<<state.random_cursor()<<" rng="<<scene.process_random_state()<<" screenshot="<<path<<'\n';
                }
            }
            for(auto c:seen) require_view(c,"Stage5 route missed a required checkpoint");
            require_view(loads==1 && frozen>100 && enemy_frames && bullet_frames && stars_updated>800 && scene.stage5_dialog_complete(),"Stage5 waves/dialog lifecycle incomplete");
            const auto& state=scene.main_state();const auto frames=state.frames(),pending=state.score().score_delta,process=scene.process_random_state();const auto ring=state.random_cursor();const auto centers=scene.stage5_stars().centers;
            for(unsigned i=0;i<4;++i)scene.advance(shot::input_shot|player::left,false,false);
            require_view(state.frames()==frames && state.score().score_delta==pending && state.random_cursor()==ring && scene.process_random_state()==process && scene.stage5_stars().centers==centers,"Stage5 unimplemented battle frontier repeated simulation");
            require_view(scene.resident().stage==4 && scene.resident().resource_stage==4 && scene.generation()==generation,"Stage5 resource publication restarted MAIN");
            std::cout<<"MAIN Stage5 stopped character="<<character<<" rank="<<(lunatic ? "Lunatic" : "Normal")<<" shot_type="<<shot_type<<" shooting="<<shooting<<" frames="<<frames<<" frozen_ticks="<<frozen<<" star_updates="<<stars_updated<<" generation="<<generation<<" progression=yuuka5_battle_pending\n";
        }
    }
    if(!yuuka5_screenshots.empty() || !stage6_screenshots.empty() || !ending_screenshots.empty()) {
        const bool sixth_route=!stage6_screenshots.empty() || !ending_screenshots.empty();
        // These inputs traverse the preceding stages and dialogue normally.
        // No seeded boss phase, forced HP, synthetic score or stage skip.
        for(unsigned character=0;character<2;++character) for(unsigned difficulty:{0u,1u,3u}) for(unsigned shot_type=0;shot_type<2;++shot_type) for(bool shooting:{false,true}) {
            if(difficulty==0 && ending_screenshots.empty() && (sixth_route || shot_type || !shooting)) continue;
            const auto prefix=std::string(difficulty==0 ? "easy-" : (difficulty==3 ? "lunatic-" : "normal-"))+(character ? "marisa-" : "reimu-")+(shot_type ? "b-" : "a-")+(shooting ? "shot-" : "idle-");
            std::optional<MainAssets> registration_assets;
            if(!registration_checks.empty() && !ending_screenshots.empty()) {
                registration_assets=main_assets;
                registration_assets->save_directory=(std::filesystem::path(registration_checks)/prefix).string();
            }
            FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,
                registration_assets ? &*registration_assets : &main_assets,gameplay::Mode::actor_control);
            if(registration_assets)scene.enable_registration();
            scene.enable_yuuka5();if(sixth_route)scene.enable_stage6();
            if(difficulty!=1) {
                for(unsigned i=0;i<3;++i)scene.input(menu::Input::down);
                scene.input(menu::Input::confirm);
                scene.input(menu::Input::down);
                if(difficulty==0) scene.input(menu::Input::left);
                else {scene.input(menu::Input::right);scene.input(menu::Input::right);}
                scene.input(menu::Input::cancel);scene.input(menu::Input::down);scene.input(menu::Input::down);
            }
            scene.input(menu::Input::confirm);if(character)scene.input(menu::Input::right);scene.input(menu::Input::confirm);
            if(shot_type)scene.input(menu::Input::down);
            scene.input(menu::Input::confirm);
            require_view(unsigned(scene.resident().playchar)==character && unsigned(scene.resident().shot_type)==shot_type,"route menu did not select its declared character/shot");
            const auto generation=scene.generation();std::vector<std::string> seen;
            unsigned battle=0,frozen=0,hits=0,hit_clears=0,laser_frames=0,bonuses=0,fades=0,next=0;bool last_hit=false;
            const auto captured=[&](const std::string& name) {return std::find(seen.begin(),seen.end(),name)!=seen.end();};
            const auto capture=[&](const std::string& tag) {
                if(captured(tag))return;
                seen.push_back(tag);
                if(sixth_route)return; // Retain Stage5 route invariants without duplicate BMPs.
                const auto& state=scene.main_state();const auto& y=state.yuuka5()->snapshot();
                const auto frames=state.frames(),process=scene.process_random_state();const auto ring=state.random_cursor();
                const auto centers=scene.stage5_stars().centers;const auto clock=y.boss.phase_frame;const auto age=y.boss.big.age;
                const auto beam_clock=state.thick_lasers().snapshot().beams[0].phase_frame;
                scene.repaint();scene.repaint();
                require_view(state.frames()==frames && scene.process_random_state()==process && state.random_cursor()==ring && scene.stage5_stars().centers==centers && y.boss.phase_frame==clock && y.boss.big.age==age && state.thick_lasers().snapshot().beams[0].phase_frame==beam_clock,"Yuuka5 repaint advanced simulation");
                const auto name=prefix+tag,path=yuuka5_screenshots+"/"+name+".bmp";write_bmp(path,scene.frame());
                std::cout<<"MAIN Yuuka5 fixture="<<name<<" frame="<<frames<<" phase="<<+y.boss.phase<<" clock="<<clock<<" mode="<<+y.boss.mode<<" move="<<+y.move_state<<" hp="<<y.boss.hp<<" sprite="<<+y.boss.sprite<<" hit="<<+state.thick_lasers().snapshot().player_hit<<" bullets_hit="<<state.bullets().snapshot().player_hit<<" stars="<<centers[0]<<','<<centers[1]<<','<<centers[2]<<" ring="<<ring<<" rng="<<process<<" offset="<<scene.dialog_offset()<<" score="<<state.awarded_score_units()<<" screenshot="<<path<<'\n';
            };
            for(unsigned tick=0;tick<300000;++tick) {
                const auto& old=scene.main_state();const auto before=old.frames(),process=scene.process_random_state();const auto ring=old.random_cursor();
                const bool blocked=scene.dialog_active();const bool was_yuuka=old.yuuka5_active();const auto centers=scene.resource_stage()==4 ? scene.stage5_stars().centers : std::array<std::int16_t,3>{};
                std::uint16_t held=blocked ? (scene.dialog_status()==dialog::Status::press ? 0x1000 : 0) : shot::input_shot;
                if(!blocked && was_yuuka)held=shooting ? shot::input_shot : 0;
                if(!blocked && old.boss_active() && (scene.resource_stage()<4 || shooting)) {
                    const int dx=old.boss_snapshot().position.current.x-old.player().position().current.x;
                    if(dx>64)held|=player::right;else if(dx<-64)held|=player::left;
                }
                scene.advance(held,false,false);const auto& state=scene.main_state();
                if(!state.yuuka5_active())continue;
                require_view(scene.resource_stage()==4 && scene.stage5_battle_resources_valid() && !state.midboss_state().active && scene.generation()==generation,"Yuuka5 resource/actor ownership");
                const auto& y=state.yuuka5()->snapshot();const auto& beams=state.thick_lasers().snapshot();
                require_view(y.stage_vm_disabled && y.midboss_frames_until==0,"Yuuka5 entrance retained STD callback");
                if(blocked && scene.dialog_active()) {
                    require_view(state.frames()==before && state.random_cursor()==ring && scene.process_random_state()==process && scene.stage5_stars().centers==centers,"Yuuka5 blocked dialogue advanced simulation/RNG");++frozen;
                }
                if(was_yuuka && state.frames()!=before && !scene.post_dialog()) {
                    ++battle;require_view(beams.player_hit<=1 && bool(beams.player_hit)==state.bullets().snapshot().player_hit,"Yuuka5 shared player-hit latch diverged");
                    if(beams.player_hit)++hits;
                    if(last_hit && !beams.player_hit)++hit_clears;
                    last_hit=beams.player_hit!=0;
                    if(y.boss.phase>=1 && y.boss.phase<254 && old.frames()!=before)
                        require_view(scene.stage5_stars().centers==centers,"Yuuka5 battle advanced frozen star centers");
                }
                if(!scene.dialog_active()) {
                    for(const auto& e:state.orange_events()) {
                        if(e.type==orange::EventType::stage_bonus)++bonuses;
                        if(e.type==orange::EventType::fade)++fades;
                        if(e.type==orange::EventType::next_stage)++next;
                    }
                }
                capture("phase-"+std::to_string(y.boss.phase));
                if(y.boss.phase>=2 && y.boss.phase<254)capture("move-"+std::to_string(y.move_state));
                for(const auto& b:beams.beams)if(b.flag) {++laser_frames;capture(b.flag==1 ? "laser-line" : "laser-wide");}
                if(y.boss.phase==254)capture("death-"+std::to_string(y.boss.sprite));
                if(scene.post_dialog() && scene.dialog_active() && scene.dialog_glyphs() && scene.dialog_status()==dialog::Status::press)capture("post-text");
                if(state.clear_bonus())capture("bonus");
                if(scene.post_dialog_complete() && y.boss.phase_frame==417)capture("fade");
                if(state.next_stage_requested() || state.bad_ending_requested())break;
            }
            const auto& state=scene.main_state();
            for(const auto* tag:{"phase-0","phase-1","phase-2","phase-13","phase-16","phase-17","phase-18","phase-254","phase-255","move-1","move-2","move-3","laser-line","laser-wide","death-4","death-11","post-text"})
                require_view(captured(tag),"Yuuka5 route missed a required battle checkpoint");
            require_view(battle>1000 && frozen>100 && hits && hit_clears && laser_frames,"Yuuka5 actor/dialog/contact lifecycle incomplete");
            if(difficulty==0) require_view(state.bad_ending_requested() && !state.next_stage_requested() && !state.clear_bonus() && bonuses==0 && fades==0 && next==0 && scene.resident().stage==4,"Easy followed normal stage-clear departure");
            else require_view(state.next_stage_requested() && !state.bad_ending_requested() && state.clear_bonus() && bonuses==1 && fades==1 && next==1 && scene.resident().stage==5 && scene.resident().resource_stage==4,"Yuuka5 did not request actual Stage6 resources");
            capture(difficulty==0 ? "bad-ending-pending" : "stage6-pending");
            if(sixth_route && difficulty!=0) {
                std::array<bool,7> checkpoints{};unsigned loads=0,blocked_ticks=0,enemy_frames=0,bullet_frames=0;
                // The first tick replaces resources and resets actors inside
                // this same MAIN process. Reset consumes353 process LCG draws.
                th04::portable::rng::Lcg32 expected_random(scene.process_random_state());
                for(unsigned i=0;i<353;++i)expected_random.next15();
                for(unsigned tick=0;tick<30000 && !checkpoints[6];++tick) {
                    const bool blocked=scene.dialog_active();const auto before=scene.main_state().frames();
                    const auto rng=scene.process_random_state();const auto ring=scene.main_state().random_cursor();
                    const auto held=blocked ? (scene.dialog_status()==dialog::Status::press ? 0x1000u : 0u) : (shooting ? shot::input_shot : 0u);
                    scene.advance(static_cast<std::uint16_t>(held),false,false);const auto& current=scene.main_state();
                    if(!loads) {
                        require_view(scene.resource_stage()==5 && scene.stage6_resources_valid() && current.frames()==1 && scene.process_random_state()==expected_random.state(),"Stage6 resource/reset/process-LCG handoff failed");++loads;
                    }
                    require_view(scene.resident().stage==5 && scene.resident().resource_stage==5 && scene.generation()==generation && (!current.boss_active() || current.yuuka6_active()) && !current.yuuka5_active() && !current.midboss_state().active && current.midboss_draws().empty(),"Stage6 dispatched a stale boss/midboss callback");
                    if(blocked && scene.dialog_active()) {
                        require_view(current.frames()==before && scene.process_random_state()==rng && current.random_cursor()==ring,"Stage6 blocking dialog repeated simulation/RNG");++blocked_ticks;
                    }
                    if(std::any_of(current.enemies().snapshot().entities.begin(),current.enemies().snapshot().entities.end(),[](const auto& e){return e.flag!=0;}))++enemy_frames;
                    if(std::any_of(current.bullets().snapshot().entities.begin(),current.bullets().snapshot().entities.end(),[](const auto& e){return e.flag!=0;}))++bullet_frames;
                    int at=-1;
                    for(unsigned i=0;i<4;++i) if(current.frames()==std::array<unsigned,4>{1,100,400,800}[i] && !checkpoints[i])at=int(i);
                    if(at<0 && !checkpoints[4] && scene.dialog_active() && scene.dialog_glyphs() && !scene.boss_portrait_visible() && scene.dialog_status()==dialog::Status::press)at=4;
                    if(at<0 && !checkpoints[5] && scene.dialog_active() && scene.boss_portrait_visible() && scene.dialog_status()==dialog::Status::release)at=5;
                    if(at<0 && !checkpoints[6] && scene.stage6_dialog_complete())at=6;
                    if(at>=0) {
                        checkpoints[unsigned(at)]=true;if(at==6)require_view(scene.stage6_battle_resources_valid() && current.yuuka6_active() && !current.stage6_battle_pending(),"Stage6 dialog omitted its final boss/battle bank");
                        const auto clock=current.frames(),process=scene.process_random_state();const auto cursor=current.random_cursor();
                        scene.repaint();const auto once=scene.frame().pixels;scene.repaint();
                        require_view(scene.frame().pixels==once && current.frames()==clock && scene.process_random_state()==process && current.random_cursor()==cursor,"Stage6 repaint changed simulation/pixels");
                        const auto name=prefix+std::to_string(at),path=stage6_screenshots+"/"+name+".bmp";if(!stage6_screenshots.empty())write_bmp(path,scene.frame());
                        if(!stage6_screenshots.empty())std::cout<<"MAIN Stage6 fixture="<<name<<" frame="<<clock<<" glyphs="<<scene.dialog_glyphs()<<" offset="<<scene.dialog_offset()<<" pending="<<current.score().score_delta<<" ring="<<cursor<<" rng="<<process<<" score="<<current.awarded_score_units()<<" screenshot="<<path<<'\n';
                    }
                }
                for(auto observed:checkpoints)require_view(observed,"Stage6 route missed a required checkpoint");
                require_view(loads==1 && blocked_ticks>100 && enemy_frames && bullet_frames && scene.stage6_dialog_complete(),"Stage6 STD/dialog lifecycle incomplete");
                std::vector<std::string> final_captures;
                unsigned final_ticks=0,final_hits=0,final_hit_clears=0,cross_frames=0,circle_frames=0,mirror_frames=0,red_frames=0,wide_frames=0,all_clear_awards=0;
                bool final_last_hit=false;
                const auto capture_final=[&](const std::string& tag) {
                    if(std::find(final_captures.begin(),final_captures.end(),tag)!=final_captures.end())return;
                    final_captures.push_back(tag);
                    const auto& current=scene.main_state();const auto boss=current.yuuka6()->snapshot();
                    const auto bg=current.yuuka6_background().state();const auto board=current.yuuka6_background().checkerboard().state();
                    const auto fg=current.yuuka6_foreground().state();const auto custom=current.yuuka6_entities().snapshot();
                    const auto beams=current.thick_lasers().snapshot();
                    const auto frames=current.frames(),process=scene.process_random_state();const auto ring=current.random_cursor();
                    scene.repaint();const auto once=scene.frame().pixels;scene.repaint();
                    const auto& after=current.yuuka6()->snapshot();const auto& after_bg=current.yuuka6_background().state();
                    const auto& after_board=current.yuuka6_background().checkerboard().state();const auto& after_fg=current.yuuka6_foreground().state();
                    require_view(scene.frame().pixels==once && current.frames()==frames && scene.process_random_state()==process && current.random_cursor()==ring &&
                        after.boss.phase==boss.boss.phase && after.boss.phase_frame==boss.boss.phase_frame && after.boss.big.age==boss.boss.big.age &&
                        after.boss.damage==boss.boss.damage && after.mirror_damage==boss.mirror_damage &&
                        after_fg.body_flash==fg.body_flash && after_fg.mirror_flash==fg.mirror_flash &&
                        after_bg.state==bg.state && after_bg.fade==bg.fade && after_bg.palette_zero==bg.palette_zero &&
                        after_board.segment==board.segment && after_board.bottom==board.bottom && after_board.top==board.top,"Yuuka6 repaint repeated animation/palette/checker/RNG work");
                    for(unsigned i=0;i<bg.shapes.size();++i) {
                        const auto& a=after_bg.shapes[i];const auto& b=bg.shapes[i];
                        require_view(a.position.x==b.position.x && a.position.y==b.position.y && a.angle==b.angle && a.speed==b.speed,"Yuuka6 repaint moved background particles");
                    }
                    for(unsigned i=0;i<custom.slots.size();++i) {
                        const auto& a=current.yuuka6_entities().snapshot().slots[i];const auto& b=custom.slots[i];
                        require_view(a.flag==b.flag && a.age==b.age && a.hp==b.hp && a.damage==b.damage && a.filled_radius==b.filled_radius && a.ring_distance==b.ring_distance,"Yuuka6 repaint aged custom entities");
                    }
                    for(unsigned i=0;i<beams.beams.size();++i)require_view(current.thick_lasers().snapshot().beams[i].phase_frame==beams.beams[i].phase_frame,"Yuuka6 repaint advanced lasers");
                    const auto name=prefix+tag,path=stage6_screenshots+"/"+name+".bmp";if(!stage6_screenshots.empty())write_bmp(path,scene.frame());
                    if(!stage6_screenshots.empty())std::cout<<"MAIN Stage6 battle fixture="<<name<<" frame="<<frames<<" phase="<<+boss.boss.phase<<" clock="<<boss.boss.phase_frame<<" hp="<<boss.boss.hp<<" sprite="<<+boss.boss.sprite<<" mirror="<<+boss.mirror_state<<" bg="<<+bg.state<<" fade="<<+bg.fade<<" hit="<<+beams.player_hit<<" ring="<<ring<<" rng="<<process<<" pending="<<current.score().score_delta<<" score="<<current.awarded_score_units()<<" screenshot="<<path<<'\n';
                };
                capture_final("phase-0");
                // Continue ordinary input through every final-boss phase. The
                // idle route checks timeouts; the shot route uses real hitboxes.
                for(unsigned tick=0;tick<100000 && !scene.main_state().good_ending_requested();++tick) {
                    const auto& before=scene.main_state();
                    std::uint16_t held=shooting ? shot::input_shot : 0;
                    if(shooting) {
                        const int dx=before.boss_snapshot().position.current.x-before.player().position().current.x;
                        if(dx>64)held|=player::right;else if(dx<-64)held|=player::left;
                    }
                    scene.advance(held,false,false);const auto& current=scene.main_state();++final_ticks;
                    require_view(current.yuuka6_active() && scene.stage6_battle_resources_valid() && !scene.dialog_active() && !scene.post_dialog() && !current.next_stage_requested() && !current.bad_ending_requested(),"Yuuka6 used a preceding-stage dialogue/departure");
                    const auto& y=current.yuuka6()->snapshot();const auto& beams=current.thick_lasers().snapshot();
                    require_view(y.stage_vm_disabled && y.midboss_frames_until==0 && beams.player_hit<=1 && bool(beams.player_hit)==current.bullets().snapshot().player_hit,"Yuuka6 callback/contact ownership diverged");
                    if(beams.player_hit)++final_hits;
                    if(final_last_hit && !beams.player_hit)++final_hit_clears;
                    final_last_hit=beams.player_hit!=0;
                    for(const auto& e:current.orange_events())if(e.type==orange::EventType::stage_bonus)++all_clear_awards;
                    if(y.mirror_state==2)++mirror_frames;
                    if(std::any_of(current.yuuka6_foreground().draws().begin(),current.yuuka6_foreground().draws().end(),[](const auto& d){return d.kind==th04::portable::yuuka6::DrawKind::red_sprite;}))++red_frames;
                    const auto& slots=current.yuuka6_entities().snapshot().slots;
                    if(std::any_of(slots.begin(),slots.begin()+31,[](const auto& e){return e.flag!=0;})){++cross_frames;capture_final("crosses");}
                    if(slots[31].flag){++circle_frames;capture_final("safety-circle");}
                    if(std::any_of(beams.beams.begin(),beams.beams.end(),[](const auto& b){return b.flag==2;})){++wide_frames;capture_final("laser-wide");}
                    capture_final("phase-"+std::to_string(y.boss.phase));
                    if(current.clear_bonus())capture_final("all-clear");
                }
                const auto final_observed=[&](const std::string& tag){return std::find(final_captures.begin(),final_captures.end(),tag)!=final_captures.end();};
                for(unsigned phase=0;phase<18;++phase)require_view(final_observed("phase-"+std::to_string(phase)),"Yuuka6 route missed a required ordinary phase");
                for(const auto* tag:{"phase-254","phase-255","crosses","safety-circle","laser-wide","all-clear"})require_view(final_observed(tag),"Yuuka6 route missed a required attack/clear checkpoint");
                const auto& current=scene.main_state();
                require_view(current.good_ending_requested() && current.boss_snapshot().phase_frame==416 && current.clear_bonus() && all_clear_awards==1 && mirror_frames && final_ticks>1000 && final_hits && final_hit_clears && (!shooting || red_frames),"Yuuka6 ordinary battle/all-clear lifecycle incomplete");
                capture_final("good-ending-pending");
                const auto clock=current.frames(),process=scene.process_random_state(),score=current.awarded_score_units();const auto ring=current.random_cursor();const auto offset=scene.dialog_offset();
                for(unsigned i=0;i<5;++i)scene.advance(shot::input_shot|player::left,false,false);
                require_view(current.frames()==clock && current.random_cursor()==ring && scene.process_random_state()==process && current.awarded_score_units()==score && scene.dialog_offset()==offset && !current.next_stage_requested() && !current.bad_ending_requested(),"Yuuka6 pending Ending advanced its frame tail");
                std::cout<<"MAIN Stage6 stopped fixture="<<prefix<<" frames="<<clock<<" blocked_ticks="<<blocked_ticks<<" enemy_frames="<<enemy_frames<<" bullet_frames="<<bullet_frames<<" battle="<<final_ticks<<" hits="<<final_hits<<" hit_clears="<<final_hit_clears<<" crosses="<<cross_frames<<" safety_circle="<<circle_frames<<" mirror="<<mirror_frames<<" red="<<red_frames<<" wide_lasers="<<wide_frames<<" all_clear="<<all_clear_awards<<" captures="<<final_captures.size()+checkpoints.size()<<" generation="<<generation<<" progression=good_ending_pending\n";
                if(!ending_screenshots.empty())continue_ending(scene,prefix);
                continue;
            }
            const auto frames=state.frames(),process=scene.process_random_state(),score=state.awarded_score_units();const auto ring=state.random_cursor();const auto centers=scene.stage5_stars().centers;
            for(unsigned i=0;i<5;++i)scene.advance(shot::input_shot|player::left,false,false);
            require_view(state.frames()==frames && scene.process_random_state()==process && state.random_cursor()==ring && state.awarded_score_units()==score && scene.stage5_stars().centers==centers,"Yuuka5 pending resource/Ending frontier advanced simulation");
            std::cout<<"MAIN Yuuka5 stopped fixture="<<prefix<<" frames="<<frames<<" battle="<<battle<<" frozen="<<frozen<<" hits="<<hits<<" hit_clears="<<hit_clears<<" lasers="<<laser_frames<<" bonus="<<bonuses<<" fades="<<fades<<" next="<<next<<" captures="<<seen.size()<<" generation="<<generation<<" progression="<<(difficulty==0 ? "bad_ending_pending" : "stage6_pending")<<'\n';
            if(!ending_screenshots.empty())continue_ending(scene,prefix);
        }
    }
    if (window) {
        show_window(
            background, numerals, labels, cursors,
            selection_background, portraits, main_assets
        );
    }
}
