#pragma once

#include <cstdint>

namespace th04::portable::menu {

enum class Screen : std::uint8_t {
    main,
    options,
    practice,
    replay,
};

enum class Language : std::uint8_t { japanese, english };

enum class MainChoice : std::uint8_t {
    game,
    extra,
    practice,
    scores,
    music_room,
    replay,
    options,
    quit,
    count,
};

enum class OptionChoice : std::uint8_t {
    language,
    rank,
    lives,
    bombs,
    bgm,
    sound_effects,
    turbo,
    more_info,
    hitboxes,
    display,
    reset,
    quit,
    count,
};

enum class Input : std::uint8_t {
    up,
    down,
    left,
    right,
    confirm,
    cancel,
    replay_quick_exit,
};

enum class ResultKind : std::uint8_t {
    none,
    choose_main,
    quit,
};

enum class Display : std::uint8_t { windowed, borderless, exclusive };
enum class Hitboxes : std::uint8_t { off, focus, all };
struct VisualOptions {
    bool more_info=false;
    Hitboxes hitboxes=Hitboxes::focus;
    Display display=Display::windowed;
    bool show_graze=false;
    bool show_stage_intro=true;
    bool vsync=false;
    bool smooth_motion=true;
    bool enhanced_input=true;
    bool hitbox_center_dot=false;
    bool practice_advanced=false;
    bool operator==(const VisualOptions& b) const {
        return more_info==b.more_info && hitboxes==b.hitboxes && display==b.display && show_graze==b.show_graze &&
            show_stage_intro==b.show_stage_intro && vsync==b.vsync && smooth_motion==b.smooth_motion &&
            enhanced_input==b.enhanced_input && hitbox_center_dot==b.hitbox_center_dot &&
            practice_advanced==b.practice_advanced;
    }
};

struct Options {
    std::uint8_t rank = 1;
    std::uint8_t lives = 3;
    std::uint8_t bombs = 2;
    std::uint8_t bgm_mode = 2;
    std::uint8_t se_mode = 1;
    bool turbo = true;

    bool operator==(const Options& other) const;
};

struct Result {
    ResultKind kind = ResultKind::none;
    MainChoice choice = MainChoice::game;
};

// Host input drives this state one discrete press at a time. The transitions
// retain OP's menu order, locked-Extra skip, option wrap directions and reset
// defaults without importing 16-bit resident pointers into portable state.
class State {
public:
    explicit State(bool extra_unlocked = false,Options options = {}, Language language = Language::japanese, VisualOptions visual = {});
    Language language() const { return language_; }
    const VisualOptions& visual() const {return visual_;}
    void set_visual(VisualOptions options) {visual_=options;}

    Screen screen() const { return screen_; }
    std::uint8_t selection() const { return selection_; }
    bool extra_unlocked() const { return extra_unlocked_; }
    const Options& options() const { return options_; }

    Result handle(Input input);

private:
    void move_vertical(int direction);
    void change_option(int direction);
    void return_to_main();

    Screen screen_ = Screen::main;
    std::uint8_t selection_ = 0;
    bool extra_unlocked_ = false;
    Options options_{};
    Language language_ = Language::japanese;
    VisualOptions visual_{};
};

} // namespace th04::portable::menu
