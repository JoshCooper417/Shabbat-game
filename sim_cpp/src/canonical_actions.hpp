#pragma once

#include <array>
#include <cstdint>
#include <cstring>

#include "cards.hpp"
#include "engine.hpp"
#include "observable_state.hpp"

namespace shabbat {

// ---------------------------------------------------------------------------
// 64 Fixed Functional Atomic Actions (Lossless Canonical Atomic)
//   0..8   : Move(slot 0..8)               [Scored by Shared Per-Slot Head #0]
//   9..17  : Ice Coffee Pick(slot 0..8)    [Scored by Shared Per-Slot Head #1]
//   18     : Ice Coffee Confirm (1-room)
//   19     : Tidy Room (Cluttered or Blocked)
//   20     : Team Chore (in current zone; prefers priority_chore_id)
//   21..24 : Pick Up Errand(end_z 0..3)    (in current zone; prefers priority)
//   25     : Deliver Errand (in current zone)
//   26..29 : Snack Summons(helper 0..3)    (absolute helper ID)
//   30     : Cousin Aviel Drops By!
//   31     : End Turn Actions
//   32..47 : Give Errand(mate 0..3, end_z 0..3) = 32 + mate*4 + end_z
//   48..63 : Take Errand(mate 0..3, end_z 0..3) = 48 + mate*4 + end_z
// ---------------------------------------------------------------------------
constexpr uint8_t NUM_CANONICAL_ACTIONS = 64;
constexpr uint8_t ACT_MOVE_BASE = 0;
constexpr uint8_t ACT_IC_PICK_BASE = 9;
constexpr uint8_t ACT_IC_CONFIRM = 18;
constexpr uint8_t ACT_TIDY = 19;
constexpr uint8_t ACT_TEAM_CHORE = 20;
constexpr uint8_t ACT_PICKUP_BASE = 21;
constexpr uint8_t ACT_DELIVER = 25;
constexpr uint8_t ACT_SNACK_BASE = 26;
constexpr uint8_t ACT_AVIEL = 30;
constexpr uint8_t ACT_END_TURN = 31;
constexpr uint8_t ACT_GIVE_BASE = 32;
constexpr uint8_t ACT_TAKE_BASE = 48;

constexpr uint8_t make_give_action(uint8_t mate, uint8_t end_z) noexcept {
    return static_cast<uint8_t>(ACT_GIVE_BASE + (mate << 2) + end_z);
}
constexpr uint8_t make_take_action(uint8_t mate, uint8_t end_z) noexcept {
    return static_cast<uint8_t>(ACT_TAKE_BASE + (mate << 2) + end_z);
}

// Search-only within-turn canonicalization state (100% lossless; never mutates rules).
struct TurnCanonState {
    int8_t prev_pure_move_slot = -1;
    bool did_handoff_here = false;
    int8_t last_handoff_code = -1;     // Unlimited carry: 0..15=TAKE, 16..31=GIVE
    uint16_t given_to_mate_mask = 0;   // Limited carry: blocks give->take reversal in same room
    uint16_t taken_from_mate_mask = 0; // Limited carry: blocks take->give reversal in same room
    uint8_t limited_handoffs_here = 0; // Limited carry: cycle cap (max 4 handoffs in 1 room)
    bool aviel_locked = false;         // After Aviel: only {Aviel, Free Handoff, Deliver(FREE), EndTurn}

    void reset_for_new_turn() noexcept {
        *this = TurnCanonState{};
    }

    void reset_room_handoffs() noexcept {
        did_handoff_here = false;
        last_handoff_code = -1;
        given_to_mate_mask = 0;
        taken_from_mate_mask = 0;
        limited_handoffs_here = 0;
    }

    bool operator==(const TurnCanonState& o) const noexcept {
        return prev_pure_move_slot == o.prev_pure_move_slot &&
               did_handoff_here == o.did_handoff_here &&
               last_handoff_code == o.last_handoff_code &&
               given_to_mate_mask == o.given_to_mate_mask &&
               taken_from_mate_mask == o.taken_from_mate_mask &&
               limited_handoffs_here == o.limited_handoffs_here &&
               aviel_locked == o.aviel_locked;
    }
};

// Enumerate all legal canonical atomic actions from strictly ObservableState + TurnCanonState.
// Returns count of actions written into `out` (and optionally fills 64-bit mask).
uint8_t get_canonical_actions(
    const ObservableState& obs,
    const TurnCanonState& canon,
    SmallVec<uint8_t, 32>& out,
    uint64_t* mask_out = nullptr) noexcept;

// Fast overload directly from a determinized GameState (identical legality, zero ObservableState copy).
uint8_t get_canonical_actions_from_state(
    const BoardContext& ctx,
    const GameState& state,
    const TurnCanonState& canon,
    SmallVec<uint8_t, 32>& out,
    uint64_t* mask_out = nullptr) noexcept;

// Apply functional canonical action `act` to a concrete GameState (resolves to first
// matching card, preferring priority_chore_id) and updates `canon` in place.
// Returns true iff legal and applied.
bool apply_canonical_action(
    const BoardContext& ctx,
    GameState& state,
    TurnCanonState& canon,
    uint8_t act) noexcept;

// Exact Canonical Observable Belief Key (128-bit hash + byte-exact equality).
// Uses functional counts (never physical card IDs or event_discard order),
// automatically merging equivalent outcomes while keeping reshuffle / overflow / forecast exact.
struct BeliefKey {
    uint64_t h1 = 0;
    uint64_t h2 = 0;

    bool operator==(const BeliefKey& o) const noexcept {
        return h1 == o.h1 && h2 == o.h2;
    }
};

struct BeliefKeyHash {
    size_t operator()(const BeliefKey& k) const noexcept {
        return static_cast<size_t>(k.h1 ^ (k.h2 * 0x9E3779B97F4A7C15ULL));
    }
};

// Compute exact 128-bit canonical belief key strictly from ObservableState + TurnCanonState.
BeliefKey compute_belief_key(const ObservableState& obs, const TurnCanonState& canon) noexcept;

// Fast overload directly from determinized GameState (guaranteed identical to compute_belief_key(to_observable(ctx, s), canon)!).
BeliefKey compute_belief_key_from_state(const BoardContext& ctx, const GameState& s, const TurnCanonState& canon) noexcept;

// Human-readable name for debugging / CLI transcripts
std::string canonical_action_name(uint8_t act);

}  // namespace shabbat
