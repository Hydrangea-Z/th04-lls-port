#pragma once

#include <cstdint>
#include <vector>

namespace th04::portable::motion {

using Subpixel = std::int16_t;
struct Point {
    Subpixel x = 0;
    Subpixel y = 0;
};
// Player-contact shapes use the original Q12.4 coordinate space.
struct ContactBox {
    int left,top,right,bottom; // inclusive subpixel endpoints
    bool graze_only=false;
    bool align_to_bullet_sprite=false; // presentation only; contains() uses the original endpoints
    bool contains(Point p) const {
        return p.x>=left && p.x<=right && p.y>=top && p.y<=bottom;
    }
};
constexpr ContactBox contact_box(Point p,int radius,int trim_left=0,int trim_right=0) {
    return {p.x-radius+trim_left,p.y-radius+trim_left,p.x+radius-trim_right,p.y+radius-trim_right};
}
constexpr int floor_pixel(int value) {
    return value/16-(value%16<0);
}
struct PixelContactBox {int left,top,right,bottom;}; // inclusive raster indices
constexpr PixelContactBox contact_pixels(const ContactBox& b) {
    if(b.align_to_bullet_sprite) {
        // Standard enemy bullets have an integral visual radius. Snap both
        // edges with the same floor as the sprite anchor, then draw [lo,hi).
        // The last pixel ends at hi, rather than adding half a pixel of bias.
        return {floor_pixel(b.left),floor_pixel(b.top),floor_pixel(b.right)-1,floor_pixel(b.bottom)-1};
    }
    return {-floor_pixel(-b.left),-floor_pixel(-b.top),floor_pixel(b.right),floor_pixel(b.bottom)};
}

struct Motion {
    Point current{};
    Point previous{};
    Point velocity{};
    void update();
};

// Define the 16-bit wrap and arithmetic shift explicitly. C++17 signed
// narrowing/right-shift behavior is otherwise implementation-defined.
Subpixel wrap(std::int32_t value);
std::int32_t floor_shift8(std::int32_t value);
// Original signed magnitude comparison and byte-width XLAT, including
// -32768 displacements. A guest DIV fault becomes std::domain_error.
std::uint8_t angle_to(Point from, Point to);
Point polar(std::uint8_t angle, Subpixel length);

} // namespace th04::portable::motion
