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
#include "sha256_min.hpp"
#include "trainer.hpp"

using namespace shabbat;

namespace {

int parse_int_strict(const std::string& s, const std::string& name) {
    size_t pos = 0;
    int val = 0;
    try {
        val = std::stoi(s, &pos);
    } catch (const std::exception&) {
        throw std::runtime_error("Invalid integer for --" + name + ": " + s);
    }
    if (pos != s.size()) {
        throw std::runtime_error("Invalid integer for --" + name + ": " + s);
    }
    return val;
}

std::map<std::string, std::string> parse_flags(int argc, char** argv, int start_idx) {
    std::map<std::string, std::string> flags;
    for (int i = start_idx; i < argc; ++i) {
        std::string a = argv[i];
        if (a.rfind("--", 0) != 0) {
            throw std::runtime_error("Unexpected positional argument: " + a);
        }
        std::string key = a.substr(2);
        if (key.empty()) {
            throw std::runtime_error("Empty flag name");
        }
        if (i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) {
            flags[key] = argv[++i];
        } else {
            flags[key] = "1";
        }
    }
    return flags;
}

void validate_allowed_flags(
    const std::map<std::string, std::string>& f,
    const std::vector<std::string>& allowed,
    const std::string& cmd) {
    for (const auto& [k, _] : f) {
        if (std::find(allowed.begin(), allowed.end(), k) == allowed.end()) {
            throw std::runtime_error("Unknown flag for " + cmd + ": --" + k);
        }
    }
}

std::string get_str(const std::map<std::string, std::string>& f, const std::string& k, const std::string& def) {
    auto it = f.find(k);
    return (it != f.end()) ? it->second : def;
}

int get_int(const std::map<std::string, std::string>& f, const std::string& k, int def) {
    auto it = f.find(k);
    return (it != f.end()) ? parse_int_strict(it->second, k) : def;
}

double get_double(const std::map<std::string, std::string>& f, const std::string& k, double def) {
    auto it = f.find(k);
    return (it != f.end()) ? std::stod(it->second) : def;
}

double round_to(double v, int dp) {
    double p = std::pow(10.0, dp);
    return std::round(v * p) / p;
}

struct EvalProvenance {
    int sims = 0;
    bool expectimax = false;
    bool spare_tiebreak = false;
    bool trace_metrics = false;
    bool use_int8 = false;
    std::string model_path;
    std::string model_sha256;
};

std::string write_scorecard_json(
    const RuleSet& rs,
    const std::string& policy_name,
    const std::vector<GameTelemetry>& rows,
    double elapsed_sec,
    int seed_start,
    int seed_end,
    bool summary_only,
    const EvalProvenance& prov) {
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
        << "  \"ruleset_config\":" << rs.to_json() << ",\n"
        << "  \"difficulty\":" << json_escape(difficulty_name(rs.difficulty)) << ",\n"
        << "  \"policy\":" << json_escape(policy_name) << ",\n"
        << "  \"sims\":" << prov.sims << ",\n"
        << "  \"expectimax\":" << (prov.expectimax ? "true" : "false") << ",\n"
        << "  \"spare_tiebreak\":" << (prov.spare_tiebreak ? "true" : "false") << ",\n"
        << "  \"trace_metrics\":" << (prov.trace_metrics ? "true" : "false") << ",\n"
        << "  \"int8\":" << (prov.use_int8 ? "true" : "false") << ",\n"
        << "  \"model_path\":" << (prov.model_path.empty() ? "null" : json_escape(prov.model_path)) << ",\n"
        << "  \"model_sha256\":" << (prov.model_sha256.empty() ? "null" : json_escape(prov.model_sha256)) << ",\n"
        << "  \"seed_start\":" << seed_start << ",\n"
        << "  \"seed_end\":" << seed_end << ",\n"
        << "  \"seed_wins\":[";
    for (size_t i = 0; i < n; ++i) {
        if (i > 0) oss << ",";
        oss << (rows[i].won ? 1 : 0);
    }
    oss << "],\n"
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
        << "  }";
    if (!summary_only) {
        oss << ",\n  \"rows\":[\n";
        for (size_t i = 0; i < n; ++i) {
            oss << "    " << rows[i].to_json();
            if (i + 1 < n) oss << ",";
            oss << "\n";
        }
        oss << "  ]\n";
    } else {
        oss << "\n";
    }
    oss << "}\n";
    return oss.str();
}

int cmd_train(int argc, char** argv) {
    auto f = parse_flags(argc, argv, 2);
    validate_allowed_flags(f, {
        "ruleset", "ruleset-json", "init-model", "skip-gen0", "lr-scale",
        "l2sp", "early-stop", "out", "gens", "games", "threads", "joint-hard",
        "seed", "gen0-games", "fast-sims", "full-sims", "val-std", "val-hard",
        "val-sims", "epochs", "max-replay"
    }, "train");
    TrainConfig cfg;
    cfg.ruleset_name = get_str(f, "ruleset", "crunch_balagan_tax_printed");
    cfg.ruleset_json_path = get_str(f, "ruleset-json", "");
    cfg.init_model_path = get_str(f, "init-model", "");
    cfg.skip_gen0 = get_int(f, "skip-gen0", 0) != 0;
    double lr_scale_d = get_double(f, "lr-scale", 1.0);
    if (!std::isfinite(lr_scale_d) || lr_scale_d < 0.0) {
        throw std::runtime_error("Invalid --lr-scale (must be finite and >= 0): " + std::to_string(lr_scale_d));
    }
    cfg.lr_scale = static_cast<float>(lr_scale_d);
    double l2sp_d = get_double(f, "l2sp", 0.0);
    if (!std::isfinite(l2sp_d) || l2sp_d < 0.0) {
        throw std::runtime_error("Invalid --l2sp (must be finite and >= 0): " + std::to_string(l2sp_d));
    }
    cfg.l2sp = static_cast<float>(l2sp_d);
    cfg.early_stop = get_int(f, "early-stop", 0) != 0;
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

    if (!cfg.ruleset_json_path.empty()) {
        RuleSet check_rs = load_ruleset_json_file(cfg.ruleset_json_path);
        check_rs.validate();
    }
    if (cfg.skip_gen0 && cfg.init_model_path.empty()) {
        throw std::runtime_error("--skip-gen0 requires --init-model");
    }
    if (cfg.l2sp > 0.0f && cfg.init_model_path.empty()) {
        throw std::runtime_error("--l2sp > 0 requires --init-model");
    }

    MiniAlphaZeroModel model;
    train_mini_alphazero(cfg, model);
    return 0;
}

void apply_cli_ruleset_overrides(const std::map<std::string, std::string>& f, RuleSet& rs) {
    if (f.count("missions")) {
        int m = parse_int_strict(f.at("missions"), "missions");
        if (m < 4 || m > 18) throw std::runtime_error("Out of range --missions: " + std::to_string(m));
        rs.total_chores = static_cast<uint8_t>(m);
    }
    if (f.count("clocks")) {
        int c = parse_int_strict(f.at("clocks"), "clocks");
        if (c < 2 || c > 10) throw std::runtime_error("Out of range --clocks: " + std::to_string(c));
        rs.clock_length = static_cast<uint8_t>(c);
    }
    if (f.count("tax")) {
        int t = parse_int_strict(f.at("tax"), "tax");
        if (t < -1 || t > 127) throw std::runtime_error("Out of range --tax: " + std::to_string(t));
        rs.end_of_round_blocked_tax_threshold = static_cast<int8_t>(t);
    }
    if (f.count("crunch")) {
        int cr = parse_int_strict(f.at("crunch"), "crunch");
        if (cr < -1 || cr > 127) throw std::runtime_error("Out of range --crunch: " + std::to_string(cr));
        rs.event_draw_on_clock_remaining = static_cast<int8_t>(cr);
    }
}

int cmd_eval(int argc, char** argv) {
    auto f = parse_flags(argc, argv, 2);
    validate_allowed_flags(f, {
        "ruleset", "ruleset-json", "difficulty", "policy", "model", "seed-start",
        "seed-end", "sims", "expectimax", "temp", "threads", "summary-only",
        "trace-metrics", "spare-tiebreak", "out", "int8", "missions", "clocks",
        "tax", "crunch"
    }, "eval");
    std::string rname = get_str(f, "ruleset", "crunch_balagan_tax_printed");
    std::string rs_json = get_str(f, "ruleset-json", "");
    Difficulty diff = parse_difficulty(get_str(f, "difficulty", "STANDARD"));
    std::string policy = get_str(f, "policy", "master");
    std::string model_path = get_str(f, "model", "");
    int seed_start = get_int(f, "seed-start", 1);
    int seed_end = get_int(f, "seed-end", 30);
    int sims = get_int(f, "sims", (policy == "master") ? 2000 : 150);
    bool use_expectimax = get_int(f, "expectimax", (policy == "master") ? 1 : 0) != 0;
    float temp = static_cast<float>(get_double(f, "temp", 0.0));
    int threads = get_int(f, "threads", 4);
    bool summary_only = get_int(f, "summary-only", 0) != 0;
    bool trace_metrics = get_int(f, "trace-metrics", 0) != 0;
    bool spare_tiebreak = get_int(f, "spare-tiebreak", 0) != 0;
    std::string out_path = get_str(f, "out", "");

    RuleSet rs = rs_json.empty() ? get_ruleset(rname, diff) : load_ruleset_json_file(rs_json);
    apply_cli_ruleset_overrides(f, rs);
    rs.validate();
    rname = rs.name;
    diff = rs.difficulty;
    MiniAlphaZeroModel model;
    bool need_model = (policy == "master" || policy == "calibrated" || policy == "mixed");
    bool use_int8 = get_int(f, "int8", 0) != 0;
    std::string model_sha;
    if (need_model) {
        if (model_path.empty() || !model.load(model_path)) {
            throw std::runtime_error("Failed to load model from: " + model_path);
        }
        model_sha = sha256_file_hex(model_path);
        if (use_int8) {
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
            scfg.spare_clock_tiebreak = spare_tiebreak;
            scfg.collect_step_trace = trace_metrics;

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
                        rs, seed, policy, &model, scfg, is_mixed, mcts, rng, 400, trace_metrics);
                }
            }
        });
    }
    for (auto& w : workers) w.join();
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

    EvalProvenance prov{};
    prov.sims = need_model ? sims : 0;
    prov.expectimax = need_model && use_expectimax;
    prov.spare_tiebreak = need_model && spare_tiebreak;
    prov.trace_metrics = trace_metrics;
    prov.use_int8 = need_model && use_int8;
    prov.model_path = need_model ? model_path : "";
    prov.model_sha256 = need_model ? model_sha : "";

    std::string json_str = write_scorecard_json(rs, policy, rows, elapsed, seed_start, seed_end, summary_only, prov);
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
    validate_allowed_flags(f, {
        "ruleset", "ruleset-json", "difficulty", "seed-start", "seed-end",
        "beam1", "beam2", "threads", "out", "missions", "clocks", "tax", "crunch"
    }, "oracle");
    std::string rname = get_str(f, "ruleset", "crunch_balagan_tax_printed");
    std::string rs_json = get_str(f, "ruleset-json", "");
    Difficulty diff = parse_difficulty(get_str(f, "difficulty", "STANDARD"));
    int seed_start = get_int(f, "seed-start", 1);
    int seed_end = get_int(f, "seed-end", 30);
    uint16_t beam1 = static_cast<uint16_t>(get_int(f, "beam1", 800));
    uint16_t beam2 = static_cast<uint16_t>(get_int(f, "beam2", 4000));
    int threads = get_int(f, "threads", 4);
    std::string out_path = get_str(f, "out", "");

    RuleSet rs = rs_json.empty() ? get_ruleset(rname, diff) : load_ruleset_json_file(rs_json);
    apply_cli_ruleset_overrides(f, rs);
    rs.validate();
    rname = rs.name;
    diff = rs.difficulty;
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
        << "  \"ruleset_config\":" << rs.to_json() << ",\n"
        << "  \"difficulty\":" << json_escape(difficulty_name(diff)) << ",\n"
        << "  \"seed_start\":" << seed_start << ",\n"
        << "  \"seed_end\":" << seed_end << ",\n"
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
    validate_allowed_flags(f, {"model", "sims"}, "iq-test");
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
    validate_allowed_flags(f, {"model", "out"}, "export-int8");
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
    validate_allowed_flags(f, {"model", "out", "quant", "multi"}, "ref-vec");
    std::string mp = get_str(f, "model", "");
    std::string out = get_str(f, "out", "");
    bool quant = get_int(f, "quant", 1) != 0;
    bool multi = get_int(f, "multi", 0) != 0;
    MiniAlphaZeroModel model;
    if (mp.empty() || !model.load(mp)) throw std::runtime_error("Failed to load model: " + mp);
    if (quant) model.net.simulate_int8_quantization();

    auto write_state = [&](std::ostream& os, const std::string& tag, const BoardContext& ctx, const GameState& s, const TurnCanonState& canon, const std::string& indent) {
        ObservableState obs = to_observable(ctx, s);
        SmallVec<uint8_t, 32> acts; uint64_t lmask = 0;
        get_canonical_actions(obs, canon, acts, &lmask);
        ObsFeatures feat;
        extract_observable_features(obs, canon, lmask, feat);
        float val = model.net.eval_value(feat);
        float logits[NUM_CANONICAL_ACTIONS]{};
        model.net.eval_policy_logits(feat, logits);
        os << indent << "\"tag\": " << json_escape(tag) << ",\n";
        os << indent << "\"slot_x\": [";
        for (int sl = 0; sl < 9; ++sl)
            for (int i = 0; i < SLOT_FEAT_DIM; ++i)
                os << ((sl == 0 && i == 0) ? "" : ",") << feat.slot_x[sl][i];
        os << "],\n" << indent << "\"glob_x\": [";
        for (int i = 0; i < GLOB_FEAT_DIM; ++i) os << (i ? "," : "") << feat.glob_x[i];
        os << "],\n" << indent << "\"room_zones\": [";
        for (int sl = 0; sl < 9; ++sl) os << (sl ? "," : "") << int(feat.room_zones[sl]);
        os << "],\n" << indent << "\"active_slot\": " << int(feat.active_slot)
           << ",\n" << indent << "\"value\": " << val
           << ",\n" << indent << "\"policy_logits\": [";
        for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) os << (a ? "," : "") << logits[a];
        if constexpr (MAZ2_SPARE_ACTS > 0) {
            float spare_logits[MAZ2_SPARE_ACTS > 0 ? MAZ2_SPARE_ACTS : 1]{};
            model.net.eval_spare_policy_logits(feat, spare_logits);
            os << "],\n" << indent << "\"spare_policy_logits\": [";
            for (int k = 0; k < MAZ2_SPARE_ACTS; ++k) os << (k ? "," : "") << spare_logits[k];
        }
        os << "]\n";
    };

    std::ofstream ofs(out);
    ofs << std::setprecision(7);
    if (!multi) {
        RuleSet rs = get_ruleset("crunch3_only_final", Difficulty::STANDARD);
        BoardContext ctx; GameState s;
        create_initial_game_state(rs, 101u, ctx, s);
        TurnCanonState canon{};
        ofs << "{\n";
        write_state(ofs, "std_s101_open", ctx, s, canon, "  ");
        ofs << "}\n";
        return 0;
    }

    auto advance_casual = [&](const RuleSet& rs, uint32_t seed, int max_steps, auto stop_pred,
                              BoardContext& ctx, GameState& s, TurnCanonState& canon) {
        create_initial_game_state(rs, seed, ctx, s);
        canon.reset_for_new_turn();
        for (int k = 0; k < max_steps && s.phase != Phase::WON && s.phase != Phase::LOST; ++k) {
            if ((s.phase == Phase::TURN || s.phase == Phase::SUBSTEP) && stop_pred(ctx, s, k)) break;
            if (s.phase == Phase::TURN) {
                ObservableState obs = to_observable(ctx, s);
                PlanStep ps = choose_casual_step(obs);
                uint8_t act = ACT_END_TURN;
                if (map_casual_step_to_canonical(ctx, obs, canon, ps, act)) {
                    if (!apply_canonical_action(ctx, s, canon, act)) apply_end_turn_actions(ctx, s);
                } else {
                    GameTelemetry dummy{};
                    if (!apply_plan_step_with_telemetry(ctx, s, ps, dummy)) apply_end_turn_actions(ctx, s);
                    canon.reset_for_new_turn();
                }
            } else if (s.phase == Phase::SUBSTEP) {
                if (!apply_canonical_action(ctx, s, canon, ACT_IC_CONFIRM)) cancel_substep(s);
            } else if (s.phase == Phase::EVENT_READY) {
                resolve_event_flip(ctx, s, nullptr);
            } else if (s.phase == Phase::EVENT_RESOLVED) {
                advance_after_event(ctx, s, nullptr);
                canon.reset_for_new_turn();
            }
        }
    };

    RuleSet rs_std = get_ruleset("crunch3_only_final", Difficulty::STANDARD);
    RuleSet rs_hard = get_ruleset("crunch3_only_final", Difficulty::HARD);
    struct StateCap { std::string tag; BoardContext ctx; GameState s; TurnCanonState canon; };
    std::vector<StateCap> caps;
    {
        StateCap c; c.tag = "std_s101_open";
        create_initial_game_state(rs_std, 101u, c.ctx, c.s);
        caps.push_back(c);
    }
    {
        StateCap c; c.tag = "hard_s102_open";
        create_initial_game_state(rs_hard, 102u, c.ctx, c.s);
        caps.push_back(c);
    }
    {
        StateCap c; c.tag = "std_s103_mid_step8";
        advance_casual(rs_std, 103u, 80, [](const BoardContext&, const GameState&, int k) { return k >= 8; },
                       c.ctx, c.s, c.canon);
        caps.push_back(c);
    }
    {
        StateCap c; c.tag = "std_s104_carrying_errand";
        advance_casual(rs_std, 104u, 150, [](const BoardContext&, const GameState& st, int) {
            return st.phase == Phase::TURN && (
                !st.carried_errands[0].empty() || !st.carried_errands[1].empty() ||
                !st.carried_errands[2].empty() || !st.carried_errands[3].empty());
        }, c.ctx, c.s, c.canon);
        caps.push_back(c);
    }
    {
        StateCap c; c.tag = "hard_s105_blocked_room";
        advance_casual(rs_hard, 105u, 200, [](const BoardContext&, const GameState& st, int) {
            return st.phase == Phase::TURN && count_blocked_rooms(st.rooms_mask) >= 1;
        }, c.ctx, c.s, c.canon);
        caps.push_back(c);
    }
    {
        StateCap c; c.tag = "std_s106_friday_crunch";
        advance_casual(rs_std, 106u, 250, [](const BoardContext&, const GameState& st, int) {
            return st.phase == Phase::TURN && st.clock_remaining() <= 3;
        }, c.ctx, c.s, c.canon);
        caps.push_back(c);
    }
    {
        StateCap c; c.tag = "std_s107_ic_substep";
        create_initial_game_state(rs_std, 107u, c.ctx, c.s);
        // Deterministic Ice Coffee substep setup with room 0 already picked and room 4/8 cluttered
        c.s.rooms_mask = set_room_state(set_room_state(c.s.rooms_mask, 0, ROOM_CLUTTERED), 4, ROOM_CLUTTERED);
        c.s.rooms_mask = set_room_state(c.s.rooms_mask, 8, ROOM_CLUTTERED);
        if (c.s.ready_tool_counts[TOOL_ICE_COFFEE] == 0) {
            c.s.ready_tools.push_back(0);
            c.s.ready_tool_counts[TOOL_ICE_COFFEE] = 1;
            c.s.ever_revealed_tool_mask |= 1u;
        }
        c.s.phase = Phase::SUBSTEP;
        c.s.substep_kind = SubstepKind::ICE_COFFEE_PICK;
        c.s.substep_tool_idx = 0;
        c.s.substep_selected_slots.clear();
        c.s.substep_selected_slots.push_back(0);
        caps.push_back(c);
    }
    {
        StateCap c; c.tag = "std_s108_late_r4";
        advance_casual(rs_std, 108u, 300, [](const BoardContext&, const GameState& st, int) {
            return st.phase == Phase::TURN && st.round_num >= 4;
        }, c.ctx, c.s, c.canon);
        caps.push_back(c);
    }

    ofs << "{\n  \"states\": [\n";
    for (size_t i = 0; i < caps.size(); ++i) {
        ofs << "    {\n";
        write_state(ofs, caps[i].tag, caps[i].ctx, caps[i].s, caps[i].canon, "      ");
        ofs << "    }" << (i + 1 < caps.size() ? "," : "") << "\n";
    }
    ofs << "  ]\n}\n";
    return 0;
}

int cmd_dump_ruleset(int argc, char** argv) {
    auto f = parse_flags(argc, argv, 2);
    validate_allowed_flags(f, {"ruleset-json", "ruleset", "difficulty"}, "dump-ruleset");
    std::string rs_json = get_str(f, "ruleset-json", "");
    RuleSet rs = rs_json.empty()
        ? get_ruleset(get_str(f, "ruleset", "v3_official"), parse_difficulty(get_str(f, "difficulty", "STANDARD")))
        : load_ruleset_json_file(rs_json);
    rs.validate();
    std::cout << rs.to_json() << "\n";
    return 0;
}

struct CoopTextSession {
    RuleSet rs;
    BoardContext ctx;
    GameState s;
    TurnCanonState canon{};
    std::string last_log;
};

static bool save_coop_session(const std::string& path, const CoopTextSession& ts) {
    std::ofstream os(path, std::ios::binary);
    if (!os) return false;
    uint32_t magic = 0x54503031u;
    std::string rjs = ts.rs.to_json();
    uint32_t rlen = static_cast<uint32_t>(rjs.size());
    uint32_t llen = static_cast<uint32_t>(ts.last_log.size());
    os.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
    os.write(reinterpret_cast<const char*>(&rlen), sizeof(rlen));
    os.write(rjs.data(), static_cast<std::streamsize>(rlen));
    os.write(reinterpret_cast<const char*>(ts.ctx.room_ids), sizeof(ts.ctx.room_ids));
    os.write(reinterpret_cast<const char*>(&ts.s), sizeof(ts.s));
    os.write(reinterpret_cast<const char*>(&ts.canon), sizeof(ts.canon));
    os.write(reinterpret_cast<const char*>(&llen), sizeof(llen));
    if (llen > 0) os.write(ts.last_log.data(), static_cast<std::streamsize>(llen));
    return os.good();
}

static bool load_coop_session(const std::string& path, CoopTextSession& ts) {
    std::ifstream is(path, std::ios::binary);
    if (!is) return false;
    uint32_t magic = 0, rlen = 0, llen = 0;
    is.read(reinterpret_cast<char*>(&magic), sizeof(magic));
    if (!is || magic != 0x54503031u) return false;
    is.read(reinterpret_cast<char*>(&rlen), sizeof(rlen));
    if (!is || rlen > 65536u) return false;
    std::string rjs(rlen, '\0');
    is.read(rjs.data(), static_cast<std::streamsize>(rlen));
    uint8_t rids[9]{};
    is.read(reinterpret_cast<char*>(rids), sizeof(rids));
    is.read(reinterpret_cast<char*>(&ts.s), sizeof(ts.s));
    is.read(reinterpret_cast<char*>(&ts.canon), sizeof(ts.canon));
    is.read(reinterpret_cast<char*>(&llen), sizeof(llen));
    if (!is || llen > 65536u) return false;
    ts.last_log.assign(llen, '\0');
    if (llen > 0) is.read(ts.last_log.data(), static_cast<std::streamsize>(llen));
    if (!is.good()) return false;
    ts.rs = RuleSet::from_json(parse_json(rjs));
    ts.ctx = BoardContext::make(rids, ts.rs);
    return true;
}

static const char* zone_char(uint8_t z) noexcept {
    static const char* Z[4] = {"K", "D", "T", "U"};
    return z < 4 ? Z[z] : "?";
}

static const char* state_short(uint8_t st) noexcept {
    return st == ROOM_BLOCKED ? "BLK" : (st == ROOM_CLUTTERED ? "CLU" : "CLR");
}

static int clean_house_limit_tp(CleanHouseWin ch) noexcept {
    if (ch == CleanHouseWin::NO_BLOCKED) return 0;
    if (ch == CleanHouseWin::MAX_1_BLOCKED) return 1;
    if (ch == CleanHouseWin::MAX_2_BLOCKED) return 2;
    return -1;
}

static std::string coop_tp_action_label(const BoardContext& ctx, const GameState& s, uint8_t act) {
    (void)ctx;
    if (act == ACT_TIDY && get_room_state(s.rooms_mask, s.helper_pos[s.active_helper]) == ROOM_BLOCKED) {
        return "UNBLOCK";
    }
    return canonical_action_name(act);
}

static std::string event_card_short_label(uint8_t ec) {
    if (ec < 10) {
        uint8_t tk = TOOL_KIND_BY_IDX[ec];
        if (tk == TOOL_ICE_COFFEE) return "TOOL:IC";
        if (tk == TOOL_SNACK_SUMMONS) return "TOOL:SN";
        return "TOOL:AV";
    }
    uint8_t sidx = static_cast<uint8_t>(ec - 10);
    uint8_t sk = SLOW_KIND_BY_IDX[sidx];
    if (sk == SLOW_SINGLE_ZONE) {
        return std::string("SLOW(") + zone_char(SLOW_ZONE1_BY_IDX[sidx]) + ")";
    }
    if (sk == SLOW_DOUBLE_TROUBLE) {
        return std::string("DOUBLE(") + zone_char(SLOW_ZONE1_BY_IDX[sidx]) + "+" +
               zone_char(static_cast<uint8_t>(SLOW_ZONE2_BY_IDX[sidx])) + ")";
    }
    return "TIME_FLIES";
}

static std::string format_event_trace_tp(const EventTrace& tr) {
    if (!tr.valid || tr.drawn_cards.empty()) return "";
    std::string out = "ev=" + std::to_string(tr.drawn_cards.sz) + ":[";
    if (tr.reshuffled_discard) out += "RESHUFFLE,";
    for (uint8_t i = 0; i < tr.drawn_cards.sz; ++i) {
        if (i > 0) out += ",";
        out += event_card_short_label(tr.drawn_cards[i]);
    }
    if (!tr.note_kinds.empty()) {
        out += " -> ";
        bool first = true;
        uint8_t hi = 0;
        for (uint8_t i = 0; i < tr.note_kinds.sz; ++i) {
            NoteKind nk = tr.note_kinds[i];
            if (!first) out += ",";
            first = false;
            if (nk == NoteKind::CLUTTERED || nk == NoteKind::BARRIER || nk == NoteKind::BLOCKED) {
                if (hi < tr.highlighted_slots.sz) {
                    out += "s" + std::to_string(tr.highlighted_slots[hi++]) + ":";
                }
                if (nk == NoteKind::CLUTTERED) out += "CLU";
                else if (nk == NoteKind::BARRIER) out += "GUARD(Abba)";
                else out += "BLK";
            } else if (nk == NoteKind::ALL_BLOCKED) {
                out += "ALL_BLK";
            } else if (nk == NoteKind::TOOL_READY) {
                out += "+TOOL";
            } else if (nk == NoteKind::CLOCK_SHIELDED) {
                out += "AV_SHIELD";
            } else if (nk == NoteKind::CLOCK_FLIP) {
                out += "CLK-1";
            } else if (nk == NoteKind::DECK_EMPTY) {
                out += "EMPTY";
            }
        }
    }
    out += "]";
    return out;
}

static uint8_t get_coop_text_play_actions(
    const BoardContext& ctx,
    const GameState& s,
    SmallVec<uint8_t, 64>& out) noexcept {
    out.clear();
    uint64_t mask = 0;
    auto push = [&](uint8_t act) noexcept {
        uint64_t bit = 1ULL << act;
        if ((mask & bit) == 0) {
            mask |= bit;
            out.push_back(act);
        }
    };

    if (s.phase == Phase::SUBSTEP) {
        if (s.substep_kind == SubstepKind::ICE_COFFEE_PICK && s.substep_selected_slots.sz == 1) {
            uint8_t s1 = s.substep_selected_slots[0];
            push(ACT_IC_CONFIRM);
            for (uint8_t s2 = 0; s2 < 9; ++s2) {
                if (s2 != s1 && get_room_state(s.rooms_mask, s2) == ROOM_CLUTTERED) {
                    push(static_cast<uint8_t>(ACT_IC_PICK_BASE + s2));
                }
            }
        } else if (s.substep_kind == SubstepKind::OVERTIME_DECISION) {
            push(ACT_IC_CONFIRM);
            push(ACT_END_TURN);
        } else if (s.substep_kind == SubstepKind::BATON_PICK) {
            for (uint8_t h = 0; h < 4; ++h) {
                if ((s.acted_helpers_mask & (1u << h)) == 0) {
                    push(static_cast<uint8_t>(ACT_SNACK_BASE + h));
                }
            }
        } else if (s.substep_kind == SubstepKind::RUSH_DECISION) {
            if (s.rush_pushes < 8) push(ACT_IC_CONFIRM);
            push(ACT_END_TURN);
        }
        return out.sz;
    }

    if (s.phase != Phase::TURN) return 0;

    const RuleSet& rs = ctx.ruleset;
    uint8_t active = s.active_helper;
    uint8_t slot = s.helper_pos[active];
    uint8_t rst = get_room_state(s.rooms_mask, slot);
    uint8_t rz = ctx.room_zones[slot];
    bool has_ap = (s.actions_remaining > 0);
    bool mommy_free = (active == HELPER_MOMMY) && !s.mommy_free_errand_used;
    int8_t clim = rs.errand_carry_limit;
    bool unlimited_carry = (clim < 0);
    bool z_locked = rs.zone_blocked_lockout && ((s.rooms_mask & ctx.zone_blocked_masks[rz]) != 0u);
    bool has_mate = false;
    for (uint8_t h = 0; h < 4; ++h) {
        if (h != active && s.helper_pos[h] == slot) { has_mate = true; break; }
    }
    bool can_errand = (rst == ROOM_CLEAR) || (rst == ROOM_CLUTTERED && active == HELPER_MOMMY);
    bool can_team = (rst == ROOM_CLEAR) || has_nael_cluttered_boost(s.rooms_mask, s.helper_pos, slot);

    // 1. Moves (human rules: no prev_pure_move_slot or aviel_locked suppression)
    if (has_ap && !(rs.blocked_stops_movement && rst == ROOM_BLOCKED)) {
        if (active == HELPER_MEKIMI) {
            for (uint8_t dst = 0; dst < 9; ++dst) {
                if (dst != slot) push(static_cast<uint8_t>(ACT_MOVE_BASE + dst));
            }
        } else {
            const auto& nbrs = ORTHO_NEIGHBORS[slot];
            for (uint8_t i = 0; i < nbrs.count; ++i) {
                push(static_cast<uint8_t>(ACT_MOVE_BASE + nbrs.slots[i]));
            }
        }
    }

    // 2. Tidy / Unblock Room
    bool tidy_free = rs.buddy_tidy_free && has_mate;
    if (has_ap || tidy_free) {
        if (rst == ROOM_CLUTTERED || (rst == ROOM_BLOCKED && (has_mate || active == HELPER_ABBA))) {
            push(ACT_TIDY);
        }
    }

    // 3. Team Chore
    if (has_ap && has_mate && can_team && !z_locked) {
        for (uint8_t cid : s.chore_row) {
            if (!CHORE_IS_ERRAND[cid] && CHORE_START_ZONE[cid] == rz) {
                push(ACT_TEAM_CHORE);
                break;
            }
        }
    }

    // 4. Pick Up Errand
    const auto& ac = s.carried_errands[active];
    if ((has_ap || mommy_free) && can_errand && !z_locked) {
        if (unlimited_carry || ac.sz < static_cast<uint8_t>(clim)) {
            uint8_t seen_ez = 0;
            for (uint8_t cid : s.chore_row) {
                if (CHORE_IS_ERRAND[cid] && CHORE_START_ZONE[cid] == rz) {
                    uint8_t ez = static_cast<uint8_t>(CHORE_END_ZONE[cid]);
                    if ((seen_ez & (1u << ez)) == 0) {
                        seen_ez |= static_cast<uint8_t>(1u << ez);
                        push(static_cast<uint8_t>(ACT_PICKUP_BASE + ez));
                    }
                }
            }
        }
    }

    // 5. Deliver Errand
    if ((has_ap || mommy_free) && can_errand && !z_locked) {
        for (uint8_t cid : ac) {
            if (CHORE_END_ZONE[cid] == static_cast<int8_t>(rz)) {
                push(ACT_DELIVER);
                break;
            }
        }
    }

    // 6. Household Tools (never hidden by GIVE/TAKE or AVIEL)
    if (has_ap) {
        if (s.ready_tool_counts[TOOL_ICE_COFFEE] > 0 && has_any_cluttered(s.rooms_mask)) {
            for (uint8_t sl = 0; sl < 9; ++sl) {
                if (get_room_state(s.rooms_mask, sl) == ROOM_CLUTTERED) {
                    push(static_cast<uint8_t>(ACT_IC_PICK_BASE + sl));
                }
            }
        }
        if (s.ready_tool_counts[TOOL_SNACK_SUMMONS] > 0) {
            for (uint8_t h = 0; h < 4; ++h) {
                if (h != active && s.helper_pos[h] != slot) {
                    push(static_cast<uint8_t>(ACT_SNACK_BASE + h));
                }
            }
        }
        if (s.ready_tool_counts[TOOL_EARLY_PREP] > 0 && s.clock_shields.sz < s.clock_remaining()) {
            push(ACT_AVIEL);
        }
    }

    // 7. Free Handoffs (any order, respecting carry limit if set)
    if (has_mate) {
        uint8_t ac_ez_mask = 0;
        for (uint8_t cid : ac) ac_ez_mask |= static_cast<uint8_t>(1u << CHORE_END_ZONE[cid]);
        for (uint8_t mate = 0; mate < 4; ++mate) {
            if (mate == active || s.helper_pos[mate] != slot) continue;
            const auto& mc = s.carried_errands[mate];
            if (unlimited_carry || ac.sz < static_cast<uint8_t>(clim)) {
                uint8_t mc_ez = 0;
                for (uint8_t cid : mc) mc_ez |= static_cast<uint8_t>(1u << CHORE_END_ZONE[cid]);
                for (uint8_t ez = 0; ez < 4; ++ez) {
                    if (mc_ez & (1u << ez)) push(make_take_action(mate, ez));
                }
            }
            if (ac_ez_mask != 0 && (unlimited_carry || mc.sz < static_cast<uint8_t>(clim))) {
                for (uint8_t ez = 0; ez < 4; ++ez) {
                    if (ac_ez_mask & (1u << ez)) push(make_give_action(mate, ez));
                }
            }
        }
    }

    // 8. End Turn Actions
    push(ACT_END_TURN);
    return out.sz;
}

static bool apply_coop_text_play_action(
    const BoardContext& ctx,
    GameState& s,
    uint8_t act) noexcept {
    if (act < 9) return apply_move(ctx, s, act);
    if (act >= ACT_IC_PICK_BASE && act < ACT_IC_PICK_BASE + 9) {
        uint8_t sl = static_cast<uint8_t>(act - ACT_IC_PICK_BASE);
        if (s.phase == Phase::SUBSTEP && s.substep_kind == SubstepKind::ICE_COFFEE_PICK) {
            if (!toggle_ice_coffee_slot(ctx, s, sl)) return false;
            return confirm_ice_coffee(ctx, s);
        }
        uint8_t elig = 0;
        for (uint8_t r = 0; r < 9; ++r) {
            if (get_room_state(s.rooms_mask, r) == ROOM_CLUTTERED) ++elig;
        }
        if (elig <= 1) {
            return apply_ice_coffee(ctx, s, &sl, 1);
        }
        if (!begin_ice_coffee(ctx, s)) return false;
        return toggle_ice_coffee_slot(ctx, s, sl);
    }
    if (act == ACT_IC_CONFIRM) {
        if (s.phase == Phase::SUBSTEP && s.substep_kind == SubstepKind::OVERTIME_DECISION) {
            return apply_overtime_choice(ctx, s, true);
        }
        if (s.phase == Phase::SUBSTEP && s.substep_kind == SubstepKind::RUSH_DECISION) {
            return apply_rush_choice(ctx, s, true, nullptr);
        }
        return confirm_ice_coffee(ctx, s);
    }
    if (act == ACT_TIDY) return apply_tidy(ctx, s);
    if (act == ACT_TEAM_CHORE) {
        uint8_t rz = ctx.room_zones[s.helper_pos[s.active_helper]];
        int8_t chosen = -1;
        if (s.priority_chore_id >= 0 && s.chore_row.contains(static_cast<uint8_t>(s.priority_chore_id)) &&
            !CHORE_IS_ERRAND[s.priority_chore_id] && CHORE_START_ZONE[s.priority_chore_id] == rz) {
            chosen = s.priority_chore_id;
        } else {
            for (uint8_t cid : s.chore_row) {
                if (!CHORE_IS_ERRAND[cid] && CHORE_START_ZONE[cid] == rz) {
                    chosen = static_cast<int8_t>(cid);
                    break;
                }
            }
        }
        return chosen >= 0 && apply_team_chore(ctx, s, static_cast<uint8_t>(chosen));
    }
    if (act >= ACT_PICKUP_BASE && act < ACT_PICKUP_BASE + 4) {
        uint8_t ez = static_cast<uint8_t>(act - ACT_PICKUP_BASE);
        uint8_t rz = ctx.room_zones[s.helper_pos[s.active_helper]];
        int8_t chosen = -1;
        if (s.priority_chore_id >= 0 && s.chore_row.contains(static_cast<uint8_t>(s.priority_chore_id)) &&
            CHORE_IS_ERRAND[s.priority_chore_id] && CHORE_START_ZONE[s.priority_chore_id] == rz &&
            CHORE_END_ZONE[s.priority_chore_id] == static_cast<int8_t>(ez)) {
            chosen = s.priority_chore_id;
        } else {
            for (uint8_t cid : s.chore_row) {
                if (CHORE_IS_ERRAND[cid] && CHORE_START_ZONE[cid] == rz &&
                    CHORE_END_ZONE[cid] == static_cast<int8_t>(ez)) {
                    chosen = static_cast<int8_t>(cid);
                    break;
                }
            }
        }
        return chosen >= 0 && apply_pickup_errand(ctx, s, static_cast<uint8_t>(chosen));
    }
    if (act == ACT_DELIVER) {
        uint8_t rz = ctx.room_zones[s.helper_pos[s.active_helper]];
        for (uint8_t cid : s.carried_errands[s.active_helper]) {
            if (CHORE_END_ZONE[cid] == static_cast<int8_t>(rz)) {
                return apply_deliver_errand(ctx, s, cid);
            }
        }
        return false;
    }
    if (act >= ACT_SNACK_BASE && act < ACT_SNACK_BASE + 4) {
        uint8_t mate = static_cast<uint8_t>(act - ACT_SNACK_BASE);
        if (s.phase == Phase::SUBSTEP && s.substep_kind == SubstepKind::BATON_PICK) {
            return apply_baton_pick(ctx, s, mate);
        }
        return apply_snack_summons(ctx, s, mate);
    }
    if (act == ACT_AVIEL) return apply_early_prep(ctx, s);
    if (act == ACT_END_TURN) {
        if (s.phase == Phase::SUBSTEP && s.substep_kind == SubstepKind::OVERTIME_DECISION) {
            return apply_overtime_choice(ctx, s, false);
        }
        if (s.phase == Phase::SUBSTEP && s.substep_kind == SubstepKind::RUSH_DECISION) {
            return apply_rush_choice(ctx, s, false, nullptr);
        }
        return apply_end_turn_actions(ctx, s);
    }
    if (act >= ACT_GIVE_BASE && act < ACT_GIVE_BASE + 16) {
        uint8_t code16 = static_cast<uint8_t>(act - ACT_GIVE_BASE);
        uint8_t mate = static_cast<uint8_t>(code16 >> 2);
        uint8_t ez = static_cast<uint8_t>(code16 & 3);
        for (uint8_t cid : s.carried_errands[s.active_helper]) {
            if (CHORE_END_ZONE[cid] == static_cast<int8_t>(ez)) {
                return apply_give_errand(ctx, s, cid, mate);
            }
        }
        return false;
    }
    if (act >= ACT_TAKE_BASE && act < ACT_TAKE_BASE + 16) {
        uint8_t code16 = static_cast<uint8_t>(act - ACT_TAKE_BASE);
        uint8_t mate = static_cast<uint8_t>(code16 >> 2);
        uint8_t ez = static_cast<uint8_t>(code16 & 3);
        for (uint8_t cid : s.carried_errands[mate]) {
            if (CHORE_END_ZONE[cid] == static_cast<int8_t>(ez)) {
                return apply_take_errand(ctx, s, cid, mate);
            }
        }
        return false;
    }
    return false;
}

static void render_coop_board_tp(const BoardContext& ctx, const GameState& s) {
    static const char* HCHAR[4] = {"A", "N", "M", "K"};
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            uint8_t sl = static_cast<uint8_t>(r * 3 + c);
            std::string hs;
            for (int h = 0; h < 4; ++h) if (s.helper_pos[h] == sl) hs += HCHAR[h];
            std::cout << "[" << int(sl) << "]" << zone_char(ctx.room_zones[sl])
                      << ":" << state_short(get_room_state(s.rooms_mask, sl));
            if (!hs.empty()) std::cout << "(" << hs << ")";
            std::cout << (c < 2 ? " | " : "\n");
        }
    }
}

static void render_coop_text_play(const CoopTextSession& ts, SmallVec<uint8_t, 64>& acts_out) {
    ObservableState obs = to_observable(ts.ctx, ts.s);
    acts_out.clear();
    uint8_t blk_cnt = count_blocked_rooms(obs.rooms_mask);
    int ch_lim = clean_house_limit_tp(ts.rs.clean_house_to_win);
    if (!ts.last_log.empty()) {
        std::cout << "Last: " << ts.last_log << "\n";
    }
    if (obs.phase == Phase::WON || obs.phase == Phase::LOST) {
        std::cout << "GAME_OVER: " << (obs.phase == Phase::WON ? "WON" : "LOST")
                  << " | R" << int(obs.round_num)
                  << " | Done:" << int(obs.done_chores.sz) << "/" << int(ts.rs.total_chores)
                  << " | Blk:" << int(blk_cnt);
        if (ch_lim >= 0) std::cout << "(<=" << ch_lim << ")";
        std::cout << " | Loss:" << loss_category_name(obs.loss_category) << "\n";
        render_coop_board_tp(ts.ctx, ts.s);
        return;
    }
    std::cout << "=== COOP [" << ts.rs.name << "] R" << int(obs.round_num)
              << " T" << int(obs.turn_in_round)
              << " | Active:" << SEAT_ORDER[obs.active_helper] << "(s" << int(obs.helper_pos[obs.active_helper]) << ")"
              << " AP:" << int(obs.actions_remaining)
              << " | Clock:" << int(obs.clock_remaining) << "/" << int(obs.clock_length)
              << " Sh:" << int(obs.clock_shields_count)
              << " | Done:" << int(obs.done_chores.sz) << "/" << int(ts.rs.total_chores);
    if (ch_lim >= 0) std::cout << " | Blk:" << int(blk_cnt) << "(<=" << ch_lim << ")";
    std::cout << " | Pile:" << int(obs.chore_deck_count)
              << " EvLeft:" << int(obs.event_deck_count) << " ===\n";
    if (ch_lim >= 0 && is_all_chores_done(ts.s) && blk_cnt > static_cast<uint8_t>(ch_lim)) {
        std::cout << "CLEANUP: chores done - reduce BLK from " << int(blk_cnt)
                  << " to <= " << ch_lim << " to win!\n";
    }
    render_coop_board_tp(ts.ctx, ts.s);
    std::cout << "Row:";
    for (uint8_t i = 0; i < obs.chore_row.sz; ++i) {
        uint8_t cid = obs.chore_row[i];
        if (!CHORE_IS_ERRAND[cid]) std::cout << " TEAM(" << zone_char(CHORE_START_ZONE[cid]) << ")";
        else std::cout << " ERR(" << zone_char(CHORE_START_ZONE[cid]) << "->" << zone_char(static_cast<uint8_t>(CHORE_END_ZONE[cid])) << ")";
    }
    static const char* HCHAR[4] = {"A", "N", "M", "K"};
    std::cout << "\nCarried:";
    bool any_c = false;
    for (int h = 0; h < 4; ++h) {
        if (obs.carried_errands[h].empty()) continue;
        any_c = true;
        std::cout << " " << HCHAR[h] << "[";
        for (uint8_t i = 0; i < obs.carried_errands[h].sz; ++i) {
            if (i > 0) std::cout << ",";
            std::cout << zone_char(static_cast<uint8_t>(CHORE_END_ZONE[obs.carried_errands[h][i]]));
        }
        std::cout << "]";
    }
    if (!any_c) std::cout << " none";
    std::cout << " | Tools: IC=" << int(obs.ready_tool_counts[0])
              << " SN=" << int(obs.ready_tool_counts[1])
              << " AV=" << int(obs.ready_tool_counts[2]) << "\n";
    if (obs.top_event_type >= 0) {
        static constexpr const char* EVT_LABELS[10] = {
            "TOOL:IC", "TOOL:SN", "TOOL:AV",
            "SLOW(K)", "SLOW(D)", "SLOW(T)", "SLOW(U)",
            "DOUBLE(K+D)", "DOUBLE(T+U)", "TIME_FLIES"
        };
        const char* lbl = (obs.top_event_type < 10) ? EVT_LABELS[obs.top_event_type] : "?";
        std::cout << "FaceUpEv: " << lbl << "\n";
    }
    get_coop_text_play_actions(ts.ctx, ts.s, acts_out);
    std::cout << "Legal Moves:\n";
    for (uint8_t i = 0; i < acts_out.sz; ++i) {
        std::cout << int(i) << ": " << coop_tp_action_label(ts.ctx, ts.s, acts_out[i]) << "\n";
    }
}

static void step_coop_text_play(CoopTextSession& ts, uint8_t act) {
    ts.last_log = coop_tp_action_label(ts.ctx, ts.s, act);
    if (!apply_coop_text_play_action(ts.ctx, ts.s, act)) {
        throw std::runtime_error("Failed to apply legal action");
    }
    EventTrace tr, eor_tr;
    while (ts.s.phase == Phase::EVENT_READY || ts.s.phase == Phase::EVENT_RESOLVED) {
        if (ts.s.phase == Phase::EVENT_READY) {
            resolve_event_flip(ts.ctx, ts.s, &tr);
            std::string evs = format_event_trace_tp(tr);
            if (!evs.empty()) ts.last_log += " | " + evs;
        }
        if (ts.s.phase == Phase::EVENT_RESOLVED) {
            uint8_t prev_round = ts.s.round_num;
            uint8_t prev_clk = ts.s.clock_remaining();
            uint8_t prev_sh = ts.s.clock_shields.sz;
            advance_after_event(ts.ctx, ts.s, &eor_tr);
            ts.canon.reset_for_new_turn();
            if (ts.s.round_num > prev_round || ts.s.phase == Phase::LOST) {
                if (ts.s.clock_shields.sz < prev_sh) ts.last_log += " | EOR:AV_SHIELD";
                else if (ts.s.clock_remaining() < prev_clk) ts.last_log += " | EOR:CLK-1";
            }
            std::string eor_evs = format_event_trace_tp(eor_tr);
            if (!eor_evs.empty()) ts.last_log += " | EOR_" + eor_evs;
        }
    }
}

int cmd_text_play(int argc, char** argv) {
    auto f = parse_flags(argc, argv, 2);
    validate_allowed_flags(f, {"session", "move", "ruleset-json", "ruleset", "difficulty", "seed"}, "text-play");
    std::string sess_path = get_str(f, "session", "");
    bool has_move = f.count("move") > 0;
    bool has_rs = f.count("ruleset-json") > 0 || f.count("ruleset") > 0;

    CoopTextSession ts;
    if (has_move) {
        if (sess_path.empty() || !load_coop_session(sess_path, ts)) {
            throw std::runtime_error("Cannot load session for --move: " + sess_path);
        }
        ObservableState obs = to_observable(ts.ctx, ts.s);
        if (obs.phase == Phase::WON || obs.phase == Phase::LOST) {
            SmallVec<uint8_t, 64> acts;
            render_coop_text_play(ts, acts);
            return 0;
        }
        SmallVec<uint8_t, 64> acts;
        get_coop_text_play_actions(ts.ctx, ts.s, acts);
        int mv = std::stoi(f.at("move"));
        if (mv < 0 || mv >= static_cast<int>(acts.sz)) {
            throw std::runtime_error("Invalid move ID: " + std::to_string(mv));
        }
        step_coop_text_play(ts, acts[static_cast<uint8_t>(mv)]);
        if (!save_coop_session(sess_path, ts)) {
            throw std::runtime_error("Failed to save session: " + sess_path);
        }
        render_coop_text_play(ts, acts);
        return 0;
    }

    if (!sess_path.empty() && !has_rs && !f.count("seed") && load_coop_session(sess_path, ts)) {
        SmallVec<uint8_t, 64> acts;
        render_coop_text_play(ts, acts);
        return 0;
    }

    std::string rs_json = get_str(f, "ruleset-json", "");
    std::string rname = get_str(f, "ruleset", "crunch3_only_final");
    Difficulty diff = parse_difficulty(get_str(f, "difficulty", "STANDARD"));
    uint32_t seed = static_cast<uint32_t>(std::stoul(get_str(f, "seed", "1001")));
    ts.rs = rs_json.empty() ? get_ruleset(rname, diff) : load_ruleset_json_file(rs_json);
    ts.rs.validate();
    create_initial_game_state(ts.rs, seed, ts.ctx, ts.s);
    ts.canon.reset_for_new_turn();
    ts.last_log.clear();

    if (!sess_path.empty()) {
        if (!save_coop_session(sess_path, ts)) {
            throw std::runtime_error("Failed to save session: " + sess_path);
        }
        SmallVec<uint8_t, 64> acts;
        render_coop_text_play(ts, acts);
        return 0;
    }

    // Stdin-piped interactive mode
    SmallVec<uint8_t, 64> acts;
    while (true) {
        render_coop_text_play(ts, acts);
        if (ts.s.phase == Phase::WON || ts.s.phase == Phase::LOST) break;
        std::string line;
        if (!std::getline(std::cin, line)) break;
        size_t b = line.find_first_not_of(" \t\r\n");
        if (b == std::string::npos) continue;
        line = line.substr(b, line.find_last_not_of(" \t\r\n") - b + 1);
        if (line == "quit" || line == "q") break;
        int mv = -1;
        try {
            mv = std::stoi(line);
        } catch (...) {
            std::cout << "INVALID_MOVE\n";
            continue;
        }
        if (mv < 0 || mv >= static_cast<int>(acts.sz)) {
            std::cout << "INVALID_MOVE\n";
            continue;
        }
        step_coop_text_play(ts, acts[static_cast<uint8_t>(mv)]);
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 2) {
            std::cerr << "Usage: shabbat_lab <train|eval|oracle|iq-test|export-int8|ref-vec|dump-ruleset|text-play> [flags]\n";
            return 1;
        }
        std::string cmd = argv[1];
        if (cmd == "train") return cmd_train(argc, argv);
        if (cmd == "eval") return cmd_eval(argc, argv);
        if (cmd == "oracle") return cmd_oracle(argc, argv);
        if (cmd == "iq-test") return cmd_iq_test(argc, argv);
        if (cmd == "export-int8") return cmd_export_int8(argc, argv);
        if (cmd == "ref-vec") return cmd_ref_vec(argc, argv);
        if (cmd == "dump-ruleset") return cmd_dump_ruleset(argc, argv);
        if (cmd == "text-play") return cmd_text_play(argc, argv);
        std::cerr << "Unknown command: " << cmd << "\n";
        return 1;
    } catch (const std::exception& ex) {
        std::cerr << "ERROR: " << ex.what() << "\n";
        return 1;
    }
}
