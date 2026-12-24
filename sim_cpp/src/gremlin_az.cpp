// Multi-Ply Two-Player Information-Set MCTS + Spatial-Equivariant AlphaZero
// for The Friday Balagan Gremlin! (Random 1-versus-3, zero-reprint 72 cards).
//
// Strictly enforces two-sided zero-cheating firewalls:
//   - Team search accepts ONLY const TeamObs& (no gremlin_hand, gremlin_deck, chore_deck, tool_deck, seed)
//   - Gremlin search accepts ONLY const GremObs& (no chore_deck, tool_deck, boxed_*, seed)
//
// Build: make -C sim_cpp build/shabbat_gremlin_az

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "cards.hpp"
#include "gaz2_net.hpp"
#include "json_min.hpp"
#include "prng.hpp"

namespace shabbat::gaz {

using shabbat::FastRng;
using shabbat::Mulberry32;
using shabbat::make_reshuffle_rng;
using shabbat::shuffle_with_mulberry;

template <typename T, uint8_t Cap>
struct Vec {
    uint8_t sz = 0;
    T d[Cap]{};
    void clear() noexcept { sz = 0; }
    bool empty() const noexcept { return sz == 0; }
    void push(T v) noexcept { if (sz < Cap) d[sz++] = v; }
    T pop_front() noexcept {
        T v = d[0];
        for (uint8_t i = 1; i < sz; ++i) d[i - 1] = d[i];
        --sz;
        return v;
    }
    bool contains(T v) const noexcept {
        for (uint8_t i = 0; i < sz; ++i) if (d[i] == v) return true;
        return false;
    }
    bool erase_first(T v) noexcept {
        for (uint8_t i = 0; i < sz; ++i) {
            if (d[i] == v) {
                for (uint8_t j = i + 1; j < sz; ++j) d[j - 1] = d[j];
                --sz;
                return true;
            }
        }
        return false;
    }
    bool operator==(const Vec& o) const noexcept {
        if (sz != o.sz) return false;
        for (uint8_t i = 0; i < sz; ++i) if (d[i] != o.d[i]) return false;
        return true;
    }
};

constexpr uint8_t TEAM_ACTS = 73;
constexpr uint8_t TA_MOVE = 0, TA_IC = 9, TA_IC_OK = 18, TA_TIDY = 19, TA_TEAM = 20;
constexpr uint8_t TA_PU = 21, TA_DEL = 25, TA_SNACK = 26, TA_AVIEL = 30, TA_END = 31;
constexpr uint8_t TA_LURE = 32, TA_GIVE = 41, TA_TAKE = 57;
constexpr uint8_t GREM_ACTS = 27;  // card_idx (0..2) * 9 + slot (0..8)

struct Mask73 {
    uint64_t lo = 0;
    uint16_t hi = 0;
    void clear() noexcept { lo = 0; hi = 0; }
    void set(uint8_t a) noexcept { if (a < 64) lo |= 1ULL << a; else hi |= static_cast<uint16_t>(1u << (a - 64)); }
    bool test(uint8_t a) const noexcept { return (a < 64) ? ((lo & (1ULL << a)) != 0) : ((hi & (1u << (a - 64))) != 0); }
    int count() const noexcept { return __builtin_popcountll(lo) + __builtin_popcount(hi); }
};

enum class GPhase : uint8_t { TEAM_TURN = 0, TEAM_IC2 = 1, GREMLIN_TURN = 2, TEAM_WIN = 3, GREMLIN_WIN = 4 };
enum class GLoss : uint8_t { NONE = 0, SHABBAT_CLOCK = 1, TOTAL_BALAGAN = 2 };

struct GremConfig {
    uint8_t rhythm = 3;             // 0=raw, 1=inter2, 2=end2, 3=end3
    uint8_t balagan_limit = 5;      // 4 or 5 Blocked rooms (shipped: 5)
    uint8_t clock_len = 6;          // 5, 6, or 7 Clocks
    uint8_t start_tools = 2;        // 1, 2, or 3 face-up Tools
    bool box_aviel = true;          // exact printed one-time Cousin Aviel
    bool allow_lure = false;        // exact printed Team actions (no Snack Lure)
    bool tool_on_team_chore = true; // flip 1 Tool on Team Chore completion (max 3)
    uint8_t grem_plays = 3;         // 2 or 3 plays for end2/end3 (shipped: 3)
    bool operator==(const GremConfig& o) const noexcept = default;
};

static const char* rhythm_name(uint8_t r) noexcept {
    if (r == 3) return "end3";
    if (r == 2) return "end2";
    if (r == 1) return "inter2";
    return "raw";
}

static uint8_t parse_rhythm(const std::string& s) noexcept {
    if (s == "end3") return 3;
    if (s == "end2") return 2;
    if (s == "inter2") return 1;
    return 0;
}

static std::string cfg_label(const GremConfig& c) {
    std::ostringstream oss;
    oss << rhythm_name(c.rhythm) << "_gp" << int(c.grem_plays)
        << "_b" << int(c.balagan_limit) << "_c" << int(c.clock_len)
        << "_t" << int(c.start_tools) << "_tc" << (c.tool_on_team_chore ? 1 : 0)
        << "_ba" << (c.box_aviel ? 1 : 0) << "_l" << (c.allow_lure ? 1 : 0);
    return oss.str();
}

static uint8_t steps_per_round_for(const GremConfig& c) noexcept {
    if (c.rhythm == 0) return 6;
    if (c.rhythm == 1) return 5;
    return static_cast<uint8_t>(3 + c.grem_plays);
}

static bool is_grem_step(const GremConfig& c, uint8_t step) noexcept {
    if (c.rhythm == 0) return (step % 2) == 1;
    if (c.rhythm == 1) return (step == 1 || step == 4);
    return step >= 3;
}

struct GremState {
    uint32_t seed = 1;
    uint8_t total_chores = 10;
    GremConfig cfg{};
    uint8_t gremlin_helper = 0;
    uint8_t team_order[3] = {1, 2, 3};
    uint8_t step_in_round = 0;
    uint8_t round_num = 1;
    uint16_t total_turns = 1;
    uint8_t active_helper = 1;
    uint8_t actions_rem = 2;
    bool mommy_free_used = false;
    int8_t ic_pick1 = -1;
    GPhase phase = GPhase::TEAM_TURN;
    GLoss loss = GLoss::NONE;

    uint32_t rooms_mask = 0;
    uint8_t room_ids[9]{};
    uint8_t room_zones[9]{};
    uint8_t helper_pos[4]{};
    Vec<uint8_t, 3> boxed_rooms;

    Vec<uint8_t, 8> carried[4];
    Vec<uint8_t, 4> chore_row;
    Vec<uint8_t, 18> chore_deck;
    Vec<uint8_t, 18> done_chores;
    Vec<uint8_t, 18> boxed_chores;
    uint32_t done_mask = 0;

    Vec<uint8_t, 8> clock_row;
    Vec<uint8_t, 5> boxed_clocks;
    uint8_t clock_flipped = 0;
    Vec<uint8_t, 3> clock_shields;

    Vec<uint8_t, 3> ready_tools;
    Vec<uint8_t, 10> tool_deck;
    Vec<uint8_t, 10> tool_discard;
    Vec<uint8_t, 3> boxed_tools;

    Vec<uint8_t, 3> gremlin_hand;
    Vec<uint8_t, 18> gremlin_deck;
    Vec<uint8_t, 18> gremlin_discard;
    Vec<uint8_t, 2> boxed_slows;

    uint16_t lures_used = 0, abba_guards = 0, handoffs_used = 0;
    uint8_t clock_rem() const noexcept { return static_cast<uint8_t>(clock_row.sz - clock_flipped); }
};

struct TeamCanon {
    int8_t prev_move = -1;
    bool did_ho = false;
    int8_t last_ho = -1;
    void reset() noexcept { *this = TeamCanon{}; }
    void reset_ho() noexcept { did_ho = false; last_ho = -1; }
};

// STRICT Team Observable State (NO gremlin_hand, gremlin_deck, chore_deck, tool_deck, seed!)
struct TeamObs {
    uint8_t total_chores = 6, gremlin_helper = 0, step_in_round = 0, round_num = 1;
    GremConfig cfg{};
    uint8_t team_order[3]{}, active_helper = 0, actions_rem = 2;
    bool mommy_free_used = false;
    int8_t ic_pick1 = -1;
    GPhase phase = GPhase::TEAM_TURN;
    uint32_t rooms_mask = 0;
    uint8_t room_zones[9]{};
    uint8_t helper_pos[4]{};
    Vec<uint8_t, 8> carried[4];
    Vec<uint8_t, 4> chore_row;
    uint8_t chore_deck_sz = 0, done_sz = 0;
    uint32_t seen_mission_mask = 0;
    uint8_t clock_rem = 6, clock_shields_sz = 0;
    Vec<uint8_t, 3> ready_tools;
    uint8_t tool_deck_sz = 0, boxed_tools_sz = 0;
    uint8_t gremlin_hand_sz = 0, gremlin_deck_sz = 0;
    Vec<uint8_t, 18> gremlin_discard;
    uint8_t boxed_slows_sz = 0;

    bool operator==(const TeamObs& o) const noexcept {
        if (total_chores != o.total_chores || !(cfg == o.cfg) || gremlin_helper != o.gremlin_helper ||
            step_in_round != o.step_in_round || round_num != o.round_num ||
            active_helper != o.active_helper || actions_rem != o.actions_rem ||
            mommy_free_used != o.mommy_free_used || ic_pick1 != o.ic_pick1 ||
            phase != o.phase || rooms_mask != o.rooms_mask || chore_deck_sz != o.chore_deck_sz ||
            done_sz != o.done_sz || seen_mission_mask != o.seen_mission_mask ||
            clock_rem != o.clock_rem || clock_shields_sz != o.clock_shields_sz ||
            tool_deck_sz != o.tool_deck_sz || boxed_tools_sz != o.boxed_tools_sz ||
            gremlin_hand_sz != o.gremlin_hand_sz ||
            gremlin_deck_sz != o.gremlin_deck_sz || boxed_slows_sz != o.boxed_slows_sz) return false;
        for (int i = 0; i < 9; ++i) if (room_zones[i] != o.room_zones[i]) return false;
        for (int h = 0; h < 4; ++h) if (helper_pos[h] != o.helper_pos[h] || !(carried[h] == o.carried[h])) return false;
        return chore_row == o.chore_row && ready_tools == o.ready_tools && gremlin_discard == o.gremlin_discard;
    }
};

// STRICT Gremlin Observable State (sees OWN hand; NO chore_deck, tool_deck, boxed_rooms/chores/clocks, seed!)
struct GremObs {
    uint8_t total_chores = 6, gremlin_helper = 0, step_in_round = 0, round_num = 1;
    GremConfig cfg{};
    uint32_t rooms_mask = 0;
    uint8_t room_zones[9]{};
    uint8_t helper_pos[4]{};
    Vec<uint8_t, 8> carried[4];
    Vec<uint8_t, 4> chore_row;
    uint8_t done_sz = 0, clock_rem = 6, clock_shields_sz = 0;
    uint8_t ready_tool_counts[3]{};
    uint8_t boxed_tools_sz = 0;
    Vec<uint8_t, 3> gremlin_hand;
    uint8_t gremlin_deck_sz = 0;
    Vec<uint8_t, 18> gremlin_discard;
    uint8_t boxed_slows_sz = 0;

    bool operator==(const GremObs& o) const noexcept {
        if (total_chores != o.total_chores || !(cfg == o.cfg) || gremlin_helper != o.gremlin_helper ||
            step_in_round != o.step_in_round || round_num != o.round_num ||
            rooms_mask != o.rooms_mask || done_sz != o.done_sz ||
            clock_rem != o.clock_rem || clock_shields_sz != o.clock_shields_sz ||
            boxed_tools_sz != o.boxed_tools_sz ||
            gremlin_deck_sz != o.gremlin_deck_sz || boxed_slows_sz != o.boxed_slows_sz) return false;
        for (int i = 0; i < 9; ++i) if (room_zones[i] != o.room_zones[i]) return false;
        for (int h = 0; h < 4; ++h) if (helper_pos[h] != o.helper_pos[h] || !(carried[h] == o.carried[h])) return false;
        for (int k = 0; k < 3; ++k) if (ready_tool_counts[k] != o.ready_tool_counts[k]) return false;
        return chore_row == o.chore_row && gremlin_hand == o.gremlin_hand && gremlin_discard == o.gremlin_discard;
    }
};

// ---------------------------------------------------------------------------
// Core Game Mechanics (identical to gremlin_lab.cpp + tool_on_tc & grem_plays)
// ---------------------------------------------------------------------------
static uint8_t ready_tc(const GremState& s, uint8_t k) noexcept {
    uint8_t c = 0;
    for (uint8_t i = 0; i < s.ready_tools.sz; ++i) if (TOOL_KIND_BY_IDX[s.ready_tools.d[i]] == k) ++c;
    return c;
}

static void draw_gremlin_cards(GremState& s) noexcept {
    while (s.gremlin_hand.sz < 3) {
        if (s.gremlin_deck.empty()) {
            if (s.gremlin_discard.empty()) break;
            Mulberry32 rng(static_cast<uint32_t>(s.seed + static_cast<uint32_t>(s.total_turns) * 6151u + static_cast<uint32_t>(s.round_num) * 97u + s.gremlin_hand.sz));
            s.gremlin_deck = s.gremlin_discard;
            shuffle_with_mulberry(s.gremlin_deck.d, s.gremlin_deck.sz, rng);
            s.gremlin_discard.clear();
        }
        s.gremlin_hand.push(s.gremlin_deck.pop_front());
    }
}

static void flip_one_tool(GremState& s) noexcept {
    if (s.ready_tools.sz >= 3) return;
    if (s.tool_deck.empty()) {
        if (s.tool_discard.empty()) return;
        Mulberry32 rng(static_cast<uint32_t>(s.seed + static_cast<uint32_t>(s.total_turns) * 4099u + static_cast<uint32_t>(s.round_num) * 257u));
        s.tool_deck = s.tool_discard;
        shuffle_with_mulberry(s.tool_deck.d, s.tool_deck.sz, rng);
        s.tool_discard.clear();
    }
    s.ready_tools.push(s.tool_deck.pop_front());
}

static GremState create_initial(uint8_t total_chores, uint32_t seed, int8_t forced_grem = -1, const GremConfig& cfg_in = GremConfig{}) noexcept {
    Mulberry32 rng(seed);
    GremState s{};
    GremConfig cfg = cfg_in;
    cfg.clock_len = static_cast<uint8_t>(std::clamp<int>(cfg.clock_len, 4, 8));
    cfg.start_tools = static_cast<uint8_t>(std::clamp<int>(cfg.start_tools, 1, 3));
    cfg.balagan_limit = static_cast<uint8_t>(std::clamp<int>(cfg.balagan_limit, 4, 5));
    if (cfg.rhythm == 3) { cfg.rhythm = 3; cfg.grem_plays = 3; }
    else if (cfg.rhythm == 2) { cfg.grem_plays = static_cast<uint8_t>(std::clamp<int>(cfg.grem_plays, 2, 3)); }
    else { cfg.grem_plays = (cfg.rhythm == 0) ? 3 : 2; }

    s.seed = seed;
    s.total_chores = total_chores;
    s.cfg = cfg;
    s.total_turns = 1;
    // Match TS: options.gremlinHelperId ?? SEAT_ORDER[Math.floor(rng() * 4)]
    s.gremlin_helper = (forced_grem >= 0 && forced_grem < 4)
        ? static_cast<uint8_t>(forced_grem)
        : static_cast<uint8_t>(rng.next_u32() >> 30);
    uint8_t ti = 0;
    for (uint8_t h = 0; h < 4; ++h) if (h != s.gremlin_helper) s.team_order[ti++] = h;

    // 2. Rooms shuffle
    uint8_t sr[12];
    for (uint8_t i = 0; i < 12; ++i) sr[i] = i;
    shuffle_with_mulberry(sr, 12, rng);
    for (int i = 0; i < 9; ++i) s.room_ids[i] = sr[i];
    for (int i = 9; i < 12; ++i) s.boxed_rooms.push(sr[i]);
    uint8_t pmask = 0;
    for (int i = 0; i < 9; ++i) pmask |= 1u << ROOM_ZONES_BY_IDX[s.room_ids[i]];
    for (uint8_t z = 0; z < 4; ++z) {
        if ((pmask & (1u << z)) == 0) {
            for (int j = 0; j < 3; ++j) {
                if (ROOM_ZONES_BY_IDX[s.boxed_rooms.d[j]] == z) {
                    std::swap(s.room_ids[8], s.boxed_rooms.d[j]);
                    break;
                }
            }
            break;
        }
    }
    for (int i = 0; i < 9; ++i) s.room_zones[i] = ROOM_ZONES_BY_IDX[s.room_ids[i]];
    s.rooms_mask = set_room_state(set_room_state(0, 1, ROOM_CLUTTERED), 7, ROOM_CLUTTERED);
    for (uint8_t h = 0; h < 4; ++h) s.helper_pos[h] = (h == s.gremlin_helper) ? 4 : HELPER_START_SLOTS[h];

    // 4. Separate Tools (matches TS order: Tools -> Slow-Downs -> Chores)
    uint8_t tl[10];
    for (uint8_t i = 0; i < 10; ++i) tl[i] = i;
    shuffle_with_mulberry(tl, 10, rng);
    for (uint8_t i = 0; i < cfg.start_tools; ++i) s.ready_tools.push(tl[i]);
    for (uint8_t i = cfg.start_tools; i < 10; ++i) s.tool_deck.push(tl[i]);

    // 5. Separate Slow-Downs
    uint8_t sl[18];
    for (uint8_t i = 0; i < 18; ++i) sl[i] = static_cast<uint8_t>(10 + i);
    shuffle_with_mulberry(sl, 18, rng);
    for (uint8_t i = 0; i < 18; ++i) s.gremlin_deck.push(sl[i]);
    draw_gremlin_cards(s);

    // 6. Deal Missions
    uint8_t ch[18];
    for (uint8_t i = 0; i < 18; ++i) ch[i] = i;
    shuffle_with_mulberry(ch, 18, rng);
    for (uint8_t i = 0; i < 4; ++i) s.chore_row.push(ch[i]);
    for (uint8_t i = 4; i < total_chores; ++i) s.chore_deck.push(ch[i]);
    for (uint8_t i = total_chores; i < 18; ++i) s.boxed_chores.push(ch[i]);

    // 7. Shabbat Clock
    uint8_t afternoon_clocks = static_cast<uint8_t>(cfg.clock_len - 1);
    for (uint8_t i = 0; i < afternoon_clocks; ++i) s.clock_row.push(i);
    s.clock_row.push(SHABBAT_BEGINS_CLOCK_IDX);
    for (uint8_t i = afternoon_clocks; i < 9; ++i) s.boxed_clocks.push(i);

    s.active_helper = s.team_order[0];
    return s;
}

static bool verify_72(const GremState& s, std::string* err = nullptr) {
    auto fail = [&](const char* m) { if (err) *err = m; return false; };
    uint32_t rb = 0;
    for (int i = 0; i < 9; ++i) rb |= 1u << s.room_ids[i];
    for (uint8_t i = 0; i < s.boxed_rooms.sz; ++i) rb |= 1u << s.boxed_rooms.d[i];
    if (rb != (1u << 12) - 1u) return fail("rooms");

    uint32_t cb = 0; int cn = 0;
    auto ac = [&](uint8_t c) { cb |= 1u << c; ++cn; };
    for (uint8_t i = 0; i < s.chore_row.sz; ++i) ac(s.chore_row.d[i]);
    for (uint8_t i = 0; i < s.chore_deck.sz; ++i) ac(s.chore_deck.d[i]);
    for (uint8_t i = 0; i < s.done_chores.sz; ++i) ac(s.done_chores.d[i]);
    for (uint8_t i = 0; i < s.boxed_chores.sz; ++i) ac(s.boxed_chores.d[i]);
    for (int h = 0; h < 4; ++h) for (uint8_t i = 0; i < s.carried[h].sz; ++i) ac(s.carried[h].d[i]);
    if (cn != 18 || cb != (1u << 18) - 1u) return fail("chores");

    uint32_t clkb = 0; int clkn = 0;
    for (uint8_t i = 0; i < s.clock_row.sz; ++i) { clkb |= 1u << s.clock_row.d[i]; ++clkn; }
    for (uint8_t i = 0; i < s.boxed_clocks.sz; ++i) { clkb |= 1u << s.boxed_clocks.d[i]; ++clkn; }
    if (clkn != 10 || clkb != (1u << 10) - 1u) return fail("clocks");

    uint32_t tb = 0; int tn = 0;
    auto at = [&](uint8_t t) { tb |= 1u << t; ++tn; };
    for (uint8_t i = 0; i < s.ready_tools.sz; ++i) at(s.ready_tools.d[i]);
    for (uint8_t i = 0; i < s.tool_deck.sz; ++i) at(s.tool_deck.d[i]);
    for (uint8_t i = 0; i < s.tool_discard.sz; ++i) at(s.tool_discard.d[i]);
    for (uint8_t i = 0; i < s.clock_shields.sz; ++i) at(s.clock_shields.d[i]);
    for (uint8_t i = 0; i < s.boxed_tools.sz; ++i) at(s.boxed_tools.d[i]);
    if (tn != 10 || tb != (1u << 10) - 1u) return fail("tools");

    uint32_t sb = 0; int sn = 0;
    auto asl = [&](uint8_t x) { sb |= 1u << x; ++sn; };
    for (uint8_t i = 0; i < s.gremlin_hand.sz; ++i) asl(static_cast<uint8_t>(s.gremlin_hand.d[i] - 10));
    for (uint8_t i = 0; i < s.gremlin_deck.sz; ++i) asl(static_cast<uint8_t>(s.gremlin_deck.d[i] - 10));
    for (uint8_t i = 0; i < s.gremlin_discard.sz; ++i) asl(static_cast<uint8_t>(s.gremlin_discard.d[i] - 10));
    for (uint8_t i = 0; i < s.boxed_slows.sz; ++i) asl(s.boxed_slows.d[i]);
    if (sn != 18 || sb != (1u << 18) - 1u) return fail("slows");
    return true;
}

static TeamObs to_team_obs(const GremState& s) noexcept {
    TeamObs o{};
    o.total_chores = s.total_chores; o.cfg = s.cfg; o.gremlin_helper = s.gremlin_helper;
    o.step_in_round = s.step_in_round; o.round_num = s.round_num;
    for (int i = 0; i < 3; ++i) o.team_order[i] = s.team_order[i];
    o.active_helper = s.active_helper; o.actions_rem = s.actions_rem;
    o.mommy_free_used = s.mommy_free_used; o.ic_pick1 = s.ic_pick1; o.phase = s.phase;
    o.rooms_mask = s.rooms_mask;
    std::memcpy(o.room_zones, s.room_zones, 9);
    for (int h = 0; h < 4; ++h) { o.helper_pos[h] = s.helper_pos[h]; o.carried[h] = s.carried[h]; }
    o.chore_row = s.chore_row; o.chore_deck_sz = s.chore_deck.sz; o.done_sz = s.done_chores.sz;
    uint32_t seen = s.done_mask;
    for (uint8_t i = 0; i < s.chore_row.sz; ++i) seen |= 1u << s.chore_row.d[i];
    for (int h = 0; h < 4; ++h) for (uint8_t i = 0; i < s.carried[h].sz; ++i) seen |= 1u << s.carried[h].d[i];
    o.seen_mission_mask = seen;
    o.clock_rem = s.clock_rem(); o.clock_shields_sz = s.clock_shields.sz;
    o.ready_tools = s.ready_tools; o.tool_deck_sz = s.tool_deck.sz; o.boxed_tools_sz = s.boxed_tools.sz;
    o.gremlin_hand_sz = s.gremlin_hand.sz; o.gremlin_deck_sz = s.gremlin_deck.sz;
    o.gremlin_discard = s.gremlin_discard; o.boxed_slows_sz = s.boxed_slows.sz;
    return o;
}

static GremObs to_grem_obs(const GremState& s) noexcept {
    GremObs o{};
    o.total_chores = s.total_chores; o.cfg = s.cfg; o.gremlin_helper = s.gremlin_helper;
    o.step_in_round = s.step_in_round; o.round_num = s.round_num;
    o.rooms_mask = s.rooms_mask;
    std::memcpy(o.room_zones, s.room_zones, 9);
    for (int h = 0; h < 4; ++h) { o.helper_pos[h] = s.helper_pos[h]; o.carried[h] = s.carried[h]; }
    o.chore_row = s.chore_row; o.done_sz = s.done_chores.sz;
    o.clock_rem = s.clock_rem(); o.clock_shields_sz = s.clock_shields.sz;
    for (uint8_t k = 0; k < 3; ++k) o.ready_tool_counts[k] = ready_tc(s, k);
    o.boxed_tools_sz = s.boxed_tools.sz;
    o.gremlin_hand = s.gremlin_hand; o.gremlin_deck_sz = s.gremlin_deck.sz;
    o.gremlin_discard = s.gremlin_discard; o.boxed_slows_sz = s.boxed_slows.sz;
    return o;
}

static GremState det_from_team(const TeamObs& o, FastRng& rng) noexcept {
    GremState s{};
    s.seed = rng.next_u32() | 1u;
    s.total_chores = o.total_chores; s.cfg = o.cfg; s.gremlin_helper = o.gremlin_helper;
    for (int i = 0; i < 3; ++i) s.team_order[i] = o.team_order[i];
    s.step_in_round = o.step_in_round; s.round_num = o.round_num;
    s.active_helper = o.active_helper; s.actions_rem = o.actions_rem;
    s.mommy_free_used = o.mommy_free_used; s.ic_pick1 = o.ic_pick1; s.phase = o.phase;
    s.rooms_mask = o.rooms_mask;
    std::memcpy(s.room_zones, o.room_zones, 9);
    for (int h = 0; h < 4; ++h) { s.helper_pos[h] = o.helper_pos[h]; s.carried[h] = o.carried[h]; }
    s.chore_row = o.chore_row;
    uint8_t uc[18], n = 0;
    for (uint8_t c = 0; c < 18; ++c) if ((o.seen_mission_mask & (1u << c)) == 0) uc[n++] = c;
    rng.shuffle(uc, n);
    for (uint8_t i = 0; i < o.chore_deck_sz && i < n; ++i) s.chore_deck.push(uc[i]);
    for (uint8_t i = o.chore_deck_sz; i < n; ++i) s.boxed_chores.push(uc[i]);
    for (uint8_t i = 0; i < o.done_sz; ++i) s.done_chores.push(i);

    uint8_t afternoon_clocks = static_cast<uint8_t>(o.cfg.clock_len - 1);
    for (uint8_t i = 0; i < afternoon_clocks; ++i) s.clock_row.push(i);
    s.clock_row.push(SHABBAT_BEGINS_CLOCK_IDX);
    for (uint8_t i = afternoon_clocks; i < 9; ++i) s.boxed_clocks.push(i);
    s.clock_flipped = static_cast<uint8_t>(o.cfg.clock_len - o.clock_rem);

    s.ready_tools = o.ready_tools;
    uint16_t used_t = 0;
    for (uint8_t i = 0; i < o.ready_tools.sz; ++i) used_t |= 1u << o.ready_tools.d[i];
    for (uint8_t t = 7; t <= 9; ++t) {
        if (used_t & (1u << t)) continue;
        if (s.clock_shields.sz < o.clock_shields_sz) { s.clock_shields.push(t); used_t |= 1u << t; }
        else if (s.boxed_tools.sz < o.boxed_tools_sz) { s.boxed_tools.push(t); used_t |= 1u << t; }
    }
    uint8_t ut[10], nt = 0;
    for (uint8_t t = 0; t < 10; ++t) if ((used_t & (1u << t)) == 0) ut[nt++] = t;
    rng.shuffle(ut, nt);
    for (uint8_t i = 0; i < o.tool_deck_sz && i < nt; ++i) s.tool_deck.push(ut[i]);
    for (uint8_t i = o.tool_deck_sz; i < nt; ++i) s.tool_discard.push(ut[i]);

    s.gremlin_discard = o.gremlin_discard;
    uint32_t disc_m = 0;
    for (uint8_t i = 0; i < o.gremlin_discard.sz; ++i) disc_m |= 1u << (o.gremlin_discard.d[i] - 10);
    if (o.boxed_slows_sz > 0) { s.boxed_slows.push(TIME_FLIES_SLOW_IDX); disc_m |= 1u << TIME_FLIES_SLOW_IDX; }
    uint8_t us[18], ns = 0;
    for (uint8_t i = 0; i < 18; ++i) if ((disc_m & (1u << i)) == 0) us[ns++] = static_cast<uint8_t>(10 + i);
    rng.shuffle(us, ns);
    for (uint8_t i = 0; i < o.gremlin_hand_sz && i < ns; ++i) s.gremlin_hand.push(us[i]);
    for (uint8_t i = o.gremlin_hand_sz; i < ns; ++i) s.gremlin_deck.push(us[i]);
    return s;
}

static GremState det_from_grem(const GremObs& o, FastRng& rng) noexcept {
    GremState s{};
    s.seed = rng.next_u32() | 1u;
    s.total_chores = o.total_chores; s.cfg = o.cfg; s.gremlin_helper = o.gremlin_helper;
    s.step_in_round = o.step_in_round; s.round_num = o.round_num;
    s.phase = GPhase::GREMLIN_TURN; s.rooms_mask = o.rooms_mask;
    std::memcpy(s.room_zones, o.room_zones, 9);
    uint8_t ti = 0;
    for (uint8_t h = 0; h < 4; ++h) {
        s.helper_pos[h] = o.helper_pos[h];
        s.carried[h] = o.carried[h];
        if (h != s.gremlin_helper) s.team_order[ti++] = h;
    }
    s.active_helper = s.team_order[0];
    s.chore_row = o.chore_row;

    // Sample unseen missions into chore_deck + boxed_chores strictly from GremObs
    uint32_t seen_m = 0;
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) seen_m |= 1u << o.chore_row.d[i];
    for (int h = 0; h < 4; ++h) for (uint8_t i = 0; i < o.carried[h].sz; ++i) seen_m |= 1u << o.carried[h].d[i];
    uint8_t uc[18], nc = 0;
    for (uint8_t c = 0; c < 18; ++c) if ((seen_m & (1u << c)) == 0) uc[nc++] = c;
    rng.shuffle(uc, nc);
    uint8_t carried_cnt = 0;
    for (int h = 0; h < 4; ++h) if (h != s.gremlin_helper) carried_cnt = static_cast<uint8_t>(carried_cnt + o.carried[h].sz);
    int rem_in_deck = static_cast<int>(o.total_chores) - static_cast<int>(o.done_sz) - static_cast<int>(o.chore_row.sz) - static_cast<int>(carried_cnt);
    if (rem_in_deck < 0) rem_in_deck = 0;
    uint8_t p = 0;
    for (uint8_t i = 0; i < o.done_sz && p < nc; ++i) s.done_chores.push(uc[p++]);
    for (int i = 0; i < rem_in_deck && p < nc; ++i) s.chore_deck.push(uc[p++]);
    while (p < nc) s.boxed_chores.push(uc[p++]);

    uint8_t afternoon_clocks = static_cast<uint8_t>(o.cfg.clock_len - 1);
    for (uint8_t i = 0; i < afternoon_clocks; ++i) s.clock_row.push(i);
    s.clock_row.push(SHABBAT_BEGINS_CLOCK_IDX);
    for (uint8_t i = afternoon_clocks; i < 9; ++i) s.boxed_clocks.push(i);
    s.clock_flipped = static_cast<uint8_t>(o.cfg.clock_len - o.clock_rem);

    uint8_t kbase[3] = {0, 4, 7};
    uint16_t used_t = 0;
    for (uint8_t k = 0; k < 3; ++k) {
        for (uint8_t c = 0; c < o.ready_tool_counts[k]; ++c) {
            uint8_t id = static_cast<uint8_t>(kbase[k] + c);
            s.ready_tools.push(id);
            used_t |= 1u << id;
        }
    }
    for (uint8_t t = 7; t <= 9; ++t) {
        if (used_t & (1u << t)) continue;
        if (s.clock_shields.sz < o.clock_shields_sz) { s.clock_shields.push(t); used_t |= 1u << t; }
        else if (s.boxed_tools.sz < o.boxed_tools_sz) { s.boxed_tools.push(t); used_t |= 1u << t; }
    }
    uint8_t ut[10], nt = 0;
    for (uint8_t t = 0; t < 10; ++t) if ((used_t & (1u << t)) == 0) ut[nt++] = t;
    rng.shuffle(ut, nt);
    for (uint8_t i = 0; i < nt; ++i) s.tool_deck.push(ut[i]);

    s.gremlin_hand = o.gremlin_hand;
    s.gremlin_discard = o.gremlin_discard;
    uint32_t used_s = 0;
    for (uint8_t i = 0; i < s.gremlin_hand.sz; ++i) used_s |= 1u << (s.gremlin_hand.d[i] - 10);
    for (uint8_t i = 0; i < s.gremlin_discard.sz; ++i) used_s |= 1u << (s.gremlin_discard.d[i] - 10);
    if (o.boxed_slows_sz > 0) { s.boxed_slows.push(TIME_FLIES_SLOW_IDX); used_s |= 1u << TIME_FLIES_SLOW_IDX; }
    uint8_t us[18], ns = 0;
    for (uint8_t i = 0; i < 18; ++i) if ((used_s & (1u << i)) == 0) us[ns++] = static_cast<uint8_t>(10 + i);
    rng.shuffle(us, ns);
    for (uint8_t i = 0; i < ns; ++i) s.gremlin_deck.push(us[i]);
    return s;
}

static void get_team_actions(const GremState& s, const TeamCanon& canon, Vec<uint8_t, 40>& out, Mask73* mask = nullptr) noexcept {
    out.clear();
    if (mask) mask->clear();
    auto push = [&](uint8_t a) { if (mask) mask->set(a); out.push(a); };
    if (s.phase == GPhase::TEAM_IC2) {
        push(TA_IC_OK);
        for (uint8_t r = static_cast<uint8_t>(s.ic_pick1 + 1); r < 9; ++r) {
            if (get_room_state(s.rooms_mask, r) == ROOM_CLUTTERED) push(static_cast<uint8_t>(TA_IC + r));
        }
        return;
    }
    if (s.phase != GPhase::TEAM_TURN) return;
    uint8_t act = s.active_helper, sl = s.helper_pos[act], rz = s.room_zones[sl];
    uint8_t rst = get_room_state(s.rooms_mask, sl);
    bool has_ap = s.actions_rem > 0;
    bool mf = (act == HELPER_MOMMY && !s.mommy_free_used);
    bool mate = false;
    for (uint8_t h = 0; h < 4; ++h) if (h != act && h != s.gremlin_helper && s.helper_pos[h] == sl) mate = true;
    bool nael_here = (s.gremlin_helper != HELPER_NAEL && s.helper_pos[HELPER_NAEL] == sl && rst == ROOM_CLUTTERED && mate);

    if (has_ap) {
        for (uint8_t dst = 0; dst < 9; ++dst) {
            if (dst == sl || static_cast<int8_t>(dst) == canon.prev_move) continue;
            if (act == HELPER_MEKIMI || (ORTHO_NEIGHBOR_MASKS[sl] & (1u << dst))) push(static_cast<uint8_t>(TA_MOVE + dst));
        }
        if (!canon.did_ho) {
            if (rst == ROOM_CLUTTERED || (rst == ROOM_BLOCKED && (mate || act == HELPER_ABBA))) push(TA_TIDY);
            if (mate && (rst == ROOM_CLEAR || nael_here)) {
                for (uint8_t i = 0; i < s.chore_row.sz; ++i) {
                    if (!CHORE_IS_ERRAND[s.chore_row.d[i]] && CHORE_START_ZONE[s.chore_row.d[i]] == rz) { push(TA_TEAM); break; }
                }
            }
            if (ready_tc(s, TOOL_ICE_COFFEE) > 0) {
                for (uint8_t r = 0; r < 9; ++r) if (get_room_state(s.rooms_mask, r) == ROOM_CLUTTERED) push(static_cast<uint8_t>(TA_IC + r));
            }
            if (ready_tc(s, TOOL_SNACK_SUMMONS) > 0) {
                for (uint8_t h = 0; h < 4; ++h) if (h != act && h != s.gremlin_helper && s.helper_pos[h] != sl) push(static_cast<uint8_t>(TA_SNACK + h));
            }
            if (ready_tc(s, TOOL_EARLY_PREP) > 0 && s.clock_shields.sz < s.clock_rem()) push(TA_AVIEL);
            if (s.cfg.allow_lure && s.helper_pos[s.gremlin_helper] == sl) {
                for (uint8_t dst = 0; dst < 9; ++dst) {
                    if (dst != sl && get_room_state(s.rooms_mask, dst) == ROOM_CLEAR) push(static_cast<uint8_t>(TA_LURE + dst));
                }
            }
        }
    }
    if ((has_ap || mf) && (rst == ROOM_CLEAR || (rst == ROOM_CLUTTERED && act == HELPER_MOMMY))) {
        if (!canon.did_ho) {
            uint8_t ezm = 0;
            for (uint8_t i = 0; i < s.chore_row.sz; ++i) {
                uint8_t c = s.chore_row.d[i];
                if (CHORE_IS_ERRAND[c] && CHORE_START_ZONE[c] == rz) {
                    uint8_t ez = static_cast<uint8_t>(CHORE_END_ZONE[c]);
                    if ((ezm & (1u << ez)) == 0) { ezm |= 1u << ez; push(static_cast<uint8_t>(TA_PU + ez)); }
                }
            }
        }
        for (uint8_t i = 0; i < s.carried[act].sz; ++i) {
            if (CHORE_END_ZONE[s.carried[act].d[i]] == static_cast<int8_t>(rz)) { push(TA_DEL); break; }
        }
    }
    if (mate) {
        for (uint8_t h = 0; h < 4; ++h) {
            if (h == act || h == s.gremlin_helper || s.helper_pos[h] != sl) continue;
            uint8_t ezm = 0;
            for (uint8_t i = 0; i < s.carried[h].sz; ++i) ezm |= 1u << CHORE_END_ZONE[s.carried[h].d[i]];
            for (uint8_t ez = 0; ez < 4; ++ez) {
                int8_t code = static_cast<int8_t>((h << 2) | ez);
                if ((ezm & (1u << ez)) && code >= canon.last_ho) push(static_cast<uint8_t>(TA_TAKE + code));
            }
        }
        uint8_t aez = 0;
        for (uint8_t i = 0; i < s.carried[act].sz; ++i) aez |= 1u << CHORE_END_ZONE[s.carried[act].d[i]];
        for (uint8_t h = 0; h < 4; ++h) {
            if (h == act || h == s.gremlin_helper || s.helper_pos[h] != sl) continue;
            for (uint8_t ez = 0; ez < 4; ++ez) {
                int8_t code = static_cast<int8_t>(16 | (h << 2) | ez);
                if ((aez & (1u << ez)) && code >= canon.last_ho) push(static_cast<uint8_t>(TA_GIVE + ((h << 2) | ez)));
            }
        }
    }
    push(TA_END);
}

static bool trigger_clock(GremState& s) noexcept {
    if (!s.clock_shields.empty()) {
        uint8_t sh = s.clock_shields.pop_front();
        if (s.cfg.box_aviel) s.boxed_tools.push(sh);
        else s.tool_discard.push(sh);
        return false;
    }
    if (s.clock_flipped < s.clock_row.sz) {
        uint8_t cid = s.clock_row.d[s.clock_flipped++];
        if (clock_is_shabbat_begins(cid)) {
            s.phase = GPhase::GREMLIN_WIN;
            s.loss = GLoss::SHABBAT_CLOCK;
            return true;
        }
    }
    return false;
}

static void advance_turn(GremState& s, TeamCanon& canon) noexcept {
    canon.reset();
    ++s.step_in_round;
    uint8_t spr = steps_per_round_for(s.cfg);
    if (s.step_in_round >= spr) {
        if (trigger_clock(s)) return;
        if (count_blocked_rooms(s.rooms_mask) >= s.cfg.balagan_limit) {
            s.phase = GPhase::GREMLIN_WIN;
            s.loss = GLoss::TOTAL_BALAGAN;
            return;
        }
        ++s.round_num;
        s.step_in_round = 0;
    }
    ++s.total_turns;
    if (is_grem_step(s.cfg, s.step_in_round)) {
        s.phase = GPhase::GREMLIN_TURN;
    } else {
        uint8_t ti = 0;
        if (s.cfg.rhythm == 0) ti = s.step_in_round / 2;
        else if (s.cfg.rhythm == 1) ti = (s.step_in_round == 0) ? 0 : ((s.step_in_round == 2) ? 1 : 2);
        else ti = s.step_in_round;
        s.active_helper = s.team_order[ti];
        s.actions_rem = 2;
        s.mommy_free_used = false;
        s.phase = GPhase::TEAM_TURN;
    }
}

static void finish_team_step(GremState& s, TeamCanon& canon) noexcept {
    while (s.chore_row.sz < 4 && !s.chore_deck.empty()) s.chore_row.push(s.chore_deck.pop_front());
    if (s.done_chores.sz >= s.total_chores) { s.phase = GPhase::TEAM_WIN; return; }
    s.phase = GPhase::TEAM_TURN;
    s.ic_pick1 = -1;
    if (s.actions_rem == 0) {
        uint8_t act = s.active_helper, sl = s.helper_pos[act];
        bool mf = (act == HELPER_MOMMY && !s.mommy_free_used && get_room_state(s.rooms_mask, sl) != ROOM_BLOCKED);
        if (mf) {
            uint8_t rz = s.room_zones[sl];
            for (uint8_t i = 0; i < s.chore_row.sz; ++i) {
                if (CHORE_IS_ERRAND[s.chore_row.d[i]] && CHORE_START_ZONE[s.chore_row.d[i]] == rz) return;
            }
            for (uint8_t i = 0; i < s.carried[act].sz; ++i) {
                if (CHORE_END_ZONE[s.carried[act].d[i]] == static_cast<int8_t>(rz)) return;
            }
        }
        advance_turn(s, canon);
    }
}

static bool apply_team_action(GremState& s, TeamCanon& canon, uint8_t a) noexcept {
    if (s.phase == GPhase::TEAM_IC2) {
        uint8_t tid = 255;
        for (uint8_t i = 0; i < s.ready_tools.sz; ++i) if (TOOL_KIND_BY_IDX[s.ready_tools.d[i]] == TOOL_ICE_COFFEE) { tid = s.ready_tools.d[i]; break; }
        if (tid == 255) return false;
        if (a >= TA_IC && a < TA_IC + 9) {
            uint8_t r2 = static_cast<uint8_t>(a - TA_IC);
            if (get_room_state(s.rooms_mask, r2) != ROOM_CLUTTERED) return false;
            s.rooms_mask = set_room_state(s.rooms_mask, r2, ROOM_CLEAR);
        } else if (a != TA_IC_OK) return false;
        s.rooms_mask = set_room_state(s.rooms_mask, static_cast<uint8_t>(s.ic_pick1), ROOM_CLEAR);
        s.ready_tools.erase_first(tid);
        s.tool_discard.push(tid);
        --s.actions_rem; canon.prev_move = -1;
        finish_team_step(s, canon);
        return true;
    }
    if (s.phase != GPhase::TEAM_TURN) return false;
    uint8_t act = s.active_helper, sl = s.helper_pos[act], rz = s.room_zones[sl];
    if (a < 9) {
        if (s.actions_rem == 0) return false;
        canon.prev_move = static_cast<int8_t>(sl); canon.reset_ho();
        s.helper_pos[act] = a; --s.actions_rem;
        finish_team_step(s, canon); return true;
    }
    if (a >= TA_IC && a < TA_IC + 9) {
        uint8_t r1 = static_cast<uint8_t>(a - TA_IC);
        bool hi = false;
        for (uint8_t r2 = static_cast<uint8_t>(r1 + 1); r2 < 9; ++r2) if (get_room_state(s.rooms_mask, r2) == ROOM_CLUTTERED) { hi = true; break; }
        if (!hi) {
            uint8_t tid = 255;
            for (uint8_t i = 0; i < s.ready_tools.sz; ++i) if (TOOL_KIND_BY_IDX[s.ready_tools.d[i]] == TOOL_ICE_COFFEE) { tid = s.ready_tools.d[i]; break; }
            if (tid == 255) return false;
            s.rooms_mask = set_room_state(s.rooms_mask, r1, ROOM_CLEAR);
            s.ready_tools.erase_first(tid); s.tool_discard.push(tid);
            --s.actions_rem; canon.prev_move = -1; finish_team_step(s, canon); return true;
        }
        s.ic_pick1 = static_cast<int8_t>(r1); s.phase = GPhase::TEAM_IC2; return true;
    }
    if (a == TA_TIDY) {
        s.rooms_mask = set_room_state(s.rooms_mask, sl, ROOM_CLEAR);
        --s.actions_rem; canon.prev_move = -1; finish_team_step(s, canon); return true;
    }
    if (a == TA_TEAM) {
        int8_t ch = -1;
        for (uint8_t i = 0; i < s.chore_row.sz; ++i) if (!CHORE_IS_ERRAND[s.chore_row.d[i]] && CHORE_START_ZONE[s.chore_row.d[i]] == rz) { ch = s.chore_row.d[i]; break; }
        if (ch < 0) return false;
        s.chore_row.erase_first(static_cast<uint8_t>(ch));
        s.done_chores.push(static_cast<uint8_t>(ch)); s.done_mask |= 1u << ch;
        if (s.cfg.tool_on_team_chore) flip_one_tool(s);
        --s.actions_rem; canon.prev_move = -1; finish_team_step(s, canon); return true;
    }
    if (a >= TA_PU && a < TA_PU + 4) {
        uint8_t ez = static_cast<uint8_t>(a - TA_PU);
        bool mf = (act == HELPER_MOMMY && !s.mommy_free_used);
        int8_t ch = -1;
        for (uint8_t i = 0; i < s.chore_row.sz; ++i) {
            uint8_t c = s.chore_row.d[i];
            if (CHORE_IS_ERRAND[c] && CHORE_START_ZONE[c] == rz && CHORE_END_ZONE[c] == static_cast<int8_t>(ez)) { ch = c; break; }
        }
        if (ch < 0) return false;
        s.chore_row.erase_first(static_cast<uint8_t>(ch)); s.carried[act].push(static_cast<uint8_t>(ch));
        if (mf) s.mommy_free_used = true; else --s.actions_rem;
        canon.prev_move = -1; finish_team_step(s, canon); return true;
    }
    if (a == TA_DEL) {
        bool mf = (act == HELPER_MOMMY && !s.mommy_free_used);
        int8_t ch = -1;
        for (uint8_t i = 0; i < s.carried[act].sz; ++i) if (CHORE_END_ZONE[s.carried[act].d[i]] == static_cast<int8_t>(rz)) { ch = s.carried[act].d[i]; break; }
        if (ch < 0) return false;
        s.carried[act].erase_first(static_cast<uint8_t>(ch));
        s.done_chores.push(static_cast<uint8_t>(ch)); s.done_mask |= 1u << ch;
        if (mf) s.mommy_free_used = true; else --s.actions_rem;
        canon.prev_move = -1; finish_team_step(s, canon); return true;
    }
    if (a >= TA_SNACK && a < TA_SNACK + 4) {
        uint8_t mate = static_cast<uint8_t>(a - TA_SNACK);
        uint8_t tid = 255;
        for (uint8_t i = 0; i < s.ready_tools.sz; ++i) if (TOOL_KIND_BY_IDX[s.ready_tools.d[i]] == TOOL_SNACK_SUMMONS) { tid = s.ready_tools.d[i]; break; }
        if (tid == 255 || mate == act || mate == s.gremlin_helper) return false;
        s.helper_pos[mate] = sl; s.ready_tools.erase_first(tid); s.tool_discard.push(tid);
        --s.actions_rem; canon.prev_move = -1; canon.reset_ho(); finish_team_step(s, canon); return true;
    }
    if (a == TA_AVIEL) {
        uint8_t tid = 255;
        for (uint8_t i = 0; i < s.ready_tools.sz; ++i) if (TOOL_KIND_BY_IDX[s.ready_tools.d[i]] == TOOL_EARLY_PREP) { tid = s.ready_tools.d[i]; break; }
        if (tid == 255 || s.clock_shields.sz >= s.clock_rem()) return false;
        s.ready_tools.erase_first(tid); s.clock_shields.push(tid);
        --s.actions_rem; canon.prev_move = -1; finish_team_step(s, canon); return true;
    }
    if (a == TA_END) { advance_turn(s, canon); return true; }
    if (a >= TA_LURE && a < TA_LURE + 9) {
        if (!s.cfg.allow_lure) return false;
        uint8_t dst = static_cast<uint8_t>(a - TA_LURE);
        if (s.helper_pos[s.gremlin_helper] != sl || get_room_state(s.rooms_mask, dst) != ROOM_CLEAR) return false;
        s.helper_pos[s.gremlin_helper] = dst; ++s.lures_used;
        --s.actions_rem; canon.prev_move = -1; finish_team_step(s, canon); return true;
    }
    if (a >= TA_GIVE && a < TA_TAKE) {
        uint8_t c16 = static_cast<uint8_t>(a - TA_GIVE);
        uint8_t mate = c16 >> 2, ez = c16 & 3;
        int8_t ch = -1;
        for (uint8_t i = 0; i < s.carried[act].sz; ++i) if (CHORE_END_ZONE[s.carried[act].d[i]] == static_cast<int8_t>(ez)) { ch = s.carried[act].d[i]; break; }
        if (ch < 0) return false;
        s.carried[act].erase_first(static_cast<uint8_t>(ch)); s.carried[mate].push(static_cast<uint8_t>(ch));
        ++s.handoffs_used;
        canon.prev_move = -1; canon.did_ho = true; canon.last_ho = static_cast<int8_t>(16 | c16);
        finish_team_step(s, canon); return true;
    }
    if (a >= TA_TAKE && a < TEAM_ACTS) {
        uint8_t c16 = static_cast<uint8_t>(a - TA_TAKE);
        uint8_t mate = c16 >> 2, ez = c16 & 3;
        int8_t ch = -1;
        for (uint8_t i = 0; i < s.carried[mate].sz; ++i) if (CHORE_END_ZONE[s.carried[mate].d[i]] == static_cast<int8_t>(ez)) { ch = s.carried[mate].d[i]; break; }
        if (ch < 0) return false;
        s.carried[mate].erase_first(static_cast<uint8_t>(ch)); s.carried[act].push(static_cast<uint8_t>(ch));
        ++s.handoffs_used;
        canon.prev_move = -1; canon.did_ho = true; canon.last_ho = static_cast<int8_t>(c16);
        finish_team_step(s, canon); return true;
    }
    return false;
}

static void hit_slot_as_gremlin(GremState& s, uint8_t sl) noexcept {
    uint8_t cur = get_room_state(s.rooms_mask, sl);
    if (cur == ROOM_CLEAR) s.rooms_mask = set_room_state(s.rooms_mask, sl, ROOM_CLUTTERED);
    else if (cur == ROOM_CLUTTERED) {
        if (s.gremlin_helper != HELPER_ABBA && s.helper_pos[HELPER_ABBA] == sl) { ++s.abba_guards; return; }
        s.rooms_mask = set_room_state(s.rooms_mask, sl, ROOM_BLOCKED);
    }
}

static void hit_zone_auto(GremState& s, uint8_t z) noexcept {
    int8_t fc = -1, fclr = -1;
    for (uint8_t sl = 0; sl < 9; ++sl) {
        if (s.room_zones[sl] != z) continue;
        uint8_t st = get_room_state(s.rooms_mask, sl);
        if (st == ROOM_CLUTTERED && fc < 0) fc = static_cast<int8_t>(sl);
        if (st == ROOM_CLEAR && fclr < 0) fclr = static_cast<int8_t>(sl);
    }
    int8_t t = (fc >= 0) ? fc : fclr;
    if (t >= 0) hit_slot_as_gremlin(s, static_cast<uint8_t>(t));
}

static void get_grem_actions(const GremState& s, Vec<uint8_t, 27>& out) noexcept {
    out.clear();
    if (s.phase != GPhase::GREMLIN_TURN) return;
    for (uint8_t ci = 0; ci < s.gremlin_hand.sz; ++ci) {
        uint8_t sidx = static_cast<uint8_t>(s.gremlin_hand.d[ci] - 10);
        uint8_t z1 = SLOW_ZONE1_BY_IDX[sidx];
        int8_t z2 = (SLOW_KIND_BY_IDX[sidx] == SLOW_DOUBLE_TROUBLE) ? SLOW_ZONE2_BY_IDX[sidx] : -1;
        int8_t first_zone_sl = -1;
        uint8_t non_blk_cnt = 0;
        for (uint8_t sl = 0; sl < 9; ++sl) {
            uint8_t rz = s.room_zones[sl];
            if (rz != z1 && static_cast<int8_t>(rz) != z2) continue;
            if (first_zone_sl < 0) first_zone_sl = static_cast<int8_t>(sl);
            if (get_room_state(s.rooms_mask, sl) != ROOM_BLOCKED) {
                out.push(static_cast<uint8_t>(ci * 9 + sl));
                ++non_blk_cnt;
            }
        }
        if (non_blk_cnt == 0 && first_zone_sl >= 0) {
            out.push(static_cast<uint8_t>(ci * 9 + static_cast<uint8_t>(first_zone_sl)));
        }
    }
}

static bool apply_grem_action(GremState& s, uint8_t ga) noexcept {
    if (s.phase != GPhase::GREMLIN_TURN) return false;
    uint8_t ci = ga / 9, sl = ga % 9;
    if (ci >= s.gremlin_hand.sz || sl >= 9) return false;
    uint8_t card = s.gremlin_hand.d[ci];
    uint8_t sidx = static_cast<uint8_t>(card - 10);
    for (uint8_t i = static_cast<uint8_t>(ci + 1); i < s.gremlin_hand.sz; ++i) {
        s.gremlin_hand.d[i - 1] = s.gremlin_hand.d[i];
    }
    --s.gremlin_hand.sz;
    s.helper_pos[s.gremlin_helper] = sl;

    uint8_t sk = SLOW_KIND_BY_IDX[sidx];
    if (sk == SLOW_TIME_FLIES) {
        s.boxed_slows.push(sidx);
        if (trigger_clock(s)) {
            draw_gremlin_cards(s);
            return true;
        }
        hit_slot_as_gremlin(s, sl);
    } else if (sk == SLOW_SINGLE_ZONE) {
        s.gremlin_discard.push(card);
        hit_slot_as_gremlin(s, sl);
    } else {
        s.gremlin_discard.push(card);
        uint8_t z1 = SLOW_ZONE1_BY_IDX[sidx], z2 = static_cast<uint8_t>(SLOW_ZONE2_BY_IDX[sidx]);
        uint8_t rz = s.room_zones[sl];
        hit_slot_as_gremlin(s, sl);
        hit_zone_auto(s, (rz == z1) ? z2 : z1);
    }
    draw_gremlin_cards(s);
    // Instant Total Balagan check (shipped 635d257): Gremlin wins immediately on 5 Red Blocked even on Play 1/2
    if (count_blocked_rooms(s.rooms_mask) >= s.cfg.balagan_limit) {
        s.phase = GPhase::GREMLIN_WIN;
        s.loss = GLoss::TOTAL_BALAGAN;
        return true;
    }
    TeamCanon dummy;
    advance_turn(s, dummy);
    return true;
}

// ---------------------------------------------------------------------------
// Fast Old-Prototype Heuristics (identical to gremlin_lab.cpp for A/B proofs)
// ---------------------------------------------------------------------------
static uint8_t team_heuristic(const GremState& s, const TeamCanon& canon) noexcept {
    Vec<uint8_t, 40> acts; Mask73 m;
    get_team_actions(s, canon, acts, &m);
    if (s.phase == GPhase::TEAM_IC2) {
        int best_sc = -1; uint8_t best_a = TA_IC_OK;
        for (uint8_t i = 0; i < acts.sz; ++i) {
            if (acts.d[i] < TA_IC || acts.d[i] >= TA_IC + 9) continue;
            uint8_t r = static_cast<uint8_t>(acts.d[i] - TA_IC);
            uint8_t rz = s.room_zones[r];
            int sc = (r == s.helper_pos[s.active_helper] ? 3 : 0);
            for (uint8_t j = 0; j < s.chore_row.sz; ++j) if (CHORE_START_ZONE[s.chore_row.d[j]] == rz) sc += 2;
            for (int h = 0; h < 4; ++h) if (h != s.gremlin_helper)
                for (uint8_t j = 0; j < s.carried[h].sz; ++j) if (CHORE_END_ZONE[s.carried[h].d[j]] == static_cast<int8_t>(rz)) sc += 2;
            if (sc > best_sc) { best_sc = sc; best_a = acts.d[i]; }
        }
        return best_a;
    }
    uint8_t act = s.active_helper, sl = s.helper_pos[act], rz = s.room_zones[sl];
    uint8_t rst = get_room_state(s.rooms_mask, sl);
    uint8_t n_blk = count_blocked_rooms(s.rooms_mask), n_clut = count_cluttered_rooms(s.rooms_mask);
    uint8_t bal_lim = s.cfg.balagan_limit;
    if (m.test(TA_DEL)) return TA_DEL;
    if (m.test(TA_TEAM)) return TA_TEAM;
    if (m.test(TA_TIDY) && rst == ROOM_BLOCKED && n_blk + 1 >= bal_lim) return TA_TIDY;
    if (m.test(TA_AVIEL) && s.clock_rem() <= 3 && s.clock_shields.sz == 0) return TA_AVIEL;
    if (ready_tc(s, TOOL_ICE_COFFEE) > 0 && (n_clut >= 2 || (n_clut >= 1 && n_blk >= 2))) {
        int best_sc = -1; uint8_t best_ic = TA_END;
        for (uint8_t r = 0; r < 9; ++r) {
            if (!m.test(static_cast<uint8_t>(TA_IC + r))) continue;
            uint8_t z = s.room_zones[r];
            int sc = (r == sl ? 4 : 0);
            for (uint8_t j = 0; j < s.chore_row.sz; ++j) if (CHORE_START_ZONE[s.chore_row.d[j]] == z) sc += 2;
            if (sc > best_sc) { best_sc = sc; best_ic = static_cast<uint8_t>(TA_IC + r); }
        }
        if (best_ic != TA_END) return best_ic;
    }
    if (ready_tc(s, TOOL_SNACK_SUMMONS) > 0 && s.actions_rem >= 2) {
        bool want_tc = false;
        if (rst == ROOM_CLEAR) {
            for (uint8_t i = 0; i < s.chore_row.sz; ++i)
                if (!CHORE_IS_ERRAND[s.chore_row.d[i]] && CHORE_START_ZONE[s.chore_row.d[i]] == rz) want_tc = true;
        }
        bool want_blk = (rst == ROOM_BLOCKED && act != HELPER_ABBA && n_blk >= 2);
        bool mate_here = false;
        for (uint8_t h = 0; h < 4; ++h) if (h != act && h != s.gremlin_helper && s.helper_pos[h] == sl) mate_here = true;
        if (!mate_here && (want_tc || want_blk)) {
            int best_h = -1, best_pen = 999;
            for (uint8_t h = 0; h < 4; ++h) {
                if (!m.test(static_cast<uint8_t>(TA_SNACK + h))) continue;
                int pen = s.carried[h].sz * 2;
                if (h == HELPER_ABBA && get_room_state(s.rooms_mask, s.helper_pos[h]) == ROOM_CLUTTERED) pen += 4;
                if (pen < best_pen) { best_pen = pen; best_h = h; }
            }
            if (best_h >= 0) return static_cast<uint8_t>(TA_SNACK + best_h);
        }
    }
    if (m.test(TA_TIDY) && rst == ROOM_BLOCKED) return TA_TIDY;
    for (uint8_t ez = 0; ez < 4; ++ez) if (m.test(static_cast<uint8_t>(TA_PU + ez))) return static_cast<uint8_t>(TA_PU + ez);
    if (m.test(TA_TIDY) && rst == ROOM_CLUTTERED && n_blk + 2 >= bal_lim) return TA_TIDY;
    if (m.test(TA_AVIEL) && s.clock_rem() <= 4 && s.clock_shields.sz == 0) return TA_AVIEL;
    if (n_blk >= (bal_lim >= 5 ? 3 : 2)) {
        int best_d = 99; uint8_t best_a = TA_END;
        for (uint8_t dst = 0; dst < 9; ++dst) {
            if (!m.test(dst)) continue;
            for (uint8_t tgt = 0; tgt < 9; ++tgt) {
                uint8_t tst = get_room_state(s.rooms_mask, tgt);
                if (tst != ROOM_BLOCKED && !(n_blk + 1 >= bal_lim && tst == ROOM_CLUTTERED)) continue;
                bool can_help = (tst == ROOM_CLUTTERED) || (act == HELPER_ABBA);
                if (!can_help) for (uint8_t h = 0; h < 4; ++h) if (h != act && h != s.gremlin_helper && s.helper_pos[h] == tgt) can_help = true;
                int d = helper_dist(act, dst, tgt) + (can_help ? 0 : 2);
                if (d < best_d) { best_d = d; best_a = dst; }
            }
        }
        if (best_a != TA_END) return best_a;
    }
    uint8_t tm = 0;
    for (uint8_t i = 0; i < s.carried[act].sz; ++i) tm |= 1u << CHORE_END_ZONE[s.carried[act].d[i]];
    if (tm == 0) for (uint8_t i = 0; i < s.chore_row.sz; ++i) tm |= 1u << CHORE_START_ZONE[s.chore_row.d[i]];
    int best_d = 99; uint8_t best_a = TA_END;
    for (uint8_t dst = 0; dst < 9; ++dst) {
        if (!m.test(dst)) continue;
        for (uint8_t tgt = 0; tgt < 9; ++tgt) {
            if ((tm & (1u << s.room_zones[tgt])) == 0) continue;
            int d = helper_dist(act, dst, tgt) + (get_room_state(s.rooms_mask, tgt) == ROOM_BLOCKED ? 2 : 0);
            if (d < best_d) { best_d = d; best_a = dst; }
        }
    }
    if (best_a != TA_END) return best_a;
    if (m.test(TA_TIDY)) return TA_TIDY;
    return TA_END;
}

static uint8_t grem_heuristic(const GremState& s) noexcept {
    Vec<uint8_t, 27> acts;
    get_grem_actions(s, acts);
    if (acts.empty()) return 0;
    int best_sc = -1000; uint8_t best_a = acts.d[0];
    for (uint8_t i = 0; i < acts.sz; ++i) {
        uint8_t a = acts.d[i], ci = a / 9, sl = a % 9;
        uint8_t card = s.gremlin_hand.d[ci], st = get_room_state(s.rooms_mask, sl);
        int sc = 0;
        if (st == ROOM_CLUTTERED && !(s.gremlin_helper != HELPER_ABBA && s.helper_pos[HELPER_ABBA] == sl)) sc += 30;
        else if (st == ROOM_CLEAR) sc += 10;
        if (SLOW_KIND_BY_IDX[card - 10] == SLOW_DOUBLE_TROUBLE) sc += 14;
        if (card == TIME_FLIES_EVENT_CARD) sc += (s.clock_shields.sz == 0 && s.clock_rem() <= 2) ? 60 : -5;
        for (uint8_t j = 0; j < s.chore_row.sz; ++j) if (CHORE_START_ZONE[s.chore_row.d[j]] == s.room_zones[sl]) sc += 5;
        if (sc > best_sc) { best_sc = sc; best_a = a; }
    }
    return best_a;
}

static float team_progress(const GremState& s) noexcept {
    uint8_t carried = 0;
    for (int h = 0; h < 4; ++h) if (h != s.gremlin_helper) carried = static_cast<uint8_t>(carried + s.carried[h].sz);
    float tot = static_cast<float>(std::max<uint8_t>(1, s.total_chores));
    float blk_cap = static_cast<float>(std::max<uint8_t>(1, s.cfg.balagan_limit));
    float clk_cap = static_cast<float>(std::max<uint8_t>(1, s.cfg.clock_len));
    float p = 0.12f + 0.62f * (static_cast<float>(s.done_chores.sz) / tot)
            + 0.12f * (static_cast<float>(carried) / tot)
            - 0.20f * (static_cast<float>(count_blocked_rooms(s.rooms_mask)) / blk_cap)
            - 0.04f * (static_cast<float>(count_cluttered_rooms(s.rooms_mask)) / 6.0f)
            + 0.10f * (static_cast<float>(s.clock_rem() + s.clock_shields.sz) / clk_cap);
    return std::clamp(p, 0.02f, 0.98f);
}

// ---------------------------------------------------------------------------
// GAZ2 Zero-Cheating Card-Counting Features (strictly from TeamObs or GremObs!)
// ---------------------------------------------------------------------------
static void fill_team_feat(const TeamObs& o, ObsFeat& f) noexcept {
    f = ObsFeat{};
    uint8_t zcnt[4]{}, z_clr[4]{}, z_clut[4]{}, z_blk[4]{};
    int8_t fc_z[4] = {-1, -1, -1, -1}, fclr_z[4] = {-1, -1, -1, -1};
    for (uint8_t sl = 0; sl < 9; ++sl) {
        uint8_t z = o.room_zones[sl];
        f.room_zones[sl] = z;
        ++zcnt[z];
        uint8_t st = get_room_state(o.rooms_mask, sl);
        if (st == ROOM_CLEAR) { ++z_clr[z]; if (fclr_z[z] < 0) fclr_z[z] = int8_t(sl); }
        else if (st == ROOM_CLUTTERED) { ++z_clut[z]; if (fc_z[z] < 0) fc_z[z] = int8_t(sl); }
        else ++z_blk[z];
    }
    uint8_t z_tc[4]{}, z_epu[4]{}, z_del_act[4]{}, z_del_all[4]{};
    uint8_t carried_ez[4][4]{};
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) {
        uint8_t c = o.chore_row.d[i];
        if (CHORE_IS_ERRAND[c]) ++z_epu[CHORE_START_ZONE[c]];
        else ++z_tc[CHORE_START_ZONE[c]];
    }
    uint8_t carried_tot = 0;
    for (uint8_t h = 0; h < 4; ++h) {
        if (h == o.gremlin_helper) continue;
        carried_tot = static_cast<uint8_t>(carried_tot + o.carried[h].sz);
        for (uint8_t i = 0; i < o.carried[h].sz; ++i) {
            uint8_t ez = static_cast<uint8_t>(CHORE_END_ZONE[o.carried[h].d[i]]);
            ++carried_ez[h][ez];
            ++z_del_all[ez];
            if (h == o.active_helper) ++z_del_act[ez];
        }
    }
    uint8_t act_sl = o.helper_pos[o.active_helper];
    f.active_slot = act_sl;
    int clut_unguarded = 0;
    for (uint8_t sl = 0; sl < 9; ++sl) {
        float* s = f.slot[sl];
        uint8_t st = get_room_state(o.rooms_mask, sl);
        uint8_t z = o.room_zones[sl];
        s[st] = 1.0f;
        s[3 + z] = 1.0f;
        uint8_t team_here = 0;
        for (uint8_t h = 0; h < 4; ++h) {
            if (o.helper_pos[h] == sl) {
                s[7 + h] = 1.0f;
                if (h != o.gremlin_helper) ++team_here;
            }
        }
        s[11] = (o.helper_pos[o.gremlin_helper] == sl) ? 1.0f : 0.0f;
        s[12] = (act_sl == sl) ? 1.0f : 0.0f;
        s[13] = (team_here > 0) ? 1.0f : 0.0f;
        s[14] = static_cast<float>(helper_dist(o.active_helper, act_sl, sl)) * 0.25f;
        s[15] = static_cast<float>(z_tc[z]) * 0.5f;
        s[16] = static_cast<float>(z_epu[z]) * 0.5f;
        s[17] = static_cast<float>(z_del_act[z]) * 0.5f;
        s[18] = static_cast<float>(z_del_all[z]) * 0.5f;
        s[19] = (zcnt[z] == 1) ? 1.0f : 0.0f;
        // Enhanced spatial/tactical slot features (20..31)
        s[20] = (sl == 4) ? 1.0f : 0.0f;
        s[21] = (sl == 0 || sl == 2 || sl == 6 || sl == 8) ? 1.0f : 0.0f;
        s[22] = static_cast<float>(ORTHO_NEIGHBORS[sl].count) * 0.25f;
        bool abba_g = (o.gremlin_helper != HELPER_ABBA && o.helper_pos[HELPER_ABBA] == sl && st == ROOM_CLUTTERED);
        bool will_b = (st == ROOM_CLUTTERED && !abba_g);
        if (will_b) ++clut_unguarded;
        bool nael_b = (o.gremlin_helper != HELPER_NAEL && o.helper_pos[HELPER_NAEL] == sl && st == ROOM_CLUTTERED && team_here >= 2);
        s[23] = abba_g ? 1.0f : 0.0f;
        s[24] = will_b ? 1.0f : 0.0f;
        s[25] = nael_b ? 1.0f : 0.0f;
        s[26] = (fc_z[z] == int8_t(sl)) ? 1.0f : 0.0f;
        s[27] = (fclr_z[z] == int8_t(sl)) ? 1.0f : 0.0f;
        int min_td = 4;
        for (uint8_t h = 0; h < 4; ++h) {
            if (h == o.gremlin_helper) continue;
            int d = helper_dist(h, o.helper_pos[h], sl);
            if (d < min_td) min_td = d;
        }
        s[28] = static_cast<float>(min_td) * 0.25f;
        s[29] = static_cast<float>(z_blk[z]) * 0.333333f;
        s[30] = static_cast<float>(z_clut[z]) * 0.333333f;
        s[31] = static_cast<float>(z_clr[z]) * 0.333333f;
    }

    float* g = f.glob;
    float tot = static_cast<float>(std::max<uint8_t>(1, o.total_chores));
    float clen = static_cast<float>(std::max<uint8_t>(1, o.cfg.clock_len));
    float blim = static_cast<float>(std::max<uint8_t>(1, o.cfg.balagan_limit));
    uint8_t n_blk = count_blocked_rooms(o.rooms_mask);
    g[0] = static_cast<float>(o.done_sz) / tot;
    g[1] = static_cast<float>(std::max(0, int(o.total_chores) - int(o.done_sz))) * 0.1f;
    g[2] = tot * 0.1f;
    g[3] = static_cast<float>(o.clock_rem) / clen;
    g[4] = clen / 7.0f;
    g[5] = static_cast<float>(o.clock_shields_sz) / 3.0f;
    g[6] = static_cast<float>(n_blk) / blim;
    g[7] = static_cast<float>(count_cluttered_rooms(o.rooms_mask)) / 6.0f;
    g[8] = blim / 5.0f;
    g[9] = static_cast<float>(o.step_in_round) / 6.0f;
    g[10] = static_cast<float>(o.actions_rem) * 0.5f;
    g[11] = (o.active_helper == HELPER_MOMMY && !o.mommy_free_used) ? 1.0f : 0.0f;
    g[12] = (o.phase == GPhase::TEAM_IC2) ? 1.0f : 0.0f;
    g[13 + o.gremlin_helper] = 1.0f;
    g[17 + o.active_helper] = 1.0f;
    for (uint8_t i = 0; i < o.ready_tools.sz; ++i) g[21 + TOOL_KIND_BY_IDX[o.ready_tools.d[i]]] += (1.0f / 3.0f);
    g[24] = static_cast<float>(o.tool_deck_sz) * 0.1f;
    g[25] = static_cast<float>(o.boxed_tools_sz) / 3.0f;
    g[26] = static_cast<float>(o.gremlin_hand_sz) / 3.0f;
    g[27] = static_cast<float>(o.gremlin_deck_sz) / 18.0f;
    g[28] = static_cast<float>(o.boxed_slows_sz);
    uint32_t disc_mask = 0;
    for (uint8_t i = 0; i < o.gremlin_discard.sz; ++i) {
        uint8_t si = static_cast<uint8_t>(o.gremlin_discard.d[i] - 10);
        disc_mask |= 1u << si;
        g[29 + SLOW_ZONE1_BY_IDX[si]] += 0.25f;
        if (SLOW_KIND_BY_IDX[si] == SLOW_DOUBLE_TROUBLE) g[29 + SLOW_ZONE2_BY_IDX[si]] += 0.25f;
    }
    if (o.boxed_slows_sz > 0) disc_mask |= 1u << TIME_FLIES_SLOW_IDX;
    g[33] = static_cast<float>(carried_tot) / 6.0f;
    g[34] = static_cast<float>(o.cfg.rhythm) / 3.0f;
    g[35] = static_cast<float>(o.cfg.grem_plays) / 3.0f;
    g[36] = o.cfg.tool_on_team_chore ? 1.0f : 0.0f;
    g[37] = static_cast<float>(o.cfg.start_tools) / 3.0f;

    // 38..49: Exact Zero-Cheating Gremlin Unseen Slow-Down Card Counting!
    int unseen_sz[4]{}, unseen_hits[4]{}, unseen_tot = 0;
    int unseen_dt0 = 0, unseen_dt1 = 0, unseen_tf = 0;
    for (uint8_t si = 0; si < 18; ++si) {
        if (disc_mask & (1u << si)) continue;
        ++unseen_tot;
        uint8_t sk = SLOW_KIND_BY_IDX[si];
        uint8_t z1 = SLOW_ZONE1_BY_IDX[si];
        if (sk == SLOW_SINGLE_ZONE) { ++unseen_sz[z1]; ++unseen_hits[z1]; }
        else if (sk == SLOW_DOUBLE_TROUBLE) {
            uint8_t z2 = static_cast<uint8_t>(SLOW_ZONE2_BY_IDX[si]);
            ++unseen_hits[z1]; ++unseen_hits[z2];
            if (z1 == ZONE_KITCHEN) unseen_dt0 = 1; else unseen_dt1 = 1;
        } else { ++unseen_hits[ZONE_KITCHEN]; unseen_tf = 1; }
    }
    for (int z = 0; z < 4; ++z) g[38 + z] = static_cast<float>(unseen_sz[z]) * 0.25f;
    g[42] = static_cast<float>(unseen_dt0);
    g[43] = static_cast<float>(unseen_dt1);
    g[44] = static_cast<float>(unseen_tf);
    float h_scale = (unseen_tot > 0) ? (static_cast<float>(o.gremlin_hand_sz) / static_cast<float>(unseen_tot)) : 0.0f;
    for (int z = 0; z < 4; ++z) g[45 + z] = std::min(1.0f, static_cast<float>(unseen_hits[z]) * h_scale);
    g[49] = static_cast<float>(unseen_tot) / 18.0f;

    // 50..57: Exact Unseen Mission Deck Zone Demand (strictly from seen_mission_mask!)
    int u_tc[4]{}, u_err[4]{}, u_m = 0;
    for (uint8_t c = 0; c < 18; ++c) {
        if (o.seen_mission_mask & (1u << c)) continue;
        ++u_m;
        if (CHORE_IS_ERRAND[c]) ++u_err[CHORE_START_ZONE[c]]; else ++u_tc[CHORE_START_ZONE[c]];
    }
    float ms = (u_m > 0) ? (static_cast<float>(o.chore_deck_sz) / static_cast<float>(u_m)) * 0.25f : 0.0f;
    for (int z = 0; z < 4; ++z) g[50 + z] = static_cast<float>(u_tc[z]) * ms;
    for (int z = 0; z < 4; ++z) g[54 + z] = static_cast<float>(u_err[z]) * ms;

    // 58..73: Per-Helper Carried Destination Counts (4x4)
    for (int h = 0; h < 4; ++h)
        for (int ez = 0; ez < 4; ++ez)
            g[58 + h * 4 + ez] = static_cast<float>(carried_ez[h][ez]) * 0.333333f;

    // 74..85: Per-Zone Geometry & Rendezvous Summary (4x3)
    for (uint8_t z = 0; z < 4; ++z) {
        int m1 = 5, m2 = 8;
        for (uint8_t sl = 0; sl < 9; ++sl) {
            if (o.room_zones[sl] != z) continue;
            uint8_t st = get_room_state(o.rooms_mask, sl);
            if (st == ROOM_BLOCKED) continue;
            int da = helper_dist(o.active_helper, act_sl, sl) + ((st == ROOM_CLUTTERED && o.active_helper != HELPER_MOMMY) ? 1 : 0);
            if (da < m1) m1 = da;
            for (uint8_t h1 = 0; h1 < 4; ++h1) {
                if (h1 == o.gremlin_helper) continue;
                for (uint8_t h2 = h1 + 1; h2 < 4; ++h2) {
                    if (h2 == o.gremlin_helper) continue;
                    int pen = (st == ROOM_CLUTTERED && h1 != HELPER_NAEL && h2 != HELPER_NAEL) ? 1 : 0;
                    int d = helper_dist(h1, o.helper_pos[h1], sl) + helper_dist(h2, o.helper_pos[h2], sl) + pen;
                    if (d < m2) m2 = d;
                }
            }
        }
        g[74 + z * 3 + 0] = static_cast<float>(std::min(m1, 5)) * 0.2f;
        g[74 + z * 3 + 1] = static_cast<float>(std::min(m2, 8)) * 0.125f;
        g[74 + z * 3 + 2] = (z_blk[z] == zcnt[z] && zcnt[z] > 0) ? 1.0f : 0.0f;
    }

    // 86..95: Tempo & Tactical Flags
    int rem_team_ap = static_cast<int>(o.actions_rem) + std::max(0, 2 - int(o.step_in_round)) * 2;
    g[86] = static_cast<float>(rem_team_ap) / 6.0f;
    g[87] = static_cast<float>(std::max(0, int(o.cfg.balagan_limit) - int(n_blk))) / 5.0f;
    g[88] = static_cast<float>(clut_unguarded) / 6.0f;
    for (uint8_t h = 0; h < 4; ++h) g[89 + h] = (h != o.gremlin_helper) ? 1.0f : 0.0f;
    g[93] = (o.clock_rem <= 1) ? 1.0f : 0.0f;
    g[94] = (o.clock_rem <= 2) ? 1.0f : 0.0f;
    g[95] = (o.chore_deck_sz == 0) ? 1.0f : 0.0f;
}

static void fill_grem_feat(const GremObs& o, ObsFeat& f) noexcept {
    f = ObsFeat{};
    uint8_t zcnt[4]{}, z_clr[4]{}, z_clut[4]{}, z_blk[4]{};
    int8_t fc_z[4] = {-1, -1, -1, -1}, fclr_z[4] = {-1, -1, -1, -1};
    for (uint8_t sl = 0; sl < 9; ++sl) {
        uint8_t z = o.room_zones[sl];
        f.room_zones[sl] = z;
        ++zcnt[z];
        uint8_t st = get_room_state(o.rooms_mask, sl);
        if (st == ROOM_CLEAR) { ++z_clr[z]; if (fclr_z[z] < 0) fclr_z[z] = int8_t(sl); }
        else if (st == ROOM_CLUTTERED) { ++z_clut[z]; if (fc_z[z] < 0) fc_z[z] = int8_t(sl); }
        else ++z_blk[z];
    }
    uint8_t z_tc[4]{}, z_epu[4]{}, z_del_all[4]{};
    uint8_t carried_ez[4][4]{};
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) {
        uint8_t c = o.chore_row.d[i];
        if (CHORE_IS_ERRAND[c]) ++z_epu[CHORE_START_ZONE[c]];
        else ++z_tc[CHORE_START_ZONE[c]];
    }
    uint8_t carried_tot = 0;
    for (uint8_t h = 0; h < 4; ++h) {
        if (h == o.gremlin_helper) continue;
        carried_tot = static_cast<uint8_t>(carried_tot + o.carried[h].sz);
        for (uint8_t i = 0; i < o.carried[h].sz; ++i) {
            uint8_t ez = static_cast<uint8_t>(CHORE_END_ZONE[o.carried[h].d[i]]);
            ++carried_ez[h][ez];
            ++z_del_all[ez];
        }
    }
    f.active_slot = o.helper_pos[o.gremlin_helper];
    int clut_unguarded = 0;
    for (uint8_t sl = 0; sl < 9; ++sl) {
        float* s = f.slot[sl];
        uint8_t st = get_room_state(o.rooms_mask, sl);
        uint8_t z = o.room_zones[sl];
        s[st] = 1.0f;
        s[3 + z] = 1.0f;
        uint8_t team_here = 0;
        for (uint8_t h = 0; h < 4; ++h) {
            if (o.helper_pos[h] == sl) {
                s[7 + h] = 1.0f;
                if (h != o.gremlin_helper) ++team_here;
            }
        }
        s[11] = (o.helper_pos[o.gremlin_helper] == sl) ? 1.0f : 0.0f;
        s[12] = 0.0f;
        s[13] = (team_here > 0) ? 1.0f : 0.0f;
        s[14] = 0.0f;
        s[15] = static_cast<float>(z_tc[z]) * 0.5f;
        s[16] = static_cast<float>(z_epu[z]) * 0.5f;
        s[17] = static_cast<float>(z_del_all[z]) * 0.5f;
        s[18] = static_cast<float>(z_del_all[z]) * 0.5f;
        s[19] = (zcnt[z] == 1) ? 1.0f : 0.0f;
        s[20] = (sl == 4) ? 1.0f : 0.0f;
        s[21] = (sl == 0 || sl == 2 || sl == 6 || sl == 8) ? 1.0f : 0.0f;
        s[22] = static_cast<float>(ORTHO_NEIGHBORS[sl].count) * 0.25f;
        bool abba_g = (o.gremlin_helper != HELPER_ABBA && o.helper_pos[HELPER_ABBA] == sl && st == ROOM_CLUTTERED);
        bool will_b = (st == ROOM_CLUTTERED && !abba_g);
        if (will_b) ++clut_unguarded;
        bool nael_b = (o.gremlin_helper != HELPER_NAEL && o.helper_pos[HELPER_NAEL] == sl && st == ROOM_CLUTTERED && team_here >= 2);
        s[23] = abba_g ? 1.0f : 0.0f;
        s[24] = will_b ? 1.0f : 0.0f;
        s[25] = nael_b ? 1.0f : 0.0f;
        s[26] = (fc_z[z] == int8_t(sl)) ? 1.0f : 0.0f;
        s[27] = (fclr_z[z] == int8_t(sl)) ? 1.0f : 0.0f;
        int min_td = 4;
        for (uint8_t h = 0; h < 4; ++h) {
            if (h == o.gremlin_helper) continue;
            int d = helper_dist(h, o.helper_pos[h], sl);
            if (d < min_td) min_td = d;
        }
        s[28] = static_cast<float>(min_td) * 0.25f;
        s[29] = static_cast<float>(z_blk[z]) * 0.333333f;
        s[30] = static_cast<float>(z_clut[z]) * 0.333333f;
        s[31] = static_cast<float>(z_clr[z]) * 0.333333f;
    }

    float* g = f.glob;
    float tot = static_cast<float>(std::max<uint8_t>(1, o.total_chores));
    float clen = static_cast<float>(std::max<uint8_t>(1, o.cfg.clock_len));
    float blim = static_cast<float>(std::max<uint8_t>(1, o.cfg.balagan_limit));
    uint8_t n_blk = count_blocked_rooms(o.rooms_mask);
    g[0] = static_cast<float>(o.done_sz) / tot;
    g[1] = static_cast<float>(std::max(0, int(o.total_chores) - int(o.done_sz))) * 0.1f;
    g[2] = tot * 0.1f;
    g[3] = static_cast<float>(o.clock_rem) / clen;
    g[4] = clen / 7.0f;
    g[5] = static_cast<float>(o.clock_shields_sz) / 3.0f;
    g[6] = static_cast<float>(n_blk) / blim;
    g[7] = static_cast<float>(count_cluttered_rooms(o.rooms_mask)) / 6.0f;
    g[8] = blim / 5.0f;
    g[9] = static_cast<float>(o.step_in_round) / 6.0f;
    g[13 + o.gremlin_helper] = 1.0f;
    for (int k = 0; k < 3; ++k) g[21 + k] = static_cast<float>(o.ready_tool_counts[k]) / 3.0f;
    g[24] = 0.0f; // tool deck hidden from Gremlin
    g[25] = static_cast<float>(o.boxed_tools_sz) / 3.0f;
    g[26] = static_cast<float>(o.gremlin_hand.sz) / 3.0f;
    g[27] = static_cast<float>(o.gremlin_deck_sz) / 18.0f;
    g[28] = static_cast<float>(o.boxed_slows_sz);
    uint32_t known_out = 0;
    for (uint8_t i = 0; i < o.gremlin_discard.sz; ++i) {
        uint8_t si = static_cast<uint8_t>(o.gremlin_discard.d[i] - 10);
        known_out |= 1u << si;
        g[29 + SLOW_ZONE1_BY_IDX[si]] += 0.25f;
        if (SLOW_KIND_BY_IDX[si] == SLOW_DOUBLE_TROUBLE) g[29 + SLOW_ZONE2_BY_IDX[si]] += 0.25f;
    }
    if (o.boxed_slows_sz > 0) known_out |= 1u << TIME_FLIES_SLOW_IDX;
    g[33] = static_cast<float>(carried_tot) / 6.0f;
    g[34] = static_cast<float>(o.cfg.rhythm) / 3.0f;
    g[35] = static_cast<float>(o.cfg.grem_plays) / 3.0f;
    g[36] = o.cfg.tool_on_team_chore ? 1.0f : 0.0f;
    g[37] = static_cast<float>(o.cfg.start_tools) / 3.0f;

    // 38..43: Gremlin's OWN private 3-card hand exact composition (compatible with GAZ1 indices!)
    for (uint8_t i = 0; i < o.gremlin_hand.sz; ++i) {
        uint8_t si = static_cast<uint8_t>(o.gremlin_hand.d[i] - 10);
        known_out |= 1u << si;
        g[38 + SLOW_ZONE1_BY_IDX[si]] += 0.5f;
        if (SLOW_KIND_BY_IDX[si] == SLOW_DOUBLE_TROUBLE) {
            g[38 + SLOW_ZONE2_BY_IDX[si]] += 0.5f;
            g[42] += 0.5f;
        }
        if (SLOW_KIND_BY_IDX[si] == SLOW_TIME_FLIES) g[43] = 1.0f;
    }
    // 44..50: Exact remaining cards in Gremlin Deck (strictly 18 - hand - discard - boxed!)
    int dk_sz[4]{}, dk_dt0 = 0, dk_dt1 = 0, dk_tf = 0;
    for (uint8_t si = 0; si < 18; ++si) {
        if (known_out & (1u << si)) continue;
        uint8_t sk = SLOW_KIND_BY_IDX[si];
        uint8_t z1 = SLOW_ZONE1_BY_IDX[si];
        if (sk == SLOW_SINGLE_ZONE) ++dk_sz[z1];
        else if (sk == SLOW_DOUBLE_TROUBLE) { if (z1 == ZONE_KITCHEN) dk_dt0 = 1; else dk_dt1 = 1; }
        else dk_tf = 1;
    }
    for (int z = 0; z < 4; ++z) g[44 + z] = static_cast<float>(dk_sz[z]) * 0.25f;
    g[48] = static_cast<float>(dk_dt0);
    g[49] = static_cast<float>(dk_dt1);
    g[50] = static_cast<float>(dk_tf);

    // 58..73: Per-Helper Carried Destination Counts (public!)
    for (int h = 0; h < 4; ++h)
        for (int ez = 0; ez < 4; ++ez)
            g[58 + h * 4 + ez] = static_cast<float>(carried_ez[h][ez]) * 0.333333f;

    // 74..85: Per-Zone Team Danger Summary
    for (uint8_t z = 0; z < 4; ++z) {
        int m2 = 8;
        for (uint8_t sl = 0; sl < 9; ++sl) {
            if (o.room_zones[sl] != z || get_room_state(o.rooms_mask, sl) == ROOM_BLOCKED) continue;
            uint8_t st = get_room_state(o.rooms_mask, sl);
            for (uint8_t h1 = 0; h1 < 4; ++h1) {
                if (h1 == o.gremlin_helper) continue;
                for (uint8_t h2 = h1 + 1; h2 < 4; ++h2) {
                    if (h2 == o.gremlin_helper) continue;
                    int pen = (st == ROOM_CLUTTERED && h1 != HELPER_NAEL && h2 != HELPER_NAEL) ? 1 : 0;
                    int d = helper_dist(h1, o.helper_pos[h1], sl) + helper_dist(h2, o.helper_pos[h2], sl) + pen;
                    if (d < m2) m2 = d;
                }
            }
        }
        g[74 + z * 3 + 0] = static_cast<float>(z_clut[z]) * 0.333333f;
        g[74 + z * 3 + 1] = static_cast<float>(std::min(m2, 8)) * 0.125f;
        g[74 + z * 3 + 2] = (z_blk[z] == zcnt[z] && zcnt[z] > 0) ? 1.0f : 0.0f;
    }

    // 86..95: Gremlin Tempo & Tactical Flags
    int plays_rem = std::max(1, int(steps_per_round_for(o.cfg)) - int(o.step_in_round));
    g[86] = static_cast<float>(plays_rem) / 3.0f;
    g[87] = static_cast<float>(std::max(0, int(o.cfg.balagan_limit) - int(n_blk))) / 5.0f;
    g[88] = static_cast<float>(clut_unguarded) / 6.0f;
    for (uint8_t h = 0; h < 4; ++h) g[89 + h] = (h != o.gremlin_helper) ? 1.0f : 0.0f;
    g[93] = (o.clock_rem <= 1) ? 1.0f : 0.0f;
    g[94] = (o.clock_rem <= 2) ? 1.0f : 0.0f;
    g[95] = (o.done_sz + o.chore_row.sz + carried_tot >= o.total_chores) ? 1.0f : 0.0f;
}

// ---------------------------------------------------------------------------
// Fast 1-Turn Tactical Win Checks (zero-cheating, operates on observable state)
// ---------------------------------------------------------------------------
static int8_t find_team_immediate_win(const GremState& root, const TeamCanon& rcanon) noexcept {
    if (root.phase != GPhase::TEAM_TURN) return -1;
    if (root.done_chores.sz + 2 < root.total_chores) return -1;
    Vec<uint8_t, 40> a1;
    get_team_actions(root, rcanon, a1);
    for (uint8_t i = 0; i < a1.sz; ++i) {
        GremState s1 = root; TeamCanon c1 = rcanon;
        if (!apply_team_action(s1, c1, a1.d[i])) continue;
        if (s1.phase == GPhase::TEAM_WIN) return static_cast<int8_t>(a1.d[i]);
    }
    if (root.done_chores.sz + 1 >= root.total_chores && (root.actions_rem >= 2 || (root.active_helper == HELPER_MOMMY && !root.mommy_free_used))) {
        uint8_t act_h = root.active_helper;
        for (uint8_t i = 0; i < a1.sz; ++i) {
            if (a1.d[i] == TA_END || a1.d[i] == TA_AVIEL) continue;
            GremState s1 = root; TeamCanon c1 = rcanon;
            if (!apply_team_action(s1, c1, a1.d[i])) continue;
            if (s1.phase != GPhase::TEAM_TURN || s1.active_helper != act_h) continue;
            Vec<uint8_t, 40> a2;
            get_team_actions(s1, c1, a2);
            for (uint8_t j = 0; j < a2.sz; ++j) {
                GremState s2 = s1; TeamCanon c2 = c1;
                if (apply_team_action(s2, c2, a2.d[j]) && s2.phase == GPhase::TEAM_WIN) return static_cast<int8_t>(a1.d[i]);
            }
        }
    }
    return -1;
}

static int8_t find_grem_immediate_win(const GremState& root) noexcept {
    if (root.phase != GPhase::GREMLIN_TURN) return -1;
    Vec<uint8_t, 27> acts;
    get_grem_actions(root, acts);
    for (uint8_t i = 0; i < acts.sz; ++i) {
        GremState s1 = root;
        if (apply_grem_action(s1, acts.d[i]) && s1.phase == GPhase::GREMLIN_WIN) return static_cast<int8_t>(acts.d[i]);
    }
    return -1;
}

// ---------------------------------------------------------------------------
// True Multi-Ply Two-Player Information-Set MCTS (GremISMCTS, GAZ2 + GAZ1)
// ---------------------------------------------------------------------------
struct HashKey {
    uint64_t a = 0, b = 0;
    bool operator==(const HashKey& o) const noexcept { return a == o.a && b == o.b; }
};

static inline void mix_u64(HashKey& k, uint64_t x) noexcept {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    x = x ^ (x >> 31);
    k.a ^= x;
    k.a = (k.a << 13) | (k.a >> 51);
    k.a *= 0x5851F42D4C957F2DULL;
    k.b = (k.b * 0x2545F4914F6CDD1DULL) ^ (x + 0xA0761D6478BD642FULL);
}

static HashKey key_team_obs(const TeamObs& o, const TeamCanon& c) noexcept {
    HashKey k{0x1122334455667788ULL, 0x99AABBCCDDEEFF00ULL};
    mix_u64(k, (uint64_t(o.rooms_mask) << 16) | (uint64_t(o.phase) << 8) | o.active_helper);
    mix_u64(k, (uint64_t(o.step_in_round) << 24) | (uint64_t(o.actions_rem) << 16) | (uint64_t(o.mommy_free_used) << 8) | uint8_t(o.ic_pick1 + 1));
    mix_u64(k, (uint64_t(o.clock_rem) << 24) | (uint64_t(o.clock_shields_sz) << 16) | (uint64_t(o.done_sz) << 8) | o.boxed_slows_sz);
    mix_u64(k, (uint64_t(o.helper_pos[0]) << 24) | (uint64_t(o.helper_pos[1]) << 16) | (uint64_t(o.helper_pos[2]) << 8) | o.helper_pos[3]);
    uint64_t cm = 0;
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) cm |= 1ULL << o.chore_row.d[i];
    mix_u64(k, cm);
    for (int h = 0; h < 4; ++h) {
        uint64_t hm = 0;
        for (uint8_t i = 0; i < o.carried[h].sz; ++i) hm |= 1ULL << o.carried[h].d[i];
        mix_u64(k, hm);
    }
    uint64_t tm = 0;
    for (uint8_t i = 0; i < o.ready_tools.sz; ++i) tm |= 1ULL << o.ready_tools.d[i];
    mix_u64(k, tm ^ (uint64_t(o.tool_deck_sz) << 16) ^ (uint64_t(o.boxed_tools_sz) << 24));
    uint64_t dm = 0;
    for (uint8_t i = 0; i < o.gremlin_discard.sz; ++i) dm |= 1ULL << (o.gremlin_discard.d[i] - 10);
    mix_u64(k, dm ^ (uint64_t(o.gremlin_hand_sz) << 32) ^ (uint64_t(o.gremlin_deck_sz) << 40));
    mix_u64(k, uint64_t(uint8_t(c.prev_move + 1)) | (uint64_t(c.did_ho) << 8) | (uint64_t(uint8_t(c.last_ho + 1)) << 16));
    return k;
}

static HashKey key_grem_obs(const GremObs& o) noexcept {
    HashKey k{0xF0E1D2C3B4A59687ULL, 0x0123456789ABCDEFULL};
    mix_u64(k, (uint64_t(o.rooms_mask) << 16) | (uint64_t(o.step_in_round) << 8) | o.gremlin_helper);
    mix_u64(k, (uint64_t(o.clock_rem) << 24) | (uint64_t(o.clock_shields_sz) << 16) | (uint64_t(o.done_sz) << 8) | o.boxed_slows_sz);
    mix_u64(k, (uint64_t(o.helper_pos[0]) << 24) | (uint64_t(o.helper_pos[1]) << 16) | (uint64_t(o.helper_pos[2]) << 8) | o.helper_pos[3]);
    uint64_t cm = 0;
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) cm |= 1ULL << o.chore_row.d[i];
    mix_u64(k, cm);
    for (int h = 0; h < 4; ++h) {
        uint64_t hm = 0;
        for (uint8_t i = 0; i < o.carried[h].sz; ++i) hm |= 1ULL << o.carried[h].d[i];
        mix_u64(k, hm);
    }
    mix_u64(k, (uint64_t(o.ready_tool_counts[0]) << 16) | (uint64_t(o.ready_tool_counts[1]) << 8) | o.ready_tool_counts[2] | (uint64_t(o.boxed_tools_sz) << 24));
    uint64_t hm = 0;
    for (uint8_t i = 0; i < o.gremlin_hand.sz; ++i) hm |= (uint64_t(o.gremlin_hand.d[i]) << (i * 8));
    mix_u64(k, hm);
    uint64_t dm = 0;
    for (uint8_t i = 0; i < o.gremlin_discard.sz; ++i) dm |= 1ULL << (o.gremlin_discard.d[i] - 10);
    mix_u64(k, dm ^ (uint64_t(o.gremlin_deck_sz) << 32));
    return k;
}

struct SearchCfg {
    int simulations = 160;
    float c_puct = 0.85f;
    float fpu_red = 0.10f;
    bool dirichlet = false;
    float dir_eps = 0.25f;
    float temperature = 0.0f;
    int max_depth = 40;
    bool use_tactical = true;
    const Gaz1Model* legacy_gaz1 = nullptr;
};

struct SearchOut {
    uint8_t action = 0;
    float root_q = 0.5f;
    float pi[73]{};
    Vec<uint8_t, 27> grem_acts;
    Mask73 team_mask;
};

class GremISMCTS {
public:
    GremISMCTS() { nodes_.reserve(4096); edges_.reserve(65536); links_.reserve(32768); }

    SearchOut search_team(const TeamObs& obs, const TeamCanon& canon, const GremAZModel* model, const SearchCfg& cfg, FastRng& rng) {
        SearchOut res{};
        FastRng det_rng = rng;
        GremState root_det = det_from_team(obs, det_rng);
        Vec<uint8_t, 40> root_acts;
        get_team_actions(root_det, canon, root_acts, &res.team_mask);
        if (root_acts.empty()) { res.action = TA_END; return res; }
        if (root_acts.sz == 1) { res.action = root_acts.d[0]; res.pi[root_acts.d[0]] = 1.0f; return res; }

        if (cfg.use_tactical) {
            int8_t fw = find_team_immediate_win(root_det, canon);
            if (fw >= 0) {
                res.action = static_cast<uint8_t>(fw);
                res.root_q = 1.0f;
                res.pi[res.action] = 1.0f;
                return res;
            }
        }

        reset();
        int32_t root = alloc_node(true, key_team_obs(obs, canon), 0.5f);
        expand_team(root, obs, canon, model, cfg.legacy_gaz1, cfg.dirichlet, cfg.dir_eps, rng);

        for (int sim = 0; sim < cfg.simulations; ++sim) {
            GremState d = det_from_team(obs, rng);
            TeamCanon dc = canon;
            run_sim(root, d, dc, model, cfg, rng);
        }

        const Node& rn = nodes_[root];
        int total_v = 0;
        float best_score = -1e30f;
        uint8_t best_a = root_acts.d[0];
        float wsum = 0.0f;
        float weights[73]{};
        for (int i = 0; i < rn.num_edges; ++i) {
            const Edge& e = edges_[rn.first_edge + i];
            total_v += static_cast<int>(e.visits);
            float q = (e.visits > 0) ? (e.value_sum / static_cast<float>(e.visits)) : rn.v_prior;
            if (cfg.temperature > 0.05f && e.visits > 0) {
                weights[e.action] = std::pow(static_cast<float>(e.visits), 1.0f / cfg.temperature);
                wsum += weights[e.action];
            } else {
                float sc = static_cast<float>(e.visits) + 0.001f * q;
                if (sc > best_score) { best_score = sc; best_a = e.action; }
            }
        }
        float inv_v = (total_v > 0) ? (1.0f / static_cast<float>(total_v)) : 0.0f;
        for (int i = 0; i < rn.num_edges; ++i) {
            const Edge& e = edges_[rn.first_edge + i];
            res.pi[e.action] = static_cast<float>(e.visits) * inv_v;
        }
        if (cfg.temperature > 0.05f && wsum > 0.0f) {
            float pick = rng.next_float() * wsum, acc = 0.0f;
            for (int i = 0; i < rn.num_edges; ++i) {
                uint8_t a = edges_[rn.first_edge + i].action;
                acc += weights[a];
                if (pick <= acc) { best_a = a; break; }
            }
        }
        res.action = best_a;
        res.root_q = (rn.visits > 0) ? (rn.value_sum / static_cast<float>(rn.visits)) : rn.v_prior;
        return res;
    }

    SearchOut search_grem(const GremObs& obs, const GremAZModel* model, const SearchCfg& cfg, FastRng& rng) {
        SearchOut res{};
        FastRng det_rng = rng;
        GremState root_det = det_from_grem(obs, det_rng);
        get_grem_actions(root_det, res.grem_acts);
        if (res.grem_acts.empty()) { res.action = 0; return res; }
        if (res.grem_acts.sz == 1) { res.action = res.grem_acts.d[0]; res.pi[0] = 1.0f; return res; }

        if (cfg.use_tactical) {
            int8_t fw = find_grem_immediate_win(root_det);
            if (fw >= 0) {
                res.action = static_cast<uint8_t>(fw);
                res.root_q = 1.0f;
                for (uint8_t i = 0; i < res.grem_acts.sz; ++i) if (res.grem_acts.d[i] == res.action) res.pi[i] = 1.0f;
                return res;
            }
        }

        reset();
        int32_t root = alloc_node(false, key_grem_obs(obs), 0.5f);
        expand_grem(root, obs, model, cfg.legacy_gaz1, cfg.dirichlet, cfg.dir_eps, rng);

        for (int sim = 0; sim < cfg.simulations; ++sim) {
            GremState d = det_from_grem(obs, rng);
            TeamCanon dc;
            run_sim(root, d, dc, model, cfg, rng);
        }

        const Node& rn = nodes_[root];
        int total_v = 0;
        float best_score = -1e30f;
        uint8_t best_a = res.grem_acts.d[0];
        float wsum = 0.0f;
        float weights[27]{};
        for (int i = 0; i < rn.num_edges; ++i) {
            const Edge& e = edges_[rn.first_edge + i];
            total_v += static_cast<int>(e.visits);
            float q = (e.visits > 0) ? (e.value_sum / static_cast<float>(e.visits)) : rn.v_prior;
            if (cfg.temperature > 0.05f && e.visits > 0) {
                weights[i] = std::pow(static_cast<float>(e.visits), 1.0f / cfg.temperature);
                wsum += weights[i];
            } else {
                float sc = static_cast<float>(e.visits) + 0.001f * q;
                if (sc > best_score) { best_score = sc; best_a = e.action; }
            }
        }
        float inv_v = (total_v > 0) ? (1.0f / static_cast<float>(total_v)) : 0.0f;
        for (int i = 0; i < rn.num_edges && i < res.grem_acts.sz; ++i) {
            res.pi[i] = static_cast<float>(edges_[rn.first_edge + i].visits) * inv_v;
        }
        if (cfg.temperature > 0.05f && wsum > 0.0f) {
            float pick = rng.next_float() * wsum, acc = 0.0f;
            for (int i = 0; i < rn.num_edges && i < res.grem_acts.sz; ++i) {
                acc += weights[i];
                if (pick <= acc) { best_a = edges_[rn.first_edge + i].action; break; }
            }
        }
        res.action = best_a;
        res.root_q = (rn.visits > 0) ? (rn.value_sum / static_cast<float>(rn.visits)) : rn.v_prior;
        return res;
    }

private:
    struct Edge {
        uint8_t action = 0;
        uint32_t visits = 0;
        uint32_t avail = 0;
        float value_sum = 0.0f;
        float prior = 0.0f;
        int32_t first_link = -1;
    };
    struct ChildLink {
        HashKey key;
        bool is_team = true;
        int32_t node_idx = -1;
        int32_t next_link = -1;
    };
    struct Node {
        HashKey key;
        bool is_team = true;
        bool expanded = false;
        uint8_t num_edges = 0;
        uint32_t visits = 0;
        float value_sum = 0.0f;
        float v_prior = 0.5f;
        int32_t first_edge = -1;
    };

    std::vector<Node> nodes_;
    std::vector<Edge> edges_;
    std::vector<ChildLink> links_;

    void reset() noexcept { nodes_.clear(); edges_.clear(); links_.clear(); }

    int32_t alloc_node(bool is_team, const HashKey& k, float vp) noexcept {
        int32_t idx = static_cast<int32_t>(nodes_.size());
        Node n{}; n.key = k; n.is_team = is_team; n.v_prior = vp;
        nodes_.push_back(n);
        return idx;
    }

    static void add_dirichlet(float* p, int n, float eps, FastRng& rng) noexcept {
        if (n <= 1 || eps <= 0.0f) return;
        float alpha = std::clamp(10.0f / static_cast<float>(n), 0.15f, 1.0f);
        float noise[73]{}, sum = 0.0f;
        for (int i = 0; i < n; ++i) {
            float u = std::max(1e-6f, rng.next_float());
            float e = -std::log(u);
            float g = std::pow(e, 1.0f / std::max(0.25f, alpha));
            noise[i] = g; sum += g;
        }
        if (sum <= 0.0f) return;
        for (int i = 0; i < n; ++i) p[i] = (1.0f - eps) * p[i] + eps * (noise[i] / sum);
    }

    float expand_team(int32_t ni, const TeamObs& obs, const TeamCanon& canon, const GremAZModel* model, const Gaz1Model* g1, bool dir, float eps, FastRng& rng) noexcept {
        FastRng dummy(1234ULL);
        GremState det = det_from_team(obs, dummy);
        Vec<uint8_t, 40> acts; Mask73 mask;
        get_team_actions(det, canon, acts, &mask);
        float v_team = 0.5f;
        float priors[73]{};
        if (model) {
            ObsFeat feat; fill_team_feat(obs, feat);
            model->team.eval_both(feat, mask, v_team, priors);
        } else if (g1 && g1->loaded) {
            ObsFeat feat; fill_team_feat(obs, feat);
            g1->eval_team(feat, mask, v_team, priors);
        } else {
            v_team = team_progress(det);
            uint8_t ha = team_heuristic(det, canon);
            float sum = 0.0f;
            for (uint8_t i = 0; i < acts.sz; ++i) {
                priors[acts.d[i]] = (acts.d[i] == ha) ? 3.0f : 1.0f;
                sum += priors[acts.d[i]];
            }
            for (uint8_t i = 0; i < acts.sz; ++i) priors[acts.d[i]] /= sum;
        }
        float lp[40]{};
        for (uint8_t i = 0; i < acts.sz; ++i) lp[i] = priors[acts.d[i]];
        if (dir) add_dirichlet(lp, acts.sz, eps, rng);
        int32_t fe = static_cast<int32_t>(edges_.size());
        for (uint8_t i = 0; i < acts.sz; ++i) {
            Edge e{}; e.action = acts.d[i]; e.prior = lp[i];
            edges_.push_back(e);
        }
        nodes_[ni].first_edge = fe;
        nodes_[ni].num_edges = acts.sz;
        nodes_[ni].v_prior = v_team;
        nodes_[ni].expanded = true;
        return v_team;
    }

    float expand_grem(int32_t ni, const GremObs& obs, const GremAZModel* model, const Gaz1Model* g1, bool dir, float eps, FastRng& rng) noexcept {
        FastRng dummy(5678ULL);
        GremState det = det_from_grem(obs, dummy);
        Vec<uint8_t, 27> acts;
        get_grem_actions(det, acts);
        float v_grem = 0.5f;
        float lp[27]{};
        if (model) {
            ObsFeat feat; fill_grem_feat(obs, feat);
            model->grem.eval_both(feat, obs.gremlin_hand, acts, v_grem, lp);
        } else if (g1 && g1->loaded) {
            ObsFeat feat; fill_grem_feat(obs, feat);
            g1->eval_grem(feat, obs.gremlin_hand, acts, v_grem, lp);
        } else {
            v_grem = 1.0f - team_progress(det);
            uint8_t ha = grem_heuristic(det);
            float sum = 0.0f;
            for (uint8_t i = 0; i < acts.sz; ++i) {
                lp[i] = (acts.d[i] == ha) ? 3.0f : 1.0f;
                sum += lp[i];
            }
            for (uint8_t i = 0; i < acts.sz; ++i) lp[i] /= sum;
        }
        if (dir) add_dirichlet(lp, acts.sz, eps, rng);
        int32_t fe = static_cast<int32_t>(edges_.size());
        for (uint8_t i = 0; i < acts.sz; ++i) {
            Edge e{}; e.action = acts.d[i]; e.prior = lp[i];
            edges_.push_back(e);
        }
        nodes_[ni].first_edge = fe;
        nodes_[ni].num_edges = acts.sz;
        nodes_[ni].v_prior = v_grem;
        nodes_[ni].expanded = true;
        return 1.0f - v_grem;
    }

    int32_t find_or_create_child(int32_t edge_idx, bool is_team, const HashKey& k) noexcept {
        int32_t li = edges_[edge_idx].first_link;
        while (li >= 0) {
            if (links_[li].is_team == is_team && links_[li].key == k) return links_[li].node_idx;
            li = links_[li].next_link;
        }
        int32_t child = alloc_node(is_team, k, 0.5f);
        int32_t nl = static_cast<int32_t>(links_.size());
        ChildLink cl{k, is_team, child, edges_[edge_idx].first_link};
        links_.push_back(cl);
        edges_[edge_idx].first_link = nl;
        return child;
    }

    void run_sim(int32_t root, GremState& d, TeamCanon& dc, const GremAZModel* model, const SearchCfg& cfg, FastRng& rng) noexcept {
        struct PathItem { int32_t node_idx; int32_t edge_idx; bool is_team; };
        PathItem path[48];
        int plen = 0;
        int32_t cur = root;
        float leaf_v_team = 0.5f;
        const Gaz1Model* g1 = cfg.legacy_gaz1;

        for (int depth = 0; depth < cfg.max_depth; ++depth) {
            if (d.phase == GPhase::TEAM_WIN) { leaf_v_team = 1.0f; break; }
            if (d.phase == GPhase::GREMLIN_WIN) { leaf_v_team = 0.0f; break; }
            bool is_team = (d.phase != GPhase::GREMLIN_TURN);

            if (!nodes_[cur].expanded) {
                if (is_team) leaf_v_team = expand_team(cur, to_team_obs(d), dc, model, g1, false, 0.0f, rng);
                else leaf_v_team = expand_grem(cur, to_grem_obs(d), model, g1, false, 0.0f, rng);
                if (!model && (!g1 || !g1->loaded)) {
                    for (int k = 0; k < 18 && d.phase != GPhase::TEAM_WIN && d.phase != GPhase::GREMLIN_WIN; ++k) {
                        if (d.phase == GPhase::GREMLIN_TURN) apply_grem_action(d, grem_heuristic(d));
                        else apply_team_action(d, dc, team_heuristic(d, dc));
                    }
                    leaf_v_team = (d.phase == GPhase::TEAM_WIN) ? 1.0f : ((d.phase == GPhase::GREMLIN_WIN) ? 0.0f : team_progress(d));
                }
                break;
            }

            int32_t chosen_e = -1;
            uint8_t chosen_a = 0;
            if (is_team) {
                Vec<uint8_t, 40> legal; Mask73 lm;
                get_team_actions(d, dc, legal, &lm);
                if (legal.empty()) { leaf_v_team = 0.0f; break; }
                uint32_t avail_n = 0;
                const Node& nd = nodes_[cur];
                for (int i = 0; i < nd.num_edges; ++i) {
                    Edge& e = edges_[nd.first_edge + i];
                    if (lm.test(e.action)) { ++e.avail; avail_n += e.visits; }
                }
                float fpu = std::max(0.0f, nd.v_prior - ((cur == root) ? 0.0f : cfg.fpu_red));
                float sqn = std::sqrt(static_cast<float>(avail_n + 1));
                float bs = -1e30f;
                for (int i = 0; i < nd.num_edges; ++i) {
                    const Edge& e = edges_[nd.first_edge + i];
                    if (!lm.test(e.action)) continue;
                    float q = (e.visits > 0) ? (e.value_sum / static_cast<float>(e.visits)) : fpu;
                    float u = cfg.c_puct * e.prior * sqn / static_cast<float>(1 + e.visits);
                    if (q + u > bs) { bs = q + u; chosen_e = nd.first_edge + i; chosen_a = e.action; }
                }
                if (chosen_e < 0) { leaf_v_team = nd.v_prior; break; }
                apply_team_action(d, dc, chosen_a);
            } else {
                Vec<uint8_t, 27> legal;
                get_grem_actions(d, legal);
                if (legal.empty()) { leaf_v_team = 1.0f; break; }
                uint32_t avail_n = 0;
                const Node& nd = nodes_[cur];
                auto is_leg = [&](uint8_t a) { for (uint8_t j = 0; j < legal.sz; ++j) if (legal.d[j] == a) return true; return false; };
                for (int i = 0; i < nd.num_edges; ++i) {
                    Edge& e = edges_[nd.first_edge + i];
                    if (is_leg(e.action)) { ++e.avail; avail_n += e.visits; }
                }
                float fpu = std::max(0.0f, nd.v_prior - ((cur == root) ? 0.0f : cfg.fpu_red));
                float sqn = std::sqrt(static_cast<float>(avail_n + 1));
                float bs = -1e30f;
                for (int i = 0; i < nd.num_edges; ++i) {
                    const Edge& e = edges_[nd.first_edge + i];
                    if (!is_leg(e.action)) continue;
                    float q = (e.visits > 0) ? (e.value_sum / static_cast<float>(e.visits)) : fpu;
                    float u = cfg.c_puct * e.prior * sqn / static_cast<float>(1 + e.visits);
                    if (q + u > bs) { bs = q + u; chosen_e = nd.first_edge + i; chosen_a = e.action; }
                }
                if (chosen_e < 0) { leaf_v_team = 1.0f - nd.v_prior; break; }
                apply_grem_action(d, chosen_a);
            }

            path[plen++] = {cur, chosen_e, is_team};
            if (d.phase == GPhase::TEAM_WIN) { leaf_v_team = 1.0f; break; }
            if (d.phase == GPhase::GREMLIN_WIN) { leaf_v_team = 0.0f; break; }
            if (depth + 1 >= cfg.max_depth) {
                if (model) {
                    ObsFeat ff;
                    if (d.phase == GPhase::GREMLIN_TURN) { fill_grem_feat(to_grem_obs(d), ff); leaf_v_team = 1.0f - model->grem.eval_value(ff); }
                    else { fill_team_feat(to_team_obs(d), ff); leaf_v_team = model->team.eval_value(ff); }
                } else if (g1 && g1->loaded) {
                    ObsFeat ff;
                    if (d.phase == GPhase::GREMLIN_TURN) { fill_grem_feat(to_grem_obs(d), ff); leaf_v_team = 1.0f - g1->eval_val(g1->grem_v, ff); }
                    else { fill_team_feat(to_team_obs(d), ff); leaf_v_team = g1->eval_val(g1->team_v, ff); }
                } else {
                    leaf_v_team = team_progress(d);
                }
                break;
            }
            bool nxt_team = (d.phase != GPhase::GREMLIN_TURN);
            HashKey nk = nxt_team ? key_team_obs(to_team_obs(d), dc) : key_grem_obs(to_grem_obs(d));
            cur = find_or_create_child(chosen_e, nxt_team, nk);
        }

        for (int i = 0; i < plen; ++i) {
            float v = path[i].is_team ? leaf_v_team : (1.0f - leaf_v_team);
            nodes_[path[i].node_idx].visits++;
            nodes_[path[i].node_idx].value_sum += v;
            edges_[path[i].edge_idx].visits++;
            edges_[path[i].edge_idx].value_sum += v;
        }
        if (plen == 0) {
            float v = nodes_[root].is_team ? leaf_v_team : (1.0f - leaf_v_team);
            nodes_[root].visits++;
            nodes_[root].value_sum += v;
        }
    }
};

// ---------------------------------------------------------------------------
// GAZ2 Training Loop: Aux Targets + Historical Opponent Pool (70% latest / 30% past)
// ---------------------------------------------------------------------------
struct TeamSample { ObsFeat f; Mask73 legal; float pi[TEAM_ACTS]{}; float z = 0.0f; GazAux aux{}; bool has_pol = false; };
struct GremSample { ObsFeat f; Vec<uint8_t, 3> hand; Vec<uint8_t, 27> acts; float pi[27]{}; float z = 0.0f; GazAux aux{}; bool has_pol = false; };

static void train(
    const std::string& out_path, int gens, int gpg, int gen0_games, int threads,
    const GremConfig& base_cfg, uint8_t min_m, uint8_t max_m,
    uint8_t min_c, uint8_t max_c, int fast_sims, int full_sims, uint64_t seed) {
    GremAZModel model;
    model.init(seed);
    AdamW opt_t, opt_g;
    opt_t.init(Gaz2TeamNet::PARAM_COUNT);
    opt_g.init(Gaz2GremNet::PARAM_COUNT);

    std::vector<GremAZModel> hist_pool;
    std::vector<TeamSample> tbuf; std::vector<GremSample> gbuf;
    tbuf.reserve(120000); gbuf.reserve(60000);
    std::vector<std::string> gen_logs;
    int mspan = std::max(1, int(max_m) - int(min_m) + 1);
    int cspan = std::max(1, int(max_c) - int(min_c) + 1);

    std::cout << "=== GAZ2 Grid-ResNet Training (Team=" << Gaz2TeamNet::PARAM_COUNT
              << " + Grem=" << Gaz2GremNet::PARAM_COUNT << " = "
              << (Gaz2TeamNet::PARAM_COUNT + Gaz2GremNet::PARAM_COUNT) << " params) ===\n" << std::flush;

    for (int gen = 0; gen < gens; ++gen) {
        auto t0 = std::chrono::steady_clock::now();
        int ng = (gen == 0) ? gen0_games : gpg;
        const GremAZModel* cur_mp = (gen == 0) ? nullptr : &model;
        const int pool_sz = static_cast<int>(hist_pool.size());
        std::vector<std::vector<TeamSample>> tt(static_cast<size_t>(threads));
        std::vector<std::vector<GremSample>> tg(static_cast<size_t>(threads));
        std::atomic<int> idx{0}, tw{0}, bal{0}, clk{0};
        std::atomic<long long> tot_r{0};

        std::vector<std::thread> ws;
        for (int t = 0; t < threads; ++t) {
            ws.emplace_back([&, t]() {
                GremISMCTS mcts;
                FastRng rng(seed + static_cast<uint64_t>(gen + 1) * 10007ULL + static_cast<uint64_t>(t) * 97ULL);
                while (true) {
                    int gi = idx.fetch_add(1);
                    if (gi >= ng) break;
                    GremConfig cfg = base_cfg;
                    cfg.clock_len = static_cast<uint8_t>(min_c + ((gi / 4) % cspan));
                    uint8_t tc_n = static_cast<uint8_t>(min_m + ((gi / (4 * cspan)) % mspan));
                    GremState s = create_initial(tc_n, 4000000u + static_cast<uint32_t>(gen) * 50000u + static_cast<uint32_t>(gi), static_cast<int8_t>(gi % 4), cfg);
                    TeamCanon tc;

                    // 70% latest vs latest, 15% latest Team vs past Gremlin, 15% past Team vs latest Gremlin
                    const GremAZModel* team_mp = cur_mp;
                    const GremAZModel* grem_mp = cur_mp;
                    bool rec_team = true, rec_grem = true;
                    if (gen >= 2 && pool_sz > 0) {
                        int r100 = gi % 20;
                        if (r100 >= 14 && r100 < 17) {
                            grem_mp = &hist_pool[rng.next_below(static_cast<uint32_t>(pool_sz))];
                            rec_grem = false;
                        } else if (r100 >= 17) {
                            team_mp = &hist_pool[rng.next_below(static_cast<uint32_t>(pool_sz))];
                            rec_team = false;
                        }
                    }

                    std::vector<TeamSample> ep_t; std::vector<GremSample> ep_g;
                    for (int st = 0; st < 180 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
                        bool full = (rng.next_float() < (gen == 0 ? 0.35f : 0.30f));
                        SearchCfg sc{};
                        sc.simulations = full ? (gen == 0 ? 64 : full_sims) : (gen == 0 ? 24 : fast_sims);
                        sc.dirichlet = full;
                        sc.temperature = (s.round_num <= 2) ? 0.55f : 0.12f;
                        sc.use_tactical = true;
                        if (s.phase == GPhase::GREMLIN_TURN) {
                            GremObs go = to_grem_obs(s);
                            SearchOut out = mcts.search_grem(go, grem_mp, sc, rng);
                            if (rec_grem && !out.grem_acts.empty()) {
                                GremSample gs{};
                                fill_grem_feat(go, gs.f);
                                gs.hand = go.gremlin_hand;
                                gs.acts = out.grem_acts;
                                gs.has_pol = full && (out.grem_acts.sz >= 2);
                                if (gs.has_pol) std::memcpy(gs.pi, out.pi, sizeof(float) * 27);
                                ep_g.push_back(gs);
                            }
                            apply_grem_action(s, out.action);
                        } else {
                            TeamObs to = to_team_obs(s);
                            SearchOut out = mcts.search_team(to, tc, team_mp, sc, rng);
                            if (rec_team && out.team_mask.count() >= 1) {
                                TeamSample ts{};
                                fill_team_feat(to, ts.f);
                                ts.legal = out.team_mask;
                                ts.has_pol = full && (out.team_mask.count() >= 2);
                                if (ts.has_pol) std::memcpy(ts.pi, out.pi, sizeof(float) * TEAM_ACTS);
                                ep_t.push_back(ts);
                            }
                            apply_team_action(s, tc, out.action);
                        }
                    }
                    bool won_t = (s.phase == GPhase::TEAM_WIN);
                    float zt = won_t ? 1.0f : 0.0f;
                    if (won_t) tw.fetch_add(1);
                    else if (s.loss == GLoss::TOTAL_BALAGAN) bal.fetch_add(1);
                    else if (s.loss == GLoss::SHABBAT_CLOCK) clk.fetch_add(1);
                    tot_r.fetch_add(s.round_num);

                    uint8_t m_left = static_cast<uint8_t>(std::max(0, int(s.total_chores) - int(s.done_chores.sz)));
                    int spare_clk = won_t ? std::max(0, int(s.clock_rem()) - 1 + int(s.clock_shields.sz)) : 0;
                    GazAux aux{};
                    aux.missions_left_frac = std::clamp(float(m_left) / float(std::max<uint8_t>(1, s.total_chores)), 0.0f, 1.0f);
                    aux.spare_clocks_frac = std::clamp(float(spare_clk) / float(std::max<uint8_t>(1, s.cfg.clock_len)), 0.0f, 1.0f);
                    aux.blocked_frac = std::clamp(float(count_blocked_rooms(s.rooms_mask)) / 9.0f, 0.0f, 1.0f);

                    for (auto& x : ep_t) { x.z = zt; x.aux = aux; }
                    for (auto& x : ep_g) { x.z = 1.0f - zt; x.aux = aux; }
                    tt[static_cast<size_t>(t)].insert(tt[static_cast<size_t>(t)].end(), ep_t.begin(), ep_t.end());
                    tg[static_cast<size_t>(t)].insert(tg[static_cast<size_t>(t)].end(), ep_g.begin(), ep_g.end());
                }
            });
        }
        for (auto& w : ws) w.join();
        if (gen == 1) { tbuf.clear(); gbuf.clear(); opt_t.init(Gaz2TeamNet::PARAM_COUNT); opt_g.init(Gaz2GremNet::PARAM_COUNT); }
        for (auto& x : tt) tbuf.insert(tbuf.end(), x.begin(), x.end());
        for (auto& x : tg) gbuf.insert(gbuf.end(), x.begin(), x.end());
        if (tbuf.size() > 120000) tbuf.erase(tbuf.begin(), tbuf.begin() + static_cast<ptrdiff_t>(tbuf.size() - 120000));
        if (gbuf.size() > 60000) gbuf.erase(gbuf.begin(), gbuf.begin() + static_cast<ptrdiff_t>(gbuf.size() - 60000));

        // Parallel Mini-Batch AdamW Updates (Cosine LR)
        FastRng sr(seed + 77777ULL + static_cast<uint64_t>(gen));
        float progress = static_cast<float>(gen) / static_cast<float>(std::max(1, gens - 1));
        float lr = (gen == 0) ? 1.5e-3f : (1.5e-4f + 0.5f * (1.0e-3f - 1.5e-4f) * (1.0f + std::cos(3.14159265f * progress)));
        int steps = (gen == 0) ? 320 : 280;
        constexpr int BS = 128;

        std::vector<std::vector<float>> t_gt(static_cast<size_t>(threads), std::vector<float>(Gaz2TeamNet::PARAM_COUNT));
        std::vector<std::vector<float>> t_gg(static_cast<size_t>(threads), std::vector<float>(Gaz2GremNet::PARAM_COUNT));
        std::vector<float> sum_gt(Gaz2TeamNet::PARAM_COUNT), sum_gg(Gaz2GremNet::PARAM_COUNT);
        double ltv = 0, ltp = 0, lgv = 0, lgp = 0;
        size_t tp_n = 0, gp_n = 0;

        for (int step = 0; step < steps; ++step) {
            uint32_t t_idx[BS], g_idx[BS];
            for (int b = 0; b < BS; ++b) {
                t_idx[b] = sr.next_below(static_cast<uint32_t>(tbuf.size()));
                g_idx[b] = sr.next_below(static_cast<uint32_t>(gbuf.size()));
            }
            std::vector<double> tvl(threads, 0), tpl(threads, 0), gvl(threads, 0), gpl(threads, 0);
            std::vector<size_t> tpc(threads, 0), gpc(threads, 0);
            std::vector<std::thread> bws;
            for (int tid = 0; tid < threads; ++tid) {
                bws.emplace_back([&, tid]() {
                    auto& gt = t_gt[tid]; auto& gg = t_gg[tid];
                    std::fill(gt.begin(), gt.end(), 0.0f); std::fill(gg.begin(), gg.end(), 0.0f);
                    for (int b = tid; b < BS; b += threads) {
                        const auto& s1 = tbuf[t_idx[b]];
                        float vl = 0, pl = 0;
                        model.team.forward_backward(s1.f, s1.z, s1.aux, s1.has_pol, s1.legal, s1.pi, gt.data(), 0.25f, &vl, &pl);
                        tvl[tid] += vl; if (s1.has_pol) { tpl[tid] += pl; ++tpc[tid]; }

                        const auto& s2 = gbuf[g_idx[b]];
                        float vl2 = 0, pl2 = 0;
                        model.grem.forward_backward(s2.f, s2.z, s2.aux, s2.has_pol, s2.hand, s2.acts, s2.pi, gg.data(), 0.25f, &vl2, &pl2);
                        gvl[tid] += vl2; if (s2.has_pol) { gpl[tid] += pl2; ++gpc[tid]; }
                    }
                });
            }
            for (auto& w : bws) w.join();
            std::fill(sum_gt.begin(), sum_gt.end(), 0.0f);
            std::fill(sum_gg.begin(), sum_gg.end(), 0.0f);
            for (int tid = 0; tid < threads; ++tid) {
                ltv += tvl[tid]; ltp += tpl[tid]; tp_n += tpc[tid];
                lgv += gvl[tid]; lgp += gpl[tid]; gp_n += gpc[tid];
                for (size_t k = 0; k < Gaz2TeamNet::PARAM_COUNT; ++k) sum_gt[k] += t_gt[tid][k];
                for (size_t k = 0; k < Gaz2GremNet::PARAM_COUNT; ++k) sum_gg[k] += t_gg[tid][k];
            }
            float inv_bs = 1.0f / static_cast<float>(BS);
            for (float& x : sum_gt) x *= inv_bs;
            for (float& x : sum_gg) x *= inv_bs;
            opt_t.update(model.team.params, sum_gt, lr);
            opt_g.update(model.grem.params, sum_gg, lr);
        }

        // Save per-generation checkpoint & update historical opponent pool (keep up to 8 recent checkpoints)
        model.save(out_path);
        model.save(out_path + ".gen" + std::to_string(gen) + ".bin");
        if (gen >= 1) {
            hist_pool.push_back(model);
            if (hist_pool.size() > 8) hist_pool.erase(hist_pool.begin());
        }

        double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        double twr = static_cast<double>(tw.load()) / ng;
        double ar = static_cast<double>(tot_r.load()) / ng;
        double denom = static_cast<double>(steps) * BS;
        double t_pl = tp_n ? (ltp / tp_n) : 0.0;
        double g_pl = gp_n ? (lgp / gp_n) : 0.0;
        std::cout << "[GAZ2 " << cfg_label(base_cfg) << " Gen " << gen << "] team_wr=" << std::fixed << std::setprecision(3) << twr
                  << " clk=" << clk.load() << " bal=" << bal.load()
                  << " avgR=" << std::setprecision(2) << ar
                  << " tloss=(" << std::setprecision(3) << (ltv / denom) << "," << t_pl << ")"
                  << " gloss=(" << (lgv / denom) << "," << g_pl << ")"
                  << " pool=" << hist_pool.size()
                  << " buf=(" << tbuf.size() << "," << gbuf.size() << ")"
                  << " sec=" << std::setprecision(1) << el << "\n" << std::flush;
        std::ostringstream oss;
        oss << "{\"gen\":" << gen << ",\"team_wr\":" << twr << ",\"clk\":" << clk.load()
            << ",\"bal\":" << bal.load() << ",\"avg_r\":" << ar << ",\"tv_loss\":" << (ltv / denom)
            << ",\"tp_loss\":" << t_pl << ",\"gv_loss\":" << (lgv / denom)
            << ",\"gp_loss\":" << g_pl << ",\"sec\":" << el << "}";
        gen_logs.push_back(oss.str());
        std::ofstream log(out_path + ".train.json");
        log << "{\"config\":\"" << cfg_label(base_cfg) << "\",\"min_m\":" << int(min_m) << ",\"max_m\":" << int(max_m)
            << ",\"min_c\":" << int(min_c) << ",\"max_c\":" << int(max_c) << ",\"generations\":[";
        for (size_t i = 0; i < gen_logs.size(); ++i) log << (i ? "," : "") << gen_logs[i];
        log << "]}\n";
    }
}

// ---------------------------------------------------------------------------
// Evaluation + 200-Pair Head-to-Head Duplicate Benchmark (GAZ2 vs Wave 9 GAZ1)
// ---------------------------------------------------------------------------
static void eval(
    uint8_t tc_n, const GremAZModel* m_team, const GremAZModel* m_grem,
    int team_sims, int grem_sims, uint32_t seed_start, int count, int threads,
    const std::string& out_path, const GremConfig& cfg,
    const std::string& tpol, const std::string& gpol,
    const Gaz1Model* g1_team = nullptr, const Gaz1Model* g1_grem = nullptr) {
    auto t0 = std::chrono::steady_clock::now();
    struct Row { bool tw; uint8_t grem, rounds, done, blk; GLoss loss; uint16_t handoffs, guards; };
    std::vector<Row> rows(static_cast<size_t>(count));
    std::vector<std::thread> ws;
    for (int t = 0; t < threads; ++t) {
        ws.emplace_back([&, t]() {
            GremISMCTS mcts;
            SearchCfg tcfg{}; tcfg.simulations = team_sims; tcfg.use_tactical = true; tcfg.legacy_gaz1 = g1_team;
            SearchCfg gcfg{}; gcfg.simulations = grem_sims; gcfg.use_tactical = true; gcfg.legacy_gaz1 = g1_grem;
            for (int gi = t; gi < count; gi += threads) {
                uint32_t sd = seed_start + static_cast<uint32_t>(gi);
                FastRng rng(80809ULL + sd * 31ULL);
                GremState s = create_initial(tc_n, sd, static_cast<int8_t>(gi % 4), cfg);
                TeamCanon tc;
                for (int st = 0; st < 200 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
                    if (s.phase == GPhase::GREMLIN_TURN) {
                        uint8_t ga = 0;
                        if (gpol == "az" || gpol == "gaz1") ga = mcts.search_grem(to_grem_obs(s), m_grem, gcfg, rng).action;
                        else ga = grem_heuristic(s);
                        apply_grem_action(s, ga);
                    } else {
                        uint8_t ta = TA_END;
                        if (tpol == "az" || tpol == "gaz1") ta = mcts.search_team(to_team_obs(s), tc, m_team, tcfg, rng).action;
                        else ta = team_heuristic(s, tc);
                        apply_team_action(s, tc, ta);
                    }
                }
                rows[static_cast<size_t>(gi)] = {s.phase == GPhase::TEAM_WIN, s.gremlin_helper, s.round_num,
                                                 s.done_chores.sz, count_blocked_rooms(s.rooms_mask), s.loss,
                                                 s.handoffs_used, s.abba_guards};
            }
        });
    }
    for (auto& w : ws) w.join();
    int tw = 0, l_clk = 0, l_bal = 0, bw[4]{}, bn[4]{};
    double sr = 0, sd_sum = 0, sho = 0, sgd = 0, sblk = 0;
    for (const auto& r : rows) {
        ++bn[r.grem];
        if (r.tw) { ++tw; ++bw[r.grem]; }
        else if (r.loss == GLoss::SHABBAT_CLOCK) ++l_clk;
        else if (r.loss == GLoss::TOTAL_BALAGAN) ++l_bal;
        sr += r.rounds; sd_sum += r.done; sho += r.handoffs; sgd += r.guards; sblk += r.blk;
    }
    double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double inv = 1.0 / std::max(1, count);
    std::string lbl = cfg_label(cfg);
    if (!out_path.empty()) {
        std::ofstream ofs(out_path);
        ofs << std::fixed << std::setprecision(4)
            << "{\"engine\":\"gremlin_az2\",\"config\":\"" << lbl
            << "\",\"team_policy\":\"" << tpol << "\",\"grem_policy\":\"" << gpol
            << "\",\"team_sims\":" << team_sims << ",\"grem_sims\":" << grem_sims
            << ",\"seed_start\":" << seed_start << ",\"total_chores\":" << int(tc_n)
            << ",\"games\":" << count << ",\"team_wins\":" << tw << ",\"gremlin_wins\":" << (count - tw)
            << ",\"team_win_rate\":" << (tw * inv) << ",\"gremlin_win_rate\":" << ((count - tw) * inv)
            << ",\"loss_shabbat_clock\":" << l_clk << ",\"loss_total_balagan\":" << l_bal
            << ",\"avg_rounds\":" << (sr * inv) << ",\"avg_missions_done\":" << (sd_sum * inv)
            << ",\"avg_blocked_end\":" << (sblk * inv) << ",\"elapsed_sec\":" << el << "}\n";
    }
    std::cout << "[GAZ2-EVAL " << lbl << " " << int(tc_n) << "M " << tpol << "(" << team_sims << ")/" << gpol << "(" << grem_sims << ")] "
              << "Team=" << tw << "/" << count << " (" << std::fixed << std::setprecision(1) << (100.0 * tw * inv) << "%) "
              << "clk=" << l_clk << " bal=" << l_bal
              << " avgR=" << std::setprecision(2) << (sr * inv)
              << " done=" << (sd_sum * inv)
              << " [AB=" << bw[0] << "/" << bn[0] << " NA=" << bw[1] << "/" << bn[1]
              << " MO=" << bw[2] << "/" << bn[2] << " ME=" << bw[3] << "/" << bn[3]
              << "] " << std::setprecision(1) << el << "s\n" << std::flush;
}

static void bench_vs_gaz1(
    uint8_t tc_n, const GremAZModel& gaz2, const Gaz1Model& gaz1,
    int sims, uint32_t seed_start, int count, int threads, const GremConfig& cfg, const std::string& out_path) {
    auto t0 = std::chrono::steady_clock::now();
    std::vector<int> gaz2_t_win(count, 0), gaz2_g_win(count, 0);
    std::vector<std::thread> ws;
    for (int t = 0; t < threads; ++t) {
        ws.emplace_back([&, t]() {
            GremISMCTS mcts;
            for (int gi = t; gi < count; gi += threads) {
                uint32_t sd = seed_start + static_cast<uint32_t>(gi);
                // Match A: GAZ2 Team vs GAZ1 Gremlin
                {
                    FastRng rng(90901ULL + sd * 37ULL);
                    GremState s = create_initial(tc_n, sd, static_cast<int8_t>(gi % 4), cfg);
                    TeamCanon tc;
                    SearchCfg tcfg{}; tcfg.simulations = sims; tcfg.use_tactical = true;
                    SearchCfg gcfg{}; gcfg.simulations = sims; gcfg.use_tactical = true; gcfg.legacy_gaz1 = &gaz1;
                    for (int st = 0; st < 200 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
                        if (s.phase == GPhase::GREMLIN_TURN) apply_grem_action(s, mcts.search_grem(to_grem_obs(s), nullptr, gcfg, rng).action);
                        else apply_team_action(s, tc, mcts.search_team(to_team_obs(s), tc, &gaz2, tcfg, rng).action);
                    }
                    gaz2_t_win[gi] = (s.phase == GPhase::TEAM_WIN) ? 1 : 0;
                }
                // Match B: GAZ1 Team vs GAZ2 Gremlin
                {
                    FastRng rng(90902ULL + sd * 37ULL);
                    GremState s = create_initial(tc_n, sd, static_cast<int8_t>(gi % 4), cfg);
                    TeamCanon tc;
                    SearchCfg tcfg{}; tcfg.simulations = sims; tcfg.use_tactical = true; tcfg.legacy_gaz1 = &gaz1;
                    SearchCfg gcfg{}; gcfg.simulations = sims; gcfg.use_tactical = true;
                    for (int st = 0; st < 200 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
                        if (s.phase == GPhase::GREMLIN_TURN) apply_grem_action(s, mcts.search_grem(to_grem_obs(s), &gaz2, gcfg, rng).action);
                        else apply_team_action(s, tc, mcts.search_team(to_team_obs(s), tc, nullptr, tcfg, rng).action);
                    }
                    gaz2_g_win[gi] = (s.phase == GPhase::GREMLIN_WIN) ? 1 : 0;
                }
            }
        });
    }
    for (auto& w : ws) w.join();
    int tw = 0, gw = 0, both = 0, split = 0, lost_both = 0;
    for (int i = 0; i < count; ++i) {
        tw += gaz2_t_win[i]; gw += gaz2_g_win[i];
        int sc = gaz2_t_win[i] + gaz2_g_win[i];
        if (sc == 2) ++both; else if (sc == 1) ++split; else ++lost_both;
    }
    double total_score = double(tw + gw) / double(2 * count);
    double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::cout << "[BENCH GAZ2 vs Wave9 GAZ1 | " << int(tc_n) << "M | " << count << " duplicate pairs (" << (2 * count) << " games) | sims=" << sims << "] "
              << "GAZ2 Score=" << (tw + gw) << "/" << (2 * count) << " (" << std::fixed << std::setprecision(1) << (100.0 * total_score) << "%) "
              << "| GAZ2 Team=" << tw << "/" << count << " (" << (100.0 * tw / count) << "%) "
              << "| GAZ2 Grem=" << gw << "/" << count << " (" << (100.0 * gw / count) << "%) "
              << "| Pairs W/D/L=" << both << "/" << split << "/" << lost_both
              << " | " << el << "s\n" << std::flush;
    if (!out_path.empty()) {
        std::ofstream ofs(out_path);
        ofs << std::fixed << std::setprecision(4)
            << "{\"missions\":" << int(tc_n) << ",\"pairs\":" << count << ",\"sims\":" << sims
            << ",\"gaz2_total_wins\":" << (tw + gw) << ",\"total_games\":" << (2 * count)
            << ",\"gaz2_score\":" << total_score
            << ",\"gaz2_team_wins\":" << tw << ",\"gaz2_grem_wins\":" << gw
            << ",\"pairs_win\":" << both << ",\"pairs_split\":" << split << ",\"pairs_loss\":" << lost_both
            << ",\"elapsed_sec\":" << el << "}\n";
    }
}

// ---------------------------------------------------------------------------
// Interactive & PvP Zero-Cheating CLI (identical UX to gremlin_lab.cpp)
// ---------------------------------------------------------------------------
struct PlaySession {
    uint8_t side = 2;
    int team_sims = 200, grem_sims = 200;
    uint32_t rng_step = 1;
    std::string model_path;
    GremState s{};
    TeamCanon canon{};
    std::vector<std::string> last_team_log, last_grem_log;
};

template <typename T, uint8_t Cap>
static void write_vec(std::ostream& os, const Vec<T, Cap>& v) {
    os << int(v.sz); for (uint8_t i = 0; i < v.sz; ++i) os << " " << int(v.d[i]); os << "\n";
}
template <typename T, uint8_t Cap>
static bool read_vec(std::istream& is, Vec<T, Cap>& v) {
    int n = 0; if (!(is >> n) || n < 0 || n > int(Cap)) return false;
    v.clear();
    for (int i = 0; i < n; ++i) { int x = 0; if (!(is >> x)) return false; v.push(static_cast<T>(x)); }
    return true;
}
static void write_sv(std::ostream& os, const std::vector<std::string>& v) {
    os << v.size() << "\n"; for (const auto& s : v) os << s << "\n";
}
static void read_sv(std::istream& is, std::vector<std::string>& v) {
    v.clear(); size_t n = 0; if (!(is >> n)) return;
    std::string d; std::getline(is, d);
    for (size_t i = 0; i < n && i < 200; ++i) { std::string l; if (!std::getline(is, l)) break; v.push_back(l); }
}

static bool save_sess(const std::string& path, const PlaySession& ps) {
    std::ofstream os(path); if (!os) return false;
    const GremState& s = ps.s;
    os << int(ps.side) << " " << ps.team_sims << " " << ps.grem_sims << " " << ps.rng_step << "\n";
    os << ps.model_path << "\n";
    os << s.seed << " " << int(s.total_chores) << " " << int(s.cfg.rhythm) << " " << int(s.cfg.balagan_limit)
       << " " << int(s.cfg.clock_len) << " " << int(s.cfg.start_tools) << " " << int(s.cfg.box_aviel)
       << " " << int(s.cfg.allow_lure) << " " << int(s.cfg.tool_on_team_chore) << " " << int(s.cfg.grem_plays) << "\n";
    os << int(s.gremlin_helper) << " " << int(s.team_order[0]) << " " << int(s.team_order[1]) << " "
       << int(s.team_order[2]) << " " << int(s.step_in_round) << " " << int(s.round_num) << " "
       << int(s.active_helper) << " " << int(s.actions_rem) << " " << int(s.mommy_free_used) << " "
       << int(s.ic_pick1) << " " << int(s.phase) << " " << int(s.loss) << "\n";
    os << s.rooms_mask << " " << int(s.clock_flipped) << " " << s.done_mask << " "
       << s.lures_used << " " << s.abba_guards << " " << s.handoffs_used << "\n";
    for (int i = 0; i < 9; ++i) os << (i ? " " : "") << int(s.room_ids[i]);
    os << "\n";
    for (int i = 0; i < 9; ++i) os << (i ? " " : "") << int(s.room_zones[i]);
    os << "\n";
    for (int i = 0; i < 4; ++i) os << (i ? " " : "") << int(s.helper_pos[i]);
    os << "\n";
    write_vec(os, s.boxed_rooms);
    for (int h = 0; h < 4; ++h) write_vec(os, s.carried[h]);
    write_vec(os, s.chore_row); write_vec(os, s.chore_deck); write_vec(os, s.done_chores); write_vec(os, s.boxed_chores);
    write_vec(os, s.clock_row); write_vec(os, s.boxed_clocks); write_vec(os, s.clock_shields);
    write_vec(os, s.ready_tools); write_vec(os, s.tool_deck); write_vec(os, s.tool_discard); write_vec(os, s.boxed_tools);
    write_vec(os, s.gremlin_hand); write_vec(os, s.gremlin_deck); write_vec(os, s.gremlin_discard); write_vec(os, s.boxed_slows);
    os << int(ps.canon.prev_move) << " " << int(ps.canon.did_ho) << " " << int(ps.canon.last_ho) << "\n";
    write_sv(os, ps.last_team_log); write_sv(os, ps.last_grem_log);
    return os.good();
}

static bool load_sess(const std::string& path, PlaySession& ps) {
    std::ifstream is(path); if (!is) return false;
    int side = 0, tc = 0, rh = 0, bl = 0, cl = 0, st = 0, ba = 0, al = 0, ttc = 1, gp = 2;
    if (!(is >> side >> ps.team_sims >> ps.grem_sims >> ps.rng_step)) return false;
    ps.side = static_cast<uint8_t>(side);
    std::string d; std::getline(is, d); std::getline(is, ps.model_path);
    GremState& s = ps.s;
    if (!(is >> s.seed >> tc >> rh >> bl >> cl >> st >> ba >> al >> ttc >> gp)) return false;
    s.total_chores = static_cast<uint8_t>(tc);
    s.cfg = GremConfig{static_cast<uint8_t>(rh), static_cast<uint8_t>(bl), static_cast<uint8_t>(cl),
                       static_cast<uint8_t>(st), ba != 0, al != 0, ttc != 0, static_cast<uint8_t>(gp)};
    int gh=0,t0=0,t1=0,t2=0,sir=0,rn=0,ah=0,ar=0,mf=0,icp=0,ph=0,ls=0;
    if (!(is >> gh >> t0 >> t1 >> t2 >> sir >> rn >> ah >> ar >> mf >> icp >> ph >> ls)) return false;
    s.gremlin_helper = static_cast<uint8_t>(gh); s.team_order[0]=static_cast<uint8_t>(t0); s.team_order[1]=static_cast<uint8_t>(t1); s.team_order[2]=static_cast<uint8_t>(t2);
    s.step_in_round=static_cast<uint8_t>(sir); s.round_num=static_cast<uint8_t>(rn); s.active_helper=static_cast<uint8_t>(ah); s.actions_rem=static_cast<uint8_t>(ar);
    s.mommy_free_used=(mf!=0); s.ic_pick1=static_cast<int8_t>(icp); s.phase=static_cast<GPhase>(ph); s.loss=static_cast<GLoss>(ls);
    int cfl = 0;
    if (!(is >> s.rooms_mask >> cfl >> s.done_mask >> s.lures_used >> s.abba_guards >> s.handoffs_used)) return false;
    s.clock_flipped = static_cast<uint8_t>(cfl);
    for (int i = 0; i < 9; ++i) { int x = 0; if (!(is >> x)) return false; s.room_ids[i] = static_cast<uint8_t>(x); }
    for (int i = 0; i < 9; ++i) { int x = 0; if (!(is >> x)) return false; s.room_zones[i] = static_cast<uint8_t>(x); }
    for (int i = 0; i < 4; ++i) { int x = 0; if (!(is >> x)) return false; s.helper_pos[i] = static_cast<uint8_t>(x); }
    if (!read_vec(is, s.boxed_rooms)) return false;
    for (int h = 0; h < 4; ++h) if (!read_vec(is, s.carried[h])) return false;
    if (!read_vec(is, s.chore_row) || !read_vec(is, s.chore_deck) || !read_vec(is, s.done_chores) || !read_vec(is, s.boxed_chores) ||
        !read_vec(is, s.clock_row) || !read_vec(is, s.boxed_clocks) || !read_vec(is, s.clock_shields) ||
        !read_vec(is, s.ready_tools) || !read_vec(is, s.tool_deck) || !read_vec(is, s.tool_discard) || !read_vec(is, s.boxed_tools) ||
        !read_vec(is, s.gremlin_hand) || !read_vec(is, s.gremlin_deck) || !read_vec(is, s.gremlin_discard) || !read_vec(is, s.boxed_slows)) return false;
    int pm=-1, dh=0, lh=-1; if (!(is >> pm >> dh >> lh)) return false;
    ps.canon.prev_move = static_cast<int8_t>(pm); ps.canon.did_ho = (dh != 0); ps.canon.last_ho = static_cast<int8_t>(lh);
    read_sv(is, ps.last_team_log); read_sv(is, ps.last_grem_log);
    return true;
}

static const char* zlab(uint8_t z) noexcept { static const char* Z[4]={"Kitchen","Downstairs","Table","Upstairs"}; return z<4?Z[z]:"?"; }
static const char* rslab(uint8_t st) noexcept { return st==ROOM_BLOCKED?"BLOCKED":(st==ROOM_CLUTTERED?"CLUT":"CLEAR"); }
static const char* tlab(uint8_t tid) noexcept { uint8_t k=TOOL_KIND_BY_IDX[tid]; return k==0?"IceCoffee":(k==1?"SnackSummons":"CousinAviel"); }
static const char* gloss_name(GLoss l) noexcept { return l==GLoss::SHABBAT_CLOCK?"SHABBAT_CLOCK":(l==GLoss::TOTAL_BALAGAN?"TOTAL_BALAGAN":"NONE"); }
static std::string slab(uint8_t ec) {
    uint8_t si = static_cast<uint8_t>(ec - 10);
    std::string id = SLOW_IDS[si];
    if (SLOW_KIND_BY_IDX[si] == SLOW_TIME_FLIES) return id + "[TIME_FLIES:+Clock+Kitchen]";
    if (SLOW_KIND_BY_IDX[si] == SLOW_DOUBLE_TROUBLE) return id + "[DOUBLE:" + zlab(SLOW_ZONE1_BY_IDX[si]) + "+" + zlab(static_cast<uint8_t>(SLOW_ZONE2_BY_IDX[si])) + "]";
    return id + "[SINGLE:" + zlab(SLOW_ZONE1_BY_IDX[si]) + "]";
}
static std::string clab(uint8_t cid) {
    if (!CHORE_IS_ERRAND[cid]) return std::string(CHORE_IDS[cid]) + "[TEAM " + zlab(CHORE_START_ZONE[cid]) + "]";
    return std::string(CHORE_IDS[cid]) + "[ERRAND " + zlab(CHORE_START_ZONE[cid]) + "->" + zlab(static_cast<uint8_t>(CHORE_END_ZONE[cid])) + "]";
}
static std::string tact_cmd(uint8_t a) {
    if (a < 9) return "move " + std::to_string(a);
    if (a >= TA_IC && a < TA_IC + 9) return "ic " + std::to_string(a - TA_IC);
    if (a == TA_IC_OK) return "ic_ok";
    if (a == TA_TIDY) return "tidy";
    if (a == TA_TEAM) return "team";
    if (a >= TA_PU && a < TA_PU + 4) return "pickup " + std::to_string(a - TA_PU);
    if (a == TA_DEL) return "deliver";
    if (a >= TA_SNACK && a < TA_SNACK + 4) return "snack " + std::to_string(a - TA_SNACK);
    if (a == TA_AVIEL) return "aviel";
    if (a == TA_END) return "end";
    if (a >= TA_LURE && a < TA_LURE + 9) return "lure " + std::to_string(a - TA_LURE);
    if (a >= TA_GIVE && a < TA_TAKE) { uint8_t c=a-TA_GIVE; return "give " + std::to_string(c>>2) + " " + std::to_string(c&3); }
    if (a >= TA_TAKE && a < TEAM_ACTS) { uint8_t c=a-TA_TAKE; return "take " + std::to_string(c>>2) + " " + std::to_string(c&3); }
    return "end";
}
static bool parse_tcmd(const std::string& s, uint8_t& out) {
    std::istringstream iss(s); std::string w; if (!(iss >> w)) return false;
    int x = 0, y = 0;
    if (w == "move" && (iss >> x) && x >= 0 && x < 9) { out = uint8_t(x); return true; }
    if (w == "ic" && (iss >> x) && x >= 0 && x < 9) { out = uint8_t(TA_IC + x); return true; }
    if (w == "ic_ok") { out = TA_IC_OK; return true; }
    if (w == "tidy") { out = TA_TIDY; return true; }
    if (w == "team") { out = TA_TEAM; return true; }
    if (w == "pickup" && (iss >> x) && x >= 0 && x < 4) { out = uint8_t(TA_PU + x); return true; }
    if (w == "deliver") { out = TA_DEL; return true; }
    if (w == "snack" && (iss >> x) && x >= 0 && x < 4) { out = uint8_t(TA_SNACK + x); return true; }
    if (w == "aviel") { out = TA_AVIEL; return true; }
    if (w == "end") { out = TA_END; return true; }
    if (w == "lure" && (iss >> x) && x >= 0 && x < 9) { out = uint8_t(TA_LURE + x); return true; }
    if (w == "give" && (iss >> x >> y) && x >= 0 && x < 4 && y >= 0 && y < 4) { out = uint8_t(TA_GIVE + (x << 2) + y); return true; }
    if (w == "take" && (iss >> x >> y) && x >= 0 && x < 4 && y >= 0 && y < 4) { out = uint8_t(TA_TAKE + (x << 2) + y); return true; }
    return false;
}
static bool parse_gcmd(const std::string& s, uint8_t& out) {
    std::istringstream iss(s); std::string w; int c = 0, sl = 0;
    if (!(iss >> w >> c >> sl) || w != "play" || c < 0 || c >= 3 || sl < 0 || sl >= 9) return false;
    out = uint8_t(c * 9 + sl); return true;
}

static void print_grid(uint32_t rm, const uint8_t rz[9], const uint8_t hp[4], uint8_t gh) {
    for (int r = 0; r < 3; ++r) {
        std::cout << "+---------------------------+---------------------------+---------------------------+\n";
        for (int line = 0; line < 2; ++line) {
            for (int c = 0; c < 3; ++c) {
                int sl = r * 3 + c; std::ostringstream cell;
                if (line == 0) cell << "[" << sl << "] " << zlab(rz[sl]) << " | " << rslab(get_room_state(rm, uint8_t(sl)));
                else {
                    std::string hs;
                    for (int h = 0; h < 4; ++h) if (hp[h] == sl) { if (!hs.empty()) hs += ","; hs += (h == gh ? std::string(SEAT_ORDER[h]) + "(G)" : std::string(SEAT_ORDER[h])); }
                    cell << hs;
                }
                std::string str = cell.str(); if (str.size() > 25) str.resize(25);
                std::cout << "| " << std::left << std::setw(25) << str << " ";
            }
            std::cout << "|\n";
        }
    }
    std::cout << "+---------------------------+---------------------------+---------------------------+\n";
}

static void render_team(const TeamObs& o, const TeamCanon& tc, const std::vector<std::string>& log) {
    if (!log.empty()) { std::cout << "--- Opponent / Step Log ---\n"; for (const auto& l : log) std::cout << "  " << l << "\n"; }
    std::cout << "=== BALAGAN GREMLIN [YOU=TEAM SHABBAT] | Round " << int(o.round_num)
              << " | Step " << int(o.step_in_round) << " (Order: " << SEAT_ORDER[o.team_order[0]] << "->" << SEAT_ORDER[o.team_order[1]] << "->" << SEAT_ORDER[o.team_order[2]]
              << "->GREM(" << SEAT_ORDER[o.gremlin_helper] << ")x" << int(o.cfg.grem_plays) << "->Clock | ToolOnTC=" << (o.cfg.tool_on_team_chore ? "YES" : "NO") << ") ===\n";
    print_grid(o.rooms_mask, o.room_zones, o.helper_pos, o.gremlin_helper);
    std::cout << "Blocked: " << int(count_blocked_rooms(o.rooms_mask)) << "/" << int(o.cfg.balagan_limit)
              << " | Clock: " << int(o.clock_rem) << "/" << int(o.cfg.clock_len) << " unflipped | Shields: " << int(o.clock_shields_sz)
              << " | Missions: " << int(o.done_sz) << "/" << int(o.total_chores) << " (Deck:" << int(o.chore_deck_sz) << ")\n";
    std::cout << "Active: " << SEAT_ORDER[o.active_helper] << " (slot " << int(o.helper_pos[o.active_helper]) << ") | AP: " << int(o.actions_rem) << "/2"
              << (o.active_helper == HELPER_MOMMY ? (o.mommy_free_used ? " | MommyFree:USED" : " | MommyFree:READY") : "")
              << " | Phase: " << (o.phase == GPhase::TEAM_IC2 ? "TEAM_IC2" : "TEAM_TURN") << "\nChore Row: ";
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) std::cout << (i ? " | " : "") << clab(o.chore_row.d[i]);
    std::cout << "\nCarried: "; bool anyc = false;
    for (uint8_t h = 0; h < 4; ++h) if (h != o.gremlin_helper && !o.carried[h].empty()) {
        anyc = true; std::cout << SEAT_ORDER[h] << "=[";
        for (uint8_t i = 0; i < o.carried[h].sz; ++i) std::cout << (i ? "," : "") << clab(o.carried[h].d[i]);
        std::cout << "] ";
    }
    if (!anyc) std::cout << "none";
    std::cout << "\nToolbox (" << int(o.ready_tools.sz) << "): ";
    for (uint8_t i = 0; i < o.ready_tools.sz; ++i) std::cout << (i ? ", " : "") << tlab(o.ready_tools.d[i]);
    if (o.ready_tools.empty()) std::cout << "empty";
    std::cout << " | ToolDeck: " << int(o.tool_deck_sz) << " | BoxedAviel: " << int(o.boxed_tools_sz)
              << "\nGremlin: Hand=" << int(o.gremlin_hand_sz) << " | Deck=" << int(o.gremlin_deck_sz)
              << " | BoxedTimeFlies=" << int(o.boxed_slows_sz) << " | Discard(" << int(o.gremlin_discard.sz) << "): ";
    for (uint8_t i = 0; i < o.gremlin_discard.sz; ++i) std::cout << (i ? " " : "") << slab(o.gremlin_discard.d[i]);
    std::cout << "\nLegal Commands (zones 0=K 1=D 2=T 3=U; mates 0=ABBA 1=NAEL 2=MOMMY 3=MEKIMI):\n";
    FastRng dummy(999ULL); GremState det = det_from_team(o, dummy); Vec<uint8_t, 40> acts; get_team_actions(det, tc, acts);
    for (uint8_t i = 0; i < acts.sz; ++i) std::cout << "  " << tact_cmd(acts.d[i]) << "\n";
}

static void render_grem(const GremObs& o, const std::vector<std::string>& log) {
    if (!log.empty()) { std::cout << "--- Team Shabbat Visible Log ---\n"; for (const auto& l : log) std::cout << "  " << l << "\n"; }
    int pn = (o.cfg.rhythm == 0) ? ((o.step_in_round + 1) / 2) : ((o.cfg.rhythm == 1) ? (o.step_in_round == 1 ? 1 : 2) : (o.step_in_round - 2));
    std::cout << "=== BALAGAN GREMLIN [YOU=GREMLIN (" << SEAT_ORDER[o.gremlin_helper] << ")] | Round " << int(o.round_num)
              << " | Gremlin Play " << pn << "/" << int(o.cfg.grem_plays) << " (ToolOnTC=" << (o.cfg.tool_on_team_chore ? "YES" : "NO") << ") ===\n";
    print_grid(o.rooms_mask, o.room_zones, o.helper_pos, o.gremlin_helper);
    std::cout << "Blocked: " << int(count_blocked_rooms(o.rooms_mask)) << "/" << int(o.cfg.balagan_limit)
              << " | Clock: " << int(o.clock_rem) << "/" << int(o.cfg.clock_len) << " unflipped | Shields: " << int(o.clock_shields_sz)
              << " | Team Missions Done: " << int(o.done_sz) << "/" << int(o.total_chores) << "\nChore Row: ";
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) std::cout << (i ? " | " : "") << clab(o.chore_row.d[i]);
    std::cout << "\nTeam Toolbox Counts: IceCoffee=" << int(o.ready_tool_counts[0]) << " SnackSummons=" << int(o.ready_tool_counts[1])
              << " CousinAviel=" << int(o.ready_tool_counts[2]) << " | BoxedAviel=" << int(o.boxed_tools_sz)
              << "\nYour Hand (" << int(o.gremlin_hand.sz) << ") | Deck=" << int(o.gremlin_deck_sz)
              << " | BoxedTimeFlies=" << int(o.boxed_slows_sz) << " | Discard=" << int(o.gremlin_discard.sz) << ":\n";
    for (uint8_t ci = 0; ci < o.gremlin_hand.sz; ++ci) std::cout << "  card " << int(ci) << ": " << slab(o.gremlin_hand.d[ci]) << "\n";
    std::cout << "Legal Commands (play ONE card per command; hand refills immediately after):\n";
    for (uint8_t ci = 0; ci < o.gremlin_hand.sz; ++ci) {
        uint8_t si = static_cast<uint8_t>(o.gremlin_hand.d[ci] - 10);
        uint8_t z1 = SLOW_ZONE1_BY_IDX[si];
        int8_t z2 = (SLOW_KIND_BY_IDX[si] == SLOW_DOUBLE_TROUBLE) ? SLOW_ZONE2_BY_IDX[si] : -1;
        int8_t first_sl = -1;
        int non_blk = 0;
        for (uint8_t sl = 0; sl < 9; ++sl) {
            uint8_t rz = o.room_zones[sl];
            if (rz != z1 && int8_t(rz) != z2) continue;
            if (first_sl < 0) first_sl = int8_t(sl);
            if (get_room_state(o.rooms_mask, sl) != ROOM_BLOCKED) {
                std::cout << "  play " << int(ci) << " " << int(sl) << "  (" << zlab(rz) << " " << rslab(get_room_state(o.rooms_mask, sl)) << ")\n";
                ++non_blk;
            }
        }
        if (non_blk == 0 && first_sl >= 0) {
            uint8_t sl = static_cast<uint8_t>(first_sl);
            std::cout << "  play " << int(ci) << " " << int(sl) << "  (" << zlab(o.room_zones[sl]) << " BLOCKED no-op)\n";
        }
    }
}

static void write_result_json(const std::string& path, const PlaySession& ps) {
    bool tw = (ps.s.phase == GPhase::TEAM_WIN);
    std::ofstream ofs(path);
    ofs << "{\n  \"seed\": " << ps.s.seed << ",\n  \"side\": \"" << (ps.side == 2 ? "pvp" : (ps.side == 0 ? "team" : "gremlin"))
        << "\",\n  \"gremlin_helper\": \"" << SEAT_ORDER[ps.s.gremlin_helper]
        << "\",\n  \"total_chores\": " << int(ps.s.total_chores)
        << ",\n  \"clock_len\": " << int(ps.s.cfg.clock_len)
        << ",\n  \"grem_plays\": " << int(ps.s.cfg.grem_plays)
        << ",\n  \"tool_on_team_chore\": " << (ps.s.cfg.tool_on_team_chore ? "true" : "false")
        << ",\n  \"winner\": \"" << (tw ? "TEAM_WIN" : "GREMLIN_WIN")
        << "\",\n  \"team_won\": " << (tw ? "true" : "false")
        << ",\n  \"loss\": \"" << gloss_name(ps.s.loss)
        << "\",\n  \"rounds\": " << int(ps.s.round_num)
        << ",\n  \"missions_done\": " << int(ps.s.done_chores.sz)
        << ",\n  \"blocked_end\": " << int(count_blocked_rooms(ps.s.rooms_mask)) << "\n}\n";
}

// ---------------------------------------------------------------------------
// Mandatory Test Suite (Conservation, Zero-Cheating Invariance, Gradchecks!)
// ---------------------------------------------------------------------------
static void run_tests() {
    FastRng rng(20261221ULL);
    const std::array<GremConfig, 5> cfgs = {{
        {2, 4, 6, 2, true, false, true, 2},   // end2 standard
        {2, 4, 5, 2, true, false, true, 2},   // end2 5 clocks
        {2, 4, 6, 2, true, false, false, 2},  // end2 no tool refill
        {3, 4, 6, 2, true, false, true, 3},   // end3 3 gremlin plays
        {1, 5, 6, 3, true, false, true, 2},   // inter2 5 balagan 3 tools
    }};
    GremAZModel model; model.init(1337ULL);
    GremISMCTS mcts;
    int ti = 0, gi_chk = 0;
    for (size_t ci = 0; ci < cfgs.size(); ++ci) {
        int tc_cap = int((ci + 1) * 20), gc_cap = int((ci + 1) * 20);
        for (int g = 0; g < 80; ++g) {
            GremState s = create_initial(10, uint32_t(12000 + ci * 500 + g), int8_t(g % 4), cfgs[ci]);
            TeamCanon tc; std::string err;
            for (int st = 0; st < 200 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
                if (!verify_72(s, &err)) { std::cerr << "FAIL 72 (" << cfg_label(cfgs[ci]) << "): " << err << "\n"; std::exit(1); }
                if (s.phase == GPhase::TEAM_TURN && ti < tc_cap && s.round_num >= 2) {
                    TeamObs o = to_team_obs(s);
                    GremState p = s;
                    rng.shuffle(p.gremlin_hand.d, p.gremlin_hand.sz);
                    rng.shuffle(p.gremlin_deck.d, p.gremlin_deck.sz);
                    rng.shuffle(p.chore_deck.d, p.chore_deck.sz);
                    rng.shuffle(p.tool_deck.d, p.tool_deck.sz);
                    p.seed ^= 0x13579BDFu;
                    TeamObs po = to_team_obs(p);
                    if (!(po == o)) { std::cerr << "FAIL TeamObs leak!\n"; std::exit(1); }
                    SearchCfg sc{}; sc.simulations = 20;
                    FastRng r1(444ULL + ti), r2(444ULL + ti);
                    if (mcts.search_team(o, tc, &model, sc, r1).action != mcts.search_team(po, tc, &model, sc, r2).action) {
                        std::cerr << "FAIL Team GremISMCTS invariance!\n"; std::exit(1);
                    }
                    ++ti;
                }
                if (s.phase == GPhase::GREMLIN_TURN && gi_chk < gc_cap && s.round_num >= 2) {
                    GremObs o = to_grem_obs(s);
                    GremState p = s;
                    rng.shuffle(p.gremlin_deck.d, p.gremlin_deck.sz);
                    rng.shuffle(p.chore_deck.d, p.chore_deck.sz);
                    rng.shuffle(p.tool_deck.d, p.tool_deck.sz);
                    p.seed ^= 0x2468ACE0u;
                    GremObs po = to_grem_obs(p);
                    if (!(po == o)) { std::cerr << "FAIL GremObs leak!\n"; std::exit(1); }
                    SearchCfg sc{}; sc.simulations = 20;
                    FastRng r1(555ULL + gi_chk), r2(555ULL + gi_chk);
                    if (mcts.search_grem(o, &model, sc, r1).action != mcts.search_grem(po, &model, sc, r2).action) {
                        std::cerr << "FAIL Gremlin GremISMCTS invariance!\n"; std::exit(1);
                    }
                    ++gi_chk;
                }
                if (s.phase == GPhase::GREMLIN_TURN) apply_grem_action(s, grem_heuristic(s));
                else apply_team_action(s, tc, team_heuristic(s, tc));
            }
        }
    }
    std::cout << "[PASS] 400/400 72-card conservation (5 configs) + " << ti << "/100 Team + " << gi_chk << "/100 Gremlin multi-ply IS-MCTS zero-cheating checks\n";

    // Finite-difference gradient checks on both GAZ2 Grid-ResNet networks!
    GremState s = create_initial(10, 7777, 0, GremConfig{});
    TeamCanon tc; apply_team_action(s, tc, TA_END); apply_team_action(s, tc, TA_END);
    TeamObs to = to_team_obs(s); ObsFeat tf; fill_team_feat(to, tf);
    Vec<uint8_t, 40> ta; Mask73 tm; get_team_actions(s, tc, ta, &tm);
    float tpi[TEAM_ACTS]{}; for (uint8_t i = 0; i < ta.sz; ++i) tpi[ta.d[i]] = 1.0f / ta.sz;
    apply_team_action(s, tc, TA_END);
    GremObs go = to_grem_obs(s); ObsFeat gf; fill_grem_feat(go, gf);
    Vec<uint8_t, 27> ga; get_grem_actions(s, ga);
    float gpi[27]{}; for (uint8_t i = 0; i < ga.sz; ++i) gpi[i] = 1.0f / ga.sz;
    GazAux aux{0.3f, 0.2f, 0.4f};

    constexpr float EPS = 1e-3f;
    auto check_grad = [&](const char* name, std::vector<float>& params, auto fn) {
        std::vector<float> grad(params.size(), 0.0f);
        fn(grad.data());
        double max_err = 0.0;
        FastRng gr(9191ULL);
        std::vector<float> d1(params.size(), 0.0f);
        for (int k = 0; k < 64; ++k) {
            size_t idx = gr.next_below(static_cast<uint32_t>(params.size()));
            float orig = params[idx];
            std::fill(d1.begin(), d1.end(), 0.0f);
            params[idx] = orig + EPS; float lp = fn(d1.data());
            std::fill(d1.begin(), d1.end(), 0.0f);
            params[idx] = orig - EPS; float lm = fn(d1.data());
            params[idx] = orig;
            double fd = (double(lp) - double(lm)) / (2.0 * EPS);
            double err = std::abs(fd - double(grad[idx])) / std::max(1.0, std::abs(fd) + std::abs(double(grad[idx])));
            if (err > max_err) max_err = err;
        }
        if (max_err > 2e-3) { std::cerr << "FAIL gradcheck " << name << ": max_err=" << max_err << "\n"; std::exit(1); }
        std::cout << "[PASS] gradcheck " << name << " (params=" << params.size() << ", max_err=" << max_err << ")\n";
    };
    check_grad("Gaz2TeamNet", model.team.params, [&](float* g) { return model.team.forward_backward(tf, 0.8f, aux, true, tm, tpi, g); });
    check_grad("Gaz2GremNet", model.grem.params, [&](float* g) { return model.grem.forward_backward(gf, 0.2f, aux, true, go.gremlin_hand, ga, gpi, g); });

    // Save/load + export Int8 JSON roundtrip
    if (!model.save("/tmp/gaz2_rt.bin")) { std::cerr << "FAIL save\n"; std::exit(1); }
    GremAZModel m2;
    if (!m2.load("/tmp/gaz2_rt.bin") || !m2.export_int8_json("/tmp/gaz2_rt.json")) { std::cerr << "FAIL load/export\n"; std::exit(1); }
    if (std::abs(model.team.eval_value(tf) - m2.team.eval_value(tf)) > 1e-6f) { std::cerr << "FAIL roundtrip mismatch\n"; std::exit(1); }
    std::remove("/tmp/gaz2_rt.bin"); std::remove("/tmp/gaz2_rt.json");

    // Speed check
    auto ts0 = std::chrono::steady_clock::now();
    SearchCfg sc{}; sc.simulations = 200;
    mcts.search_team(to, tc, &model, sc, rng);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ts0).count();
    std::cout << "[PASS] GAZ2 save/load/export-int8 verified; 200-sim multi-ply IS-MCTS speed: " << std::fixed << std::setprecision(2) << ms << " ms/step (1 core)\n";
}

static void parse_cfg_flags(int argc, char** argv, GremConfig& cfg) {
    for (int i = 2; i + 1 < argc; ++i) {
        std::string a = argv[i];
        if (a == "--rhythm") { cfg.rhythm = parse_rhythm(argv[++i]); if (cfg.rhythm == 3) cfg.grem_plays = 3; }
        else if (a == "--balagan") cfg.balagan_limit = static_cast<uint8_t>(std::stoi(argv[++i]));
        else if (a == "--clocks") cfg.clock_len = static_cast<uint8_t>(std::stoi(argv[++i]));
        else if (a == "--start-tools") cfg.start_tools = static_cast<uint8_t>(std::stoi(argv[++i]));
        else if (a == "--box-aviel") cfg.box_aviel = (std::stoi(argv[++i]) != 0);
        else if (a == "--allow-lure") cfg.allow_lure = (std::stoi(argv[++i]) != 0);
        else if (a == "--tool-on-tc") cfg.tool_on_team_chore = (std::stoi(argv[++i]) != 0);
        else if (a == "--grem-plays") cfg.grem_plays = static_cast<uint8_t>(std::stoi(argv[++i]));
    }
}

static void verify_ts_parity(const std::string& path) {
    std::ifstream ifs(path);
    if (!ifs) { std::cerr << "FAIL: cannot open " << path << "\n"; std::exit(1); }
    std::ostringstream oss; oss << ifs.rdbuf();
    shabbat::JsonValue root = shabbat::parse_json(oss.str());

    auto req = [](bool cond, const std::string& msg) {
        if (!cond) { std::cerr << "FAIL GREMLIN PARITY: " << msg << "\n"; std::exit(1); }
    };
    auto check_state = [&](const GremState& s, const shabbat::JsonValue& exp, const std::string& lab) {
        std::string err;
        req(verify_72(s, &err), lab + " 72-card: " + err);
        req(std::string(shabbat::SEAT_ORDER[s.gremlin_helper]) == exp.at("gremlinHelperId").as_string(), lab + " gremlinHelperId");
        req(int(s.round_num) == exp.at("round").as_int(), lab + " round");
        req(int(s.step_in_round) == exp.at("stepInRound").as_int(), lab + " stepInRound");
        req(int(s.total_turns) == exp.at("totalTurns").as_int(), lab + " totalTurns");
        const std::string eph = exp.at("phase").as_string();
        std::string cph = (s.phase == GPhase::TEAM_WIN) ? "TEAM_WIN"
                        : (s.phase == GPhase::GREMLIN_WIN) ? "GREMLIN_WIN"
                        : (s.phase == GPhase::GREMLIN_TURN) ? "GREMLIN_TURN"
                        : (s.phase == GPhase::TEAM_IC2) ? "TEAM_SUBSTEP" : "TEAM_TURN";
        req(cph == eph, lab + " phase got=" + cph + " exp=" + eph);
        const std::string eloss = exp.at("lossKind").is_null() ? "NONE" : exp.at("lossKind").as_string();
        req(std::string(gloss_name(s.loss)) == eloss, lab + " lossKind");
        const auto& rms = exp.at("rooms").as_array();
        req(rms.size() == 9, lab + " rooms.size");
        for (int i = 0; i < 9; ++i) {
            req(rms[i].at("cardId").as_string() == shabbat::ROOM_IDS[s.room_ids[i]], lab + " room id " + std::to_string(i));
            req(rms[i].at("state").as_string() == shabbat::ROOM_STATE_NAMES[shabbat::get_room_state(s.rooms_mask, uint8_t(i))], lab + " room state " + std::to_string(i));
        }
        const auto& hs = exp.at("helperPos").as_array();
        for (int h = 0; h < 4; ++h) req(hs[h].as_int() == int(s.helper_pos[h]), lab + " helperPos " + std::to_string(h));
        auto chk_ids = [&](const char* k, const auto& vec, const auto& tbl, int off) {
            const auto& arr = exp.at(k).as_array();
            req(arr.size() == vec.sz, lab + " " + k + " size got=" + std::to_string(vec.sz) + " exp=" + std::to_string(arr.size()));
            for (size_t i = 0; i < arr.size(); ++i) {
                req(arr[i].as_string() == tbl[vec.d[i] - off], lab + " " + k + "[" + std::to_string(i) + "]");
            }
        };
        chk_ids("choreRow", s.chore_row, shabbat::CHORE_IDS, 0);
        chk_ids("choreDeck", s.chore_deck, shabbat::CHORE_IDS, 0);
        chk_ids("doneChores", s.done_chores, shabbat::CHORE_IDS, 0);
        chk_ids("readyTools", s.ready_tools, shabbat::TOOL_IDS, 0);
        chk_ids("toolDeck", s.tool_deck, shabbat::TOOL_IDS, 0);
        chk_ids("toolDiscard", s.tool_discard, shabbat::TOOL_IDS, 0);
        chk_ids("clockShields", s.clock_shields, shabbat::TOOL_IDS, 0);
        chk_ids("boxedTools", s.boxed_tools, shabbat::TOOL_IDS, 0);
        chk_ids("gremlinHand", s.gremlin_hand, shabbat::SLOW_IDS, 10);
        chk_ids("gremlinDeck", s.gremlin_deck, shabbat::SLOW_IDS, 10);
        chk_ids("gremlinDiscard", s.gremlin_discard, shabbat::SLOW_IDS, 10);
        chk_ids("boxedSlowDowns", s.boxed_slows, shabbat::SLOW_IDS, 0);
        req(int(s.clock_flipped) == exp.at("clockFlipped").as_int(), lab + " clockFlipped");
    };

    GremConfig shipped{}; // end3, 5-Blocked, 6 clocks, 2 tools, box_aviel=true, tool_on_tc=true, 3 plays
    int setups_ok = 0;
    for (const auto& entry : root.at("setups").as_array()) {
        uint32_t seed = static_cast<uint32_t>(entry.at("seed").as_int());
        uint8_t tm = static_cast<uint8_t>(entry.at("totalMissions").as_int());
        int8_t fg = entry.at("forcedGremlin").is_null() ? -1 : static_cast<int8_t>(entry.at("forcedGremlin").as_int());
        GremState s = create_initial(tm, seed, fg, shipped);
        check_state(s, entry.at("state"), "setup s" + std::to_string(seed));
        ++setups_ok;
    }

    int steps_ok = 0;
    for (const auto& tr : root.at("traces").as_array()) {
        const std::string tname = tr.at("name").as_string();
        uint32_t seed = static_cast<uint32_t>(tr.at("seed").as_int());
        uint8_t tm = static_cast<uint8_t>(tr.at("totalMissions").as_int());
        int8_t fg = tr.at("forcedGremlin").is_null() ? -1 : static_cast<int8_t>(tr.at("forcedGremlin").as_int());
        GremState s = create_initial(tm, seed, fg, shipped);
        TeamCanon tc{};
        check_state(s, tr.at("initial"), tname + " init");
        for (const auto& st : tr.at("steps").as_array()) {
            std::string lab = tname + " step=" + std::to_string(st.at("step").as_int());
            const std::string side = st.at("side").as_string();
            if (side == "GREMLIN") {
                // Verify exact legal action codes match TS getGremlinLegalPlays!
                Vec<uint8_t, 27> legal;
                get_grem_actions(s, legal);
                const auto& exp_la = st.at("legalCodes").as_array();
                req(legal.sz == exp_la.size(), lab + " legalCodes size got=" + std::to_string(legal.sz) + " exp=" + std::to_string(exp_la.size()));
                for (size_t i = 0; i < exp_la.size(); ++i) {
                    req(int(legal.d[i]) == exp_la[i].as_int(), lab + " legalCodes[" + std::to_string(i) + "]");
                }
                uint8_t code = static_cast<uint8_t>(st.at("code").as_int());
                req(apply_grem_action(s, code), lab + " apply_grem_action failed");
            } else {
                uint8_t code = static_cast<uint8_t>(st.at("code").as_int());
                req(apply_team_action(s, tc, code), lab + " apply_team_action failed code=" + std::to_string(code));
            }
            check_state(s, st.at("post"), lab);
            ++steps_ok;
        }
    }
    std::cout << "[PASS] Gremlin TS<->C++ bit-for-bit parity verified: " << setups_ok << " setups, " << steps_ok << " trace steps!\n";
}

}  // namespace shabbat::gaz

int main(int argc, char** argv) {
    using namespace shabbat::gaz;
    if (argc >= 2 && std::string(argv[1]) == "--test") { run_tests(); return 0; }
    if (argc >= 3 && std::string(argv[1]) == "--verify-ts-parity") { verify_ts_parity(argv[2]); return 0; }
    if (argc >= 2 && (std::string(argv[1]) == "--export-int8" || std::string(argv[1]) == "--export-json")) {
        std::string mp, out;
        for (int i = 2; i + 1 < argc; ++i) {
            std::string a = argv[i];
            if (a == "--model") mp = argv[++i];
            else if (a == "--out") out = argv[++i];
        }
        GremAZModel m;
        if (!m.load(mp) || !m.export_int8_json(out)) { std::cerr << "Export failed\n"; return 1; }
        std::cout << "Exported GAZ2_INT8 to " << out << "\n"; return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--ref-vec") {
        std::string mp, out;
        for (int i = 2; i + 1 < argc; ++i) {
            std::string a = argv[i];
            if (a == "--model") mp = argv[++i];
            else if (a == "--out") out = argv[++i];
        }
        GremAZModel m;
        if (!m.load(mp)) { std::cerr << "Load failed\n"; return 1; }
        sim_quant_inplace(m.team.params, Gaz2TeamNet::mats());
        sim_quant_inplace(m.grem.params, Gaz2GremNet::mats());

        GremState s = create_initial(10, 202u, 0, GremConfig{});
        TeamObs to = to_team_obs(s); ObsFeat tf; fill_team_feat(to, tf);
        float tv = 0.0f, tp[73]{};
        m.team.eval_logits(tf, tv, tp);

        TeamCanon tc; apply_team_action(s, tc, TA_END); apply_team_action(s, tc, TA_END); apply_team_action(s, tc, TA_END);
        GremObs go = to_grem_obs(s); ObsFeat gf; fill_grem_feat(go, gf);
        Vec<uint8_t, 27> ga; get_grem_actions(s, ga);
        float gv = 0.0f, gp[27]{};
        m.grem.eval_logits(gf, go.gremlin_hand, ga, gv, gp);

        std::ofstream ofs(out);
        ofs << std::setprecision(7);
        auto wr_f = [&](const char* k, const float* v, int n, bool comma) {
            ofs << "  \"" << k << "\": [";
            for (int i = 0; i < n; ++i) ofs << (i ? "," : "") << v[i];
            ofs << "]" << (comma ? "," : "") << "\n";
        };
        ofs << "{\n";
        wr_f("team_slot", &tf.slot[0][0], 9 * GAZ2_SLOT_DIM, true);
        wr_f("team_glob", tf.glob, GAZ2_GLOB_DIM, true);
        ofs << "  \"team_zones\": ["; for (int i = 0; i < 9; ++i) ofs << (i ? "," : "") << int(tf.room_zones[i]); ofs << "],\n";
        ofs << "  \"team_active_slot\": " << int(tf.active_slot) << ",\n";
        ofs << "  \"team_v\": " << tv << ",\n";
        wr_f("team_p_logits", tp, 73, true);
        wr_f("grem_slot", &gf.slot[0][0], 9 * GAZ2_SLOT_DIM, true);
        wr_f("grem_glob", gf.glob, GAZ2_GLOB_DIM, true);
        ofs << "  \"grem_zones\": ["; for (int i = 0; i < 9; ++i) ofs << (i ? "," : "") << int(gf.room_zones[i]); ofs << "],\n";
        ofs << "  \"grem_active_slot\": " << int(gf.active_slot) << ",\n";
        ofs << "  \"grem_hand_ids\": ["; for (uint8_t i = 0; i < go.gremlin_hand.sz; ++i) ofs << (i ? "," : "") << "\"" << shabbat::SLOW_IDS[go.gremlin_hand.d[i] - 10] << "\""; ofs << "],\n";
        ofs << "  \"grem_v\": " << gv << ",\n";
        ofs << "  \"grem_p_acts\": ["; for (uint8_t i = 0; i < ga.sz; ++i) ofs << (i ? "," : "") << int(ga.d[i]); ofs << "],\n";
        wr_f("grem_p_logits", gp, ga.sz, false);
        ofs << "}\n";
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--bench-vs-gaz1") {
        GremConfig cfg{}; parse_cfg_flags(argc, argv, cfg);
        std::string m2p, g1p, out;
        int tc = 10, sims = 200, count = 200, threads = 4, use_int8 = 0; uint32_t s0 = 2001;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--model" && i + 1 < argc) m2p = argv[++i];
            else if (a == "--gaz1-json" && i + 1 < argc) g1p = argv[++i];
            else if (a == "--missions" && i + 1 < argc) tc = std::stoi(argv[++i]);
            else if (a == "--sims" && i + 1 < argc) sims = std::stoi(argv[++i]);
            else if (a == "--seeds" && i + 2 < argc) { s0 = static_cast<uint32_t>(std::stoul(argv[++i])); count = std::stoi(argv[++i]); }
            else if (a == "--threads" && i + 1 < argc) threads = std::stoi(argv[++i]);
            else if (a == "--int8" && i + 1 < argc) use_int8 = std::stoi(argv[++i]);
            else if (a == "--out" && i + 1 < argc) out = argv[++i];
        }
        GremAZModel m2; Gaz1Model g1;
        if (!m2.load(m2p)) { std::cerr << "Failed load GAZ2: " << m2p << "\n"; return 1; }
        if (!g1.load_json(g1p)) { std::cerr << "Failed load GAZ1: " << g1p << "\n"; return 1; }
        if (use_int8 != 0) {
            sim_quant_inplace(m2.team.params, Gaz2TeamNet::mats());
            sim_quant_inplace(m2.grem.params, Gaz2GremNet::mats());
        }
        bench_vs_gaz1(uint8_t(tc), m2, g1, sims, s0, count, threads, cfg, out);
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--train") {
        GremConfig cfg{}; parse_cfg_flags(argc, argv, cfg);
        std::string out = "gaz.bin";
        int gens = 8, gpg = 600, g0 = 1000, threads = 4, fsims = 48, usims = 160;
        int min_m = 6, max_m = 9, min_c = cfg.clock_len, max_c = cfg.clock_len;
        uint64_t seed = 2026ULL;
        for (int i = 2; i + 1 < argc; ++i) {
            std::string a = argv[i];
            if (a == "--out") out = argv[++i];
            else if (a == "--gens") gens = std::stoi(argv[++i]);
            else if (a == "--games") gpg = std::stoi(argv[++i]);
            else if (a == "--gen0-games") g0 = std::stoi(argv[++i]);
            else if (a == "--threads") threads = std::stoi(argv[++i]);
            else if (a == "--min-m") min_m = std::stoi(argv[++i]);
            else if (a == "--max-m") max_m = std::stoi(argv[++i]);
            else if (a == "--min-c") min_c = std::stoi(argv[++i]);
            else if (a == "--max-c") max_c = std::stoi(argv[++i]);
            else if (a == "--fast-sims") fsims = std::stoi(argv[++i]);
            else if (a == "--full-sims") usims = std::stoi(argv[++i]);
            else if (a == "--seed") seed = std::stoull(argv[++i]);
        }
        train(out, gens, gpg, g0, threads, cfg, uint8_t(min_m), uint8_t(max_m), uint8_t(min_c), uint8_t(max_c), fsims, usims, seed);
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--eval") {
        GremConfig cfg{}; parse_cfg_flags(argc, argv, cfg);
        std::string mp, mtp, mgp, out, tpol = "az", gpol = "az";
        int tc = 6, tsims = 300, gsims = 300, count = 200, threads = 4; uint32_t s0 = 1001;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--missions" && i + 1 < argc) tc = std::stoi(argv[++i]);
            else if (a == "--model" && i + 1 < argc) mp = argv[++i];
            else if (a == "--model-team" && i + 1 < argc) mtp = argv[++i];
            else if (a == "--model-grem" && i + 1 < argc) mgp = argv[++i];
            else if (a == "--team-sims" && i + 1 < argc) tsims = std::stoi(argv[++i]);
            else if (a == "--grem-sims" && i + 1 < argc) gsims = std::stoi(argv[++i]);
            else if (a == "--team-policy" && i + 1 < argc) tpol = argv[++i];
            else if (a == "--grem-policy" && i + 1 < argc) gpol = argv[++i];
            else if (a == "--seeds" && i + 2 < argc) { s0 = static_cast<uint32_t>(std::stoul(argv[++i])); count = std::stoi(argv[++i]); }
            else if (a == "--out" && i + 1 < argc) out = argv[++i];
            else if (a == "--threads" && i + 1 < argc) threads = std::stoi(argv[++i]);
        }
        GremAZModel mt, mg; const GremAZModel* pt = nullptr; const GremAZModel* pg = nullptr;
        if (!mp.empty()) { if (!mt.load(mp)) { std::cerr << "Failed load: " << mp << "\n"; return 1; } pt = &mt; pg = &mt; }
        if (!mtp.empty()) { if (!mt.load(mtp)) { std::cerr << "Failed load team: " << mtp << "\n"; return 1; } pt = &mt; }
        if (!mgp.empty()) { if (!mg.load(mgp)) { std::cerr << "Failed load grem: " << mgp << "\n"; return 1; } pg = &mg; }
        eval(uint8_t(tc), pt, pg, tsims, gsims, s0, count, threads, out, cfg, tpol, gpol);
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--pvp-new") {
        GremConfig cfg{}; parse_cfg_flags(argc, argv, cfg);
        std::string sess; int tc = 6, fg = -1; uint32_t seed = 3501;
        for (int i = 2; i + 1 < argc; ++i) {
            std::string a = argv[i];
            if (a == "--missions") tc = std::stoi(argv[++i]);
            else if (a == "--seed") seed = static_cast<uint32_t>(std::stoul(argv[++i]));
            else if (a == "--forced-gremlin") fg = std::stoi(argv[++i]);
            else if (a == "--session") sess = argv[++i];
        }
        if (sess.empty()) { std::cerr << "ERROR: --session required\n"; return 1; }
        PlaySession ps{}; ps.side = 2; ps.s = create_initial(uint8_t(tc), seed, int8_t(fg), cfg);
        if (!save_sess(sess, ps)) return 1;
        std::cout << "PVP_READY PHASE=TEAM_TURN ROUND=1 STEP=0 GREMLIN=" << shabbat::SEAT_ORDER[ps.s.gremlin_helper]
                  << " DONE=0/" << int(ps.s.total_chores) << " BLOCKED=" << int(shabbat::count_blocked_rooms(ps.s.rooms_mask))
                  << "/" << int(ps.s.cfg.balagan_limit) << " CLOCK=" << int(ps.s.clock_rem()) << "/" << int(ps.s.cfg.clock_len) << "\n";
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--pvp-status") {
        std::string sess, rout;
        for (int i = 2; i + 1 < argc; ++i) {
            std::string a = argv[i];
            if (a == "--session") sess = argv[++i];
            else if (a == "--result-out") rout = argv[++i];
        }
        PlaySession ps{}; if (!load_sess(sess, ps)) return 1;
        const char* pstr = ps.s.phase==GPhase::TEAM_WIN?"TEAM_WIN":(ps.s.phase==GPhase::GREMLIN_WIN?"GREMLIN_WIN":(ps.s.phase==GPhase::GREMLIN_TURN?"GREMLIN_TURN":"TEAM_TURN"));
        if ((ps.s.phase==GPhase::TEAM_WIN || ps.s.phase==GPhase::GREMLIN_WIN) && !rout.empty()) write_result_json(rout, ps);
        std::cout << "PHASE=" << pstr << " ROUND=" << int(ps.s.round_num) << " STEP=" << int(ps.s.step_in_round)
                  << " ACTIVE=" << shabbat::SEAT_ORDER[ps.s.active_helper] << " GREMLIN=" << shabbat::SEAT_ORDER[ps.s.gremlin_helper]
                  << " DONE=" << int(ps.s.done_chores.sz) << "/" << int(ps.s.total_chores)
                  << " BLOCKED=" << int(shabbat::count_blocked_rooms(ps.s.rooms_mask)) << "/" << int(ps.s.cfg.balagan_limit)
                  << " CLOCK=" << int(ps.s.clock_rem()) << "/" << int(ps.s.cfg.clock_len) << " LOSS=" << gloss_name(ps.s.loss) << "\n";
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--pvp-view") {
        std::string sess, side_s = "team", rout;
        for (int i = 2; i + 1 < argc; ++i) {
            std::string a = argv[i];
            if (a == "--session") sess = argv[++i];
            else if (a == "--side") side_s = argv[++i];
            else if (a == "--result-out") rout = argv[++i];
        }
        PlaySession ps{}; if (!load_sess(sess, ps)) return 1;
        if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) {
            if (!rout.empty()) write_result_json(rout, ps);
            std::cout << "=== GAME OVER === Winner: " << (ps.s.phase==GPhase::TEAM_WIN?"TEAM_WIN":"GREMLIN_WIN")
                      << " | Loss: " << gloss_name(ps.s.loss) << " | Round: " << int(ps.s.round_num)
                      << " | Done: " << int(ps.s.done_chores.sz) << "/" << int(ps.s.total_chores)
                      << " | Blocked: " << int(shabbat::count_blocked_rooms(ps.s.rooms_mask)) << "/" << int(ps.s.cfg.balagan_limit) << "\n";
            return 0;
        }
        if (side_s == "team") { if (ps.s.phase == GPhase::GREMLIN_TURN) { std::cout << "WAIT_FOR_GREMLIN\n"; return 0; } render_team(to_team_obs(ps.s), ps.canon, ps.last_grem_log); }
        else { if (ps.s.phase != GPhase::GREMLIN_TURN) { std::cout << "WAIT_FOR_TEAM\n"; return 0; } render_grem(to_grem_obs(ps.s), ps.last_team_log); }
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--pvp-act") {
        std::string sess, side_s = "team", seq, rout;
        for (int i = 2; i + 1 < argc; ++i) {
            std::string a = argv[i];
            if (a == "--session") sess = argv[++i];
            else if (a == "--side") side_s = argv[++i];
            else if (a == "--seq") seq = argv[++i];
            else if (a == "--result-out") rout = argv[++i];
        }
        PlaySession ps{}; if (!load_sess(sess, ps)) return 1;
        if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) {
            if (!rout.empty()) write_result_json(rout, ps);
            std::cout << "=== GAME OVER ===\n"; return 0;
        }
        bool is_team = (side_s == "team");
        if (is_team && ps.s.phase == GPhase::GREMLIN_TURN) { std::cerr << "ERROR: Not Team turn\n"; return 1; }
        if (!is_team && ps.s.phase != GPhase::GREMLIN_TURN) { std::cerr << "ERROR: Not Gremlin turn\n"; return 1; }
        std::istringstream parts(seq); std::string tok; std::vector<std::string> slog;
        while (std::getline(parts, tok, ';')) {
            size_t b = tok.find_first_not_of(" \t\r\n"); if (b == std::string::npos) continue;
            tok = tok.substr(b, tok.find_last_not_of(" \t\r\n") - b + 1);
            if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) break;
            if (is_team) {
                if (ps.s.phase == GPhase::GREMLIN_TURN) break;
                uint8_t act_h = ps.s.active_helper, act = 0;
                if (!parse_tcmd(tok, act)) { std::cerr << "ERROR: Bad cmd: " << tok << "\n"; return 1; }
                Vec<uint8_t, 40> legal; get_team_actions(ps.s, ps.canon, legal);
                if (!legal.contains(act) || !apply_team_action(ps.s, ps.canon, act)) { std::cerr << "ERROR: Illegal: " << tok << "\n"; return 1; }
                ps.last_team_log.push_back("TEAM " + std::string(shabbat::SEAT_ORDER[act_h]) + ": " + tok + " (done=" + std::to_string(ps.s.done_chores.sz) + "/" + std::to_string(ps.s.total_chores) + ")");
                slog.push_back("YOU: " + tok);
            } else {
                if (ps.s.phase != GPhase::GREMLIN_TURN) break;
                uint8_t ga = 0;
                if (!parse_gcmd(tok, ga)) { std::cerr << "ERROR: Bad cmd: " << tok << "\n"; return 1; }
                Vec<uint8_t, 27> legal; get_grem_actions(ps.s, legal);
                if (!legal.contains(ga)) { std::cerr << "ERROR: Illegal: " << tok << "\n"; return 1; }
                uint8_t ci = ga / 9, sl = ga % 9;
                std::string card = (ci < ps.s.gremlin_hand.sz) ? slab(ps.s.gremlin_hand.d[ci]) : "?";
                if (!apply_grem_action(ps.s, ga)) return 1;
                ps.last_grem_log.push_back("GREMLIN(" + std::string(shabbat::SEAT_ORDER[ps.s.gremlin_helper]) + ") played " + card + " on slot " + std::to_string(sl) + " (" + zlab(ps.s.room_zones[sl]) + " -> " + rslab(shabbat::get_room_state(ps.s.rooms_mask, sl)) + ")");
                slog.push_back("YOU(GREMLIN): " + tok + " [" + card + "]");
            }
        }
        if (is_team && ps.s.phase == GPhase::GREMLIN_TURN) ps.last_grem_log.clear();
        if (!is_team && ps.s.phase == GPhase::TEAM_TURN) ps.last_team_log.clear();
        if (!save_sess(sess, ps)) return 1;
        if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) {
            if (!rout.empty()) write_result_json(rout, ps);
            std::cout << "=== GAME OVER === Winner: " << (ps.s.phase==GPhase::TEAM_WIN?"TEAM_WIN":"GREMLIN_WIN")
                      << " | Loss: " << gloss_name(ps.s.loss) << " | Round: " << int(ps.s.round_num)
                      << " | Done: " << int(ps.s.done_chores.sz) << "/" << int(ps.s.total_chores)
                      << " | Blocked: " << int(shabbat::count_blocked_rooms(ps.s.rooms_mask)) << "/" << int(ps.s.cfg.balagan_limit) << "\n";
        } else if (is_team) {
            if (ps.s.phase == GPhase::GREMLIN_TURN) std::cout << "HANDOFF_TO=GREMLIN | Round " << int(ps.s.round_num) << " | Done=" << int(ps.s.done_chores.sz) << "/" << int(ps.s.total_chores) << " | Blocked=" << int(shabbat::count_blocked_rooms(ps.s.rooms_mask)) << "/" << int(ps.s.cfg.balagan_limit) << "\n";
            else render_team(to_team_obs(ps.s), ps.canon, slog);
        } else {
            if (ps.s.phase != GPhase::GREMLIN_TURN) std::cout << "HANDOFF_TO=TEAM | NextRound=" << int(ps.s.round_num) << " | Clock=" << int(ps.s.clock_rem()) << "/" << int(ps.s.cfg.clock_len) << " | Blocked=" << int(shabbat::count_blocked_rooms(ps.s.rooms_mask)) << "/" << int(ps.s.cfg.balagan_limit) << "\n";
            else render_grem(to_grem_obs(ps.s), slog);
        }
        return 0;
    }
    std::cerr << "Usage: shabbat_gremlin_az --test | --train | --eval | --export-json | --pvp-new/status/view/act\n";
    return 1;
}
