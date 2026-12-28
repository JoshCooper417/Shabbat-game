#include "trainer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <thread>

#include "engine.hpp"
#include "observable_state.hpp"
#include "sha256_min.hpp"

namespace shabbat {

bool apply_canonical_action_with_telemetry(
    const BoardContext& ctx,
    GameState& s,
    TurnCanonState& canon,
    uint8_t act,
    GameTelemetry& tel) noexcept {
    uint8_t active = s.active_helper;
    uint8_t slot = s.helper_pos[active];
    uint8_t rst = get_room_state(s.rooms_mask, slot);
    Phase prev_phase = s.phase;
    SubstepKind prev_substep = s.substep_kind;

    bool solo_abba = false;
    bool nael_lt = false;
    bool mommy_free = false;
    bool mommy_clut = false;
    bool mekimi_tc = false;
    bool ic_completing = false;
    bool snack_use = false;
    bool aviel_use = false;

    if (prev_phase == Phase::TURN) {
        if (act < 9) {
            mekimi_tc = (active == HELPER_MEKIMI) && ((ORTHO_NEIGHBOR_MASKS[slot] & (1u << act)) == 0u);
        } else if (act == ACT_TIDY) {
            if (rst == ROOM_BLOCKED && active == HELPER_ABBA) {
                solo_abba = true;
                for (uint8_t h = 0; h < 4; ++h) {
                    if (h != HELPER_ABBA && s.helper_pos[h] == slot) { solo_abba = false; break; }
                }
            }
        } else if (act == ACT_TEAM_CHORE) {
            nael_lt = (rst == ROOM_CLUTTERED && s.helper_pos[HELPER_NAEL] == slot);
        } else if ((act >= ACT_PICKUP_BASE && act < ACT_PICKUP_BASE + 4) || act == ACT_DELIVER) {
            mommy_free = (active == HELPER_MOMMY && !s.mommy_free_errand_used);
            mommy_clut = (active == HELPER_MOMMY && rst == ROOM_CLUTTERED);
        } else if (act >= ACT_IC_PICK_BASE && act < ACT_IC_PICK_BASE + 9) {
            uint8_t sl = static_cast<uint8_t>(act - ACT_IC_PICK_BASE);
            bool has_higher = false;
            for (uint8_t s2 = static_cast<uint8_t>(sl + 1); s2 < 9; ++s2) {
                if (get_room_state(s.rooms_mask, s2) == ROOM_CLUTTERED) { has_higher = true; break; }
            }
            ic_completing = !has_higher;
        } else if (act >= ACT_SNACK_BASE && act < ACT_SNACK_BASE + 4) {
            snack_use = true;
        } else if (act == ACT_AVIEL) {
            aviel_use = true;
        }
    } else if (prev_phase == Phase::SUBSTEP && prev_substep == SubstepKind::ICE_COFFEE_PICK) {
        if ((act >= ACT_IC_PICK_BASE && act < ACT_IC_PICK_BASE + 9) || act == ACT_IC_CONFIRM) {
            ic_completing = true;
        }
    }

    if (!apply_canonical_action(ctx, s, canon, act)) return false;

    if (solo_abba) ++tel.abba_solo_cleanups;
    if (nael_lt) ++tel.nael_learning_towers;
    if (mommy_free) ++tel.mommy_free_errands;
    if (mommy_clut) ++tel.mommy_cluttered_errands;
    if (mekimi_tc) ++tel.mekimi_turbo_crawls;
    if (ic_completing) ++tel.ice_coffee_uses;
    if (snack_use) ++tel.snack_summons_uses;
    if (aviel_use) ++tel.aviel_uses;
    return true;
}

GameTelemetry simulate_game_with_ismcts(
    const RuleSet& rs,
    uint32_t seed,
    const std::string& policy_name,
    const MiniAlphaZeroModel* model,
    const ISMCTSConfig& cfg,
    bool mixed_family,
    AtomicISMCTS& mcts,
    FastRng& rng,
    int max_steps,
    bool trace_metrics) {
    BoardContext ctx;
    GameState cur;
    create_initial_game_state(rs, seed, ctx, cur);

    GameTelemetry tel{};
    tel.seed = seed;
    tel.difficulty = rs.difficulty;
    tel.ruleset_name = rs.name;
    tel.policy_name = policy_name;
    tel.layout_score = compute_layout_toughness_score(ctx, cur);
    tel.has_trace = trace_metrics;

    ISMCTSConfig lcfg = cfg;
    if (trace_metrics) lcfg.collect_step_trace = true;
    uint8_t last_logged_round = 0;

    mcts.clear_tree();
    TurnCanonState canon{};
    EventTrace tr;
    int guard = 0;

    while (cur.phase != Phase::WON && cur.phase != Phase::LOST && guard < max_steps) {
        ++guard;
        if (cur.phase == Phase::TURN || cur.phase == Phase::SUBSTEP) {
            ObservableState obs = to_observable(ctx, cur);
            bool kid_turn = mixed_family && (obs.active_helper == HELPER_NAEL || obs.active_helper == HELPER_MEKIMI);
            bool need_round_v = trace_metrics && (cur.round_num > last_logged_round);
            if (kid_turn && obs.phase == Phase::TURN) {
                if (need_round_v) {
                    float vr = 0.5f;
                    if (model && model->initialized) {
                        SmallVec<uint8_t, 32> acts;
                        uint64_t lmask = 0;
                        get_canonical_actions(obs, canon, acts, &lmask);
                        ObsFeatures feat;
                        extract_observable_features(obs, canon, lmask, feat);
                        vr = std::clamp(model->net.eval_value(feat), 0.0f, 1.0f);
                    }
                    tel.v_r.push_back(vr);
                    last_logged_round = cur.round_num;
                }
                PlanStep ps = choose_casual_step(obs);
                if (!apply_plan_step_with_telemetry(ctx, cur, ps, tel)) {
                    if (cur.phase == Phase::TURN) apply_end_turn_actions(ctx, cur);
                }
                if (ps.kind == PlanStepKind::MOVE) {
                    canon.prev_pure_move_slot = -1;
                    canon.reset_room_handoffs();
                }
                canon.reset_for_new_turn();
            } else if (kid_turn && obs.phase == Phase::SUBSTEP &&
                       (obs.substep_kind == SubstepKind::OVERTIME_DECISION ||
                        obs.substep_kind == SubstepKind::RUSH_DECISION)) {
                if (need_round_v) {
                    float vr = 0.5f;
                    if (model && model->initialized) {
                        SmallVec<uint8_t, 32> acts;
                        uint64_t lmask = 0;
                        get_canonical_actions(obs, canon, acts, &lmask);
                        ObsFeatures feat;
                        extract_observable_features(obs, canon, lmask, feat);
                        vr = std::clamp(model->net.eval_value(feat), 0.0f, 1.0f);
                    }
                    tel.v_r.push_back(vr);
                    last_logged_round = cur.round_num;
                }
                if (obs.substep_kind == SubstepKind::OVERTIME_DECISION) apply_overtime_choice(ctx, cur, false);
                else apply_rush_choice(ctx, cur, false, nullptr);
                canon.reset_for_new_turn();
            } else {
                ISMCTSResult sr = mcts.search(obs, canon, model, lcfg, rng);
                if (need_round_v) {
                    tel.v_r.push_back(std::clamp(sr.root_q, 0.0f, 1.0f));
                    last_logged_round = cur.round_num;
                }
                if (trace_metrics) {
                    if (sr.used_forced_win) {
                        ++tel.n_forced_win_steps;
                    } else if (sr.used_expectimax) {
                        ++tel.n_expectimax_steps;
                    } else if (sr.step_trace.valid) {
                        if (sr.step_trace.n_legal >= 2) {
                            if (sr.step_trace.cas_fpu_fallback) ++tel.n_cas_fpu_fallback;
                            if (sr.step_trace.q_cas > sr.step_trace.q_best + 1e-4f) ++tel.n_qcas_gt_qbest;
                        }
                        tel.step_traces.push_back(sr.step_trace);
                    }
                }
                if (!apply_canonical_action_with_telemetry(ctx, cur, canon, sr.chosen_action, tel)) {
                    if (cur.phase == Phase::SUBSTEP) cancel_substep(cur);
                    apply_end_turn_actions(ctx, cur);
                }
            }
        } else if (cur.phase == Phase::EVENT_READY) {
            resolve_event_flip(ctx, cur, &tr);
            for (NoteKind nk : tr.note_kinds) {
                if (nk == NoteKind::BARRIER) ++tel.abba_clutter_guards;
            }
        } else if (cur.phase == Phase::EVENT_RESOLVED) {
            advance_after_event(ctx, cur, nullptr);
            canon.reset_for_new_turn();
        } else {
            break;
        }
    }

    uint8_t m_left = static_cast<uint8_t>(
        cur.chore_row.sz + cur.chore_deck.sz +
        cur.carried_errands[0].sz + cur.carried_errands[1].sz +
        cur.carried_errands[2].sz + cur.carried_errands[3].sz);
    tel.won = (cur.phase == Phase::WON);
    tel.phase = cur.phase;
    tel.rounds_played = cur.round_num;
    tel.total_turns = cur.total_turns;
    tel.missions_done = cur.done_chores.sz;
    tel.missions_total = rs.total_chores;
    tel.missions_left = m_left;
    tel.clock_remaining = cur.clock_remaining();
    tel.clock_length = cur.clock_row.sz;
    tel.clock_shields_left = cur.clock_shields.sz;
    tel.loss_category = cur.loss_category;
    tel.reshuffles = cur.reshuffle_count;
    return tel;
}

bool map_casual_step_to_canonical(
    const BoardContext& ctx,
    const ObservableState& obs,
    const TurnCanonState& canon,
    const PlanStep& ps,
    uint8_t& out_act) noexcept {
    (void)ctx;
    switch (ps.kind) {
        case PlanStepKind::MOVE:
            if (ps.arg1 >= 9) return false;
            out_act = static_cast<uint8_t>(ACT_MOVE_BASE + ps.arg1);
            break;
        case PlanStepKind::TIDY:
            out_act = ACT_TIDY;
            break;
        case PlanStepKind::TEAM:
            out_act = ACT_TEAM_CHORE;
            break;
        case PlanStepKind::PICKUP: {
            if (ps.arg1 >= 18) return false;
            int8_t ez = CHORE_END_ZONE[ps.arg1];
            if (ez < 0 || ez >= 4) return false;
            out_act = static_cast<uint8_t>(ACT_PICKUP_BASE + ez);
            break;
        }
        case PlanStepKind::DELIVER:
            out_act = ACT_DELIVER;
            break;
        case PlanStepKind::GIVE: {
            if (ps.arg1 >= 18 || ps.arg2 >= 4) return false;
            int8_t ez = CHORE_END_ZONE[ps.arg1];
            if (ez < 0 || ez >= 4) return false;
            out_act = make_give_action(ps.arg2, static_cast<uint8_t>(ez));
            break;
        }
        case PlanStepKind::TAKE: {
            if (ps.arg1 >= 18 || ps.arg2 >= 4) return false;
            int8_t ez = CHORE_END_ZONE[ps.arg1];
            if (ez < 0 || ez >= 4) return false;
            out_act = make_take_action(ps.arg2, static_cast<uint8_t>(ez));
            break;
        }
        case PlanStepKind::COFFEE: {
            uint8_t s1 = (ps.count == 2) ? std::min(ps.arg1, ps.arg2) : ps.arg1;
            if (s1 >= 9) return false;
            out_act = static_cast<uint8_t>(ACT_IC_PICK_BASE + s1);
            break;
        }
        case PlanStepKind::SNACK:
            if (ps.arg1 >= 4) return false;
            out_act = static_cast<uint8_t>(ACT_SNACK_BASE + ps.arg1);
            break;
        case PlanStepKind::AVIEL:
            out_act = ACT_AVIEL;
            break;
        case PlanStepKind::END:
            out_act = ACT_END_TURN;
            break;
    }
    SmallVec<uint8_t, 32> acts;
    uint64_t lmask = 0;
    get_canonical_actions(obs, canon, acts, &lmask);
    return (lmask & (1ULL << out_act)) != 0;
}

namespace {

struct TrainSample {
    ObsFeatures feat;
    uint64_t legal_mask = 0;
    float target_v = 0.0f;
    AuxTargets aux{};
    float target_pi[NUM_CANONICAL_ACTIONS]{};
    bool has_policy_target = false;
    bool is_exact_target = true;
    int generation = 0;
};

struct PendingStep {
    ObsFeatures feat;
    uint64_t legal_mask = 0;
    float target_pi[NUM_CANONICAL_ACTIONS]{};
    float root_q = 0.5f;
    bool is_full = false;
    bool has_policy_target = false;
};

RuleSet make_curriculum_rs(const RuleSet& base_std, uint8_t m, uint8_t c, Difficulty diff) noexcept {
    RuleSet rs = base_std;
    rs.difficulty = diff;
    rs.total_chores = static_cast<uint8_t>(std::clamp<int>(m, 1, 18));
    rs.clock_length = static_cast<uint8_t>(std::clamp<int>(c, 1, 10));
    return rs;
}

RuleSet pick_gen0_ruleset(int game_idx, const RuleSet& beg_rs, const RuleSet& std_rs) noexcept {
    int bucket = game_idx % 20;
    if (bucket < 2) return beg_rs;  // 10% Beginner (10M/7C)
    if (bucket < 9) return make_curriculum_rs(std_rs, 12, 7, Difficulty::STANDARD);
    if (bucket < 16) return make_curriculum_rs(std_rs, 14, 6, Difficulty::STANDARD);
    return make_curriculum_rs(std_rs, 15, 6, Difficulty::STANDARD);
}

RuleSet pick_gen_ruleset(
    int gen,
    int game_idx,
    const RuleSet& beg_rs,
    const RuleSet& std_rs,
    const RuleSet& hard_rs,
    bool joint_hard,
    bool& out_is_exact) noexcept {
    if (!joint_hard) {
        out_is_exact = true;
        return std_rs;
    }
    int b = game_idx % 20;
    out_is_exact = true;
    if (gen <= 3) {
        // Gens 1-3: master 14-16M first so self-play WR stays high (55-75%)
        if (b < 2) return beg_rs;  // 10% Beginner (10M/7C)
        if (b < 7) return make_curriculum_rs(std_rs, 14, 6, Difficulty::STANDARD);  // 25% 14M
        if (b < 14) return make_curriculum_rs(std_rs, 15, 6, Difficulty::STANDARD); // 35% 15M
        if (b < 18) return make_curriculum_rs(hard_rs, 16, 6, Difficulty::HARD);    // 20% 16M
        return make_curriculum_rs(hard_rs, 17, 6, Difficulty::HARD);                // 10% 17M
    }
    if (gen <= 6) {
        // Gens 4-6: ramp into 16-18M
        if (b < 2) return beg_rs;  // 10% Beginner (10M/7C)
        if (b < 5) return make_curriculum_rs(std_rs, 14, 6, Difficulty::STANDARD);  // 15% 14M
        if (b < 10) return make_curriculum_rs(std_rs, 15, 6, Difficulty::STANDARD); // 25% 15M
        if (b < 15) return make_curriculum_rs(hard_rs, 16, 6, Difficulty::HARD);    // 25% 16M
        if (b < 19) return make_curriculum_rs(hard_rs, 17, 6, Difficulty::HARD);    // 20% 17M
        return make_curriculum_rs(hard_rs, 18, 6, Difficulty::HARD);                // 5% 18M
    }
    // Gens 7+: heaviest weight on 16-18M + 10% Beginner (10M/7C)
    if (b < 2) return beg_rs;
    if (b < 4) return make_curriculum_rs(std_rs, 14, 6, Difficulty::STANDARD);
    if (b < 7) return make_curriculum_rs(std_rs, 15, 6, Difficulty::STANDARD);
    if (b < 11) return make_curriculum_rs(hard_rs, 16, 6, Difficulty::HARD);
    if (b < 16) return make_curriculum_rs(hard_rs, 17, 6, Difficulty::HARD);
    return make_curriculum_rs(hard_rs, 18, 6, Difficulty::HARD);
}

}  // namespace

float compute_gen_lr(int gen, int total_gens, bool skip_gen0, bool is_finetune, float lr_scale) noexcept {
    float base_lr = 0.0f;
    if (is_finetune) {
        if (!skip_gen0 && gen == 0) {
            base_lr = 2.5e-4f;
        } else {
            int n_ft = skip_gen0 ? std::max(1, total_gens) : std::max(1, total_gens - 1);
            float t = (n_ft <= 1)
                ? 0.0f
                : std::clamp(static_cast<float>(std::max(0, gen - 1)) / static_cast<float>(n_ft - 1), 0.0f, 1.0f);
            // Reduced fine-tune cosine schedule: 2.5e-4 -> 5.0e-5
            base_lr = 5.0e-5f + 0.5f * (2.5e-4f - 5.0e-5f) * (1.0f + std::cos(3.14159265f * t));
        }
    } else {
        if (gen == 0) {
            base_lr = 8.0e-4f;
        } else {
            float t = static_cast<float>(std::max(0, gen - 1)) / static_cast<float>(std::max(1, total_gens - 2));
            t = std::clamp(t, 0.0f, 1.0f);
            // Stable cosine decay from 5.0e-4 down to 1.0e-4 for 4-block RMSNorm ResNet
            base_lr = 1.0e-4f + 0.5f * (5.0e-4f - 1.0e-4f) * (1.0f + std::cos(3.14159265f * t));
        }
    }
    return base_lr * lr_scale;
}

float compute_value_target(int gen, bool is_finetune, bool is_full, float z, float root_q) noexcept {
    if (gen == 0) return z;
    if (is_finetune && gen == 1) return z;
    return is_full ? (0.50f * z + 0.50f * root_q) : z;
}

namespace {

void fill_label_smoothed_target(
    uint64_t legal_mask,
    uint8_t chosen_act,
    float smooth_eps,
    float out_pi[NUM_CANONICAL_ACTIONS]) noexcept {
    std::memset(out_pi, 0, NUM_CANONICAL_ACTIONS * sizeof(float));
    int cnt = __builtin_popcountll(legal_mask);
    if (cnt <= 0) return;
    float uni = smooth_eps / static_cast<float>(cnt);
    for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) {
        if (legal_mask & (1ULL << a)) out_pi[a] = uni;
    }
    out_pi[chosen_act] += (1.0f - smooth_eps);
}

}  // namespace

ValStats eval_validation_stats(
    const RuleSet& rs,
    uint32_t seed_start,
    int n_games,
    int val_sims,
    int threads,
    const MiniAlphaZeroModel& model) {
    ValStats out{};
    if (n_games <= 0) return out;
    int nt = std::max(1, std::min(threads, n_games));
    std::vector<uint8_t> won_vec(static_cast<size_t>(n_games), 0);
    std::vector<double> brier_sum_vec(static_cast<size_t>(n_games), 0.0);
    std::vector<size_t> brier_cnt_vec(static_cast<size_t>(n_games), 0);

    std::vector<std::thread> workers;
    for (int tid = 0; tid < nt; ++tid) {
        workers.emplace_back([&, tid]() {
            AtomicISMCTS mcts;
            ISMCTSConfig scfg;
            scfg.simulations = val_sims;
            scfg.c_puct = 0.65f;
            scfg.fpu_reduction = 0.12f;
            scfg.add_dirichlet_noise = false;
            scfg.prune_policy_target = false;
            scfg.stratify_root_events = true;
            scfg.use_gen0_bootstrap = false;
            scfg.use_one_turn_win = true;
            scfg.use_expectimax = false;
            scfg.temperature = 0.0f;
            scfg.spare_clock_tiebreak = false;
            scfg.collect_step_trace = false;

            for (int i = tid; i < n_games; i += nt) {
                uint32_t seed = seed_start + static_cast<uint32_t>(i);
                FastRng rng(700001ULL + static_cast<uint64_t>(seed) * 10007ULL);
                GameTelemetry tel = simulate_game_with_ismcts(
                    rs, seed, "val", &model, scfg, false, mcts, rng, 400, true);
                won_vec[static_cast<size_t>(i)] = tel.won ? 1u : 0u;
                double y = tel.won ? 1.0 : 0.0;
                double bs = 0.0;
                for (float vr : tel.v_r) {
                    double d = static_cast<double>(std::clamp(vr, 0.0f, 1.0f)) - y;
                    bs += d * d;
                }
                brier_sum_vec[static_cast<size_t>(i)] = bs;
                brier_cnt_vec[static_cast<size_t>(i)] = tel.v_r.size();
            }
        });
    }
    for (auto& w : workers) w.join();

    int wins = 0;
    double total_bs = 0.0;
    size_t total_cnt = 0;
    for (int i = 0; i < n_games; ++i) {
        wins += won_vec[static_cast<size_t>(i)];
        total_bs += brier_sum_vec[static_cast<size_t>(i)];
        total_cnt += brier_cnt_vec[static_cast<size_t>(i)];
    }
    out.win_rate = static_cast<double>(wins) / static_cast<double>(n_games);
    out.brier = (total_cnt > 0) ? (total_bs / static_cast<double>(total_cnt)) : 0.0;
    return out;
}

double eval_validation_wr(
    const RuleSet& rs,
    uint32_t seed_start,
    int n_games,
    int val_sims,
    int threads,
    const MiniAlphaZeroModel& model) {
    return eval_validation_stats(rs, seed_start, n_games, val_sims, threads, model).win_rate;
}

namespace {

struct TrainLogMeta {
    bool is_finetune = false;
    bool early_stopped = false;
    std::string init_model_sha256;
    bool has_baseline = false;
    double baseline_val_std_wr = 0.0;
    double baseline_val_hard_wr = 0.0;
    double baseline_val_brier = 0.0;
};

void save_train_log_json(
    const std::string& path,
    const TrainConfig& cfg,
    const RuleSet& std_rs,
    const RuleSet& hard_rs,
    const std::vector<GenMetrics>& hist,
    const TrainLogMeta& meta) {
    std::ofstream ofs(path);
    if (!ofs) return;
    std::string model_sha = sha256_file_hex(cfg.out_model_path);
    int max_m = std::max<int>(std_rs.total_chores, hard_rs.total_chores);
    int min_c = std::min<int>(6, std_rs.clock_length);
    int max_c = std::max<int>(7, std_rs.clock_length);
    ofs << "{\n"
        << "  \"ruleset\":" << json_escape(std_rs.name) << ",\n"
        << "  \"gens\":" << cfg.gens << ",\n"
        << "  \"games_per_gen\":" << cfg.games_per_gen << ",\n"
        << "  \"gen0_warmstart_games\":" << cfg.gen0_warmstart_games << ",\n"
        << "  \"joint_hard\":" << (cfg.joint_hard ? "true" : "false") << ",\n"
        << "  \"is_finetune\":" << (meta.is_finetune ? "true" : "false") << ",\n"
        << "  \"skip_gen0\":" << (cfg.skip_gen0 ? "true" : "false") << ",\n"
        << "  \"init_model_sha256\":" << (meta.init_model_sha256.empty() ? "null" : json_escape(meta.init_model_sha256)) << ",\n"
        << "  \"lr_scale\":" << cfg.lr_scale << ",\n"
        << "  \"l2sp\":" << cfg.l2sp << ",\n"
        << "  \"early_stop_enabled\":" << (cfg.early_stop ? "true" : "false") << ",\n"
        << "  \"early_stopped\":" << (meta.early_stopped ? "true" : "false") << ",\n"
        << "  \"baseline_val_std_wr\":";
    if (meta.has_baseline) ofs << meta.baseline_val_std_wr; else ofs << "null";
    ofs << ",\n  \"baseline_val_hard_wr\":";
    if (meta.has_baseline && cfg.joint_hard) ofs << meta.baseline_val_hard_wr; else ofs << "null";
    ofs << ",\n  \"baseline_val_brier\":";
    if (meta.has_baseline) ofs << meta.baseline_val_brier; else ofs << "null";
    ofs << ",\n"
        << "  \"fast_sims\":" << cfg.fast_sims << ",\n"
        << "  \"full_sims\":" << cfg.full_sims << ",\n"
        << "  \"full_prob\":" << cfg.full_prob << ",\n"
        << "  \"val_std_games\":" << cfg.val_std_games << ",\n"
        << "  \"val_hard_games\":" << cfg.val_hard_games << ",\n"
        << "  \"val_sims\":" << cfg.val_sims << ",\n"
        << "  \"support_manifest\":{"
        << "\"model_sha256\":" << (model_sha.empty() ? "null" : json_escape(model_sha))
        << ",\"feature_schema_version\":\""
        << ((SLOT_FEAT_DIM == SLOT_BASE_DIM && GLOB_FEAT_DIM == GLOB_BASE_DIM)
                ? "maz2_v1_32x144"
                : ("maz2_v2_spare_" + std::to_string(SLOT_FEAT_DIM) + "x" + std::to_string(GLOB_FEAT_DIM)))
        << "\""
        << ",\"base_ruleset\":" << std_rs.to_json()
        << ",\"varied_ranges\":";
    if (cfg.joint_hard) {
        ofs << "{\"total_chores\":[10," << max_m << "],\"clock_length\":[" << min_c << "," << max_c
            << "],\"box_time_flies\":[false,true],\"difficulty\":[\"BEGINNER\",\"STANDARD\",\"HARD\"]}";
    } else {
        ofs << "{\"total_chores\":[" << int(std_rs.total_chores) << "," << int(std_rs.total_chores)
            << "],\"clock_length\":[" << int(std_rs.clock_length) << "," << int(std_rs.clock_length)
            << "],\"box_time_flies\":[" << (std_rs.box_time_flies ? "true" : "false")
            << "],\"difficulty\":[" << json_escape(difficulty_name(std_rs.difficulty)) << "]}";
    }
    ofs << ",\"collision_groups\":[[\"one_more_thing\",\"baton_pass\",\"rush_hour_surge\",\"double_or_nothing\"]]"
        << ",\"unencoded_fields\":[\"refill_timing\",\"toolbox_cap\",\"max_blocked_meltdown\",\"zone_overflow_rule\",\"errand_carry_limit\",\"reshuffle_penalty\",\"balagan_spillover\"]"
        << "},\n"
        << "  \"generations\":[\n";
    for (size_t i = 0; i < hist.size(); ++i) {
        const auto& g = hist[i];
        ofs << "    {\"gen\":" << g.gen
            << ",\"games\":" << g.games
            << ",\"selfplay_win_rate\":" << g.selfplay_win_rate
            << ",\"avg_missions_done\":" << g.avg_missions_done
            << ",\"value_loss\":" << g.value_loss
            << ",\"policy_loss\":" << g.policy_loss
            << ",\"policy_entropy\":" << g.policy_entropy
            << ",\"policy_kl\":" << g.policy_kl
            << ",\"lr\":" << g.lr
            << ",\"trunk_lr_scale\":" << g.trunk_lr_scale
            << ",\"pure_z_targets\":" << (g.pure_z_targets ? "true" : "false")
            << ",\"val_std_win_rate\":" << g.val_std_win_rate
            << ",\"val_hard_win_rate\":" << g.val_hard_win_rate
            << ",\"val_std_brier\":" << g.val_std_brier
            << ",\"val_hard_brier\":" << g.val_hard_brier
            << ",\"val_brier\":" << g.val_brier
            << ",\"replay_size\":" << g.replay_size
            << ",\"elapsed_sec\":" << g.elapsed_sec
            << ",\"saved_best\":" << (g.saved_best ? "true" : "false") << "}";
        if (i + 1 < hist.size()) ofs << ",";
        ofs << "\n";
    }
    ofs << "  ]\n}\n";
}

}  // namespace

std::vector<GenMetrics> train_mini_alphazero(const TrainConfig& cfg, MiniAlphaZeroModel& out_model) {
    RuleSet std_rs = cfg.ruleset_json_path.empty()
        ? get_ruleset(cfg.ruleset_name, Difficulty::STANDARD)
        : load_ruleset_json_file(cfg.ruleset_json_path);
    std_rs.validate();
    RuleSet beg_rs = cfg.ruleset_json_path.empty()
        ? get_ruleset(cfg.ruleset_name, Difficulty::BEGINNER)
        : make_curriculum_rs(std_rs, std::min<uint8_t>(10, std_rs.total_chores), std::max<uint8_t>(7, std_rs.clock_length), Difficulty::BEGINNER);
    RuleSet hard_rs = cfg.ruleset_json_path.empty()
        ? get_ruleset(cfg.ruleset_name, Difficulty::HARD)
        : make_curriculum_rs(std_rs, std::min<uint8_t>(18, static_cast<uint8_t>(std_rs.total_chores + 2)), std_rs.clock_length, Difficulty::HARD);

    const bool is_finetune = !cfg.init_model_path.empty();
    if (cfg.skip_gen0 && !is_finetune) {
        throw std::runtime_error("--skip-gen0 requires --init-model");
    }
    if (cfg.l2sp > 0.0f && !is_finetune) {
        throw std::runtime_error("--l2sp > 0 requires --init-model");
    }

    std::vector<float> theta_base;
    TrainLogMeta log_meta{};
    log_meta.is_finetune = is_finetune;

    if (is_finetune) {
        if (!out_model.load(cfg.init_model_path)) {
            throw std::runtime_error("Failed to load --init-model from: " + cfg.init_model_path);
        }
        theta_base = out_model.net.params;
        log_meta.init_model_sha256 = sha256_file_hex(cfg.init_model_path);
    } else {
        out_model.init(cfg.seed);
    }

    AdamWState opt;
    opt.init(out_model.net.params.size());

    std::vector<TrainSample> replay;
    replay.reserve(cfg.max_replay_samples + 40000);
    FastRng train_rng(cfg.seed ^ 0xA5A55A5AULL);

    MiniAlphaZeroModel best_model = out_model;
    double best_score = -1e9;
    bool have_target_best = false;
    bool have_gen2_best = false;
    std::vector<GenMetrics> history;

    const int nt = std::max(1, cfg.threads);
    const size_t bs = static_cast<size_t>(std::max(16, cfg.batch_size));
    const size_t p_sz = out_model.net.params.size();
    const auto t_start = std::chrono::steady_clock::now();

    double baseline_wr = 0.0;
    double baseline_brier = 0.0;
    double prev_wr = 0.0;
    double prev_brier = 0.0;
    int plateau_streak = 0;

    if (is_finetune) {
        // Save initial baseline checkpoint immediately so degraded fine-tuning cannot overwrite it
        if (!out_model.save(cfg.out_model_path)) {
            throw std::runtime_error("Failed to write initial baseline checkpoint: " + cfg.out_model_path);
        }
        ValStats vs_std = eval_validation_stats(std_rs, 500000u, cfg.val_std_games, cfg.val_sims, nt, out_model);
        ValStats vs_hard = cfg.joint_hard
            ? eval_validation_stats(hard_rs, 500100u, cfg.val_hard_games, cfg.val_sims, nt, out_model)
            : ValStats{};
        baseline_wr = cfg.joint_hard ? (0.50 * vs_std.win_rate + 0.50 * vs_hard.win_rate) : vs_std.win_rate;
        baseline_brier = cfg.joint_hard ? (0.50 * vs_std.brier + 0.50 * vs_hard.brier) : vs_std.brier;
        best_score = baseline_wr - 0.50 * baseline_brier;
        have_target_best = true;
        have_gen2_best = true;
        prev_wr = baseline_wr;
        prev_brier = baseline_brier;
        log_meta.has_baseline = true;
        log_meta.baseline_val_std_wr = vs_std.win_rate;
        log_meta.baseline_val_hard_wr = vs_hard.win_rate;
        log_meta.baseline_val_brier = baseline_brier;
    }

    std::cout << "=== MAZ2 Grid-ResNet Training (" << p_sz << " params): " << std_rs.name
              << " (Standard " << static_cast<int>(std_rs.total_chores) << "M/" << static_cast<int>(std_rs.clock_length) << "C"
              << ", Hard " << static_cast<int>(hard_rs.total_chores) << "M/" << static_cast<int>(hard_rs.clock_length) << "C"
              << ", gens=" << cfg.gens << ", games/gen=" << cfg.games_per_gen
              << ", gen0_ws=" << cfg.gen0_warmstart_games
              << ", fast/full=" << cfg.fast_sims << "/" << cfg.full_sims
              << ", joint_hard=" << (cfg.joint_hard ? 1 : 0)
              << ", finetune=" << (is_finetune ? 1 : 0)
              << ", skip_gen0=" << (cfg.skip_gen0 ? 1 : 0)
              << ", l2sp=" << cfg.l2sp << ") ===\n";
    std::cout << "Gen | SelfPlay WR | AvgDone | Val Std WR | Val Hard WR | Val Brier | V-Loss | P-Loss | H(pi)  | P-KL   | Replay | Time(s) | Best\n";

    const int start_gen = cfg.skip_gen0 ? 1 : 0;
    const int end_gen = cfg.skip_gen0 ? cfg.gens : (cfg.gens - 1);

    for (int gen = start_gen; gen <= end_gen; ++gen) {
        auto g_t0 = std::chrono::steady_clock::now();

        // Evict non-exact curriculum samples at start of Gen 3 so Gens 3+ train 100% on exact target rules
        if (gen == 3) {
            auto it = std::remove_if(replay.begin(), replay.end(), [](const TrainSample& s) {
                return !s.is_exact_target;
            });
            replay.erase(it, replay.end());
        }

        const int gen_games = (gen == 0) ? cfg.gen0_warmstart_games : cfg.games_per_gen;

        // 1. Parallel Episode Generation (deterministic per-game RNG & ordering)
        std::vector<std::vector<TrainSample>> per_game_samples(static_cast<size_t>(std::max(0, gen_games)));
        std::atomic<int> sp_wins{0};
        std::atomic<uint64_t> sp_done_sum{0};
        const MiniAlphaZeroModel cur_snapshot = out_model;

        std::vector<std::thread> sp_workers;
        for (int tid = 0; tid < nt; ++tid) {
            sp_workers.emplace_back([&, tid]() {
                AtomicISMCTS mcts;
                std::vector<PendingStep> ep_steps;
                ep_steps.reserve(80);
                int local_wins = 0;
                uint64_t local_done = 0;

                for (int gi = tid; gi < gen_games; gi += nt) {
                    FastRng rng(cfg.seed + static_cast<uint64_t>(gen + 1) * 1000003ULL + static_cast<uint64_t>(gi) * 7919ULL);
                    auto& local_out = per_game_samples[static_cast<size_t>(gi)];
                    bool is_exact = true;
                    RuleSet rs = (gen == 0)
                        ? pick_gen0_ruleset(gi, beg_rs, std_rs)
                        : pick_gen_ruleset(gen, gi, beg_rs, std_rs, hard_rs, cfg.joint_hard, is_exact);
                    if (gen == 0) is_exact = false;
                    uint32_t gseed = 1000000u + static_cast<uint32_t>(gen) * 100000u + static_cast<uint32_t>(gi);

                    BoardContext ctx;
                    GameState cur;
                    create_initial_game_state(rs, gseed, ctx, cur);
                    mcts.clear_tree();
                    TurnCanonState canon{};
                    ep_steps.clear();

                    int guard = 0;
                    while (cur.phase != Phase::WON && cur.phase != Phase::LOST && guard < 360) {
                        ++guard;
                        if (gen == 0) {
                            if (cur.phase == Phase::TURN) {
                                ObservableState obs = to_observable(ctx, cur);
                                SmallVec<uint8_t, 32> acts;
                                uint64_t lmask = 0;
                                get_canonical_actions(obs, canon, acts, &lmask);
                                int lcount = __builtin_popcountll(lmask);
                                PlanStep ps = choose_casual_step(obs);

                                if (ps.kind == PlanStepKind::AVIEL && cur.actions_remaining == 2) {
                                    // Record ValueNet sample only; apply directly without setting aviel_locked
                                    if (lcount >= 1) {
                                        PendingStep step{};
                                        extract_observable_features(obs, canon, lmask, step.feat);
                                        step.legal_mask = lmask;
                                        step.has_policy_target = false;
                                        ep_steps.push_back(step);
                                    }
                                    if (!apply_early_prep(ctx, cur)) {
                                        apply_end_turn_actions(ctx, cur);
                                    }
                                } else if (ps.kind == PlanStepKind::COFFEE && ps.count == 2) {
                                    uint8_t s1 = std::min(ps.arg1, ps.arg2);
                                    uint8_t s2 = std::max(ps.arg1, ps.arg2);
                                    uint8_t a1 = static_cast<uint8_t>(ACT_IC_PICK_BASE + s1);
                                    if ((lmask & (1ULL << a1)) != 0) {
                                        PendingStep step{};
                                        extract_observable_features(obs, canon, lmask, step.feat);
                                        step.legal_mask = lmask;
                                        if (lcount > 1) {
                                            fill_label_smoothed_target(lmask, a1, 0.10f, step.target_pi);
                                            step.has_policy_target = true;
                                        }
                                        ep_steps.push_back(step);
                                        if (!apply_canonical_action(ctx, cur, canon, a1)) {
                                            apply_end_turn_actions(ctx, cur);
                                        } else if (cur.phase == Phase::SUBSTEP) {
                                            ObservableState obs2 = to_observable(ctx, cur);
                                            SmallVec<uint8_t, 32> acts2;
                                            uint64_t lmask2 = 0;
                                            get_canonical_actions(obs2, canon, acts2, &lmask2);
                                            int lcount2 = __builtin_popcountll(lmask2);
                                            uint8_t a2 = static_cast<uint8_t>(ACT_IC_PICK_BASE + s2);
                                            if ((lmask2 & (1ULL << a2)) != 0) {
                                                PendingStep step2{};
                                                extract_observable_features(obs2, canon, lmask2, step2.feat);
                                                step2.legal_mask = lmask2;
                                                if (lcount2 > 1) {
                                                    fill_label_smoothed_target(lmask2, a2, 0.10f, step2.target_pi);
                                                    step2.has_policy_target = true;
                                                }
                                                ep_steps.push_back(step2);
                                                if (!apply_canonical_action(ctx, cur, canon, a2)) {
                                                    cancel_substep(cur);
                                                }
                                            } else if (!apply_canonical_action(ctx, cur, canon, ACT_IC_CONFIRM)) {
                                                cancel_substep(cur);
                                            }
                                        }
                                    } else {
                                        if (lcount >= 1) {
                                            PendingStep step{};
                                            extract_observable_features(obs, canon, lmask, step.feat);
                                            step.legal_mask = lmask;
                                            ep_steps.push_back(step);
                                        }
                                        GameTelemetry dummy{};
                                        if (!apply_plan_step_with_telemetry(ctx, cur, ps, dummy)) {
                                            apply_end_turn_actions(ctx, cur);
                                        }
                                    }
                                } else {
                                    uint8_t mapped_act = ACT_END_TURN;
                                    if (map_casual_step_to_canonical(ctx, obs, canon, ps, mapped_act)) {
                                        if (lcount >= 1) {
                                            PendingStep step{};
                                            extract_observable_features(obs, canon, lmask, step.feat);
                                            step.legal_mask = lmask;
                                            if (lcount > 1) {
                                                fill_label_smoothed_target(lmask, mapped_act, 0.10f, step.target_pi);
                                                step.has_policy_target = true;
                                            }
                                            ep_steps.push_back(step);
                                        }
                                        if (!apply_canonical_action(ctx, cur, canon, mapped_act)) {
                                            if (cur.phase == Phase::SUBSTEP) cancel_substep(cur);
                                            apply_end_turn_actions(ctx, cur);
                                        } else if (ps.kind == PlanStepKind::COFFEE && cur.phase == Phase::SUBSTEP) {
                                            apply_canonical_action(ctx, cur, canon, ACT_IC_CONFIRM);
                                        }
                                    } else {
                                        if (lcount >= 1) {
                                            PendingStep step{};
                                            extract_observable_features(obs, canon, lmask, step.feat);
                                            step.legal_mask = lmask;
                                            ep_steps.push_back(step);
                                        }
                                        GameTelemetry dummy{};
                                        if (!apply_plan_step_with_telemetry(ctx, cur, ps, dummy)) {
                                            apply_end_turn_actions(ctx, cur);
                                        }
                                        if (ps.kind == PlanStepKind::MOVE) {
                                            canon.prev_pure_move_slot = -1;
                                            canon.reset_room_handoffs();
                                        }
                                    }
                                }
                            } else if (cur.phase == Phase::SUBSTEP) {
                                if (cur.substep_kind == SubstepKind::OVERTIME_DECISION) {
                                    apply_overtime_choice(ctx, cur, rng.next_float() < 0.25f);
                                } else if (cur.substep_kind == SubstepKind::BATON_PICK) {
                                    uint8_t cands[4];
                                    uint8_t nc = 0;
                                    for (uint8_t h = 0; h < 4; ++h) {
                                        if ((cur.acted_helpers_mask & (1u << h)) == 0) cands[nc++] = h;
                                    }
                                    apply_baton_pick(ctx, cur, nc > 0 ? cands[rng.next_below(nc)] : 0);
                                    canon.reset_for_new_turn();
                                } else if (cur.substep_kind == SubstepKind::RUSH_DECISION) {
                                    bool do_push = (__builtin_popcount(cur.rush_zone_mask) <= 1) && (rng.next_float() < 0.25f);
                                    apply_rush_choice(ctx, cur, do_push, nullptr);
                                    canon.reset_for_new_turn();
                                } else {
                                    cancel_substep(cur);
                                }
                            } else if (cur.phase == Phase::EVENT_READY) {
                                resolve_event_flip(ctx, cur, nullptr);
                            } else if (cur.phase == Phase::EVENT_RESOLVED) {
                                advance_after_event(ctx, cur, nullptr);
                                canon.reset_for_new_turn();
                            } else {
                                break;
                            }
                        } else {
                            // Gens 1+: 100% pure neural self-play MCTS with KataGo policy target pruning
                            if (cur.phase == Phase::TURN || cur.phase == Phase::SUBSTEP) {
                                ObservableState obs = to_observable(ctx, cur);
                                bool is_full = (rng.next_float() < cfg.full_prob);

                                ISMCTSConfig scfg;
                                scfg.simulations = is_full ? cfg.full_sims : cfg.fast_sims;
                                scfg.c_puct = 0.65f;
                                scfg.fpu_reduction = 0.12f;
                                scfg.add_dirichlet_noise = is_full;
                                scfg.prune_policy_target = is_full;
                                scfg.stratify_root_events = true;
                                scfg.use_gen0_bootstrap = false;
                                scfg.use_one_turn_win = true;
                                scfg.use_expectimax = false;
                                scfg.spare_clock_tiebreak = false;
                                scfg.collect_step_trace = false;
                                if (is_full) {
                                    if (obs.round_num == 1) scfg.temperature = 0.50f;
                                    else if (obs.round_num == 2) scfg.temperature = 0.20f;
                                    else scfg.temperature = 0.0f;
                                } else {
                                    scfg.temperature = 0.0f;
                                }

                                ISMCTSResult sr = mcts.search(obs, canon, &cur_snapshot, scfg, rng);

                                int lcount = __builtin_popcountll(sr.legal_mask);
                                if (lcount >= 1) {
                                    PendingStep ps{};
                                    extract_observable_features(obs, canon, sr.legal_mask, ps.feat);
                                    ps.legal_mask = sr.legal_mask;
                                    std::memcpy(ps.target_pi, sr.visit_probs, sizeof(ps.target_pi));
                                    ps.root_q = sr.root_q;
                                    ps.is_full = is_full;
                                    ps.has_policy_target = (is_full || sr.used_forced_win) && (lcount > 1);
                                    ep_steps.push_back(ps);
                                }

                                if (!apply_canonical_action(ctx, cur, canon, sr.chosen_action)) {
                                    if (cur.phase == Phase::SUBSTEP) cancel_substep(cur);
                                    apply_end_turn_actions(ctx, cur);
                                }
                            } else if (cur.phase == Phase::EVENT_READY) {
                                resolve_event_flip(ctx, cur, nullptr);
                            } else if (cur.phase == Phase::EVENT_RESOLVED) {
                                advance_after_event(ctx, cur, nullptr);
                                canon.reset_for_new_turn();
                            } else {
                                break;
                            }
                        }
                    }

                    bool won = (cur.phase == Phase::WON);
                    if (won) ++local_wins;
                    local_done += cur.done_chores.sz;
                    float z = won ? 1.0f : 0.0f;

                    uint8_t m_left = static_cast<uint8_t>(
                        cur.chore_row.sz + cur.chore_deck.sz +
                        cur.carried_errands[0].sz + cur.carried_errands[1].sz +
                        cur.carried_errands[2].sz + cur.carried_errands[3].sz);
                    int spare_clk = won ? std::max(0, static_cast<int>(cur.clock_remaining()) - 1 + static_cast<int>(cur.clock_shields.sz)) : 0;
                    AuxTargets aux{};
                    aux.missions_left_frac = std::clamp(static_cast<float>(m_left) / static_cast<float>(std::max<uint8_t>(1, rs.total_chores)), 0.0f, 1.0f);
                    aux.spare_clocks_frac = std::clamp(static_cast<float>(spare_clk) / static_cast<float>(std::max<uint8_t>(1, rs.clock_length)), 0.0f, 1.0f);
                    aux.blocked_frac = std::clamp(static_cast<float>(count_blocked_rooms(cur.rooms_mask)) / 9.0f, 0.0f, 1.0f);

                    for (const auto& ps : ep_steps) {
                        TrainSample ts{};
                        ts.feat = ps.feat;
                        ts.legal_mask = ps.legal_mask;
                        ts.aux = aux;
                        ts.target_v = compute_value_target(gen, is_finetune, ps.is_full, z, ps.root_q);
                        if (ps.has_policy_target) {
                            std::memcpy(ts.target_pi, ps.target_pi, sizeof(ts.target_pi));
                        }
                        ts.has_policy_target = ps.has_policy_target;
                        ts.is_exact_target = is_exact;
                        ts.generation = gen;
                        local_out.push_back(ts);
                    }
                }
                sp_wins += local_wins;
                sp_done_sum += local_done;
            });
        }
        for (auto& w : sp_workers) w.join();

        for (auto& gv : per_game_samples) {
            replay.insert(replay.end(), gv.begin(), gv.end());
            gv.clear();
        }
        if (replay.size() > cfg.max_replay_samples) {
            size_t excess = replay.size() - cfg.max_replay_samples;
            replay.erase(replay.begin(), replay.begin() + static_cast<ptrdiff_t>(excess));
        }

        // 2. Parallel Mini-Batch AdamW Training (Shared-Trunk Value + Aux + Policy)
        const size_t n_all = replay.size();
        std::vector<size_t> indices(n_all);
        size_t n_pol = 0;
        double h_pi_sum = 0.0;
        for (size_t i = 0; i < n_all; ++i) {
            indices[i] = i;
            if (replay[i].has_policy_target) {
                ++n_pol;
                double h = 0.0;
                const float* tp = replay[i].target_pi;
                for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) {
                    if (tp[a] > 1e-8f) {
                        h -= static_cast<double>(tp[a]) * std::log(static_cast<double>(tp[a]));
                    }
                }
                h_pi_sum += h;
            }
        }
        double mean_h_pi = (n_pol == 0) ? 0.0 : (h_pi_sum / static_cast<double>(n_pol));

        const float lr = compute_gen_lr(gen, cfg.gens, cfg.skip_gen0, is_finetune, cfg.lr_scale);
        const float trunk_lr_scale = (is_finetune && gen == 1) ? 0.25f : 1.0f;
        const size_t trunk_end = (is_finetune && gen == 1) ? GridResNet::OFF_W_TRUNK : 0u;
        const bool pure_z = (gen == 0) || (is_finetune && gen == 1);
        const std::vector<float>* l2sp_base = (is_finetune && cfg.l2sp > 0.0f) ? &theta_base : nullptr;
        int epochs = (gen == 0) ? cfg.gen0_epochs : cfg.epochs_per_gen;

        std::vector<std::vector<float>> t_grads(static_cast<size_t>(nt), std::vector<float>(p_sz, 0.0f));
        std::vector<float> sum_grads(p_sz, 0.0f);

        double last_v_loss = 0.0;
        double last_p_loss = 0.0;

        for (int ep = 0; ep < epochs; ++ep) {
            train_rng.shuffle(indices.data(), static_cast<int>(indices.size()));

            double v_loss_sum = 0.0;
            double p_loss_sum = 0.0;
            size_t v_seen = 0;
            size_t p_seen = 0;

            for (size_t off = 0; off < indices.size(); off += bs) {
                size_t end = std::min(indices.size(), off + bs);
                size_t bsz = end - off;
                std::vector<double> t_vloss(static_cast<size_t>(nt), 0.0);
                std::vector<double> t_ploss(static_cast<size_t>(nt), 0.0);
                std::vector<size_t> t_pcnt(static_cast<size_t>(nt), 0);
                std::vector<std::thread> workers;
                for (int tid = 0; tid < nt; ++tid) {
                    workers.emplace_back([&, tid]() {
                        auto& g = t_grads[static_cast<size_t>(tid)];
                        std::fill(g.begin(), g.end(), 0.0f);
                        double vl_s = 0.0, pl_s = 0.0;
                        size_t pc = 0;
                        for (size_t i = off + static_cast<size_t>(tid); i < end; i += static_cast<size_t>(nt)) {
                            const auto& s = replay[indices[i]];
                            float vl = 0.0f, pl = 0.0f;
                            out_model.net.forward_backward(
                                s.feat, s.target_v, s.aux, s.has_policy_target,
                                s.legal_mask, s.target_pi, g.data(), 0.25f, &vl, &pl);
                            vl_s += static_cast<double>(vl);
                            if (s.has_policy_target) { pl_s += static_cast<double>(pl); ++pc; }
                        }
                        t_vloss[static_cast<size_t>(tid)] = vl_s;
                        t_ploss[static_cast<size_t>(tid)] = pl_s;
                        t_pcnt[static_cast<size_t>(tid)] = pc;
                    });
                }
                for (auto& w : workers) w.join();

                std::fill(sum_grads.begin(), sum_grads.end(), 0.0f);
                float inv_b = 1.0f / static_cast<float>(bsz);
                for (int tid = 0; tid < nt; ++tid) {
                    v_loss_sum += t_vloss[static_cast<size_t>(tid)];
                    p_loss_sum += t_ploss[static_cast<size_t>(tid)];
                    p_seen += t_pcnt[static_cast<size_t>(tid)];
                    const auto& g = t_grads[static_cast<size_t>(tid)];
                    for (size_t k = 0; k < p_sz; ++k) sum_grads[k] += g[k];
                }
                for (size_t k = 0; k < p_sz; ++k) sum_grads[k] *= inv_b;
                opt.update(
                    out_model.net.params, sum_grads, lr, 3e-4f, 1.5f,
                    trunk_end, trunk_lr_scale, l2sp_base, cfg.l2sp);
                v_seen += bsz;
            }
            last_v_loss = (v_seen > 0) ? (v_loss_sum / static_cast<double>(v_seen)) : 0.0;
            last_p_loss = (p_seen > 0) ? (p_loss_sum / static_cast<double>(p_seen)) : 0.0;
        }

        // Save per-generation checkpoint!
        out_model.save(cfg.out_model_path + ".gen" + std::to_string(gen) + ".bin");

        // 3. Held-out validation (disjoint seeds 500,000..500,199) with pure neural MCTS
        ValStats vs_std = eval_validation_stats(std_rs, 500000u, cfg.val_std_games, cfg.val_sims, nt, out_model);
        ValStats vs_hard = cfg.joint_hard
            ? eval_validation_stats(hard_rs, 500100u, cfg.val_hard_games, cfg.val_sims, nt, out_model)
            : ValStats{};
        double val_std = vs_std.win_rate;
        double val_hard = vs_hard.win_rate;
        double val_wr = cfg.joint_hard ? (0.50 * val_std + 0.50 * val_hard) : val_std;
        double val_brier = cfg.joint_hard ? (0.50 * vs_std.brier + 0.50 * vs_hard.brier) : vs_std.brier;

        bool saved = false;
        if (is_finetune) {
            // Noise-resistant Brier + paired WR gate against pre-Gen-1 baseline
            double score = val_wr - 0.50 * val_brier;
            if (score > best_score + 1e-9 && val_wr >= baseline_wr - 0.05) {
                best_score = score;
                best_model = out_model;
                have_target_best = true;
                have_gen2_best = true;
                saved = true;
                out_model.save(cfg.out_model_path);
            }
        } else {
            double score = val_wr;
            if (gen >= 2) {
                if (!have_gen2_best || score >= best_score) {
                    best_score = score;
                    best_model = out_model;
                    have_target_best = true;
                    have_gen2_best = true;
                    saved = true;
                    out_model.save(cfg.out_model_path);
                }
            } else if (gen >= 1 && !have_gen2_best && (!have_target_best || score >= best_score)) {
                best_score = score;
                best_model = out_model;
                have_target_best = true;
                saved = true;
                out_model.save(cfg.out_model_path);
            } else if (cfg.gens <= 1) {
                best_score = score;
                best_model = out_model;
                have_target_best = true;
                saved = true;
                out_model.save(cfg.out_model_path);
            }
        }

        auto g_t1 = std::chrono::steady_clock::now();
        double elapsed = std::chrono::duration<double>(g_t1 - g_t0).count();
        double sp_wr = static_cast<double>(sp_wins.load()) / static_cast<double>(std::max(1, gen_games));
        double avg_done = static_cast<double>(sp_done_sum.load()) / static_cast<double>(std::max(1, gen_games));
        double p_kl = last_p_loss - mean_h_pi;

        GenMetrics gm{};
        gm.gen = gen;
        gm.games = gen_games;
        gm.selfplay_win_rate = sp_wr;
        gm.avg_missions_done = avg_done;
        gm.value_loss = last_v_loss;
        gm.policy_loss = last_p_loss;
        gm.policy_entropy = mean_h_pi;
        gm.policy_kl = p_kl;
        gm.lr = lr;
        gm.trunk_lr_scale = trunk_lr_scale;
        gm.pure_z_targets = pure_z;
        gm.val_std_win_rate = val_std;
        gm.val_hard_win_rate = val_hard;
        gm.val_std_brier = vs_std.brier;
        gm.val_hard_brier = vs_hard.brier;
        gm.val_brier = val_brier;
        gm.replay_size = replay.size();
        gm.elapsed_sec = elapsed;
        gm.saved_best = saved;
        history.push_back(gm);

        bool trigger_early_stop = false;
        if (is_finetune && cfg.early_stop && gen >= 1) {
            double brier_improv = prev_brier - val_brier;
            double wr_delta = std::fabs(val_wr - prev_wr);
            if (brier_improv < 0.005 && wr_delta < 0.02) {
                ++plateau_streak;
            } else {
                plateau_streak = 0;
            }
            prev_wr = val_wr;
            prev_brier = val_brier;
            if (plateau_streak >= 2) {
                log_meta.early_stopped = true;
                trigger_early_stop = true;
            }
        }

        save_train_log_json(cfg.out_model_path + ".train.json", cfg, std_rs, hard_rs, history, log_meta);

        std::cout << std::setw(3) << gen << " | "
                  << std::fixed << std::setprecision(1) << std::setw(10) << (sp_wr * 100.0) << "% | "
                  << std::setprecision(2) << std::setw(7) << avg_done << " | "
                  << std::setprecision(1) << std::setw(9) << (val_std * 100.0) << "% | "
                  << std::setw(10) << (val_hard * 100.0) << "% | "
                  << std::setprecision(4) << std::setw(9) << val_brier << " | "
                  << std::setw(6) << last_v_loss << " | "
                  << std::setw(6) << last_p_loss << " | "
                  << std::setw(6) << mean_h_pi << " | "
                  << std::setw(6) << p_kl << " | "
                  << std::setw(6) << replay.size() << " | "
                  << std::setprecision(1) << std::setw(7) << elapsed << " | "
                  << (saved ? "YES" : "no") << std::endl;

        if (trigger_early_stop) {
            std::cout << "=== Adaptive early stop triggered after gen " << gen
                      << " (2 consecutive plateau gens: dBrier < 0.005, |dWR| < 0.02) ===\n";
            break;
        }

        // Immediately clear Gen-0 warm-start replay buffer & AdamW moments so Gen 1+ are 100% pure self-play!
        if (gen == 0) {
            replay.clear();
            opt.init(p_sz);
        }
    }

    if (!have_target_best) {
        best_model = out_model;
        out_model.save(cfg.out_model_path);
    } else {
        out_model = best_model;
    }
    save_train_log_json(cfg.out_model_path + ".train.json", cfg, std_rs, hard_rs, history, log_meta);

    double total_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
    std::cout << "=== Training complete in " << std::fixed << std::setprecision(1) << total_s
              << "s | Best model saved to " << cfg.out_model_path << " ===\n";
    return history;
}

}  // namespace shabbat
