#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "engine.hpp"
#include "observable_state.hpp"
#include "prng.hpp"

namespace shabbat {

struct TurnCanonState;

struct StepTrace {
    bool valid = false;
    float q_best = 0.5f;
    float q_2nd = 0.5f;
    float q_top50 = 0.5f;
    float q_cas = -1.0f;
    uint8_t n_legal = 0;
    float h_pi = 0.0f;
    uint8_t n_cushion = 0;
    bool cas_fpu_fallback = false;
};

enum class PlanStepKind : uint8_t {
    MOVE = 0,
    TIDY = 1,
    TEAM = 2,
    PICKUP = 3,
    DELIVER = 4,
    GIVE = 5,
    TAKE = 6,
    COFFEE = 7,
    SNACK = 8,
    AVIEL = 9,
    END = 10,
};

struct PlanStep {
    PlanStepKind kind = PlanStepKind::END;
    uint8_t arg1 = 0;  // slot / chore_idx / target_helper / coffee slot 1
    uint8_t arg2 = 0;  // target_helper (GIVE/TAKE) / coffee slot 2
    uint8_t count = 0; // coffee slot count (1 or 2)
};

// Exact mirror of sim/solver.py GameTelemetry & sim/metrics.py scorecard fields
struct GameTelemetry {
    uint32_t seed = 0;
    Difficulty difficulty = Difficulty::STANDARD;
    std::string ruleset_name;
    std::string policy_name;
    bool won = false;
    Phase phase = Phase::LOST;
    uint8_t rounds_played = 0;
    uint16_t total_turns = 0;
    uint8_t missions_done = 0;
    uint8_t missions_total = 0;
    uint8_t missions_left = 0;
    uint8_t clock_remaining = 0;
    uint8_t clock_length = 0;
    uint8_t clock_shields_left = 0;
    LossCategory loss_category = LossCategory::NONE;
    uint16_t abba_solo_cleanups = 0;
    uint16_t abba_clutter_guards = 0;
    uint16_t nael_learning_towers = 0;
    uint16_t mommy_free_errands = 0;
    uint16_t mommy_cluttered_errands = 0;
    uint16_t mekimi_turbo_crawls = 0;
    uint16_t ice_coffee_uses = 0;
    uint16_t snack_summons_uses = 0;
    uint16_t aviel_uses = 0;
    uint16_t reshuffles = 0;
    double layout_score = 0.0;

    // Optional --trace-metrics 1 telemetry
    bool has_trace = false;
    std::vector<float> v_r;
    std::vector<StepTrace> step_traces;
    uint16_t n_forced_win_steps = 0;
    uint16_t n_expectimax_steps = 0;
    uint16_t n_cas_fpu_fallback = 0;
    uint16_t n_qcas_gt_qbest = 0;

    std::string to_json() const;
};

// Exact mirror of sim/metrics.py _layout_toughness_score_from_state
double compute_layout_toughness_score(const BoardContext& ctx, const GameState& initial_state) noexcept;

// Exact C++ port of sim/solver.py CasualPolicy (strictly consumes ObservableState!)
PlanStep choose_casual_step(const ObservableState& obs) noexcept;

// Fast RandomLegalPolicy (strictly consumes ObservableState!)
PlanStep choose_random_step(const ObservableState& obs, FastRng& rng) noexcept;

// Maps a CasualPolicy PlanStep onto its canonical atomic action ID (defined in trainer.cpp).
bool map_casual_step_to_canonical(
    const BoardContext& ctx,
    const ObservableState& obs,
    const TurnCanonState& canon,
    const PlanStep& ps,
    uint8_t& out_act) noexcept;

// Apply a PlanStep to GameState while updating hero/tool telemetry counters
bool apply_plan_step_with_telemetry(
    const BoardContext& ctx,
    GameState& state,
    const PlanStep& step,
    GameTelemetry& tel) noexcept;

// Full-game simulation driver passing ONLY ObservableState to `step_fn`
GameTelemetry simulate_game_with_policy(
    const RuleSet& rs,
    uint32_t seed,
    const std::string& policy_name,
    const std::function<PlanStep(const ObservableState&)>& step_fn,
    int max_steps = 400);

}  // namespace shabbat
