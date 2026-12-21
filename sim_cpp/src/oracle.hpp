#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "game_state.hpp"
#include "ruleset.hpp"

namespace shabbat {

// STRICTLY DIAGNOSTIC ("GOD-MODE") CLAIRVOYANT ORACLE.
// NEVER include this header in ismcts.*, nn.*, expectimax.*, or trainer.*.

struct OracleResult {
    uint32_t seed = 0;
    bool solved = false;            // True iff a winning line was found
    bool verified = false;          // True iff independently replayed from scratch + 72-card check passed!
    uint16_t beam_used = 0;         // Pass 1 or Pass 2 beam width that finished
    uint8_t win_round = 0;
    uint16_t win_turn = 0;
    uint8_t clock_remaining = 0;
    uint8_t shields_left = 0;
    uint8_t best_missions_done = 0;
    uint8_t total_missions = 0;
    double elapsed_sec = 0.0;
    std::vector<uint8_t> winning_actions;  // Flat canonical atomic action trace (optional proof)

    const char* status_label() const noexcept {
        return (solved && verified) ? "PROVEN_WINNABLE" : "ORACLE_UNSOLVED";
    }
};

// Two-tier Turn-Synchronized Multi-Objective Bucketed Beam Search on full physical GameState.
// Pass 1: beam1 (default 3,000); Pass 2 (auto-escalation if unsolved): beam2 (default 20,000).
OracleResult solve_clairvoyant_oracle(
    const RuleSet& rs,
    uint32_t seed,
    uint16_t beam1 = 800,
    uint16_t beam2 = 4000,
    uint8_t max_turns = 36);

// Independent from-scratch replay verification of a canonical atomic action trace.
bool verify_oracle_trace(
    const RuleSet& rs,
    uint32_t seed,
    const std::vector<uint8_t>& actions,
    uint8_t& out_round,
    uint16_t& out_turn,
    uint8_t& out_clock_rem,
    uint8_t& out_shields_left);

}  // namespace shabbat
