#pragma once

#include <cstdint>

#include "canonical_actions.hpp"
#include "observable_state.hpp"

namespace shabbat {

struct ForcedWinResult {
    bool found = false;
    uint8_t first_action = ACT_END_TURN;
};

// Ultra-fast (< 5 us) exact deterministic 1-turn forced-win detector.
// Strictly consumes ObservableState (zero peeking!).
ForcedWinResult find_one_turn_forced_win(
    const ObservableState& obs,
    const TurnCanonState& canon) noexcept;

struct ExpectimaxResult {
    bool solved = false;            // false if ineligible or node budget exceeded (caller falls back to MCTS)
    uint8_t best_action = ACT_END_TURN;
    double win_prob = 0.0;
    uint32_t nodes_visited = 0;
};

// Check whether ObservableState satisfies the tight Exact Endgame Expectimax trigger.
bool is_endgame_expectimax_eligible(const ObservableState& obs) noexcept;

// Exact Observable Endgame Expectimax:
// - Uses exact Lossless Canonical Atomic move generator
// - Exact sequential hypergeometric Event Deck belief updates (incl. reshuffles & Forecast)
// - Star1 [0, 1] alpha cutoffs + strictly admissible upper-bound pruning + 128-bit belief TT
// - Cleanly aborts with solved=false if `max_nodes` is hit (never returns corrupted partial scores)
ExpectimaxResult solve_endgame_expectimax(
    const ObservableState& obs,
    const TurnCanonState& canon,
    uint32_t max_nodes = 150000);

}  // namespace shabbat
