#pragma once

#include "menu_state.hpp"
#include "pc98_input.hpp"
#include "practice_menu.hpp"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace th04::portable::native_replay {

struct Poll {
    pc98_input::Operation operation = pc98_input::Operation::reset;
    pc98_input::Snapshot value{};
};

struct Step {
    std::uint16_t held = 0;
    bool shift = false;
    std::vector<Poll> polls;
    bool save_failed = false;
    std::uint16_t host_refreshes = 0;
    std::uint8_t pacing = 0; // Delay in refreshes (1–3); 0 means not recorded.
};

enum class Ending : std::uint8_t { pause, game_over, clear };

struct Stage {
    std::uint8_t stage = 0; // 0–5: main game, 6: Extra
    std::uint32_t step = 0; // Zero-based index into Tape::steps.
    std::uint32_t score = 0;
};

struct PracticeEntry {
    practice::Target target;
    practice::Settings settings;
    bool clean_boss_start=false; // v6 uses the visible wind-up; v5 keeps the original handoff.
};

struct LogicTiming {
    std::uint64_t scheduled_ns=0, elapsed_ns=0;
    // Effective logic-rate loss relative to the recorded game cadence.
    unsigned slowdown_tenths() const;
};

struct Tape {
    menu::Options options;
    std::uint32_t seed = 0, assets = 0;
    std::uint64_t clock_ns = 0;
    std::uint8_t character = 0, shot = 0;
    bool extra = false, restart_guard = false;
    static constexpr std::size_t step_limit=500000, poll_limit=2000000, step_poll_limit=512;
    // State before MAIN opens GENSOU.SCR. An empty file is not an absent file.
    std::optional<std::vector<std::uint8_t>> scores;
    std::vector<Step> steps;
    Ending ending = Ending::pause;
    std::vector<Stage> stages;
    std::uint32_t final_score = 0;
    std::optional<PracticeEntry> practice_entry;
    std::optional<LogicTiming> logic_timing; // Absent in old or unmeasured recordings.
};

// Save publishes a new file without replacing an existing recording.
std::filesystem::path save(const std::filesystem::path& replay_directory, const Tape&);
inline constexpr unsigned slot_count = 100;
// Canonical slot filenames are slot-00.rep through slot-99.rep.
std::filesystem::path slot_path(const std::filesystem::path& replay_directory, unsigned slot);
// Finds occupied slots without following links; .rep takes priority over .th04rpl.
std::optional<std::filesystem::path> existing_slot_path(const std::filesystem::path& replay_directory,
                                                        unsigned slot);
// Publishes atomically to .rep; either suffix requires confirmation, and legacy files are retained.
std::filesystem::path save_slot(const std::filesystem::path& replay_directory, unsigned slot,
                                const Tape&, bool overwrite = false);
Tape load(const std::filesystem::path&);
// Lists both suffixes, newest generated names first. Missing directories yield an empty list.
std::vector<std::filesystem::path> list(const std::filesystem::path& replay_directory);

} // namespace th04::portable::native_replay
