#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "baseline_policies.hpp"
#include "canonical_actions.hpp"
#include "features.hpp"
#include "ismcts.hpp"
#include "nn.hpp"
#include "ruleset.hpp"

namespace shabbat {

// Canonical atomic action execution wrapper that updates GameTelemetry identically
// to baseline_policies.cpp (counts ice_coffee_uses once on completion, NOT on pick 1).
bool apply_canonical_action_with_telemetry(
    const BoardContext& ctx,
    GameState& state,
    TurnCanonState& canon,
    uint8_t act,
    GameTelemetry& tel) noexcept;

// Maps a CasualPolicy PlanStep onto its canonical atomic action ID (first pick for 2-room Ice Coffee).
bool map_casual_step_to_canonical(
    const BoardContext& ctx,
    const ObservableState& obs,
    const TurnCanonState& canon,
    const PlanStep& ps,
    uint8_t& out_act) noexcept;

// Full-game simulation driver using AtomicISMCTS (strictly passes ONLY ObservableState!).
// Supports "mixed" mode: learned AtomicISMCTS on Abba & Mommy, exact CasualPolicy on Nael & Mekimi.
GameTelemetry simulate_game_with_ismcts(
    const RuleSet& rs,
    uint32_t seed,
    const std::string& policy_name,
    const MiniAlphaZeroModel* model,
    const ISMCTSConfig& cfg,
    bool mixed_family,
    AtomicISMCTS& mcts,
    FastRng& rng,
    int max_steps = 400,
    bool trace_metrics = false);

struct ValStats {
    double win_rate = 0.0;
    double brier = 0.0;
};

// Deterministic per-seed held-out validation win rate + Brier score (thread-count invariant).
ValStats eval_validation_stats(
    const RuleSet& rs,
    uint32_t seed_start,
    int n_games,
    int val_sims,
    int threads,
    const MiniAlphaZeroModel& model);

// Deterministic per-seed held-out validation win rate (thread-count invariant).
double eval_validation_wr(
    const RuleSet& rs,
    uint32_t seed_start,
    int n_games,
    int val_sims,
    int threads,
    const MiniAlphaZeroModel& model);

// Generation LR schedule: supports scratch (8e-4 Gen0, 5e-4->1e-4 cosine) and
// --skip-gen0 / fine-tune mode (2.5e-4->5e-5 cosine, safe for gens==1), scaled by lr_scale.
float compute_gen_lr(int gen, int total_gens, bool skip_gen0, bool is_finetune, float lr_scale) noexcept;

// Value target formula: Gen-0 and fine-tune Gen-1 use pure terminal z in {0, 1};
// Gen-2+ (and scratch Gen-1+) blend 0.50*z + 0.50*root_q on full-search steps.
float compute_value_target(int gen, bool is_finetune, bool is_full, float z, float root_q) noexcept;

struct TrainConfig {
    std::string ruleset_name = "crunch_balagan_tax_printed";
    std::string ruleset_json_path;
    std::string init_model_path;
    std::string out_model_path = "model.bin";
    int gens = 8;
    int games_per_gen = 1200;
    int threads = 4;
    bool joint_hard = true;
    uint64_t seed = 4242ULL;

    bool skip_gen0 = false;
    float lr_scale = 1.0f;
    float l2sp = 0.0f;
    bool early_stop = false;

    int gen0_warmstart_games = 2400;
    int gen0_epochs = 6;
    int fast_sims = 64;
    int full_sims = 280;
    float full_prob = 0.30f;
    int epochs_per_gen = 5;
    int batch_size = 256;
    size_t max_replay_samples = 160000;
    int val_std_games = 100;
    int val_hard_games = 100;
    int val_sims = 120;
};

struct GenMetrics {
    int gen = 0;
    int games = 0;
    double selfplay_win_rate = 0.0;
    double avg_missions_done = 0.0;
    double value_loss = 0.0;
    double policy_loss = 0.0;
    double policy_entropy = 0.0;
    double policy_kl = 0.0;
    double lr = 0.0;
    double trunk_lr_scale = 1.0;
    bool pure_z_targets = false;
    double val_std_win_rate = 0.0;
    double val_hard_win_rate = 0.0;
    double val_std_brier = 0.0;
    double val_hard_brier = 0.0;
    double val_brier = 0.0;
    size_t replay_size = 0;
    double elapsed_sec = 0.0;
    bool saved_best = false;
};

// Rule-agnostic Curriculum Self-Play Mini-AlphaZero Trainer.
// Never reads hidden decks or oracle.hpp; uses disjoint seeds:
//   train >= 1,000,000, val_std = 500,000..500,099, val_hard = 500,100..500,149.
std::vector<GenMetrics> train_mini_alphazero(const TrainConfig& cfg, MiniAlphaZeroModel& out_model);

}  // namespace shabbat
