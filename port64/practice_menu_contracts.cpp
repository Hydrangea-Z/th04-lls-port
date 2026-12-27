#include "practice_menu.hpp"

#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace th04::portable::practice;
using th04::portable::menu::Input;

void expect(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

struct ExpectedStage {
    const char* label;
    std::vector<std::uint32_t> frames;
    std::vector<std::uint32_t> midbosses;
};

const ExpectedStage expected_stages[]{
    {"Stage 1", {0, 600, 1320, 2000, 3100, 3400, 4600, 5800}, {3100}},
    {"Stage 2", {0, 1080, 1600, 2600, 2800, 5000, 6500}, {2600}},
    {"Stage 3", {0, 724, 1600, 2100, 3220, 4200, 4700, 5188, 5920, 6300, 6608, 7200}, {1600}},
    {"Stage 4", {0, 1400, 2100, 2800, 3400, 4200, 5200, 5600, 6500, 8200, 9700, 10600, 11000, 12200}, {2800, 5600}},
    {"Stage 5", {0, 700, 1200, 2200, 3200, 3800, 4500}, {}},
    {"Stage 6", {0, 1400, 3100, 3700, 4900}, {}},
    {"Extra", {0, 1100, 2000, 2700, 3550, 4200, 4600, 5400, 8000, 9000, 9900, 10400}, {5400}},
};

Target expected_target(unsigned stage, std::size_t index) {
    const auto& expected = expected_stages[stage];
    const auto frame = expected.frames[index];
    auto kind = frame ? TargetKind::chapter : TargetKind::stage;
    for (const auto midboss : expected.midbosses) {
        if (frame == midboss) kind = TargetKind::midboss;
    }
    return {std::uint8_t(stage), kind, frame};
}

void check_catalog() {
    unsigned count[3]{};
    const unsigned boss_counts[]{10, 12, 19, 7, 25, 25, 27};
    for (unsigned stage = 0; stage < std::size(expected_stages); ++stage) {
        const auto entries = catalog(stage);
        const auto& expected = expected_stages[stage];
        expect(stage_label(stage) == expected.label, "incorrect stage label");
        expect(entries.size() == expected.frames.size() + boss_counts[stage], "incorrect target count for " + std::string(expected.label));
        for (std::size_t i = 0; i < expected.frames.size(); ++i) {
            const auto& entry = entries[i];
            const auto target = expected_target(stage, i);
            expect(entry.target == target, "incorrect target ID for " + std::string(expected.label));
            expect(!entry.label.empty() && entry.label.size() <= 24, "practice label is missing or too wide");
            expect(entry.label.find("Pre-Boss") == std::string_view::npos, "chapter label implies a boss start");
            expect(find_target(target) == &entry, "catalog lookup did not preserve the complete target ID");
            ++count[unsigned(target.kind)];
        }
    }
    expect(count[0] == 7 && count[1] == 52 && count[2] == 6, "unexpected target-kind totals");
    expect(catalog(7).size() == 0 && stage_label(7).empty(), "unknown stage has a catalog or label");
    expect(!find_target({7, TargetKind::stage, 0}), "unknown stage target found");
    expect(!find_target({0, TargetKind::stage, 3400}), "stage start accepted a chapter frame");
    expect(!find_target({0, TargetKind::chapter, 3100}), "midboss frame accepted as chapter");
    expect(!find_target({3, TargetKind::chapter, 5600}), "second Stage 4 midboss accepted as chapter");
    expect(!find_target({4, TargetKind::midboss, 60000}) && !find_target({5, TargetKind::midboss, 60000}),
        "Stage 5 or 6 exposes the dummy midboss");
    expect(!find_target({0, TargetKind(4), 0}), "unsupported target kind found");
    expect(find_target({0, TargetKind::chapter, 3400})->label == "Clean #6/#7 Waves",
        "Stage 1 F3400 implies the normal midboss has just exited");
    expect(find_target({2, TargetKind::chapter, 7200})->label == "Repeated #8 Waves",
        "Stage 3 F7200 label does not describe its wave");
    expect(find_target({3, TargetKind::midboss, 2800})->label != find_target({3, TargetKind::midboss, 5600})->label,
        "Stage 4 midboss labels do not distinguish the two entrances");
}

void focus(State& state, std::size_t row) {
    for (std::size_t i = 0; i < state.row_count() && state.row() != row; ++i) state.handle(Input::down);
    expect(state.row() == row, "could not focus requested row");
}

void check_bosses() {
    const auto check = [](unsigned stage, unsigned character, Boss actor, unsigned phase, unsigned variant) {
        const Target id{std::uint8_t(stage), TargetKind::boss, 0, std::uint8_t(actor),
            std::uint8_t(phase), std::uint8_t(variant)};
        const auto* entry = find_target(id, character);
        expect(entry && entry->target == id, "boss identity missing from catalog");
        expect(!entry->label.empty() && entry->label.size() <= 24, "boss label is missing or too wide");
    };
    const auto consecutive = [&](unsigned stage, unsigned character, Boss actor, unsigned last) {
        for (unsigned phase = 0; phase <= last; ++phase) check(stage, character, actor, phase, 0);
        expect(!find_target({std::uint8_t(stage), TargetKind::boss, 0, std::uint8_t(actor), std::uint8_t(last + 1)}, character),
            "an unsupported boss phase was exposed");
    };
    consecutive(0, 0, Boss::orange, 4);
    consecutive(1, 0, Boss::kurumi, 5);
    consecutive(2, 0, Boss::elly, 3);
    consecutive(3, 0, Boss::marisa, 2);
    consecutive(3, 1, Boss::reimu, 11);
    consecutive(4, 0, Boss::yuuka5, 17);
    consecutive(5, 0, Boss::yuuka6, 16);
    consecutive(6, 0, Boss::gengetsu, 8);
    for (unsigned variant = 1; variant <= 4; ++variant) check(2, 0, Boss::elly, 3, variant);
    for (unsigned variant = 1; variant <= 3; ++variant) check(3, 0, Boss::marisa, 2, variant);
    for (const auto phase : {0, 2, 4, 6}) check(6, 0, Boss::mugetsu, phase, 0);
    expect(!find_target({3, TargetKind::boss, 0, std::uint8_t(Boss::reimu)}) &&
           !find_target({3, TargetKind::boss, 0, std::uint8_t(Boss::marisa)}, 1), "Stage 4 accepted the wrong route's boss");
    expect(!find_target({2, TargetKind::boss, 0, std::uint8_t(Boss::elly), 1, 1}) &&
           !find_target({2, TargetKind::boss, 0, std::uint8_t(Boss::elly), 3, 5}) &&
           !find_target({3, TargetKind::boss, 0, std::uint8_t(Boss::marisa), 2, 4}) &&
           !find_target({6, TargetKind::boss, 0, std::uint8_t(Boss::mugetsu), 5}), "invalid boss phase or variant accepted");
    expect(find_target({6, TargetKind::boss, 0, std::uint8_t(Boss::mugetsu), 6})->label == "Mugetsu Phase 3",
        "Mugetsu display no longer maps menu phase 3 to internal phase 6");
    unsigned timedown_count = 0;
    for (const auto& entry : catalog(6)) {
        const auto& id = entry.target;
        if (!timedown_supported(id)) continue;
        ++timedown_count;
        expect(id.kind == TargetKind::boss &&
            ((id.boss == unsigned(Boss::mugetsu) && (id.phase == 2 || id.phase == 6)) ||
             (id.boss == unsigned(Boss::gengetsu) && ((id.phase >= 2 && id.phase <= 5) || id.phase == 8))),
            "Timedown was enabled on the wrong Extra section or phase");
    }
    expect(timedown_count == 7, "Timedown did not cover all seven supported Extra phases");

    State marisa(true, {}, 1);
    for (unsigned stage = 0; stage < 3; ++stage) marisa.handle(Input::right);
    focus(marisa, unsigned(Row::category));
    marisa.handle(Input::right);
    focus(marisa, unsigned(Row::group));
    for(unsigned i=0;i<6;++i)marisa.handle(Input::right);
    expect(marisa.target().target.boss == std::uint8_t(Boss::reimu) && marisa.target().target.phase == 11,
        "Marisa's Stage 4 menu did not end at Reimu phase 11");
}

void check_start_actions() {
    State state(true);
    for (unsigned stage = 0; stage < std::size(expected_stages); ++stage) {
        expect(state.row() == unsigned(Row::stage) && state.stage() == stage && state.target_index() == 0,
            "changing stage must focus its stage-start target");
        const auto entries=catalog(stage);
        for(bool boss:{false,true}) {
            focus(state,unsigned(Row::category));
            if(boss)state.handle(Input::right);
            for(const auto& entry:entries) {
                if((entry.target.kind==TargetKind::boss)!=boss || !visible_start(entry.target))continue;
                const auto target=entry.target;
                if(boss) {
                    if(stage==6 && state.target().target.boss!=target.boss){focus(state,unsigned(Row::boss));state.handle(Input::right);}
                    focus(state,unsigned(Row::group));
                    for(std::size_t i=0;i<entries.size() && attack_group(state.target().target)!=attack_group(target);++i)state.handle(Input::right);
                }
                focus(state,unsigned(Row::target));
                for(std::size_t i=0;i<entries.size() && !(state.target().target==target);++i)state.handle(Input::right);
                expect(state.target().target==target,"target navigation skipped an entry");
                state.handle(Input::left);
                expect(state.boss_category()==boss && (!boss || (state.target().target.boss==target.boss &&
                    attack_group(state.target().target)==attack_group(target))),"group leaked on backward wrap");
                state.handle(Input::right);
                focus(state,unsigned(Row::start));
                state.handle(Input::right);
                const auto launch=state.handle(Input::confirm);
                expect(launch.kind==ResultKind::start && launch.target==entry.target,"Start used wrong target");
                focus(state,unsigned(Row::target));state.handle(Input::right);
            }
            expect(state.boss_category()==boss,"category leaked on forward wrap");
        }
        focus(state,unsigned(Row::stage));state.handle(Input::right);
    }
    expect(state.stage() == 0 && state.target_index() == 0, "Extra must wrap to Stage 1 on Right");
    expect(state.handle(Input::left).kind == ResultKind::none && state.stage() == 6 && state.target_index() == 0,
        "Stage 1 must wrap to Extra on Left");
}

void check_locked_extra() {
    State state;
    expect(state.handle(Input::left).kind == ResultKind::none && state.stage() == 5,
        "locked Extra must be skipped on Left from Stage 1");
    state.handle(Input::right);
    expect(state.stage() == 0, "locked Extra must be skipped on Right from Stage 6");
    for (unsigned stage = 0; stage < 6; ++stage) {
        expect(state.stage() == stage, "locked Extra changed the normal stage order");
        focus(state, unsigned(Row::start));
        const auto launch = state.handle(Input::confirm);
        expect(launch.kind == ResultKind::start && launch.target == expected_target(stage, 0),
            "locked Extra blocked a normal stage start");
        focus(state, unsigned(Row::stage));
        state.handle(Input::right);
    }
    expect(state.stage() == 0, "locked Extra entered the menu after Stage 6");
}

void check_back_actions() {
    State state(false,{},0,true);
    expect(state.handle(Input::up).kind == ResultKind::none && state.row() == unsigned(Row::back),
        "Up from Stage must wrap to Back");
    for (const auto arrow : {Input::left, Input::right}) {
        expect(state.handle(arrow).kind == ResultKind::none && state.row() == unsigned(Row::back) && state.stage() == 0,
            "horizontal navigation on Back changed the selection");
    }
    expect(state.handle(Input::confirm).kind == ResultKind::back, "confirming Back must return to character/shot selection");
    constexpr std::string_view main_labels[]{"Stage", "Category", "Boss", "Attack Group", "Start Point", "Life Stock", "Bomb Stock", "Power", "Dream",
        "Rank", "Rank Lock", "Score", "Stage Point Items", "Stage Graze", "Seed", "Advanced Settings", "Start Practice", "Back"};
    expect(!state.advanced() && state.row_count() == std::size(main_labels), "setup row count is incorrect");
    for (std::size_t i = 0; i < state.row_count(); ++i) {
        if(!state.row_visible(i))continue;
        expect(state.handle(Input::down).kind == ResultKind::none && state.row() == i && state.label(i) == main_labels[i],
            "Down selected the wrong setup row");
        expect(state.handle(Input::cancel).kind == ResultKind::back, "Esc must go back from any setup row");
    }
    focus(state, unsigned(Row::advanced));
    expect(state.handle(Input::confirm).kind == ResultKind::none && state.advanced() && state.row() == unsigned(AdvancedRow::continues),
        "Advanced Settings did not open on its first row");
    constexpr std::string_view advanced_labels[]{"Continues", "Extends", "Misses", "Bombs Used",
        "Power Overflow", "Reset Defaults", "Back"};
    expect(state.row_count() == std::size(advanced_labels), "advanced row count is incorrect");
    for (std::size_t i = 0; i < state.row_count(); ++i) {
        expect(state.row() == i && state.label(i) == advanced_labels[i], "incorrect advanced label or ordering");
        expect(state.handle(Input::down).kind == ResultKind::none, "Down invoked an advanced action");
    }
    expect(state.row() == unsigned(AdvancedRow::continues), "Down from advanced Back must wrap to Continues");
    expect(state.handle(Input::cancel).kind == ResultKind::none && !state.advanced() && state.row() == unsigned(Row::advanced),
        "Esc on Advanced Settings must return to setup, not character selection");
    state.handle(Input::confirm);
    state.handle(Input::up);
    expect(state.handle(Input::confirm).kind == ResultKind::none && !state.advanced() && state.row() == unsigned(Row::advanced),
        "confirming advanced Back must return to setup");
}

void check_numeric_editor() {
    State state(false,{},0,true);
    focus(state, unsigned(Row::score));
    const auto type=[&](std::string_view digits){for(char digit:digits)expect(state.number_key(digit-'0'),"numeric key rejected");};
    focus(state,unsigned(Row::score));
    type("999999999");state.handle(Input::confirm);
    expect(state.editing_number() && state.selected_settings().score==0,"non-multiple of ten was committed");
    state.number_key(-1);type("0");state.handle(Input::confirm);
    expect(!state.editing_number() && state.selected_settings().score==max_starting_score,"nine-digit score did not commit");
    focus(state,unsigned(Row::seed));
    type("4294967296");state.handle(Input::confirm);
    expect(state.editing_number() && !state.selected_settings().fixed_seed,"uint32 overflow was committed");
    state.handle(Input::cancel);
    expect(!state.editing_number() && !state.selected_settings().fixed_seed,"Esc lost Random mode");
    type("4294967295");state.handle(Input::confirm);
    expect(state.selected_settings().fixed_seed && state.selected_settings().seed==4294967295u,"maximum seed did not commit");
    focus(state,unsigned(Row::power));type("0");state.handle(Input::confirm);
    expect(state.editing_number() && state.selected_settings().power==1,"Power accepted zero");
    state.number_key(-1);type("128");state.handle(Input::confirm);
    expect(state.selected_settings().power==128,"Power top end did not commit");
    focus(state,unsigned(Row::lives));
    expect(!state.number_key(1) && state.repeats_number(),"two-digit stock accepted direct entry");
    state.handle(Input::right);state.arm_repeat(Input::right,1'000'000'000);
    expect(!state.repeat(1'299'999'999) && state.selected_settings().lives==4,"repeat fired before 300 ms");
    expect(state.repeat(1'300'000'000) && state.selected_settings().lives==5,"repeat did not fire at 300 ms");
    expect(!state.repeat(1'344'999'999) && state.repeat(1'345'000'000) && state.selected_settings().lives==6,"wrong repeat cadence");
    state.release_repeat(Input::right);
    expect(!state.repeat(2'000'000'000),"repeat survived key release");
    state.arm_repeat(Input::left,2'000'000'000);state.handle(Input::down);
    expect(!state.repeat(2'500'000'000),"repeat leaked onto the next row");
    focus(state,unsigned(Row::dream));state.arm_repeat(Input::right,3'000'000'000);
    expect(!state.number_key(1) && !state.repeat(4'000'000'000),"single-digit field changed input rules");
    for(auto row:{Row::point_items,Row::graze}) {
        focus(state,unsigned(row));type("125");state.handle(Input::confirm);
        expect(state.value(state.row())=="125","setup counter direct entry did not commit");
    }
    focus(state,unsigned(Row::advanced));state.handle(Input::confirm);
    for(auto row:{AdvancedRow::misses,AdvancedRow::bombs_used}) {
        focus(state,unsigned(row));type("125");state.handle(Input::confirm);
        expect(state.value(state.row())=="125","advanced direct entry did not commit");
    }
}

void check_settings() {
    th04::portable::menu::Options options;
    options.lives = 1;
    options.bombs = 0;
    options.rank = 3;
    State state(true, options, 0, true);
    expect(state.selected_settings().lives == 1 && state.selected_settings().bombs == 0 &&
        state.selected_settings().performance == 22, "practice did not inherit configured stock and native rank");
    const auto change = [&](Row row, Input input, std::string_view next, bool fast = false) {
        focus(state, unsigned(row));
        expect(state.handle(input, fast).kind == ResultKind::none && state.value(unsigned(row)) == next,
            "setup field failed to edit: " + std::string(state.label(unsigned(row))));
    };
    change(Row::lives, Input::left, "15");
    change(Row::bombs, Input::left, "15");
    change(Row::power, Input::left, "128");
    change(Row::dream, Input::left, "7");
    change(Row::rank, Input::left, "34");
    change(Row::rank_lock, Input::right, "On");
    change(Row::score, Input::left, "999999990");
    change(Row::score, Input::right, "0");
    change(Row::score, Input::right, "100000", true);
    change(Row::score, Input::right, "100010");
    change(Row::point_items, Input::left, "255");
    change(Row::graze, Input::left, "999");
    change(Row::seed, Input::left, "4294967295");
    change(Row::seed, Input::right, "Random");
    change(Row::seed, Input::right, "0");
    expect(state.selected_settings().fixed_seed && state.selected_settings().seed == 0, "fixed seed zero was not selectable");
    change(Row::seed, Input::left, "Random");
    change(Row::seed, Input::right, "0");
    change(Row::seed, Input::right, "256", true);

    change(Row::stage, Input::left, "Extra");
    expect(state.selected_settings().performance == 16, "Extra did not replace out-of-range native performance");
    change(Row::rank, Input::left, "20");
    change(Row::stage, Input::right, "Stage 1");
    expect(state.selected_settings().performance == 22, "returning to Story retained an invalid Extra performance");
    change(Row::stage, Input::left, "Extra");
    change(Row::category, Input::right, "Boss");
    change(Row::boss, Input::right, "Gengetsu");
    for(unsigned i=0;i<6;++i){focus(state,unsigned(Row::group));state.handle(Input::right);}
    expect(state.value(unsigned(Row::target))=="Twin clusters","wrong Gengetsu final group");
    change(Row::target,Input::right,"Twin clusters - Enraged");
    expect(enraged_start(state.target().target),"Enraged is not an independent start");

    focus(state, unsigned(Row::advanced));
    state.handle(Input::confirm);
    const auto advanced_change = [&](AdvancedRow row, Input input, std::string_view next) {
        focus(state, unsigned(row));
        expect(state.handle(input).kind == ResultKind::none && state.value(unsigned(row)) == next,
            "advanced field failed to edit: " + std::string(state.label(unsigned(row))));
    };
    advanced_change(AdvancedRow::continues, Input::left, "3");
    advanced_change(AdvancedRow::extends, Input::left, "10");
    advanced_change(AdvancedRow::misses, Input::left, "255");
    advanced_change(AdvancedRow::bombs_used, Input::left, "255");
    advanced_change(AdvancedRow::power_overflow, Input::left, "42");
    const auto edited = state.selected_settings();
    expect(!edited.timedown && edited.continues == 3 && edited.extends == 10 && edited.misses == 255 && edited.bombs_used == 255 &&
        edited.point_items == 255 && edited.graze == 999 && edited.power_overflow == 42, "advanced field edited the wrong setting");
    state.handle(Input::cancel);

    focus(state, unsigned(Row::start));
    const auto launch = state.handle(Input::confirm);
    expect(launch.kind == ResultKind::start && launch.target == state.target().target && enraged_start(launch.target) && !launch.settings.timedown &&
        launch.settings.score == 100010 && launch.settings.fixed_seed && launch.settings.seed == 256 &&
        launch.settings.rank_lock && launch.settings.graze == 999, "launch did not capture the edited settings");
    change(Row::group, Input::left, "5500 HP group");
    change(Row::target, Input::right, "Random rings");
    expect(!state.selected_settings().timedown, "unsupported alternative retained Timedown");
    focus(state, unsigned(Row::advanced));
    state.handle(Input::confirm);
    expect(!state.selected_settings().timedown,"Unsupported target retained legacy Timedown");
    focus(state, unsigned(AdvancedRow::reset));
    expect(state.handle(Input::confirm).kind == ResultKind::none && state.advanced(), "Reset Defaults left the advanced page");
    const auto& restored = state.selected_settings();
    expect(!restored.timedown && !restored.continues && !restored.extends && !restored.misses && !restored.bombs_used &&
        !restored.power_overflow, "Reset Defaults missed an advanced field");
    expect(restored.point_items==255 && restored.graze==999,"Reset Defaults changed the setup counters");
    expect(restored.lives == 15 && restored.bombs == 15 && restored.power == 128 && restored.dream == 7 &&
        restored.performance == 16 && restored.rank_lock && restored.score == 100010 && restored.fixed_seed &&
        restored.seed == 256 && state.target().target.phase == 7, "Reset Defaults changed setup settings or target");
}
void check_hidden_advanced_settings() {
    State state;
    expect(!state.row_visible(unsigned(Row::advanced)),"Advanced Settings must default to hidden");
    Settings saved;
    saved.continues=1;saved.extends=1;saved.misses=10;saved.bombs_used=2;saved.power_overflow=4;
    saved.point_items=30;saved.graze=120;
    expect(state.restore(state.target().target,saved),"Saved Practice settings did not restore");
    focus(state,unsigned(Row::seed));
    state.handle(Input::down);
    expect(state.row()==unsigned(Row::start),"Hidden Advanced Settings intercepted navigation");
    const auto launch=state.handle(Input::confirm);
    const auto& applied=launch.settings;
    expect(launch.kind==ResultKind::start &&
        !applied.continues && !applied.extends && !applied.misses && !applied.bombs_used && !applied.power_overflow &&
        applied.point_items==30 && applied.graze==120,"Hidden counters affected the launch");
    expect(state.selected_settings().misses==10 && state.selected_settings().power_overflow==4,
        "Hiding Advanced Settings erased saved values");
}
} // namespace

int main() {
    try {
        check_catalog();
        check_bosses();
        check_start_actions();
        check_locked_extra();
        check_back_actions();
        check_numeric_editor();
        check_settings();
        check_hidden_advanced_settings();
        std::cout << "Practice menu contracts passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
