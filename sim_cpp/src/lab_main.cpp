#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "baseline_policies.hpp"
#include "canonical_actions.hpp"
#include "cards.hpp"
#include "engine.hpp"
#include "expectimax.hpp"
#include "ismcts.hpp"
#include "json_min.hpp"
#include "nn.hpp"
#include "observable_state.hpp"
#include "oracle.hpp"
#include "prng.hpp"
#include "ruleset.hpp"
#include "trainer.hpp"

using namespace shabbat;

namespace {

std::map<std::string, std::string> parse_flags(int argc, char** argv, int start_idx) {
    std::map<std::string, std::string> flags;
    for (int i = start_idx; i < argc; ++i) {
        std::string a = argv[i];
        if (a.rfind("--", 0) == 0) {
            std::string key = a.substr(2);
            if (i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) {
                flags[key] = argv[++i];
            } else {
                flags[key] = "1";
            }
        }
    }
    return flags;
}

std::string get_str(const std::map<std::string, std::string>& f, const std::string& k, const std::string& def) {
    auto it = f.find(k);
    return (it != f.end()) ? it->second : def;
}

int get_int(const std::map<std::string, std::string>& f, const std::string& k, int def) {
    auto it = f.find(k);
    return (it != f.end()) ? std::stoi(it->second) : def;
}

double get_double(const std::map<std::string, std::string>& f, const std::string& k, double def) {
    auto it = f.find(k);
    return (it != f.end()) ? std::stod(it->second) : def;
}

double round_to(double v, int dp) {
    double p = std::pow(10.0, dp);
    return std::round(v * p) / p;
}

std::string write_scorecard_json(
    const RuleSet& rs,
    const std::string& policy_name,
    const std::vector<GameTelemetry>& rows,
    double elapsed_sec) {
    const size_t n = rows.size();
    std::vector<const GameTelemetry*> wins, losses;
    int nail_biters = 0, early_wipes = 0, hopeless = 0, blowouts = 0;
    std::map<std::string, int> loss_causes;

    double sum_rounds = 0, sum_turns = 0, sum_mdone = 0, sum_mleft_loss = 0, sum_spare_win = 0, sum_reshuf = 0;
    double sum_abba_solo = 0, sum_abba_guard = 0, sum_nael_lt = 0;
    double sum_mom_free = 0, sum_mom_clut = 0, sum_mek_tc = 0;
    double sum_ic = 0, sum_ss = 0, sum_av = 0;

    for (const auto& r : rows) {
        if (r.won) {
            wins.push_back(&r);
            int spare = static_cast<int>(r.clock_remaining) - 1 + static_cast<int>(r.clock_shields_left);
            sum_spare_win += spare;
            if (r.clock_remaining <= 1 && r.clock_shields_left == 0) ++nail_biters;
            if (spare >= 2) ++blowouts;
        } else {
            losses.push_back(&r);
            sum_mleft_loss += r.missions_left;
            if (r.missions_left <= 2) ++nail_biters;
            if (r.rounds_played <= 3) ++early_wipes;
            if (r.missions_left >= 4) ++hopeless;
            ++loss_causes[loss_category_name(r.loss_category)];
        }
        sum_rounds += r.rounds_played;
        sum_turns += r.total_turns;
        sum_mdone += r.missions_done;
        sum_reshuf += r.reshuffles;
        sum_abba_solo += r.abba_solo_cleanups;
        sum_abba_guard += r.abba_clutter_guards;
        sum_nael_lt += r.nael_learning_towers;
        sum_mom_free += r.mommy_free_errands;
        sum_mom_clut += r.mommy_cluttered_errands;
        sum_mek_tc += r.mekimi_turbo_crawls;
        sum_ic += r.ice_coffee_uses;
        sum_ss += r.snack_summons_uses;
        sum_av += r.aviel_uses;
    }

    // Seed fairness quartiles (matching sim/metrics.py)
    std::vector<const GameTelemetry*> by_layout;
    by_layout.reserve(n);
    for (const auto& r : rows) by_layout.push_back(&r);
    std::sort(by_layout.begin(), by_layout.end(), [](const GameTelemetry* a, const GameTelemetry* b) {
        if (a->layout_score != b->layout_score) return a->layout_score < b->layout_score;
        return a->seed < b->seed;
    });
    size_t qsz = std::max<size_t>(1, n / 4);
    std::vector<double> qwrs;
    for (size_t qi = 0; qi < 4 && n > 0; ++qi) {
        size_t lo = qi * qsz;
        size_t hi = (qi == 3) ? n : std::min(n, (qi + 1) * qsz);
        if (lo >= hi) continue;
        int qw = 0;
        for (size_t j = lo; j < hi; ++j) if (by_layout[j]->won) ++qw;
        qwrs.push_back(static_cast<double>(qw) / static_cast<double>(hi - lo));
    }
    double qspread = 0.0;
    if (!qwrs.empty()) {
        auto [mn, mx] = std::minmax_element(qwrs.begin(), qwrs.end());
        qspread = *mx - *mn;
    }

    double dn = n > 0 ? static_cast<double>(n) : 1.0;
    double nw = wins.empty() ? 1.0 : static_cast<double>(wins.size());
    double nl = losses.empty() ? 1.0 : static_cast<double>(losses.size());

    std::ostringstream oss;
    oss << "{\n"
        << "  \"ruleset\":" << json_escape(rs.name) << ",\n"
        << "  \"difficulty\":" << json_escape(difficulty_name(rs.difficulty)) << ",\n"
        << "  \"policy\":" << json_escape(policy_name) << ",\n"
        << "  \"elapsed_sec\":" << round_to(elapsed_sec, 3) << ",\n"
        << "  \"scorecard\":{\n"
        << "    \"games\":" << n << ",\n"
        << "    \"wins\":" << wins.size() << ",\n"
        << "    \"losses\":" << losses.size() << ",\n"
        << "    \"win_rate\":" << round_to(static_cast<double>(wins.size()) / dn, 4) << ",\n"
        << "    \"nail_biter_rate\":" << round_to(static_cast<double>(nail_biters) / dn, 4) << ",\n"
        << "    \"early_wipe_rate\":" << round_to(static_cast<double>(early_wipes) / dn, 4) << ",\n"
        << "    \"hopeless_loss_rate\":" << round_to(static_cast<double>(hopeless) / dn, 4) << ",\n"
        << "    \"blowout_win_rate\":" << round_to(static_cast<double>(blowouts) / dn, 4) << ",\n"
        << "    \"avg_rounds\":" << round_to(sum_rounds / dn, 2) << ",\n"
        << "    \"avg_turns\":" << round_to(sum_turns / dn, 2) << ",\n"
        << "    \"avg_missions_done\":" << round_to(sum_mdone / dn, 2) << ",\n"
        << "    \"avg_missions_left_on_loss\":" << (losses.empty() ? 0.0 : round_to(sum_mleft_loss / nl, 2)) << ",\n"
        << "    \"avg_spare_rounds_on_win\":" << (wins.empty() ? 0.0 : round_to(sum_spare_win / nw, 2)) << ",\n"
        << "    \"avg_reshuffles\":" << round_to(sum_reshuf / dn, 2) << ",\n"
        << "    \"loss_causes\":{";
    bool first = true;
    for (const auto& [k, v] : loss_causes) {
        if (!first) oss << ",";
        first = false;
        oss << json_escape(k) << ":" << v;
    }
    oss << "},\n"
        << "    \"helper_equity\":{"
        << "\"abba_solo_cleanups_per_game\":" << round_to(sum_abba_solo / dn, 2)
        << ",\"abba_clutter_guards_per_game\":" << round_to(sum_abba_guard / dn, 2)
        << ",\"nael_learning_towers_per_game\":" << round_to(sum_nael_lt / dn, 2)
        << ",\"mommy_free_errands_per_game\":" << round_to(sum_mom_free / dn, 2)
        << ",\"mommy_cluttered_errands_per_game\":" << round_to(sum_mom_clut / dn, 2)
        << ",\"mekimi_turbo_crawls_per_game\":" << round_to(sum_mek_tc / dn, 2)
        << "},\n"
        << "    \"tool_usage\":{"
        << "\"ice_coffee_per_game\":" << round_to(sum_ic / dn, 2)
        << ",\"snack_summons_per_game\":" << round_to(sum_ss / dn, 2)
        << ",\"aviel_per_game\":" << round_to(sum_av / dn, 2)
        << "},\n"
        << "    \"seed_fairness\":{\"quartile_wrs\":[";
    for (size_t i = 0; i < qwrs.size(); ++i) {
        if (i > 0) oss << ",";
        oss << round_to(qwrs[i], 4);
    }
    oss << "],\"quartile_wr_spread\":" << round_to(qspread, 4) << "}\n"
        << "  },\n"
        << "  \"rows\":[\n";
    for (size_t i = 0; i < n; ++i) {
        oss << "    " << rows[i].to_json();
        if (i + 1 < n) oss << ",";
        oss << "\n";
    }
    oss << "  ]\n}\n";
    return oss.str();
}

int cmd_train(int argc, char** argv) {
    auto f = parse_flags(argc, argv, 2);
    TrainConfig cfg;
    cfg.ruleset_name = get_str(f, "ruleset", "crunch_balagan_tax_printed");
    cfg.out_model_path = get_str(f, "out", "model.bin");
    cfg.gens = get_int(f, "gens", 8);
    cfg.games_per_gen = get_int(f, "games", 1200);
    cfg.threads = get_int(f, "threads", 4);
    cfg.joint_hard = get_int(f, "joint-hard", 1) != 0;
    cfg.seed = static_cast<uint64_t>(get_int(f, "seed", 4242));
    cfg.gen0_warmstart_games = get_int(f, "gen0-games", 2400);
    cfg.fast_sims = get_int(f, "fast-sims", 64);
    cfg.full_sims = get_int(f, "full-sims", 280);
    cfg.val_std_games = get_int(f, "val-std", 100);
    cfg.val_hard_games = get_int(f, "val-hard", 100);
    cfg.val_sims = get_int(f, "val-sims", 120);
    cfg.epochs_per_gen = get_int(f, "epochs", 4);
    cfg.max_replay_samples = static_cast<size_t>(get_int(f, "max-replay", 250000));

    MiniAlphaZeroModel model;
    train_mini_alphazero(cfg, model);
    return 0;
}

void apply_cli_ruleset_overrides(const std::map<std::string, std::string>& f, RuleSet& rs) {
    if (f.count("missions")) rs.total_chores = static_cast<uint8_t>(std::clamp(std::stoi(f.at("missions")), 4, 18));
    if (f.count("clocks")) rs.clock_length = static_cast<uint8_t>(std::clamp(std::stoi(f.at("clocks")), 2, 10));
    if (f.count("tax")) rs.end_of_round_blocked_tax_threshold = static_cast<int8_t>(std::stoi(f.at("tax")));
    if (f.count("crunch")) rs.event_draw_on_clock_remaining = static_cast<int8_t>(std::stoi(f.at("crunch")));
}

int cmd_eval(int argc, char** argv) {
    auto f = parse_flags(argc, argv, 2);
    std::string rname = get_str(f, "ruleset", "crunch_balagan_tax_printed");
    Difficulty diff = parse_difficulty(get_str(f, "difficulty", "STANDARD"));
    std::string policy = get_str(f, "policy", "master");
    std::string model_path = get_str(f, "model", "");
    int seed_start = get_int(f, "seed-start", 1);
    int seed_end = get_int(f, "seed-end", 30);
    int sims = get_int(f, "sims", (policy == "master") ? 2000 : 150);
    bool use_expectimax = get_int(f, "expectimax", (policy == "master") ? 1 : 0) != 0;
    float temp = static_cast<float>(get_double(f, "temp", 0.0));
    int threads = get_int(f, "threads", 4);
    std::string out_path = get_str(f, "out", "");

    RuleSet rs = get_ruleset(rname, diff);
    apply_cli_ruleset_overrides(f, rs);
    MiniAlphaZeroModel model;
    bool need_model = (policy == "master" || policy == "calibrated" || policy == "mixed");
    if (need_model) {
        if (model_path.empty() || !model.load(model_path)) {
            throw std::runtime_error("Failed to load model from: " + model_path);
        }
        if (get_int(f, "int8", 0) != 0) {
            model.net.simulate_int8_quantization();
        }
    }

    int n_games = std::max(0, seed_end - seed_start + 1);
    std::vector<GameTelemetry> rows(static_cast<size_t>(n_games));
    int nt = std::max(1, std::min(threads, n_games));

    auto t0 = std::chrono::steady_clock::now();
    std::vector<std::thread> workers;
    for (int tid = 0; tid < nt; ++tid) {
        workers.emplace_back([&, tid]() {
            AtomicISMCTS mcts;
            ISMCTSConfig scfg;
            scfg.simulations = sims;
            scfg.add_dirichlet_noise = false;
            scfg.stratify_root_events = true;
            scfg.use_gen0_bootstrap = false;
            scfg.use_one_turn_win = true;
            scfg.use_expectimax = use_expectimax;
            scfg.temperature = temp;

            for (int i = tid; i < n_games; i += nt) {
                uint32_t seed = static_cast<uint32_t>(seed_start + i);
                FastRng rng(888001ULL + static_cast<uint64_t>(seed) * 10007ULL);
                if (policy == "casual") {
                    rows[static_cast<size_t>(i)] = simulate_game_with_policy(rs, seed, "CasualPolicy", choose_casual_step);
                } else if (policy == "random") {
                    rows[static_cast<size_t>(i)] = simulate_game_with_policy(rs, seed, "RandomLegalPolicy",
                        [&](const ObservableState& obs) { return choose_random_step(obs, rng); });
                } else {
                    bool is_mixed = (policy == "mixed");
                    rows[static_cast<size_t>(i)] = simulate_game_with_ismcts(
                        rs, seed, policy, &model, scfg, is_mixed, mcts, rng);
                }
            }
        });
    }
    for (auto& w : workers) w.join();
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

    std::string json_str = write_scorecard_json(rs, policy, rows, elapsed);
    if (!out_path.empty()) {
        std::ofstream ofs(out_path);
        ofs << json_str;
    }

    int wins = 0, nb = 0, ew = 0;
    double nael = 0, mek = 0, mom = 0, abba_s = 0, abba_g = 0;
    for (const auto& r : rows) {
        if (r.won) {
            ++wins;
            if (r.clock_remaining <= 1 && r.clock_shields_left == 0) ++nb;
        } else {
            if (r.missions_left <= 2) ++nb;
            if (r.rounds_played <= 3) ++ew;
        }
        nael += r.nael_learning_towers;
        mek += r.mekimi_turbo_crawls;
        mom += r.mommy_free_errands;
        abba_s += r.abba_solo_cleanups;
        abba_g += r.abba_clutter_guards;
    }
    double dn = std::max(1.0, static_cast<double>(n_games));
    std::cout << "[EVAL] " << rname << " | " << difficulty_name(diff) << " (" << int(rs.total_chores) << "M/" << int(rs.clock_length) << "C)"
              << " | policy=" << policy
              << " (sims=" << sims << ", ex=" << (use_expectimax ? 1 : 0) << ")"
              << " | " << wins << "/" << n_games << " (" << std::fixed << std::setprecision(1)
              << (100.0 * wins / dn) << "%)"
              << " | NailBiter=" << (100.0 * nb / dn) << "%"
              << " | EarlyWipe=" << (100.0 * ew / dn) << "%"
              << " | Abba(S/G)=" << std::setprecision(2) << (abba_s / dn) << "/" << (abba_g / dn)
              << " Nael=" << (nael / dn) << " Mom=" << (mom / dn) << " Mek=" << (mek / dn)
              << " | " << std::setprecision(1) << elapsed << "s\n";
    return 0;
}

int cmd_oracle(int argc, char** argv) {
    auto f = parse_flags(argc, argv, 2);
    std::string rname = get_str(f, "ruleset", "crunch_balagan_tax_printed");
    Difficulty diff = parse_difficulty(get_str(f, "difficulty", "STANDARD"));
    int seed_start = get_int(f, "seed-start", 1);
    int seed_end = get_int(f, "seed-end", 30);
    uint16_t beam1 = static_cast<uint16_t>(get_int(f, "beam1", 800));
    uint16_t beam2 = static_cast<uint16_t>(get_int(f, "beam2", 4000));
    int threads = get_int(f, "threads", 4);
    std::string out_path = get_str(f, "out", "");

    RuleSet rs = get_ruleset(rname, diff);
    apply_cli_ruleset_overrides(f, rs);
    int n_games = std::max(0, seed_end - seed_start + 1);
    std::vector<OracleResult> results(static_cast<size_t>(n_games));
    int nt = std::max(1, std::min(threads, n_games));

    auto t0 = std::chrono::steady_clock::now();
    std::vector<std::thread> workers;
    for (int tid = 0; tid < nt; ++tid) {
        workers.emplace_back([&, tid]() {
            for (int i = tid; i < n_games; i += nt) {
                uint32_t seed = static_cast<uint32_t>(seed_start + i);
                results[static_cast<size_t>(i)] = solve_clairvoyant_oracle(rs, seed, beam1, beam2);
            }
        });
    }
    for (auto& w : workers) w.join();
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

    int solved = 0;
    int verified = 0;
    for (const auto& r : results) {
        if (r.solved) ++solved;
        if (r.solved && r.verified) ++verified;
        if (r.solved && !r.verified) {
            std::cerr << "CRITICAL: Oracle claimed win on seed " << r.seed << " FAILED independent replay verification!\n";
            return 2;
        }
    }

    std::ostringstream oss;
    oss << "{\n"
        << "  \"ruleset\":" << json_escape(rname) << ",\n"
        << "  \"difficulty\":" << json_escape(difficulty_name(diff)) << ",\n"
        << "  \"beam1\":" << beam1 << ",\n"
        << "  \"beam2\":" << beam2 << ",\n"
        << "  \"games\":" << n_games << ",\n"
        << "  \"proven_winnable\":" << verified << ",\n"
        << "  \"oracle_unsolved\":" << (n_games - verified) << ",\n"
        << "  \"winnable_rate\":" << round_to(static_cast<double>(verified) / std::max(1.0, static_cast<double>(n_games)), 4) << ",\n"
        << "  \"elapsed_sec\":" << round_to(elapsed, 2) << ",\n"
        << "  \"rows\":[\n";
    for (size_t i = 0; i < results.size(); ++i) {
        const auto& r = results[i];
        oss << "    {\"seed\":" << r.seed
            << ",\"status\":" << json_escape(r.status_label())
            << ",\"solved\":" << (r.solved ? "true" : "false")
            << ",\"verified\":" << (r.verified ? "true" : "false")
            << ",\"beam_used\":" << r.beam_used
            << ",\"win_round\":" << static_cast<int>(r.win_round)
            << ",\"win_turn\":" << static_cast<int>(r.win_turn)
            << ",\"clock_remaining\":" << static_cast<int>(r.clock_remaining)
            << ",\"shields_left\":" << static_cast<int>(r.shields_left)
            << ",\"best_missions_done\":" << static_cast<int>(r.best_missions_done)
            << ",\"total_missions\":" << static_cast<int>(r.total_missions)
            << ",\"elapsed_sec\":" << round_to(r.elapsed_sec, 3) << "}";
        if (i + 1 < results.size()) oss << ",";
        oss << "\n";
    }
    oss << "  ]\n}\n";

    if (!out_path.empty()) {
        std::ofstream ofs(out_path);
        ofs << oss.str();
    }
    std::cout << "[ORACLE] " << rname << " | " << difficulty_name(diff)
              << " | Proven Winnable=" << verified << "/" << n_games
              << " (" << std::fixed << std::setprecision(1) << (100.0 * verified / std::max(1, n_games)) << "%)"
              << " | Unsolved=" << (n_games - verified)
              << " | " << elapsed << "s\n";
    return 0;
}

int cmd_iq_test(int argc, char** argv) {
    auto f = parse_flags(argc, argv, 2);
    std::string model_path = get_str(f, "model", "");
    int sims = get_int(f, "sims", 1000);
    MiniAlphaZeroModel model;
    if (model_path.empty() || !model.load(model_path)) {
        throw std::runtime_error("Failed to load model from: " + model_path);
    }

    AtomicISMCTS mcts;
    ISMCTSConfig cfg;
    cfg.simulations = sims;
    cfg.add_dirichlet_noise = false;
    cfg.stratify_root_events = true;
    cfg.use_gen0_bootstrap = false;
    cfg.use_one_turn_win = true;
    cfg.use_expectimax = true;
    cfg.temperature = 0.0f;

    FastRng rng(314159ULL);
    int passed = 0;
    int total = 0;

    auto report = [&](const char* name, bool ok, const std::string& detail) {
        ++total;
        if (ok) ++passed;
        std::cout << (ok ? "  [PASS] " : "  [FAIL] ") << name << " — " << detail << "\n";
    };

    // Standard board layout: 0=K, 1=T, 2=D, 3=U, 4=K, 5=T, 6=D, 7=U, 8=K
    uint8_t rids[9] = {0, 6, 3, 9, 1, 7, 4, 10, 2};
    auto make_base = [&](const RuleSet& rs, BoardContext& ctx, GameState& s) {
        ctx = BoardContext::make(rids, rs);
        s = GameState{};
        s.phase = Phase::TURN;
        s.round_num = 4;
        s.turn_in_round = 1;
        s.total_turns = 13;
        s.active_helper = HELPER_ABBA;
        s.actions_remaining = 2;
        s.clock_row.push_back(0);
        s.clock_row.push_back(1);
        s.clock_row.push_back(2);
        s.clock_row.push_back(3);
        s.clock_row.push_back(4);
        s.clock_row.push_back(SHABBAT_BEGINS_CLOCK_IDX);
        s.clock_flipped_count = 3;
        for (uint8_t c = 0; c < 8; ++c) { s.done_chores.push_back(c); s.done_mask |= 1u << c; }
        s.event_deck.push_back(10 + 0);
        s.event_deck.push_back(10 + 3);
        s.event_deck.push_back(10 + 7);
        s.event_deck.push_back(10 + 11);
        s.event_deck.push_back(TIME_FLIES_EVENT_CARD);
    };

    // IQ 1: Nael Learning Tower Cluttered Team Chore (skip wasted Tidy!)
    {
        BoardContext ctx; GameState s;
        make_base(get_ruleset("crunch_balagan_tax_printed", Difficulty::STANDARD), ctx, s);
        s.active_helper = HELPER_NAEL;
        s.turn_in_round = 2;
        s.helper_pos[HELPER_NAEL] = 1;   // Table (Cluttered)
        s.helper_pos[HELPER_ABBA] = 1;   // With Nael!
        s.helper_pos[HELPER_MOMMY] = 5;
        s.helper_pos[HELPER_MEKIMI] = 2;
        s.rooms_mask = set_room_state(0, 1, ROOM_CLUTTERED);
        s.chore_row.push_back(5);  // Team Chore Table
        s.chore_row.push_back(10); // Errand K->T
        TurnCanonState c0{};
        mcts.clear_tree();
        auto r = mcts.search(to_observable(ctx, s), c0, &model, cfg, rng);
        // Either finish Team Chore right away OR accept winning move without stalling
        report("IQ1 Nael Learning Tower Cluttered Team Chore",
               r.chosen_action == ACT_TEAM_CHORE,
               "chose " + canonical_action_name(r.chosen_action));
    }

    // IQ 2: Mommy Free Errand Relay / Immediate Delivery (wins in 1 action!)
    {
        BoardContext ctx; GameState s;
        make_base(get_ruleset("crunch_balagan_tax_printed", Difficulty::STANDARD), ctx, s);
        s.active_helper = HELPER_MOMMY;
        s.turn_in_round = 3;
        s.helper_pos[HELPER_MOMMY] = 1; // Table (Cluttered!)
        s.rooms_mask = set_room_state(0, 1, ROOM_CLUTTERED);
        s.carried_errands[HELPER_MOMMY].push_back(10); // Errand K->T (final mission!)
        TurnCanonState c0{};
        mcts.clear_tree();
        auto r = mcts.search(to_observable(ctx, s), c0, &model, cfg, rng);
        report("IQ2 Mommy Cluttered Free Delivery Walk-Off",
               r.chosen_action == ACT_DELIVER && r.used_forced_win,
               "chose " + canonical_action_name(r.chosen_action));
    }

    // IQ 3: Friday Crunch + Final Round Cousin Aviel Survival
    {
        BoardContext ctx; GameState s;
        make_base(get_ruleset("crunch_balagan_tax_printed", Difficulty::STANDARD), ctx, s);
        s.clock_flipped_count = 5;  // clock_remaining = 1, 0 shields, Time Flies in deck!
        s.active_helper = HELPER_ABBA;
        s.helper_pos[HELPER_ABBA] = 0;
        s.helper_pos[HELPER_NAEL] = 4;
        s.helper_pos[HELPER_MOMMY] = 0;
        s.helper_pos[HELPER_MEKIMI] = 3;
        s.chore_row.push_back(10);  // Errand K->T
        s.ready_tools.push_back(7);
        s.ready_tool_counts[TOOL_EARLY_PREP] = 1;
        s.ever_revealed_tool_mask = 1u << 7;
        TurnCanonState c0{};
        mcts.clear_tree();
        // Run Turn 1 action sequence (should play Aviel before ending turn!)
        bool played_aviel = false;
        GameState cur = s;
        for (int k = 0; k < 5 && cur.phase == Phase::TURN; ++k) {
            auto r = mcts.search(to_observable(ctx, cur), c0, &model, cfg, rng);
            if (r.chosen_action == ACT_AVIEL) played_aviel = true;
            if (!apply_canonical_action(ctx, cur, c0, r.chosen_action)) break;
        }
        report("IQ3 Friday Crunch Cousin Aviel Survival",
               played_aviel,
               played_aviel ? "played Cousin Aviel to survive Crunch/Time Flies" : "did not play Aviel");
    }

    // IQ 4: Balagan Sunset Tax Emergency Unblock (Mekimi Turn 4 with 3 Blocked rooms & 1 clock safe!)
    {
        BoardContext ctx; GameState s;
        make_base(get_ruleset("crunch_balagan_tax_printed", Difficulty::STANDARD), ctx, s);
        s.clock_flipped_count = 4;  // clock_remaining = 2 (EOR flip leaves 1 -> Tax kills immediately!)
        s.active_helper = HELPER_MEKIMI;
        s.turn_in_round = 4;
        s.helper_pos[HELPER_ABBA] = 2;    // Blocked D
        s.helper_pos[HELPER_NAEL] = 3;    // Blocked U
        s.helper_pos[HELPER_MOMMY] = 0;
        s.helper_pos[HELPER_MEKIMI] = 0;
        s.rooms_mask = set_room_state(set_room_state(set_room_state(0, 2, ROOM_BLOCKED), 3, ROOM_BLOCKED), 5, ROOM_BLOCKED);
        s.chore_row.push_back(10);
        s.chore_row.push_back(12);
        s.chore_deck.push_back(14);
        s.event_deck.clear();
        const uint8_t keep_sd[6] = {0, 1, 3, 4, 7, 11};
        for (uint8_t idx : keep_sd) s.event_deck.push_back(static_cast<uint8_t>(10 + idx));
        for (uint8_t i = 0; i < 17; ++i) {
            bool in_deck = false;
            for (uint8_t idx : keep_sd) {
                if (i == idx) { in_deck = true; break; }
            }
            if (!in_deck) s.event_discard.push_back(static_cast<uint8_t>(10 + i));
        }
        s.boxed_slow_downs.push_back(TIME_FLIES_SLOW_IDX);
        TurnCanonState c0{};
        mcts.clear_tree();
        GameState cur = s;
        std::string seq;
        for (int k = 0; k < 5 && cur.phase == Phase::TURN; ++k) {
            auto r = mcts.search(to_observable(ctx, cur), c0, &model, cfg, rng);
            if (!seq.empty()) seq += " -> ";
            seq += canonical_action_name(r.chosen_action);
            if (!apply_canonical_action(ctx, cur, c0, r.chosen_action)) break;
        }
        uint8_t blk_after = count_blocked_rooms(cur.rooms_mask);
        report("IQ4 Balagan Sunset Tax Emergency Unblock",
               blk_after <= 2,
               "blocked reduced from 3 to " + std::to_string(blk_after) + " (" + seq + ")");
    }

    // IQ 5: Abba Solo Cleanup (Blocked room at slot 0, 1 AP away from Tax=3)
    {
        BoardContext ctx; GameState s;
        make_base(get_ruleset("crunch_balagan_tax_printed", Difficulty::STANDARD), ctx, s);
        s.clock_flipped_count = 4;
        s.active_helper = HELPER_ABBA;
        s.turn_in_round = 1;
        s.helper_pos[HELPER_ABBA] = 0;  // Standing alone in Blocked slot 0!
        s.helper_pos[HELPER_NAEL] = 5;
        s.helper_pos[HELPER_MOMMY] = 6;
        s.helper_pos[HELPER_MEKIMI] = 7;
        s.rooms_mask = set_room_state(set_room_state(set_room_state(0, 0, ROOM_BLOCKED), 2, ROOM_BLOCKED), 3, ROOM_BLOCKED);
        s.chore_row.push_back(10);
        s.chore_row.push_back(11);
        TurnCanonState c0{};
        mcts.clear_tree();
        auto r = mcts.search(to_observable(ctx, s), c0, &model, cfg, rng);
        report("IQ5 Abba Solo Cleanup on 3-Blocked Board",
               r.chosen_action == ACT_TIDY,
               "chose " + canonical_action_name(r.chosen_action));
    }

    // IQ 6: Abba Clutter Guard Stay-Put (1 AP left, standing on Cluttered Kitchen with Kitchen Slow-Down guaranteed!)
    {
        BoardContext ctx; GameState s;
        make_base(get_ruleset("crunch_balagan_tax_printed", Difficulty::STANDARD), ctx, s);
        s.active_helper = HELPER_ABBA;
        s.actions_remaining = 1;
        s.helper_pos[HELPER_ABBA] = 0;  // Cluttered Kitchen (first slot!)
        s.helper_pos[HELPER_NAEL] = 5;
        s.helper_pos[HELPER_MOMMY] = 6;
        s.helper_pos[HELPER_MEKIMI] = 7;
        s.rooms_mask = set_room_state(set_room_state(set_room_state(0, 0, ROOM_CLUTTERED), 2, ROOM_BLOCKED), 3, ROOM_BLOCKED);
        s.chore_row.push_back(10);
        s.chore_row.push_back(11);
        s.event_deck.clear();
        s.event_deck.push_back(10 + 0); // Guaranteed Kitchen Slow-Down
        s.event_deck.push_back(10 + 1);
        s.clock_flipped_count = 4;      // Tax threat if slot 0 flips Blocked!
        TurnCanonState c0{};
        mcts.clear_tree();
        auto r = mcts.search(to_observable(ctx, s), c0, &model, cfg, rng);
        report("IQ6 Abba Tidy-or-Guard Against Guaranteed Kitchen Block",
               r.chosen_action == ACT_TIDY || r.chosen_action == ACT_END_TURN,
               "chose " + canonical_action_name(r.chosen_action));
    }

    // IQ 7: Zone Lockout Unblock (only mission is Team Chore K, Kitchen has 1 Blocked room)
    {
        BoardContext ctx; GameState s;
        make_base(get_ruleset("zone_lockout_1rule", Difficulty::STANDARD), ctx, s);
        s.active_helper = HELPER_ABBA;
        s.helper_pos[HELPER_ABBA] = 0;  // Blocked K
        s.helper_pos[HELPER_NAEL] = 4;  // Clear K
        s.helper_pos[HELPER_MOMMY] = 6;
        s.helper_pos[HELPER_MEKIMI] = 7;
        s.rooms_mask = set_room_state(0, 0, ROOM_BLOCKED);
        s.chore_row.push_back(0);  // Team Chore K
        TurnCanonState c0{};
        mcts.clear_tree();
        auto r = mcts.search(to_observable(ctx, s), c0, &model, cfg, rng);
        report("IQ7 Zone Lockout Unblock Kitchen",
               r.chosen_action == ACT_TIDY,
               "chose " + canonical_action_name(r.chosen_action));
    }

    // IQ 8: Exact 2-Turn Forced Win Relay (Mekimi carries final K->T, Turbo Crawls to slot 1 -> Abba delivers OR Wait: Abba at slot 1!)
    {
        BoardContext ctx; GameState s;
        make_base(get_ruleset("crunch_balagan_tax_printed", Difficulty::STANDARD), ctx, s);
        s.clock_flipped_count = 5;  // Final Round
        s.active_helper = HELPER_MEKIMI;
        s.turn_in_round = 4;
        s.helper_pos[HELPER_MEKIMI] = 0;
        s.helper_pos[HELPER_ABBA] = 1;  // Table
        s.carried_errands[HELPER_MEKIMI].push_back(10); // K->T
        TurnCanonState c0{};
        mcts.clear_tree();
        auto r = mcts.search(to_observable(ctx, s), c0, &model, cfg, rng);
        report("IQ8 Exact 1-Turn Mekimi Turbo Crawl + Deliver Win",
               r.used_forced_win && (r.chosen_action == ACT_MOVE_BASE + 1 || r.chosen_action == ACT_MOVE_BASE + 5),
               "chose " + canonical_action_name(r.chosen_action));
    }

    // IQ 9: 2-Turn Observable Expectimax Forced Win Relay (Abba at K w/ Aviel + Mommy at K, Nael at D, 1 K->T Errand)
    {
        BoardContext ctx; GameState s;
        make_base(get_ruleset("crunch_balagan_tax_printed", Difficulty::STANDARD), ctx, s);
        s.clock_flipped_count = 5;
        s.active_helper = HELPER_ABBA;
        s.turn_in_round = 1;
        s.helper_pos[HELPER_ABBA] = 0;
        s.helper_pos[HELPER_MOMMY] = 0;
        s.helper_pos[HELPER_NAEL] = 2;
        s.helper_pos[HELPER_MEKIMI] = 3;
        s.chore_row.push_back(10);  // K->T
        s.ready_tools.push_back(7);
        s.ready_tool_counts[TOOL_EARLY_PREP] = 1;
        s.ever_revealed_tool_mask = 1u << 7;
        TurnCanonState c0{};
        mcts.clear_tree();
        auto r = mcts.search(to_observable(ctx, s), c0, &model, cfg, rng);
        report("IQ9 Exact Expectimax 100%-Win Relay w/ Aviel",
               r.used_expectimax && std::fabs(r.root_q - 1.0f) < 1e-5f,
               "chose " + canonical_action_name(r.chosen_action) + " Q=" + std::to_string(r.root_q));
    }

    // IQ 10: Hold Ice Coffee when 0 Cluttered (actually check 1 cluttered harmless vs 2 cluttered) & Snack Summons for immediate Team Chore
    {
        BoardContext ctx; GameState s;
        make_base(get_ruleset("crunch_balagan_tax_printed", Difficulty::STANDARD), ctx, s);
        s.active_helper = HELPER_ABBA;
        s.helper_pos[HELPER_ABBA] = 0;  // Clear K
        s.helper_pos[HELPER_NAEL] = 7;  // Far away
        s.helper_pos[HELPER_MOMMY] = 8; // Far away
        s.helper_pos[HELPER_MEKIMI] = 3;
        s.chore_row.push_back(0);  // Team Chore K (final mission!)
        s.ready_tools.push_back(4);
        s.ready_tool_counts[TOOL_SNACK_SUMMONS] = 1;
        s.ever_revealed_tool_mask = 1u << 4;
        TurnCanonState c0{};
        mcts.clear_tree();
        auto r = mcts.search(to_observable(ctx, s), c0, &model, cfg, rng);
        report("IQ10 Snack Summons + Team Chore 1-Turn Walk-Off",
               r.used_forced_win && r.chosen_action >= ACT_SNACK_BASE && r.chosen_action < ACT_SNACK_BASE + 4,
               "chose " + canonical_action_name(r.chosen_action));
    }

    std::cout << "=== IQ Test Summary: " << passed << "/" << total << " passed ===\n";
    return (passed == total) ? 0 : 1;
}

int cmd_export_int8(int argc, char** argv) {
    auto f = parse_flags(argc, argv, 2);
    std::string mp = get_str(f, "model", "");
    std::string out = get_str(f, "out", "");
    MiniAlphaZeroModel model;
    if (mp.empty() || !model.load(mp)) throw std::runtime_error("Failed to load model: " + mp);
    if (out.empty() || !model.export_int8_json(out)) throw std::runtime_error("Failed to export: " + out);
    std::cout << "Exported MAZ2_INT8 (" << GridResNet::PARAM_COUNT << " params) to " << out << "\n";
    return 0;
}

int cmd_ref_vec(int argc, char** argv) {
    auto f = parse_flags(argc, argv, 2);
    std::string mp = get_str(f, "model", "");
    std::string out = get_str(f, "out", "");
    bool quant = get_int(f, "quant", 1) != 0;
    MiniAlphaZeroModel model;
    if (mp.empty() || !model.load(mp)) throw std::runtime_error("Failed to load model: " + mp);
    if (quant) model.net.simulate_int8_quantization();

    RuleSet rs = get_ruleset("crunch3_only_final", Difficulty::STANDARD);
    BoardContext ctx; GameState s;
    create_initial_game_state(rs, 101u, ctx, s);
    ObservableState obs = to_observable(ctx, s);
    TurnCanonState canon{};
    SmallVec<uint8_t, 32> acts; uint64_t lmask = 0;
    get_canonical_actions(obs, canon, acts, &lmask);
    ObsFeatures feat;
    extract_observable_features(obs, canon, lmask, feat);
    float val = model.net.eval_value(feat);
    float logits[NUM_CANONICAL_ACTIONS]{};
    model.net.eval_policy_logits(feat, logits);

    std::ofstream ofs(out);
    ofs << std::setprecision(7);
    ofs << "{\n  \"slot_x\": [";
    for (int sl = 0; sl < 9; ++sl)
        for (int i = 0; i < SLOT_FEAT_DIM; ++i)
            ofs << ((sl == 0 && i == 0) ? "" : ",") << feat.slot_x[sl][i];
    ofs << "],\n  \"glob_x\": [";
    for (int i = 0; i < GLOB_FEAT_DIM; ++i) ofs << (i ? "," : "") << feat.glob_x[i];
    ofs << "],\n  \"room_zones\": [";
    for (int sl = 0; sl < 9; ++sl) ofs << (sl ? "," : "") << int(feat.room_zones[sl]);
    ofs << "],\n  \"active_slot\": " << int(feat.active_slot)
        << ",\n  \"value\": " << val
        << ",\n  \"policy_logits\": [";
    for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) ofs << (a ? "," : "") << logits[a];
    ofs << "]\n}\n";
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 2) {
            std::cerr << "Usage: shabbat_lab <train|eval|oracle|iq-test|export-int8|ref-vec> [flags]\n";
            return 1;
        }
        std::string cmd = argv[1];
        if (cmd == "train") return cmd_train(argc, argv);
        if (cmd == "eval") return cmd_eval(argc, argv);
        if (cmd == "oracle") return cmd_oracle(argc, argv);
        if (cmd == "iq-test") return cmd_iq_test(argc, argv);
        if (cmd == "export-int8") return cmd_export_int8(argc, argv);
        if (cmd == "ref-vec") return cmd_ref_vec(argc, argv);
        std::cerr << "Unknown command: " << cmd << "\n";
        return 1;
    } catch (const std::exception& ex) {
        std::cerr << "ERROR: " << ex.what() << "\n";
        return 1;
    }
}
