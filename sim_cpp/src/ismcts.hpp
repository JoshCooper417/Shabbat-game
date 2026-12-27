#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "baseline_policies.hpp"
#include "canonical_actions.hpp"
#include "expectimax.hpp"
#include "nn.hpp"
#include "observable_state.hpp"
#include "prng.hpp"

namespace shabbat {

struct ISMCTSConfig {
    int simulations = 200;
    float c_puct = 0.65f;
    float fpu_reduction = 0.12f;      // KataGo FPU reduction (0.0 at root)
    bool add_dirichlet_noise = false; // True ONLY on full-search self-play turns
    float dirichlet_eps = 0.25f;
    bool prune_policy_target = false; // True on full-search self-play turns (KataGo policy target pruning)
    bool stratify_root_events = true; // Probability-proportional systematic root event sampling
    bool use_gen0_bootstrap = false;  // True ONLY in Generation 0 cold-start
    bool use_one_turn_win = true;     // Always-on < 5 us exact 1-turn win check
    bool use_expectimax = true;       // Multi-turn Exact Endgame Expectimax (OFF for Human-Calibrated slice)
    uint32_t expectimax_max_nodes = 150000;
    float temperature = 0.0f;         // 0.0 = argmax visits; >0 = visit^(1/T) sampling
    bool spare_clock_tiebreak = false; // Eval-only +1e-3*spare terminal reward; strictly false during training
    bool collect_step_trace = false;   // Eval-only --trace-metrics 1 step trace capture
};

struct ISMCTSResult {
    uint8_t chosen_action = ACT_END_TURN;
    float root_q = 0.5f;
    uint64_t legal_mask = 0;
    float visit_probs[NUM_CANONICAL_ACTIONS]{};
    bool used_forced_win = false;
    bool used_expectimax = false;
    StepTrace step_trace{};
};

// Reusable thread-local Atomic SO-ISMCTS engine (zero heap allocations in hot loop!).
// Strictly accepts ONLY `const ObservableState&` (compile-time zero-cheating guarantee).
class AtomicISMCTS {
public:
    AtomicISMCTS();

    // Run search strictly from `obs` + `canon` and select one canonical atomic action.
    ISMCTSResult search(
        const ObservableState& obs,
        const TurnCanonState& canon,
        const MiniAlphaZeroModel* model,
        const ISMCTSConfig& cfg,
        FastRng& rng);

    void clear_tree() noexcept;

private:
    struct Edge {
        uint8_t action = 0;
        uint32_t visits = 0;
        float value_sum = 0.0f;
        float raw_prior = 0.0f;         // Pre-Dirichlet policy prior (used by policy target pruning)
        float prior = 0.0f;
        int32_t first_child_link = -1;  // Linked list into `child_links_` keyed by BeliefKey
    };

    struct ChildLink {
        BeliefKey key;
        int32_t node_idx = -1;
        int32_t next_link = -1;
    };

    struct Node {
        BeliefKey key;
        uint32_t visits = 0;
        float v_prior = 0.5f;
        bool expanded = false;
        uint8_t num_edges = 0;
        uint64_t legal_mask = 0;
        int32_t first_edge = -1;
    };

    struct CacheEntry {
        BeliefKey key{};
        bool valid = false;
        bool has_value = false;
        bool has_policy = false;
        float value = 0.5f;
        float priors[NUM_CANONICAL_ACTIONS]{};
    };

    static constexpr size_t CACHE_MASK = (1u << 14) - 1u;  // 16,384 open-addressed entries

    std::vector<Node> nodes_;
    std::vector<Edge> edges_;
    std::vector<ChildLink> child_links_;
    std::vector<CacheEntry> eval_cache_;
    std::vector<uint8_t> strat_events_;

    // Root-turn caching for within-turn subtree reuse
    int32_t root_idx_ = -1;
    uint16_t cached_total_turns_ = 0;
    uint64_t cached_board_hash_ = 0;
    const MiniAlphaZeroModel* cached_model_ = nullptr;
    bool cached_gen0_bootstrap_ = false;

    int32_t alloc_node(const BeliefKey& key, float v_prior) noexcept;
    void expand_node(
        int32_t node_idx,
        const ObservableState& obs,
        const TurnCanonState& canon,
        const MiniAlphaZeroModel* model,
        const ISMCTSConfig& cfg,
        bool is_root,
        FastRng& rng) noexcept;

    float eval_value_cached(
        const ObservableState& obs,
        const TurnCanonState& canon,
        const BeliefKey& key,
        const MiniAlphaZeroModel* model,
        const ISMCTSConfig& cfg) noexcept;

    void eval_policy_cached(
        const ObservableState& obs,
        const TurnCanonState& canon,
        const BeliefKey& key,
        uint64_t legal_mask,
        const MiniAlphaZeroModel* model,
        const ISMCTSConfig& cfg,
        float out_probs[NUM_CANONICAL_ACTIONS]) noexcept;

    int32_t find_or_link_child(
        int32_t edge_idx,
        const BeliefKey& child_key,
        const ObservableState& child_obs,
        const TurnCanonState& child_canon,
        const MiniAlphaZeroModel* model,
        const ISMCTSConfig& cfg,
        bool& created_new) noexcept;

    static void sample_dirichlet(float alpha, int k, FastRng& rng, float* out) noexcept;
};

}  // namespace shabbat
