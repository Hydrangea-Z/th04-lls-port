#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

#include "menu_state.hpp"
#include "practice_settings.hpp"

namespace th04::portable::practice {

enum class TargetKind : std::uint8_t { stage, chapter, midboss, boss };
enum class Boss : std::uint8_t { orange = 1, kurumi, elly, marisa, reimu, yuuka5, yuuka6, mugetsu, gengetsu };

struct Target {
    std::uint8_t stage = 0;
    TargetKind kind = TargetKind::stage;
    std::uint32_t frame = 0;
    std::uint8_t boss = 0, phase = 0, variant = 0, attack = 0; // attack = native mode + 1, zero preserves old IDs

    constexpr bool operator==(const Target& other) const {
        return stage == other.stage && kind == other.kind && frame == other.frame &&
            boss == other.boss && phase == other.phase && variant == other.variant && attack == other.attack;
    }
};

// An unused attack ID identifies a strict native enrage start without
// changing the wire format or the meaning of old Timedown recordings.
inline constexpr std::uint8_t enraged_attack=255;
constexpr bool enraged_start(Target target) {return target.kind==TargetKind::boss && target.attack==enraged_attack;}

constexpr bool timedown_supported(Target target) {
    return target.stage == 6 && target.kind == TargetKind::boss && target.variant == 0 && target.attack == 0 &&
        ((target.boss == std::uint8_t(Boss::mugetsu) && (target.phase == 2 || target.phase == 6)) ||
         (target.boss == std::uint8_t(Boss::gengetsu) && ((target.phase >= 2 && target.phase <= 5) || target.phase == 8)));
}

struct TargetEntry {
    Target target;
    std::string_view label;
};

struct Catalog {
    const TargetEntry* first = nullptr;
    std::size_t count = 0;

    constexpr const TargetEntry* begin() const { return first; }
    constexpr const TargetEntry* end() const { return count ? first + count : first; }
    constexpr std::size_t size() const { return count; }
    constexpr const TargetEntry& operator[](std::size_t i) const { return first[i]; }
};

namespace detail {

// Stock chapter frames and additional STD anchors from TH04-practice-research.md.
// Chapters start clean; a listed wave is not a checkpoint of a played route.
inline constexpr TargetEntry stage1[]{
    {{0, TargetKind::stage, 0}, "Stage Start"},
    {{0, TargetKind::chapter, 600}, "Opening Pairs"},
    {{0, TargetKind::chapter, 1320}, "Four-Enemy Waves"},
    {{0, TargetKind::chapter, 2000}, "Returning Pairs"},
    {{0, TargetKind::midboss, 3100}, "Midboss Start"},
    {{0, TargetKind::chapter, 3400}, "Clean #6/#7 Waves"},
    {{0, TargetKind::chapter, 4600}, "Mixed Late Waves"},
    {{0, TargetKind::chapter, 5800}, "Final #14 Waves"},
};
inline constexpr TargetEntry stage2[]{
    {{1, TargetKind::stage, 0}, "Stage Start"},
    {{1, TargetKind::chapter, 1080}, "Four-Enemy Waves"},
    {{1, TargetKind::chapter, 1600}, "Ten-Enemy Formation"},
    {{1, TargetKind::midboss, 2600}, "Midboss Start"},
    {{1, TargetKind::chapter, 2800}, "Clean #12 Pairs"},
    {{1, TargetKind::chapter, 5000}, "Mixed Six-Enemy Waves"},
    {{1, TargetKind::chapter, 6500}, "Late #15 Pairs"},
};
inline constexpr TargetEntry stage3[]{
    {{2, TargetKind::stage, 0}, "Stage Start"},
    {{2, TargetKind::chapter, 724}, "Opening #4 Waves"},
    {{2, TargetKind::midboss, 1600}, "Midboss Start"},
    {{2, TargetKind::chapter, 2100}, "Six-Enemy Formations"},
    {{2, TargetKind::chapter, 3220}, "First #6 Waves"},
    {{2, TargetKind::chapter, 4200}, "First #7 Pairs"},
    {{2, TargetKind::chapter, 4700}, "Mixed #6/#7 Waves"},
    {{2, TargetKind::chapter, 5188}, "Returning #0 Waves"},
    {{2, TargetKind::chapter, 5920}, "Late #6 Waves"},
    {{2, TargetKind::chapter, 6300}, "Late #7 Pairs"},
    {{2, TargetKind::chapter, 6608}, "Mixed #4/#5 Pairs"},
    {{2, TargetKind::chapter, 7200}, "Repeated #8 Waves"},
};
inline constexpr TargetEntry stage4[]{
    {{3, TargetKind::stage, 0}, "Stage Start"},
    {{3, TargetKind::chapter, 1400}, "Mixed #12/#13 Pair"},
    {{3, TargetKind::chapter, 2100}, "Alternating Fives"},
    {{3, TargetKind::midboss, 2800}, "Midboss 1 Start"},
    {{3, TargetKind::chapter, 3400}, "Clean #2/#3 Pairs"},
    {{3, TargetKind::chapter, 4200}, "#10 Pairs"},
    {{3, TargetKind::chapter, 5200}, "#10 Triples"},
    {{3, TargetKind::midboss, 5600}, "Midboss 2 Start"},
    {{3, TargetKind::chapter, 6500}, "Clean #4 Waves"},
    {{3, TargetKind::chapter, 8200}, "#14 Pairs"},
    {{3, TargetKind::chapter, 9700}, "Solo #14 Waves"},
    {{3, TargetKind::chapter, 10600}, "Eight-Enemy Formations"},
    {{3, TargetKind::chapter, 11000}, "#15 Pairs"},
    {{3, TargetKind::chapter, 12200}, "Final #11 Waves"},
};
inline constexpr TargetEntry stage5[]{
    {{4, TargetKind::stage, 0}, "Stage Start"},
    {{4, TargetKind::chapter, 700}, "Alternating #1/#2"},
    {{4, TargetKind::chapter, 1200}, "Paired #1/#2 Waves"},
    {{4, TargetKind::chapter, 2200}, "Converging #3/#4"},
    {{4, TargetKind::chapter, 3200}, "Alternating Reprise"},
    {{4, TargetKind::chapter, 3800}, "Eight-Enemy Echelon"},
    {{4, TargetKind::chapter, 4500}, "Continuous Rings"},
};
inline constexpr TargetEntry stage6[]{
    {{5, TargetKind::stage, 0}, "Stage Start"},
    {{5, TargetKind::chapter, 1400}, "Mixed #13/#14 Pairs"},
    {{5, TargetKind::chapter, 3100}, "Alternating Fives"},
    {{5, TargetKind::chapter, 3700}, "Late Waves from #9"},
    {{5, TargetKind::chapter, 4900}, "Twelve-Enemy Finale"},
};
inline constexpr TargetEntry extra[]{
    {{6, TargetKind::stage, 0}, "Stage Start"},
    {{6, TargetKind::chapter, 1100}, "First Five-Enemy Waves"},
    {{6, TargetKind::chapter, 2000}, "#4 Pairs"},
    {{6, TargetKind::chapter, 2700}, "Mixed Four-Enemy Waves"},
    {{6, TargetKind::chapter, 3550}, "Solo #9/#10 Waves"},
    {{6, TargetKind::chapter, 4200}, "Returning Fives"},
    {{6, TargetKind::chapter, 4600}, "Solo #12 Waves"},
    {{6, TargetKind::midboss, 5400}, "Midboss Start"},
    {{6, TargetKind::chapter, 8000}, "#13 Pairs"},
    {{6, TargetKind::chapter, 9000}, "Solo #15/#16 Waves"},
    {{6, TargetKind::chapter, 9900}, "Late #18 Pairs"},
    {{6, TargetKind::chapter, 10400}, "Final #17 Waves"},
};

constexpr TargetEntry boss_entry(unsigned stage, Boss actor, unsigned phase, std::string_view label, unsigned variant = 0) {
    return {{std::uint8_t(stage), TargetKind::boss, 0, std::uint8_t(actor), std::uint8_t(phase),
        std::uint8_t(variant)}, label};
}

// Phase IDs follow the internal actor state. Elly's displayed groups and
// Marisa's variants share one internal phase; Mugetsu's display skips phases.
inline constexpr TargetEntry orange[]{
    boss_entry(0, Boss::orange, 0, "Orange Start"),
    boss_entry(0, Boss::orange, 1, "Orange Phase 1"),
    boss_entry(0, Boss::orange, 2, "Orange Phase 2"),
    boss_entry(0, Boss::orange, 3, "Orange Phase 3"),
    boss_entry(0, Boss::orange, 4, "Orange Phase 4"),
};
inline constexpr TargetEntry kurumi[]{
    boss_entry(1, Boss::kurumi, 0, "Kurumi Start"),
    boss_entry(1, Boss::kurumi, 1, "Kurumi Phase 1"),
    boss_entry(1, Boss::kurumi, 2, "Kurumi Phase 2"),
    boss_entry(1, Boss::kurumi, 3, "Kurumi Phase 3"),
    boss_entry(1, Boss::kurumi, 4, "Kurumi Phase 4"),
    boss_entry(1, Boss::kurumi, 5, "Kurumi Phase 5"),
};
inline constexpr TargetEntry elly[]{
    boss_entry(2, Boss::elly, 0, "Elly Start"),
    boss_entry(2, Boss::elly, 1, "Elly Scythe Entrance"),
    {{2, TargetKind::boss, 7900, std::uint8_t(Boss::elly), 1, 0}, "Elly Scythe (Waves)"},
    {{2, TargetKind::boss, 8900, std::uint8_t(Boss::elly), 1, 0}, "Elly Scythe (Late)"},
    boss_entry(2, Boss::elly, 2, "Elly Phase 2"),
    boss_entry(2, Boss::elly, 3, "Elly Attack Group 1"),
    boss_entry(2, Boss::elly, 3, "Elly Attack Group 2", 1),
    boss_entry(2, Boss::elly, 3, "Elly Attack Group 3", 2),
    boss_entry(2, Boss::elly, 3, "Elly Attack Group 4", 3),
    boss_entry(2, Boss::elly, 3, "Elly Attack Group 5", 4),
};
inline constexpr TargetEntry marisa[]{
    boss_entry(3, Boss::marisa, 0, "Marisa Start"),
    boss_entry(3, Boss::marisa, 1, "Marisa Phase 1"),
    boss_entry(3, Boss::marisa, 2, "Marisa Original Attack"),
    boss_entry(3, Boss::marisa, 2, "Marisa Variant 1", 1),
    boss_entry(3, Boss::marisa, 2, "Marisa Variant 2", 2),
    boss_entry(3, Boss::marisa, 2, "Marisa Variant 3", 3),
};
inline constexpr TargetEntry reimu[]{
    boss_entry(3, Boss::reimu, 0, "Reimu Start"),
    boss_entry(3, Boss::reimu, 1, "Reimu Phase 1"),
    boss_entry(3, Boss::reimu, 2, "Reimu Phase 2"),
    boss_entry(3, Boss::reimu, 3, "Reimu Transition 3"),
    boss_entry(3, Boss::reimu, 4, "Reimu Phase 4"),
    boss_entry(3, Boss::reimu, 5, "Reimu Transition 5"),
    boss_entry(3, Boss::reimu, 6, "Reimu Phase 6"),
    boss_entry(3, Boss::reimu, 7, "Reimu Transition 7"),
    boss_entry(3, Boss::reimu, 8, "Reimu Phase 8"),
    boss_entry(3, Boss::reimu, 9, "Reimu Phase 9"),
    boss_entry(3, Boss::reimu, 10, "Reimu Transition 10"),
    boss_entry(3, Boss::reimu, 11, "Reimu Phase 11"),
};
inline constexpr TargetEntry yuuka5[]{
    boss_entry(4, Boss::yuuka5, 0, "Yuuka I Start"),
    boss_entry(4, Boss::yuuka5, 1, "Yuuka I Phase 1"),
    boss_entry(4, Boss::yuuka5, 2, "Yuuka I Phase 2"),
    boss_entry(4, Boss::yuuka5, 3, "Yuuka I Return 3"),
    boss_entry(4, Boss::yuuka5, 4, "Yuuka I Charge 4"),
    boss_entry(4, Boss::yuuka5, 5, "Yuuka I Phase 5"),
    boss_entry(4, Boss::yuuka5, 6, "Yuuka I Return 6"),
    boss_entry(4, Boss::yuuka5, 7, "Yuuka I Charge 7"),
    boss_entry(4, Boss::yuuka5, 8, "Yuuka I Phase 8"),
    boss_entry(4, Boss::yuuka5, 9, "Yuuka I Return 9"),
    boss_entry(4, Boss::yuuka5, 10, "Yuuka I Charge 10"),
    boss_entry(4, Boss::yuuka5, 11, "Yuuka I Phase 11"),
    boss_entry(4, Boss::yuuka5, 12, "Yuuka I Return 12"),
    boss_entry(4, Boss::yuuka5, 13, "Yuuka I Laser 13"),
    boss_entry(4, Boss::yuuka5, 14, "Yuuka I Phase 14"),
    boss_entry(4, Boss::yuuka5, 15, "Yuuka I Return 15"),
    boss_entry(4, Boss::yuuka5, 16, "Yuuka I Laser 16"),
    boss_entry(4, Boss::yuuka5, 17, "Yuuka I Final Barrage"),
};
inline constexpr TargetEntry yuuka6[]{
    boss_entry(5, Boss::yuuka6, 0, "Yuuka II Start"),
    boss_entry(5, Boss::yuuka6, 1, "Yuuka II Phase 1"),
    boss_entry(5, Boss::yuuka6, 2, "Yuuka II Phase 2"),
    boss_entry(5, Boss::yuuka6, 3, "Yuuka II Return 3"),
    boss_entry(5, Boss::yuuka6, 4, "Yuuka II Phase 4"),
    boss_entry(5, Boss::yuuka6, 5, "Yuuka II Vanish 5"),
    boss_entry(5, Boss::yuuka6, 6, "Yuuka II Wave 6"),
    boss_entry(5, Boss::yuuka6, 7, "Yuuka II Return 7"),
    boss_entry(5, Boss::yuuka6, 8, "Yuuka II Mirror 8"),
    boss_entry(5, Boss::yuuka6, 9, "Yuuka II Vanish 9"),
    boss_entry(5, Boss::yuuka6, 10, "Yuuka II Wave 10"),
    boss_entry(5, Boss::yuuka6, 11, "Yuuka II Return 11"),
    boss_entry(5, Boss::yuuka6, 12, "Yuuka II Mirror 12"),
    boss_entry(5, Boss::yuuka6, 13, "Yuuka II Return 13"),
    boss_entry(5, Boss::yuuka6, 14, "Yuuka II Phase 14"),
    boss_entry(5, Boss::yuuka6, 15, "Yuuka II Transition 15"),
    boss_entry(5, Boss::yuuka6, 16, "Yuuka II Final Barrage"),
};
inline constexpr TargetEntry extra_bosses[]{
    boss_entry(6, Boss::mugetsu, 0, "Mugetsu Start"),
    boss_entry(6, Boss::mugetsu, 2, "Mugetsu Phase 1"),
    boss_entry(6, Boss::mugetsu, 4, "Mugetsu Phase 2"),
    boss_entry(6, Boss::mugetsu, 6, "Mugetsu Phase 3"),
    boss_entry(6, Boss::gengetsu, 0, "Gengetsu Start"),
    boss_entry(6, Boss::gengetsu, 1, "Gengetsu Phase 1"),
    boss_entry(6, Boss::gengetsu, 2, "Gengetsu Phase 2"),
    boss_entry(6, Boss::gengetsu, 3, "Gengetsu Phase 3"),
    boss_entry(6, Boss::gengetsu, 4, "Gengetsu Phase 4"),
    boss_entry(6, Boss::gengetsu, 5, "Gengetsu Phase 5"),
    boss_entry(6, Boss::gengetsu, 6, "Gengetsu Phase 6"),
    boss_entry(6, Boss::gengetsu, 7, "Gengetsu Phase 7"),
    boss_entry(6, Boss::gengetsu, 8, "Gengetsu Phase 8"),
};

// Additional anchors observe an attack's own mode transition. They never
// replace or renumber the saved phase/variant entries above.
constexpr TargetEntry attack_entry(unsigned stage,Boss actor,unsigned phase,unsigned mode,std::string_view label,unsigned variant=0) {
    auto result=boss_entry(stage,actor,phase,label,variant);
    result.target.attack=std::uint8_t(mode+1);
    return result;
}
inline constexpr TargetEntry orange_attacks[]{
    attack_entry(0,Boss::orange,2,1,"Rotating fans"), attack_entry(0,Boss::orange,2,2,"Aimed twin fans"),
    attack_entry(0,Boss::orange,2,3,"Ring volley"), attack_entry(0,Boss::orange,2,4,"Twin rotating rings"),
};
inline constexpr TargetEntry kurumi_attacks[]{
    attack_entry(1,Boss::kurumi,2,1,"Ray attack 1"), attack_entry(1,Boss::kurumi,2,2,"Ray attack 2"),
    attack_entry(1,Boss::kurumi,2,3,"Ray attack 3"), attack_entry(1,Boss::kurumi,4,1,"Ray attack 1"),
    attack_entry(1,Boss::kurumi,4,2,"Ray attack 2"), attack_entry(1,Boss::kurumi,4,3,"Ray attack 3"),
};
inline constexpr TargetEntry elly_attacks[]{
    attack_entry(2,Boss::elly,3,0,"Scythe and fans"), attack_entry(2,Boss::elly,3,1,"Sweeping fans"),
    attack_entry(2,Boss::elly,3,2,"Scythe and rings",1), attack_entry(2,Boss::elly,3,3,"Turning spread",1),
    attack_entry(2,Boss::elly,3,4,"Scythe and aimed shots",2), attack_entry(2,Boss::elly,3,5,"Reversing spread",2),
    attack_entry(2,Boss::elly,3,6,"Scythe and aimed rings",3), attack_entry(2,Boss::elly,3,7,"Four-way rings",3),
    attack_entry(2,Boss::elly,3,8,"Scythe and dense rings",4),
};
inline constexpr TargetEntry marisa_attacks[]{
    attack_entry(3,Boss::marisa,2,0,"Deploy four bits"),
};
inline constexpr TargetEntry reimu_attacks[]{
    attack_entry(3,Boss::reimu,2,1,"Aimed spread"), attack_entry(3,Boss::reimu,4,3,"Gather and rings"),
    attack_entry(3,Boss::reimu,6,1,"Random shots into rings"), attack_entry(3,Boss::reimu,8,1,"Crossing fans"),
    attack_entry(3,Boss::reimu,9,1,"Aimed stacks"),
};
inline constexpr TargetEntry yuuka5_attacks[]{
    attack_entry(4,Boss::yuuka5,2,1,"Bullet clouds"), attack_entry(4,Boss::yuuka5,5,1,"Bullet clouds"),
    attack_entry(4,Boss::yuuka5,8,1,"Bullet clouds"), attack_entry(4,Boss::yuuka5,11,1,"Aimed spread"),
    attack_entry(4,Boss::yuuka5,14,1,"Aimed spread"),
};
inline constexpr TargetEntry yuuka6_attacks[]{
    attack_entry(5,Boss::yuuka6,2,1,"Spinning rings"), attack_entry(5,Boss::yuuka6,2,2,"Gravity"),
    attack_entry(5,Boss::yuuka6,8,0,"Dual lasers"), attack_entry(5,Boss::yuuka6,8,1,"Dual spreads"),
    attack_entry(5,Boss::yuuka6,12,0,"Dual lasers"), attack_entry(5,Boss::yuuka6,12,1,"Dual spreads"),
    attack_entry(5,Boss::yuuka6,14,1,"Growing rings"), attack_entry(5,Boss::yuuka6,14,2,"Chasing crosses"),
};
inline constexpr TargetEntry extra_attacks[]{
    attack_entry(6,Boss::mugetsu,2,1,"Cloud rings"), attack_entry(6,Boss::mugetsu,2,2,"Cross turns"),
    attack_entry(6,Boss::mugetsu,2,3,"Random turns"),
    attack_entry(6,Boss::gengetsu,2,1,"Twin spreads"), attack_entry(6,Boss::gengetsu,3,1,"Turning gather"),
    attack_entry(6,Boss::gengetsu,4,1,"Aimed spread"), attack_entry(6,Boss::gengetsu,5,1,"Bullet columns"),
};

constexpr TargetEntry rage_entry(unsigned stage,Boss actor,unsigned phase,std::string_view label) {
    auto entry=boss_entry(stage,actor,phase,label);
    entry.target.attack=enraged_attack;
    return entry;
}
inline constexpr TargetEntry orange_rage[]{rage_entry(0,Boss::orange,4,"Spiral finale - Enraged")};
inline constexpr TargetEntry yuuka5_rage[]{rage_entry(4,Boss::yuuka5,13,"Laser 13 - Enraged"),
    rage_entry(4,Boss::yuuka5,16,"Laser 16 - Enraged")};
inline constexpr TargetEntry extra_rage[]{
    rage_entry(6,Boss::mugetsu,2,"Accelerating rings - Enraged"),
    rage_entry(6,Boss::mugetsu,6,"Final rings - Enraged"),
    rage_entry(6,Boss::gengetsu,2,"Rings - Enraged"),rage_entry(6,Boss::gengetsu,3,"Bouncing shots - Enraged"),
    rage_entry(6,Boss::gengetsu,4,"Cycling shots - Enraged"),rage_entry(6,Boss::gengetsu,5,"Mirrored spread - Enraged"),
    rage_entry(6,Boss::gengetsu,8,"Twin clusters - Enraged"),
};

template <std::size_t N, std::size_t M>
constexpr std::array<TargetEntry, N + M> combine(const TargetEntry (&stage)[N], const TargetEntry (&actors)[M]) {
    std::array<TargetEntry, N + M> result{};
    for (std::size_t i = 0; i < N; ++i) result[i] = stage[i];
    for (std::size_t i = 0; i < M; ++i) result[N + i] = actors[i];
    return result;
}

template <std::size_t N, std::size_t M>
constexpr std::array<TargetEntry,N+M> combine(const std::array<TargetEntry,N>& base,const TargetEntry (&extra)[M]) {
    std::array<TargetEntry,N+M> out{};
    for(std::size_t i=0;i<N;++i)out[i]=base[i];
    for(std::size_t i=0;i<M;++i)out[N+i]=extra[i];
    return out;
}

template <std::size_t N>
constexpr Catalog entries(const std::array<TargetEntry, N>& table) { return {table.data(), table.size()}; }

inline constexpr auto stage1_full = combine(combine(combine(stage1, orange),orange_attacks),orange_rage);
inline constexpr auto stage2_full = combine(combine(stage2, kurumi),kurumi_attacks);
inline constexpr auto stage3_full = combine(combine(stage3, elly),elly_attacks);
inline constexpr auto stage4_reimu = combine(combine(stage4, marisa),marisa_attacks);
inline constexpr auto stage4_marisa = combine(combine(stage4, reimu),reimu_attacks);
inline constexpr auto stage5_full = combine(combine(combine(stage5, yuuka5),yuuka5_attacks),yuuka5_rage);
inline constexpr auto stage6_full = combine(combine(stage6, yuuka6),yuuka6_attacks);
inline constexpr auto extra_full = combine(combine(combine(extra, extra_bosses),extra_attacks),extra_rage);
inline constexpr std::array<Catalog, 7> catalogs{
    entries(stage1_full), entries(stage2_full), entries(stage3_full), entries(stage4_reimu),
    entries(stage5_full), entries(stage6_full), entries(extra_full),
};

} // namespace detail

constexpr Catalog catalog(unsigned stage, unsigned character = 0) {
    if (stage == 3 && character == 1) return detail::entries(detail::stage4_marisa);
    return stage < detail::catalogs.size() ? detail::catalogs[stage] : Catalog{};
}

constexpr std::string_view stage_label(unsigned stage) {
    constexpr std::string_view labels[]{
        "Stage 1", "Stage 2", "Stage 3", "Stage 4", "Stage 5", "Stage 6", "Extra",
    };
    return stage < detail::catalogs.size() ? labels[stage] : std::string_view{};
}

constexpr const TargetEntry* find_target(Target target, unsigned character = 0) {
    for (const auto& entry : catalog(target.stage, character)) {
        if (entry.target == target) return &entry;
    }
    return nullptr;
}

constexpr std::string_view boss_name(Boss boss) {
    switch(boss) {
    case Boss::orange:return "Orange"; case Boss::kurumi:return "Kurumi"; case Boss::elly:return "Elly";
    case Boss::marisa:return "Marisa"; case Boss::reimu:return "Reimu";
    case Boss::yuuka5:return "Yuuka I"; case Boss::yuuka6:return "Yuuka II";
    case Boss::mugetsu:return "Mugetsu"; case Boss::gengetsu:return "Gengetsu";
    }
    return {};
}
// Nominal HP at the damage gate, not a synthetic HP assignment. Zero means
// whole fight and negative values denote entrances/transitions outside HP groups.
constexpr int attack_group(Target t) {
    if(!t.phase)return 0;
    const auto p=t.phase;
    switch(Boss(t.boss)) {
    case Boss::orange:return p==2?3050:p==3?1950:p==4?450:-1;
    case Boss::kurumi:return p==2?4800:p==3?3300:p==4?2050:p==5?550:-1;
    case Boss::elly: {
        constexpr int gates[]{6000,4700,3300,2100,700};
        return p==1?-2:p==3?gates[t.variant]:-1;
    }
    case Boss::marisa: {
        constexpr int gates[]{6000,4500,2500,1000};
        return p==2?gates[t.variant]:-1;
    }
    case Boss::reimu: {
        constexpr int gates[]{-1,-1,9100,-1,7900,-1,6300,-1,4500,2700,-1,900};
        return gates[p];
    }
    case Boss::yuuka5: {
        constexpr int gates[]{-1,-1,9000,-1,7900,7100,-1,6000,5200,-1,4100,3300,-1,2100,2100,-1,900,900};
        return gates[p];
    }
    case Boss::yuuka6: {
        constexpr int gates[]{-1,-1,13300,-1,10600,-1,7600,-1,7600,-1,5400,-1,5400,-1,3400,-1,1200};
        return gates[p];
    }
    case Boss::mugetsu:return p==2?9400:3700;
    case Boss::gengetsu: {
        constexpr int gates[]{-1,-1,18700,14700,12700,8900,5500,5500,3000};
        return gates[p];
    }
    }
    return -1;
}

constexpr bool visible_start(Target target) {
    return target.kind!=TargetKind::boss || attack_group(target)!=-1;
}

inline std::string group_label(int group) {
    if(group==0)return "Whole Fight";
    if(group==-1)return "Transition";
    if(group==-2)return "Scythe & Stage Waves";
    return std::to_string(group)+" HP group";
}

inline std::string_view attack_label(const TargetEntry& e) {
    const auto t=e.target;
    if(t.attack || attack_group(t)<=0)return e.label;
    switch(Boss(t.boss)) {
    case Boss::orange:return t.phase==2?"Opening triple rings":t.phase==3?"Moving shots":"Spiral finale";
    case Boss::kurumi:return t.phase==2||t.phase==4?"Ray rotation":t.phase==3?"Turning bullets":"Stacked finale";
    case Boss::elly:return "Group start";
    case Boss::marisa:return t.variant ? "Group start (four bits)" : "Bitless opening";
    case Boss::reimu:return t.phase==2?"Sweeping fans":t.phase==4?"Spinning orbs":t.phase==6||t.phase==9?"Pellet cloud":t.phase==8?"Orb stream":"Final barrage";
    case Boss::yuuka5:return t.phase==13||t.phase==16?"Fixed laser":t.phase==17?"Mirrored streams":
        t.phase==4||t.phase==7||t.phase==10?"Charge attack":t.phase<11?"Sweep":"Accelerating rings";
    case Boss::yuuka6:return t.phase==2?"Turning rings":t.phase==4?"Safety circles":t.phase==6||t.phase==10?"Wave entrance":
        t.phase==8||t.phase==12?"Mirror setup":t.phase==14?"Rotating rings":"Alternating rings";
    case Boss::mugetsu:return t.phase==2?"Accelerating rings":t.phase==4?"Teleport / random rings":"Final rings";
    case Boss::gengetsu: {
        constexpr std::string_view names[]{"","","Rings","Bouncing shots","Cycling shots","Mirrored spread","Wave rebound","Random rings","Twin clusters"};
        return names[t.phase];
    }
    }
    return e.label;
}

enum class Row : std::uint8_t {
    stage, category, boss, group, target, lives, bombs, power, dream, rank, rank_lock, score, point_items, graze, seed,
    advanced, start, back, count,
};
enum class AdvancedRow : std::uint8_t {
    continues, extends, misses, bombs_used, power_overflow,
    reset, back, count,
};
enum class ResultKind : std::uint8_t { none, start, back };

struct Result {
    ResultKind kind = ResultKind::none;
    Target target{};
    Settings settings{};
};

class State {
public:
    State() : State(false) {}
    explicit State(bool extra_unlocked) : State(extra_unlocked, {}, 0) {}
    State(bool extra_unlocked, const menu::Options& options, unsigned character, bool show_advanced=false)
        : character_(character), normal_rank_(options.rank), extra_unlocked_(extra_unlocked),
          show_advanced_(show_advanced) {
        settings_.lives = options.lives;
        settings_.bombs = options.bombs;
        settings_.performance = initial_performance_[normal_rank_];
    }

    std::size_t row() const { return row_; }
    bool advanced() const { return advanced_; }
    bool editing_number() const { return editing_number_; }
    bool direct_entry() const { return number_range().max>=100; }
    bool repeats_number() const { return !editing_number_ && number_range().max>=10; }
    std::size_t row_count() const { return advanced_ ? unsigned(AdvancedRow::count) : unsigned(Row::count); }
    bool row_visible(std::size_t r) const {
        if(advanced_)return true;
        if(r==unsigned(Row::advanced))return show_advanced_;
        if(r==unsigned(Row::boss))return boss_category() && stage_==6;
        if(r==unsigned(Row::group))return boss_category();
        return true;
    }
    std::uint8_t stage() const { return stage_; }
    std::size_t target_index() const { return target_; }
    const TargetEntry& target() const { return catalog(stage_, character_)[target_]; }
    bool boss_category() const { return target().target.kind == TargetKind::boss; }
    const Settings& selected_settings() const { return settings_; }
    bool restore(Target id, const Settings& settings) {
        if (id.stage>6 || (id.stage==6 && !extra_unlocked_)) return false;
        const auto entries=catalog(id.stage,character_);
        const auto* found=find_target(id,character_);
        if (!found || settings.lives<1 || settings.lives>15 || settings.bombs>15 ||
            settings.power<1 || settings.power>128 || settings.dream>7 ||
            settings.score>max_starting_score || settings.score%10 || settings.continues>3 || settings.extends>10 ||
            settings.misses>255 || settings.bombs_used>255 || settings.point_items>255 ||
            settings.graze>999 || settings.power_overflow>42) return false;
        // Keep legacy IDs loadable by the replay engine; the setup menu
        // falls back to the nearest preceding combat entry for old saves.
        if(!visible_start(id)) {
            while(found!=entries.begin()) {
                --found;
                if(found->target.kind==TargetKind::boss && found->target.boss==id.boss &&
                   visible_start(found->target))break;
            }
        } else if(settings.timedown && timedown_supported(id)) {
            auto rage=id;rage.attack=enraged_attack;
            if(const auto* entry=find_target(rage,character_))found=entry;
        }
        stage_=id.stage;target_=std::size_t(found-entries.begin());settings_=settings;
        const auto rank=stage_==6 ? 4 : normal_rank_;
        if (settings_.performance<minimum_performance_[rank] || settings_.performance>maximum_performance_[rank])
            settings_.performance=initial_performance_[rank];
        settings_.timedown=false; // The menu exposes resolved Enraged IDs, not the legacy flag.
        return true;
    }
    bool number_key(int digit) {
        if (!direct_entry() || digit < -1 || digit > 9 || (!editing_number_ && digit<0)) return false;
        if (!editing_number_) begin_number_edit();
        if (digit<0) number_/=10;
        else {
            const auto n=(select_number_ ? 0 : number_)*10+unsigned(digit);
            // Retain one extra digit so an overlong entry cannot silently
            // commit its valid ten-digit prefix.
            if (n<=99'999'999'999ULL)number_=n;
        }
        select_number_=false;
        return true;
    }

    void arm_repeat(menu::Input direction,std::int64_t now) {
        using menu::Input;
        if(repeats_number() && (direction==Input::left || direction==Input::right)) {
            held_direction_=direction;repeat_at_=now+300'000'000;
        }
    }
    void release_repeat(menu::Input direction) {
        if(held_direction_==direction)stop_repeat();
    }
    void stop_repeat() {repeat_at_=0;}
    bool repeat(std::int64_t now) {
        if(!repeat_at_ || now<repeat_at_ || !repeats_number())return false;
        // Don't queue a burst of edits if the window missed a timer wake.
        repeat_at_=now+45'000'000;
        adjust_number(held_direction_==menu::Input::right,true);
        return true;
    }

    const char* label(std::size_t index) const {
        constexpr std::array<const char*, unsigned(Row::count)> setup_labels{
            "Stage", "Category", "Boss", "Attack Group", "Start Point", "Life Stock", "Bomb Stock", "Power", "Dream", "Rank",
            "Rank Lock", "Score", "Stage Point Items", "Stage Graze", "Seed", "Advanced Settings", "Start Practice", "Back",
        };
        constexpr std::array<const char*, unsigned(AdvancedRow::count)> advanced_labels{
            "Continues", "Extends", "Misses", "Bombs Used", "Power Overflow", "Reset Defaults", "Back",
        };
        return advanced_ ? advanced_labels[index] : setup_labels[index];
    }

    std::string value(std::size_t index) const {
        if(editing_number_ && index==row_)return number_display();
        if (advanced_) {
            switch (AdvancedRow(index)) {
            case AdvancedRow::continues: return std::to_string(settings_.continues);
            case AdvancedRow::extends: return std::to_string(settings_.extends);
            case AdvancedRow::misses: return std::to_string(settings_.misses);
            case AdvancedRow::bombs_used: return std::to_string(settings_.bombs_used);
            case AdvancedRow::power_overflow: return std::to_string(settings_.power_overflow);
            default: return {};
            }
        }
        switch (Row(index)) {
        case Row::stage: return std::string(stage_label(stage_));
        case Row::category: return boss_category() ? "Boss" : "Stage / Midboss";
        case Row::boss: return std::string(boss_name(Boss(target().target.boss)));
        case Row::group: return group_label(attack_group(target().target));
        case Row::target: return std::string(boss_category() ? attack_label(target()) : target().label);
        case Row::lives: return std::to_string(settings_.lives);
        case Row::bombs: return std::to_string(settings_.bombs);
        case Row::power: return std::to_string(settings_.power);
        case Row::dream: return std::to_string(settings_.dream);
        case Row::rank: return std::to_string(settings_.performance);
        case Row::rank_lock: return on_off(settings_.rank_lock);
        case Row::score: return editing_number_ && index == row_ ? number_display() : std::to_string(settings_.score);
        case Row::point_items: return std::to_string(settings_.point_items);
        case Row::graze: return std::to_string(settings_.graze);
        case Row::seed: return editing_number_ && index == row_ ? number_display() :
            (settings_.fixed_seed ? std::to_string(settings_.seed) : "Random");
        default: return {};
        }
    }

    Result handle(menu::Input input, bool fast = false) {
        using menu::Input;
        stop_repeat();
        if (editing_number_) {
            edit_number(input);
            return {};
        }
        switch (input) {
        case Input::cancel:
            if (!advanced_) return {ResultKind::back};
            close_advanced();
            break;
        case Input::confirm:
            if (direct_entry()) begin_number_edit();
            else if (advanced_) {
                if (row_ == unsigned(AdvancedRow::back)) close_advanced();
                else if (row_ == unsigned(AdvancedRow::reset)) reset_advanced(settings_);
                else step_row(true);
            } else if (row_ == unsigned(Row::advanced)) {
                advanced_ = true;
                row_ = unsigned(AdvancedRow::continues);
            } else if (row_ == unsigned(Row::back)) {
                return {ResultKind::back};
            } else if (row_ == unsigned(Row::start)) {
                auto launch_settings = settings_;
                // Keep the remembered values for when Advanced Settings is enabled again.
                if(!show_advanced_)reset_advanced(launch_settings);
                return {ResultKind::start, target().target, launch_settings};
            } else {
                step_row(true);
            }
            break;
        case Input::up:
        case Input::down:
            step_row(input == Input::down);
            break;
        case Input::left:
        case Input::right:
            if (number_range().value) adjust_number(input == Input::right, fast);
            else if (!advanced_) adjust_setup(input == Input::right);
            break;
        case Input::replay_quick_exit:break;
        }
        return {};
    }

private:
    static constexpr std::size_t move(std::size_t index, std::size_t count, bool forward, std::size_t delta = 1) {
        delta %= count;
        return (index + (forward ? delta : count - delta)) % count;
    }

    void step_row(bool forward) {
        do {row_=move(row_,row_count(),forward);} while(!row_visible(row_));
    }
    template<class Match>
    void cycle_target(bool forward,Match match) {
        const auto entries=catalog(stage_,character_);
        auto next=target_;
        do {next=move(next,entries.size(),forward);} while(!match(entries[next].target));
        target_=next;
        settings_.timedown=false;
    }
    void cycle_group(bool forward) {
        const auto entries=catalog(stage_,character_);
        const auto current=target().target;
        std::array<int,24> groups{};
        std::array<std::size_t,24> first{};
        std::size_t n=0,index=0;
        for(std::size_t i=0;i<entries.size();++i) {
            const auto id=entries[i].target;
            if(id.boss!=current.boss || !visible_start(id))continue;
            const auto group=attack_group(id);
            std::size_t j=0;
            while(j<n && groups[j]!=group)++j;
            if(j==n){groups[n]=group;first[n++]=i;}
            if(group==attack_group(current))index=j;
        }
        target_=first[move(index,n,forward)];
        settings_.timedown=false;
    }

    static const char* on_off(bool enabled) { return enabled ? "On" : "Off"; }

    static unsigned adjust(unsigned value, unsigned min, unsigned max, unsigned delta, bool forward) {
        if (forward) return value == max ? min : (max - value < delta ? max : value + delta);
        return value == min ? max : (value - min < delta ? min : value - delta);
    }

    struct NumberRange {
        std::uint32_t Settings::*value=nullptr;
        std::uint32_t min=0,max=0,step=1,fast=1;
    };
    NumberRange number_range() const {
        if(advanced_) switch(AdvancedRow(row_)) {
        case AdvancedRow::continues: return {&Settings::continues,0,3};
        case AdvancedRow::extends: return {&Settings::extends,0,10};
        case AdvancedRow::misses: return {&Settings::misses,0,255,1,10};
        case AdvancedRow::bombs_used: return {&Settings::bombs_used,0,255,1,10};
        case AdvancedRow::power_overflow: return {&Settings::power_overflow,0,42,1,5};
        default: return {};
        }
        switch(Row(row_)) {
        case Row::lives: return {&Settings::lives,1,15};
        case Row::bombs: return {&Settings::bombs,0,15};
        case Row::power: return {&Settings::power,1,128,1,10};
        case Row::dream: return {&Settings::dream,0,7};
        case Row::rank: {
            const auto rank=stage_==6 ? 4 : normal_rank_;
            return {&Settings::performance,minimum_performance_[rank],maximum_performance_[rank]};
        }
        case Row::score: return {&Settings::score,0,max_starting_score,10,100000};
        case Row::point_items: return {&Settings::point_items,0,255,1,10};
        case Row::graze: return {&Settings::graze,0,999,1,10};
        case Row::seed: return {&Settings::seed,0,std::numeric_limits<std::uint32_t>::max(),1,256};
        default: return {};
        }
    }
    void adjust_number(bool forward,bool fast) {
        const auto r=number_range();
        if(r.value==&Settings::seed)adjust_seed(forward,fast);
        else if(r.value)settings_.*r.value=adjust(settings_.*r.value,r.min,r.max,fast ? r.fast : r.step,forward);
    }
    void begin_number_edit() {
        stop_repeat();editing_number_=select_number_=true;
        number_=settings_.*number_range().value;
    }
    std::string number_display() const {
        const auto r=number_range();
        const auto digits=std::to_string(number_);
        if(number_<r.min || number_>r.max)return digits+" (out of range)";
        if(number_%r.step)return digits+" (ends in 0 required)";
        return select_number_ ? "["+digits+"]" : digits+"_";
    }
    void edit_number(menu::Input input) {
        if(input==menu::Input::cancel)editing_number_=false;
        if(input!=menu::Input::confirm)return;
        const auto r=number_range();
        if(number_<r.min || number_>r.max || number_%r.step)return;
        settings_.*r.value=std::uint32_t(number_);
        if(r.value==&Settings::seed)settings_.fixed_seed=true;
        editing_number_=false;
    }

    void adjust_seed(bool forward, bool fast) {
        constexpr auto max_seed = std::numeric_limits<std::uint32_t>::max();
        if (!settings_.fixed_seed) {
            settings_.fixed_seed = true;
            settings_.seed = forward ? 0 : max_seed;
        } else if (settings_.seed == (forward ? max_seed : 0)) {
            settings_.fixed_seed = false;
            settings_.seed = 0;
        } else {
            settings_.seed = adjust(settings_.seed, 0, max_seed, fast ? 256 : 1, forward);
        }
    }

    void adjust_setup(bool forward) {
        switch (Row(row_)) {
        case Row::stage: {
            const auto stage_count = detail::catalogs.size() - (extra_unlocked_ ? 0 : 1);
            stage_ = std::uint8_t(move(stage_, stage_count, forward));
            target_ = 0;
            const auto rank = stage_ == 6 ? 4 : normal_rank_;
            if (settings_.performance < minimum_performance_[rank] || settings_.performance > maximum_performance_[rank]) {
                settings_.performance = initial_performance_[rank];
            }
            settings_.timedown = false;
            break;
        }
        case Row::category: {
            const auto entries=catalog(stage_,character_);
            if (boss_category()) target_=0;
            else for(std::size_t i=0;i<entries.size();++i) if(entries[i].target.kind==TargetKind::boss){target_=i;break;}
            settings_.timedown=false;
            break;
        }
        case Row::boss:
            if(row_visible(row_)) {
                const auto actor=target().target.boss;
                cycle_target(forward,[&](Target t){return t.boss && t.boss!=actor && !t.phase;});
            }
            break;
        case Row::group:
            if(boss_category())cycle_group(forward);
            break;
        case Row::target: {
            const auto selected=target().target;
            cycle_target(forward,[&](Target t){return selected.kind!=TargetKind::boss ?
                t.kind!=TargetKind::boss : t.boss==selected.boss && attack_group(t)==attack_group(selected);});
            break;
        }
        case Row::rank_lock: settings_.rank_lock = !settings_.rank_lock; break;
        default: break;
        }
    }

    void close_advanced() {
        advanced_ = false;
        row_ = unsigned(Row::advanced);
    }

    static void reset_advanced(Settings& settings) {
        settings.continues = settings.extends = settings.misses = settings.bombs_used = 0;
        settings.power_overflow = 0;
    }

    static constexpr unsigned minimum_performance_[]{4, 11, 20, 22, 16};
    static constexpr unsigned maximum_performance_[]{16, 24, 32, 34, 20};
    static constexpr unsigned initial_performance_[]{16, 16, 20, 22, 16};
    Settings settings_{};
    std::size_t row_ = 0;
    std::uint8_t stage_ = 0;
    std::size_t target_ = 0;
    unsigned character_ = 0, normal_rank_ = 1;
    bool extra_unlocked_ = false, show_advanced_ = false, advanced_ = false, editing_number_ = false, select_number_ = false;
    std::uint64_t number_ = 0;
    menu::Input held_direction_=menu::Input::left;
    std::int64_t repeat_at_=0;
};

} // namespace th04::portable::practice
