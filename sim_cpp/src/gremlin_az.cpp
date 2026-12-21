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
    uint8_t rhythm = 2;             // 0=raw, 1=inter2, 2=end2, 3=end3
    uint8_t balagan_limit = 4;      // 4 or 5 Blocked rooms
    uint8_t clock_len = 6;          // 5, 6, or 7 Clocks
    uint8_t start_tools = 2;        // 1, 2, or 3 face-up Tools
    bool box_aviel = true;          // exact printed one-time Cousin Aviel
    bool allow_lure = false;        // exact printed Team actions (no Snack Lure)
    bool tool_on_team_chore = true; // flip 1 Tool on Team Chore completion (max 3)
    uint8_t grem_plays = 2;         // 2 or 3 plays for end2/end3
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
    uint8_t total_chores = 6;
    GremConfig cfg{};
    uint8_t gremlin_helper = 0;
    uint8_t team_order[3] = {1, 2, 3};
    uint8_t step_in_round = 0;
    uint8_t round_num = 1;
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
            Mulberry32 rng = make_reshuffle_rng(s.seed, static_cast<uint16_t>(s.round_num * 10 + s.step_in_round), s.round_num);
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
        Mulberry32 rng = make_reshuffle_rng(s.seed ^ 0x55AAu, static_cast<uint16_t>(s.round_num * 10 + s.step_in_round), s.done_chores.sz);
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
    s.gremlin_helper = (forced_grem >= 0 && forced_grem < 4)
        ? static_cast<uint8_t>(forced_grem)
        : static_cast<uint8_t>(rng.next_u32() & 3u);
    uint8_t ti = 0;
    for (uint8_t h = 0; h < 4; ++h) if (h != s.gremlin_helper) s.team_order[ti++] = h;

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

    uint8_t ch[18];
    for (uint8_t i = 0; i < 18; ++i) ch[i] = i;
    shuffle_with_mulberry(ch, 18, rng);
    for (uint8_t i = 0; i < 4; ++i) s.chore_row.push(ch[i]);
    for (uint8_t i = 4; i < total_chores; ++i) s.chore_deck.push(ch[i]);
    for (uint8_t i = total_chores; i < 18; ++i) s.boxed_chores.push(ch[i]);

    uint8_t afternoon_clocks = static_cast<uint8_t>(cfg.clock_len - 1);
    for (uint8_t i = 0; i < afternoon_clocks; ++i) s.clock_row.push(i);
    s.clock_row.push(SHABBAT_BEGINS_CLOCK_IDX);
    for (uint8_t i = afternoon_clocks; i < 9; ++i) s.boxed_clocks.push(i);

    uint8_t tl[10];
    for (uint8_t i = 0; i < 10; ++i) tl[i] = i;
    shuffle_with_mulberry(tl, 10, rng);
    for (uint8_t i = 0; i < cfg.start_tools; ++i) s.ready_tools.push(tl[i]);
    for (uint8_t i = cfg.start_tools; i < 10; ++i) s.tool_deck.push(tl[i]);

    uint8_t sl[18];
    for (uint8_t i = 0; i < 18; ++i) sl[i] = static_cast<uint8_t>(10 + i);
    shuffle_with_mulberry(sl, 18, rng);
    for (uint8_t i = 0; i < 18; ++i) s.gremlin_deck.push(sl[i]);
    draw_gremlin_cards(s);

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
        for (uint8_t sl = 0; sl < 9; ++sl) {
            uint8_t rz = s.room_zones[sl];
            if (rz == z1 || static_cast<int8_t>(rz) == z2) out.push(static_cast<uint8_t>(ci * 9 + sl));
        }
    }
}

static bool apply_grem_action(GremState& s, uint8_t ga) noexcept {
    if (s.phase != GPhase::GREMLIN_TURN) return false;
    uint8_t ci = ga / 9, sl = ga % 9;
    if (ci >= s.gremlin_hand.sz || sl >= 9) return false;
    uint8_t card = s.gremlin_hand.d[ci];
    uint8_t sidx = static_cast<uint8_t>(card - 10);
    s.gremlin_hand.erase_first(card);
    s.helper_pos[s.gremlin_helper] = sl;

    uint8_t sk = SLOW_KIND_BY_IDX[sidx];
    if (sk == SLOW_TIME_FLIES) {
        s.boxed_slows.push(sidx);
        if (trigger_clock(s)) return true;
        if (get_room_state(s.rooms_mask, sl) != ROOM_BLOCKED) hit_slot_as_gremlin(s, sl);
        else hit_zone_auto(s, ZONE_KITCHEN);
    } else if (sk == SLOW_SINGLE_ZONE) {
        s.gremlin_discard.push(card);
        if (get_room_state(s.rooms_mask, sl) != ROOM_BLOCKED) hit_slot_as_gremlin(s, sl);
        else hit_zone_auto(s, SLOW_ZONE1_BY_IDX[sidx]);
    } else {
        s.gremlin_discard.push(card);
        uint8_t z1 = SLOW_ZONE1_BY_IDX[sidx], z2 = static_cast<uint8_t>(SLOW_ZONE2_BY_IDX[sidx]);
        uint8_t rz = s.room_zones[sl];
        if (get_room_state(s.rooms_mask, sl) != ROOM_BLOCKED) hit_slot_as_gremlin(s, sl);
        else hit_zone_auto(s, rz);
        hit_zone_auto(s, (rz == z1) ? z2 : z1);
    }
    draw_gremlin_cards(s);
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
// Spatial-Equivariant Features (strictly from TeamObs or GremObs!)
// ---------------------------------------------------------------------------
constexpr int SLOT_DIM = 20;
constexpr int GLOB_DIM = 48;
constexpr int CFEAT_DIM = 10;
constexpr int SHID = 24;
constexpr int POOL_DIM = SHID * 2;        // 48
constexpr int TRUNK_IN = POOL_DIM + GLOB_DIM; // 96
constexpr int HID1 = 64;
constexpr int HID2 = 32;
constexpr int T_GLOB_ACTS = TEAM_ACTS - 18; // 55 (actions 18..72)
constexpr int T_POL_SHID = 16;
constexpr int G_POL_HID = 16;

struct ObsFeat {
    float slot[9][SLOT_DIM]{};
    float glob[GLOB_DIM]{};
};

static void fill_team_feat(const TeamObs& o, ObsFeat& f) noexcept {
    std::memset(&f, 0, sizeof(f));
    uint8_t zcnt[4]{};
    uint8_t z_tc[4]{}, z_epu[4]{}, z_del_act[4]{}, z_del_all[4]{};
    for (uint8_t sl = 0; sl < 9; ++sl) ++zcnt[o.room_zones[sl]];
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
            ++z_del_all[ez];
            if (h == o.active_helper) ++z_del_act[ez];
        }
    }
    uint8_t act_sl = o.helper_pos[o.active_helper];
    for (uint8_t sl = 0; sl < 9; ++sl) {
        float* s = f.slot[sl];
        uint8_t st = get_room_state(o.rooms_mask, sl);
        uint8_t z = o.room_zones[sl];
        s[st] = 1.0f;
        s[3 + z] = 1.0f;
        bool any_team = false;
        for (uint8_t h = 0; h < 4; ++h) {
            if (o.helper_pos[h] == sl) {
                s[7 + h] = 1.0f;
                if (h != o.gremlin_helper) any_team = true;
            }
        }
        s[11] = (o.helper_pos[o.gremlin_helper] == sl) ? 1.0f : 0.0f;
        s[12] = (act_sl == sl) ? 1.0f : 0.0f;
        s[13] = any_team ? 1.0f : 0.0f;
        s[14] = static_cast<float>(helper_dist(o.active_helper, act_sl, sl)) * 0.25f;
        s[15] = static_cast<float>(z_tc[z]) * 0.5f;
        s[16] = static_cast<float>(z_epu[z]) * 0.5f;
        s[17] = static_cast<float>(z_del_act[z]) * 0.5f;
        s[18] = static_cast<float>(z_del_all[z]) * 0.5f;
        s[19] = (zcnt[z] == 1) ? 1.0f : 0.0f;
    }
    float* g = f.glob;
    float tot = static_cast<float>(std::max<uint8_t>(1, o.total_chores));
    float clen = static_cast<float>(std::max<uint8_t>(1, o.cfg.clock_len));
    float blim = static_cast<float>(std::max<uint8_t>(1, o.cfg.balagan_limit));
    g[0] = static_cast<float>(o.done_sz) / tot;
    g[1] = static_cast<float>(std::max(0, int(o.total_chores) - int(o.done_sz))) * 0.1f;
    g[2] = tot * 0.1f;
    g[3] = static_cast<float>(o.clock_rem) / clen;
    g[4] = clen / 7.0f;
    g[5] = static_cast<float>(o.clock_shields_sz) / 3.0f;
    g[6] = static_cast<float>(count_blocked_rooms(o.rooms_mask)) / blim;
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
    for (uint8_t i = 0; i < o.gremlin_discard.sz; ++i) {
        uint8_t si = static_cast<uint8_t>(o.gremlin_discard.d[i] - 10);
        g[29 + SLOW_ZONE1_BY_IDX[si]] += 0.25f;
        if (SLOW_KIND_BY_IDX[si] == SLOW_DOUBLE_TROUBLE) g[29 + SLOW_ZONE2_BY_IDX[si]] += 0.25f;
    }
    g[33] = static_cast<float>(carried_tot) / 6.0f;
    g[34] = static_cast<float>(o.cfg.rhythm) / 3.0f;
    g[35] = static_cast<float>(o.cfg.grem_plays) / 3.0f;
    g[36] = o.cfg.tool_on_team_chore ? 1.0f : 0.0f;
    g[37] = static_cast<float>(o.cfg.start_tools) / 3.0f;
}

static void fill_grem_feat(const GremObs& o, ObsFeat& f) noexcept {
    std::memset(&f, 0, sizeof(f));
    uint8_t zcnt[4]{};
    uint8_t z_tc[4]{}, z_epu[4]{}, z_del_all[4]{};
    for (uint8_t sl = 0; sl < 9; ++sl) ++zcnt[o.room_zones[sl]];
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) {
        uint8_t c = o.chore_row.d[i];
        if (CHORE_IS_ERRAND[c]) ++z_epu[CHORE_START_ZONE[c]];
        else ++z_tc[CHORE_START_ZONE[c]];
    }
    uint8_t carried_tot = 0;
    for (uint8_t h = 0; h < 4; ++h) {
        if (h == o.gremlin_helper) continue;
        carried_tot = static_cast<uint8_t>(carried_tot + o.carried[h].sz);
        for (uint8_t i = 0; i < o.carried[h].sz; ++i) ++z_del_all[CHORE_END_ZONE[o.carried[h].d[i]]];
    }
    for (uint8_t sl = 0; sl < 9; ++sl) {
        float* s = f.slot[sl];
        uint8_t st = get_room_state(o.rooms_mask, sl);
        uint8_t z = o.room_zones[sl];
        s[st] = 1.0f;
        s[3 + z] = 1.0f;
        bool any_team = false;
        for (uint8_t h = 0; h < 4; ++h) {
            if (o.helper_pos[h] == sl) {
                s[7 + h] = 1.0f;
                if (h != o.gremlin_helper) any_team = true;
            }
        }
        s[11] = (o.helper_pos[o.gremlin_helper] == sl) ? 1.0f : 0.0f;
        s[12] = 0.0f;
        s[13] = any_team ? 1.0f : 0.0f;
        s[14] = 0.0f;
        s[15] = static_cast<float>(z_tc[z]) * 0.5f;
        s[16] = static_cast<float>(z_epu[z]) * 0.5f;
        s[17] = static_cast<float>(z_del_all[z]) * 0.5f;
        s[18] = static_cast<float>(z_del_all[z]) * 0.5f;
        s[19] = (zcnt[z] == 1) ? 1.0f : 0.0f;
    }
    float* g = f.glob;
    float tot = static_cast<float>(std::max<uint8_t>(1, o.total_chores));
    float clen = static_cast<float>(std::max<uint8_t>(1, o.cfg.clock_len));
    float blim = static_cast<float>(std::max<uint8_t>(1, o.cfg.balagan_limit));
    g[0] = static_cast<float>(o.done_sz) / tot;
    g[1] = static_cast<float>(std::max(0, int(o.total_chores) - int(o.done_sz))) * 0.1f;
    g[2] = tot * 0.1f;
    g[3] = static_cast<float>(o.clock_rem) / clen;
    g[4] = clen / 7.0f;
    g[5] = static_cast<float>(o.clock_shields_sz) / 3.0f;
    g[6] = static_cast<float>(count_blocked_rooms(o.rooms_mask)) / blim;
    g[7] = static_cast<float>(count_cluttered_rooms(o.rooms_mask)) / 6.0f;
    g[8] = blim / 5.0f;
    g[9] = static_cast<float>(o.step_in_round) / 6.0f;
    g[13 + o.gremlin_helper] = 1.0f;
    for (int k = 0; k < 3; ++k) g[21 + k] = static_cast<float>(o.ready_tool_counts[k]) / 3.0f;
    g[24] = 0.0f; // hidden from Gremlin
    g[25] = static_cast<float>(o.boxed_tools_sz) / 3.0f;
    g[26] = static_cast<float>(o.gremlin_hand.sz) / 3.0f;
    g[27] = static_cast<float>(o.gremlin_deck_sz) / 18.0f;
    g[28] = static_cast<float>(o.boxed_slows_sz);
    for (uint8_t i = 0; i < o.gremlin_discard.sz; ++i) {
        uint8_t si = static_cast<uint8_t>(o.gremlin_discard.d[i] - 10);
        g[29 + SLOW_ZONE1_BY_IDX[si]] += 0.25f;
        if (SLOW_KIND_BY_IDX[si] == SLOW_DOUBLE_TROUBLE) g[29 + SLOW_ZONE2_BY_IDX[si]] += 0.25f;
    }
    g[33] = static_cast<float>(carried_tot) / 6.0f;
    g[34] = static_cast<float>(o.cfg.rhythm) / 3.0f;
    g[35] = static_cast<float>(o.cfg.grem_plays) / 3.0f;
    g[36] = o.cfg.tool_on_team_chore ? 1.0f : 0.0f;
    g[37] = static_cast<float>(o.cfg.start_tools) / 3.0f;
    for (uint8_t i = 0; i < o.gremlin_hand.sz; ++i) {
        uint8_t si = static_cast<uint8_t>(o.gremlin_hand.d[i] - 10);
        g[38 + SLOW_ZONE1_BY_IDX[si]] += 0.5f;
        if (SLOW_KIND_BY_IDX[si] == SLOW_DOUBLE_TROUBLE) {
            g[38 + SLOW_ZONE2_BY_IDX[si]] += 0.5f;
            g[42] += 0.5f;
        }
        if (SLOW_KIND_BY_IDX[si] == SLOW_TIME_FLIES) g[43] = 1.0f;
    }
}

static void fill_card_feat(uint8_t card_ec, float cf[CFEAT_DIM]) noexcept {
    std::memset(cf, 0, sizeof(float) * CFEAT_DIM);
    uint8_t si = static_cast<uint8_t>(card_ec - 10);
    cf[SLOW_ZONE1_BY_IDX[si]] = 1.0f;
    if (SLOW_KIND_BY_IDX[si] == SLOW_DOUBLE_TROUBLE) {
        cf[4 + SLOW_ZONE2_BY_IDX[si]] = 1.0f;
        cf[8] = 1.0f;
    }
    if (SLOW_KIND_BY_IDX[si] == SLOW_TIME_FLIES) cf[9] = 1.0f;
}

// ---------------------------------------------------------------------------
// Equivariant Neural Networks (TeamVal, TeamPol, GremVal, GremPol) + AdamW
// ---------------------------------------------------------------------------
struct AdamW {
    std::vector<float> m, v;
    uint32_t step = 0;
    void init(size_t n) { m.assign(n, 0.0f); v.assign(n, 0.0f); step = 0; }
    void update(std::vector<float>& p, const std::vector<float>& g, float lr, float wd = 1e-4f, float clip = 2.0f) noexcept {
        double n2 = 0.0;
        for (float x : g) n2 += static_cast<double>(x) * x;
        float norm = static_cast<float>(std::sqrt(n2));
        float sc = (norm > clip) ? (clip / norm) : 1.0f;
        ++step;
        constexpr float b1 = 0.9f, b2 = 0.999f, eps = 1e-8f;
        float bc1 = 1.0f - std::pow(b1, static_cast<float>(step));
        float bc2 = 1.0f - std::pow(b2, static_cast<float>(step));
        for (size_t i = 0; i < p.size(); ++i) {
            float gi = g[i] * sc;
            m[i] = b1 * m[i] + (1.0f - b1) * gi;
            v[i] = b2 * v[i] + (1.0f - b2) * gi * gi;
            float mh = m[i] / bc1;
            float vh = v[i] / bc2;
            p[i] = p[i] * (1.0f - lr * wd) - lr * mh / (std::sqrt(vh) + eps);
        }
    }
};

// Shared trunk helper offsets:
// W_SLOT[SLOT_DIM*SHID], B_SLOT[SHID], W_FC1[TRUNK_IN*HID1], B_FC1[HID1], W_FC2[HID1*HID2], B_FC2[HID2]
constexpr size_t OFF_WS = 0;
constexpr size_t OFF_BS = OFF_WS + SLOT_DIM * SHID;
constexpr size_t OFF_W1 = OFF_BS + SHID;
constexpr size_t OFF_B1 = OFF_W1 + TRUNK_IN * HID1;
constexpr size_t OFF_W2 = OFF_B1 + HID1;
constexpr size_t OFF_B2 = OFF_W2 + HID1 * HID2;
constexpr size_t OFF_HEAD = OFF_B2 + HID2;

static void xavier_fill(std::vector<float>& p, size_t off, int fan_in, int fan_out, FastRng& rng) noexcept {
    float lim = std::sqrt(6.0f / static_cast<float>(fan_in + fan_out));
    for (int i = 0; i < fan_in * fan_out; ++i) p[off + i] = (rng.next_float() * 2.0f - 1.0f) * lim;
}

struct TrunkCache {
    float se[9][SHID];
    uint8_t mx[SHID];
    float ti[TRUNK_IN];
    float h1[HID1];
    float h2[HID2];
};

static void trunk_forward(const std::vector<float>& p, const ObsFeat& f, TrunkCache& c) noexcept {
    const float* ws = p.data() + OFF_WS;
    const float* bs = p.data() + OFF_BS;
    for (int sl = 0; sl < 9; ++sl) {
        const float* x = f.slot[sl];
        for (int j = 0; j < SHID; ++j) {
            float a = bs[j];
            for (int i = 0; i < SLOT_DIM; ++i) a += x[i] * ws[j * SLOT_DIM + i];
            c.se[sl][j] = (a > 0.0f) ? a : 0.0f;
        }
    }
    for (int j = 0; j < SHID; ++j) {
        float sum = 0.0f, mxv = c.se[0][j];
        uint8_t mxi = 0;
        for (int sl = 0; sl < 9; ++sl) {
            float v = c.se[sl][j];
            sum += v;
            if (v > mxv) { mxv = v; mxi = static_cast<uint8_t>(sl); }
        }
        c.ti[j] = sum * (1.0f / 9.0f);
        c.ti[SHID + j] = mxv;
        c.mx[j] = mxi;
    }
    std::memcpy(c.ti + POOL_DIM, f.glob, sizeof(float) * GLOB_DIM);
    const float* w1 = p.data() + OFF_W1;
    const float* b1 = p.data() + OFF_B1;
    for (int j = 0; j < HID1; ++j) {
        float a = b1[j];
        for (int i = 0; i < TRUNK_IN; ++i) a += c.ti[i] * w1[j * TRUNK_IN + i];
        c.h1[j] = (a > 0.0f) ? a : 0.0f;
    }
    const float* w2 = p.data() + OFF_W2;
    const float* b2 = p.data() + OFF_B2;
    for (int j = 0; j < HID2; ++j) {
        float a = b2[j];
        for (int i = 0; i < HID1; ++i) a += c.h1[i] * w2[j * HID1 + i];
        c.h2[j] = (a > 0.0f) ? a : 0.0f;
    }
}

static void trunk_backward(
    const std::vector<float>& p,
    const ObsFeat& f,
    const TrunkCache& c,
    const float dh2[HID2],
    float dse_extra[9][SHID],
    float* g) noexcept {
    float dh1[HID1]{};
    const float* w2 = p.data() + OFF_W2;
    for (int j = 0; j < HID2; ++j) {
        if (c.h2[j] <= 0.0f) continue;
        float dz = dh2[j];
        g[OFF_B2 + j] += dz;
        for (int i = 0; i < HID1; ++i) {
            g[OFF_W2 + j * HID1 + i] += dz * c.h1[i];
            dh1[i] += dz * w2[j * HID1 + i];
        }
    }
    float dti[TRUNK_IN]{};
    const float* w1 = p.data() + OFF_W1;
    for (int j = 0; j < HID1; ++j) {
        if (c.h1[j] <= 0.0f) continue;
        float dz = dh1[j];
        g[OFF_B1 + j] += dz;
        for (int i = 0; i < TRUNK_IN; ++i) {
            g[OFF_W1 + j * TRUNK_IN + i] += dz * c.ti[i];
            dti[i] += dz * w1[j * TRUNK_IN + i];
        }
    }
    for (int sl = 0; sl < 9; ++sl) {
        const float* x = f.slot[sl];
        for (int j = 0; j < SHID; ++j) {
            if (c.se[sl][j] <= 0.0f) continue;
            float d = dti[j] * (1.0f / 9.0f) + ((c.mx[j] == sl) ? dti[SHID + j] : 0.0f);
            if (dse_extra) d += dse_extra[sl][j];
            if (d == 0.0f) continue;
            g[OFF_BS + j] += d;
            for (int i = 0; i < SLOT_DIM; ++i) g[OFF_WS + j * SLOT_DIM + i] += d * x[i];
        }
    }
}

struct EquivValNet {
    static constexpr size_t PARAM_COUNT = OFF_HEAD + HID2 + 1;
    std::vector<float> params;
    void init(FastRng& rng) {
        params.assign(PARAM_COUNT, 0.0f);
        xavier_fill(params, OFF_WS, SLOT_DIM, SHID, rng);
        xavier_fill(params, OFF_W1, TRUNK_IN, HID1, rng);
        xavier_fill(params, OFF_W2, HID1, HID2, rng);
        xavier_fill(params, OFF_HEAD, HID2, 1, rng);
    }
    float eval(const ObsFeat& f) const noexcept {
        TrunkCache c; trunk_forward(params, f, c);
        float z = params[OFF_HEAD + HID2];
        for (int i = 0; i < HID2; ++i) z += c.h2[i] * params[OFF_HEAD + i];
        return 1.0f / (1.0f + std::exp(-std::clamp(z, -20.0f, 20.0f)));
    }
    float forward_backward(const ObsFeat& f, float target, float* g) const noexcept {
        TrunkCache c; trunk_forward(params, f, c);
        float z = params[OFF_HEAD + HID2];
        for (int i = 0; i < HID2; ++i) z += c.h2[i] * params[OFF_HEAD + i];
        float pr = 1.0f / (1.0f + std::exp(-std::clamp(z, -20.0f, 20.0f)));
        float dz = pr - target;
        g[OFF_HEAD + HID2] += dz;
        float dh2[HID2]{};
        for (int i = 0; i < HID2; ++i) {
            g[OFF_HEAD + i] += dz * c.h2[i];
            dh2[i] = dz * params[OFF_HEAD + i];
        }
        trunk_backward(params, f, c, dh2, nullptr, g);
        float pt = std::clamp(pr, 1e-6f, 1.0f - 1e-6f);
        return -(target * std::log(pt) + (1.0f - target) * std::log(1.0f - pt));
    }
};

struct TeamPolNet {
    static constexpr int SIN = SHID + HID2; // 56
    static constexpr size_t OFF_PS1 = OFF_HEAD;
    static constexpr size_t OFF_BS1 = OFF_PS1 + SIN * T_POL_SHID;
    static constexpr size_t OFF_PS2 = OFF_BS1 + T_POL_SHID;
    static constexpr size_t OFF_BS2 = OFF_PS2 + T_POL_SHID * 2;
    static constexpr size_t OFF_PG = OFF_BS2 + 2;
    static constexpr size_t OFF_BG = OFF_PG + HID2 * T_GLOB_ACTS;
    static constexpr size_t PARAM_COUNT = OFF_BG + T_GLOB_ACTS;

    std::vector<float> params;
    void init(FastRng& rng) {
        params.assign(PARAM_COUNT, 0.0f);
        xavier_fill(params, OFF_WS, SLOT_DIM, SHID, rng);
        xavier_fill(params, OFF_W1, TRUNK_IN, HID1, rng);
        xavier_fill(params, OFF_W2, HID1, HID2, rng);
        xavier_fill(params, OFF_PS1, SIN, T_POL_SHID, rng);
        xavier_fill(params, OFF_PS2, T_POL_SHID, 2, rng);
        xavier_fill(params, OFF_PG, HID2, T_GLOB_ACTS, rng);
    }
    void eval_logits(const ObsFeat& f, float out[TEAM_ACTS], TrunkCache* c_out = nullptr, float sh_out[9][T_POL_SHID] = nullptr) const noexcept {
        TrunkCache loc; TrunkCache& c = c_out ? *c_out : loc;
        trunk_forward(params, f, c);
        const float* ps1 = params.data() + OFF_PS1;
        const float* bs1 = params.data() + OFF_BS1;
        const float* ps2 = params.data() + OFF_PS2;
        const float* bs2 = params.data() + OFF_BS2;
        for (int sl = 0; sl < 9; ++sl) {
            float sh[T_POL_SHID];
            for (int j = 0; j < T_POL_SHID; ++j) {
                float a = bs1[j];
                for (int i = 0; i < SHID; ++i) a += c.se[sl][i] * ps1[j * SIN + i];
                for (int i = 0; i < HID2; ++i) a += c.h2[i] * ps1[j * SIN + SHID + i];
                sh[j] = (a > 0.0f) ? a : 0.0f;
                if (sh_out) sh_out[sl][j] = sh[j];
            }
            for (int k = 0; k < 2; ++k) {
                float l = bs2[k];
                for (int j = 0; j < T_POL_SHID; ++j) l += sh[j] * ps2[k * T_POL_SHID + j];
                out[k * 9 + sl] = l;
            }
        }
        const float* pg = params.data() + OFF_PG;
        const float* bg = params.data() + OFF_BG;
        for (int a = 0; a < T_GLOB_ACTS; ++a) {
            float l = bg[a];
            for (int i = 0; i < HID2; ++i) l += c.h2[i] * pg[a * HID2 + i];
            out[18 + a] = l;
        }
    }
    void eval_probs(const ObsFeat& f, const Mask73& legal, float out[TEAM_ACTS]) const noexcept {
        float logits[TEAM_ACTS];
        eval_logits(f, logits);
        float mx = -1e30f;
        for (uint8_t a = 0; a < TEAM_ACTS; ++a) if (legal.test(a) && logits[a] > mx) mx = logits[a];
        float sum = 0.0f;
        for (uint8_t a = 0; a < TEAM_ACTS; ++a) {
            if (!legal.test(a)) { out[a] = 0.0f; continue; }
            float e = std::exp(std::clamp(logits[a] - mx, -30.0f, 0.0f));
            out[a] = e; sum += e;
        }
        float inv = (sum > 0.0f) ? (1.0f / sum) : 0.0f;
        for (uint8_t a = 0; a < TEAM_ACTS; ++a) out[a] *= inv;
    }
    float forward_backward(const ObsFeat& f, const Mask73& legal, const float target[TEAM_ACTS], float* g) const noexcept {
        TrunkCache c; float sh[9][T_POL_SHID]; float logits[TEAM_ACTS];
        eval_logits(f, logits, &c, sh);
        float mx = -1e30f;
        for (uint8_t a = 0; a < TEAM_ACTS; ++a) if (legal.test(a) && logits[a] > mx) mx = logits[a];
        float probs[TEAM_ACTS]{}, sum = 0.0f;
        for (uint8_t a = 0; a < TEAM_ACTS; ++a) {
            if (!legal.test(a)) continue;
            float e = std::exp(std::clamp(logits[a] - mx, -30.0f, 0.0f));
            probs[a] = e; sum += e;
        }
        float inv = (sum > 0.0f) ? (1.0f / sum) : 0.0f;
        float loss = 0.0f;
        float dlog[TEAM_ACTS]{};
        for (uint8_t a = 0; a < TEAM_ACTS; ++a) {
            if (!legal.test(a)) continue;
            probs[a] *= inv;
            dlog[a] = probs[a] - target[a];
            if (target[a] > 0.0f) loss -= target[a] * std::log(std::max(1e-7f, probs[a]));
        }
        float dh2[HID2]{};
        float dse[9][SHID]{};
        const float* ps1 = params.data() + OFF_PS1;
        const float* ps2 = params.data() + OFF_PS2;
        for (int sl = 0; sl < 9; ++sl) {
            float dsh[T_POL_SHID]{};
            for (int k = 0; k < 2; ++k) {
                float dl = dlog[k * 9 + sl];
                if (dl == 0.0f) continue;
                g[OFF_BS2 + k] += dl;
                for (int j = 0; j < T_POL_SHID; ++j) {
                    g[OFF_PS2 + k * T_POL_SHID + j] += dl * sh[sl][j];
                    dsh[j] += dl * ps2[k * T_POL_SHID + j];
                }
            }
            for (int j = 0; j < T_POL_SHID; ++j) {
                if (sh[sl][j] <= 0.0f) continue;
                float dz = dsh[j];
                g[OFF_BS1 + j] += dz;
                for (int i = 0; i < SHID; ++i) {
                    g[OFF_PS1 + j * SIN + i] += dz * c.se[sl][i];
                    dse[sl][i] += dz * ps1[j * SIN + i];
                }
                for (int i = 0; i < HID2; ++i) {
                    g[OFF_PS1 + j * SIN + SHID + i] += dz * c.h2[i];
                    dh2[i] += dz * ps1[j * SIN + SHID + i];
                }
            }
        }
        const float* pg = params.data() + OFF_PG;
        for (int a = 0; a < T_GLOB_ACTS; ++a) {
            float dl = dlog[18 + a];
            if (dl == 0.0f) continue;
            g[OFF_BG + a] += dl;
            for (int i = 0; i < HID2; ++i) {
                g[OFF_PG + a * HID2 + i] += dl * c.h2[i];
                dh2[i] += dl * pg[a * HID2 + i];
            }
        }
        trunk_backward(params, f, c, dh2, dse, g);
        return loss;
    }
};

struct GremPolNet {
    static constexpr int PIN = SHID + HID2 + CFEAT_DIM; // 66
    static constexpr size_t OFF_P1 = OFF_HEAD;
    static constexpr size_t OFF_BP1 = OFF_P1 + PIN * G_POL_HID;
    static constexpr size_t OFF_P2 = OFF_BP1 + G_POL_HID;
    static constexpr size_t OFF_BP2 = OFF_P2 + G_POL_HID;
    static constexpr size_t PARAM_COUNT = OFF_BP2 + 1;

    std::vector<float> params;
    void init(FastRng& rng) {
        params.assign(PARAM_COUNT, 0.0f);
        xavier_fill(params, OFF_WS, SLOT_DIM, SHID, rng);
        xavier_fill(params, OFF_W1, TRUNK_IN, HID1, rng);
        xavier_fill(params, OFF_W2, HID1, HID2, rng);
        xavier_fill(params, OFF_P1, PIN, G_POL_HID, rng);
        xavier_fill(params, OFF_P2, G_POL_HID, 1, rng);
    }
    void eval_probs(const ObsFeat& f, const Vec<uint8_t, 3>& hand, const Vec<uint8_t, 27>& acts, float out[27]) const noexcept {
        std::memset(out, 0, sizeof(float) * 27);
        if (acts.empty()) return;
        TrunkCache c; trunk_forward(params, f, c);
        float cfeat[3][CFEAT_DIM];
        for (uint8_t ci = 0; ci < hand.sz; ++ci) fill_card_feat(hand.d[ci], cfeat[ci]);
        const float* p1 = params.data() + OFF_P1;
        const float* bp1 = params.data() + OFF_BP1;
        const float* p2 = params.data() + OFF_P2;
        float bp2 = params[OFF_BP2];
        float logits[27], mx = -1e30f;
        for (uint8_t k = 0; k < acts.sz; ++k) {
            uint8_t a = acts.d[k], ci = a / 9, sl = a % 9;
            float l = bp2;
            for (int j = 0; j < G_POL_HID; ++j) {
                float z = bp1[j];
                for (int i = 0; i < SHID; ++i) z += c.se[sl][i] * p1[j * PIN + i];
                for (int i = 0; i < HID2; ++i) z += c.h2[i] * p1[j * PIN + SHID + i];
                for (int i = 0; i < CFEAT_DIM; ++i) z += cfeat[ci][i] * p1[j * PIN + SHID + HID2 + i];
                if (z > 0.0f) l += z * p2[j];
            }
            logits[k] = l;
            if (l > mx) mx = l;
        }
        float sum = 0.0f;
        for (uint8_t k = 0; k < acts.sz; ++k) { out[k] = std::exp(std::clamp(logits[k] - mx, -30.0f, 0.0f)); sum += out[k]; }
        float inv = (sum > 0.0f) ? (1.0f / sum) : 0.0f;
        for (uint8_t k = 0; k < acts.sz; ++k) out[k] *= inv;
    }
    float forward_backward(const ObsFeat& f, const Vec<uint8_t, 3>& hand, const Vec<uint8_t, 27>& acts, const float target[27], float* g) const noexcept {
        if (acts.empty()) return 0.0f;
        TrunkCache c; trunk_forward(params, f, c);
        float cfeat[3][CFEAT_DIM];
        for (uint8_t ci = 0; ci < hand.sz; ++ci) fill_card_feat(hand.d[ci], cfeat[ci]);
        const float* p1 = params.data() + OFF_P1;
        const float* bp1 = params.data() + OFF_BP1;
        const float* p2 = params.data() + OFF_P2;
        float bp2 = params[OFF_BP2];
        float hid[27][G_POL_HID]{}, logits[27], mx = -1e30f;
        for (uint8_t k = 0; k < acts.sz; ++k) {
            uint8_t a = acts.d[k], ci = a / 9, sl = a % 9;
            float l = bp2;
            for (int j = 0; j < G_POL_HID; ++j) {
                float z = bp1[j];
                for (int i = 0; i < SHID; ++i) z += c.se[sl][i] * p1[j * PIN + i];
                for (int i = 0; i < HID2; ++i) z += c.h2[i] * p1[j * PIN + SHID + i];
                for (int i = 0; i < CFEAT_DIM; ++i) z += cfeat[ci][i] * p1[j * PIN + SHID + HID2 + i];
                float hv = (z > 0.0f) ? z : 0.0f;
                hid[k][j] = hv; l += hv * p2[j];
            }
            logits[k] = l;
            if (l > mx) mx = l;
        }
        float probs[27]{}, sum = 0.0f;
        for (uint8_t k = 0; k < acts.sz; ++k) { probs[k] = std::exp(std::clamp(logits[k] - mx, -30.0f, 0.0f)); sum += probs[k]; }
        float inv = (sum > 0.0f) ? (1.0f / sum) : 0.0f;
        float loss = 0.0f;
        float dh2[HID2]{}, dse[9][SHID]{};
        for (uint8_t k = 0; k < acts.sz; ++k) {
            probs[k] *= inv;
            float dl = probs[k] - target[k];
            if (target[k] > 0.0f) loss -= target[k] * std::log(std::max(1e-7f, probs[k]));
            uint8_t a = acts.d[k], ci = a / 9, sl = a % 9;
            g[OFF_BP2] += dl;
            for (int j = 0; j < G_POL_HID; ++j) {
                g[OFF_P2 + j] += dl * hid[k][j];
                if (hid[k][j] <= 0.0f) continue;
                float dz = dl * p2[j];
                g[OFF_BP1 + j] += dz;
                for (int i = 0; i < SHID; ++i) {
                    g[OFF_P1 + j * PIN + i] += dz * c.se[sl][i];
                    dse[sl][i] += dz * p1[j * PIN + i];
                }
                for (int i = 0; i < HID2; ++i) {
                    g[OFF_P1 + j * PIN + SHID + i] += dz * c.h2[i];
                    dh2[i] += dz * p1[j * PIN + SHID + i];
                }
                for (int i = 0; i < CFEAT_DIM; ++i) {
                    g[OFF_P1 + j * PIN + SHID + HID2 + i] += dz * cfeat[ci][i];
                }
            }
        }
        trunk_backward(params, f, c, dh2, dse, g);
        return loss;
    }
};

struct GremAZModel {
    EquivValNet team_v, grem_v;
    TeamPolNet team_p;
    GremPolNet grem_p;
    void init(uint64_t seed) {
        FastRng rng(seed);
        team_v.init(rng); team_p.init(rng);
        grem_v.init(rng); grem_p.init(rng);
    }
    bool save(const std::string& path) const {
        std::ofstream os(path, std::ios::binary);
        if (!os) return false;
        uint32_t hdr[5] = {
            0x47415A31u,
            static_cast<uint32_t>(team_v.params.size()),
            static_cast<uint32_t>(team_p.params.size()),
            static_cast<uint32_t>(grem_v.params.size()),
            static_cast<uint32_t>(grem_p.params.size()),
        };
        os.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
        auto wr = [&](const std::vector<float>& v) {
            os.write(reinterpret_cast<const char*>(v.data()), static_cast<std::streamsize>(v.size() * 4));
        };
        wr(team_v.params); wr(team_p.params); wr(grem_v.params); wr(grem_p.params);
        return os.good();
    }
    bool load(const std::string& path) {
        std::ifstream is(path, std::ios::binary);
        if (!is) return false;
        uint32_t hdr[5]{};
        is.read(reinterpret_cast<char*>(hdr), sizeof(hdr));
        if (hdr[0] != 0x47415A31u || hdr[1] != EquivValNet::PARAM_COUNT ||
            hdr[2] != TeamPolNet::PARAM_COUNT || hdr[3] != EquivValNet::PARAM_COUNT ||
            hdr[4] != GremPolNet::PARAM_COUNT) return false;
        team_v.params.resize(hdr[1]); team_p.params.resize(hdr[2]);
        grem_v.params.resize(hdr[3]); grem_p.params.resize(hdr[4]);
        auto rd = [&](std::vector<float>& v) {
            is.read(reinterpret_cast<char*>(v.data()), static_cast<std::streamsize>(v.size() * 4));
        };
        rd(team_v.params); rd(team_p.params); rd(grem_v.params); rd(grem_p.params);
        return is.good();
    }
    bool export_json(const std::string& path) const {
        std::ofstream os(path);
        if (!os) return false;
        auto wr = [&](const char* k, const std::vector<float>& v, bool comma) {
            os << "  \"" << k << "\": [";
            os << std::setprecision(6);
            for (size_t i = 0; i < v.size(); ++i) os << (i ? "," : "") << v[i];
            os << "]" << (comma ? "," : "") << "\n";
        };
        os << "{\n"
           << "  \"format\": \"GAZ1\",\n"
           << "  \"dims\": {\"slot\":" << SLOT_DIM << ",\"glob\":" << GLOB_DIM << ",\"cfeat\":" << CFEAT_DIM
           << ",\"shid\":" << SHID << ",\"hid1\":" << HID1 << ",\"hid2\":" << HID2
           << ",\"t_pol_shid\":" << T_POL_SHID << ",\"g_pol_hid\":" << G_POL_HID
           << ",\"team_acts\":" << int(TEAM_ACTS) << ",\"t_glob_acts\":" << T_GLOB_ACTS << "},\n";
        wr("team_v", team_v.params, true);
        wr("team_p", team_p.params, true);
        wr("grem_v", grem_v.params, true);
        wr("grem_p", grem_p.params, false);
        os << "}\n";
        return os.good();
    }
};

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
// True Multi-Ply Two-Player Information-Set MCTS (GremISMCTS)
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
};

struct SearchOut {
    uint8_t action = 0;
    float root_q = 0.5f;   // moving player's perspective
    float pi[73]{};        // indexed by team action (0..72) OR grem act index (0..acts.sz-1)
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
        expand_team(root, obs, canon, model, cfg.dirichlet, cfg.dir_eps, rng);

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
        expand_grem(root, obs, model, cfg.dirichlet, cfg.dir_eps, rng);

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
            // Simple Gamma(alpha,1) via Ahrens-Dieter for alpha <= 1
            float u = std::max(1e-6f, rng.next_float());
            float e = -std::log(u);
            float g = std::pow(e, 1.0f / std::max(0.25f, alpha));
            noise[i] = g; sum += g;
        }
        if (sum <= 0.0f) return;
        for (int i = 0; i < n; ++i) p[i] = (1.0f - eps) * p[i] + eps * (noise[i] / sum);
    }

    float expand_team(int32_t ni, const TeamObs& obs, const TeamCanon& canon, const GremAZModel* model, bool dir, float eps, FastRng& rng) noexcept {
        FastRng dummy(1234ULL);
        GremState det = det_from_team(obs, dummy);
        Vec<uint8_t, 40> acts; Mask73 mask;
        get_team_actions(det, canon, acts, &mask);
        float v_team = 0.5f;
        float priors[73]{};
        if (model) {
            ObsFeat feat; fill_team_feat(obs, feat);
            v_team = model->team_v.eval(feat);
            model->team_p.eval_probs(feat, mask, priors);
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

    float expand_grem(int32_t ni, const GremObs& obs, const GremAZModel* model, bool dir, float eps, FastRng& rng) noexcept {
        FastRng dummy(5678ULL);
        GremState det = det_from_grem(obs, dummy);
        Vec<uint8_t, 27> acts;
        get_grem_actions(det, acts);
        float v_grem = 0.5f;
        float lp[27]{};
        if (model) {
            ObsFeat feat; fill_grem_feat(obs, feat);
            v_grem = model->grem_v.eval(feat);
            model->grem_p.eval_probs(feat, obs.gremlin_hand, acts, lp);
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
        return 1.0f - v_grem; // return v_team!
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

        for (int depth = 0; depth < cfg.max_depth; ++depth) {
            if (d.phase == GPhase::TEAM_WIN) { leaf_v_team = 1.0f; break; }
            if (d.phase == GPhase::GREMLIN_WIN) { leaf_v_team = 0.0f; break; }
            bool is_team = (d.phase != GPhase::GREMLIN_TURN);

            if (!nodes_[cur].expanded) {
                if (is_team) leaf_v_team = expand_team(cur, to_team_obs(d), dc, model, false, 0.0f, rng);
                else leaf_v_team = expand_grem(cur, to_grem_obs(d), model, false, 0.0f, rng);
                if (!model) {
                    // Cold-start Gen-0 rollout for sharper initial bootstrapping
                    for (int k = 0; k < 18 && d.phase != GPhase::TEAM_WIN && d.phase != GPhase::GREMLIN_WIN; ++k) {
                        if (d.phase == GPhase::GREMLIN_TURN) apply_grem_action(d, grem_heuristic(d));
                        else apply_team_action(d, dc, team_heuristic(d, dc));
                    }
                    leaf_v_team = (d.phase == GPhase::TEAM_WIN) ? 1.0f : ((d.phase == GPhase::GREMLIN_WIN) ? 0.0f : team_progress(d));
                }
                break;
            }

            // Availability-masked PUCT selection (SO-ISMCTS!)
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
                    if (d.phase == GPhase::GREMLIN_TURN) { fill_grem_feat(to_grem_obs(d), ff); leaf_v_team = 1.0f - model->grem_v.eval(ff); }
                    else { fill_team_feat(to_team_obs(d), ff); leaf_v_team = model->team_v.eval(ff); }
                } else {
                    leaf_v_team = team_progress(d);
                }
                break;
            }
            bool nxt_team = (d.phase != GPhase::GREMLIN_TURN);
            HashKey nk = nxt_team ? key_team_obs(to_team_obs(d), dc) : key_grem_obs(to_grem_obs(d));
            cur = find_or_create_child(chosen_e, nxt_team, nk);
        }

        // Backprop from each node's moving player perspective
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
// Training Loop (KataGo-style Playout-Cap Randomization, pure terminal z!)
// ---------------------------------------------------------------------------
struct TeamSample { ObsFeat f; Mask73 legal; float pi[TEAM_ACTS]; float z; };
struct GremSample { ObsFeat f; Vec<uint8_t, 3> hand; Vec<uint8_t, 27> acts; float pi[27]; float z; };

static void train(
    const std::string& out_path, int gens, int gpg, int gen0_games, int threads,
    const GremConfig& base_cfg, uint8_t min_m, uint8_t max_m,
    uint8_t min_c, uint8_t max_c, int fast_sims, int full_sims, uint64_t seed) {
    GremAZModel model;
    model.init(seed);
    AdamW opt_tv, opt_tp, opt_gv, opt_gp;
    opt_tv.init(EquivValNet::PARAM_COUNT); opt_tp.init(TeamPolNet::PARAM_COUNT);
    opt_gv.init(EquivValNet::PARAM_COUNT); opt_gp.init(GremPolNet::PARAM_COUNT);

    std::vector<TeamSample> tbuf; std::vector<GremSample> gbuf;
    tbuf.reserve(45000); gbuf.reserve(25000);
    std::ofstream log(out_path + ".train.json");
    std::vector<std::string> gen_logs;
    int mspan = std::max(1, int(max_m) - int(min_m) + 1);
    int cspan = std::max(1, int(max_c) - int(min_c) + 1);

    for (int gen = 0; gen < gens; ++gen) {
        auto t0 = std::chrono::steady_clock::now();
        int ng = (gen == 0) ? gen0_games : gpg;
        const GremAZModel* mp = (gen == 0) ? nullptr : &model;
        std::vector<std::vector<TeamSample>> tt(static_cast<size_t>(threads));
        std::vector<std::vector<GremSample>> tg(static_cast<size_t>(threads));
        std::atomic<int> idx{0}, tw{0}, bal{0}, clk{0};
        std::atomic<long long> tot_r{0};

        std::vector<std::thread> ws;
        for (int t = 0; t < threads; ++t) {
            ws.emplace_back([&, t]() {
                GremISMCTS mcts;
                FastRng rng(seed + static_cast<uint64_t>(gen) * 10007ULL + static_cast<uint64_t>(t) * 97ULL);
                while (true) {
                    int gi = idx.fetch_add(1);
                    if (gi >= ng) break;
                    GremConfig cfg = base_cfg;
                    cfg.clock_len = static_cast<uint8_t>(min_c + ((gi / 4) % cspan));
                    uint8_t tc_n = static_cast<uint8_t>(min_m + ((gi / (4 * cspan)) % mspan));
                    GremState s = create_initial(tc_n, 4000000u + static_cast<uint32_t>(gen) * 30000u + static_cast<uint32_t>(gi), static_cast<int8_t>(gi % 4), cfg);
                    TeamCanon tc;
                    std::vector<TeamSample> ep_t; std::vector<GremSample> ep_g;
                    for (int st = 0; st < 180 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
                        bool full = (rng.next_float() < (gen == 0 ? 0.35f : 0.30f));
                        SearchCfg sc{};
                        sc.simulations = full ? (gen == 0 ? 64 : full_sims) : (gen == 0 ? 24 : fast_sims);
                        sc.dirichlet = full;
                        sc.temperature = (s.round_num <= 2) ? 0.65f : 0.15f;
                        sc.use_tactical = true;
                        if (s.phase == GPhase::GREMLIN_TURN) {
                            GremObs go = to_grem_obs(s);
                            SearchOut out = mcts.search_grem(go, mp, sc, rng);
                            if (full && out.grem_acts.sz >= 2) {
                                GremSample gs{};
                                fill_grem_feat(go, gs.f);
                                gs.hand = go.gremlin_hand;
                                gs.acts = out.grem_acts;
                                std::memcpy(gs.pi, out.pi, sizeof(float) * 27);
                                ep_g.push_back(gs);
                            }
                            apply_grem_action(s, out.action);
                        } else {
                            TeamObs to = to_team_obs(s);
                            SearchOut out = mcts.search_team(to, tc, mp, sc, rng);
                            if (full && out.team_mask.count() >= 2) {
                                TeamSample ts{};
                                fill_team_feat(to, ts.f);
                                ts.legal = out.team_mask;
                                std::memcpy(ts.pi, out.pi, sizeof(float) * TEAM_ACTS);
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
                    for (auto& x : ep_t) x.z = zt;
                    for (auto& x : ep_g) x.z = 1.0f - zt;
                    tt[static_cast<size_t>(t)].insert(tt[static_cast<size_t>(t)].end(), ep_t.begin(), ep_t.end());
                    tg[static_cast<size_t>(t)].insert(tg[static_cast<size_t>(t)].end(), ep_g.begin(), ep_g.end());
                }
            });
        }
        for (auto& w : ws) w.join();
        if (gen == 1) { tbuf.clear(); gbuf.clear(); }
        for (auto& x : tt) tbuf.insert(tbuf.end(), x.begin(), x.end());
        for (auto& x : tg) gbuf.insert(gbuf.end(), x.begin(), x.end());
        if (tbuf.size() > 45000) tbuf.erase(tbuf.begin(), tbuf.begin() + static_cast<ptrdiff_t>(tbuf.size() - 45000));
        if (gbuf.size() > 25000) gbuf.erase(gbuf.begin(), gbuf.begin() + static_cast<ptrdiff_t>(gbuf.size() - 25000));

        // AdamW SGD updates
        FastRng sr(seed + 77777ULL + gen);
        float lr = (gen < 4) ? 2.0e-3f : ((gen < 7) ? 1.2e-3f : 7.0e-4f);
        int steps = (gen == 0) ? 280 : 240;
        constexpr int BS = 64;
        std::vector<float> gtv(EquivValNet::PARAM_COUNT), gtp(TeamPolNet::PARAM_COUNT);
        std::vector<float> ggv(EquivValNet::PARAM_COUNT), ggp(GremPolNet::PARAM_COUNT);
        double ltv = 0, ltp = 0, lgv = 0, lgp = 0;
        for (int step = 0; step < steps; ++step) {
            std::fill(gtv.begin(), gtv.end(), 0.0f); std::fill(gtp.begin(), gtp.end(), 0.0f);
            std::fill(ggv.begin(), ggv.end(), 0.0f); std::fill(ggp.begin(), ggp.end(), 0.0f);
            for (int b = 0; b < BS; ++b) {
                const auto& s1 = tbuf[sr.next_below(static_cast<uint32_t>(tbuf.size()))];
                ltv += model.team_v.forward_backward(s1.f, s1.z, gtv.data());
                ltp += model.team_p.forward_backward(s1.f, s1.legal, s1.pi, gtp.data());
                const auto& s2 = gbuf[sr.next_below(static_cast<uint32_t>(gbuf.size()))];
                lgv += model.grem_v.forward_backward(s2.f, s2.z, ggv.data());
                lgp += model.grem_p.forward_backward(s2.f, s2.hand, s2.acts, s2.pi, ggp.data());
            }
            for (float& x : gtv) x /= BS;
            for (float& x : gtp) x /= BS;
            for (float& x : ggv) x /= BS;
            for (float& x : ggp) x /= BS;
            opt_tv.update(model.team_v.params, gtv, lr);
            opt_tp.update(model.team_p.params, gtp, lr);
            opt_gv.update(model.grem_v.params, ggv, lr);
            opt_gp.update(model.grem_p.params, ggp, lr);
        }
        model.save(out_path);
        double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        double twr = static_cast<double>(tw.load()) / ng;
        double ar = static_cast<double>(tot_r.load()) / ng;
        double denom = static_cast<double>(steps) * BS;
        std::cout << "[GAZ " << cfg_label(base_cfg) << " Gen " << gen << "] team_wr=" << std::fixed << std::setprecision(3) << twr
                  << " clk=" << clk.load() << " bal=" << bal.load()
                  << " avgR=" << std::setprecision(2) << ar
                  << " tloss=(" << std::setprecision(3) << (ltv / denom) << "," << (ltp / denom) << ")"
                  << " gloss=(" << (lgv / denom) << "," << (lgp / denom) << ")"
                  << " buf=(" << tbuf.size() << "," << gbuf.size() << ")"
                  << " sec=" << std::setprecision(1) << el << "\n" << std::flush;
        std::ostringstream oss;
        oss << "{\"gen\":" << gen << ",\"team_wr\":" << twr << ",\"clk\":" << clk.load()
            << ",\"bal\":" << bal.load() << ",\"avg_r\":" << ar << ",\"tv_loss\":" << (ltv / denom)
            << ",\"tp_loss\":" << (ltp / denom) << ",\"gv_loss\":" << (lgv / denom)
            << ",\"gp_loss\":" << (lgp / denom) << ",\"sec\":" << el << "}";
        gen_logs.push_back(oss.str());
    }
    log << "{\"config\":\"" << cfg_label(base_cfg) << "\",\"min_m\":" << int(min_m) << ",\"max_m\":" << int(max_m)
        << ",\"min_c\":" << int(min_c) << ",\"max_c\":" << int(max_c) << ",\"generations\":[";
    for (size_t i = 0; i < gen_logs.size(); ++i) log << (i ? "," : "") << gen_logs[i];
    log << "]}\n";
}

// ---------------------------------------------------------------------------
// Evaluation (supports az / old / casual on either side, separate models optional)
// ---------------------------------------------------------------------------
static void eval(
    uint8_t tc_n, const GremAZModel* m_team, const GremAZModel* m_grem,
    int team_sims, int grem_sims, uint32_t seed_start, int count, int threads,
    const std::string& out_path, const GremConfig& cfg,
    const std::string& tpol, const std::string& gpol) {
    auto t0 = std::chrono::steady_clock::now();
    struct Row { bool tw; uint8_t grem, rounds, done, blk; GLoss loss; uint16_t handoffs, guards; };
    std::vector<Row> rows(static_cast<size_t>(count));
    std::vector<std::thread> ws;
    for (int t = 0; t < threads; ++t) {
        ws.emplace_back([&, t]() {
            GremISMCTS mcts;
            SearchCfg tcfg{}; tcfg.simulations = team_sims; tcfg.use_tactical = true;
            SearchCfg gcfg{}; gcfg.simulations = grem_sims; gcfg.use_tactical = true;
            for (int gi = t; gi < count; gi += threads) {
                uint32_t sd = seed_start + static_cast<uint32_t>(gi);
                FastRng rng(80809ULL + sd * 31ULL);
                GremState s = create_initial(tc_n, sd, static_cast<int8_t>(gi % 4), cfg);
                TeamCanon tc;
                for (int st = 0; st < 200 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
                    if (s.phase == GPhase::GREMLIN_TURN) {
                        uint8_t ga = 0;
                        if (gpol == "az") ga = mcts.search_grem(to_grem_obs(s), m_grem, gcfg, rng).action;
                        else ga = grem_heuristic(s);
                        apply_grem_action(s, ga);
                    } else {
                        uint8_t ta = TA_END;
                        if (tpol == "az") ta = mcts.search_team(to_team_obs(s), tc, m_team, tcfg, rng).action;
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
            << "{\"engine\":\"gremlin_az\",\"config\":\"" << lbl
            << "\",\"rhythm\":\"" << rhythm_name(cfg.rhythm)
            << "\",\"grem_plays\":" << int(cfg.grem_plays)
            << ",\"balagan_limit\":" << int(cfg.balagan_limit)
            << ",\"clock_len\":" << int(cfg.clock_len)
            << ",\"start_tools\":" << int(cfg.start_tools)
            << ",\"tool_on_team_chore\":" << (cfg.tool_on_team_chore ? "true" : "false")
            << ",\"box_aviel\":" << (cfg.box_aviel ? "true" : "false")
            << ",\"allow_lure\":" << (cfg.allow_lure ? "true" : "false")
            << ",\"team_policy\":\"" << tpol << "\",\"grem_policy\":\"" << gpol
            << "\",\"team_sims\":" << team_sims << ",\"grem_sims\":" << grem_sims
            << ",\"seed_start\":" << seed_start << ",\"total_chores\":" << int(tc_n)
            << ",\"games\":" << count << ",\"team_wins\":" << tw << ",\"gremlin_wins\":" << (count - tw)
            << ",\"team_win_rate\":" << (tw * inv) << ",\"gremlin_win_rate\":" << ((count - tw) * inv)
            << ",\"loss_shabbat_clock\":" << l_clk << ",\"loss_total_balagan\":" << l_bal
            << ",\"balagan_share_of_grem_wins\":" << ((count - tw) > 0 ? (double(l_bal) / (count - tw)) : 0.0)
            << ",\"avg_rounds\":" << (sr * inv) << ",\"avg_missions_done\":" << (sd_sum * inv)
            << ",\"avg_blocked_end\":" << (sblk * inv)
            << ",\"avg_handoffs\":" << (sho * inv) << ",\"avg_abba_guards\":" << (sgd * inv)
            << ",\"by_gremlin\":{";
        for (int h = 0; h < 4; ++h) {
            double wr = bn[h] ? double(bw[h]) / bn[h] : 0.0;
            ofs << (h ? "," : "") << "\"" << SEAT_ORDER[h] << "\":{\"games\":" << bn[h]
                << ",\"team_wins\":" << bw[h] << ",\"team_win_rate\":" << wr << "}";
        }
        ofs << "},\"rows\":[";
        for (int i = 0; i < count; ++i) {
            const auto& r = rows[i];
            ofs << (i ? "," : "") << "{\"seed\":" << (seed_start + i)
                << ",\"gremlin\":\"" << SEAT_ORDER[r.grem] << "\",\"team_won\":" << (r.tw ? "true" : "false")
                << ",\"rounds\":" << int(r.rounds) << ",\"done\":" << int(r.done)
                << ",\"blocked\":" << int(r.blk) << ",\"loss\":\""
                << (r.loss == GLoss::SHABBAT_CLOCK ? "SHABBAT_CLOCK" : (r.loss == GLoss::TOTAL_BALAGAN ? "TOTAL_BALAGAN" : "NONE")) << "\"}";
        }
        ofs << "],\"elapsed_sec\":" << el << "}\n";
    }
    std::cout << "[GAZ-EVAL " << lbl << " " << int(tc_n) << "M " << tpol << "(" << team_sims << ")/" << gpol << "(" << grem_sims << ")] "
              << "Team=" << tw << "/" << count << " (" << std::fixed << std::setprecision(1) << (100.0 * tw * inv) << "%) "
              << "clk=" << l_clk << " bal=" << l_bal
              << " avgR=" << std::setprecision(2) << (sr * inv)
              << " done=" << (sd_sum * inv)
              << " ho=" << (sho * inv)
              << " [AB=" << bw[0] << "/" << bn[0] << " NA=" << bw[1] << "/" << bn[1]
              << " MO=" << bw[2] << "/" << bn[2] << " ME=" << bw[3] << "/" << bn[3]
              << "] " << std::setprecision(1) << el << "s\n" << std::flush;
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
    for (int i = 0; i < 9; ++i) os << (i ? " " : "") << int(s.room_ids[i]); os << "\n";
    for (int i = 0; i < 9; ++i) os << (i ? " " : "") << int(s.room_zones[i]); os << "\n";
    for (int i = 0; i < 4; ++i) os << (i ? " " : "") << int(s.helper_pos[i]); os << "\n";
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
        for (uint8_t sl = 0; sl < 9; ++sl) {
            uint8_t rz = o.room_zones[sl];
            if (rz == z1 || int8_t(rz) == z2) std::cout << "  play " << int(ci) << " " << int(sl) << "  (" << zlab(rz) << " " << rslab(get_room_state(o.rooms_mask, sl)) << ")\n";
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
        int tc_cap = int((ci + 1) * 8), gc_cap = int((ci + 1) * 8);
        for (int g = 0; g < 80; ++g) {
            GremState s = create_initial(7, uint32_t(12000 + ci * 500 + g), int8_t(g % 4), cfgs[ci]);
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
                    SearchCfg sc{}; sc.simulations = 60;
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
                    SearchCfg sc{}; sc.simulations = 60;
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
    std::cout << "[PASS] 400/400 72-card conservation (5 configs) + " << ti << "/40 Team + " << gi_chk << "/40 Gremlin multi-ply IS-MCTS zero-cheating checks\n";

    // Finite-difference gradient checks on all 4 networks!
    GremState s = create_initial(6, 7777, 0, cfgs[0]);
    TeamCanon tc; apply_team_action(s, tc, TA_END); apply_team_action(s, tc, TA_END);
    TeamObs to = to_team_obs(s); ObsFeat tf; fill_team_feat(to, tf);
    Vec<uint8_t, 40> ta; Mask73 tm; get_team_actions(s, tc, ta, &tm);
    float tpi[TEAM_ACTS]{}; for (uint8_t i = 0; i < ta.sz; ++i) tpi[ta.d[i]] = 1.0f / ta.sz;
    apply_team_action(s, tc, TA_END);
    GremObs go = to_grem_obs(s); ObsFeat gf; fill_grem_feat(go, gf);
    Vec<uint8_t, 27> ga; get_grem_actions(s, ga);
    float gpi[27]{}; for (uint8_t i = 0; i < ga.sz; ++i) gpi[i] = 1.0f / ga.sz;

    constexpr float EPS = 1e-3f;
    auto check_grad = [&](const char* name, std::vector<float>& params, auto fn) {
        std::vector<float> grad(params.size(), 0.0f);
        fn(grad.data());
        double max_err = 0.0;
        FastRng gr(9191ULL);
        for (int k = 0; k < 48; ++k) {
            size_t idx = gr.next_below(static_cast<uint32_t>(params.size()));
            float orig = params[idx];
            params[idx] = orig + EPS; std::vector<float> d1(params.size(), 0.0f); float lp = fn(d1.data());
            params[idx] = orig - EPS; std::vector<float> d2(params.size(), 0.0f); float lm = fn(d2.data());
            params[idx] = orig;
            double fd = (double(lp) - double(lm)) / (2.0 * EPS);
            double err = std::abs(fd - double(grad[idx]));
            if (err > max_err) max_err = err;
        }
        if (max_err > 1e-2) { std::cerr << "FAIL gradcheck " << name << ": max_err=" << max_err << "\n"; std::exit(1); }
        std::cout << "[PASS] gradcheck " << name << " (params=" << params.size() << ", max_err=" << max_err << ")\n";
    };
    check_grad("TeamValNet", model.team_v.params, [&](float* g) { return model.team_v.forward_backward(tf, 1.0f, g); });
    check_grad("TeamPolNet", model.team_p.params, [&](float* g) { return model.team_p.forward_backward(tf, tm, tpi, g); });
    check_grad("GremValNet", model.grem_v.params, [&](float* g) { return model.grem_v.forward_backward(gf, 0.0f, g); });
    check_grad("GremPolNet", model.grem_p.params, [&](float* g) { return model.grem_p.forward_backward(gf, go.gremlin_hand, ga, gpi, g); });

    // Save/load + export JSON roundtrip
    if (!model.save("/tmp/gaz_rt.bin")) { std::cerr << "FAIL save\n"; std::exit(1); }
    GremAZModel m2;
    if (!m2.load("/tmp/gaz_rt.bin") || !m2.export_json("/tmp/gaz_rt.json")) { std::cerr << "FAIL load/export\n"; std::exit(1); }
    if (std::abs(model.team_v.eval(tf) - m2.team_v.eval(tf)) > 1e-6f) { std::cerr << "FAIL roundtrip mismatch\n"; std::exit(1); }
    std::remove("/tmp/gaz_rt.bin"); std::remove("/tmp/gaz_rt.json");

    // Speed check
    auto ts0 = std::chrono::steady_clock::now();
    SearchCfg sc{}; sc.simulations = 300;
    mcts.search_team(to, tc, &model, sc, rng);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ts0).count();
    std::cout << "[PASS] save/load/export-json verified; 300-sim multi-ply IS-MCTS speed: " << std::fixed << std::setprecision(2) << ms << " ms/step (1 core)\n";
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

}  // namespace shabbat::gaz

int main(int argc, char** argv) {
    using namespace shabbat::gaz;
    if (argc >= 2 && std::string(argv[1]) == "--test") { run_tests(); return 0; }
    if (argc >= 2 && std::string(argv[1]) == "--export-json") {
        std::string mp, out;
        for (int i = 2; i + 1 < argc; ++i) {
            std::string a = argv[i];
            if (a == "--model") mp = argv[++i];
            else if (a == "--out") out = argv[++i];
        }
        GremAZModel m;
        if (!m.load(mp) || !m.export_json(out)) { std::cerr << "Export failed\n"; return 1; }
        std::cout << "Exported " << out << "\n"; return 0;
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
