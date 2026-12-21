// Standalone RADICAL #11 Lab: Shabbat Lockdown (The 4x3 Shrinking House)
// Zero changes to core Wave 4 binaries; strict 72-card conservation & zero-cheating firewall.
// Build: make -C sim_cpp build/shabbat_lockdown_lab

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

namespace shabbat::lockdown {

constexpr uint8_t GRID_SLOTS = 12;  // 4 cols (Zones 0..3) x 3 rows
constexpr uint8_t R_CLEAR = 0;
constexpr uint8_t R_CLUTTERED = 1;
constexpr uint8_t R_BLOCKED = 2;
constexpr uint8_t R_SEALED = 3;

constexpr uint8_t NUM_ACTS = 72;
// 0..11:  Move(slot)
// 12..23: IceCoffeePick(slot)
// 24:     IceCoffeeConfirm
// 25:     Tidy
// 26:     TeamChore
// 27..30: PickUpErrand(end_z)
// 31:     DeliverErrand
// 32..35: SnackSummons(mate) OR PickHelper(h) during PICK_HELPER substep
// 36..38: CousinAviel(wave_idx 0..2)
// 39:     EndTurn
// 40..55: Give(mate, end_z)
// 56..71: Take(mate, end_z)
constexpr uint8_t A_MOVE = 0;
constexpr uint8_t A_IC = 12;
constexpr uint8_t A_IC_OK = 24;
constexpr uint8_t A_TIDY = 25;
constexpr uint8_t A_TEAM = 26;
constexpr uint8_t A_PU = 27;
constexpr uint8_t A_DEL = 31;
constexpr uint8_t A_SNACK = 32;
constexpr uint8_t A_AVIEL = 36;
constexpr uint8_t A_END = 39;
constexpr uint8_t A_GIVE = 40;
constexpr uint8_t A_TAKE = 56;

constexpr uint8_t slot_col(uint8_t sl) noexcept { return sl & 3u; }  // == Zone 0..3
constexpr uint8_t slot_row(uint8_t sl) noexcept { return sl >> 2; }  // 0..2
constexpr uint8_t get_rs(uint32_t mask, uint8_t sl) noexcept {
    return static_cast<uint8_t>((mask >> (sl << 1)) & 3u);
}
constexpr uint32_t set_rs(uint32_t mask, uint8_t sl, uint8_t val) noexcept {
    uint32_t sh = static_cast<uint32_t>(sl) << 1;
    return (mask & ~(3u << sh)) | (static_cast<uint32_t>(val) << sh);
}
constexpr uint8_t mdist4x3(uint8_t a, uint8_t b) noexcept {
    int dr = static_cast<int>(slot_row(a)) - static_cast<int>(slot_row(b));
    int dc = static_cast<int>(slot_col(a)) - static_cast<int>(slot_col(b));
    return static_cast<uint8_t>((dr < 0 ? -dr : dr) + (dc < 0 ? -dc : dc));
}
constexpr uint8_t hdist4x3(uint8_t h, uint8_t a, uint8_t b) noexcept {
    if (a == b) return 0;
    if (h == HELPER_MEKIMI) return 1;
    return mdist4x3(a, b);
}

constexpr bool is_ortho4x3(uint8_t a, uint8_t b) noexcept {
    return mdist4x3(a, b) == 1;
}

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

struct Mask72 {
    uint64_t lo = 0;
    uint8_t hi = 0;
    void clear() noexcept { lo = 0; hi = 0; }
    void set(uint8_t a) noexcept {
        if (a < 64) lo |= (1ULL << a);
        else hi |= static_cast<uint8_t>(1u << (a - 64));
    }
    bool test(uint8_t a) const noexcept {
        return (a < 64) ? ((lo & (1ULL << a)) != 0) : ((hi & (1u << (a - 64))) != 0);
    }
    int count() const noexcept { return __builtin_popcountll(lo) + __builtin_popcount(hi); }
};

enum class LPhase : uint8_t { PICK_HELPER = 0, TURN = 1, IC_PICK2 = 2, WON = 3, LOST = 4 };
enum class LLoss : uint8_t { NONE = 0, DECK_OUT = 1, ZONE_SEALED = 2 };

struct LockState {
    uint32_t seed = 1;
    uint8_t total_chores = 10;
    uint8_t tide_mode = 0;  // 0=raw, 1=mid-tide (4-card wave, Row 2 Cluttered, 2-seal loss), 2=high-tide (4-card, Row 2 Blocked, Row 1 Cluttered, 2-seal)
    uint8_t round_num = 1;
    uint16_t total_turns = 1;
    LPhase phase = LPhase::PICK_HELPER;
    LLoss loss = LLoss::NONE;

    uint32_t rooms_mask = 0;  // 24 bits: 2 bits per slot 0..11
    uint8_t room_ids[12]{};
    uint8_t helper_pos[4] = {0, 3, 11, 8};
    uint8_t active_helper = 0;
    uint8_t acted_mask = 0;
    uint8_t actions_rem = 2;
    bool mommy_free_used = false;
    int8_t ic_pick1 = -1;

    Vec<uint8_t, 8> carried[4];
    Vec<uint8_t, 6> chore_row;
    Vec<uint8_t, 18> chore_deck;
    Vec<uint8_t, 18> done_chores;
    Vec<uint8_t, 18> boxed_chores;
    uint32_t done_mask = 0;

    Vec<uint8_t, 10> ready_tools;
    Vec<uint8_t, 10> boxed_tools;
    Vec<uint8_t, 28> wave_deck;
    Vec<uint8_t, 4> incoming_wave;
    Vec<uint8_t, 28> event_discard;
    Vec<uint8_t, 18> boxed_slows;
    Vec<uint8_t, 9> seal_stack;  // remaining Friday Afternoon clock cards
    uint8_t shabbat_card = SHABBAT_BEGINS_CLOCK_IDX;
    uint8_t sealed_cards[12]{};  // room slot -> clock id + 1 (0 if unsealed)

    // Telemetry
    uint16_t abba_solo = 0, abba_guard = 0, nael_lt = 0, mommy_free = 0, mekimi_tc = 0;
    uint16_t ic_uses = 0, snack_uses = 0, aviel_uses = 0;
};

struct LockCanon {
    int8_t prev_move = -1;
    bool did_ho = false;
    int8_t last_ho = -1;
    void reset() noexcept { *this = LockCanon{}; }
    void reset_ho() noexcept { did_ho = false; last_ho = -1; }
};

// STRICTLY OBSERVABLE STATE (ZERO hidden wave_deck, chore_deck, boxed_*, or seed!)
struct LockObs {
    uint8_t total_chores = 10;
    uint8_t tide_mode = 0;
    uint8_t round_num = 1;
    LPhase phase = LPhase::PICK_HELPER;
    uint32_t rooms_mask = 0;
    uint8_t helper_pos[4] = {0, 3, 11, 8};
    uint8_t active_helper = 0;
    uint8_t acted_mask = 0;
    uint8_t actions_rem = 2;
    bool mommy_free_used = false;
    int8_t ic_pick1 = -1;
    Vec<uint8_t, 8> carried[4];
    Vec<uint8_t, 6> chore_row;
    uint8_t chore_deck_count = 0;
    uint8_t done_count = 0;
    uint8_t ready_tool_counts[3]{};
    Vec<uint8_t, 10> ready_tools;
    Vec<uint8_t, 4> incoming_wave;
    uint8_t wave_deck_count = 0;
    uint8_t rem_sd_counts[7]{};   // EVT 3..9
    uint8_t rem_tool_counts[3]{}; // Wave deck tools are fully known by count!
    uint8_t seal_stack_count = 9;
    uint32_t seen_mission_mask = 0;

    bool operator==(const LockObs& o) const noexcept {
        if (total_chores != o.total_chores || tide_mode != o.tide_mode || round_num != o.round_num || phase != o.phase ||
            rooms_mask != o.rooms_mask || active_helper != o.active_helper || acted_mask != o.acted_mask ||
            actions_rem != o.actions_rem || mommy_free_used != o.mommy_free_used ||
            ic_pick1 != o.ic_pick1 || chore_deck_count != o.chore_deck_count ||
            done_count != o.done_count || wave_deck_count != o.wave_deck_count ||
            seal_stack_count != o.seal_stack_count || seen_mission_mask != o.seen_mission_mask) {
            return false;
        }
        for (int h = 0; h < 4; ++h) {
            if (helper_pos[h] != o.helper_pos[h] || !(carried[h] == o.carried[h])) return false;
        }
        for (int k = 0; k < 3; ++k) {
            if (ready_tool_counts[k] != o.ready_tool_counts[k] || rem_tool_counts[k] != o.rem_tool_counts[k]) return false;
        }
        for (int i = 0; i < 7; ++i) if (rem_sd_counts[i] != o.rem_sd_counts[i]) return false;
        return chore_row == o.chore_row && ready_tools == o.ready_tools && incoming_wave == o.incoming_wave;
    }
};

static uint8_t ready_tool_count(const LockState& s, uint8_t kind) noexcept {
    uint8_t c = 0;
    for (uint8_t i = 0; i < s.ready_tools.sz; ++i) {
        if (TOOL_KIND_BY_IDX[s.ready_tools.d[i]] == kind) ++c;
    }
    return c;
}

static bool has_nael_boost(const LockState& s, uint8_t sl) noexcept {
    if (get_rs(s.rooms_mask, sl) != R_CLUTTERED) return false;
    if (s.helper_pos[HELPER_NAEL] != sl) return false;
    for (uint8_t h = 0; h < 4; ++h) {
        if (h != HELPER_NAEL && s.helper_pos[h] == sl) return true;
    }
    return false;
}

static bool verify_72(const LockState& s, std::string* err = nullptr) {
    auto fail = [&](const char* m) { if (err) *err = m; return false; };
    uint32_t rb = 0;
    for (int i = 0; i < 12; ++i) rb |= 1u << s.room_ids[i];
    if (rb != (1u << 12) - 1u) return fail("rooms");

    uint32_t cb = 0;
    int cn = 0;
    auto ac = [&](uint8_t c) { cb |= 1u << c; ++cn; };
    for (uint8_t i = 0; i < s.chore_row.sz; ++i) ac(s.chore_row.d[i]);
    for (uint8_t i = 0; i < s.chore_deck.sz; ++i) ac(s.chore_deck.d[i]);
    for (uint8_t i = 0; i < s.done_chores.sz; ++i) ac(s.done_chores.d[i]);
    for (uint8_t i = 0; i < s.boxed_chores.sz; ++i) ac(s.boxed_chores.d[i]);
    for (int h = 0; h < 4; ++h) for (uint8_t i = 0; i < s.carried[h].sz; ++i) ac(s.carried[h].d[i]);
    if (cn != 18 || cb != (1u << 18) - 1u) return fail("chores");

    uint32_t clkb = 1u << s.shabbat_card;
    int clkn = 1;
    for (uint8_t i = 0; i < s.seal_stack.sz; ++i) { clkb |= 1u << s.seal_stack.d[i]; ++clkn; }
    for (int i = 0; i < 12; ++i) {
        if (s.sealed_cards[i] > 0) { clkb |= 1u << (s.sealed_cards[i] - 1); ++clkn; }
    }
    if (clkn != 10 || clkb != (1u << 10) - 1u) return fail("clocks");

    uint32_t tb = 0, sb = 0;
    int tn = 0, sn = 0;
    auto ae = [&](uint8_t e) {
        if (e < 10) { tb |= 1u << e; ++tn; }
        else { sb |= 1u << (e - 10); ++sn; }
    };
    for (uint8_t i = 0; i < s.ready_tools.sz; ++i) { tb |= 1u << s.ready_tools.d[i]; ++tn; }
    for (uint8_t i = 0; i < s.boxed_tools.sz; ++i) { tb |= 1u << s.boxed_tools.d[i]; ++tn; }
    for (uint8_t i = 0; i < s.wave_deck.sz; ++i) ae(s.wave_deck.d[i]);
    for (uint8_t i = 0; i < s.incoming_wave.sz; ++i) ae(s.incoming_wave.d[i]);
    for (uint8_t i = 0; i < s.event_discard.sz; ++i) ae(s.event_discard.d[i]);
    for (uint8_t i = 0; i < s.boxed_slows.sz; ++i) { sb |= 1u << s.boxed_slows.d[i]; ++sn; }
    if (tn != 10 || tb != (1u << 10) - 1u) return fail("tools");
    if (sn != 18 || sb != (1u << 18) - 1u) return fail("slows");
    return true;
}

static void bounce_helpers_off_sealed(LockState& s, uint8_t sl) noexcept {
    for (uint8_t h = 0; h < 4; ++h) {
        if (s.helper_pos[h] != sl) continue;
        int8_t best = -1;
        uint8_t best_d = 99;
        for (uint8_t dst = 0; dst < 12; ++dst) {
            if (get_rs(s.rooms_mask, dst) == R_SEALED) continue;
            uint8_t d = mdist4x3(sl, dst);
            if (d < best_d) { best_d = d; best = static_cast<int8_t>(dst); }
        }
        if (best >= 0) s.helper_pos[h] = static_cast<uint8_t>(best);
    }
}

static void hit_zone_column(LockState& s, uint8_t z, bool count_tel) noexcept {
    int8_t target = -1;
    for (int r = 2; r >= 0; --r) {
        uint8_t sl = static_cast<uint8_t>(r * 4 + z);
        if (get_rs(s.rooms_mask, sl) != R_SEALED) { target = static_cast<int8_t>(sl); break; }
    }
    if (target < 0) {
        s.phase = LPhase::LOST;
        s.loss = LLoss::ZONE_SEALED;
        return;
    }
    uint8_t sl = static_cast<uint8_t>(target);
    uint8_t st = get_rs(s.rooms_mask, sl);
    if (st == R_CLEAR) {
        s.rooms_mask = set_rs(s.rooms_mask, sl, R_CLUTTERED);
    } else if (st == R_CLUTTERED) {
        if (s.helper_pos[HELPER_ABBA] == sl) {
            if (count_tel) ++s.abba_guard;
            return;
        }
        s.rooms_mask = set_rs(s.rooms_mask, sl, R_BLOCKED);
    } else if (st == R_BLOCKED) {
        s.rooms_mask = set_rs(s.rooms_mask, sl, R_SEALED);
        if (!s.seal_stack.empty()) {
            uint8_t cid = s.seal_stack.pop_front();
            s.sealed_cards[sl] = static_cast<uint8_t>(cid + 1);
        }
        bounce_helpers_off_sealed(s, sl);
        // Check if Zone column hit the seal-loss limit (mid-tide/high-tide: 2+, raw: all 3)
        int sealed_in_zone = 0;
        for (int r = 0; r < 3; ++r) {
            if (get_rs(s.rooms_mask, static_cast<uint8_t>(r * 4 + z)) == R_SEALED) ++sealed_in_zone;
        }
        int seal_limit = (s.tide_mode >= 1) ? 2 : 3;
        if (sealed_in_zone >= seal_limit) {
            s.phase = LPhase::LOST;
            s.loss = LLoss::ZONE_SEALED;
        }
    }
}

static void telegraph_wave(LockState& s, bool count_tel) noexcept {
    uint8_t wsize = (s.tide_mode >= 1) ? 4 : 3;
    if (s.wave_deck.sz < wsize) {
        s.phase = LPhase::LOST;
        s.loss = LLoss::DECK_OUT;
        return;
    }
    s.incoming_wave.clear();
    for (uint8_t i = 0; i < wsize; ++i) {
        uint8_t c = s.wave_deck.pop_front();
        if (c < 10) {
            s.ready_tools.push(c);
        } else if (c == TIME_FLIES_EVENT_CARD) {
            s.boxed_slows.push(static_cast<uint8_t>(c - 10));
            hit_zone_column(s, ZONE_KITCHEN, count_tel);
            if (!s.wave_deck.empty()) {
                uint8_t disc = s.wave_deck.pop_front();
                s.event_discard.push(disc);
            }
            if (s.phase == LPhase::LOST) return;
        } else {
            s.incoming_wave.push(c);
        }
    }
    s.acted_mask = 0;
    s.phase = LPhase::PICK_HELPER;
}

static LockState create_initial(uint8_t total_chores, uint32_t seed, uint8_t tide_mode = 0) noexcept {
    Mulberry32 rng(seed);
    LockState s{};
    s.seed = seed;
    s.total_chores = total_chores;
    s.tide_mode = tide_mode;
    for (uint8_t z = 0; z < 4; ++z) {
        uint8_t zr[3] = {static_cast<uint8_t>(z * 3), static_cast<uint8_t>(z * 3 + 1), static_cast<uint8_t>(z * 3 + 2)};
        shuffle_with_mulberry(zr, 3, rng);
        for (uint8_t r = 0; r < 3; ++r) s.room_ids[r * 4 + z] = zr[r];
    }
    if (tide_mode == 2) {
        // High Tide: Row 2 (bottom: 8..11) starts Blocked, Row 1 (4..7) starts Cluttered, Row 0 (0..3) Clear
        for (uint8_t sl = 4; sl < 8; ++sl) s.rooms_mask = set_rs(s.rooms_mask, sl, R_CLUTTERED);
        for (uint8_t sl = 8; sl < 12; ++sl) s.rooms_mask = set_rs(s.rooms_mask, sl, R_BLOCKED);
    } else {
        // Raw & Mid-Tide: Row 2 (bottom: slots 8,9,10,11) starts Cluttered
        for (uint8_t sl = 8; sl < 12; ++sl) s.rooms_mask = set_rs(s.rooms_mask, sl, R_CLUTTERED);
    }
    s.helper_pos[0] = 0; s.helper_pos[1] = 3; s.helper_pos[2] = 11; s.helper_pos[3] = 8;

    uint8_t chores[18];
    for (uint8_t i = 0; i < 18; ++i) chores[i] = i;
    shuffle_with_mulberry(chores, 18, rng);
    for (uint8_t i = 0; i < 4 && i < total_chores; ++i) s.chore_row.push(chores[i]);
    for (uint8_t i = 4; i < total_chores; ++i) s.chore_deck.push(chores[i]);
    for (uint8_t i = total_chores; i < 18; ++i) s.boxed_chores.push(chores[i]);

    // Fixed balanced tool split: 1 IC, 1 SS, 1 Aviel in Toolbox; 2 IC, 1 SS, 1 Aviel in Wave; 1 each boxed
    s.ready_tools.push(0); s.ready_tools.push(4); s.ready_tools.push(7);
    s.boxed_tools.push(3); s.boxed_tools.push(6); s.boxed_tools.push(9);
    uint8_t wbuf[22];
    uint8_t wn = 0;
    wbuf[wn++] = 1; wbuf[wn++] = 2; wbuf[wn++] = 5; wbuf[wn++] = 8;
    for (uint8_t i = 0; i < 18; ++i) wbuf[wn++] = static_cast<uint8_t>(10 + i);
    shuffle_with_mulberry(wbuf, wn, rng);
    for (uint8_t i = 0; i < wn; ++i) s.wave_deck.push(wbuf[i]);

    for (uint8_t i = 0; i < 9; ++i) s.seal_stack.push(i);
    s.shabbat_card = SHABBAT_BEGINS_CLOCK_IDX;
    telegraph_wave(s, false);
    return s;
}

static LockObs to_obs(const LockState& s) noexcept {
    LockObs o{};
    o.total_chores = s.total_chores;
    o.tide_mode = s.tide_mode;
    o.round_num = s.round_num;
    o.phase = s.phase;
    o.rooms_mask = s.rooms_mask;
    for (int h = 0; h < 4; ++h) {
        o.helper_pos[h] = s.helper_pos[h];
        o.carried[h] = s.carried[h];
    }
    o.active_helper = s.active_helper;
    o.acted_mask = s.acted_mask;
    o.actions_rem = s.actions_rem;
    o.mommy_free_used = s.mommy_free_used;
    o.ic_pick1 = s.ic_pick1;
    o.chore_row = s.chore_row;
    o.chore_deck_count = s.chore_deck.sz;
    o.done_count = s.done_chores.sz;
    o.ready_tools = s.ready_tools;
    for (uint8_t k = 0; k < 3; ++k) o.ready_tool_counts[k] = ready_tool_count(s, k);
    o.incoming_wave = s.incoming_wave;
    o.wave_deck_count = s.wave_deck.sz;
    for (uint8_t i = 0; i < s.wave_deck.sz; ++i) {
        uint8_t c = s.wave_deck.d[i];
        if (c < 10) ++o.rem_tool_counts[TOOL_KIND_BY_IDX[c]];
        else ++o.rem_sd_counts[event_card_type(c) - 3];
    }
    o.seal_stack_count = s.seal_stack.sz;
    uint32_t seen = s.done_mask;
    for (uint8_t i = 0; i < s.chore_row.sz; ++i) seen |= 1u << s.chore_row.d[i];
    for (int h = 0; h < 4; ++h) for (uint8_t i = 0; i < s.carried[h].sz; ++i) seen |= 1u << s.carried[h].d[i];
    o.seen_mission_mask = seen;
    return o;
}

static LockState determinize(const LockObs& o, FastRng& rng) noexcept {
    LockState s{};
    s.seed = rng.next_u32() | 1u;
    s.total_chores = o.total_chores;
    s.tide_mode = o.tide_mode;
    s.round_num = o.round_num;
    s.phase = o.phase;
    s.rooms_mask = o.rooms_mask;
    for (int i = 0; i < 12; ++i) s.room_ids[i] = static_cast<uint8_t>((slot_col(i)) * 3 + slot_row(i));
    for (int h = 0; h < 4; ++h) {
        s.helper_pos[h] = o.helper_pos[h];
        s.carried[h] = o.carried[h];
    }
    s.active_helper = o.active_helper;
    s.acted_mask = o.acted_mask;
    s.actions_rem = o.actions_rem;
    s.mommy_free_used = o.mommy_free_used;
    s.ic_pick1 = o.ic_pick1;
    s.chore_row = o.chore_row;
    s.ready_tools = o.ready_tools;
    s.incoming_wave = o.incoming_wave;

    uint8_t unseen_c[18];
    uint8_t nc = 0;
    for (uint8_t c = 0; c < 18; ++c) if ((o.seen_mission_mask & (1u << c)) == 0) unseen_c[nc++] = c;
    rng.shuffle(unseen_c, nc);
    for (uint8_t i = 0; i < o.chore_deck_count && i < nc; ++i) s.chore_deck.push(unseen_c[i]);
    for (uint8_t i = o.chore_deck_count; i < nc; ++i) s.boxed_chores.push(unseen_c[i]);

    // Wave deck exact multiset (no unrevealed tool IDs leak!)
    uint8_t wbuf[28];
    uint8_t wn = 0;
    uint8_t tid_cursor[3] = {0, 4, 7};
    for (uint8_t k = 0; k < 3; ++k) {
        for (uint8_t c = 0; c < o.rem_tool_counts[k]; ++c) wbuf[wn++] = tid_cursor[k]++;
    }
    uint8_t s_id_by_type[7][5]{};
    uint8_t s_id_n[7]{};
    for (uint8_t i = 0; i < 18; ++i) {
        uint8_t et = static_cast<uint8_t>(SLOW_EVENT_TYPE_BY_IDX[i] - 3);
        s_id_by_type[et][s_id_n[et]++] = static_cast<uint8_t>(10 + i);
    }
    for (int et = 0; et < 7; ++et) {
        for (uint8_t c = 0; c < o.rem_sd_counts[et] && c < s_id_n[et]; ++c) wbuf[wn++] = s_id_by_type[et][c];
    }
    rng.shuffle(wbuf, wn);
    for (uint8_t i = 0; i < wn; ++i) s.wave_deck.push(wbuf[i]);
    for (uint8_t i = 0; i < o.seal_stack_count; ++i) s.seal_stack.push(i);
    for (uint8_t i = 0; i < o.done_count; ++i) s.done_chores.push(i);
    return s;
}

static bool has_free_action(const LockState& s) noexcept {
    uint8_t act = s.active_helper;
    uint8_t sl = s.helper_pos[act];
    for (uint8_t h = 0; h < 4; ++h) {
        if (h != act && s.helper_pos[h] == sl) {
            if (!s.carried[act].empty() || !s.carried[h].empty()) return true;
        }
    }
    if (act == HELPER_MOMMY && !s.mommy_free_used && get_rs(s.rooms_mask, sl) != R_BLOCKED && get_rs(s.rooms_mask, sl) != R_SEALED) {
        uint8_t z = slot_col(sl);
        for (uint8_t i = 0; i < s.chore_row.sz; ++i) {
            if (CHORE_IS_ERRAND[s.chore_row.d[i]] && CHORE_START_ZONE[s.chore_row.d[i]] == z) return true;
        }
        for (uint8_t i = 0; i < s.carried[act].sz; ++i) {
            if (CHORE_END_ZONE[s.carried[act].d[i]] == static_cast<int8_t>(z)) return true;
        }
    }
    return false;
}

static void get_actions(const LockState& s, const LockCanon& canon, Vec<uint8_t, 48>& out, Mask72* mask = nullptr) noexcept {
    out.clear();
    if (mask) mask->clear();
    auto push = [&](uint8_t a) {
        if (mask && mask->test(a)) return;
        if (mask) mask->set(a);
        out.push(a);
    };
    if (s.phase == LPhase::PICK_HELPER) {
        for (uint8_t h = 0; h < 4; ++h) if ((s.acted_mask & (1u << h)) == 0) push(static_cast<uint8_t>(A_SNACK + h));
        return;
    }
    if (s.phase == LPhase::IC_PICK2) {
        push(A_IC_OK);
        for (uint8_t sl = static_cast<uint8_t>(s.ic_pick1 + 1); sl < 12; ++sl) {
            if (get_rs(s.rooms_mask, sl) == R_CLUTTERED) push(static_cast<uint8_t>(A_IC + sl));
        }
        return;
    }
    if (s.phase != LPhase::TURN) return;

    uint8_t act = s.active_helper;
    uint8_t sl = s.helper_pos[act];
    uint8_t rst = get_rs(s.rooms_mask, sl);
    uint8_t z = slot_col(sl);
    bool has_ap = (s.actions_rem > 0);
    bool m_free = (act == HELPER_MOMMY && !s.mommy_free_used);
    bool mate = false;
    for (uint8_t h = 0; h < 4; ++h) if (h != act && s.helper_pos[h] == sl) mate = true;

    if (has_ap) {
        for (uint8_t dst = 0; dst < 12; ++dst) {
            if (dst == sl || get_rs(s.rooms_mask, dst) == R_SEALED) continue;
            if (static_cast<int8_t>(dst) == canon.prev_move) continue;
            if (act == HELPER_MEKIMI || is_ortho4x3(sl, dst)) push(static_cast<uint8_t>(A_MOVE + dst));
        }
        if (!canon.did_ho) {
            if (rst == R_CLUTTERED || (rst == R_BLOCKED && (mate || act == HELPER_ABBA))) push(A_TIDY);
            if (mate && (rst == R_CLEAR || has_nael_boost(s, sl))) {
                for (uint8_t i = 0; i < s.chore_row.sz; ++i) {
                    if (!CHORE_IS_ERRAND[s.chore_row.d[i]] && CHORE_START_ZONE[s.chore_row.d[i]] == z) { push(A_TEAM); break; }
                }
            }
            if (ready_tool_count(s, TOOL_ICE_COFFEE) > 0) {
                for (uint8_t r = 0; r < 12; ++r) if (get_rs(s.rooms_mask, r) == R_CLUTTERED) push(static_cast<uint8_t>(A_IC + r));
            }
            if (ready_tool_count(s, TOOL_SNACK_SUMMONS) > 0) {
                for (uint8_t h = 0; h < 4; ++h) if (h != act && s.helper_pos[h] != sl) push(static_cast<uint8_t>(A_SNACK + h));
            }
            if (ready_tool_count(s, TOOL_EARLY_PREP) > 0 && s.incoming_wave.sz > 0) {
                uint8_t av_lim = std::min<uint8_t>(3, s.incoming_wave.sz);
                for (uint8_t i = 0; i < av_lim; ++i) push(static_cast<uint8_t>(A_AVIEL + i));
            }
        }
    }
    if ((has_ap || m_free) && (rst == R_CLEAR || (rst == R_CLUTTERED && act == HELPER_MOMMY))) {
        if (!canon.did_ho) {
            uint8_t ezm = 0;
            for (uint8_t i = 0; i < s.chore_row.sz; ++i) {
                uint8_t c = s.chore_row.d[i];
                if (CHORE_IS_ERRAND[c] && CHORE_START_ZONE[c] == z) {
                    uint8_t ez = static_cast<uint8_t>(CHORE_END_ZONE[c]);
                    if ((ezm & (1u << ez)) == 0) { ezm |= 1u << ez; push(static_cast<uint8_t>(A_PU + ez)); }
                }
            }
        }
        for (uint8_t i = 0; i < s.carried[act].sz; ++i) {
            if (CHORE_END_ZONE[s.carried[act].d[i]] == static_cast<int8_t>(z)) { push(A_DEL); break; }
        }
    }
    if (mate) {
        for (uint8_t h = 0; h < 4; ++h) {
            if (h == act || s.helper_pos[h] != sl) continue;
            uint8_t ezm = 0;
            for (uint8_t i = 0; i < s.carried[h].sz; ++i) ezm |= 1u << CHORE_END_ZONE[s.carried[h].d[i]];
            for (uint8_t ez = 0; ez < 4; ++ez) {
                int8_t code = static_cast<int8_t>((h << 2) | ez);
                if ((ezm & (1u << ez)) && code >= canon.last_ho) push(static_cast<uint8_t>(A_TAKE + code));
            }
        }
        uint8_t aez = 0;
        for (uint8_t i = 0; i < s.carried[act].sz; ++i) aez |= 1u << CHORE_END_ZONE[s.carried[act].d[i]];
        for (uint8_t h = 0; h < 4; ++h) {
            if (h == act || s.helper_pos[h] != sl) continue;
            for (uint8_t ez = 0; ez < 4; ++ez) {
                int8_t code = static_cast<int8_t>(16 | (h << 2) | ez);
                if ((aez & (1u << ez)) && code >= canon.last_ho) push(static_cast<uint8_t>(A_GIVE + ((h << 2) | ez)));
            }
        }
    }
    push(A_END);
}

static void end_helper_turn(LockState& s, LockCanon& canon, bool count_tel) noexcept {
    s.acted_mask |= static_cast<uint8_t>(1u << s.active_helper);
    canon.reset();
    uint8_t rem = static_cast<uint8_t>(4 - __builtin_popcount(s.acted_mask & 0xFu));
    if (rem == 0) {
        // Wave Crash!
        for (uint8_t i = 0; i < s.incoming_wave.sz; ++i) {
            uint8_t c = s.incoming_wave.d[i];
            s.event_discard.push(c);
            uint8_t sidx = static_cast<uint8_t>(c - 10);
            hit_zone_column(s, SLOW_ZONE1_BY_IDX[sidx], count_tel);
            if (s.phase == LPhase::LOST) return;
            if (SLOW_KIND_BY_IDX[sidx] == SLOW_DOUBLE_TROUBLE) {
                hit_zone_column(s, static_cast<uint8_t>(SLOW_ZONE2_BY_IDX[sidx]), count_tel);
                if (s.phase == LPhase::LOST) return;
            }
        }
        s.incoming_wave.clear();
        ++s.round_num;
        telegraph_wave(s, count_tel);
        return;
    }
    if (rem == 1) {
        for (uint8_t h = 0; h < 4; ++h) if ((s.acted_mask & (1u << h)) == 0) { s.active_helper = h; break; }
        ++s.total_turns;
        s.actions_rem = 2;
        s.mommy_free_used = false;
        s.phase = LPhase::TURN;
        return;
    }
    s.phase = LPhase::PICK_HELPER;
}

static void finish_step(LockState& s, LockCanon& canon, bool count_tel) noexcept {
    while (s.chore_row.sz < 4 && !s.chore_deck.empty()) s.chore_row.push(s.chore_deck.pop_front());
    if (s.done_chores.sz >= s.total_chores || (s.chore_row.empty() && s.chore_deck.empty() &&
        s.carried[0].empty() && s.carried[1].empty() && s.carried[2].empty() && s.carried[3].empty())) {
        s.phase = LPhase::WON;
        return;
    }
    s.phase = LPhase::TURN;
    s.ic_pick1 = -1;
    if (s.actions_rem == 0 && !has_free_action(s)) {
        end_helper_turn(s, canon, count_tel);
    }
}

static bool apply_action(LockState& s, LockCanon& canon, uint8_t a, bool count_tel) noexcept {
    if (s.phase == LPhase::PICK_HELPER) {
        if (a < A_SNACK || a >= A_SNACK + 4) return false;
        uint8_t h = static_cast<uint8_t>(a - A_SNACK);
        if (s.acted_mask & (1u << h)) return false;
        s.active_helper = h;
        ++s.total_turns;
        s.actions_rem = 2;
        s.mommy_free_used = false;
        s.phase = LPhase::TURN;
        canon.reset();
        return true;
    }
    if (s.phase == LPhase::IC_PICK2) {
        uint8_t tid = 255;
        for (uint8_t i = 0; i < s.ready_tools.sz; ++i) {
            if (TOOL_KIND_BY_IDX[s.ready_tools.d[i]] == TOOL_ICE_COFFEE) { tid = s.ready_tools.d[i]; break; }
        }
        if (tid == 255) return false;
        if (a >= A_IC && a < A_IC + 12) {
            uint8_t sl2 = static_cast<uint8_t>(a - A_IC);
            if (get_rs(s.rooms_mask, sl2) != R_CLUTTERED) return false;
            s.rooms_mask = set_rs(s.rooms_mask, sl2, R_CLEAR);
        } else if (a != A_IC_OK) return false;
        s.rooms_mask = set_rs(s.rooms_mask, static_cast<uint8_t>(s.ic_pick1), R_CLEAR);
        s.ready_tools.erase_first(tid);
        s.event_discard.push(tid);
        if (count_tel) ++s.ic_uses;
        --s.actions_rem;
        canon.prev_move = -1;
        finish_step(s, canon, count_tel);
        return true;
    }
    if (s.phase != LPhase::TURN) return false;
    uint8_t act = s.active_helper;
    uint8_t sl = s.helper_pos[act];
    uint8_t z = slot_col(sl);
    uint8_t rst = get_rs(s.rooms_mask, sl);

    if (a < 12) {
        if (s.actions_rem == 0 || get_rs(s.rooms_mask, a) == R_SEALED) return false;
        if (count_tel && act == HELPER_MEKIMI && !is_ortho4x3(sl, a)) ++s.mekimi_tc;
        canon.prev_move = static_cast<int8_t>(sl);
        canon.reset_ho();
        s.helper_pos[act] = a;
        --s.actions_rem;
        finish_step(s, canon, count_tel);
        return true;
    }
    if (a >= A_IC && a < A_IC + 12) {
        uint8_t sl1 = static_cast<uint8_t>(a - A_IC);
        if (s.actions_rem == 0 || get_rs(s.rooms_mask, sl1) != R_CLUTTERED) return false;
        bool has_hi = false;
        for (uint8_t s2 = static_cast<uint8_t>(sl1 + 1); s2 < 12; ++s2) if (get_rs(s.rooms_mask, s2) == R_CLUTTERED) { has_hi = true; break; }
        if (!has_hi) {
            uint8_t tid = 255;
            for (uint8_t i = 0; i < s.ready_tools.sz; ++i) if (TOOL_KIND_BY_IDX[s.ready_tools.d[i]] == TOOL_ICE_COFFEE) { tid = s.ready_tools.d[i]; break; }
            if (tid == 255) return false;
            s.rooms_mask = set_rs(s.rooms_mask, sl1, R_CLEAR);
            s.ready_tools.erase_first(tid);
            s.event_discard.push(tid);
            if (count_tel) ++s.ic_uses;
            --s.actions_rem;
            canon.prev_move = -1;
            finish_step(s, canon, count_tel);
            return true;
        }
        s.ic_pick1 = static_cast<int8_t>(sl1);
        s.phase = LPhase::IC_PICK2;
        return true;
    }
    if (a == A_TIDY) {
        if (s.actions_rem == 0 || (rst != R_CLUTTERED && rst != R_BLOCKED)) return false;
        bool solo = (rst == R_BLOCKED && act == HELPER_ABBA);
        if (solo) for (uint8_t h = 0; h < 4; ++h) if (h != HELPER_ABBA && s.helper_pos[h] == sl) solo = false;
        s.rooms_mask = set_rs(s.rooms_mask, sl, R_CLEAR);
        if (count_tel && solo) ++s.abba_solo;
        --s.actions_rem;
        canon.prev_move = -1;
        finish_step(s, canon, count_tel);
        return true;
    }
    if (a == A_TEAM) {
        if (s.actions_rem == 0) return false;
        int8_t ch = -1;
        for (uint8_t i = 0; i < s.chore_row.sz; ++i) {
            if (!CHORE_IS_ERRAND[s.chore_row.d[i]] && CHORE_START_ZONE[s.chore_row.d[i]] == z) { ch = s.chore_row.d[i]; break; }
        }
        if (ch < 0) return false;
        if (count_tel && rst == R_CLUTTERED && s.helper_pos[HELPER_NAEL] == sl) ++s.nael_lt;
        s.chore_row.erase_first(static_cast<uint8_t>(ch));
        s.done_chores.push(static_cast<uint8_t>(ch));
        s.done_mask |= 1u << ch;
        --s.actions_rem;
        canon.prev_move = -1;
        finish_step(s, canon, count_tel);
        return true;
    }
    if (a >= A_PU && a < A_PU + 4) {
        uint8_t ez = static_cast<uint8_t>(a - A_PU);
        bool mf = (act == HELPER_MOMMY && !s.mommy_free_used);
        if (s.actions_rem == 0 && !mf) return false;
        int8_t ch = -1;
        for (uint8_t i = 0; i < s.chore_row.sz; ++i) {
            uint8_t c = s.chore_row.d[i];
            if (CHORE_IS_ERRAND[c] && CHORE_START_ZONE[c] == z && CHORE_END_ZONE[c] == static_cast<int8_t>(ez)) { ch = c; break; }
        }
        if (ch < 0) return false;
        s.chore_row.erase_first(static_cast<uint8_t>(ch));
        s.carried[act].push(static_cast<uint8_t>(ch));
        if (mf) { s.mommy_free_used = true; if (count_tel) ++s.mommy_free; }
        else --s.actions_rem;
        canon.prev_move = -1;
        finish_step(s, canon, count_tel);
        return true;
    }
    if (a == A_DEL) {
        bool mf = (act == HELPER_MOMMY && !s.mommy_free_used);
        if (s.actions_rem == 0 && !mf) return false;
        int8_t ch = -1;
        for (uint8_t i = 0; i < s.carried[act].sz; ++i) {
            if (CHORE_END_ZONE[s.carried[act].d[i]] == static_cast<int8_t>(z)) { ch = s.carried[act].d[i]; break; }
        }
        if (ch < 0) return false;
        s.carried[act].erase_first(static_cast<uint8_t>(ch));
        s.done_chores.push(static_cast<uint8_t>(ch));
        s.done_mask |= 1u << ch;
        if (mf) { s.mommy_free_used = true; if (count_tel) ++s.mommy_free; }
        else --s.actions_rem;
        canon.prev_move = -1;
        finish_step(s, canon, count_tel);
        return true;
    }
    if (a >= A_SNACK && a < A_SNACK + 4) {
        uint8_t mate = static_cast<uint8_t>(a - A_SNACK);
        uint8_t tid = 255;
        for (uint8_t i = 0; i < s.ready_tools.sz; ++i) if (TOOL_KIND_BY_IDX[s.ready_tools.d[i]] == TOOL_SNACK_SUMMONS) { tid = s.ready_tools.d[i]; break; }
        if (tid == 255 || mate == act || s.helper_pos[mate] == sl) return false;
        s.helper_pos[mate] = sl;
        s.ready_tools.erase_first(tid);
        s.event_discard.push(tid);
        if (count_tel) ++s.snack_uses;
        --s.actions_rem;
        canon.prev_move = -1;
        canon.reset_ho();
        finish_step(s, canon, count_tel);
        return true;
    }
    if (a >= A_AVIEL && a < A_AVIEL + 3) {
        uint8_t wi = static_cast<uint8_t>(a - A_AVIEL);
        uint8_t tid = 255;
        for (uint8_t i = 0; i < s.ready_tools.sz; ++i) if (TOOL_KIND_BY_IDX[s.ready_tools.d[i]] == TOOL_EARLY_PREP) { tid = s.ready_tools.d[i]; break; }
        if (tid == 255 || wi >= s.incoming_wave.sz) return false;
        uint8_t card = s.incoming_wave.d[wi];
        s.incoming_wave.erase_first(card);
        s.boxed_slows.push(static_cast<uint8_t>(card - 10));
        s.ready_tools.erase_first(tid);
        s.boxed_tools.push(tid);
        if (count_tel) ++s.aviel_uses;
        --s.actions_rem;
        canon.prev_move = -1;
        finish_step(s, canon, count_tel);
        return true;
    }
    if (a == A_END) {
        end_helper_turn(s, canon, count_tel);
        return true;
    }
    if (a >= A_GIVE && a < A_TAKE) {
        uint8_t c16 = static_cast<uint8_t>(a - A_GIVE);
        uint8_t mate = c16 >> 2, ez = c16 & 3;
        int8_t ch = -1;
        for (uint8_t i = 0; i < s.carried[act].sz; ++i) if (CHORE_END_ZONE[s.carried[act].d[i]] == static_cast<int8_t>(ez)) { ch = s.carried[act].d[i]; break; }
        if (ch < 0 || s.helper_pos[mate] != sl) return false;
        s.carried[act].erase_first(static_cast<uint8_t>(ch));
        s.carried[mate].push(static_cast<uint8_t>(ch));
        canon.prev_move = -1; canon.did_ho = true; canon.last_ho = static_cast<int8_t>(16 | c16);
        finish_step(s, canon, count_tel);
        return true;
    }
    if (a >= A_TAKE && a < NUM_ACTS) {
        uint8_t c16 = static_cast<uint8_t>(a - A_TAKE);
        uint8_t mate = c16 >> 2, ez = c16 & 3;
        int8_t ch = -1;
        for (uint8_t i = 0; i < s.carried[mate].sz; ++i) if (CHORE_END_ZONE[s.carried[mate].d[i]] == static_cast<int8_t>(ez)) { ch = s.carried[mate].d[i]; break; }
        if (ch < 0 || s.helper_pos[mate] != sl) return false;
        s.carried[mate].erase_first(static_cast<uint8_t>(ch));
        s.carried[act].push(static_cast<uint8_t>(ch));
        canon.prev_move = -1; canon.did_ho = true; canon.last_ho = static_cast<int8_t>(c16);
        finish_step(s, canon, count_tel);
        return true;
    }
    return false;
}

static uint8_t choose_casual(const LockState& s, const LockCanon& canon) noexcept {
    Vec<uint8_t, 48> acts;
    Mask72 m;
    get_actions(s, canon, acts, &m);
    if (s.phase == LPhase::PICK_HELPER) return acts.d[0];
    if (s.phase == LPhase::IC_PICK2) return (acts.sz > 1) ? acts.d[1] : A_IC_OK;
    if (m.test(A_DEL)) return A_DEL;
    if (m.test(A_TEAM)) return A_TEAM;
    for (uint8_t ez = 0; ez < 4; ++ez) if (m.test(static_cast<uint8_t>(A_PU + ez))) return static_cast<uint8_t>(A_PU + ez);
    // Use Aviel if incoming wave would seal a room
    if (ready_tool_count(s, TOOL_EARLY_PREP) > 0 && s.incoming_wave.sz > 0) {
        uint8_t av_lim = std::min<uint8_t>(3, s.incoming_wave.sz);
        for (uint8_t i = 0; i < av_lim; ++i) {
            uint8_t sidx = static_cast<uint8_t>(s.incoming_wave.d[i] - 10);
            uint8_t z = SLOW_ZONE1_BY_IDX[sidx];
            int8_t top_r = -1;
            for (int r = 2; r >= 0; --r) if (get_rs(s.rooms_mask, static_cast<uint8_t>(r * 4 + z)) != R_SEALED) { top_r = r; break; }
            if (top_r >= 0 && get_rs(s.rooms_mask, static_cast<uint8_t>(top_r * 4 + z)) == R_BLOCKED && m.test(static_cast<uint8_t>(A_AVIEL + i))) {
                return static_cast<uint8_t>(A_AVIEL + i);
            }
        }
    }
    if (m.test(A_TIDY)) {
        uint8_t sl = s.helper_pos[s.active_helper];
        if (get_rs(s.rooms_mask, sl) == R_BLOCKED) return A_TIDY;
    }
    // Move closer to nearest useful mission zone
    uint8_t act = s.active_helper;
    uint8_t tmask = 0;
    for (uint8_t i = 0; i < s.carried[act].sz; ++i) tmask |= 1u << CHORE_END_ZONE[s.carried[act].d[i]];
    if (tmask == 0) {
        for (uint8_t i = 0; i < s.chore_row.sz; ++i) tmask |= 1u << CHORE_START_ZONE[s.chore_row.d[i]];
    }
    int best_d = 99;
    uint8_t best_mv = A_END;
    for (uint8_t dst = 0; dst < 12; ++dst) {
        if (!m.test(dst)) continue;
        for (uint8_t tgt = 0; tgt < 12; ++tgt) {
            if (get_rs(s.rooms_mask, tgt) == R_SEALED) continue;
            if ((tmask & (1u << slot_col(tgt))) == 0) continue;
            int d = hdist4x3(act, dst, tgt);
            if (get_rs(s.rooms_mask, tgt) == R_BLOCKED) d += 2;
            if (d < best_d) { best_d = d; best_mv = dst; }
        }
    }
    if (best_mv != A_END) return best_mv;
    if (m.test(A_TIDY)) return A_TIDY;
    return A_END;
}

static float rollout_casual(LockState s, LockCanon canon) noexcept {
    int g = 0;
    while (s.phase != LPhase::WON && s.phase != LPhase::LOST && g < 160) {
        ++g;
        uint8_t a = choose_casual(s, canon);
        if (!apply_action(s, canon, a, false)) break;
    }
    if (s.phase == LPhase::WON) return 1.0f;
    if (s.phase == LPhase::LOST) return 0.0f;
    return 0.3f * static_cast<float>(s.done_chores.sz) / std::max<uint8_t>(1, s.total_chores);
}

// ---------------------------------------------------------------------------
// Spatial-Equivariant Neural Net (12 slots -> Value + Policy[72])
// ---------------------------------------------------------------------------
constexpr int SF = 24;
constexpr int GF = 64;
constexpr int SH = 16;
constexpr int H1 = 48;
constexpr int H2 = 24;
constexpr int GLOB_ACTS = NUM_ACTS - 24;  // 48 (actions 24..71)

struct alignas(32) LockFeat {
    float sx[12][SF];
    float gx[GF];
};

static void extract_feat(const LockObs& o, const Mask72& m, LockFeat& out) noexcept {
    std::memset(&out, 0, sizeof(out));
    uint8_t z_inc[4]{};
    for (uint8_t i = 0; i < o.incoming_wave.sz; ++i) {
        uint8_t sidx = static_cast<uint8_t>(o.incoming_wave.d[i] - 10);
        ++z_inc[SLOW_ZONE1_BY_IDX[sidx]];
        if (SLOW_KIND_BY_IDX[sidx] == SLOW_DOUBLE_TROUBLE) ++z_inc[SLOW_ZONE2_BY_IDX[sidx]];
    }
    uint8_t z_tc[4]{}, z_pu[4]{}, z_del[4]{}, z_seal[4]{};
    uint8_t carried_tot = 0;
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) {
        uint8_t c = o.chore_row.d[i];
        if (CHORE_IS_ERRAND[c]) ++z_pu[CHORE_START_ZONE[c]];
        else ++z_tc[CHORE_START_ZONE[c]];
    }
    for (uint8_t h = 0; h < 4; ++h) {
        for (uint8_t i = 0; i < o.carried[h].sz; ++i) {
            ++z_del[CHORE_END_ZONE[o.carried[h].d[i]]];
            ++carried_tot;
        }
    }
    for (uint8_t sl = 0; sl < 12; ++sl) {
        float* f = out.sx[sl];
        uint8_t st = get_rs(o.rooms_mask, sl);
        uint8_t z = slot_col(sl);
        if (st == R_SEALED) ++z_seal[z];
        int k = 0;
        f[k++] = (st == R_CLEAR); f[k++] = (st == R_CLUTTERED);
        f[k++] = (st == R_BLOCKED); f[k++] = (st == R_SEALED);
        for (uint8_t zi = 0; zi < 4; ++zi) f[k++] = (z == zi);
        f[k++] = static_cast<float>(slot_row(sl)) * 0.5f;
        for (uint8_t h = 0; h < 4; ++h) f[k++] = (o.helper_pos[h] == sl);
        f[k++] = (o.helper_pos[o.active_helper] == sl);
        f[k++] = static_cast<float>(hdist4x3(o.active_helper, o.helper_pos[o.active_helper], sl)) * 0.25f;
        f[k++] = m.test(static_cast<uint8_t>(A_MOVE + sl));
        f[k++] = m.test(static_cast<uint8_t>(A_IC + sl));
        f[k++] = static_cast<float>(z_inc[z]) * 0.5f;
        f[k++] = static_cast<float>(z_tc[z]) * 0.5f;
        f[k++] = static_cast<float>(z_pu[z]) * 0.5f;
        f[k++] = static_cast<float>(z_del[z]) * 0.5f;
        f[k++] = (o.ic_pick1 == static_cast<int8_t>(sl));
        f[k++] = (o.helper_pos[HELPER_ABBA] == sl && st == R_CLUTTERED);
        f[k++] = (st == R_BLOCKED && z_inc[z] > 0);
    }
    float* g = out.gx;
    int gi = 0;
    for (uint8_t h = 0; h < 4; ++h) g[gi++] = (o.active_helper == h);
    for (uint8_t h = 0; h < 4; ++h) g[gi++] = (o.acted_mask & (1u << h)) ? 1.0f : 0.0f;
    g[gi++] = (o.phase == LPhase::PICK_HELPER);
    g[gi++] = (o.phase == LPhase::IC_PICK2);
    g[gi++] = static_cast<float>(o.actions_rem) * 0.5f;
    g[gi++] = (o.active_helper == HELPER_MOMMY && !o.mommy_free_used);
    g[gi++] = static_cast<float>(o.done_count) / std::max<uint8_t>(1, o.total_chores);
    g[gi++] = static_cast<float>(carried_tot) * 0.2f;
    g[gi++] = static_cast<float>(o.chore_deck_count) * 0.1f;
    g[gi++] = static_cast<float>(o.wave_deck_count) / 22.0f;
    g[gi++] = (o.wave_deck_count < 6);
    g[gi++] = static_cast<float>(o.seal_stack_count) / 9.0f;
    for (uint8_t k = 0; k < 3; ++k) g[gi++] = static_cast<float>(o.ready_tool_counts[k]) * 0.33f;
    for (uint8_t z = 0; z < 4; ++z) {
        g[gi++] = static_cast<float>(z_inc[z]) * 0.5f;
        g[gi++] = static_cast<float>(z_seal[z]) * 0.33f;
        g[gi++] = static_cast<float>(z_tc[z]) * 0.5f;
        g[gi++] = static_cast<float>(z_pu[z]) * 0.5f;
        g[gi++] = static_cast<float>(z_del[z]) * 0.5f;
    }
    for (uint8_t i = 0; i < 7; ++i) g[gi++] = static_cast<float>(o.rem_sd_counts[i]) / 4.0f;
    for (uint8_t k = 0; k < 3; ++k) g[gi++] = static_cast<float>(o.rem_tool_counts[k]) * 0.5f;
    uint8_t ast = get_rs(o.rooms_mask, o.helper_pos[o.active_helper]);
    g[gi++] = (ast == R_CLEAR); g[gi++] = (ast == R_CLUTTERED); g[gi++] = (ast == R_BLOCKED);
    for (uint8_t z = 0; z < 4; ++z) g[gi++] = (slot_col(o.helper_pos[o.active_helper]) == z);
    g[gi++] = (o.incoming_wave.sz > 0); g[gi++] = (o.incoming_wave.sz > 1); g[gi++] = (o.incoming_wave.sz > 2);
    g[gi++] = (o.incoming_wave.sz > 3); g[gi++] = static_cast<float>(o.tide_mode) * 0.5f;
}

struct LockNet {
    bool is_pol = false;
    static constexpr size_t OFF_WS = 0;
    static constexpr size_t OFF_BS = OFF_WS + SF * SH;
    static constexpr size_t OFF_W1 = OFF_BS + SH;
    static constexpr size_t OFF_B1 = OFF_W1 + (SH * 2 + GF) * H1;
    static constexpr size_t OFF_W2 = OFF_B1 + H1;
    static constexpr size_t OFF_B2 = OFF_W2 + H1 * H2;
    static constexpr size_t OFF_H = OFF_B2 + H2;
    static constexpr size_t V_N = OFF_H + H2 + 1;
    static constexpr size_t P_N = OFF_H + (SH + H2) * 2 + 2 + H2 * GLOB_ACTS + GLOB_ACTS;
    std::vector<float> p;

    void init(bool pol, FastRng& rng) {
        is_pol = pol;
        p.assign(pol ? P_N : V_N, 0.0f);
        auto rand_fill = [&](size_t off, size_t n, float sc) {
            for (size_t i = 0; i < n; ++i) p[off + i] = (rng.next_float() * 2.0f - 1.0f) * sc;
        };
        rand_fill(OFF_WS, SF * SH, std::sqrt(2.0f / SF));
        rand_fill(OFF_W1, (SH * 2 + GF) * H1, std::sqrt(2.0f / (SH * 2 + GF)));
        rand_fill(OFF_W2, H1 * H2, std::sqrt(2.0f / H1));
        if (!pol) rand_fill(OFF_H, H2, 0.1f);
        else rand_fill(OFF_H, (SH + H2) * 2, 0.1f), rand_fill(OFF_H + (SH + H2) * 2 + 2, H2 * GLOB_ACTS, 0.1f);
    }

    float fwd_val(const LockFeat& f, float* grads = nullptr, float target = 0.0f) const noexcept {
        float sa[12][SH]{}, ti[SH * 2 + GF]{}, h1[H1]{}, h2[H2]{};
        uint8_t mx[SH]{};
        for (int s = 0; s < 12; ++s) {
            for (int j = 0; j < SH; ++j) {
                float acc = p[OFF_BS + j];
                for (int i = 0; i < SF; ++i) acc += f.sx[s][i] * p[OFF_WS + j * SF + i];
                sa[s][j] = acc > 0.0f ? acc : 0.0f;
            }
        }
        for (int j = 0; j < SH; ++j) {
            float sum = 0.0f, m = -1e30f;
            for (int s = 0; s < 12; ++s) { sum += sa[s][j]; if (sa[s][j] > m) { m = sa[s][j]; mx[j] = static_cast<uint8_t>(s); } }
            ti[j] = sum * (1.0f / 12.0f); ti[SH + j] = m;
        }
        std::memcpy(ti + SH * 2, f.gx, sizeof(f.gx));
        for (int j = 0; j < H1; ++j) {
            float acc = p[OFF_B1 + j];
            for (int i = 0; i < SH * 2 + GF; ++i) acc += ti[i] * p[OFF_W1 + j * (SH * 2 + GF) + i];
            h1[j] = acc > 0.0f ? acc : 0.0f;
        }
        for (int j = 0; j < H2; ++j) {
            float acc = p[OFF_B2 + j];
            for (int i = 0; i < H1; ++i) acc += h1[i] * p[OFF_W2 + j * H1 + i];
            h2[j] = acc > 0.0f ? acc : 0.0f;
        }
        float logit = p[OFF_H + H2];
        for (int i = 0; i < H2; ++i) logit += h2[i] * p[OFF_H + i];
        float prob = 1.0f / (1.0f + std::exp(-std::clamp(logit, -20.0f, 20.0f)));
        if (!grads) return prob;

        float dl = prob - target;
        grads[OFF_H + H2] += dl;
        float dh2[H2]{};
        for (int i = 0; i < H2; ++i) { grads[OFF_H + i] += dl * h2[i]; dh2[i] = dl * p[OFF_H + i]; }
        float dh1[H1]{};
        for (int j = 0; j < H2; ++j) {
            if (h2[j] <= 0.0f) continue;
            grads[OFF_B2 + j] += dh2[j];
            for (int i = 0; i < H1; ++i) { grads[OFF_W2 + j * H1 + i] += dh2[j] * h1[i]; dh1[i] += dh2[j] * p[OFF_W2 + j * H1 + i]; }
        }
        float dti[SH * 2 + GF]{};
        for (int j = 0; j < H1; ++j) {
            if (h1[j] <= 0.0f) continue;
            grads[OFF_B1 + j] += dh1[j];
            for (int i = 0; i < SH * 2 + GF; ++i) { grads[OFF_W1 + j * (SH * 2 + GF) + i] += dh1[j] * ti[i]; dti[i] += dh1[j] * p[OFF_W1 + j * (SH * 2 + GF) + i]; }
        }
        for (int j = 0; j < SH; ++j) {
            float dm = dti[j] * (1.0f / 12.0f);
            for (int s = 0; s < 12; ++s) {
                if (sa[s][j] <= 0.0f) continue;
                float ds = dm + (s == mx[j] ? dti[SH + j] : 0.0f);
                grads[OFF_BS + j] += ds;
                for (int i = 0; i < SF; ++i) grads[OFF_WS + j * SF + i] += ds * f.sx[s][i];
            }
        }
        float pt = std::clamp(prob, 1e-6f, 1.0f - 1e-6f);
        return -(target * std::log(pt) + (1.0f - target) * std::log(1.0f - pt));
    }

    float fwd_pol(const LockFeat& f, const Mask72& m, float* out_probs, float* grads = nullptr, const float* target_pi = nullptr) const noexcept {
        float sa[12][SH]{}, ti[SH * 2 + GF]{}, h1[H1]{}, h2[H2]{}, logits[NUM_ACTS]{};
        uint8_t mx[SH]{};
        for (int s = 0; s < 12; ++s) {
            for (int j = 0; j < SH; ++j) {
                float acc = p[OFF_BS + j];
                for (int i = 0; i < SF; ++i) acc += f.sx[s][i] * p[OFF_WS + j * SF + i];
                sa[s][j] = acc > 0.0f ? acc : 0.0f;
            }
        }
        for (int j = 0; j < SH; ++j) {
            float sum = 0.0f, mv = -1e30f;
            for (int s = 0; s < 12; ++s) { sum += sa[s][j]; if (sa[s][j] > mv) { mv = sa[s][j]; mx[j] = static_cast<uint8_t>(s); } }
            ti[j] = sum * (1.0f / 12.0f); ti[SH + j] = mv;
        }
        std::memcpy(ti + SH * 2, f.gx, sizeof(f.gx));
        for (int j = 0; j < H1; ++j) {
            float acc = p[OFF_B1 + j];
            for (int i = 0; i < SH * 2 + GF; ++i) acc += ti[i] * p[OFF_W1 + j * (SH * 2 + GF) + i];
            h1[j] = acc > 0.0f ? acc : 0.0f;
        }
        for (int j = 0; j < H2; ++j) {
            float acc = p[OFF_B2 + j];
            for (int i = 0; i < H1; ++i) acc += h1[i] * p[OFF_W2 + j * H1 + i];
            h2[j] = acc > 0.0f ? acc : 0.0f;
        }
        constexpr size_t OFF_PB = OFF_H + (SH + H2) * 2;
        constexpr size_t OFF_PG = OFF_PB + 2;
        constexpr size_t OFF_PGB = OFF_PG + H2 * GLOB_ACTS;
        for (int s = 0; s < 12; ++s) {
            for (int hd = 0; hd < 2; ++hd) {
                float acc = p[OFF_PB + hd];
                size_t wo = OFF_H + hd * (SH + H2);
                for (int i = 0; i < SH; ++i) acc += sa[s][i] * p[wo + i];
                for (int i = 0; i < H2; ++i) acc += h2[i] * p[wo + SH + i];
                logits[hd * 12 + s] = acc;
            }
        }
        for (int a = 0; a < GLOB_ACTS; ++a) {
            float acc = p[OFF_PGB + a];
            for (int i = 0; i < H2; ++i) acc += h2[i] * p[OFF_PG + a * H2 + i];
            logits[24 + a] = acc;
        }
        float mx_l = -1e30f;
        for (uint8_t a = 0; a < NUM_ACTS; ++a) if (m.test(a) && logits[a] > mx_l) mx_l = logits[a];
        float sum_e = 0.0f;
        for (uint8_t a = 0; a < NUM_ACTS; ++a) {
            if (m.test(a)) { out_probs[a] = std::exp(logits[a] - mx_l); sum_e += out_probs[a]; }
            else out_probs[a] = 0.0f;
        }
        float inv = sum_e > 0.0f ? 1.0f / sum_e : 0.0f;
        for (uint8_t a = 0; a < NUM_ACTS; ++a) out_probs[a] *= inv;
        if (!grads || !target_pi) return 0.0f;

        float loss = 0.0f;
        float dl[NUM_ACTS]{};
        for (uint8_t a = 0; a < NUM_ACTS; ++a) {
            if (!m.test(a)) continue;
            if (target_pi[a] > 0.0f) loss -= target_pi[a] * std::log(std::max(out_probs[a], 1e-7f));
            dl[a] = out_probs[a] - target_pi[a];
        }
        float dh2[H2]{}, dsa_ex[12][SH]{};
        for (int s = 0; s < 12; ++s) {
            for (int hd = 0; hd < 2; ++hd) {
                float g0 = dl[hd * 12 + s];
                grads[OFF_PB + hd] += g0;
                size_t wo = OFF_H + hd * (SH + H2);
                for (int i = 0; i < SH; ++i) { grads[wo + i] += g0 * sa[s][i]; dsa_ex[s][i] += g0 * p[wo + i]; }
                for (int i = 0; i < H2; ++i) { grads[wo + SH + i] += g0 * h2[i]; dh2[i] += g0 * p[wo + SH + i]; }
            }
        }
        for (int a = 0; a < GLOB_ACTS; ++a) {
            float ga = dl[24 + a];
            grads[OFF_PGB + a] += ga;
            for (int i = 0; i < H2; ++i) { grads[OFF_PG + a * H2 + i] += ga * h2[i]; dh2[i] += ga * p[OFF_PG + a * H2 + i]; }
        }
        float dh1[H1]{};
        for (int j = 0; j < H2; ++j) {
            if (h2[j] <= 0.0f) continue;
            grads[OFF_B2 + j] += dh2[j];
            for (int i = 0; i < H1; ++i) { grads[OFF_W2 + j * H1 + i] += dh2[j] * h1[i]; dh1[i] += dh2[j] * p[OFF_W2 + j * H1 + i]; }
        }
        float dti[SH * 2 + GF]{};
        for (int j = 0; j < H1; ++j) {
            if (h1[j] <= 0.0f) continue;
            grads[OFF_B1 + j] += dh1[j];
            for (int i = 0; i < SH * 2 + GF; ++i) { grads[OFF_W1 + j * (SH * 2 + GF) + i] += dh1[j] * ti[i]; dti[i] += dh1[j] * p[OFF_W1 + j * (SH * 2 + GF) + i]; }
        }
        for (int j = 0; j < SH; ++j) {
            float dm = dti[j] * (1.0f / 12.0f);
            for (int s = 0; s < 12; ++s) {
                if (sa[s][j] <= 0.0f) continue;
                float ds = dsa_ex[s][j] + dm + (s == mx[j] ? dti[SH + j] : 0.0f);
                grads[OFF_BS + j] += ds;
                for (int i = 0; i < SF; ++i) grads[OFF_WS + j * SF + i] += ds * f.sx[s][i];
            }
        }
        return loss;
    }
};

struct LockModel {
    LockNet v, pi;
    void init(uint64_t seed) { FastRng rng(seed); v.init(false, rng); pi.init(true, rng); }
    bool save(const std::string& path) const {
        std::ofstream ofs(path, std::ios::binary);
        if (!ofs) return false;
        uint32_t hdr[4] = {0x4C4F434Bu, 1u, static_cast<uint32_t>(v.p.size()), static_cast<uint32_t>(pi.p.size())};
        ofs.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
        ofs.write(reinterpret_cast<const char*>(v.p.data()), static_cast<std::streamsize>(v.p.size() * 4));
        ofs.write(reinterpret_cast<const char*>(pi.p.data()), static_cast<std::streamsize>(pi.p.size() * 4));
        return ofs.good();
    }
    bool load(const std::string& path) {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs) return false;
        uint32_t hdr[4]{};
        ifs.read(reinterpret_cast<char*>(hdr), sizeof(hdr));
        if (hdr[0] != 0x4C4F434Bu || hdr[2] != LockNet::V_N || hdr[3] != LockNet::P_N) return false;
        v.is_pol = false; pi.is_pol = true;
        v.p.resize(hdr[2]); pi.p.resize(hdr[3]);
        ifs.read(reinterpret_cast<char*>(v.p.data()), static_cast<std::streamsize>(hdr[2] * 4));
        ifs.read(reinterpret_cast<char*>(pi.p.data()), static_cast<std::streamsize>(hdr[3] * 4));
        return ifs.good();
    }
};

static uint8_t search_ismcts(
    const LockObs& root_obs,
    const LockCanon& root_canon,
    const LockModel* model,
    int sims,
    bool add_noise,
    float temp,
    FastRng& rng,
    float* out_pi = nullptr,
    float* out_q = nullptr) noexcept {
    LockState rdet = determinize(root_obs, rng);
    Vec<uint8_t, 48> racts;
    Mask72 rmask;
    get_actions(rdet, root_canon, racts, &rmask);
    if (racts.sz <= 1) {
        uint8_t a = racts.empty() ? A_END : racts.d[0];
        if (out_pi) { std::memset(out_pi, 0, NUM_ACTS * 4); out_pi[a] = 1.0f; }
        if (out_q) *out_q = 0.5f;
        return a;
    }

    float priors[NUM_ACTS]{};
    if (model) {
        LockFeat feat;
        extract_feat(root_obs, rmask, feat);
        model->pi.fwd_pol(feat, rmask, priors);
    } else {
        float u = 1.0f / static_cast<float>(racts.sz);
        for (uint8_t i = 0; i < racts.sz; ++i) priors[racts.d[i]] = u;
    }
    if (add_noise) {
        for (uint8_t i = 0; i < racts.sz; ++i) {
            uint8_t a = racts.d[i];
            float n = -std::log(std::max(1e-6f, rng.next_float()));
            priors[a] = 0.75f * priors[a] + 0.25f * (n / static_cast<float>(racts.sz));
        }
        float sum = 0.0f;
        for (uint8_t i = 0; i < racts.sz; ++i) sum += priors[racts.d[i]];
        if (sum > 0.0f) for (uint8_t i = 0; i < racts.sz; ++i) priors[racts.d[i]] /= sum;
    }

    // Fast 1-ply root-plus-rollout / 2-ply SO-ISMCTS (super fast & zero leak!)
    struct Node {
        uint32_t visits = 0;
        float v_sum = 0.0f;
        float v_prior = 0.5f;
        std::vector<uint8_t> acts;
        std::vector<float> pr;
        std::vector<uint32_t> n;
        std::vector<float> w;
        std::vector<int32_t> ch;
    };
    std::vector<Node> tree;
    tree.reserve(256);
    tree.push_back(Node{});
    tree[0].acts.assign(racts.d, racts.d + racts.sz);
    tree[0].pr.reserve(racts.sz);
    tree[0].n.assign(racts.sz, 0);
    tree[0].w.assign(racts.sz, 0.0f);
    tree[0].ch.assign(racts.sz, -1);
    for (uint8_t i = 0; i < racts.sz; ++i) tree[0].pr.push_back(priors[racts.d[i]]);
    if (model) {
        LockFeat feat;
        extract_feat(root_obs, rmask, feat);
        tree[0].v_prior = model->v.fwd_val(feat);
    }

    for (int sim = 0; sim < sims; ++sim) {
        LockState d = determinize(root_obs, rng);
        LockCanon c = root_canon;
        int32_t cur = 0;
        int32_t path_n[24], path_e[24];
        int plen = 0;
        float val = 0.5f;
        bool done = false;
        while (plen < 20) {
            Node& nd = tree[static_cast<size_t>(cur)];
            float sn = std::sqrt(static_cast<float>(nd.visits + 1));
            int best_i = 0;
            float best_s = -1e30f;
            float fpu = std::clamp(nd.v_prior - 0.1f, 0.0f, 1.0f);
            for (size_t i = 0; i < nd.acts.size(); ++i) {
                float q = (nd.n[i] > 0) ? (nd.w[i] / static_cast<float>(nd.n[i])) : fpu;
                float u = 0.85f * nd.pr[i] * sn / static_cast<float>(1 + nd.n[i]);
                if (q + u > best_s) { best_s = q + u; best_i = static_cast<int>(i); }
            }
            uint8_t a = nd.acts[static_cast<size_t>(best_i)];
            path_n[plen] = cur; path_e[plen] = best_i; ++plen;
            apply_action(d, c, a, false);
            if (d.phase == LPhase::WON) { val = 1.0f; done = true; break; }
            if (d.phase == LPhase::LOST) { val = 0.0f; done = true; break; }

            int32_t ch = nd.ch[static_cast<size_t>(best_i)];
            if (ch < 0 && nd.n[static_cast<size_t>(best_i)] >= 2 && tree.size() < 240) {
                LockObs co = to_obs(d);
                Vec<uint8_t, 48> ca;
                Mask72 cm;
                get_actions(d, c, ca, &cm);
                if (!ca.empty()) {
                    ch = static_cast<int32_t>(tree.size());
                    tree[static_cast<size_t>(cur)].ch[static_cast<size_t>(best_i)] = ch;
                    Node child;
                    child.acts.assign(ca.d, ca.d + ca.sz);
                    child.n.assign(ca.sz, 0);
                    child.w.assign(ca.sz, 0.0f);
                    child.ch.assign(ca.sz, -1);
                    float cp[NUM_ACTS]{};
                    if (model) {
                        LockFeat cf;
                        extract_feat(co, cm, cf);
                        model->pi.fwd_pol(cf, cm, cp);
                        child.v_prior = model->v.fwd_val(cf);
                    } else {
                        float u = 1.0f / static_cast<float>(ca.sz);
                        for (uint8_t i = 0; i < ca.sz; ++i) cp[ca.d[i]] = u;
                    }
                    for (uint8_t i = 0; i < ca.sz; ++i) child.pr.push_back(cp[ca.d[i]]);
                    val = model ? child.v_prior : rollout_casual(d, c);
                    tree.push_back(std::move(child));
                    done = true;
                    break;
                }
            }
            if (ch >= 0) {
                cur = ch;
            } else {
                if (model) {
                    LockObs co = to_obs(d);
                    Mask72 cm;
                    Vec<uint8_t, 48> ca;
                    get_actions(d, c, ca, &cm);
                    LockFeat cf;
                    extract_feat(co, cm, cf);
                    val = model->v.fwd_val(cf);
                } else {
                    val = rollout_casual(d, c);
                }
                done = true;
                break;
            }
        }
        if (!done) {
            val = model ? tree[static_cast<size_t>(cur)].v_prior : rollout_casual(d, c);
        }
        for (int p = 0; p < plen; ++p) {
            Node& nd = tree[static_cast<size_t>(path_n[p])];
            ++nd.visits;
            nd.v_sum += val;
            ++nd.n[static_cast<size_t>(path_e[p])];
            nd.w[static_cast<size_t>(path_e[p])] += val;
        }
    }

    const Node& rt = tree[0];
    uint8_t best_a = rt.acts[0];
    uint32_t best_n = 0;
    float best_q = -1.0f;
    float tot_n = 0.0f;
    for (size_t i = 0; i < rt.acts.size(); ++i) tot_n += static_cast<float>(rt.n[i]);
    if (out_pi) {
        std::memset(out_pi, 0, NUM_ACTS * 4);
        for (size_t i = 0; i < rt.acts.size(); ++i) out_pi[rt.acts[i]] = tot_n > 0.0f ? static_cast<float>(rt.n[i]) / tot_n : 0.0f;
    }
    if (temp > 0.05f && tot_n > 0.0f) {
        float u = rng.next_float() * tot_n;
        float acc = 0.0f;
        for (size_t i = 0; i < rt.acts.size(); ++i) {
            acc += static_cast<float>(rt.n[i]);
            if (acc >= u) { best_a = rt.acts[i]; break; }
        }
    } else {
        for (size_t i = 0; i < rt.acts.size(); ++i) {
            float q = rt.n[i] > 0 ? rt.w[i] / static_cast<float>(rt.n[i]) : 0.0f;
            if (rt.n[i] > best_n || (rt.n[i] == best_n && q > best_q)) {
                best_n = rt.n[i]; best_q = q; best_a = rt.acts[i];
            }
        }
    }
    if (out_q) *out_q = rt.visits > 0 ? rt.v_sum / static_cast<float>(rt.visits) : 0.5f;
    return best_a;
}

static const char* tide_name(uint8_t tm) noexcept {
    return (tm == 2) ? "high-tide" : ((tm == 1) ? "mid-tide" : "raw");
}

static void run_tests() {
    FastRng rng(991122ULL);
    int invar = 0;
    for (uint8_t tm = 0; tm < 3; ++tm) {
        uint8_t tc = (tm == 2) ? 13 : 10;
        int inv_cap = (tm + 1) * 10;
        for (int gi = 0; gi < 100; ++gi) {
            LockState s = create_initial(tc, static_cast<uint32_t>(7000 + tm * 500 + gi), tm);
            LockCanon c;
            std::string err;
            for (int st = 0; st < 200 && s.phase != LPhase::WON && s.phase != LPhase::LOST; ++st) {
                if (!verify_72(s, &err)) { std::cerr << "FAIL 72 (tm=" << int(tm) << "): " << err << "\n"; std::exit(1); }
                LockObs o = to_obs(s);
                if (invar < inv_cap && s.round_num >= 2 && s.phase == LPhase::TURN) {
                    LockState p = s;
                    if (p.wave_deck.sz > 1) rng.shuffle(p.wave_deck.d, p.wave_deck.sz);
                    if (p.chore_deck.sz > 1) rng.shuffle(p.chore_deck.d, p.chore_deck.sz);
                    p.seed ^= 0xDEADBEEFu;
                    LockObs po = to_obs(p);
                    if (!(po == o)) { std::cerr << "FAIL obs leak!\n"; std::exit(1); }
                    FastRng r1(1234ULL + invar), r2(1234ULL + invar);
                    uint8_t a1 = search_ismcts(o, c, nullptr, 40, false, 0.0f, r1);
                    uint8_t a2 = search_ismcts(po, c, nullptr, 40, false, 0.0f, r2);
                    if (a1 != a2) { std::cerr << "FAIL ISMCTS invariance!\n"; std::exit(1); }
                    ++invar;
                }
                uint8_t a = (gi < 50) ? choose_casual(s, c) : [&]() {
                    Vec<uint8_t, 48> acts; get_actions(s, c, acts); return acts.d[rng.next_below(acts.sz)];
                }();
                if (!apply_action(s, c, a, true)) { std::cerr << "FAIL apply (tm=" << int(tm) << ")!\n"; std::exit(1); }
            }
        }
    }
    std::cout << "[PASS] Shabbat Lockdown verified (raw + mid-tide + high-tide): 300/300 games 72-card conservation + "
              << invar << "/30 zero-cheating permutation invariance checks\n";
}

struct Sample { LockFeat f; Mask72 m; float tv; float tp[NUM_ACTS]{}; bool hp; };

static void adamw(std::vector<float>& p, const std::vector<float>& g, std::vector<float>& m, std::vector<float>& v, uint32_t& step, float lr) {
    ++step;
    double sq = 0.0;
    for (float x : g) sq += x * x;
    float norm = static_cast<float>(std::sqrt(sq));
    float clip = norm > 2.0f ? 2.0f / norm : 1.0f;
    float b1c = 1.0f / (1.0f - std::pow(0.9f, static_cast<float>(step)));
    float b2c = 1.0f / (1.0f - std::pow(0.999f, static_cast<float>(step)));
    for (size_t i = 0; i < p.size(); ++i) {
        float gi = g[i] * clip;
        m[i] = 0.9f * m[i] + 0.1f * gi;
        v[i] = 0.999f * v[i] + 0.001f * gi * gi;
        p[i] -= lr * ((m[i] * b1c) / (std::sqrt(v[i] * b2c) + 1e-8f) + 1e-4f * p[i]);
    }
}

static void train(const std::string& out_path, int gens, int games_per_gen, int threads, uint8_t tide_mode) {
    LockModel model;
    model.init(424242ULL);
    LockModel best = model;
    float best_val = -1.0f;
    std::vector<Sample> buf;
    std::vector<float> vm(model.v.p.size(), 0.0f), vv(model.v.p.size(), 0.0f);
    std::vector<float> pm(model.pi.p.size(), 0.0f), pv(model.pi.p.size(), 0.0f);
    uint32_t vs = 0, ps = 0;
    uint8_t val_tc = (tide_mode == 2) ? 13 : 10;

    std::ofstream log(out_path + ".train.json");
    std::vector<std::string> gen_logs;
    for (int gen = 0; gen < gens; ++gen) {
        auto t0 = std::chrono::steady_clock::now();
        int n_games = (gen == 0) ? 1600 : games_per_gen;
        std::vector<std::vector<Sample>> tbuf(static_cast<size_t>(threads));
        std::atomic<int> next_g{0}, wins{0};
        std::vector<std::thread> ws;
        for (int t = 0; t < threads; ++t) {
            ws.emplace_back([&, t]() {
                FastRng rng(88000ULL + static_cast<uint64_t>(gen) * 1000 + static_cast<uint64_t>(t) * 17);
                while (true) {
                    int gi = next_g.fetch_add(1);
                    if (gi >= n_games) break;
                    uint8_t tc = (tide_mode == 2)
                        ? ((gi % 4 == 0) ? 15 : ((gi % 4 == 1) ? 10 : 13))
                        : ((gi % 4 == 0) ? 12 : ((gi % 4 == 1) ? 8 : 10));
                    LockState s = create_initial(tc, 1000000u + static_cast<uint32_t>(gen) * 50000u + static_cast<uint32_t>(gi), tide_mode);
                    LockCanon c;
                    std::vector<Sample> ep;
                    for (int st = 0; st < 180 && s.phase != LPhase::WON && s.phase != LPhase::LOST; ++st) {
                        LockObs o = to_obs(s);
                        Vec<uint8_t, 48> acts;
                        Mask72 m;
                        get_actions(s, c, acts, &m);
                        if (acts.empty()) break;
                        uint8_t chosen = A_END;
                        Sample sp{};
                        extract_feat(o, m, sp.f);
                        sp.m = m;
                        if (gen == 0) {
                            chosen = choose_casual(s, c);
                            if (acts.sz > 1) {
                                float u = 0.1f / static_cast<float>(acts.sz);
                                for (uint8_t i = 0; i < acts.sz; ++i) sp.tp[acts.d[i]] = u;
                                sp.tp[chosen] += 0.9f;
                                sp.hp = true;
                            }
                        } else {
                            bool full = (rng.next_float() < 0.35f);
                            int sims = full ? 128 : 40;
                            float temp = (full && s.round_num <= 2) ? 0.4f : 0.0f;
                            chosen = search_ismcts(o, c, &model, sims, full, temp, rng, sp.tp);
                            sp.hp = full && (acts.sz > 1);
                        }
                        ep.push_back(sp);
                        apply_action(s, c, chosen, false);
                    }
                    float z = (s.phase == LPhase::WON) ? 1.0f : 0.0f;
                    if (s.phase == LPhase::WON) wins.fetch_add(1);
                    for (auto& sp : ep) sp.tv = z;
                    tbuf[static_cast<size_t>(t)].insert(tbuf[static_cast<size_t>(t)].end(), ep.begin(), ep.end());
                }
            });
        }
        for (auto& th : ws) th.join();
        if (gen == 1) buf.clear();  // Drop Gen-0 warmstart before pure neural training
        for (auto& tb : tbuf) buf.insert(buf.end(), tb.begin(), tb.end());
        if (buf.size() > 80000) buf.erase(buf.begin(), buf.begin() + static_cast<ptrdiff_t>(buf.size() - 80000));

        // SGD / AdamW updates
        FastRng srng(33000ULL + static_cast<uint64_t>(gen));
        std::vector<float> gv(model.v.p.size()), gp(model.pi.p.size());
        double vloss = 0.0, ploss = 0.0;
        int vn = 0, pn = 0;
        int steps = (gen == 0) ? 260 : 220;
        float lr = (gen == 0) ? 2.5e-3f : 1.5e-3f;
        for (int s = 0; s < steps; ++s) {
            std::fill(gv.begin(), gv.end(), 0.0f);
            std::fill(gp.begin(), gp.end(), 0.0f);
            int pcnt = 0;
            for (int b = 0; b < 128; ++b) {
                const Sample& sp = buf[srng.next_below(static_cast<uint32_t>(buf.size()))];
                vloss += model.v.fwd_val(sp.f, gv.data(), sp.tv);
                ++vn;
                if (sp.hp) {
                    float pr[NUM_ACTS]{};
                    ploss += model.pi.fwd_pol(sp.f, sp.m, pr, gp.data(), sp.tp);
                    ++pn; ++pcnt;
                }
            }
            for (float& x : gv) x *= (1.0f / 128.0f);
            adamw(model.v.p, gv, vm, vv, vs, lr);
            if (pcnt > 0) {
                float sc = 1.0f / static_cast<float>(pcnt);
                for (float& x : gp) x *= sc;
                adamw(model.pi.p, gp, pm, pv, ps, lr);
            }
        }
        // Quick 60-game validation on Standard missions
        std::atomic<int> vwins{0};
        std::vector<std::thread> vws;
        for (int t = 0; t < threads; ++t) {
            vws.emplace_back([&, t]() {
                FastRng rng(500000ULL + static_cast<uint64_t>(t) * 99);
                for (int gi = t; gi < 60; gi += threads) {
                    LockState s = create_initial(val_tc, 500000u + static_cast<uint32_t>(gi), tide_mode);
                    LockCanon c;
                    for (int st = 0; st < 180 && s.phase != LPhase::WON && s.phase != LPhase::LOST; ++st) {
                        uint8_t a = search_ismcts(to_obs(s), c, &model, 64, false, 0.0f, rng);
                        if (!apply_action(s, c, a, false)) break;
                    }
                    if (s.phase == LPhase::WON) vwins.fetch_add(1);
                }
            });
        }
        for (auto& th : vws) th.join();
        float vwr = static_cast<float>(vwins.load()) / 60.0f;
        bool saved = false;
        if (vwr >= best_val) { best_val = vwr; best = model; best.save(out_path); saved = true; }
        double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::cout << "[Lockdown " << tide_name(tide_mode) << " Gen " << gen << "] selfplay_wr=" << std::fixed << std::setprecision(3)
                  << (static_cast<double>(wins.load()) / n_games) << " val_std_wr=" << vwr
                  << " vloss=" << (vloss / std::max(1, vn)) << " ploss=" << (ploss / std::max(1, pn))
                  << " sec=" << std::setprecision(1) << el << (saved ? " *BEST*" : "") << "\n";
        std::ostringstream oss;
        oss << "{\"gen\":" << gen << ",\"selfplay_wr\":" << (static_cast<double>(wins.load()) / n_games)
            << ",\"val_std_wr\":" << vwr << ",\"elapsed_sec\":" << el << ",\"saved_best\":" << (saved ? "true" : "false") << "}";
        gen_logs.push_back(oss.str());
    }
    log << "{\"ruleset\":\"shabbat_lockdown\",\"mode\":\"" << tide_name(tide_mode) << "\",\"generations\":[";
    for (size_t i = 0; i < gen_logs.size(); ++i) log << (i ? "," : "") << gen_logs[i];
    log << "]}\n";
}

static void eval(uint8_t tc, const std::string& diff_name, const std::string& pol, const LockModel* model,
                 int sims, uint32_t seed_start, int count, int threads, const std::string& out_path, uint8_t tide_mode) {
    auto t0 = std::chrono::steady_clock::now();
    struct Row { bool won; uint8_t rounds, done, sealed; LLoss loss; uint16_t abba_s, abba_g, nael, mommy, mek, ic, sn, av; };
    std::vector<Row> rows(static_cast<size_t>(count));
    std::vector<std::thread> ws;
    for (int t = 0; t < threads; ++t) {
        ws.emplace_back([&, t]() {
            for (int gi = t; gi < count; gi += threads) {
                uint32_t sd = seed_start + static_cast<uint32_t>(gi);
                FastRng rng(99000ULL + sd * 31ULL);
                LockState s = create_initial(tc, sd, tide_mode);
                LockCanon c;
                for (int st = 0; st < 200 && s.phase != LPhase::WON && s.phase != LPhase::LOST; ++st) {
                    uint8_t a = (pol == "casual")
                        ? choose_casual(s, c)
                        : search_ismcts(to_obs(s), c, model, sims, false, 0.0f, rng);
                    if (!apply_action(s, c, a, true)) break;
                }
                uint8_t sealed = 0;
                for (uint8_t sl = 0; sl < 12; ++sl) if (get_rs(s.rooms_mask, sl) == R_SEALED) ++sealed;
                rows[static_cast<size_t>(gi)] = {s.phase == LPhase::WON, s.round_num, s.done_chores.sz, sealed, s.loss,
                                                 s.abba_solo, s.abba_guard, s.nael_lt, s.mommy_free, s.mekimi_tc,
                                                 s.ic_uses, s.snack_uses, s.aviel_uses};
            }
        });
    }
    for (auto& th : ws) th.join();
    int w = 0, nb = 0, ew = 0, hl = 0, l_deck = 0, l_seal = 0;
    uint8_t nb_seal_min = (tide_mode >= 1) ? 3 : 4;
    double sum_r = 0, sum_d = 0, sum_se = 0;
    double s_as = 0, s_ag = 0, s_nl = 0, s_mf = 0, s_mk = 0, s_ic = 0, s_sn = 0, s_av = 0;
    for (const auto& r : rows) {
        if (r.won) { ++w; if (r.sealed >= nb_seal_min) ++nb; }
        else {
            if (r.rounds <= 3) ++ew;
            if (tc - r.done >= 4) ++hl;
            else if (tc - r.done <= 2) ++nb;
            if (r.loss == LLoss::DECK_OUT) ++l_deck;
            else if (r.loss == LLoss::ZONE_SEALED) ++l_seal;
        }
        sum_r += r.rounds; sum_d += r.done; sum_se += r.sealed;
        s_as += r.abba_s; s_ag += r.abba_g; s_nl += r.nael; s_mf += r.mommy; s_mk += r.mek;
        s_ic += r.ic; s_sn += r.sn; s_av += r.av;
    }
    double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double inv = 1.0 / std::max(1, count);
    std::ofstream ofs(out_path);
    ofs << std::fixed << std::setprecision(4)
        << "{\"ruleset\":\"shabbat_lockdown\",\"mode\":\"" << tide_name(tide_mode)
        << "\",\"difficulty\":\"" << diff_name << "\",\"total_chores\":" << int(tc)
        << ",\"policy\":\"" << pol << "\",\"games\":" << count << ",\"wins\":" << w
        << ",\"win_rate\":" << (w * inv) << ",\"nail_biter_rate\":" << (nb * inv)
        << ",\"early_wipe_rate\":" << (ew * inv) << ",\"hopeless_loss_rate\":" << (hl * inv)
        << ",\"avg_rounds\":" << (sum_r * inv) << ",\"avg_missions_done\":" << (sum_d * inv)
        << ",\"avg_sealed_rooms\":" << (sum_se * inv)
        << ",\"loss_deck_out\":" << l_deck << ",\"loss_zone_sealed\":" << l_seal
        << ",\"helper_equity\":{\"abba_solo\":" << (s_as * inv) << ",\"abba_guard\":" << (s_ag * inv)
        << ",\"nael_lt\":" << (s_nl * inv) << ",\"mommy_free\":" << (s_mf * inv) << ",\"mekimi_tc\":" << (s_mk * inv)
        << "},\"tool_usage\":{\"ice_coffee\":" << (s_ic * inv) << ",\"snack\":" << (s_sn * inv)
        << ",\"aviel\":" << (s_av * inv) << "},\"elapsed_sec\":" << el << "}\n";
    std::cout << "[Lockdown " << tide_name(tide_mode) << " " << diff_name << " " << int(tc) << "M " << pol << "] "
              << w << "/" << count
              << " (" << std::fixed << std::setprecision(1) << (100.0 * w * inv) << "%) nb=" << (100.0 * nb * inv)
              << "% ew=" << (100.0 * ew * inv) << "% deck_loss=" << l_deck << " seal_loss=" << l_seal
              << " avg_sealed=" << std::setprecision(2) << (sum_se * inv)
              << " sec=" << std::setprecision(1) << el << "\n";
}

}  // namespace shabbat::lockdown

static uint8_t parse_tide(const std::string& mode) {
    if (mode == "high-tide") return 2;
    if (mode == "mid-tide") return 1;
    return 0;
}

int main(int argc, char** argv) {
    using namespace shabbat::lockdown;
    if (argc >= 2 && std::string(argv[1]) == "--test") { run_tests(); return 0; }
    if (argc >= 2 && std::string(argv[1]) == "--train") {
        std::string out = "lockdown_az.bin", mode = "raw";
        int gens = 6, gpg = 600, threads = 4;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--out" && i + 1 < argc) out = argv[++i];
            else if (a == "--mode" && i + 1 < argc) mode = argv[++i];
            else if (a == "--gens" && i + 1 < argc) gens = std::stoi(argv[++i]);
            else if (a == "--games-per-gen" && i + 1 < argc) gpg = std::stoi(argv[++i]);
            else if (a == "--threads" && i + 1 < argc) threads = std::stoi(argv[++i]);
        }
        train(out, gens, gpg, threads, parse_tide(mode));
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--eval") {
        std::string diff = "STANDARD", pol = "calibrated", model_p, out = "lockdown_eval.json", mode = "raw";
        int sims = 150, count = 200, threads = 4, tc_override = -1;
        uint32_t s0 = 1001;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--difficulty" && i + 1 < argc) diff = argv[++i];
            else if (a == "--mode" && i + 1 < argc) mode = argv[++i];
            else if (a == "--missions" && i + 1 < argc) tc_override = std::stoi(argv[++i]);
            else if (a == "--policy" && i + 1 < argc) pol = argv[++i];
            else if (a == "--model" && i + 1 < argc) model_p = argv[++i];
            else if (a == "--sims" && i + 1 < argc) sims = std::stoi(argv[++i]);
            else if (a == "--seeds" && i + 2 < argc) { s0 = static_cast<uint32_t>(std::stoul(argv[++i])); count = std::stoi(argv[++i]); }
            else if (a == "--out" && i + 1 < argc) out = argv[++i];
            else if (a == "--threads" && i + 1 < argc) threads = std::stoi(argv[++i]);
        }
        uint8_t tm = parse_tide(mode);
        uint8_t tc = (tc_override > 0)
            ? static_cast<uint8_t>(tc_override)
            : ((tm == 2) ? ((diff == "BEGINNER") ? 10 : ((diff == "HARD") ? 15 : 13))
                         : ((diff == "BEGINNER") ? 8 : ((diff == "HARD") ? 12 : 10)));
        LockModel m;
        LockModel* mp = nullptr;
        if (!model_p.empty() && pol != "casual") {
            if (!m.load(model_p)) { std::cerr << "Failed to load model: " << model_p << "\n"; return 1; }
            mp = &m;
        }
        eval(tc, diff, pol, mp, sims, s0, count, threads, out, tm);
        return 0;
    }
    std::cerr << "Usage: shabbat_lockdown_lab --test | --train --mode <raw|mid-tide|high-tide> ... | --eval --mode <raw|mid-tide|high-tide> ...\n";
    return 1;
}
