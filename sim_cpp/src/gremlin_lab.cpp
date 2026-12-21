// Standalone RADICAL #15 Lab: The Friday Balagan Gremlin! (Random Gremlin 1-versus-3)
// Randomly selects 1 of the 4 Helpers each game to be the chaotic Balagan Gremlin.
// Strict two-sided zero-cheating firewall: TeamObs never sees Gremlin hand/decks;
// GremObs never sees Mission/Tool decks.
// Build: make -C sim_cpp build/shabbat_gremlin_lab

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
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "cards.hpp"
#include "json_min.hpp"
#include "prng.hpp"

namespace shabbat::gremlin {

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
// 0..8: Move, 9..17: IC pick, 18: IC ok, 19: Tidy, 20: TeamChore, 21..24: PU(ez), 25: Deliver,
// 26..29: Snack(mate), 30: Aviel, 31: EndTurn, 32..40: SnackLure(slot), 41..56: Give, 57..72: Take
constexpr uint8_t TA_MOVE = 0, TA_IC = 9, TA_IC_OK = 18, TA_TIDY = 19, TA_TEAM = 20;
constexpr uint8_t TA_PU = 21, TA_DEL = 25, TA_SNACK = 26, TA_AVIEL = 30, TA_END = 31;
constexpr uint8_t TA_LURE = 32, TA_GIVE = 41, TA_TAKE = 57;

constexpr uint8_t GREM_ACTS = 27;  // card_idx (0..2) * 9 + target_slot (0..8)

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
    uint8_t rhythm = 2;        // 0=raw (T0,G,T1,G,T2,G), 1=inter2 (T0,G,T1,T2,G), 2=end2 (T0,T1,T2,G,G)
    uint8_t balagan_limit = 4; // 4 or 5 Blocked rooms triggers Total Balagan
    uint8_t clock_len = 6;     // 6 or 7 Clock cards
    uint8_t start_tools = 2;   // 2 or 3 face-up Tools at start
    bool box_aviel = true;     // true = exact printed one-time Cousin Aviel (box after shield absorbs clock)
    bool allow_lure = false;   // false = exact printed Team actions only (drop Snack Lure)
    bool operator==(const GremConfig& o) const noexcept = default;
};

static const char* rhythm_name(uint8_t r) noexcept {
    return (r == 2) ? "end2" : ((r == 1) ? "inter2" : "raw");
}
static uint8_t parse_rhythm(const std::string& s) noexcept {
    if (s == "end2") return 2;
    if (s == "inter2") return 1;
    return 0;
}
static GremConfig config_from_mode(const std::string& m) noexcept {
    if (m == "balanced") return GremConfig{1, 5, 6, 2, false, true};
    if (m == "balanced4") return GremConfig{1, 4, 6, 2, false, true};
    if (m == "end2_clean") return GremConfig{2, 4, 6, 2, true, false};
    return GremConfig{0, 4, 6, 2, false, true};  // raw
}

struct GremState {
    uint32_t seed = 1;
    uint8_t total_chores = 9;
    GremConfig cfg{};
    uint8_t gremlin_helper = 0;  // 0..3 randomly selected each game!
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

    uint16_t lures_used = 0, abba_guards = 0;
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
    uint8_t total_chores = 9, gremlin_helper = 0, step_in_round = 0, round_num = 1;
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
    uint8_t tool_deck_sz = 0;
    uint8_t boxed_tools_sz = 0;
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
    uint8_t total_chores = 9, gremlin_helper = 0, step_in_round = 0, round_num = 1;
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
    cfg.clock_len = static_cast<uint8_t>(std::clamp<int>(cfg.clock_len, 5, 8));
    cfg.start_tools = static_cast<uint8_t>(std::clamp<int>(cfg.start_tools, 2, 3));
    cfg.balagan_limit = static_cast<uint8_t>(std::clamp<int>(cfg.balagan_limit, 4, 5));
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
        if (s.clock_shields.sz < o.clock_shields_sz) {
            s.clock_shields.push(t);
            used_t |= 1u << t;
        } else if (s.boxed_tools.sz < o.boxed_tools_sz) {
            s.boxed_tools.push(t);
            used_t |= 1u << t;
        }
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
    uint8_t act = s.active_helper;
    uint8_t sl = s.helper_pos[act];
    uint8_t rz = s.room_zones[sl];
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
    uint8_t steps_per_round = (s.cfg.rhythm == 0) ? 6 : 5;
    uint8_t balagan_limit = s.cfg.balagan_limit;
    if (s.step_in_round >= steps_per_round) {
        if (trigger_clock(s)) return;
        if (count_blocked_rooms(s.rooms_mask) >= balagan_limit) {
            s.phase = GPhase::GREMLIN_WIN;
            s.loss = GLoss::TOTAL_BALAGAN;
            return;
        }
        ++s.round_num;
        s.step_in_round = 0;
    }
    if (s.cfg.rhythm == 2) {
        // end2: T0 -> T1 -> T2 -> G -> G -> Clock
        if (s.step_in_round == 3 || s.step_in_round == 4) {
            s.phase = GPhase::GREMLIN_TURN;
        } else {
            s.active_helper = s.team_order[s.step_in_round];
            s.actions_rem = 2;
            s.mommy_free_used = false;
            s.phase = GPhase::TEAM_TURN;
        }
    } else if (s.cfg.rhythm == 1) {
        // inter2: T0 -> G -> T1 -> T2 -> G -> Clock
        if (s.step_in_round == 1 || s.step_in_round == 4) {
            s.phase = GPhase::GREMLIN_TURN;
        } else {
            uint8_t ti = (s.step_in_round == 0) ? 0 : ((s.step_in_round == 2) ? 1 : 2);
            s.active_helper = s.team_order[ti];
            s.actions_rem = 2;
            s.mommy_free_used = false;
            s.phase = GPhase::TEAM_TURN;
        }
    } else {
        // raw: T0 -> G -> T1 -> G -> T2 -> G -> Clock
        if (s.step_in_round % 2 == 1) {
            s.phase = GPhase::GREMLIN_TURN;
        } else {
            s.active_helper = s.team_order[s.step_in_round / 2];
            s.actions_rem = 2;
            s.mommy_free_used = false;
            s.phase = GPhase::TEAM_TURN;
        }
    }
}

static void finish_team_step(GremState& s, TeamCanon& canon) noexcept {
    while (s.chore_row.sz < 4 && !s.chore_deck.empty()) s.chore_row.push(s.chore_deck.pop_front());
    if (s.done_chores.sz >= s.total_chores) { s.phase = GPhase::TEAM_WIN; return; }
    s.phase = GPhase::TEAM_TURN;
    s.ic_pick1 = -1;
    if (s.actions_rem == 0) {
        // Allow Mommy free errand if available
        uint8_t act = s.active_helper;
        uint8_t sl = s.helper_pos[act];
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
    uint8_t rst = get_room_state(s.rooms_mask, sl);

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
        flip_one_tool(s);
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
        canon.prev_move = -1; canon.did_ho = true; canon.last_ho = static_cast<int8_t>(c16);
        finish_team_step(s, canon); return true;
    }
    (void)rst;
    return false;
}

static void hit_slot_as_gremlin(GremState& s, uint8_t sl) noexcept {
    uint8_t cur = get_room_state(s.rooms_mask, sl);
    if (cur == ROOM_CLEAR) { s.rooms_mask = set_room_state(s.rooms_mask, sl, ROOM_CLUTTERED); }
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

// Fast heuristic baselines for Gen-0 warmstart & blind rollout evaluation
static uint8_t team_heuristic(const GremState& s, const TeamCanon& canon) noexcept {
    Vec<uint8_t, 40> acts;
    Mask73 m;
    get_team_actions(s, canon, acts, &m);
    if (s.phase == GPhase::TEAM_IC2) {
        int best_sc = -1;
        uint8_t best_a = TA_IC_OK;
        for (uint8_t i = 0; i < acts.sz; ++i) {
            if (acts.d[i] < TA_IC || acts.d[i] >= TA_IC + 9) continue;
            uint8_t r = static_cast<uint8_t>(acts.d[i] - TA_IC);
            uint8_t rz = s.room_zones[r];
            int sc = (r == s.helper_pos[s.active_helper] ? 3 : 0);
            for (uint8_t j = 0; j < s.chore_row.sz; ++j) if (CHORE_START_ZONE[s.chore_row.d[j]] == rz) sc += 2;
            for (int h = 0; h < 4; ++h) if (h != s.gremlin_helper) {
                for (uint8_t j = 0; j < s.carried[h].sz; ++j) if (CHORE_END_ZONE[s.carried[h].d[j]] == static_cast<int8_t>(rz)) sc += 2;
            }
            if (sc > best_sc) { best_sc = sc; best_a = acts.d[i]; }
        }
        return best_a;
    }
    uint8_t act = s.active_helper;
    uint8_t sl = s.helper_pos[act];
    uint8_t rz = s.room_zones[sl];
    uint8_t rst = get_room_state(s.rooms_mask, sl);
    uint8_t n_blk = count_blocked_rooms(s.rooms_mask);
    uint8_t n_clut = count_cluttered_rooms(s.rooms_mask);
    uint8_t bal_lim = s.cfg.balagan_limit;

    if (m.test(TA_DEL)) return TA_DEL;
    if (m.test(TA_TEAM)) return TA_TEAM;
    // Emergency unblock if Total Balagan is dangerously close
    if (m.test(TA_TIDY) && rst == ROOM_BLOCKED && n_blk + 1 >= bal_lim) return TA_TIDY;
    // Play Cousin Aviel proactively to buy rounds against Shabbat Clock
    if (m.test(TA_AVIEL) && s.clock_rem() <= 3 && s.clock_shields.sz == 0) return TA_AVIEL;
    // Play Ice Coffee when 2+ cluttered rooms (or 1+ cluttered while 2+ blocked)
    if (ready_tc(s, TOOL_ICE_COFFEE) > 0 && (n_clut >= 2 || (n_clut >= 1 && n_blk >= 2))) {
        int best_sc = -1;
        uint8_t best_ic = TA_END;
        for (uint8_t r = 0; r < 9; ++r) {
            if (!m.test(static_cast<uint8_t>(TA_IC + r))) continue;
            uint8_t z = s.room_zones[r];
            int sc = (r == sl ? 4 : 0);
            for (uint8_t j = 0; j < s.chore_row.sz; ++j) if (CHORE_START_ZONE[s.chore_row.d[j]] == z) sc += 2;
            if (sc > best_sc) { best_sc = sc; best_ic = static_cast<uint8_t>(TA_IC + r); }
        }
        if (best_ic != TA_END) return best_ic;
    }
    // Use Snack Summons to pull a teammate for an immediate Team Chore or Blocked tidy
    if (ready_tc(s, TOOL_SNACK_SUMMONS) > 0 && s.actions_rem >= 2) {
        bool want_tc = false;
        if (rst == ROOM_CLEAR) {
            for (uint8_t i = 0; i < s.chore_row.sz; ++i) {
                if (!CHORE_IS_ERRAND[s.chore_row.d[i]] && CHORE_START_ZONE[s.chore_row.d[i]] == rz) want_tc = true;
            }
        }
        bool want_blk = (rst == ROOM_BLOCKED && act != HELPER_ABBA && n_blk >= 2);
        bool mate_here = false;
        for (uint8_t h = 0; h < 4; ++h) if (h != act && h != s.gremlin_helper && s.helper_pos[h] == sl) mate_here = true;
        if (!mate_here && (want_tc || want_blk)) {
            int best_h = -1;
            int best_pen = 999;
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

    // If Blocked count is high, steer toward a Blocked room (or Cluttered room to prevent flips)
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
    int best_sc = -1000;
    uint8_t best_a = acts.d[0];
    for (uint8_t i = 0; i < acts.sz; ++i) {
        uint8_t a = acts.d[i];
        uint8_t ci = a / 9, sl = a % 9;
        uint8_t card = s.gremlin_hand.d[ci];
        uint8_t st = get_room_state(s.rooms_mask, sl);
        int sc = 0;
        if (st == ROOM_CLUTTERED && !(s.gremlin_helper != HELPER_ABBA && s.helper_pos[HELPER_ABBA] == sl)) sc += 30;
        else if (st == ROOM_CLEAR) sc += 10;
        if (SLOW_KIND_BY_IDX[card - 10] == SLOW_DOUBLE_TROUBLE) sc += 14;
        if (card == TIME_FLIES_EVENT_CARD) sc += (s.clock_shields.sz == 0 && s.clock_rem() <= 2) ? 60 : -5;
        // Prefer hitting zones with active missions!
        for (uint8_t j = 0; j < s.chore_row.sz; ++j) if (CHORE_START_ZONE[s.chore_row.d[j]] == s.room_zones[sl]) sc += 5;
        if (sc > best_sc) { best_sc = sc; best_a = a; }
    }
    return best_a;
}

// Compact shared ValueNet (predicts P(Team Shabbat wins) strictly from observable features!)
constexpr int TF_DIM = 48;
constexpr int GF_DIM = 48;
constexpr int H_DIM = 32;

static void feat_team(const TeamObs& o, float out[TF_DIM]) noexcept {
    std::memset(out, 0, sizeof(float) * TF_DIM);
    int k = 0;
    float clk_norm = static_cast<float>(std::max<uint8_t>(1, o.cfg.clock_len));
    float bal_norm = static_cast<float>(std::max<uint8_t>(1, o.cfg.balagan_limit));
    for (uint8_t sl = 0; sl < 9; ++sl) {
        uint8_t st = get_room_state(o.rooms_mask, sl);
        out[k++] = static_cast<float>(st) * 0.5f;
    }
    for (uint8_t h = 0; h < 4; ++h) out[k++] = static_cast<float>(o.helper_pos[h]) / 8.0f;
    for (uint8_t h = 0; h < 4; ++h) out[k++] = (o.gremlin_helper == h) ? 1.0f : 0.0f;
    for (uint8_t h = 0; h < 4; ++h) out[k++] = (o.active_helper == h) ? 1.0f : 0.0f;
    out[k++] = static_cast<float>(o.done_sz) / std::max<uint8_t>(1, o.total_chores);
    out[k++] = static_cast<float>(o.clock_rem) / clk_norm;
    out[k++] = static_cast<float>(o.clock_shields_sz) * 0.33f;
    out[k++] = static_cast<float>(count_blocked_rooms(o.rooms_mask)) / bal_norm;
    out[k++] = static_cast<float>(count_cluttered_rooms(o.rooms_mask)) / 6.0f;
    out[k++] = static_cast<float>(o.actions_rem) * 0.5f;
    for (uint8_t t = 0; t < 3; ++t) {
        uint8_t cnt = 0;
        for (uint8_t i = 0; i < o.ready_tools.sz; ++i) if (TOOL_KIND_BY_IDX[o.ready_tools.d[i]] == t) ++cnt;
        out[k++] = static_cast<float>(cnt) * 0.33f;
    }
    out[k++] = static_cast<float>(o.tool_deck_sz) / 10.0f;
    out[k++] = static_cast<float>(o.gremlin_hand_sz) * 0.33f;
    out[k++] = static_cast<float>(o.gremlin_deck_sz) / 18.0f;
    out[k++] = static_cast<float>(o.boxed_slows_sz);
    uint8_t z_tc[4]{}, z_pu[4]{}, z_del[4]{};
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) {
        uint8_t c = o.chore_row.d[i];
        if (CHORE_IS_ERRAND[c]) ++z_pu[CHORE_START_ZONE[c]]; else ++z_tc[CHORE_START_ZONE[c]];
    }
    for (uint8_t h = 0; h < 4; ++h) for (uint8_t i = 0; i < o.carried[h].sz; ++i) ++z_del[CHORE_END_ZONE[o.carried[h].d[i]]];
    for (int z = 0; z < 4; ++z) out[k++] = static_cast<float>(z_tc[z] + z_pu[z] + z_del[z]) * 0.25f;
    for (int i = 0; i < 4 && k < TF_DIM; ++i) out[k++] = (o.room_zones[o.helper_pos[o.active_helper]] == i) ? 1.0f : 0.0f;
    if (k < TF_DIM) out[k++] = static_cast<float>(o.boxed_tools_sz) / 3.0f;
    if (k < TF_DIM) out[k++] = static_cast<float>(o.cfg.rhythm) * 0.5f;
    if (k < TF_DIM) out[k++] = static_cast<float>(o.cfg.balagan_limit) / 5.0f;
    if (k < TF_DIM) out[k++] = static_cast<float>(o.cfg.clock_len) / 7.0f;
    if (k < TF_DIM) out[k++] = o.cfg.box_aviel ? 1.0f : 0.0f;
    if (k < TF_DIM) out[k++] = o.cfg.allow_lure ? 1.0f : 0.0f;
}

static void feat_grem(const GremObs& o, float out[GF_DIM]) noexcept {
    std::memset(out, 0, sizeof(float) * GF_DIM);
    int k = 0;
    float clk_norm = static_cast<float>(std::max<uint8_t>(1, o.cfg.clock_len));
    float bal_norm = static_cast<float>(std::max<uint8_t>(1, o.cfg.balagan_limit));
    for (uint8_t sl = 0; sl < 9; ++sl) out[k++] = static_cast<float>(get_room_state(o.rooms_mask, sl)) * 0.5f;
    for (uint8_t h = 0; h < 4; ++h) out[k++] = static_cast<float>(o.helper_pos[h]) / 8.0f;
    for (uint8_t h = 0; h < 4; ++h) out[k++] = (o.gremlin_helper == h) ? 1.0f : 0.0f;
    out[k++] = static_cast<float>(o.done_sz) / std::max<uint8_t>(1, o.total_chores);
    out[k++] = static_cast<float>(o.clock_rem) / clk_norm;
    out[k++] = static_cast<float>(o.clock_shields_sz) * 0.33f;
    out[k++] = static_cast<float>(count_blocked_rooms(o.rooms_mask)) / bal_norm;
    out[k++] = static_cast<float>(count_cluttered_rooms(o.rooms_mask)) / 6.0f;
    for (int t = 0; t < 3; ++t) out[k++] = static_cast<float>(o.ready_tool_counts[t]) * 0.33f;
    // Hand zone pressure (4) + double/TF flags (2)
    uint8_t hz[4]{}; int hd = 0, htf = 0;
    for (uint8_t i = 0; i < o.gremlin_hand.sz; ++i) {
        uint8_t c = o.gremlin_hand.d[i];
        uint8_t sidx = static_cast<uint8_t>(c - 10);
        ++hz[SLOW_ZONE1_BY_IDX[sidx]];
        if (SLOW_KIND_BY_IDX[sidx] == SLOW_DOUBLE_TROUBLE) { ++hz[SLOW_ZONE2_BY_IDX[sidx]]; ++hd; }
        if (SLOW_KIND_BY_IDX[sidx] == SLOW_TIME_FLIES) ++htf;
    }
    for (int z = 0; z < 4; ++z) out[k++] = static_cast<float>(hz[z]) * 0.5f;
    out[k++] = static_cast<float>(hd) * 0.5f;
    out[k++] = static_cast<float>(htf);
    out[k++] = static_cast<float>(o.step_in_round) * 0.2f;
    out[k++] = static_cast<float>(o.boxed_slows_sz);
    if (k < GF_DIM) out[k++] = static_cast<float>(o.boxed_tools_sz) / 3.0f;
    if (k < GF_DIM) out[k++] = static_cast<float>(o.cfg.rhythm) * 0.5f;
    if (k < GF_DIM) out[k++] = static_cast<float>(o.cfg.balagan_limit) / 5.0f;
    if (k < GF_DIM) out[k++] = static_cast<float>(o.cfg.clock_len) / 7.0f;
    if (k < GF_DIM) out[k++] = o.cfg.box_aviel ? 1.0f : 0.0f;
    if (k < GF_DIM) out[k++] = o.cfg.allow_lure ? 1.0f : 0.0f;
}

static float team_progress(const GremState& s) noexcept {
    uint8_t carried = 0;
    for (int h = 0; h < 4; ++h) if (h != s.gremlin_helper) carried += s.carried[h].sz;
    float tot = static_cast<float>(std::max<uint8_t>(1, s.total_chores));
    float blk_cap = static_cast<float>(std::max<uint8_t>(1, s.cfg.balagan_limit));
    float clk_cap = static_cast<float>(std::max<uint8_t>(1, s.cfg.clock_len));
    float p = 0.10f + 0.65f * (static_cast<float>(s.done_chores.sz) / tot)
            + 0.12f * (static_cast<float>(carried) / tot)
            - 0.18f * (static_cast<float>(count_blocked_rooms(s.rooms_mask)) / blk_cap)
            - 0.04f * (static_cast<float>(count_cluttered_rooms(s.rooms_mask)) / 6.0f)
            + 0.10f * (static_cast<float>(s.clock_rem() + s.clock_shields.sz) / clk_cap);
    return std::clamp(p, 0.02f, 0.98f);
}

struct TinyValNet {
    int in_dim = TF_DIM;
    std::vector<float> p;  // W1[H*IN], B1[H], W2[H], B2[1]
    void init(int dim, FastRng& rng) {
        in_dim = dim;
        p.assign(static_cast<size_t>(H_DIM * dim + H_DIM + H_DIM + 1), 0.0f);
        float s1 = std::sqrt(2.0f / static_cast<float>(dim));
        for (int i = 0; i < H_DIM * dim; ++i) p[static_cast<size_t>(i)] = (rng.next_float() * 2.0f - 1.0f) * s1;
        int w2 = H_DIM * dim + H_DIM;
        for (int i = 0; i < H_DIM; ++i) p[static_cast<size_t>(w2 + i)] = (rng.next_float() * 2.0f - 1.0f) * 0.1f;
    }
    float eval(const float* x, float* grads = nullptr, float target = 0.0f) const noexcept {
        float h[H_DIM]{};
        int b1 = H_DIM * in_dim, w2 = b1 + H_DIM, b2 = w2 + H_DIM;
        for (int j = 0; j < H_DIM; ++j) {
            float a = p[static_cast<size_t>(b1 + j)];
            for (int i = 0; i < in_dim; ++i) a += x[i] * p[static_cast<size_t>(j * in_dim + i)];
            h[j] = a > 0.0f ? a : 0.0f;
        }
        float l = p[static_cast<size_t>(b2)];
        for (int j = 0; j < H_DIM; ++j) l += h[j] * p[static_cast<size_t>(w2 + j)];
        float pr = 1.0f / (1.0f + std::exp(-std::clamp(l, -20.0f, 20.0f)));
        if (!grads) return pr;
        float dl = pr - target;
        grads[b2] += dl;
        for (int j = 0; j < H_DIM; ++j) {
            grads[w2 + j] += dl * h[j];
            if (h[j] <= 0.0f) continue;
            float dh = dl * p[static_cast<size_t>(w2 + j)];
            grads[b1 + j] += dh;
            for (int i = 0; i < in_dim; ++i) grads[j * in_dim + i] += dh * x[i];
        }
        float pt = std::clamp(pr, 1e-6f, 1.0f - 1e-6f);
        return -(target * std::log(pt) + (1.0f - target) * std::log(1.0f - pt));
    }
};

struct GremModels {
    TinyValNet team_v, grem_v;
    bool use_blend = true;
    void init(uint64_t seed) { FastRng rng(seed); team_v.init(TF_DIM, rng); grem_v.init(GF_DIM, rng); use_blend = true; }
    bool save(const std::string& path) const {
        std::ofstream ofs(path, std::ios::binary);
        if (!ofs) return false;
        uint32_t hdr[4] = {0x4752454Du, use_blend ? 2u : 1u, static_cast<uint32_t>(team_v.p.size()), static_cast<uint32_t>(grem_v.p.size())};
        ofs.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
        ofs.write(reinterpret_cast<const char*>(team_v.p.data()), static_cast<std::streamsize>(team_v.p.size() * 4));
        ofs.write(reinterpret_cast<const char*>(grem_v.p.data()), static_cast<std::streamsize>(grem_v.p.size() * 4));
        return ofs.good();
    }
    bool load(const std::string& path) {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs) return false;
        uint32_t hdr[4]{};
        ifs.read(reinterpret_cast<char*>(hdr), sizeof(hdr));
        if (hdr[0] != 0x4752454Du) return false;
        use_blend = (hdr[1] == 2u);
        team_v.in_dim = TF_DIM; grem_v.in_dim = GF_DIM;
        team_v.p.resize(hdr[2]); grem_v.p.resize(hdr[3]);
        ifs.read(reinterpret_cast<char*>(team_v.p.data()), static_cast<std::streamsize>(hdr[2] * 4));
        ifs.read(reinterpret_cast<char*>(grem_v.p.data()), static_cast<std::streamsize>(hdr[3] * 4));
        return ifs.good();
    }
};

static uint8_t team_search(const TeamObs& obs, const TeamCanon& canon, const GremModels* m, int sims, FastRng& rng, bool force_blend = false) noexcept {
    GremState rdet = det_from_team(obs, rng);
    Vec<uint8_t, 40> acts;
    get_team_actions(rdet, canon, acts);
    if (acts.sz <= 1) return acts.empty() ? TA_END : acts.d[0];
    std::vector<float> w(acts.sz, 0.0f);
    std::vector<uint32_t> n(acts.sz, 0);
    bool blend = force_blend || (m && m->use_blend);
    for (int sim = 0; sim < sims; ++sim) {
        uint8_t idx = (sim < acts.sz) ? static_cast<uint8_t>(sim) : 0;
        if (sim >= acts.sz) {
            float lsn = std::sqrt(std::log(static_cast<float>(sim + 1)));
            float bs = -1e30f;
            for (uint8_t i = 0; i < acts.sz; ++i) {
                float ucb = w[i] / static_cast<float>(n[i]) + 0.7f * lsn / std::sqrt(static_cast<float>(n[i]));
                if (ucb > bs) { bs = ucb; idx = i; }
            }
        }
        GremState d = det_from_team(obs, rng);
        TeamCanon tc = canon;
        apply_team_action(d, tc, acts.d[idx]);
        float val = 0.5f;
        if (d.phase == GPhase::TEAM_WIN) val = 1.0f;
        else if (d.phase == GPhase::GREMLIN_WIN) val = 0.0f;
        else if (m) {
            // Short 6-step heuristic look-ahead so team sees immediate Gremlin threats & combos
            for (int k = 0; k < 6 && d.phase != GPhase::TEAM_WIN && d.phase != GPhase::GREMLIN_WIN; ++k) {
                if (d.phase == GPhase::GREMLIN_TURN) apply_grem_action(d, grem_heuristic(d));
                else apply_team_action(d, tc, team_heuristic(d, tc));
            }
            if (d.phase == GPhase::TEAM_WIN) val = 1.0f;
            else if (d.phase == GPhase::GREMLIN_WIN) val = 0.0f;
            else {
                float f[TF_DIM]; feat_team(to_team_obs(d), f);
                float vnet = m->team_v.eval(f);
                val = blend ? (0.5f * vnet + 0.5f * team_progress(d)) : vnet;
            }
        } else {
            for (int k = 0; k < 24 && d.phase != GPhase::TEAM_WIN && d.phase != GPhase::GREMLIN_WIN; ++k) {
                if (d.phase == GPhase::GREMLIN_TURN) apply_grem_action(d, grem_heuristic(d));
                else apply_team_action(d, tc, team_heuristic(d, tc));
            }
            val = (d.phase == GPhase::TEAM_WIN) ? 1.0f : ((d.phase == GPhase::GREMLIN_WIN) ? 0.0f : team_progress(d));
        }
        ++n[idx]; w[idx] += val;
    }
    uint8_t best_a = acts.d[0]; uint32_t bn = 0; float bq = -1.0f;
    for (uint8_t i = 0; i < acts.sz; ++i) {
        float q = n[i] ? w[i] / n[i] : 0.0f;
        if (n[i] > bn || (n[i] == bn && q > bq)) { bn = n[i]; bq = q; best_a = acts.d[i]; }
    }
    return best_a;
}

static uint8_t grem_search(const GremObs& obs, const GremModels* m, int sims, FastRng& rng, bool force_blend = false) noexcept {
    // STRICT: constructs determinized state ONLY from GremObs!
    GremState base{};
    base.total_chores = obs.total_chores; base.cfg = obs.cfg; base.gremlin_helper = obs.gremlin_helper;
    base.step_in_round = obs.step_in_round; base.round_num = obs.round_num;
    base.phase = GPhase::GREMLIN_TURN; base.rooms_mask = obs.rooms_mask;
    std::memcpy(base.room_zones, obs.room_zones, 9);
    for (int h = 0; h < 4; ++h) { base.helper_pos[h] = obs.helper_pos[h]; base.carried[h] = obs.carried[h]; }
    base.chore_row = obs.chore_row;
    base.gremlin_hand = obs.gremlin_hand; base.gremlin_discard = obs.gremlin_discard;
    uint8_t afternoon_clocks = static_cast<uint8_t>(obs.cfg.clock_len - 1);
    for (uint8_t i = 0; i < afternoon_clocks; ++i) base.clock_row.push(i);
    base.clock_row.push(SHABBAT_BEGINS_CLOCK_IDX);
    for (uint8_t i = afternoon_clocks; i < 9; ++i) base.boxed_clocks.push(i);
    base.clock_flipped = static_cast<uint8_t>(obs.cfg.clock_len - obs.clock_rem);

    uint8_t kbase[3] = {0, 4, 7};
    uint16_t used_t = 0;
    for (uint8_t k = 0; k < 3; ++k) {
        for (uint8_t c = 0; c < obs.ready_tool_counts[k]; ++c) {
            uint8_t id = static_cast<uint8_t>(kbase[k] + c);
            base.ready_tools.push(id);
            used_t |= 1u << id;
        }
    }
    for (uint8_t t = 7; t <= 9; ++t) {
        if (used_t & (1u << t)) continue;
        if (base.clock_shields.sz < obs.clock_shields_sz) {
            base.clock_shields.push(t);
            used_t |= 1u << t;
        } else if (base.boxed_tools.sz < obs.boxed_tools_sz) {
            base.boxed_tools.push(t);
            used_t |= 1u << t;
        }
    }

    Vec<uint8_t, 27> acts;
    get_grem_actions(base, acts);
    if (acts.sz <= 1) return acts.empty() ? 0 : acts.d[0];
    std::vector<float> w(acts.sz, 0.0f);
    std::vector<uint32_t> n(acts.sz, 0);
    bool blend = force_blend || (m && m->use_blend);

    for (int sim = 0; sim < sims; ++sim) {
        uint8_t idx = (sim < acts.sz) ? static_cast<uint8_t>(sim) : 0;
        if (sim >= acts.sz) {
            float lsn = std::sqrt(std::log(static_cast<float>(sim + 1)));
            float bs = -1e30f;
            for (uint8_t i = 0; i < acts.sz; ++i) {
                float ucb = w[i] / static_cast<float>(n[i]) + 0.7f * lsn / std::sqrt(static_cast<float>(n[i]));
                if (ucb > bs) { bs = ucb; idx = i; }
            }
        }
        GremState d = base;
        d.seed = rng.next_u32() | 1u;
        // Sample unseen Tool deck cards cleanly from GremObs
        uint8_t ut[10], nt = 0;
        for (uint8_t t = 0; t < 10; ++t) if ((used_t & (1u << t)) == 0) ut[nt++] = t;
        rng.shuffle(ut, nt);
        for (uint8_t i = 0; i < nt; ++i) d.tool_deck.push(ut[i]);
        // Sample unseen Gremlin deck cards cleanly from GremObs
        uint32_t used_s = 0;
        for (uint8_t i = 0; i < d.gremlin_hand.sz; ++i) used_s |= 1u << (d.gremlin_hand.d[i] - 10);
        for (uint8_t i = 0; i < d.gremlin_discard.sz; ++i) used_s |= 1u << (d.gremlin_discard.d[i] - 10);
        if (obs.boxed_slows_sz > 0) { d.boxed_slows.push(TIME_FLIES_SLOW_IDX); used_s |= 1u << TIME_FLIES_SLOW_IDX; }
        uint8_t us[18], ns = 0;
        for (uint8_t i = 0; i < 18; ++i) if ((used_s & (1u << i)) == 0) us[ns++] = static_cast<uint8_t>(10 + i);
        rng.shuffle(us, ns);
        for (uint8_t i = 0; i < ns; ++i) d.gremlin_deck.push(us[i]);
        uint8_t ti_idx = 0;
        for (uint8_t h = 0; h < 4; ++h) if (h != d.gremlin_helper) d.team_order[ti_idx++] = h;
        for (uint8_t i = 0; i < obs.done_sz; ++i) d.done_chores.push(i);

        apply_grem_action(d, acts.d[idx]);
        float g_val = 0.5f;  // Gremlin maximizes P(Gremlin wins)!
        if (d.phase == GPhase::GREMLIN_WIN) g_val = 1.0f;
        else if (d.phase == GPhase::TEAM_WIN) g_val = 0.0f;
        else if (m) {
            TeamCanon tc;
            for (int k = 0; k < 6 && d.phase != GPhase::TEAM_WIN && d.phase != GPhase::GREMLIN_WIN; ++k) {
                if (d.phase == GPhase::GREMLIN_TURN) apply_grem_action(d, grem_heuristic(d));
                else apply_team_action(d, tc, team_heuristic(d, tc));
            }
            if (d.phase == GPhase::GREMLIN_WIN) g_val = 1.0f;
            else if (d.phase == GPhase::TEAM_WIN) g_val = 0.0f;
            else {
                float f[GF_DIM]; feat_grem(to_grem_obs(d), f);
                float gnet = m->grem_v.eval(f);
                g_val = blend ? (0.5f * gnet + 0.5f * (1.0f - team_progress(d))) : gnet;
            }
        } else {
            TeamCanon tc;
            for (int k = 0; k < 24 && d.phase != GPhase::TEAM_WIN && d.phase != GPhase::GREMLIN_WIN; ++k) {
                if (d.phase == GPhase::GREMLIN_TURN) apply_grem_action(d, grem_heuristic(d));
                else apply_team_action(d, tc, team_heuristic(d, tc));
            }
            g_val = (d.phase == GPhase::GREMLIN_WIN) ? 1.0f : ((d.phase == GPhase::TEAM_WIN) ? 0.0f : (1.0f - team_progress(d)));
        }
        ++n[idx]; w[idx] += g_val;
    }
    uint8_t best_a = acts.d[0]; uint32_t bn = 0; float bq = -1.0f;
    for (uint8_t i = 0; i < acts.sz; ++i) {
        float q = n[i] ? w[i] / n[i] : 0.0f;
        if (n[i] > bn || (n[i] == bn && q > bq)) { bn = n[i]; bq = q; best_a = acts.d[i]; }
    }
    return best_a;
}

static std::string cfg_label(const GremConfig& c) {
    std::ostringstream oss;
    oss << rhythm_name(c.rhythm) << "_b" << int(c.balagan_limit) << "_c" << int(c.clock_len)
        << "_t" << int(c.start_tools) << "_ba" << (c.box_aviel ? 1 : 0) << "_l" << (c.allow_lure ? 1 : 0);
    return oss.str();
}

static void run_tests() {
    FastRng rng(112233ULL);
    const std::array<GremConfig, 4> cfgs = {{
        {0, 4, 6, 2, false, true},  // raw
        {1, 4, 6, 2, false, true},  // inter2+4B
        {2, 4, 6, 2, true, false},  // end2+4B+6C+box_aviel+no_lure
        {2, 5, 7, 3, true, true},   // end2+5B+7C+3tools+box_aviel+allow_lure
    }};
    int ti = 0, gi_chk = 0;
    for (size_t ci = 0; ci < cfgs.size(); ++ci) {
        int t_cap = static_cast<int>((ci + 1) * 10);
        int g_cap = static_cast<int>((ci + 1) * 10);
        for (int g = 0; g < 100; ++g) {
            uint8_t tc_n = (cfgs[ci].clock_len >= 7) ? 8 : 7;
            GremState s = create_initial(tc_n, static_cast<uint32_t>(9000 + ci * 500 + g), static_cast<int8_t>(g % 4), cfgs[ci]);
            TeamCanon tc;
            std::string err;
            for (int st = 0; st < 200 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
                if (!verify_72(s, &err)) { std::cerr << "FAIL 72 (cfg=" << cfg_label(cfgs[ci]) << "): " << err << "\n"; std::exit(1); }
                if (s.phase == GPhase::TEAM_TURN && ti < t_cap && s.round_num >= 2) {
                    TeamObs o = to_team_obs(s);
                    GremState p = s;
                    rng.shuffle(p.gremlin_hand.d, p.gremlin_hand.sz);
                    rng.shuffle(p.gremlin_deck.d, p.gremlin_deck.sz);
                    rng.shuffle(p.chore_deck.d, p.chore_deck.sz);
                    rng.shuffle(p.tool_deck.d, p.tool_deck.sz);
                    p.seed ^= 0x13579BDFu;
                    TeamObs po = to_team_obs(p);
                    if (!(po == o)) { std::cerr << "FAIL TeamObs leak!\n"; std::exit(1); }
                    FastRng r1(444ULL + ti), r2(444ULL + ti);
                    if (team_search(o, tc, nullptr, 30, r1) != team_search(po, tc, nullptr, 30, r2)) {
                        std::cerr << "FAIL Team invariance!\n"; std::exit(1);
                    }
                    ++ti;
                }
                if (s.phase == GPhase::GREMLIN_TURN && gi_chk < g_cap && s.round_num >= 2) {
                    GremObs o = to_grem_obs(s);
                    GremState p = s;
                    rng.shuffle(p.gremlin_deck.d, p.gremlin_deck.sz);
                    rng.shuffle(p.chore_deck.d, p.chore_deck.sz);
                    rng.shuffle(p.tool_deck.d, p.tool_deck.sz);
                    p.seed ^= 0x2468ACE0u;
                    GremObs po = to_grem_obs(p);
                    if (!(po == o)) { std::cerr << "FAIL GremObs leak!\n"; std::exit(1); }
                    FastRng r1(555ULL + gi_chk), r2(555ULL + gi_chk);
                    if (grem_search(o, nullptr, 30, r1) != grem_search(po, nullptr, 30, r2)) {
                        std::cerr << "FAIL Gremlin invariance!\n"; std::exit(1);
                    }
                    ++gi_chk;
                }
                if (s.phase == GPhase::GREMLIN_TURN) apply_grem_action(s, grem_heuristic(s));
                else apply_team_action(s, tc, team_heuristic(s, tc));
            }
        }
    }
    std::cout << "[PASS] Random Balagan Gremlin verified (4 configs): 400/400 games 72-card conservation + "
              << ti << "/40 Team zero-cheating + " << gi_chk << "/40 Gremlin zero-cheating checks\n";
}

static void train(const std::string& out_path, int gens, int gpg, int threads, const GremConfig& cfg,
                  uint8_t min_m, uint8_t max_m) {
    GremModels m;
    m.init(778899ULL);
    struct TSample { float x[TF_DIM]; float z; };
    struct GSample { float x[GF_DIM]; float z; };
    std::vector<TSample> tbuf; std::vector<GSample> gbuf;
    std::ofstream log(out_path + ".train.json");
    std::vector<std::string> gl;
    bool use_blend = true;
    int span = std::max(1, static_cast<int>(max_m) - static_cast<int>(min_m) + 1);
    std::string lbl = cfg_label(cfg);

    for (int gen = 0; gen < gens; ++gen) {
        auto t0 = std::chrono::steady_clock::now();
        int ng = (gen == 0) ? 1200 : gpg;
        m.use_blend = use_blend;
        std::vector<std::vector<TSample>> tt(static_cast<size_t>(threads));
        std::vector<std::vector<GSample>> tg(static_cast<size_t>(threads));
        std::atomic<int> idx{0}, tw{0};
        std::vector<std::thread> ws;
        for (int t = 0; t < threads; ++t) {
            ws.emplace_back([&, t]() {
                FastRng rng(314159ULL + static_cast<uint64_t>(gen) * 1000 + t * 13);
                while (true) {
                    int gi = idx.fetch_add(1);
                    if (gi >= ng) break;
                    uint8_t tc_n = static_cast<uint8_t>(min_m + (gi % span));
                    GremState s = create_initial(tc_n, 2000000u + static_cast<uint32_t>(gen) * 20000u + gi, static_cast<int8_t>(gi % 4), cfg);
                    TeamCanon tc;
                    std::vector<TSample> ep_t; std::vector<GSample> ep_g;
                    for (int st = 0; st < 160 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
                        if (s.phase == GPhase::GREMLIN_TURN) {
                            GremObs go = to_grem_obs(s);
                            GSample gs{}; feat_grem(go, gs.x); ep_g.push_back(gs);
                            uint8_t ga = (gen == 0) ? grem_heuristic(s) : grem_search(go, &m, 40, rng, use_blend);
                            apply_grem_action(s, ga);
                        } else {
                            TeamObs to = to_team_obs(s);
                            TSample ts{}; feat_team(to, ts.x); ep_t.push_back(ts);
                            uint8_t ta = (gen == 0) ? team_heuristic(s, tc) : team_search(to, tc, &m, 64, rng, use_blend);
                            apply_team_action(s, tc, ta);
                        }
                    }
                    float zt = (s.phase == GPhase::TEAM_WIN) ? 1.0f : 0.0f;
                    float target_t = use_blend ? (0.5f * zt + 0.5f * team_progress(s)) : zt;
                    if (s.phase == GPhase::TEAM_WIN) tw.fetch_add(1);
                    for (auto& x : ep_t) x.z = target_t;
                    for (auto& x : ep_g) x.z = 1.0f - target_t;
                    tt[static_cast<size_t>(t)].insert(tt[static_cast<size_t>(t)].end(), ep_t.begin(), ep_t.end());
                    tg[static_cast<size_t>(t)].insert(tg[static_cast<size_t>(t)].end(), ep_g.begin(), ep_g.end());
                }
            });
        }
        for (auto& th : ws) th.join();
        if (gen == 1) { tbuf.clear(); gbuf.clear(); }
        for (auto& x : tt) tbuf.insert(tbuf.end(), x.begin(), x.end());
        for (auto& x : tg) gbuf.insert(gbuf.end(), x.begin(), x.end());
        if (tbuf.size() > 60000) tbuf.erase(tbuf.begin(), tbuf.begin() + static_cast<ptrdiff_t>(tbuf.size() - 60000));
        if (gbuf.size() > 40000) gbuf.erase(gbuf.begin(), gbuf.begin() + static_cast<ptrdiff_t>(gbuf.size() - 40000));

        // SGD updates
        FastRng sr(9999ULL + gen);
        std::vector<float> gt(m.team_v.p.size()), gg(m.grem_v.p.size());
        double tl = 0.0, gls = 0.0;
        for (int step = 0; step < 220; ++step) {
            std::fill(gt.begin(), gt.end(), 0.0f);
            std::fill(gg.begin(), gg.end(), 0.0f);
            for (int b = 0; b < 64; ++b) {
                const auto& s1 = tbuf[sr.next_below(static_cast<uint32_t>(tbuf.size()))];
                tl += m.team_v.eval(s1.x, gt.data(), s1.z);
                const auto& s2 = gbuf[sr.next_below(static_cast<uint32_t>(gbuf.size()))];
                gls += m.grem_v.eval(s2.x, gg.data(), s2.z);
            }
            for (size_t i = 0; i < gt.size(); ++i) m.team_v.p[i] -= 0.008f * (gt[i] / 64.0f);
            for (size_t i = 0; i < gg.size(); ++i) m.grem_v.p[i] -= 0.008f * (gg[i] / 64.0f);
        }
        double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        double twr = static_cast<double>(tw.load()) / ng;
        m.use_blend = use_blend;
        m.save(out_path);
        std::cout << "[Gremlin " << lbl << " Gen " << gen << "] team_wr="
                  << std::fixed << std::setprecision(3) << twr
                  << " blend=" << (use_blend ? "yes" : "no")
                  << " tloss=" << (tl / (220.0 * 64.0)) << " gloss=" << (gls / (220.0 * 64.0))
                  << " sec=" << std::setprecision(1) << el << "\n";
        std::ostringstream oss;
        oss << "{\"gen\":" << gen << ",\"team_wr\":" << twr << ",\"blend\":" << (use_blend ? "true" : "false")
            << ",\"elapsed_sec\":" << el << "}";
        gl.push_back(oss.str());
        use_blend = true;
    }
    log << "{\"ruleset\":\"random_balagan_gremlin\",\"config\":\"" << lbl
        << "\",\"rhythm\":\"" << rhythm_name(cfg.rhythm)
        << "\",\"balagan_limit\":" << int(cfg.balagan_limit)
        << ",\"clock_len\":" << int(cfg.clock_len)
        << ",\"start_tools\":" << int(cfg.start_tools)
        << ",\"box_aviel\":" << (cfg.box_aviel ? "true" : "false")
        << ",\"allow_lure\":" << (cfg.allow_lure ? "true" : "false")
        << ",\"min_missions\":" << int(min_m) << ",\"max_missions\":" << int(max_m)
        << ",\"generations\":[";
    for (size_t i = 0; i < gl.size(); ++i) log << (i ? "," : "") << gl[i];
    log << "]}\n";
}

static void eval(uint8_t tc_n, const GremModels* m, int team_sims, int grem_sims,
                 uint32_t seed_start, int count, int threads, const std::string& out_path,
                 const GremConfig& cfg, const std::string& team_policy, const std::string& grem_policy) {
    auto t0 = std::chrono::steady_clock::now();
    struct Row { bool tw; uint8_t grem, rounds, done, blk; GLoss loss; uint16_t lures; };
    std::vector<Row> rows(static_cast<size_t>(count));
    std::vector<std::thread> ws;
    bool team_ai = (team_policy != "casual");
    bool grem_ai = (grem_policy != "casual");
    for (int t = 0; t < threads; ++t) {
        ws.emplace_back([&, t]() {
            for (int gi = t; gi < count; gi += threads) {
                uint32_t sd = seed_start + static_cast<uint32_t>(gi);
                FastRng rng(70707ULL + sd * 19ULL);
                GremState s = create_initial(tc_n, sd, static_cast<int8_t>(gi % 4), cfg);
                TeamCanon tc;
                for (int st = 0; st < 200 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
                    if (s.phase == GPhase::GREMLIN_TURN) {
                        uint8_t ga = grem_ai ? grem_search(to_grem_obs(s), m, grem_sims, rng) : grem_heuristic(s);
                        apply_grem_action(s, ga);
                    } else {
                        uint8_t ta = team_ai ? team_search(to_team_obs(s), tc, m, team_sims, rng) : team_heuristic(s, tc);
                        apply_team_action(s, tc, ta);
                    }
                }
                rows[static_cast<size_t>(gi)] = {s.phase == GPhase::TEAM_WIN, s.gremlin_helper, s.round_num,
                                                 s.done_chores.sz, count_blocked_rooms(s.rooms_mask), s.loss, s.lures_used};
            }
        });
    }
    for (auto& th : ws) th.join();
    int tw = 0, l_clk = 0, l_bal = 0, bw[4]{}, bn[4]{};
    double sr = 0, sd_sum = 0, sl = 0;
    for (const auto& r : rows) {
        ++bn[r.grem];
        if (r.tw) { ++tw; ++bw[r.grem]; }
        else if (r.loss == GLoss::SHABBAT_CLOCK) ++l_clk;
        else if (r.loss == GLoss::TOTAL_BALAGAN) ++l_bal;
        sr += r.rounds; sd_sum += r.done; sl += r.lures;
    }
    double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double inv = 1.0 / std::max(1, count);
    std::string lbl = cfg_label(cfg);
    std::ofstream ofs(out_path);
    ofs << std::fixed << std::setprecision(4)
        << "{\"ruleset\":\"random_balagan_gremlin\",\"config\":\"" << lbl
        << "\",\"rhythm\":\"" << rhythm_name(cfg.rhythm)
        << "\",\"balagan_limit\":" << int(cfg.balagan_limit)
        << ",\"clock_len\":" << int(cfg.clock_len)
        << ",\"start_tools\":" << int(cfg.start_tools)
        << ",\"box_aviel\":" << (cfg.box_aviel ? "true" : "false")
        << ",\"allow_lure\":" << (cfg.allow_lure ? "true" : "false")
        << ",\"team_policy\":\"" << team_policy << "\",\"grem_policy\":\"" << grem_policy
        << "\",\"team_sims\":" << team_sims << ",\"grem_sims\":" << grem_sims
        << ",\"total_chores\":" << int(tc_n)
        << ",\"games\":" << count << ",\"team_wins\":" << tw << ",\"gremlin_wins\":" << (count - tw)
        << ",\"team_win_rate\":" << (tw * inv) << ",\"gremlin_win_rate\":" << ((count - tw) * inv)
        << ",\"loss_shabbat_clock\":" << l_clk << ",\"loss_total_balagan\":" << l_bal
        << ",\"avg_rounds\":" << (sr * inv) << ",\"avg_missions_done\":" << (sd_sum * inv)
        << ",\"avg_snack_lures\":" << (sl * inv)
        << ",\"by_gremlin\":{";
    for (int h = 0; h < 4; ++h) {
        double wr = bn[h] ? static_cast<double>(bw[h]) / bn[h] : 0.0;
        ofs << (h ? "," : "") << "\"" << SEAT_ORDER[h] << "\":{\"games\":" << bn[h]
            << ",\"team_wins\":" << bw[h] << ",\"team_win_rate\":" << wr << "}";
    }
    ofs << "},\"elapsed_sec\":" << el << "}\n";
    std::cout << "[Gremlin " << lbl << " " << int(tc_n) << "M " << team_policy << "/" << grem_policy
              << "] Team=" << tw << "/" << count
              << " (" << std::fixed << std::setprecision(1) << (100.0 * tw * inv) << "%) clk=" << l_clk
              << " balagan=" << l_bal << " lures=" << std::setprecision(2) << (sl * inv)
              << " avg_done=" << (sd_sum * inv)
              << " [ABBA=" << bw[0] << "/" << bn[0]
              << " NAEL=" << bw[1] << "/" << bn[1] << " MOMMY=" << bw[2] << "/" << bn[2]
              << " MEKIMI=" << bw[3] << "/" << bn[3] << "] sec=" << std::setprecision(1) << el << "\n";
}

struct PlaySession {
    uint8_t side = 0;  // 0=team, 1=gremlin, 2=pvp
    int team_sims = 120;
    int grem_sims = 80;
    uint32_t rng_step = 1;
    std::string model_path;
    GremState s{};
    TeamCanon canon{};
    std::vector<std::string> last_team_log;
    std::vector<std::string> last_grem_log;
};

template <typename T, uint8_t Cap>
static void write_vec(std::ostream& os, const Vec<T, Cap>& v) {
    os << static_cast<int>(v.sz);
    for (uint8_t i = 0; i < v.sz; ++i) os << " " << static_cast<int>(v.d[i]);
    os << "\n";
}

template <typename T, uint8_t Cap>
static bool read_vec(std::istream& is, Vec<T, Cap>& v) {
    int n = 0;
    if (!(is >> n) || n < 0 || n > static_cast<int>(Cap)) return false;
    v.clear();
    for (int i = 0; i < n; ++i) {
        int x = 0;
        if (!(is >> x)) return false;
        v.push(static_cast<T>(x));
    }
    return true;
}

static void write_str_vec(std::ostream& os, const std::vector<std::string>& v) {
    os << v.size() << "\n";
    for (const auto& s : v) os << s << "\n";
}

static void read_str_vec_opt(std::istream& is, std::vector<std::string>& v) {
    v.clear();
    size_t n = 0;
    if (!(is >> n)) return;
    std::string dummy;
    std::getline(is, dummy);
    for (size_t i = 0; i < n && i < 200; ++i) {
        std::string line;
        if (!std::getline(is, line)) break;
        v.push_back(line);
    }
}

static bool save_play_session(const std::string& path, const PlaySession& ps) {
    std::ofstream os(path);
    if (!os) return false;
    const GremState& s = ps.s;
    os << int(ps.side) << " " << ps.team_sims << " " << ps.grem_sims << " " << ps.rng_step << "\n";
    os << ps.model_path << "\n";
    os << s.seed << " " << int(s.total_chores) << " " << int(s.cfg.rhythm) << " " << int(s.cfg.balagan_limit)
       << " " << int(s.cfg.clock_len) << " " << int(s.cfg.start_tools) << " " << int(s.cfg.box_aviel)
       << " " << int(s.cfg.allow_lure) << "\n";
    os << int(s.gremlin_helper) << " " << int(s.team_order[0]) << " " << int(s.team_order[1]) << " "
       << int(s.team_order[2]) << " " << int(s.step_in_round) << " " << int(s.round_num) << " "
       << int(s.active_helper) << " " << int(s.actions_rem) << " " << int(s.mommy_free_used) << " "
       << int(s.ic_pick1) << " " << int(s.phase) << " " << int(s.loss) << "\n";
    os << s.rooms_mask << " " << int(s.clock_flipped) << " " << s.done_mask << " "
       << s.lures_used << " " << s.abba_guards << "\n";
    for (int i = 0; i < 9; ++i) os << (i ? " " : "") << int(s.room_ids[i]);
    os << "\n";
    for (int i = 0; i < 9; ++i) os << (i ? " " : "") << int(s.room_zones[i]);
    os << "\n";
    for (int i = 0; i < 4; ++i) os << (i ? " " : "") << int(s.helper_pos[i]);
    os << "\n";
    write_vec(os, s.boxed_rooms);
    for (int h = 0; h < 4; ++h) write_vec(os, s.carried[h]);
    write_vec(os, s.chore_row);
    write_vec(os, s.chore_deck);
    write_vec(os, s.done_chores);
    write_vec(os, s.boxed_chores);
    write_vec(os, s.clock_row);
    write_vec(os, s.boxed_clocks);
    write_vec(os, s.clock_shields);
    write_vec(os, s.ready_tools);
    write_vec(os, s.tool_deck);
    write_vec(os, s.tool_discard);
    write_vec(os, s.boxed_tools);
    write_vec(os, s.gremlin_hand);
    write_vec(os, s.gremlin_deck);
    write_vec(os, s.gremlin_discard);
    write_vec(os, s.boxed_slows);
    os << int(ps.canon.prev_move) << " " << int(ps.canon.did_ho) << " " << int(ps.canon.last_ho) << "\n";
    write_str_vec(os, ps.last_team_log);
    write_str_vec(os, ps.last_grem_log);
    return os.good();
}

static bool load_play_session(const std::string& path, PlaySession& ps) {
    std::ifstream is(path);
    if (!is) return false;
    int side = 0, tc = 0, rh = 0, bl = 0, cl = 0, st = 0, ba = 0, al = 0;
    if (!(is >> side >> ps.team_sims >> ps.grem_sims >> ps.rng_step)) return false;
    ps.side = static_cast<uint8_t>(side);
    std::string dummy;
    std::getline(is, dummy);
    std::getline(is, ps.model_path);
    GremState& s = ps.s;
    if (!(is >> s.seed >> tc >> rh >> bl >> cl >> st >> ba >> al)) return false;
    s.total_chores = static_cast<uint8_t>(tc);
    s.cfg = GremConfig{static_cast<uint8_t>(rh), static_cast<uint8_t>(bl), static_cast<uint8_t>(cl),
                       static_cast<uint8_t>(st), ba != 0, al != 0};
    int gh = 0, t0 = 0, t1 = 0, t2 = 0, sir = 0, rn = 0, ah = 0, ar = 0, mf = 0, icp = 0, ph = 0, ls = 0;
    if (!(is >> gh >> t0 >> t1 >> t2 >> sir >> rn >> ah >> ar >> mf >> icp >> ph >> ls)) return false;
    s.gremlin_helper = static_cast<uint8_t>(gh);
    s.team_order[0] = static_cast<uint8_t>(t0); s.team_order[1] = static_cast<uint8_t>(t1); s.team_order[2] = static_cast<uint8_t>(t2);
    s.step_in_round = static_cast<uint8_t>(sir); s.round_num = static_cast<uint8_t>(rn);
    s.active_helper = static_cast<uint8_t>(ah); s.actions_rem = static_cast<uint8_t>(ar);
    s.mommy_free_used = (mf != 0); s.ic_pick1 = static_cast<int8_t>(icp);
    s.phase = static_cast<GPhase>(ph); s.loss = static_cast<GLoss>(ls);
    int cfl = 0;
    if (!(is >> s.rooms_mask >> cfl >> s.done_mask >> s.lures_used >> s.abba_guards)) return false;
    s.clock_flipped = static_cast<uint8_t>(cfl);
    for (int i = 0; i < 9; ++i) { int x = 0; if (!(is >> x)) return false; s.room_ids[i] = static_cast<uint8_t>(x); }
    for (int i = 0; i < 9; ++i) { int x = 0; if (!(is >> x)) return false; s.room_zones[i] = static_cast<uint8_t>(x); }
    for (int i = 0; i < 4; ++i) { int x = 0; if (!(is >> x)) return false; s.helper_pos[i] = static_cast<uint8_t>(x); }
    if (!read_vec(is, s.boxed_rooms)) return false;
    for (int h = 0; h < 4; ++h) if (!read_vec(is, s.carried[h])) return false;
    if (!read_vec(is, s.chore_row) || !read_vec(is, s.chore_deck) || !read_vec(is, s.done_chores) ||
        !read_vec(is, s.boxed_chores) || !read_vec(is, s.clock_row) || !read_vec(is, s.boxed_clocks) ||
        !read_vec(is, s.clock_shields) || !read_vec(is, s.ready_tools) || !read_vec(is, s.tool_deck) ||
        !read_vec(is, s.tool_discard) || !read_vec(is, s.boxed_tools) || !read_vec(is, s.gremlin_hand) ||
        !read_vec(is, s.gremlin_deck) || !read_vec(is, s.gremlin_discard) || !read_vec(is, s.boxed_slows)) return false;
    int pm = -1, dh = 0, lh = -1;
    if (!(is >> pm >> dh >> lh)) return false;
    ps.canon.prev_move = static_cast<int8_t>(pm);
    ps.canon.did_ho = (dh != 0);
    ps.canon.last_ho = static_cast<int8_t>(lh);
    read_str_vec_opt(is, ps.last_team_log);
    read_str_vec_opt(is, ps.last_grem_log);
    return true;
}

static const char* zone_label(uint8_t z) noexcept {
    static const char* ZN[4] = {"Kitchen", "Downstairs", "Table", "Upstairs"};
    return (z < 4) ? ZN[z] : "?";
}
static const char* rstate_label(uint8_t st) noexcept {
    return (st == ROOM_BLOCKED) ? "BLOCKED" : ((st == ROOM_CLUTTERED) ? "CLUT" : "CLEAR");
}
static const char* tool_label(uint8_t tid) noexcept {
    uint8_t k = TOOL_KIND_BY_IDX[tid];
    return (k == TOOL_ICE_COFFEE) ? "IceCoffee" : ((k == TOOL_SNACK_SUMMONS) ? "SnackSummons" : "CousinAviel");
}
static std::string slow_label(uint8_t ec) {
    uint8_t sidx = static_cast<uint8_t>(ec - 10);
    uint8_t sk = SLOW_KIND_BY_IDX[sidx];
    if (sk == SLOW_TIME_FLIES) return std::string(SLOW_IDS[sidx]) + "[TIME_FLIES:+Clock+Kitchen]";
    if (sk == SLOW_DOUBLE_TROUBLE) {
        return std::string(SLOW_IDS[sidx]) + "[DOUBLE:" + zone_label(SLOW_ZONE1_BY_IDX[sidx]) + "+" +
               zone_label(static_cast<uint8_t>(SLOW_ZONE2_BY_IDX[sidx])) + "]";
    }
    return std::string(SLOW_IDS[sidx]) + "[SINGLE:" + zone_label(SLOW_ZONE1_BY_IDX[sidx]) + "]";
}
static std::string chore_label(uint8_t c) {
    if (CHORE_IS_ERRAND[c]) {
        return std::string(CHORE_IDS[c]) + "[ERRAND " + zone_label(CHORE_START_ZONE[c]) + "->" +
               zone_label(static_cast<uint8_t>(CHORE_END_ZONE[c])) + "]";
    }
    return std::string(CHORE_IDS[c]) + "[TEAM " + zone_label(CHORE_START_ZONE[c]) + "]";
}
static const char* gloss_name(GLoss g) noexcept {
    return (g == GLoss::SHABBAT_CLOCK) ? "SHABBAT_CLOCK" : ((g == GLoss::TOTAL_BALAGAN) ? "TOTAL_BALAGAN" : "NONE");
}

static std::string team_act_cmd(uint8_t a) {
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
    if (a >= TA_GIVE && a < TA_TAKE) {
        uint8_t c16 = static_cast<uint8_t>(a - TA_GIVE);
        return "give " + std::to_string(c16 >> 2) + " " + std::to_string(c16 & 3);
    }
    if (a >= TA_TAKE && a < TEAM_ACTS) {
        uint8_t c16 = static_cast<uint8_t>(a - TA_TAKE);
        return "take " + std::to_string(c16 >> 2) + " " + std::to_string(c16 & 3);
    }
    return "end";
}

static bool parse_team_cmd(const std::string& raw, uint8_t& out_a) {
    std::istringstream iss(raw);
    std::string kw;
    if (!(iss >> kw)) return false;
    int x = -1, y = -1;
    if (kw == "move" && (iss >> x) && x >= 0 && x < 9) { out_a = static_cast<uint8_t>(TA_MOVE + x); return true; }
    if (kw == "ic" && (iss >> x) && x >= 0 && x < 9) { out_a = static_cast<uint8_t>(TA_IC + x); return true; }
    if (kw == "ic_ok") { out_a = TA_IC_OK; return true; }
    if (kw == "tidy") { out_a = TA_TIDY; return true; }
    if (kw == "team") { out_a = TA_TEAM; return true; }
    if (kw == "pickup" && (iss >> x) && x >= 0 && x < 4) { out_a = static_cast<uint8_t>(TA_PU + x); return true; }
    if (kw == "deliver") { out_a = TA_DEL; return true; }
    if (kw == "snack" && (iss >> x) && x >= 0 && x < 4) { out_a = static_cast<uint8_t>(TA_SNACK + x); return true; }
    if (kw == "aviel") { out_a = TA_AVIEL; return true; }
    if (kw == "end") { out_a = TA_END; return true; }
    if (kw == "lure" && (iss >> x) && x >= 0 && x < 9) { out_a = static_cast<uint8_t>(TA_LURE + x); return true; }
    if (kw == "give" && (iss >> x >> y) && x >= 0 && x < 4 && y >= 0 && y < 4) {
        out_a = static_cast<uint8_t>(TA_GIVE + ((x << 2) | y));
        return true;
    }
    if (kw == "take" && (iss >> x >> y) && x >= 0 && x < 4 && y >= 0 && y < 4) {
        out_a = static_cast<uint8_t>(TA_TAKE + ((x << 2) | y));
        return true;
    }
    return false;
}

static bool parse_grem_cmd(const std::string& raw, uint8_t& out_a) {
    std::istringstream iss(raw);
    std::string kw;
    int ci = -1, sl = -1;
    if ((iss >> kw >> ci >> sl) && kw == "play" && ci >= 0 && ci < 3 && sl >= 0 && sl < 9) {
        out_a = static_cast<uint8_t>(ci * 9 + sl);
        return true;
    }
    return false;
}

static void print_board_grid(uint32_t rooms_mask, const uint8_t room_zones[9], const uint8_t helper_pos[4], uint8_t grem_h) {
    for (int r = 0; r < 3; ++r) {
        std::cout << "+---------------------------+---------------------------+---------------------------+\n";
        for (int line = 0; line < 3; ++line) {
            for (int c = 0; c < 3; ++c) {
                uint8_t sl = static_cast<uint8_t>(r * 3 + c);
                std::ostringstream cell;
                if (line == 0) {
                    cell << "[" << int(sl) << "] " << zone_label(room_zones[sl]) << " | " << rstate_label(get_room_state(rooms_mask, sl));
                } else if (line == 1) {
                    std::string hs;
                    for (uint8_t h = 0; h < 4; ++h) {
                        if (helper_pos[h] == sl) {
                            if (!hs.empty()) hs += ",";
                            hs += (h == grem_h) ? (std::string(SEAT_ORDER[h]) + "(G)") : std::string(SEAT_ORDER[h]);
                        }
                    }
                    cell << (hs.empty() ? "" : hs);
                } else {
                    cell << "";
                }
                std::string s = cell.str();
                if (s.size() > 25) s.resize(25);
                std::cout << "| " << std::left << std::setw(25) << s << " ";
            }
            std::cout << "|\n";
        }
    }
    std::cout << "+---------------------------+---------------------------+---------------------------+\n";
}

// STRICT Team renderer: reads ONLY TeamObs + TeamCanon (ZERO hidden deck/hand leakage!)
static void render_play_team(const TeamObs& o, const TeamCanon& tc, const std::vector<std::string>& log) {
    if (!log.empty()) {
        std::cout << "--- Opponent / Step Log ---\n";
        for (const auto& l : log) std::cout << "  " << l << "\n";
    }
    std::cout << "=== BALAGAN GREMLIN [YOU=TEAM SHABBAT] | Round " << int(o.round_num)
              << " | Step " << int(o.step_in_round) << " (Order: "
              << SEAT_ORDER[o.team_order[0]] << "->" << SEAT_ORDER[o.team_order[1]] << "->"
              << SEAT_ORDER[o.team_order[2]] << "->GREM(" << SEAT_ORDER[o.gremlin_helper] << ")x2->Clock) ===\n";
    print_board_grid(o.rooms_mask, o.room_zones, o.helper_pos, o.gremlin_helper);
    std::cout << "Blocked: " << int(count_blocked_rooms(o.rooms_mask)) << "/" << int(o.cfg.balagan_limit)
              << " | Clock: " << int(o.clock_rem) << "/" << int(o.cfg.clock_len)
              << " unflipped | Shields: " << int(o.clock_shields_sz)
              << " | Missions: " << int(o.done_sz) << "/" << int(o.total_chores)
              << " (Deck:" << int(o.chore_deck_sz) << ")\n";
    std::cout << "Active: " << SEAT_ORDER[o.active_helper] << " (slot " << int(o.helper_pos[o.active_helper])
              << ") | AP: " << int(o.actions_rem) << "/2"
              << (o.active_helper == HELPER_MOMMY ? (o.mommy_free_used ? " | MommyFree:USED" : " | MommyFree:READY") : "")
              << " | Phase: " << (o.phase == GPhase::TEAM_IC2 ? "TEAM_IC2" : "TEAM_TURN") << "\n";
    std::cout << "Chore Row: ";
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) std::cout << (i ? " | " : "") << chore_label(o.chore_row.d[i]);
    std::cout << "\nCarried: ";
    bool any_c = false;
    for (uint8_t h = 0; h < 4; ++h) {
        if (h == o.gremlin_helper || o.carried[h].empty()) continue;
        any_c = true;
        std::cout << SEAT_ORDER[h] << "=[";
        for (uint8_t i = 0; i < o.carried[h].sz; ++i) std::cout << (i ? "," : "") << chore_label(o.carried[h].d[i]);
        std::cout << "] ";
    }
    if (!any_c) std::cout << "none";
    std::cout << "\nToolbox (" << int(o.ready_tools.sz) << "): ";
    for (uint8_t i = 0; i < o.ready_tools.sz; ++i) std::cout << (i ? ", " : "") << tool_label(o.ready_tools.d[i]);
    if (o.ready_tools.empty()) std::cout << "empty";
    std::cout << " | ToolDeck: " << int(o.tool_deck_sz) << " | BoxedAviel: " << int(o.boxed_tools_sz) << "\n";
    std::cout << "Gremlin: Hand=" << int(o.gremlin_hand_sz) << " | Deck=" << int(o.gremlin_deck_sz)
              << " | BoxedTimeFlies=" << int(o.boxed_slows_sz) << " | Discard(" << int(o.gremlin_discard.sz) << "): ";
    for (uint8_t i = 0; i < o.gremlin_discard.sz; ++i) std::cout << (i ? " " : "") << slow_label(o.gremlin_discard.d[i]);
    std::cout << "\nLegal Commands (zones 0=K 1=D 2=T 3=U; mates 0=ABBA 1=NAEL 2=MOMMY 3=MEKIMI):\n";
    FastRng dummy(999ULL);
    GremState det = det_from_team(o, dummy);
    Vec<uint8_t, 40> acts;
    get_team_actions(det, tc, acts);
    for (uint8_t i = 0; i < acts.sz; ++i) {
        std::cout << "  " << team_act_cmd(acts.d[i]) << "\n";
    }
}

// STRICT Gremlin renderer: reads ONLY GremObs (ZERO hidden chore/tool/gremlin deck leakage!)
static void render_play_grem(const GremObs& o, const std::vector<std::string>& log) {
    if (!log.empty()) {
        std::cout << "--- Team Shabbat Visible Log ---\n";
        for (const auto& l : log) std::cout << "  " << l << "\n";
    }
    int play_num = (o.cfg.rhythm == 2) ? (o.step_in_round - 2) : ((o.step_in_round == 1) ? 1 : 2);
    std::cout << "=== BALAGAN GREMLIN [YOU=GREMLIN (" << SEAT_ORDER[o.gremlin_helper] << ")] | Round " << int(o.round_num)
              << " | Gremlin Play " << play_num << "/2 ===\n";
    print_board_grid(o.rooms_mask, o.room_zones, o.helper_pos, o.gremlin_helper);
    std::cout << "Blocked: " << int(count_blocked_rooms(o.rooms_mask)) << "/" << int(o.cfg.balagan_limit)
              << " | Clock: " << int(o.clock_rem) << "/" << int(o.cfg.clock_len)
              << " unflipped | Shields: " << int(o.clock_shields_sz)
              << " | Team Missions Done: " << int(o.done_sz) << "/" << int(o.total_chores) << "\n";
    std::cout << "Chore Row: ";
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) std::cout << (i ? " | " : "") << chore_label(o.chore_row.d[i]);
    std::cout << "\nTeam Toolbox Counts: IceCoffee=" << int(o.ready_tool_counts[0])
              << " SnackSummons=" << int(o.ready_tool_counts[1])
              << " CousinAviel=" << int(o.ready_tool_counts[2])
              << " | BoxedAviel=" << int(o.boxed_tools_sz) << "\n";
    std::cout << "Your Hand (" << int(o.gremlin_hand.sz) << ") | Deck=" << int(o.gremlin_deck_sz)
              << " | BoxedTimeFlies=" << int(o.boxed_slows_sz) << " | Discard=" << int(o.gremlin_discard.sz) << ":\n";
    for (uint8_t ci = 0; ci < o.gremlin_hand.sz; ++ci) {
        std::cout << "  card " << int(ci) << ": " << slow_label(o.gremlin_hand.d[ci]) << "\n";
    }
    std::cout << "Legal Commands (play ONE card per command; hand refills immediately after):\n";
    for (uint8_t ci = 0; ci < o.gremlin_hand.sz; ++ci) {
        uint8_t sidx = static_cast<uint8_t>(o.gremlin_hand.d[ci] - 10);
        uint8_t z1 = SLOW_ZONE1_BY_IDX[sidx];
        int8_t z2 = (SLOW_KIND_BY_IDX[sidx] == SLOW_DOUBLE_TROUBLE) ? SLOW_ZONE2_BY_IDX[sidx] : -1;
        for (uint8_t sl = 0; sl < 9; ++sl) {
            uint8_t rz = o.room_zones[sl];
            if (rz == z1 || static_cast<int8_t>(rz) == z2) {
                std::cout << "  play " << int(ci) << " " << int(sl) << "  (" << zone_label(rz)
                          << " " << rstate_label(get_room_state(o.rooms_mask, sl)) << ")\n";
            }
        }
    }
}

static void write_play_result_json(const std::string& path, const PlaySession& ps) {
    bool tw = (ps.s.phase == GPhase::TEAM_WIN);
    bool pw = (ps.side == 0) ? tw : ((ps.side == 1) ? !tw : tw);
    const char* sname = (ps.side == 0) ? "team" : ((ps.side == 1) ? "gremlin" : "pvp");
    std::ofstream ofs(path);
    ofs << "{\n"
        << "  \"seed\": " << ps.s.seed << ",\n"
        << "  \"side\": \"" << sname << "\",\n"
        << "  \"gremlin_helper\": \"" << SEAT_ORDER[ps.s.gremlin_helper] << "\",\n"
        << "  \"total_chores\": " << int(ps.s.total_chores) << ",\n"
        << "  \"clock_len\": " << int(ps.s.cfg.clock_len) << ",\n"
        << "  \"winner\": \"" << (tw ? "TEAM_WIN" : "GREMLIN_WIN") << "\",\n"
        << "  \"team_won\": " << (tw ? "true" : "false") << ",\n"
        << "  \"player_won\": " << (pw ? "true" : "false") << ",\n"
        << "  \"loss\": \"" << gloss_name(ps.s.loss) << "\",\n"
        << "  \"rounds\": " << int(ps.s.round_num) << ",\n"
        << "  \"missions_done\": " << int(ps.s.done_chores.sz) << ",\n"
        << "  \"blocked_end\": " << int(count_blocked_rooms(ps.s.rooms_mask)) << "\n"
        << "}\n";
}

static void advance_ai_turns(PlaySession& ps, const GremModels* m, std::vector<std::string>& log) {
    int guard = 0;
    while (guard++ < 120 && ps.s.phase != GPhase::TEAM_WIN && ps.s.phase != GPhase::GREMLIN_WIN) {
        if (ps.side == 0 && ps.s.phase != GPhase::GREMLIN_TURN) break;
        if (ps.side == 1 && ps.s.phase == GPhase::GREMLIN_TURN) break;
        FastRng rng(70707ULL + ps.s.seed * 19ULL + ps.rng_step++ * 1009ULL);
        if (ps.s.phase == GPhase::GREMLIN_TURN) {
            uint8_t ga = grem_search(to_grem_obs(ps.s), m, ps.grem_sims, rng);
            uint8_t ci = ga / 9, sl = ga % 9;
            std::string card = (ci < ps.s.gremlin_hand.sz) ? slow_label(ps.s.gremlin_hand.d[ci]) : "?";
            apply_grem_action(ps.s, ga);
            log.push_back("GREMLIN(" + std::string(SEAT_ORDER[ps.s.gremlin_helper]) + ") played " + card +
                          " on slot " + std::to_string(sl) + " (" + zone_label(ps.s.room_zones[sl]) + " -> " +
                          rstate_label(get_room_state(ps.s.rooms_mask, sl)) + ")");
        } else {
            uint8_t act_h = ps.s.active_helper;
            uint8_t ta = team_search(to_team_obs(ps.s), ps.canon, m, ps.team_sims, rng);
            std::string cname = team_act_cmd(ta);
            apply_team_action(ps.s, ps.canon, ta);
            log.push_back("TEAM " + std::string(SEAT_ORDER[act_h]) + ": " + cname +
                          " (done=" + std::to_string(ps.s.done_chores.sz) + "/" + std::to_string(ps.s.total_chores) + ")");
        }
    }
}

static void print_game_over(const PlaySession& ps, const std::vector<std::string>& log, const std::string& result_out) {
    if (!log.empty()) {
        std::cout << "--- Final Step Log ---\n";
        for (const auto& l : log) std::cout << "  " << l << "\n";
    }
    bool tw = (ps.s.phase == GPhase::TEAM_WIN);
    std::cout << "GAME_OVER: " << (tw ? "TEAM_WIN" : "GREMLIN_WIN")
              << " | loss=" << gloss_name(ps.s.loss)
              << " | rounds=" << int(ps.s.round_num)
              << " | done=" << int(ps.s.done_chores.sz) << "/" << int(ps.s.total_chores)
              << " | gremlin=" << SEAT_ORDER[ps.s.gremlin_helper]
              << " | blocked=" << int(count_blocked_rooms(ps.s.rooms_mask)) << "\n";
    if (!result_out.empty()) write_play_result_json(result_out, ps);
}

static void run_play_roundtrip_test() {
    GremConfig cfg{2, 4, 6, 2, true, false};
    PlaySession ps{};
    ps.side = 0; ps.team_sims = 120; ps.grem_sims = 80; ps.rng_step = 7;
    ps.model_path = "dummy.bin";
    ps.s = create_initial(6, 2001, 0, cfg);
    std::string p = "/tmp/grem_rt_test.sess";
    if (!save_play_session(p, ps)) { std::cerr << "FAIL save_play_session\n"; std::exit(1); }
    PlaySession loaded{};
    if (!load_play_session(p, loaded)) { std::cerr << "FAIL load_play_session\n"; std::exit(1); }
    std::string err;
    if (!verify_72(loaded.s, &err) || loaded.s.seed != ps.s.seed || !(loaded.s.cfg == ps.s.cfg) ||
        !(to_team_obs(loaded.s) == to_team_obs(ps.s)) || !(to_grem_obs(loaded.s) == to_grem_obs(ps.s))) {
        std::cerr << "FAIL play session round-trip: " << err << "\n";
        std::exit(1);
    }
    std::remove(p.c_str());
    std::cout << "[PASS] Gremlin PlaySession round-trip & 72-card conservation verified\n";
}

}  // namespace shabbat::gremlin

int main(int argc, char** argv) {
    using namespace shabbat::gremlin;
    if (argc >= 2 && std::string(argv[1]) == "--test") { run_tests(); run_play_roundtrip_test(); return 0; }
    auto apply_cfg_flags = [&](int start, GremConfig& cfg, bool& has_min, int& min_m, bool& has_max, int& max_m) {
        for (int i = start; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--mode" && i + 1 < argc) cfg = config_from_mode(argv[++i]);
        }
        for (int i = start; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--rhythm" && i + 1 < argc) cfg.rhythm = parse_rhythm(argv[++i]);
            else if (a == "--balagan" && i + 1 < argc) cfg.balagan_limit = static_cast<uint8_t>(std::stoi(argv[++i]));
            else if (a == "--clocks" && i + 1 < argc) cfg.clock_len = static_cast<uint8_t>(std::stoi(argv[++i]));
            else if (a == "--start-tools" && i + 1 < argc) cfg.start_tools = static_cast<uint8_t>(std::stoi(argv[++i]));
            else if (a == "--box-aviel" && i + 1 < argc) cfg.box_aviel = (std::stoi(argv[++i]) != 0);
            else if (a == "--allow-lure" && i + 1 < argc) cfg.allow_lure = (std::stoi(argv[++i]) != 0);
            else if (a == "--min-missions" && i + 1 < argc) { min_m = std::stoi(argv[++i]); has_min = true; }
            else if (a == "--max-missions" && i + 1 < argc) { max_m = std::stoi(argv[++i]); has_max = true; }
        }
    };
    if (argc >= 2 && std::string(argv[1]) == "--train") {
        std::string out = "gremlin_az.bin";
        int gens = 6, gpg = 500, threads = 4, min_m = 5, max_m = 8;
        bool has_min = false, has_max = false;
        GremConfig cfg{};
        apply_cfg_flags(2, cfg, has_min, min_m, has_max, max_m);
        if (!has_min) min_m = (cfg.clock_len >= 7) ? 6 : 5;
        if (!has_max) max_m = (cfg.clock_len >= 7) ? 9 : 8;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--out" && i + 1 < argc) out = argv[++i];
            else if (a == "--gens" && i + 1 < argc) gens = std::stoi(argv[++i]);
            else if (a == "--games-per-gen" && i + 1 < argc) gpg = std::stoi(argv[++i]);
            else if (a == "--threads" && i + 1 < argc) threads = std::stoi(argv[++i]);
        }
        train(out, gens, gpg, threads, cfg, static_cast<uint8_t>(min_m), static_cast<uint8_t>(max_m));
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--eval") {
        std::string mp, out = "gremlin_eval.json", tpol = "ai", gpol = "ai";
        int tc = 6, tsims = 120, gsims = 80, count = 200, threads = 4, dm1 = 0, dm2 = 0;
        bool h1 = false, h2 = false;
        uint32_t s0 = 1001;
        GremConfig cfg{};
        apply_cfg_flags(2, cfg, h1, dm1, h2, dm2);
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--missions" && i + 1 < argc) tc = std::stoi(argv[++i]);
            else if (a == "--model" && i + 1 < argc) mp = argv[++i];
            else if (a == "--team-sims" && i + 1 < argc) tsims = std::stoi(argv[++i]);
            else if (a == "--grem-sims" && i + 1 < argc) gsims = std::stoi(argv[++i]);
            else if (a == "--team-policy" && i + 1 < argc) tpol = argv[++i];
            else if (a == "--grem-policy" && i + 1 < argc) gpol = argv[++i];
            else if (a == "--seeds" && i + 2 < argc) { s0 = static_cast<uint32_t>(std::stoul(argv[++i])); count = std::stoi(argv[++i]); }
            else if (a == "--out" && i + 1 < argc) out = argv[++i];
            else if (a == "--threads" && i + 1 < argc) threads = std::stoi(argv[++i]);
        }
        GremModels m; GremModels* ptr = nullptr;
        if (!mp.empty()) { if (!m.load(mp)) { std::cerr << "Failed to load: " << mp << "\n"; return 1; } ptr = &m; }
        eval(static_cast<uint8_t>(tc), ptr, tsims, gsims, s0, count, threads, out, cfg, tpol, gpol);
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--play-new") {
        std::string side_s = "team", mp, sess, result_out;
        int tc = 6, tsims = 120, gsims = 80, fg = -1, dm1 = 0, dm2 = 0;
        bool h1 = false, h2 = false;
        uint32_t seed = 2001;
        GremConfig cfg{};
        apply_cfg_flags(2, cfg, h1, dm1, h2, dm2);
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--side" && i + 1 < argc) side_s = argv[++i];
            else if (a == "--missions" && i + 1 < argc) tc = std::stoi(argv[++i]);
            else if (a == "--seed" && i + 1 < argc) seed = static_cast<uint32_t>(std::stoul(argv[++i]));
            else if (a == "--forced-gremlin" && i + 1 < argc) fg = std::stoi(argv[++i]);
            else if (a == "--model" && i + 1 < argc) mp = argv[++i];
            else if (a == "--session" && i + 1 < argc) sess = argv[++i];
            else if (a == "--team-sims" && i + 1 < argc) tsims = std::stoi(argv[++i]);
            else if (a == "--grem-sims" && i + 1 < argc) gsims = std::stoi(argv[++i]);
            else if (a == "--result-out" && i + 1 < argc) result_out = argv[++i];
        }
        if (sess.empty()) { std::cerr << "ERROR: --session required\n"; return 1; }
        GremModels m; GremModels* ptr = nullptr;
        if (!mp.empty()) { if (!m.load(mp)) { std::cerr << "Failed to load: " << mp << "\n"; return 1; } ptr = &m; }
        PlaySession ps{};
        ps.side = (side_s == "gremlin") ? 1 : 0;
        ps.team_sims = tsims; ps.grem_sims = gsims; ps.model_path = mp;
        ps.s = create_initial(static_cast<uint8_t>(tc), seed, static_cast<int8_t>(fg), cfg);
        std::vector<std::string> log;
        advance_ai_turns(ps, ptr, log);
        if (!save_play_session(sess, ps)) { std::cerr << "Failed to save session\n"; return 1; }
        if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) print_game_over(ps, log, result_out);
        else if (ps.side == 0) render_play_team(to_team_obs(ps.s), ps.canon, log);
        else render_play_grem(to_grem_obs(ps.s), log);
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--play-act") {
        std::string sess, seq, result_out;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--session" && i + 1 < argc) sess = argv[++i];
            else if (a == "--seq" && i + 1 < argc) seq = argv[++i];
            else if (a == "--result-out" && i + 1 < argc) result_out = argv[++i];
        }
        if (sess.empty() || seq.empty()) { std::cerr << "ERROR: --session and --seq required\n"; return 1; }
        PlaySession ps{};
        if (!load_play_session(sess, ps)) { std::cerr << "Failed to load session: " << sess << "\n"; return 1; }
        if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) {
            std::vector<std::string> empty_log;
            print_game_over(ps, empty_log, result_out);
            return 0;
        }
        GremModels m; GremModels* ptr = nullptr;
        if (!ps.model_path.empty()) { if (!m.load(ps.model_path)) { std::cerr << "Failed to load: " << ps.model_path << "\n"; return 1; } ptr = &m; }
        std::istringstream parts(seq);
        std::string tok;
        std::vector<std::string> log;
        while (std::getline(parts, tok, ';')) {
            size_t b = tok.find_first_not_of(" \t\r\n");
            if (b == std::string::npos) continue;
            size_t e = tok.find_last_not_of(" \t\r\n");
            tok = tok.substr(b, e - b + 1);
            if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) break;
            if (ps.side == 0) {
                if (ps.s.phase == GPhase::GREMLIN_TURN) { std::cerr << "ERROR: Not Team turn\n"; return 1; }
                uint8_t act = 0;
                if (!parse_team_cmd(tok, act)) { std::cerr << "ERROR: Bad command: " << tok << "\n"; return 1; }
                Vec<uint8_t, 40> legal;
                get_team_actions(ps.s, ps.canon, legal);
                if (!legal.contains(act)) { std::cerr << "ERROR: Illegal command right now: " << tok << "\n"; return 1; }
                if (!apply_team_action(ps.s, ps.canon, act)) { std::cerr << "ERROR: Failed to apply: " << tok << "\n"; return 1; }
                log.push_back("YOU: " + tok);
            } else {
                if (ps.s.phase != GPhase::GREMLIN_TURN) { std::cerr << "ERROR: Not Gremlin turn\n"; return 1; }
                uint8_t ga = 0;
                if (!parse_grem_cmd(tok, ga)) { std::cerr << "ERROR: Bad Gremlin command: " << tok << "\n"; return 1; }
                Vec<uint8_t, 27> legal;
                get_grem_actions(ps.s, legal);
                if (!legal.contains(ga)) { std::cerr << "ERROR: Illegal Gremlin command: " << tok << "\n"; return 1; }
                if (!apply_grem_action(ps.s, ga)) { std::cerr << "ERROR: Failed to apply: " << tok << "\n"; return 1; }
                log.push_back("YOU(GREMLIN): " + tok);
            }
        }
        advance_ai_turns(ps, ptr, log);
        if (!save_play_session(sess, ps)) { std::cerr << "Failed to save session\n"; return 1; }
        if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) print_game_over(ps, log, result_out);
        else if (ps.side == 0) render_play_team(to_team_obs(ps.s), ps.canon, log);
        else render_play_grem(to_grem_obs(ps.s), log);
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--pvp-new") {
        std::string sess;
        int tc = 6, fg = -1, dm1 = 0, dm2 = 0;
        bool h1 = false, h2 = false;
        uint32_t seed = 3201;
        GremConfig cfg{};
        apply_cfg_flags(2, cfg, h1, dm1, h2, dm2);
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--missions" && i + 1 < argc) tc = std::stoi(argv[++i]);
            else if (a == "--seed" && i + 1 < argc) seed = static_cast<uint32_t>(std::stoul(argv[++i]));
            else if (a == "--forced-gremlin" && i + 1 < argc) fg = std::stoi(argv[++i]);
            else if (a == "--session" && i + 1 < argc) sess = argv[++i];
        }
        if (sess.empty()) { std::cerr << "ERROR: --session required\n"; return 1; }
        PlaySession ps{};
        ps.side = 2;
        ps.s = create_initial(static_cast<uint8_t>(tc), seed, static_cast<int8_t>(fg), cfg);
        if (!save_play_session(sess, ps)) { std::cerr << "Failed to save session\n"; return 1; }
        std::cout << "PVP_READY PHASE=TEAM_TURN ROUND=1 STEP=0 GREMLIN=" << shabbat::SEAT_ORDER[ps.s.gremlin_helper]
                  << " DONE=0/" << int(ps.s.total_chores) << " BLOCKED=" << int(shabbat::count_blocked_rooms(ps.s.rooms_mask))
                  << "/" << int(ps.s.cfg.balagan_limit) << " CLOCK=" << int(ps.s.clock_rem())
                  << "/" << int(ps.s.cfg.clock_len) << "\n";
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--pvp-status") {
        std::string sess, result_out;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--session" && i + 1 < argc) sess = argv[++i];
            else if (a == "--result-out" && i + 1 < argc) result_out = argv[++i];
        }
        if (sess.empty()) { std::cerr << "ERROR: --session required\n"; return 1; }
        PlaySession ps{};
        if (!load_play_session(sess, ps)) { std::cerr << "Failed to load session: " << sess << "\n"; return 1; }
        const char* pstr = (ps.s.phase == GPhase::TEAM_WIN) ? "TEAM_WIN"
                         : (ps.s.phase == GPhase::GREMLIN_WIN) ? "GREMLIN_WIN"
                         : (ps.s.phase == GPhase::GREMLIN_TURN) ? "GREMLIN_TURN" : "TEAM_TURN";
        if ((ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) && !result_out.empty()) {
            write_play_result_json(result_out, ps);
        }
        std::cout << "PHASE=" << pstr << " ROUND=" << int(ps.s.round_num)
                  << " STEP=" << int(ps.s.step_in_round) << " ACTIVE=" << shabbat::SEAT_ORDER[ps.s.active_helper]
                  << " GREMLIN=" << shabbat::SEAT_ORDER[ps.s.gremlin_helper]
                  << " DONE=" << int(ps.s.done_chores.sz) << "/" << int(ps.s.total_chores)
                  << " BLOCKED=" << int(shabbat::count_blocked_rooms(ps.s.rooms_mask)) << "/" << int(ps.s.cfg.balagan_limit)
                  << " CLOCK=" << int(ps.s.clock_rem()) << "/" << int(ps.s.cfg.clock_len)
                  << " LOSS=" << gloss_name(ps.s.loss) << "\n";
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--pvp-view") {
        std::string sess, side_s = "team", result_out;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--session" && i + 1 < argc) sess = argv[++i];
            else if (a == "--side" && i + 1 < argc) side_s = argv[++i];
            else if (a == "--result-out" && i + 1 < argc) result_out = argv[++i];
        }
        if (sess.empty()) { std::cerr << "ERROR: --session required\n"; return 1; }
        PlaySession ps{};
        if (!load_play_session(sess, ps)) { std::cerr << "Failed to load session: " << sess << "\n"; return 1; }
        if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) {
            print_game_over(ps, (side_s == "gremlin") ? ps.last_team_log : ps.last_grem_log, result_out);
            return 0;
        }
        if (side_s == "team") {
            if (ps.s.phase == GPhase::GREMLIN_TURN) { std::cout << "WAIT_FOR_GREMLIN\n"; return 0; }
            render_play_team(to_team_obs(ps.s), ps.canon, ps.last_grem_log);
        } else {
            if (ps.s.phase != GPhase::GREMLIN_TURN) { std::cout << "WAIT_FOR_TEAM\n"; return 0; }
            render_play_grem(to_grem_obs(ps.s), ps.last_team_log);
        }
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--pvp-act") {
        std::string sess, side_s = "team", seq, result_out;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--session" && i + 1 < argc) sess = argv[++i];
            else if (a == "--side" && i + 1 < argc) side_s = argv[++i];
            else if (a == "--seq" && i + 1 < argc) seq = argv[++i];
            else if (a == "--result-out" && i + 1 < argc) result_out = argv[++i];
        }
        if (sess.empty() || seq.empty()) { std::cerr << "ERROR: --session and --seq required\n"; return 1; }
        PlaySession ps{};
        if (!load_play_session(sess, ps)) { std::cerr << "Failed to load session: " << sess << "\n"; return 1; }
        if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) {
            std::vector<std::string> empty_log;
            print_game_over(ps, empty_log, result_out);
            return 0;
        }
        bool is_team = (side_s == "team");
        if (is_team && ps.s.phase == GPhase::GREMLIN_TURN) { std::cerr << "ERROR: Not Team turn\n"; return 1; }
        if (!is_team && ps.s.phase != GPhase::GREMLIN_TURN) { std::cerr << "ERROR: Not Gremlin turn\n"; return 1; }
        std::istringstream parts(seq);
        std::string tok;
        std::vector<std::string> step_log;
        while (std::getline(parts, tok, ';')) {
            size_t b = tok.find_first_not_of(" \t\r\n");
            if (b == std::string::npos) continue;
            size_t e = tok.find_last_not_of(" \t\r\n");
            tok = tok.substr(b, e - b + 1);
            if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) break;
            if (is_team) {
                if (ps.s.phase == GPhase::GREMLIN_TURN) break;
                uint8_t act_h = ps.s.active_helper;
                uint8_t act = 0;
                if (!parse_team_cmd(tok, act)) { std::cerr << "ERROR: Bad command: " << tok << "\n"; return 1; }
                Vec<uint8_t, 40> legal;
                get_team_actions(ps.s, ps.canon, legal);
                if (!legal.contains(act)) { std::cerr << "ERROR: Illegal command right now: " << tok << "\n"; return 1; }
                if (!apply_team_action(ps.s, ps.canon, act)) { std::cerr << "ERROR: Failed to apply: " << tok << "\n"; return 1; }
                std::string entry = "TEAM " + std::string(shabbat::SEAT_ORDER[act_h]) + ": " + tok +
                                    " (done=" + std::to_string(ps.s.done_chores.sz) + "/" + std::to_string(ps.s.total_chores) + ")";
                ps.last_team_log.push_back(entry);
                step_log.push_back("YOU: " + tok);
            } else {
                if (ps.s.phase != GPhase::GREMLIN_TURN) break;
                uint8_t ga = 0;
                if (!parse_grem_cmd(tok, ga)) { std::cerr << "ERROR: Bad Gremlin command: " << tok << "\n"; return 1; }
                Vec<uint8_t, 27> legal;
                get_grem_actions(ps.s, legal);
                if (!legal.contains(ga)) { std::cerr << "ERROR: Illegal Gremlin command: " << tok << "\n"; return 1; }
                uint8_t ci = ga / 9, sl = ga % 9;
                std::string card = (ci < ps.s.gremlin_hand.sz) ? slow_label(ps.s.gremlin_hand.d[ci]) : "?";
                if (!apply_grem_action(ps.s, ga)) { std::cerr << "ERROR: Failed to apply: " << tok << "\n"; return 1; }
                std::string entry = "GREMLIN(" + std::string(shabbat::SEAT_ORDER[ps.s.gremlin_helper]) + ") played " + card +
                                    " on slot " + std::to_string(sl) + " (" + zone_label(ps.s.room_zones[sl]) + " -> " +
                                    rstate_label(shabbat::get_room_state(ps.s.rooms_mask, sl)) + ")";
                ps.last_grem_log.push_back(entry);
                step_log.push_back("YOU(GREMLIN): " + tok + " [" + card + "]");
            }
        }
        if (is_team && ps.s.phase == GPhase::GREMLIN_TURN) ps.last_grem_log.clear();
        if (!is_team && ps.s.phase == GPhase::TEAM_TURN) ps.last_team_log.clear();
        if (!save_play_session(sess, ps)) { std::cerr << "Failed to save session\n"; return 1; }
        if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) {
            print_game_over(ps, step_log, result_out);
        } else if (is_team) {
            if (ps.s.phase == GPhase::GREMLIN_TURN) {
                std::cout << "HANDOFF_TO=GREMLIN | Round " << int(ps.s.round_num)
                          << " | Done=" << int(ps.s.done_chores.sz) << "/" << int(ps.s.total_chores)
                          << " | Blocked=" << int(shabbat::count_blocked_rooms(ps.s.rooms_mask)) << "/" << int(ps.s.cfg.balagan_limit) << "\n";
            } else {
                render_play_team(to_team_obs(ps.s), ps.canon, step_log);
            }
        } else {
            if (ps.s.phase != GPhase::GREMLIN_TURN) {
                std::cout << "HANDOFF_TO=TEAM | NextRound=" << int(ps.s.round_num)
                          << " | Clock=" << int(ps.s.clock_rem()) << "/" << int(ps.s.cfg.clock_len)
                          << " | Blocked=" << int(shabbat::count_blocked_rooms(ps.s.rooms_mask)) << "/" << int(ps.s.cfg.balagan_limit) << "\n";
            } else {
                render_play_grem(to_grem_obs(ps.s), step_log);
            }
        }
        return 0;
    }
    std::cerr << "Usage: shabbat_gremlin_lab --test | --train ... | --eval ... | --play-new ... | --play-act ... | --pvp-new/status/view/act ...\n";
    return 1;
}
