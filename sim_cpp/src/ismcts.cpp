#include "ismcts.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "baseline_policies.hpp"
#include "determinizer.hpp"
#include "engine.hpp"
#include "features.hpp"

namespace shabbat {

namespace {

inline float rand_gamma(float alpha, FastRng& rng) noexcept {
    // Marsaglia & Tsang method (works for all alpha > 0)
    if (alpha < 1.0f) {
        float g = rand_gamma(alpha + 1.0f, rng);
        float u = std::max(1e-7f, rng.next_float());
        return g * std::pow(u, 1.0f / alpha);
    }
    float d = alpha - 1.0f / 3.0f;
    float c = 1.0f / std::sqrt(9.0f * d);
    while (true) {
        float u1 = std::max(1e-7f, rng.next_float());
        float u2 = rng.next_float();
        float x = std::sqrt(-2.0f * std::log(u1)) * std::cos(6.28318530718f * u2);
        float v = 1.0f + c * x;
        if (v <= 0.0f) continue;
        v = v * v * v;
        float u = std::max(1e-7f, rng.next_float());
        if (u < 1.0f - 0.0331f * x * x * x * x) return d * v;
        if (std::log(u) < 0.5f * x * x + d * (1.0f - v + std::log(v))) return d * v;
    }
}

// Fast observable-only transition for a single atomic step inside a turn
// (when no hidden deck draw occurs, or applied directly to determinized GameState).
// Returns true if the step transitioned across a chance event (Event flip or mid-turn Mission refill).
inline bool step_determinized(
    const BoardContext& ctx,
    GameState& d,
    TurnCanonState& canon,
    uint8_t act) noexcept {
    uint8_t prev_deck_sz = d.chore_deck.sz;
    if (!apply_canonical_action(ctx, d, canon, act)) {
        apply_end_turn_actions(ctx, d);
    }
    if (d.phase == Phase::WON || d.phase == Phase::LOST) return true;
    if (d.phase == Phase::EVENT_READY) {
        resolve_event_flip(ctx, d, nullptr);
        if (d.phase == Phase::EVENT_RESOLVED) {
            advance_after_event(ctx, d, nullptr);
        }
        canon.reset_for_new_turn();
        return true;
    }
    if (d.phase == Phase::EVENT_RESOLVED) {
        advance_after_event(ctx, d, nullptr);
        canon.reset_for_new_turn();
        return true;
    }
    return (d.chore_deck.sz < prev_deck_sz);
}

inline bool apply_plan_step_fast(
    const BoardContext& ctx,
    GameState& s,
    const PlanStep& step) noexcept {
    switch (step.kind) {
        case PlanStepKind::MOVE: return apply_move(ctx, s, step.arg1);
        case PlanStepKind::TIDY: return apply_tidy(ctx, s);
        case PlanStepKind::TEAM: return apply_team_chore(ctx, s, step.arg1);
        case PlanStepKind::PICKUP: return apply_pickup_errand(ctx, s, step.arg1);
        case PlanStepKind::DELIVER: return apply_deliver_errand(ctx, s, step.arg1);
        case PlanStepKind::GIVE: return apply_give_errand(ctx, s, step.arg1, step.arg2);
        case PlanStepKind::TAKE: return apply_take_errand(ctx, s, step.arg1, step.arg2);
        case PlanStepKind::COFFEE: {
            uint8_t slots[2] = {step.arg1, step.arg2};
            return apply_ice_coffee(ctx, s, slots, step.count);
        }
        case PlanStepKind::SNACK: return apply_snack_summons(ctx, s, step.arg1);
        case PlanStepKind::AVIEL: return apply_early_prep(ctx, s);
        case PlanStepKind::END: return apply_end_turn_actions(ctx, s);
    }
    return false;
}

// Gen-0 ONLY fast CasualPolicy rollout on determinized `sim_state` (strictly derived from ObservableState!).
inline float run_gen0_casual_rollout(const BoardContext& ctx, GameState sim_state) noexcept {
    if (sim_state.phase == Phase::WON) return 1.0f;
    if (sim_state.phase == Phase::LOST) return 0.0f;
    int guard = 0;
    while (sim_state.phase != Phase::WON && sim_state.phase != Phase::LOST && guard < 180) {
        ++guard;
        if (sim_state.phase == Phase::TURN) {
            ObservableState robs = to_observable(ctx, sim_state);
            PlanStep ps = choose_casual_step(robs);
            if (!apply_plan_step_fast(ctx, sim_state, ps)) {
                if (sim_state.phase == Phase::TURN) apply_end_turn_actions(ctx, sim_state);
            }
        } else if (sim_state.phase == Phase::SUBSTEP) {
            if (sim_state.substep_kind == SubstepKind::ICE_COFFEE_PICK &&
                sim_state.substep_selected_slots.sz == 1) {
                uint8_t s1 = sim_state.substep_selected_slots[0];
                for (uint8_t s2 = static_cast<uint8_t>(s1 + 1); s2 < 9; ++s2) {
                    if (get_room_state(sim_state.rooms_mask, s2) == ROOM_CLUTTERED) {
                        toggle_ice_coffee_slot(ctx, sim_state, s2);
                        break;
                    }
                }
                if (!confirm_ice_coffee(ctx, sim_state)) {
                    cancel_substep(sim_state);
                }
            } else if (sim_state.substep_kind == SubstepKind::OVERTIME_DECISION) {
                apply_overtime_choice(ctx, sim_state, false);
            } else if (sim_state.substep_kind == SubstepKind::BATON_PICK) {
                uint8_t nh = 0;
                for (uint8_t h = 0; h < 4; ++h) {
                    if ((sim_state.acted_helpers_mask & (1u << h)) == 0) { nh = h; break; }
                }
                apply_baton_pick(ctx, sim_state, nh);
            } else if (sim_state.substep_kind == SubstepKind::RUSH_DECISION) {
                apply_rush_choice(ctx, sim_state, false, nullptr);
            } else {
                cancel_substep(sim_state);
            }
        } else if (sim_state.phase == Phase::EVENT_READY) {
            resolve_event_flip(ctx, sim_state, nullptr);
        } else if (sim_state.phase == Phase::EVENT_RESOLVED) {
            advance_after_event(ctx, sim_state, nullptr);
        } else {
            break;
        }
    }
    if (sim_state.phase == Phase::WON) return 1.0f;
    float carried = static_cast<float>(
        sim_state.carried_errands[0].sz + sim_state.carried_errands[1].sz +
        sim_state.carried_errands[2].sz + sim_state.carried_errands[3].sz);
    float total = static_cast<float>(std::max<uint8_t>(1, ctx.ruleset.total_chores));
    float done_frac = (static_cast<float>(sim_state.done_chores.sz) + 0.3f * carried) / total;
    return std::clamp(0.20f * done_frac, 0.0f, 0.20f);
}

inline uint64_t compute_board_hash(const BoardContext& ctx) noexcept {
    uint64_t h = 14695981039346656037ULL;
    auto mix_bytes = [&](const void* ptr, size_t n) noexcept {
        const uint8_t* p = static_cast<const uint8_t*>(ptr);
        for (size_t i = 0; i < n; ++i) {
            h ^= p[i];
            h *= 1099511628211ULL;
        }
    };
    mix_bytes(ctx.room_ids, sizeof(ctx.room_ids));
    mix_bytes(&ctx.ruleset, sizeof(ctx.ruleset));
    return h;
}

}  // namespace

AtomicISMCTS::AtomicISMCTS() {
    nodes_.reserve(16384);
    edges_.reserve(131072);
    child_links_.reserve(32768);
    eval_cache_.resize(CACHE_MASK + 1);
    strat_events_.reserve(4096);
}

void AtomicISMCTS::clear_tree() noexcept {
    nodes_.clear();
    edges_.clear();
    child_links_.clear();
    for (auto& ce : eval_cache_) {
        ce.valid = false;
        ce.has_value = false;
        ce.has_policy = false;
    }
    root_idx_ = -1;
    cached_total_turns_ = 0;
    cached_board_hash_ = 0;
    cached_model_ = nullptr;
    cached_gen0_bootstrap_ = false;
}

int32_t AtomicISMCTS::alloc_node(const BeliefKey& key, float v_prior) noexcept {
    int32_t idx = static_cast<int32_t>(nodes_.size());
    Node n{};
    n.key = key;
    n.visits = 0;
    n.v_prior = v_prior;
    n.expanded = false;
    n.num_edges = 0;
    n.legal_mask = 0;
    n.first_edge = -1;
    nodes_.push_back(n);
    return idx;
}

float AtomicISMCTS::eval_value_cached(
    const ObservableState& obs,
    const TurnCanonState& canon,
    const BeliefKey& key,
    const MiniAlphaZeroModel* model,
    const ISMCTSConfig& cfg) noexcept {
    if (obs.phase == Phase::WON) return 1.0f;
    if (obs.phase == Phase::LOST) return 0.0f;

    size_t slot = static_cast<size_t>(key.h1) & CACHE_MASK;
    CacheEntry& ce = eval_cache_[slot];
    if (ce.valid && ce.has_value && ce.key == key) return ce.value;

    float v = 0.5f;
    if (cfg.use_gen0_bootstrap || !model || !model->initialized) {
        v = gen0_universal_progress_eval(obs);
        if (!ce.valid || !(ce.key == key)) {
            ce.key = key;
            ce.valid = true;
            ce.has_policy = false;
        }
        ce.has_value = true;
        ce.value = v;
        return v;
    }

    SmallVec<uint8_t, 32> acts;
    uint64_t lmask = 0;
    get_canonical_actions(obs, canon, acts, &lmask);
    ObsFeatures feat;
    extract_observable_features(obs, canon, lmask, feat);
    float probs[NUM_CANONICAL_ACTIONS]{};
    model->net.eval_both(feat, lmask, v, probs);
    ce.key = key;
    ce.valid = true;
    ce.has_value = true;
    ce.value = v;
    ce.has_policy = true;
    std::memcpy(ce.priors, probs, sizeof(ce.priors));
    return v;
}

void AtomicISMCTS::eval_policy_cached(
    const ObservableState& obs,
    const TurnCanonState& canon,
    const BeliefKey& key,
    uint64_t legal_mask,
    const MiniAlphaZeroModel* model,
    const ISMCTSConfig& cfg,
    float out_probs[NUM_CANONICAL_ACTIONS]) noexcept {
    size_t slot = static_cast<size_t>(key.h1) & CACHE_MASK;
    CacheEntry& ce = eval_cache_[slot];
    if (ce.valid && ce.key == key && ce.has_policy) {
        std::memcpy(out_probs, ce.priors, sizeof(ce.priors));
        return;
    }

    if (cfg.use_gen0_bootstrap || !model || !model->initialized) {
        int cnt = __builtin_popcountll(legal_mask);
        float u = cnt > 0 ? (1.0f / static_cast<float>(cnt)) : 0.0f;
        for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) {
            out_probs[a] = (legal_mask & (1ULL << a)) ? u : 0.0f;
        }
        if (!ce.valid || !(ce.key == key)) {
            ce.key = key;
            ce.valid = true;
            ce.has_value = false;
            ce.value = 0.5f;
        }
        ce.has_policy = true;
        std::memcpy(ce.priors, out_probs, sizeof(ce.priors));
        return;
    }

    ObsFeatures feat;
    extract_observable_features(obs, canon, legal_mask, feat);
    float v = 0.5f;
    model->net.eval_both(feat, legal_mask, v, out_probs);
    ce.key = key;
    ce.valid = true;
    ce.has_value = true;
    ce.value = v;
    ce.has_policy = true;
    std::memcpy(ce.priors, out_probs, sizeof(ce.priors));
}

void AtomicISMCTS::sample_dirichlet(float alpha, int k, FastRng& rng, float* out) noexcept {
    float sum = 0.0f;
    for (int i = 0; i < k; ++i) {
        out[i] = rand_gamma(alpha, rng);
        sum += out[i];
    }
    if (sum > 0.0f) {
        float inv = 1.0f / sum;
        for (int i = 0; i < k; ++i) out[i] *= inv;
    } else {
        float u = 1.0f / static_cast<float>(k);
        for (int i = 0; i < k; ++i) out[i] = u;
    }
}

void AtomicISMCTS::expand_node(
    int32_t node_idx,
    const ObservableState& obs,
    const TurnCanonState& canon,
    const MiniAlphaZeroModel* model,
    const ISMCTSConfig& cfg,
    bool is_root,
    FastRng& rng) noexcept {
    if (nodes_[node_idx].expanded) return;

    SmallVec<uint8_t, 32> acts;
    uint64_t lmask = 0;
    get_canonical_actions(obs, canon, acts, &lmask);

    float probs[NUM_CANONICAL_ACTIONS]{};
    eval_policy_cached(obs, canon, nodes_[node_idx].key, lmask, model, cfg, probs);

    int32_t first_e = static_cast<int32_t>(edges_.size());
    for (uint8_t i = 0; i < acts.sz; ++i) {
        Edge e{};
        e.action = acts[i];
        e.raw_prior = probs[acts[i]];
        e.prior = probs[acts[i]];
        edges_.push_back(e);
    }

    if (is_root && cfg.add_dirichlet_noise && acts.sz > 1) {
        float noise[32];
        float alpha = std::min(1.5f, 10.0f / static_cast<float>(acts.sz));
        sample_dirichlet(alpha, acts.sz, rng, noise);
        float eps = cfg.dirichlet_eps;
        for (uint8_t i = 0; i < acts.sz; ++i) {
            edges_[first_e + i].prior = (1.0f - eps) * edges_[first_e + i].prior + eps * noise[i];
        }
    }

    nodes_[node_idx].first_edge = first_e;
    nodes_[node_idx].num_edges = acts.sz;
    nodes_[node_idx].legal_mask = lmask;
    nodes_[node_idx].expanded = true;
}

int32_t AtomicISMCTS::find_or_link_child(
    int32_t edge_idx,
    const BeliefKey& child_key,
    const ObservableState& child_obs,
    const TurnCanonState& child_canon,
    const MiniAlphaZeroModel* model,
    const ISMCTSConfig& cfg,
    bool& created_new) noexcept {
    int32_t cur = edges_[edge_idx].first_child_link;
    while (cur >= 0) {
        if (child_links_[cur].key == child_key) {
            created_new = false;
            return child_links_[cur].node_idx;
        }
        cur = child_links_[cur].next_link;
    }
    created_new = true;
    float v_init = eval_value_cached(child_obs, child_canon, child_key, model, cfg);
    int32_t nidx = alloc_node(child_key, v_init);
    int32_t lidx = static_cast<int32_t>(child_links_.size());
    child_links_.push_back({child_key, nidx, edges_[edge_idx].first_child_link});
    edges_[edge_idx].first_child_link = lidx;
    return nidx;
}

ISMCTSResult AtomicISMCTS::search(
    const ObservableState& obs,
    const TurnCanonState& canon,
    const MiniAlphaZeroModel* model,
    const ISMCTSConfig& cfg,
    FastRng& rng) {
    ISMCTSResult res{};
    SmallVec<uint8_t, 32> root_acts;
    uint64_t root_mask = 0;
    get_canonical_actions(obs, canon, root_acts, &root_mask);
    res.legal_mask = root_mask;

    if (root_acts.empty()) {
        root_idx_ = -1;
        res.chosen_action = ACT_END_TURN;
        res.visit_probs[ACT_END_TURN] = 1.0f;
        return res;
    }
    if (root_acts.sz == 1) {
        root_idx_ = -1;
        res.chosen_action = root_acts[0];
        res.visit_probs[root_acts[0]] = 1.0f;
        BeliefKey rk = compute_belief_key(obs, canon);
        res.root_q = std::clamp(eval_value_cached(obs, canon, rk, model, cfg), 0.0f, 1.0f);
        if (cfg.collect_step_trace) {
            res.step_trace.valid = true;
            res.step_trace.q_best = res.root_q;
            res.step_trace.q_2nd = res.root_q;
            res.step_trace.q_top50 = res.root_q;
            res.step_trace.q_cas = res.root_q;
            res.step_trace.n_legal = 1;
            res.step_trace.h_pi = 0.0f;
            res.step_trace.n_cushion = 0;
        }
        return res;
    }

    // 1. Always-on < 5 us exact 1-turn forced-win detector!
    if (cfg.use_one_turn_win) {
        ForcedWinResult fw = find_one_turn_forced_win(obs, canon);
        if (fw.found) {
            root_idx_ = -1;
            res.chosen_action = fw.first_action;
            res.root_q = 1.0f;
            res.visit_probs[fw.first_action] = 1.0f;
            res.used_forced_win = true;
            return res;
        }
    }

    // 2. Exact Observable Endgame Expectimax (when enabled & eligible)
    if (cfg.use_expectimax && is_endgame_expectimax_eligible(obs)) {
        ExpectimaxResult ex = solve_endgame_expectimax(obs, canon, cfg.expectimax_max_nodes);
        if (ex.solved) {
            root_idx_ = -1;
            res.chosen_action = ex.best_action;
            res.root_q = static_cast<float>(ex.win_prob);
            res.visit_probs[ex.best_action] = 1.0f;
            res.used_expectimax = true;
            return res;
        }
    }

    // 3. Within-turn subtree reuse check (never rely on pointer identity alone!)
    const uint64_t board_hash = compute_board_hash(*obs.ctx);
    const bool same_env = (board_hash == cached_board_hash_) &&
                          (model == cached_model_) &&
                          (cfg.use_gen0_bootstrap == cached_gen0_bootstrap_);

    BeliefKey root_key = compute_belief_key(obs, canon);
    bool reused = false;
    if (!cfg.add_dirichlet_noise && same_env && cached_total_turns_ == obs.total_turns && root_idx_ >= 0) {
        // Check if current root_key matches a direct child of the previous root!
        const Node& prev_root = nodes_[root_idx_];
        for (uint8_t i = 0; i < prev_root.num_edges && !reused; ++i) {
            int32_t link = edges_[prev_root.first_edge + i].first_child_link;
            while (link >= 0) {
                if (child_links_[link].key == root_key) {
                    root_idx_ = child_links_[link].node_idx;
                    reused = true;
                    break;
                }
                link = child_links_[link].next_link;
            }
        }
    }

    if (!reused) {
        nodes_.clear();
        edges_.clear();
        child_links_.clear();
        // Invalidate eval cache whenever board, model, or bootstrap mode changed
        if (!same_env) {
            for (auto& ce : eval_cache_) {
                ce.valid = false;
                ce.has_value = false;
                ce.has_policy = false;
            }
        }
        float v0 = cfg.use_gen0_bootstrap ? 0.5f : eval_value_cached(obs, canon, root_key, model, cfg);
        root_idx_ = alloc_node(root_key, v0);
        cached_board_hash_ = board_hash;
        cached_model_ = model;
        cached_gen0_bootstrap_ = cfg.use_gen0_bootstrap;
        cached_total_turns_ = obs.total_turns;
    }

    expand_node(root_idx_, obs, canon, model, cfg, true, rng);

    // Prepare CDF-proportional systematic stratification schedule for root first Event draw
    bool do_stratify = cfg.stratify_root_events && obs.top_event_card < 0 && obs.event_deck_count > 0;
    std::array<double, NUM_EVENT_TYPES> ev_cdf{};
    if (do_stratify) {
        auto probs = obs.next_event_type_probs();
        double acc = 0.0;
        for (int i = 0; i < NUM_EVENT_TYPES; ++i) {
            acc += probs[i];
            ev_cdf[i] = acc;
        }
        if (acc < 0.999) do_stratify = false;
    }
    double strat_offset = rng.next_double();

    const BoardContext& ctx = *obs.ctx;
    int sims_to_run = cfg.simulations;
    int existing_visits = static_cast<int>(nodes_[root_idx_].visits);
    if (reused && existing_visits > 0) {
        // Still run at least 50% of budget to ensure fresh determinizations!
        sims_to_run = std::max(cfg.simulations / 2, cfg.simulations - existing_visits);
    }

    if (do_stratify) {
        strat_events_.resize(static_cast<size_t>(sims_to_run));
        for (int i = 0; i < sims_to_run; ++i) {
            double u = (static_cast<double>(i) + strat_offset) / static_cast<double>(sims_to_run);
            if (u >= 1.0) u -= 1.0;
            uint8_t et = NUM_EVENT_TYPES - 1;
            for (uint8_t t = 0; t < NUM_EVENT_TYPES; ++t) {
                if (u <= ev_cdf[t]) { et = t; break; }
            }
            strat_events_[static_cast<size_t>(i)] = et;
        }
        // Shuffle so adaptive PUCT never sees Tools first and Time Flies / Double Slow-Downs last!
        rng.shuffle(strat_events_.data(), sims_to_run);
    }

    struct PathStep {
        int32_t node_idx;
        int32_t edge_idx;
    };
    PathStep path[96];

    for (int sim = 0; sim < sims_to_run; ++sim) {
        // Sample 1 valid 72-card determinization strictly from ObservableState!
        GameState det;
        if (do_stratify) {
            det = sample_determinization_given_top_event(obs, strat_events_[static_cast<size_t>(sim)], rng);
        } else {
            det = sample_determinization(obs, rng);
        }

        TurnCanonState cur_canon = canon;
        int32_t cur_node = root_idx_;
        int path_len = 0;
        float leaf_value = 0.5f;
        bool leaf_resolved = false;

        while (path_len < 90) {
            Node& node = nodes_[cur_node];

            // Lazy Expansion: on Visit #2 (or already expanded), expand legal edges
            if (!node.expanded) {
                ObservableState cur_obs = to_observable(ctx, det);
                expand_node(cur_node, cur_obs, cur_canon, model, cfg, false, rng);
            }
            if (nodes_[cur_node].num_edges == 0) {
                if (det.phase == Phase::WON) {
                    int spare = cfg.spare_clock_tiebreak
                        ? std::max(0, static_cast<int>(det.clock_remaining()) - 1 + static_cast<int>(det.clock_shields.sz))
                        : 0;
                    leaf_value = 1.0f + (cfg.spare_clock_tiebreak ? 1e-3f * static_cast<float>(spare) : 0.0f);
                } else {
                    leaf_value = 0.0f;
                }
                leaf_resolved = true;
                break;
            }

            // Select edge maximizing PUCT with KataGo First-Play-Urgency reduction
            // and Bernoulli-variance exploration scaling
            const Node& nd = nodes_[cur_node];
            float sqrt_n = std::sqrt(static_cast<float>(nd.visits + 1));
            float visited_prior_sum = 0.0f;
            float q_max = nd.v_prior;
            for (uint8_t i = 0; i < nd.num_edges; ++i) {
                const Edge& e = edges_[nd.first_edge + i];
                if (e.visits > 0) {
                    visited_prior_sum += e.prior;
                    float q_cur = e.value_sum / static_cast<float>(e.visits);
                    if (q_cur > q_max) q_max = q_cur;
                }
            }
            float fpu_red = (cur_node == root_idx_) ? 0.0f : cfg.fpu_reduction;
            float fpu_val = std::clamp(nd.v_prior - fpu_red * std::sqrt(visited_prior_sum), 0.0f, 1.0f);
            float p_est = std::clamp(std::max(nd.v_prior, q_max), 0.0025f, 0.9975f);
            float c_eff = cfg.c_puct * std::clamp(2.0f * std::sqrt(p_est * (1.0f - p_est)), 0.12f, 1.0f);

            int32_t best_edge = nd.first_edge;
            float best_score = -1e30f;
            for (uint8_t i = 0; i < nd.num_edges; ++i) {
                int32_t eidx = nd.first_edge + i;
                const Edge& e = edges_[eidx];
                float q = (e.visits > 0) ? (e.value_sum / static_cast<float>(e.visits)) : fpu_val;
                float u = c_eff * e.prior * sqrt_n / static_cast<float>(1 + e.visits);
                float score = q + u;
                if (score > best_score) {
                    best_score = score;
                    best_edge = eidx;
                }
            }

            path[path_len++] = {cur_node, best_edge};
            uint8_t act = edges_[best_edge].action;

            // Advance determinized state across action + any triggered Event/End-of-Round
            step_determinized(ctx, det, cur_canon, act);

            if (det.phase == Phase::WON) {
                int spare = cfg.spare_clock_tiebreak
                    ? std::max(0, static_cast<int>(det.clock_remaining()) - 1 + static_cast<int>(det.clock_shields.sz))
                    : 0;
                leaf_value = 1.0f + (cfg.spare_clock_tiebreak ? 1e-3f * static_cast<float>(spare) : 0.0f);
                leaf_resolved = true;
                break;
            }
            if (det.phase == Phase::LOST) {
                leaf_value = 0.0f;
                leaf_resolved = true;
                break;
            }

            // Compute child observable belief key & link in shared InfoSet tree
            BeliefKey child_key = compute_belief_key_from_state(ctx, det, cur_canon);
            // Fast lookup first to avoid calling to_observable when child already exists!
            int32_t child_node = -1;
            {
                int32_t cur_link = edges_[best_edge].first_child_link;
                while (cur_link >= 0) {
                    if (child_links_[cur_link].key == child_key) {
                        child_node = child_links_[cur_link].node_idx;
                        break;
                    }
                    cur_link = child_links_[cur_link].next_link;
                }
            }

            if (child_node < 0) {
                if (cfg.use_gen0_bootstrap) {
                    // Gen-0 bootstrap: 1 fast CasualPolicy playout on determinized `det` (never pollutes eval_cache_!)
                    float roll_v = run_gen0_casual_rollout(ctx, det);
                    child_node = alloc_node(child_key, roll_v);
                    int32_t lidx = static_cast<int32_t>(child_links_.size());
                    child_links_.push_back({child_key, child_node, edges_[best_edge].first_child_link});
                    edges_[best_edge].first_child_link = lidx;
                    nodes_[child_node].visits += 1;
                    leaf_value = roll_v;
                    leaf_resolved = true;
                    break;
                }
                // Visit #1 to new InfoSet node: lazy evaluate ONLY ValueNet and backpropagate!
                ObservableState child_obs = to_observable(ctx, det);
                bool created = false;
                child_node = find_or_link_child(best_edge, child_key, child_obs, cur_canon, model, cfg, created);
                nodes_[child_node].visits += 1;
                leaf_value = nodes_[child_node].v_prior;
                leaf_resolved = true;
                break;
            }
            cur_node = child_node;
        }

        if (!leaf_resolved) {
            if (cfg.use_gen0_bootstrap) {
                leaf_value = run_gen0_casual_rollout(ctx, det);
            } else {
                ObservableState leaf_obs = to_observable(ctx, det);
                BeliefKey leaf_key = compute_belief_key(leaf_obs, cur_canon);
                leaf_value = eval_value_cached(leaf_obs, cur_canon, leaf_key, model, cfg);
            }
        }

        // Backpropagate leaf_value along path
        for (int i = path_len - 1; i >= 0; --i) {
            nodes_[path[i].node_idx].visits += 1;
            edges_[path[i].edge_idx].visits += 1;
            edges_[path[i].edge_idx].value_sum += leaf_value;
        }
    }

    // Extract root visit distribution, Q_root, and LCB-best action
    const Node& rnode = nodes_[root_idx_];
    float total_edge_visits = 0.0f;
    float total_edge_val = 0.0f;
    uint32_t max_visits = 0;

    for (uint8_t i = 0; i < rnode.num_edges; ++i) {
        const Edge& e = edges_[rnode.first_edge + i];
        total_edge_visits += static_cast<float>(e.visits);
        total_edge_val += e.value_sum;
        if (e.visits > max_visits) max_visits = e.visits;
    }
    res.root_q = (total_edge_visits > 0.0f) ? (total_edge_val / total_edge_visits) : rnode.v_prior;

    uint8_t best_idx = 0;
    uint8_t best_act = root_acts[0];
    if (max_visits > 0) {
        uint32_t min_lcb_visits = std::max<uint32_t>(1u, max_visits / 10u);
        float best_lcb = -1e30f;
        uint32_t best_v_tie = 0;
        float best_q_tie = -1e30f;
        for (uint8_t i = 0; i < rnode.num_edges; ++i) {
            const Edge& e = edges_[rnode.first_edge + i];
            if (e.visits < min_lcb_visits) continue;
            float q_e = e.value_sum / static_cast<float>(e.visits);
            float se_e = std::sqrt(std::max(1e-4f, q_e * (1.0f - q_e)) / static_cast<float>(e.visits));
            float lcb_e = q_e - 1.5f * se_e;
            if (lcb_e > best_lcb + 1e-7f ||
                (std::fabs(lcb_e - best_lcb) <= 1e-7f &&
                 (e.visits > best_v_tie || (e.visits == best_v_tie && q_e > best_q_tie)))) {
                best_lcb = lcb_e;
                best_v_tie = e.visits;
                best_q_tie = q_e;
                best_idx = i;
                best_act = e.action;
            }
        }
    }

    float policy_w[32]{};
    bool have_policy_w = false;

    if (total_edge_visits > 0.0f) {
        if (cfg.prune_policy_target) {
            float v_root = res.root_q;
            const Edge& be = edges_[rnode.first_edge + best_idx];
            float n_best = static_cast<float>(be.visits);
            float q_best = (be.visits > 0) ? (be.value_sum / n_best) : v_root;
            float p_best = be.raw_prior;
            float p_est_root = std::clamp(std::max(rnode.v_prior, q_best), 0.0025f, 0.9975f);
            float c_eff_root = cfg.c_puct * std::clamp(2.0f * std::sqrt(p_est_root * (1.0f - p_est_root)), 0.12f, 1.0f);
            float c_root = c_eff_root * std::sqrt(total_edge_visits);
            float puct_best = q_best + c_root * p_best / (1.0f + n_best);

            float sum_w = 0.0f;
            for (uint8_t i = 0; i < rnode.num_edges; ++i) {
                const Edge& e = edges_[rnode.first_edge + i];
                if (e.visits == 0) {
                    policy_w[i] = 0.0f;
                    continue;
                }
                float n_e = static_cast<float>(e.visits);
                float q_e = e.value_sum / n_e;
                float n_p = n_e;
                if (i != best_idx && q_e < puct_best) {
                    float n_req = (c_root * e.raw_prior / (puct_best - q_e)) - 1.0f;
                    n_p = (n_req <= 1.0f) ? 0.0f : std::min(n_e, n_req);
                }
                float q_shrunk = (e.value_sum + 2.0f * v_root) / (n_e + 2.0f);
                policy_w[i] = n_p * std::exp(std::clamp(6.0f * (q_shrunk - q_best), -12.0f, 4.0f));
                sum_w += policy_w[i];
            }
            if (sum_w > 1e-8f) {
                float inv_w = 1.0f / sum_w;
                for (uint8_t i = 0; i < rnode.num_edges; ++i) {
                    policy_w[i] *= inv_w;
                    res.visit_probs[edges_[rnode.first_edge + i].action] = policy_w[i];
                }
                have_policy_w = true;
            }
        }
        if (!have_policy_w) {
            float inv_v = 1.0f / total_edge_visits;
            for (uint8_t i = 0; i < rnode.num_edges; ++i) {
                const Edge& e = edges_[rnode.first_edge + i];
                float v = static_cast<float>(e.visits);
                policy_w[i] = v;
                res.visit_probs[e.action] = v * inv_v;
            }
        }
    } else {
        float u = 1.0f / static_cast<float>(rnode.num_edges);
        for (uint8_t i = 0; i < rnode.num_edges; ++i) {
            policy_w[i] = u;
            res.visit_probs[edges_[rnode.first_edge + i].action] = u;
        }
    }

    if (cfg.temperature <= 1e-3f) {
        res.chosen_action = best_act;
    } else {
        float weights[32];
        float wsum = 0.0f;
        float inv_t = 1.0f / cfg.temperature;
        for (uint8_t i = 0; i < rnode.num_edges; ++i) {
            float w = policy_w[i];
            weights[i] = (w > 0.0f) ? std::pow(w, inv_t) : 0.0f;
            wsum += weights[i];
        }
        if (wsum <= 0.0f) {
            res.chosen_action = best_act;
        } else {
            float r = rng.next_float() * wsum;
            float acc = 0.0f;
            res.chosen_action = best_act;
            for (uint8_t i = 0; i < rnode.num_edges; ++i) {
                acc += weights[i];
                if (r <= acc) {
                    res.chosen_action = edges_[rnode.first_edge + i].action;
                    break;
                }
            }
        }
    }

    res.root_q = std::clamp(res.root_q, 0.0f, 1.0f);

    if (cfg.collect_step_trace) {
        StepTrace st{};
        st.valid = true;
        st.n_legal = root_acts.sz;
        float q_root = std::clamp(res.root_q, 0.0f, 1.0f);
        float fpu_fb = std::clamp(rnode.v_prior - cfg.fpu_reduction, 0.0f, 1.0f);
        uint32_t min_vis_best = std::max<uint32_t>(
            2u,
            static_cast<uint32_t>(std::ceil(0.02 * static_cast<double>(total_edge_visits))));

        int best_i = -1;
        float q_best = -1.0f;
        for (uint8_t i = 0; i < rnode.num_edges; ++i) {
            const Edge& e = edges_[rnode.first_edge + i];
            if (e.visits >= min_vis_best) {
                float q = std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f);
                if (best_i < 0 || q > q_best) { best_i = i; q_best = q; }
            }
        }
        if (best_i < 0) {
            for (uint8_t i = 0; i < rnode.num_edges; ++i) {
                const Edge& e = edges_[rnode.first_edge + i];
                if (e.visits >= 1u) {
                    float q = std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f);
                    if (best_i < 0 || q > q_best) { best_i = i; q_best = q; }
                }
            }
        }
        if (best_i < 0) {
            q_best = std::clamp(rnode.v_prior, 0.0f, 1.0f);
        }
        st.q_best = q_best;

        bool has_q2 = false;
        float q_2nd = -1.0f;
        for (uint8_t i = 0; i < rnode.num_edges; ++i) {
            if (static_cast<int>(i) == best_i) continue;
            const Edge& e = edges_[rnode.first_edge + i];
            if (e.visits >= 2u) {
                float q = std::min(q_best, std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f));
                if (!has_q2 || q > q_2nd) { has_q2 = true; q_2nd = q; }
            }
        }
        if (!has_q2) {
            for (uint8_t i = 0; i < rnode.num_edges; ++i) {
                if (static_cast<int>(i) == best_i) continue;
                const Edge& e = edges_[rnode.first_edge + i];
                if (e.visits >= 1u) {
                    float q = std::min(q_best, std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f));
                    if (!has_q2 || q > q_2nd) { has_q2 = true; q_2nd = q; }
                }
            }
        }
        st.q_2nd = has_q2 ? q_2nd : std::min(q_best, fpu_fb);

        float alt_sum = 0.0f;
        int n_alt = 0;
        for (uint8_t i = 0; i < rnode.num_edges; ++i) {
            if (static_cast<int>(i) == best_i) continue;
            const Edge& e = edges_[rnode.first_edge + i];
            if (e.visits >= 1u) {
                float q_sh = std::clamp(
                    (e.value_sum + 1.0f * q_root) / (static_cast<float>(e.visits) + 1.0f),
                    0.0f, 1.0f);
                alt_sum += std::min(q_best, q_sh);
                ++n_alt;
            }
        }
        st.q_top50 = (n_alt > 0) ? (alt_sum / static_cast<float>(n_alt)) : std::min(q_best, fpu_fb);

        uint8_t cush = 0;
        int n_cush_pool = 0;
        for (uint8_t i = 0; i < rnode.num_edges; ++i) {
            const Edge& e = edges_[rnode.first_edge + i];
            if (e.visits >= min_vis_best) {
                float q = std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f);
                ++n_cush_pool;
                if (q_best - q <= 0.04f) ++cush;
            }
        }
        if (n_cush_pool == 0) {
            for (uint8_t i = 0; i < rnode.num_edges; ++i) {
                const Edge& e = edges_[rnode.first_edge + i];
                if (e.visits >= 1u) {
                    float q = std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f);
                    if (q_best - q <= 0.04f) ++cush;
                }
            }
        }
        st.n_cushion = cush;

        float h_pi = 0.0f;
        if (total_edge_visits > 0.0f) {
            float inv_v = 1.0f / total_edge_visits;
            for (uint8_t i = 0; i < rnode.num_edges; ++i) {
                const Edge& e = edges_[rnode.first_edge + i];
                if (e.visits > 0) {
                    float p = static_cast<float>(e.visits) * inv_v;
                    h_pi -= p * std::log(p);
                }
            }
        }
        st.h_pi = std::max(0.0f, h_pi);

        st.q_cas = -1.0f;
        st.cas_fpu_fallback = false;
        if (obs.phase == Phase::TURN && obs.ctx != nullptr) {
            PlanStep ps = choose_casual_step(obs);
            uint8_t cas_act = ACT_END_TURN;
            if (map_casual_step_to_canonical(*obs.ctx, obs, canon, ps, cas_act)) {
                float fpu_fb = std::clamp(rnode.v_prior - cfg.fpu_reduction, 0.0f, 1.0f);
                st.q_cas = fpu_fb;
                bool cas_visited = false;
                for (uint8_t i = 0; i < rnode.num_edges; ++i) {
                    const Edge& e = edges_[rnode.first_edge + i];
                    if (e.action == cas_act) {
                        if (e.visits > 0) {
                            st.q_cas = std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f);
                            cas_visited = true;
                        }
                        break;
                    }
                }
                st.cas_fpu_fallback = !cas_visited;
            }
        }
        res.step_trace = st;
    }

    return res;
}

}  // namespace shabbat
