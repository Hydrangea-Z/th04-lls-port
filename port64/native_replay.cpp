#include "native_replay.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <zlib.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace th04::portable::native_replay {
namespace {
namespace fs = std::filesystem;
using Byte = std::uint8_t;
using Bytes = std::vector<Byte>;

constexpr std::array<Byte, 8> magic{{'T','H','0','4','R','P','L',0}};
constexpr std::uint16_t version_v1 = 1, version_v2 = 2, version_v3 = 3, version_v4 = 4, version_v5 = 5, version_v6 = 6, version = 7;
constexpr std::size_t logic_timing_bytes = 1 + 8 + 8;
constexpr std::uint64_t max_timing_ns = 1ull << 53;
constexpr std::uint32_t practice::Settings::* practice_fields[]{
    &practice::Settings::lives,&practice::Settings::bombs,&practice::Settings::power,
    &practice::Settings::dream,&practice::Settings::performance,&practice::Settings::score,
    &practice::Settings::continues,&practice::Settings::extends,&practice::Settings::misses,
    &practice::Settings::bombs_used,&practice::Settings::point_items,&practice::Settings::graze,
    &practice::Settings::power_overflow,&practice::Settings::seed};
constexpr std::size_t practice_bytes = 10 + sizeof(practice_fields)/sizeof(practice_fields[0])*4 + 3;
constexpr std::size_t header_bytes = magic.size() + 2 + 4;
constexpr std::size_t envelope_bytes = 1 + 4;
constexpr Byte raw_payload = 0, deflate_payload = 1;
constexpr std::size_t metadata_bytes_v1 = 4 + 4 + 8 + 10 + 4 + 4;
constexpr std::size_t metadata_bytes_v2 = metadata_bytes_v1 + 1 + 1 + 4;
constexpr std::size_t step_bytes_v1 = 6, step_bytes_v2 = step_bytes_v1 + 2;
constexpr std::size_t step_bytes_v3 = step_bytes_v2 + 1, poll_bytes = 4;
constexpr Byte max_pacing = 3;
constexpr std::size_t stage_bytes = 1 + 4 + 4, max_stages = 7;
constexpr std::size_t max_scores = 1024 * 1024;
constexpr std::size_t max_steps = Tape::step_limit;
constexpr std::size_t max_step_polls = Tape::step_poll_limit, max_polls = Tape::poll_limit;
constexpr std::size_t max_payload = metadata_bytes_v2 + logic_timing_bytes + practice_bytes + max_stages * stage_bytes + max_scores +
    max_steps * step_bytes_v3 + max_polls * poll_bytes;
constexpr std::size_t max_bytes = header_bytes + envelope_bytes + max_payload;
constexpr std::uint32_t no_scores = 0xffffffffu;
constexpr const char* extension = ".rep";
constexpr const char* legacy_extension = ".th04rpl";

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void validate_metadata(const Tape& tape, std::size_t step_count) {
    const auto& o = tape.options;
    require(tape.clock_ns <= (std::uint64_t{1} << 56), "invalid native replay clock");
    require(o.rank <= 3 && o.lives >= 1 && o.lives <= 6 && o.bombs <= 2 &&
            o.bgm_mode <= 2 && o.se_mode <= 2 && tape.character <= 1 && tape.shot <= 1,
            "invalid native replay options or character selection");
    require(Byte(tape.ending) <= Byte(Ending::clear), "invalid native replay ending");
    if(tape.logic_timing) {
        const auto& timing=*tape.logic_timing;
        require(step_count>=2 && timing.scheduled_ns && timing.scheduled_ns<=max_timing_ns &&
                timing.elapsed_ns && timing.elapsed_ns<=max_timing_ns,"invalid native replay logic timing");
    }
    require(tape.stages.size() <= max_stages, "invalid native replay stage count");
    if(tape.practice_entry) {
        const auto& p=*tape.practice_entry;
        const auto& s=p.settings;
        require(practice::find_target(p.target,tape.character) && (!s.timedown || practice::timedown_supported(p.target)) &&
                tape.extra==(p.target.stage==6) && tape.stages.size()==1 && tape.stages.front().step==0,
                "invalid practice replay target");
        require(s.lives>=1 && s.lives<=15 && s.bombs<=15 && s.power>=1 && s.power<=128 && s.dream<=7 &&
                s.performance<=34 && s.score<=practice::max_starting_score && s.score%10==0 &&
                s.continues<=3 && s.extends<=10 && s.misses<=255 && s.bombs_used<=255 &&
                s.point_items<=255 && s.graze<=999 && s.power_overflow<=42,
                "invalid practice replay settings");
    }
    require(tape.stages.empty() || tape.stages.front().stage == (tape.practice_entry ? tape.practice_entry->target.stage : tape.extra ? 6 : 0),
            "invalid native replay first stage");
    for (std::size_t i = 0; i < tape.stages.size(); ++i) {
        const auto& stage = tape.stages[i];
        require(stage.stage < max_stages && stage.step < step_count, "invalid native replay stage index");
        require(i == 0 || (tape.stages[i - 1].stage < stage.stage && tape.stages[i - 1].step < stage.step),
                "unordered native replay stage index");
    }
}

std::uint32_t payload_crc(const Bytes& bytes) {
    return std::uint32_t(::crc32(0, bytes.data() + header_bytes, uInt(bytes.size() - header_bytes)));
}

void put16(Bytes& bytes, std::uint16_t value) {
    bytes.push_back(Byte(value));
    bytes.push_back(Byte(value >> 8));
}

void put32(Bytes& bytes, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) bytes.push_back(Byte(value >> (8 * i)));
}

class Reader {
public:
    explicit Reader(const Bytes& bytes, std::size_t pos) : bytes_(bytes), pos_(pos) {}
    const Byte* data() const { return bytes_.data() + pos_; }
    std::size_t remaining() const { return bytes_.size() - pos_; }
    Byte byte() {
        require(remaining() != 0, "truncated native replay");
        return bytes_[pos_++];
    }
    bool flag() {
        const auto value = byte();
        require(value <= 1, "invalid native replay flag");
        return value != 0;
    }
    std::uint16_t u16() {
        const auto low = byte();
        return std::uint16_t(low | (unsigned(byte()) << 8));
    }
    std::uint32_t u32() {
        std::uint32_t result = 0;
        for (unsigned i = 0; i < 4; ++i) result |= std::uint32_t(byte()) << (8 * i);
        return result;
    }
    Bytes blob(std::size_t size) {
        require(size <= remaining(), "truncated native replay score snapshot");
        const auto first = bytes_.begin() + pos_;
        pos_ += size;
        return Bytes(first, first + size);
    }
private:
    const Bytes& bytes_;
    std::size_t pos_;
};

// All versions use explicit little-endian fields and a payload CRC32.
// V2 adds indexed metadata and host refreshes; V3 adds step pacing. V4 wraps
// the same V3 payload in a codec byte and its uncompressed u32 size. The CRC
// covers the stored envelope and payload, so validate it before inflating.
Bytes encode(const Tape& tape) {
    validate_metadata(tape, tape.steps.size());
    const auto score_size = tape.scores ? tape.scores->size() : 0;
    require(score_size <= max_scores, "native replay score snapshot too large");
    require(tape.steps.size() <= max_steps, "too many native replay steps");
    std::size_t polls = 0;
    for (const auto& step : tape.steps) {
        require(step.pacing <= max_pacing, "invalid native replay pacing");
        require(step.polls.size() <= max_step_polls && step.polls.size() <= max_polls - polls,
                "too many native replay input polls");
        polls += step.polls.size();
    }
    Bytes bytes;
    constexpr auto payload_start = header_bytes + envelope_bytes;
    bytes.reserve(payload_start + metadata_bytes_v2 + tape.stages.size() * stage_bytes + score_size +
                  tape.steps.size() * step_bytes_v3 + polls * poll_bytes);
    bytes.insert(bytes.end(), magic.begin(), magic.end());
    // Only a real timing sample needs v7; retain the older layouts otherwise.
    put16(bytes,tape.logic_timing ? version :
        tape.practice_entry ? (tape.practice_entry->clean_boss_start ? version_v6 : version_v5) : version_v4);
    put32(bytes, 0);
    bytes.push_back(raw_payload);
    put32(bytes, 0); // uncompressed payload size, filled once the tape is encoded
    put32(bytes, tape.seed);
    put32(bytes, tape.assets);
    put32(bytes, std::uint32_t(tape.clock_ns));
    put32(bytes, std::uint32_t(tape.clock_ns >> 32));
    const auto& o = tape.options;
    bytes.insert(bytes.end(), {o.rank, o.lives, o.bombs, o.bgm_mode, o.se_mode, Byte(o.turbo),
                               tape.character, tape.shot, Byte(tape.extra), Byte(tape.restart_guard)});
    put32(bytes, tape.scores ? std::uint32_t(score_size) : no_scores);
    put32(bytes, std::uint32_t(tape.steps.size()));
    bytes.push_back(Byte(tape.ending));
    bytes.push_back(Byte(tape.stages.size()));
    put32(bytes, tape.final_score);
    if(tape.logic_timing) {
        const auto& timing=*tape.logic_timing;
        const unsigned flags=tape.practice_entry ? (tape.practice_entry->clean_boss_start ? 3 : 1) : 0;
        bytes.push_back(Byte(flags));
        for(auto ns:{timing.scheduled_ns,timing.elapsed_ns}) {
            put32(bytes, std::uint32_t(ns));put32(bytes, std::uint32_t(ns>>32));
        }
    }
    if(tape.practice_entry) {
        const auto& p=*tape.practice_entry;
        bytes.insert(bytes.end(),{p.target.stage,Byte(p.target.kind),p.target.boss,p.target.phase,p.target.variant,p.target.attack});
        put32(bytes,p.target.frame);
        for(auto field:practice_fields)put32(bytes,p.settings.*field);
        bytes.insert(bytes.end(),{Byte(p.settings.rank_lock),Byte(p.settings.timedown),Byte(p.settings.fixed_seed)});
    }
    for (const auto& stage : tape.stages) {
        bytes.push_back(stage.stage);
        put32(bytes, stage.step);
        put32(bytes, stage.score);
    }
    if (tape.scores) bytes.insert(bytes.end(), tape.scores->begin(), tape.scores->end());
    for (const auto& step : tape.steps) {
        put16(bytes, step.held);
        bytes.push_back(Byte(step.shift));
        bytes.push_back(Byte(step.save_failed));
        put16(bytes, step.host_refreshes);
        bytes.push_back(step.pacing);
        put16(bytes, std::uint16_t(step.polls.size()));
        for (const auto& poll : step.polls) {
            switch (poll.operation) {
            case pc98_input::Operation::reset: bytes.push_back(0); break;
            case pc98_input::Operation::sense: bytes.push_back(1); break;
            default: throw std::runtime_error("invalid native replay input operation");
            }
            put16(bytes, poll.value.actions);
            bytes.push_back(Byte(poll.value.shift));
        }
    }
    const auto size = bytes.size() - payload_start;
    for (unsigned i = 0; i < 4; ++i) bytes[header_bytes + 1 + i] = Byte(size >> (8 * i));
    // A too-small destination means the raw representation is no larger.
    Bytes compressed(size - 1);
    auto written = uLongf(compressed.size());
    const auto result = compress2(compressed.data(), &written, bytes.data() + payload_start,
                                  uLong(size), Z_BEST_COMPRESSION);
    if (result == Z_OK) {
        bytes[header_bytes] = deflate_payload;
        bytes.resize(payload_start);
        bytes.insert(bytes.end(), compressed.begin(), compressed.begin() + written);
    } else {
        require(result == Z_BUF_ERROR, "cannot compress native replay payload");
    }
    const auto crc = payload_crc(bytes);
    for (unsigned i = 0; i < 4; ++i) bytes[header_bytes - 4 + i] = Byte(crc >> (8 * i));
    return bytes;
}

Tape decode_payload(Reader in, std::uint16_t file_version) {
    const bool has_index = file_version >= version_v2;
    const bool has_pacing = file_version >= version_v3;
    const auto step_bytes = has_pacing ? step_bytes_v3 : (has_index ? step_bytes_v2 : step_bytes_v1);
    Tape tape;
    tape.seed = in.u32();
    tape.assets = in.u32();
    tape.clock_ns = in.u32();
    tape.clock_ns |= std::uint64_t(in.u32()) << 32;
    tape.options = {in.byte(), in.byte(), in.byte(), in.byte(), in.byte(), in.flag()};
    tape.character = in.byte();
    tape.shot = in.byte();
    tape.extra = in.flag();
    tape.restart_guard = in.flag();
    const auto score_size = in.u32();
    const auto step_count = in.u32();
    if (has_index) {
        tape.ending = static_cast<Ending>(in.byte());
        const auto stage_count = in.byte();
        tape.final_score = in.u32();
        unsigned flags=file_version==version_v6 ? 3 : file_version==version_v5 ? 1 : 0;
        if(file_version>=version) {
            require(in.remaining()>=logic_timing_bytes,"truncated native replay logic timing");
            flags=in.byte();
            require(flags==0 || flags==1 || flags==3,"invalid native replay logic timing flags");
            const auto read_ns=[&]{const auto low=in.u32();return low|(std::uint64_t(in.u32())<<32);};
            tape.logic_timing=LogicTiming{read_ns(),read_ns()};
        }
        if(flags&1) {
            require(in.remaining()>=practice_bytes,"truncated practice replay metadata");
            auto& p=tape.practice_entry.emplace();
            p.clean_boss_start=(flags&2)!=0;
            p.target.stage=in.byte();p.target.kind=practice::TargetKind(in.byte());
            p.target.boss=in.byte();p.target.phase=in.byte();p.target.variant=in.byte();p.target.attack=in.byte();
            p.target.frame=in.u32();
            for(auto field:practice_fields)p.settings.*field=in.u32();
            p.settings.rank_lock=in.flag();p.settings.timedown=in.flag();p.settings.fixed_seed=in.flag();
        }
        require(stage_count <= max_stages && stage_count <= in.remaining() / stage_bytes,
                "invalid native replay stage count");
        tape.stages.reserve(stage_count);
        for (unsigned i = 0; i < stage_count; ++i)
            tape.stages.push_back({in.byte(), in.u32(), in.u32()});
    }
    validate_metadata(tape, step_count);
    if (score_size != no_scores) {
        require(score_size <= max_scores, "native replay score snapshot too large");
        tape.scores = in.blob(score_size);
    }
    require(step_count <= max_steps && step_count <= in.remaining() / step_bytes,
            "invalid native replay step count");
    tape.steps.reserve(step_count);
    std::size_t polls = 0;
    for (std::uint32_t i = 0; i < step_count; ++i) {
        Step step;
        step.held = in.u16();
        step.shift = in.flag();
        step.save_failed = in.flag();
        if (has_index) step.host_refreshes = in.u16();
        if (has_pacing) {
            step.pacing = in.byte();
            require(step.pacing <= max_pacing, "invalid native replay pacing");
        }
        const auto count = in.u16();
        const auto remaining_steps = (step_count - i - 1) * step_bytes;
        require(in.remaining() >= remaining_steps && count <= max_step_polls &&
                count <= max_polls - polls && count <= (in.remaining() - remaining_steps) / poll_bytes,
                "invalid native replay input poll count");
        polls += count;
        step.polls.reserve(count);
        for (unsigned j = 0; j < count; ++j) {
            const auto operation = in.byte();
            require(operation <= 1, "invalid native replay input operation");
            step.polls.push_back({operation ? pc98_input::Operation::sense : pc98_input::Operation::reset,
                                  {in.u16(), in.flag()}});
        }
        tape.steps.push_back(std::move(step));
    }
    require(in.remaining() == 0, "unexpected bytes after native replay steps");
    return tape;
}

Tape decode(const Bytes& bytes) {
    require(bytes.size() >= header_bytes, "truncated native replay header");
    require(std::equal(magic.begin(), magic.end(), bytes.begin()), "not a native TH04 replay");
    Reader in(bytes, magic.size());
    const auto file_version = in.u16();
    require(file_version >= version_v1 && file_version <= version, "unsupported native replay version");
    require(in.u32() == payload_crc(bytes), "native replay checksum mismatch");
    if (file_version < version_v4) {
        const auto metadata_bytes = file_version >= version_v2 ? metadata_bytes_v2 : metadata_bytes_v1;
        require(in.remaining() >= metadata_bytes && in.remaining() <= max_payload,
                "invalid native replay payload size");
        return decode_payload(in, file_version);
    }

    require(in.remaining() >= envelope_bytes, "truncated native replay compression envelope");
    const auto mode = in.byte();
    const auto size = in.u32();
    require(size >= metadata_bytes_v2 && size <= max_payload, "invalid native replay payload size");
    if (mode == raw_payload) {
        require(in.remaining() == size, "invalid native replay raw payload size");
        return decode_payload(in, file_version);
    }
    require(mode == deflate_payload, "unsupported native replay compression mode");
    require(in.remaining() != 0 && in.remaining() < size, "invalid native replay compressed payload size");
    Bytes payload(size);
    auto written = uLongf(payload.size());
    auto consumed = uLong(in.remaining());
    // uncompress2 reports the consumed bytes so a stream plus trailing data is invalid.
    require(uncompress2(payload.data(), &written, in.data(), &consumed) == Z_OK &&
                written == size && consumed == in.remaining(), "invalid native replay compressed payload");
    return decode_payload(Reader(payload, 0), file_version);
}

struct Temporary {
    fs::path directory, file;
    ~Temporary() {
        if (!directory.empty()) {
            std::error_code ignored;
            if (!file.empty()) fs::remove(file, ignored);
            fs::remove(directory, ignored);
        }
    }
};

std::string padded(std::uint64_t value, std::size_t width) {
    const auto digits = std::to_string(value);
    return std::string(width - digits.size(), '0') + digits;
}

bool slot_entry_exists(const fs::path& path) {
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (error && error != std::errc::no_such_file_or_directory)
        throw fs::filesystem_error("cannot inspect native replay slot", path, error);
    return fs::exists(status);
}

bool collision(const std::error_code& error, const fs::path& path) {
    if (error == std::errc::file_exists) return true;
    std::error_code ignored;
    return fs::exists(fs::symlink_status(path, ignored));
}

bool publish(const fs::path& from, const fs::path& to) {
#ifdef _WIN32
    // No replacement and no cross-volume copy: this is a same-volume rename.
    if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
    const std::error_code error(int(GetLastError()), std::system_category());
#else
    // Plain POSIX rename would replace an existing destination. Linking the
    // closed file makes it visible in one operation and fails on collision.
    std::error_code error;
    fs::create_hard_link(from, to, error);
    if (!error) return true;
#endif
    if (collision(error, to)) return false;
    throw fs::filesystem_error("cannot publish native replay", from, to, error);
}
void stage_recording(Temporary& temporary, const fs::path& replay_directory,
                     const std::string& prefix, const Bytes& bytes) {
    fs::create_directories(replay_directory);
    // Reserve our staging directory exclusively; never truncate another
    // writer's data, and keep incomplete recordings out of the replay list.
    for (unsigned attempt = 0; attempt < 1000 && temporary.directory.empty(); ++attempt) {
        auto candidate = replay_directory / (".pending-" + prefix + padded(attempt, 3));
        std::error_code error;
        if (fs::create_directory(candidate, error)) temporary.directory = std::move(candidate);
        else if (error && !collision(error, candidate))
            throw fs::filesystem_error("cannot reserve native replay temporary directory", candidate, error);
    }
    require(!temporary.directory.empty(), "cannot reserve native replay temporary directory");
    temporary.file = temporary.directory / "recording";
    std::ofstream out(temporary.file, std::ios::binary);
    require(bool(out), "cannot create native replay temporary file");
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    out.close();
    require(bool(out), "cannot write native replay temporary file");
}

void replace_regular_slot(const fs::path& from, const fs::path& to) {
    // symlink_status examines the slot entry itself, not a link's target.
    require(fs::is_regular_file(fs::symlink_status(to)), "native replay slot is not a regular file");
#ifdef _WIN32
    // Some reparse points (other than symlinks) can also report as regular files.
    const auto attributes = GetFileAttributesW(to.c_str());
    require(attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT),
            "native replay slot is not a regular file");
    if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const std::error_code error(int(GetLastError()), std::system_category());
        throw fs::filesystem_error("cannot replace native replay slot", from, to, error);
    }
#else
    fs::rename(from, to);
#endif
}
} // namespace

unsigned LogicTiming::slowdown_tenths() const {
    if(!scheduled_ns || elapsed_ns<=scheduled_ns)return 0;
    // Scale in integers after validating the recorded nanosecond totals.
    return unsigned(((elapsed_ns-scheduled_ns)*1000+elapsed_ns/2)/elapsed_ns);
}

fs::path save(const fs::path& replay_directory, const Tape& tape) {
    const auto bytes = encode(tape);
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const auto prefix = "TH04-" + padded(now < 0 ? 0 : std::uint64_t(now), 20) + '-';
    Temporary temporary;
    stage_recording(temporary, replay_directory, prefix, bytes);

    for (unsigned attempt = 0; attempt < 1000; ++attempt) {
        auto target = replay_directory / (prefix + padded(attempt, 3) + extension);
        if (publish(temporary.file, target)) return target;
    }
    throw std::runtime_error("cannot allocate unique native replay filename");
}

fs::path slot_path(const fs::path& replay_directory, unsigned slot) {
    require(slot < slot_count, "native replay slot is out of range");
    return replay_directory / ("slot-" + padded(slot, 2) + extension);
}

std::optional<fs::path> existing_slot_path(const fs::path& replay_directory, unsigned slot) {
    auto path = slot_path(replay_directory, slot);
    if (slot_entry_exists(path)) return path;
    path.replace_extension(legacy_extension);
    if (slot_entry_exists(path)) return path;
    return std::nullopt;
}

fs::path save_slot(const fs::path& replay_directory, unsigned slot, const Tape& tape, bool overwrite) {
    const auto target = slot_path(replay_directory, slot);
    auto legacy = target;
    legacy.replace_extension(legacy_extension);
    require(overwrite || !slot_entry_exists(legacy), "native replay slot is occupied");
    const auto bytes = encode(tape);
    Temporary temporary;
    stage_recording(temporary, replay_directory, target.stem().string() + '-', bytes);
    if (!publish(temporary.file, target)) {
        require(overwrite, "native replay slot is occupied");
        replace_regular_slot(temporary.file, target);
    }
    return target;
}

Tape load(const fs::path& path) {
    require(fs::is_regular_file(path), "native replay is not a regular file");
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    require(bool(in), "cannot open native replay");
    const auto length = static_cast<std::streamoff>(in.tellg());
    require(length >= std::streamoff(header_bytes) && length <= std::streamoff(max_bytes),
            "invalid native replay file size");
    in.seekg(0);
    Bytes bytes(static_cast<std::size_t>(length));
    in.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size()));
    require(bool(in) && in.peek() == std::char_traits<char>::eof() && !in.bad(),
            "cannot read complete native replay");
    return decode(bytes);
}

std::vector<fs::path> list(const fs::path& replay_directory) {
    std::vector<fs::path> paths;
    if (!fs::exists(replay_directory)) return paths;
    for (const auto& entry : fs::directory_iterator(replay_directory)) {
        const auto suffix = entry.path().extension();
        if ((suffix == extension || suffix == legacy_extension) && fs::is_regular_file(entry.symlink_status()))
            paths.push_back(entry.path());
    }
    std::sort(paths.rbegin(), paths.rend());
    return paths;
}

} // namespace th04::portable::native_replay
