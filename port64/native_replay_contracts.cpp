#include "native_replay.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
namespace fs = std::filesystem;
using namespace th04::portable;
using Bytes = std::vector<std::uint8_t>;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class Check>
void rejects(Check check, const char* expected) {
    try {
        check();
    } catch (const std::runtime_error& error) {
        require(std::string(error.what()).find(expected) != std::string::npos, error.what());
        return;
    }
    throw std::runtime_error(std::string("unexpected replay acceptance: ") + expected);
}

struct Sandbox {
    fs::path path;
    Sandbox() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned i = 0; i < 100; ++i) {
            auto candidate = fs::temp_directory_path() /
                ("th04-replay-contracts-" + std::to_string(stamp) + '-' + std::to_string(i));
            if (fs::create_directory(candidate)) {
                path = std::move(candidate);
                return;
            }
        }
        throw std::runtime_error("cannot reserve replay test directory");
    }
    ~Sandbox() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

Bytes read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    require(bool(in), "cannot access replay test file");
    return {std::istreambuf_iterator<char>(in), {}};
}

void write(const fs::path& file, const Bytes& bytes) {
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    out.close();
    require(bool(out), "cannot write replay test file");
}

// Recompute the checksum for deliberately malformed but internally intact
// fixtures so validation must reject their structure, not just the CRC.
void recheck(Bytes& bytes) {
    std::uint32_t crc = 0xffffffffu;
    for (std::size_t i = 14; i < bytes.size(); ++i) {
        crc ^= bytes[i];
        for (int bit = 0; bit < 8; ++bit) {
            if (crc & 1) crc = (crc >> 1) ^ 0xedb88320u;
            else crc >>= 1;
        }
    }
    for (unsigned i = 0; i < 4; ++i) bytes[10 + i] = std::uint8_t((~crc) >> (8 * i));
}

void contract() {
    const Sandbox sandbox;
    const auto directory = sandbox.path / "replays";
    require(native_replay::list(directory).empty(), "missing replay directory not empty");
    native_replay::Tape tape;
    tape.options = {3, 6, 1, 0, 2, false};
    tape.seed = 0xfedcba98;
    tape.character = tape.shot = 1;
    tape.scores = Bytes{0, 0x7f, 0xff};
    tape.ending = native_replay::Ending::game_over;
    tape.stages = {{0, 0, 0x10203}, {1, 1, 0x40506}};
    tape.final_score = 0x10203040;
    using Op = pc98_input::Operation;
    tape.steps = {{0x8000, true, {{Op::reset, {0x0c10, false}}, {Op::sense, {0x4c10, true}}}, true, 0x1234, 3},
                  {0x1020, false, {}, false, 0, 1}};
    const auto first = native_replay::save(directory, tape);
    const auto original = read(first);
    require(first.extension() == ".rep" && original[8] == 4 && original[9] == 0 && original[14] == 1,
            "new replay was not saved as a compressed v4 .rep");
    const auto loaded = native_replay::load(first);
    require(loaded.options == tape.options && loaded.seed == tape.seed && loaded.character == 1 &&
            loaded.shot == 1 && !loaded.extra && loaded.scores == tape.scores, "replay metadata changed");
    require(loaded.ending == tape.ending && loaded.final_score == tape.final_score && loaded.stages.size() == 2 &&
            loaded.stages[0].stage == 0 && loaded.stages[0].step == 0 && loaded.stages[0].score == 0x10203 &&
            loaded.stages[1].stage == 1 && loaded.stages[1].step == 1 && loaded.stages[1].score == 0x40506,
            "indexed replay metadata changed");
    require(loaded.steps.size() == 2 && loaded.steps[0].held == 0x8000 && loaded.steps[0].shift &&
            loaded.steps[0].save_failed && loaded.steps[0].host_refreshes == 0x1234 && loaded.steps[0].pacing == 3 &&
            loaded.steps[1].held == 0x1020 && !loaded.steps[1].shift && loaded.steps[1].polls.empty() &&
            !loaded.steps[1].save_failed && loaded.steps[1].host_refreshes == 0 && loaded.steps[1].pacing == 1,
            "replay step values changed");
    const auto& polls = loaded.steps[0].polls;
    require(polls.size() == 2 && polls[0].operation == Op::reset && polls[0].value.actions == 0x0c10 &&
            !polls[0].value.shift && polls[1].operation == Op::sense && polls[1].value.actions == 0x4c10 &&
            polls[1].value.shift, "replay reset/sense order or snapshots changed");

    tape.scores = Bytes{};
    const auto empty = native_replay::save(directory, tape);
    tape.scores.reset();
    const auto missing = native_replay::save(directory, tape);
    require(first != empty && first != missing && empty != missing && read(first) == original,
            "a later save overwrote a replay");
    require(native_replay::load(empty).scores == std::optional<Bytes>(Bytes{}) &&
            !native_replay::load(missing).scores, "empty and missing score snapshots were conflated");
    require(std::distance(fs::directory_iterator(directory), fs::directory_iterator()) == 3,
            "native replay save left staging data");
    fs::create_directory(directory / "directory.rpl");
    fs::create_directory(directory / ".pending-recording");
    write(directory / "not-a-replay.tmp", original);
    auto expected = std::vector<fs::path>{first, empty, missing};
    std::sort(expected.rbegin(), expected.rend());
    require(native_replay::list(directory) == expected, "replay list did not filter and order completed files");

    // A historical v1 layout, independent of the current writer.
    Bytes legacy{
        'T', 'H', '0', '4', 'R', 'P', 'L', 0, 1, 0, 0, 0, 0, 0,
        0x98, 0xba, 0xdc, 0xfe, 0x34, 0x12, 0, 0, // seed, assets
        0x12, 0x34, 0x56, 0x78, 0x9a, 0, 0, 0, // clock
        3, 6, 1, 0, 2, 0, 1, 1, 1, 1, // options and selection flags
        3, 0, 0, 0, 2, 0, 0, 0, 0, 0x7f, 0xff, // score snapshot and step count
        0, 0x80, 1, 1, 2, 0, // step 0; both flags set
        0, 0x10, 0x0c, 0, 1, 0x10, 0x4c, 1, // ordered reset and sense polls
        0x20, 0x10, 0, 0, 0, 0, // step 1; no polls
    };
    recheck(legacy);
    const auto legacy_path = sandbox.path / "legacy.th04rpl";
    write(legacy_path, legacy);
    const auto old = native_replay::load(legacy_path);
    require(old.ending == native_replay::Ending::pause && old.stages.empty() && old.final_score == 0,
            "v1 replay metadata defaults changed");
    require(old.seed == tape.seed && old.assets == 0x1234 && old.clock_ns == 0x9a78563412ULL &&
            old.options == tape.options && old.character == 1 && old.shot == 1 && old.extra &&
            old.restart_guard && old.scores == std::optional<Bytes>(Bytes{0, 0x7f, 0xff}),
            "v1 replay metadata was misread");
    require(old.steps.size() == 2 && old.steps[0].held == 0x8000 && old.steps[0].shift && old.steps[0].save_failed &&
            old.steps[0].host_refreshes == 0 && old.steps[1].host_refreshes == 0 &&
            old.steps[0].pacing == 0 && old.steps[1].pacing == 0 && old.steps[1].held == 0x1020 &&
            !old.steps[1].shift && !old.steps[1].save_failed && old.steps[1].polls.empty(), "v1 replay steps were misread");
    const auto& old_polls = old.steps[0].polls;
    require(old_polls.size() == 2 && old_polls[0].operation == Op::reset && old_polls[0].value.actions == 0x0c10 &&
            !old_polls[0].value.shift && old_polls[1].operation == Op::sense && old_polls[1].value.actions == 0x4c10 &&
            old_polls[1].value.shift, "v1 replay polls were misread");

    Bytes legacy_v2{
        'T', 'H', '0', '4', 'R', 'P', 'L', 0, 2, 0, 0, 0, 0, 0,
        0x98, 0xba, 0xdc, 0xfe, 0x34, 0x12, 0, 0, // seed, assets
        0x12, 0x34, 0x56, 0x78, 0x9a, 0, 0, 0, // clock
        3, 6, 1, 0, 2, 0, 1, 1, 1, 1, // options and selection flags
        3, 0, 0, 0, 2, 0, 0, 0, // snapshot size, step count
        2, 1, 0xff, 0xff, 0xff, 0xff, // ending, stage count, final score
        6, 0, 0, 0, 0, 0xf0, 0xff, 0xff, 0xff, // Extra stage, step, score
        0, 0x7f, 0xff, // score snapshot
        0, 0x80, 1, 1, 0xff, 0xff, 2, 0, // step 0; flags, host refreshes, poll count
        0, 0x10, 0x0c, 0, 1, 0x10, 0x4c, 1, // ordered reset and sense polls
        0x20, 0x10, 0, 0, 1, 0, 0, 0, // step 1; one host refresh, no polls
    };
    recheck(legacy_v2);
    const auto legacy_v2_path = sandbox.path / "legacy-v2.th04rpl";
    write(legacy_v2_path, legacy_v2);
    const auto old_v2 = native_replay::load(legacy_v2_path);
    require(old_v2.extra && old_v2.ending == native_replay::Ending::clear && old_v2.final_score == 0xffffffffu &&
            old_v2.stages.size() == 1 && old_v2.stages[0].stage == 6 && old_v2.stages[0].step == 0 &&
            old_v2.stages[0].score == 0xfffffff0u && old_v2.scores == old.scores,
            "v2 replay metadata was misread");
    require(old_v2.steps.size() == 2 && old_v2.steps[0].host_refreshes == 0xffff &&
            old_v2.steps[0].pacing == 0 && old_v2.steps[0].polls.size() == 2 &&
            old_v2.steps[1].host_refreshes == 1 && old_v2.steps[1].pacing == 0 && old_v2.steps[1].polls.empty(),
            "v2 replay steps were misread");

    auto extra = old;
    extra.ending = native_replay::Ending::clear;
    extra.stages = {{6, 0, 0xfffffff0u}};
    extra.final_score = 0xffffffffu;
    extra.steps[0].host_refreshes = 0xffff;
    extra.steps[0].pacing = 2;
    const auto extra_loaded = native_replay::load(native_replay::save(sandbox.path / "extra", extra));
    require(extra_loaded.extra && extra_loaded.ending == extra.ending && extra_loaded.final_score == extra.final_score &&
            extra_loaded.stages.size() == 1 && extra_loaded.stages[0].stage == 6 &&
            extra_loaded.stages[0].step == 0 && extra_loaded.stages[0].score == 0xfffffff0u &&
            extra_loaded.steps[0].host_refreshes == 0xffff && extra_loaded.steps[0].pacing == 2 &&
            extra_loaded.steps[1].pacing == 0, "v4 Extra replay metadata or pacing was misread");

    require(!loaded.logic_timing && !extra_loaded.logic_timing,"legacy replay falsely reported host slowdown");
    using Timing=native_replay::LogicTiming;
    require(Timing{40,40}.slowdown_tenths()==0 && Timing{40,39}.slowdown_tenths()==0 &&
            Timing{40,50}.slowdown_tenths()==200 && Timing{40,80}.slowdown_tenths()==500,
            "host logic slowdown formula differs");
    for(unsigned practice_mode:{0u,1u,2u}) {
        auto timed=tape;
        timed.logic_timing=Timing{4'000'000'000ull,5'000'000'000ull};
        if(practice_mode) {
            timed.stages.resize(1);
            timed.practice_entry=native_replay::PracticeEntry{
                {0,practice::TargetKind::boss,0,std::uint8_t(practice::Boss::orange),2}, {},practice_mode==2};
            auto unmeasured=timed;unmeasured.logic_timing.reset();
            const auto old=native_replay::load(native_replay::save(sandbox.path/"practice",unmeasured));
            require(!old.logic_timing && old.practice_entry && old.practice_entry->clean_boss_start==(practice_mode==2),
                "v5/v6 Boss entry changed");
        }
        const auto file=native_replay::save(sandbox.path/"timed",timed);
        require(read(file)[8]==7,"measured tape did not use v7 metadata");
        const auto roundtrip=native_replay::load(file);
        require(roundtrip.logic_timing && roundtrip.logic_timing->scheduled_ns==4'000'000'000ull &&
            roundtrip.logic_timing->elapsed_ns==5'000'000'000ull && roundtrip.logic_timing->slowdown_tenths()==200 &&
            roundtrip.steps[0].pacing==timed.steps[0].pacing && roundtrip.steps[0].host_refreshes==timed.steps[0].host_refreshes,
            "logic metadata changed cadence or did not round-trip");
        require(bool(roundtrip.practice_entry)==(practice_mode!=0) &&
            (!practice_mode || roundtrip.practice_entry->clean_boss_start==(practice_mode==2)),"v7 lost the Boss handoff policy");
    }
    auto invalid_timing=tape;
    invalid_timing.logic_timing=Timing{0,1};
    rejects([&]{native_replay::save(sandbox.path/"timed",invalid_timing);},"invalid native replay logic timing");

    Bytes legacy_v3{
        'T', 'H', '0', '4', 'R', 'P', 'L', 0, 3, 0, 0, 0, 0, 0,
        0x98, 0xba, 0xdc, 0xfe, 0, 0, 0, 0, // seed, assets
        0, 0, 0, 0, 0, 0, 0, 0, // clock
        3, 6, 1, 0, 2, 0, 1, 1, 0, 0, // options and selection flags
        3, 0, 0, 0, 2, 0, 0, 0, // snapshot size, step count
        1, 2, 0x40, 0x30, 0x20, 0x10, // ending, stage count, final score
        0, 0, 0, 0, 0, 3, 2, 1, 0, // first stage, step, score
        1, 1, 0, 0, 0, 6, 5, 4, 0, // second stage, step, score
        0, 0x7f, 0xff, // score snapshot
        0, 0x80, 1, 1, 0x34, 0x12, 3, 2, 0, // step 0; both flags set, pacing 3
        0, 0x10, 0x0c, 0, 1, 0x10, 0x4c, 1, // ordered reset and sense polls
        0x20, 0x10, 0, 0, 0, 0, 1, 0, 0, // step 1; pacing 1, no polls
    };
    recheck(legacy_v3);
    const auto legacy_v3_path = sandbox.path / "legacy-v3.th04rpl";
    write(legacy_v3_path, legacy_v3);
    require(read(native_replay::save(sandbox.path / "v3-upgraded", native_replay::load(legacy_v3_path))) == original,
            "v3 recording was not retained exactly when saved as v4");

    const auto broken = sandbox.path / "broken.rpl";
    const auto check = [&](const Bytes& bytes, const char* message) {
        write(broken, bytes);
        rejects([&] { native_replay::load(broken); }, message);
    };
    auto bytes = original;
    bytes[0] ^= 1;
    check(bytes, "not a native TH04 replay");
    bytes = original; bytes[8] = 8;
    check(bytes, "unsupported native replay version");
    bytes = original; bytes.back() ^= 1;
    check(bytes, "checksum mismatch");
    bytes = original; bytes[14] = 2;
    recheck(bytes);
    check(bytes, "unsupported native replay compression mode");
    bytes = original; bytes[18] = 0xff;
    recheck(bytes);
    check(bytes, "invalid native replay payload size");
    bytes = original; ++bytes[15];
    recheck(bytes);
    check(bytes, "invalid native replay compressed payload");
    bytes = original; bytes.pop_back();
    recheck(bytes);
    check(bytes, "invalid native replay compressed payload");
    bytes = original; bytes.push_back(0);
    recheck(bytes);
    check(bytes, "invalid native replay compressed payload");
    bytes = original; bytes.resize(19);
    recheck(bytes);
    check(bytes, "invalid native replay compressed payload size");
    bytes = original; bytes.resize(18);
    recheck(bytes);
    check(bytes, "truncated native replay compression envelope");

    bytes = legacy_v3; bytes.pop_back();
    recheck(bytes);
    check(bytes, "input poll count");
    bytes = legacy_v3; bytes.push_back(0);
    recheck(bytes);
    check(bytes, "unexpected bytes");
    bytes = legacy_v3; bytes[30] = 4;
    recheck(bytes);
    check(bytes, "invalid native replay options");
    bytes = legacy_v3; bytes[35] = 2;
    recheck(bytes);
    check(bytes, "invalid native replay flag");
    bytes = legacy_v3; bytes[43] = 0x7f;
    recheck(bytes);
    check(bytes, "score snapshot too large");
    bytes = legacy_v3; bytes[47] = 0x7f;
    recheck(bytes);
    check(bytes, "invalid native replay step count");
    // V3 offsets: ending/count at 48/49, stage records start at 54 and 63,
    // then a three-byte score snapshot and a nine-byte step header.
    bytes = legacy_v3; bytes[48] = 3;
    recheck(bytes);
    check(bytes, "invalid native replay ending");
    bytes = legacy_v3; bytes[49] = 8;
    recheck(bytes);
    check(bytes, "invalid native replay stage count");
    bytes = legacy_v3; bytes[38] = 1;
    recheck(bytes);
    check(bytes, "invalid native replay first stage");
    bytes = legacy_v3; bytes[63] = 7;
    recheck(bytes);
    check(bytes, "invalid native replay stage index");
    bytes = legacy_v3; bytes[64] = 2;
    recheck(bytes);
    check(bytes, "invalid native replay stage index");
    bytes = legacy_v3; bytes[63] = 0;
    recheck(bytes);
    check(bytes, "unordered native replay stage index");
    bytes = legacy_v3; bytes[64] = 0;
    recheck(bytes);
    check(bytes, "unordered native replay stage index");
    bytes = legacy_v3; bytes[81] = 4;
    recheck(bytes);
    check(bytes, "invalid native replay pacing");
    bytes = legacy_v3; bytes[84] = 2;
    recheck(bytes);
    check(bytes, "invalid native replay input operation");

    auto noisy = tape;
    noisy.scores = Bytes(256 * 1024);
    std::uint32_t entropy = 0x54ae72cb;
    for (auto& b : *noisy.scores) {
        entropy ^= entropy << 13;
        entropy ^= entropy >> 17;
        entropy ^= entropy << 5;
        b = std::uint8_t(entropy);
    }
    const auto noisy_path = native_replay::save(sandbox.path / "incompressible", noisy);
    auto raw = read(noisy_path);
    require(raw[8] == 4 && raw[14] == 0 && native_replay::load(noisy_path).scores == noisy.scores,
            "incompressible v4 replay did not use lossless raw storage");
    raw.push_back(0);
    recheck(raw);
    check(raw, "invalid native replay raw payload size");

    check(Bytes(8, 0), "invalid native replay file size");
    fs::resize_file(broken, 16 * 1024 * 1024);
    rejects([&] { native_replay::load(broken); }, "invalid native replay file size");

    tape.steps[0].pacing = 4;
    rejects([&] { native_replay::save(directory, tape); }, "invalid native replay pacing");
    tape.steps[0].pacing = 3;
    tape.steps[0].polls.resize(513);
    rejects([&] { native_replay::save(directory, tape); }, "too many native replay input polls");
    require(native_replay::list(directory) == expected, "invalid save created a replay");
}
void slot_contract() {
    const Sandbox sandbox;
    const auto directory = sandbox.path / "slots";
    require(native_replay::slot_count == 100, "incorrect native replay slot count");
    require(native_replay::slot_path(directory, 0) == directory / "slot-00.rep" &&
            native_replay::slot_path(directory, 10) == directory / "slot-10.rep" &&
            native_replay::slot_path(directory, 99) == directory / "slot-99.rep",
            "incorrect native replay slot filename");
    rejects([&] { native_replay::slot_path(directory, 100); }, "slot is out of range");
    native_replay::Tape tape;
    tape.seed = 123;
    require(!native_replay::existing_slot_path(directory, 0) && !fs::exists(directory),
            "slot path lookup created a directory or invented an entry");
    rejects([&] { native_replay::save_slot(directory, 100, tape); }, "slot is out of range");
    require(!fs::exists(directory), "out-of-range slot save created a directory");

    const auto first = native_replay::save_slot(directory, 0, tape);
    const auto original = read(first);
    require(first == native_replay::slot_path(directory, 0) && native_replay::load(first).seed == 123,
            "slot save did not publish a loadable tape at the expected path");
    tape.seed = 456;
    rejects([&] { native_replay::save_slot(directory, 0, tape); }, "slot is occupied");
    require(read(first) == original, "unconfirmed slot overwrite changed the recording");
    auto invalid = tape;
    invalid.character = 2;
    rejects([&] { native_replay::save_slot(directory, 0, invalid, true); }, "invalid native replay options");
    require(read(first) == original, "invalid confirmed overwrite changed the recording");
    require(native_replay::save_slot(directory, 0, tape, true) == first &&
            native_replay::load(first).seed == 456, "confirmed slot overwrite did not publish the new recording");
    require(std::distance(fs::directory_iterator(directory), fs::directory_iterator()) == 1,
            "slot save left staging data");

    const auto blocked = native_replay::slot_path(directory, 1);
    fs::create_directory(blocked);
    write(blocked / "keep", original);
    rejects([&] { native_replay::save_slot(directory, 1, tape, true); }, "slot is not a regular file");
    require(read(blocked / "keep") == original, "slot save changed a pre-existing directory");

    const auto linked = native_replay::slot_path(directory, 2);
    std::error_code link_error;
    fs::create_symlink(first.filename(), linked, link_error);
#ifdef _WIN32
    // Creating symlinks requires Developer Mode or elevated privileges on Windows.
    if (!link_error) {
#else
    require(!link_error, "cannot create test symlink");
    {
#endif
        rejects([&] { native_replay::save_slot(directory, 2, tape); }, "slot is occupied");
        rejects([&] { native_replay::save_slot(directory, 2, tape, true); }, "slot is not a regular file");
        require(fs::is_symlink(fs::symlink_status(linked)) && native_replay::load(first).seed == 456,
                "slot save changed a symlink or its target");
        fs::remove(linked);
        fs::create_symlink("absent.th04rpl", linked);
        rejects([&] { native_replay::save_slot(directory, 2, tape, true); }, "slot is not a regular file");
        require(fs::is_symlink(fs::symlink_status(linked)), "slot save removed a dangling symlink");
    }

    const auto last = native_replay::save_slot(directory, 99, tape, true);
    require(last == native_replay::slot_path(directory, 99) && native_replay::load(last).seed == 456,
            "overwrite confirmation prevented publishing to an empty slot");
    const auto legacy = directory / "slot-05.th04rpl";
    write(legacy, original);
    fs::create_directory(directory / "slot-06.th04rpl");
    require(native_replay::existing_slot_path(directory, 5) == legacy && native_replay::load(legacy).seed == 123,
            "legacy slot was not resolved");
    rejects([&] { native_replay::save_slot(directory, 5, tape); }, "slot is occupied");
    require(read(legacy) == original && !fs::exists(native_replay::slot_path(directory, 5)),
            "unconfirmed save obscured the legacy slot");
    const auto modern = native_replay::save_slot(directory, 5, tape, true);
    require(read(legacy) == original && modern == native_replay::slot_path(directory, 5) &&
            native_replay::existing_slot_path(directory, 5) == modern && native_replay::load(modern).seed == 456,
            "confirmed save did not retain the legacy slot or prioritize the new .rep");
    require(native_replay::list(directory) == std::vector<fs::path>{last, legacy, modern, first},
            "replay list did not find both slot suffixes or included nonregular entries");
}
} // namespace

int main() {
    try {
        contract();
        slot_contract();
        std::cout << "native replay contracts passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
