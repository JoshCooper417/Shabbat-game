// Multi-Ply Two-Player Information-Set MCTS + Spatial-Equivariant AlphaZero
// for The Friday Balagan Gremlin! (Random 1-versus-3, zero-reprint 72 cards).
//
// Strictly enforces two-sided zero-cheating firewalls:
//   - Team search accepts ONLY const TeamObs& (no gremlin_hand, gremlin_deck, chore_deck, tool_deck, seed)
//   - Gremlin search accepts ONLY const GremObs& (no chore_deck, tool_deck, boxed_*, seed)
//
// Build: make -C sim_cpp build/shabbat_gremlin_az

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "cards.hpp"
#include "gaz2_net.hpp"
#include "json_min.hpp"
#include "prng.hpp"
#include "sha256_min.hpp"

namespace shabbat::gaz {

using shabbat::FastRng;
using shabbat::Mulberry32;
using shabbat::make_reshuffle_rng;
using shabbat::shuffle_with_mulberry;

template <typename T, uint8_t Cap>
struct Vec {
    uint8_t sz = 0;
    T d[Cap]{};
    void clear() noexcept { sz = 0; }
    bool empty() const noexcept { return sz == 0; }
    void push(T v) noexcept { if (sz < Cap) d[sz++] = v; }
    T pop_front() noexcept {
        T v = d[0];
        for (uint8_t i = 1; i < sz; ++i) d[i - 1] = d[i];
        --sz;
        return v;
    }
    bool contains(T v) const noexcept {
        for (uint8_t i = 0; i < sz; ++i) if (d[i] == v) return true;
        return false;
    }
    bool erase_first(T v) noexcept {
        for (uint8_t i = 0; i < sz; ++i) {
            if (d[i] == v) {
                for (uint8_t j = i + 1; j < sz; ++j) d[j - 1] = d[j];
                --sz;
                return true;
            }
        }
        return false;
    }
    bool operator==(const Vec& o) const noexcept {
        if (sz != o.sz) return false;
        for (uint8_t i = 0; i < sz; ++i) if (d[i] != o.d[i]) return false;
        return true;
    }
};

constexpr uint8_t TEAM_ACTS = 73;
constexpr uint8_t TA_MOVE = 0, TA_IC = 9, TA_IC_OK = 18, TA_TIDY = 19, TA_TEAM = 20;
constexpr uint8_t TA_PU = 21, TA_DEL = 25, TA_SNACK = 26, TA_AVIEL = 30, TA_END = 31;
constexpr uint8_t TA_LURE = 32, TA_GIVE = 41, TA_TAKE = 57;
constexpr uint8_t GREM_ACTS = 27;  // card_idx (0..2) * 9 + slot (0..8)

struct Mask73 {
    uint64_t lo = 0;
    uint16_t hi = 0;
    void clear() noexcept { lo = 0; hi = 0; }
    void set(uint8_t a) noexcept { if (a < 64) lo |= 1ULL << a; else hi |= static_cast<uint16_t>(1u << (a - 64)); }
    bool test(uint8_t a) const noexcept { return (a < 64) ? ((lo & (1ULL << a)) != 0) : ((hi & (1u << (a - 64))) != 0); }
    int count() const noexcept { return __builtin_popcountll(lo) + __builtin_popcount(hi); }
};

enum class GPhase : uint8_t { TEAM_TURN = 0, TEAM_IC2 = 1, GREMLIN_TURN = 2, TEAM_WIN = 3, GREMLIN_WIN = 4 };
enum class GLoss : uint8_t { NONE = 0, SHABBAT_CLOCK = 1, TOTAL_BALAGAN = 2 };

struct GremConfig {
#ifdef GAZ2_ALL4_MODE
    uint8_t rhythm = 4;             // 0..3 legacy 1v3; 4=raw4, 5=skip_abba, 6=kids_only, 7=raw5, 8=end4, 9=end2_4, 10=end3_4, 11=end5_4
    uint8_t balagan_limit = 5;      // 3..7 Blocked rooms (default: 5)
    uint8_t clock_len = 6;          // 4..8 Clocks
    uint8_t start_tools = 2;        // 0..3 face-up Tools
    bool box_aviel = true;          // exact printed one-time Cousin Aviel
    bool allow_lure = false;        // exact printed Team actions (no Snack Lure)
    bool tool_on_team_chore = true; // flip 1 Tool on Team Chore completion (max 3)
    uint8_t grem_plays = 4;         // canonical plays per round
    uint8_t start_clutter = 2;      // 1..9 starting Cluttered rooms (default: 2)
    uint8_t chore_row_size = 4;     // 4..6 face-up Missions in row (default: 4)
    bool start_center = false;      // all 4 Helpers start at slot 4 instead of corners
    bool all_team_chores = false;   // deal all 10 Team Chores + (total_chores - 10) random Errands
    uint8_t grem_hand_size = 3;     // 2..3 cards in Gremlin hand
    bool dt_choose_both = false;    // Gremlin picks target room in both Double Trouble zones
    bool r1_grem_skip = false;      // Gremlin skips Round 1 (draws hand at Round 2)
    bool start_pairs = false;       // Abba+Nael at slot 0, Mommy+Mekimi at slot 8
    bool nael_with_mommy = false;   // Abba=0, Nael+Mommy=8, Mekimi=6
#else
    uint8_t rhythm = 3;             // 0=raw, 1=inter2, 2=end2, 3=end3
    uint8_t balagan_limit = 5;      // 4 or 5 Blocked rooms (shipped: 5)
    uint8_t clock_len = 6;          // 5, 6, or 7 Clocks
    uint8_t start_tools = 2;        // 1, 2, or 3 face-up Tools
    bool box_aviel = true;          // exact printed one-time Cousin Aviel
    bool allow_lure = false;        // exact printed Team actions (no Snack Lure)
    bool tool_on_team_chore = true; // flip 1 Tool on Team Chore completion (max 3)
    uint8_t grem_plays = 3;         // 2 or 3 plays for end2/end3 (shipped: 3)
#endif
    bool operator==(const GremConfig& o) const noexcept = default;
};

static const char* rhythm_name(uint8_t r) noexcept {
    if (r == 3) return "end3";
    if (r == 2) return "end2";
    if (r == 1) return "inter2";
#ifdef GAZ2_ALL4_MODE
    if (r == 4) return "raw4";
    if (r == 5) return "skip_abba";
    if (r == 6) return "kids_only";
    if (r == 7) return "raw5";
    if (r == 8) return "end4";
    if (r == 9) return "end2_4";
    if (r == 10) return "end3_4";
    if (r == 11) return "end5_4";
#endif
    return "raw";
}

static uint8_t parse_rhythm(const std::string& s) {
    if (s == "end3") return 3;
    if (s == "end2") return 2;
    if (s == "inter2") return 1;
    if (s == "raw") return 0;
#ifdef GAZ2_ALL4_MODE
    if (s == "raw4") return 4;
    if (s == "skip_abba") return 5;
    if (s == "kids_only") return 6;
    if (s == "raw5") return 7;
    if (s == "end4") return 8;
    if (s == "end2_4") return 9;
    if (s == "end3_4") return 10;
    if (s == "end5_4") return 11;
#endif
    throw std::runtime_error("Unknown rhythm: " + s);
}

static uint8_t canonical_grem_plays_for(uint8_t rhythm) {
    if (rhythm == 3 || rhythm == 0) return 3;
    if (rhythm == 2 || rhythm == 1) return 2;
#ifdef GAZ2_ALL4_MODE
    if (rhythm == 4 || rhythm == 8) return 4;
    if (rhythm == 5 || rhythm == 10) return 3;
    if (rhythm == 6 || rhythm == 9) return 2;
    if (rhythm == 7 || rhythm == 11) return 5;
#endif
    throw std::runtime_error("Invalid rhythm code");
}

struct GremFullConfig {
#ifdef GAZ2_ALL4_MODE
    uint8_t total_chores = 14;
#else
    uint8_t total_chores = 10;
#endif
    GremConfig cfg{};
};

static void validate_grem_config(const GremFullConfig& fc) {
    if (fc.total_chores < 4 || fc.total_chores > 18) {
        throw std::runtime_error("GremConfig invalid: total_chores must be in [4, 18]");
    }
#ifdef GAZ2_ALL4_MODE
    if (fc.cfg.rhythm > 11) {
        throw std::runtime_error("GremConfig invalid: rhythm must be in [0, 11]");
    }
    if (fc.cfg.rhythm >= 4 && fc.cfg.allow_lure) {
        throw std::runtime_error("GremConfig invalid: allow_lure is forbidden for 4vG rhythms");
    }
    if (fc.cfg.start_clutter < 1 || fc.cfg.start_clutter > 9) {
        throw std::runtime_error("GremConfig invalid: start_clutter must be in [1, 9]");
    }
    if (fc.cfg.chore_row_size < 4 || fc.cfg.chore_row_size > 6) {
        throw std::runtime_error("GremConfig invalid: chore_row_size must be in [4, 6]");
    }
    if (fc.cfg.start_tools > 3) {
        throw std::runtime_error("GremConfig invalid: start_tools must be in [0, 3]");
    }
    if (fc.cfg.grem_hand_size < 2 || fc.cfg.grem_hand_size > 3) {
        throw std::runtime_error("GremConfig invalid: grem_hand_size must be in [2, 3]");
    }
    if (fc.cfg.all_team_chores && fc.total_chores < 10) {
        throw std::runtime_error("GremConfig invalid: all_team_chores requires total_chores >= 10");
    }
    if (fc.cfg.rhythm < 4 &&
        (fc.cfg.start_center || fc.cfg.start_pairs || fc.cfg.nael_with_mommy || fc.cfg.all_team_chores || fc.cfg.grem_hand_size != 3 || fc.cfg.dt_choose_both || fc.cfg.r1_grem_skip)) {
        throw std::runtime_error("GremConfig invalid: Wave 4/5 knobs require 4vG rhythm >= 4");
    }
    if (int(fc.cfg.start_center) + int(fc.cfg.start_pairs) + int(fc.cfg.nael_with_mommy) > 1) {
        throw std::runtime_error("GremConfig invalid: start_center, start_pairs, and nael_with_mommy are mutually exclusive");
    }
#else
    if (fc.cfg.rhythm > 3) {
        throw std::runtime_error("GremConfig invalid: rhythm must be in [0, 3]");
    }
    if (fc.cfg.start_tools < 1 || fc.cfg.start_tools > 3) {
        throw std::runtime_error("GremConfig invalid: start_tools must be in [1, 3]");
    }
#endif
    if (fc.cfg.balagan_limit < 3 || fc.cfg.balagan_limit > 7) {
        throw std::runtime_error("GremConfig invalid: balagan_limit must be in [3, 7]");
    }
    if (fc.cfg.clock_len < 4 || fc.cfg.clock_len > 8) {
        throw std::runtime_error("GremConfig invalid: clock_len must be in [4, 8]");
    }
    uint8_t canon_gp = canonical_grem_plays_for(fc.cfg.rhythm);
    if (fc.cfg.grem_plays != canon_gp) {
        throw std::runtime_error(
            std::string("GremConfig invalid: non-canonical (rhythm=") + rhythm_name(fc.cfg.rhythm) +
            ", grem_plays=" + std::to_string(int(fc.cfg.grem_plays)) + ")");
    }
}

static GremFullConfig parse_grem_config_json(const shabbat::JsonValue& j) {
    if (!j.is_object()) {
        throw std::runtime_error("GremConfig JSON must be an object");
    }
    for (const auto& [k, v] : j.as_object()) {
        (void)v;
        if (k != "total_chores" && k != "rhythm" && k != "balagan_limit" &&
            k != "clock_len" && k != "start_tools" && k != "grem_plays" &&
            k != "tool_on_team_chore" && k != "box_aviel" && k != "allow_lure"
#ifdef GAZ2_ALL4_MODE
            && k != "start_clutter" && k != "chore_row_size"
            && k != "start_center" && k != "start_pairs" && k != "nael_with_mommy" && k != "all_team_chores"
            && k != "grem_hand_size" && k != "dt_choose_both"
            && k != "r1_grem_skip"
#endif
        ) {
            throw std::runtime_error("Unknown GremConfig key: " + k);
        }
    }
    auto parse_u8 = [](const shabbat::JsonValue& v, const char* field, int lo, int hi) -> uint8_t {
        int64_t x = v.as_strict_i64();
        if (x < lo || x > hi) {
            throw std::runtime_error(std::string("GremConfig field out of bounds: ") + field);
        }
        return static_cast<uint8_t>(x);
    };

    GremFullConfig fc{};
    if (j.has("total_chores")) fc.total_chores = parse_u8(j.at("total_chores"), "total_chores", 4, 18);
    if (j.has("rhythm")) {
        const auto& rv = j.at("rhythm");
        if (rv.is_string()) fc.cfg.rhythm = parse_rhythm(rv.as_string());
#ifdef GAZ2_ALL4_MODE
        else if (rv.is_number()) fc.cfg.rhythm = parse_u8(rv, "rhythm", 0, 11);
#else
        else if (rv.is_number()) fc.cfg.rhythm = parse_u8(rv, "rhythm", 0, 3);
#endif
        else throw std::runtime_error("GremConfig invalid: rhythm must be string or int");
    }
    fc.cfg.grem_plays = canonical_grem_plays_for(fc.cfg.rhythm);
#ifdef GAZ2_ALL4_MODE
    if (j.has("grem_plays")) fc.cfg.grem_plays = parse_u8(j.at("grem_plays"), "grem_plays", 2, 5);
    if (j.has("start_tools")) fc.cfg.start_tools = parse_u8(j.at("start_tools"), "start_tools", 0, 3);
    if (j.has("start_clutter")) fc.cfg.start_clutter = parse_u8(j.at("start_clutter"), "start_clutter", 1, 9);
    if (j.has("chore_row_size")) fc.cfg.chore_row_size = parse_u8(j.at("chore_row_size"), "chore_row_size", 4, 6);
    if (j.has("start_center")) fc.cfg.start_center = j.at("start_center").as_bool();
    if (j.has("start_pairs")) fc.cfg.start_pairs = j.at("start_pairs").as_bool();
    if (j.has("nael_with_mommy")) fc.cfg.nael_with_mommy = j.at("nael_with_mommy").as_bool();
    if (j.has("all_team_chores")) fc.cfg.all_team_chores = j.at("all_team_chores").as_bool();
    if (j.has("grem_hand_size")) fc.cfg.grem_hand_size = parse_u8(j.at("grem_hand_size"), "grem_hand_size", 2, 3);
    if (j.has("dt_choose_both")) fc.cfg.dt_choose_both = j.at("dt_choose_both").as_bool();
    if (j.has("r1_grem_skip")) fc.cfg.r1_grem_skip = j.at("r1_grem_skip").as_bool();
#else
    if (j.has("grem_plays")) fc.cfg.grem_plays = parse_u8(j.at("grem_plays"), "grem_plays", 2, 3);
    if (j.has("start_tools")) fc.cfg.start_tools = parse_u8(j.at("start_tools"), "start_tools", 1, 3);
#endif
    if (j.has("balagan_limit")) fc.cfg.balagan_limit = parse_u8(j.at("balagan_limit"), "balagan_limit", 3, 7);
    if (j.has("clock_len")) fc.cfg.clock_len = parse_u8(j.at("clock_len"), "clock_len", 4, 8);
    if (j.has("tool_on_team_chore")) fc.cfg.tool_on_team_chore = j.at("tool_on_team_chore").as_bool();
    if (j.has("box_aviel")) fc.cfg.box_aviel = j.at("box_aviel").as_bool();
    if (j.has("allow_lure")) fc.cfg.allow_lure = j.at("allow_lure").as_bool();
    validate_grem_config(fc);
    return fc;
}

static GremFullConfig load_grem_config_json_file(const std::string& path) {
    std::ifstream ifs(path);
    if (!ifs) throw std::runtime_error("Cannot open config JSON file: " + path);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return parse_grem_config_json(shabbat::parse_json(oss.str()));
}

static std::string grem_config_to_json(const GremFullConfig& fc) {
    std::ostringstream oss;
    oss << "{"
        << "\"total_chores\":" << int(fc.total_chores)
        << ",\"rhythm\":" << shabbat::json_escape(rhythm_name(fc.cfg.rhythm))
        << ",\"balagan_limit\":" << int(fc.cfg.balagan_limit)
        << ",\"clock_len\":" << int(fc.cfg.clock_len)
        << ",\"start_tools\":" << int(fc.cfg.start_tools)
        << ",\"grem_plays\":" << int(fc.cfg.grem_plays)
        << ",\"tool_on_team_chore\":" << (fc.cfg.tool_on_team_chore ? "true" : "false")
        << ",\"box_aviel\":" << (fc.cfg.box_aviel ? "true" : "false")
        << ",\"allow_lure\":" << (fc.cfg.allow_lure ? "true" : "false")
#ifdef GAZ2_ALL4_MODE
        << ",\"start_clutter\":" << int(fc.cfg.start_clutter)
        << ",\"chore_row_size\":" << int(fc.cfg.chore_row_size)
        << ",\"start_center\":" << (fc.cfg.start_center ? "true" : "false")
        << ",\"start_pairs\":" << (fc.cfg.start_pairs ? "true" : "false")
        << ",\"nael_with_mommy\":" << (fc.cfg.nael_with_mommy ? "true" : "false")
        << ",\"all_team_chores\":" << (fc.cfg.all_team_chores ? "true" : "false")
        << ",\"grem_hand_size\":" << int(fc.cfg.grem_hand_size)
        << ",\"dt_choose_both\":" << (fc.cfg.dt_choose_both ? "true" : "false")
        << ",\"r1_grem_skip\":" << (fc.cfg.r1_grem_skip ? "true" : "false")
#endif
        << "}";
    return oss.str();
}

static std::string cfg_label(const GremConfig& c) {
    std::ostringstream oss;
    oss << rhythm_name(c.rhythm) << "_gp" << int(c.grem_plays)
        << "_b" << int(c.balagan_limit) << "_c" << int(c.clock_len)
        << "_t" << int(c.start_tools) << "_tc" << (c.tool_on_team_chore ? 1 : 0)
        << "_ba" << (c.box_aviel ? 1 : 0) << "_l" << (c.allow_lure ? 1 : 0);
#ifdef GAZ2_ALL4_MODE
    if (c.start_clutter != 2) oss << "_cl" << int(c.start_clutter);
    if (c.chore_row_size != 4) oss << "_cr" << int(c.chore_row_size);
    if (c.start_center) oss << "_ctr";
    if (c.start_pairs) oss << "_prs";
    if (c.nael_with_mommy) oss << "_nwm";
    if (c.all_team_chores) oss << "_atc";
    if (c.grem_hand_size != 3) oss << "_gh" << int(c.grem_hand_size);
    if (c.dt_choose_both) oss << "_dt2";
    if (c.r1_grem_skip) oss << "_r1s";
#endif
    return oss.str();
}

static uint8_t steps_per_round_for(const GremConfig& c, uint8_t round_num = 2) noexcept {
    if (c.rhythm == 0) return 6;
    if (c.rhythm == 1) return 5;
#ifdef GAZ2_ALL4_MODE
    if (c.rhythm >= 4) {
        if (c.r1_grem_skip && round_num == 1) return 4;
        return static_cast<uint8_t>(4 + c.grem_plays);
    }
#else
    (void)round_num;
#endif
    return static_cast<uint8_t>(3 + c.grem_plays);
}

static bool is_grem_step(const GremConfig& c, uint8_t step, uint8_t round_num = 2) noexcept {
    if (c.rhythm == 0) return (step % 2) == 1;
    if (c.rhythm == 1) return (step == 1 || step == 4);
#ifdef GAZ2_ALL4_MODE
    if (c.r1_grem_skip && round_num == 1 && c.rhythm >= 4) return false;
    if (c.rhythm == 4) return (step == 1 || step == 3 || step == 5 || step == 7);
    if (c.rhythm == 5) return (step == 2 || step == 4 || step == 6);
    if (c.rhythm == 6) return (step == 2 || step == 5);
    if (c.rhythm == 7) return (step == 1 || step == 3 || step == 5 || step == 7 || step == 8);
    if (c.rhythm >= 8) return step >= 4;
#else
    (void)round_num;
#endif
    return step >= 3;
}

static uint8_t team_idx_for_step(const GremConfig& c, uint8_t step, uint8_t round_num = 2) noexcept {
    if (c.rhythm == 0) return step / 2;
    if (c.rhythm == 1) return (step == 0) ? 0 : ((step == 2) ? 1 : 2);
#ifdef GAZ2_ALL4_MODE
    if (c.r1_grem_skip && round_num == 1 && c.rhythm >= 4) return (step < 4) ? step : uint8_t(3);
    if (c.rhythm == 4 || c.rhythm == 7) return step / 2;
    if (c.rhythm == 5) return (step == 0) ? 0 : ((step == 1) ? 1 : ((step == 3) ? 2 : 3));
    if (c.rhythm == 6) return (step <= 1) ? step : static_cast<uint8_t>(step - 1);
    if (c.rhythm >= 8) return step;
#else
    (void)round_num;
#endif
    return step;
}

static int grem_play_num_for_step(const GremConfig& c, uint8_t step, uint8_t round_num = 2) noexcept {
    int n = 0;
    for (uint8_t i = 0; i <= step; ++i) {
        if (is_grem_step(c, i, round_num)) ++n;
    }
    return n;
}

#ifdef GAZ2_ALL4_MODE
static int rem_team_helpers_after(const GremConfig& c, uint8_t step, uint8_t round_num = 2) noexcept {
    uint8_t spr = steps_per_round_for(c, round_num);
    int n = 0;
    for (uint8_t i = static_cast<uint8_t>(step + 1); i < spr; ++i) {
        if (!is_grem_step(c, i, round_num)) ++n;
    }
    return n;
}

static int rem_grem_plays_from(const GremConfig& c, uint8_t step, uint8_t round_num = 2) noexcept {
    uint8_t spr = steps_per_round_for(c, round_num);
    int n = 0;
    for (uint8_t i = step; i < spr; ++i) {
        if (is_grem_step(c, i, round_num)) ++n;
    }
    return n;
}
#endif

static const char* grem_seat_name(uint8_t gh) noexcept {
    return (gh < 4) ? SEAT_ORDER[gh] : "GREMLIN";
}

static const char* hname_tp(uint8_t h) noexcept;
static const char* grem_hname_tp(uint8_t gh) noexcept {
    return (gh < 4) ? hname_tp(gh) : "BalaganGremlin";
}

struct GremState {
    uint32_t seed = 1;
#ifdef GAZ2_ALL4_MODE
    uint8_t total_chores = 14;
    GremConfig cfg{};
    uint8_t gremlin_helper = 4;
    uint8_t gremlin_pos = 4;
    uint8_t team_order[4] = {0, 1, 2, 3};
    int8_t dt_z2 = -1;
    int8_t dt_ci = -1;
#else
    uint8_t total_chores = 10;
    GremConfig cfg{};
    uint8_t gremlin_helper = 0;
    uint8_t team_order[3] = {1, 2, 3};
#endif
    uint8_t step_in_round = 0;
    uint8_t round_num = 1;
    uint16_t total_turns = 1;
    uint8_t active_helper = 1;
    uint8_t actions_rem = 2;
    bool mommy_free_used = false;
    int8_t ic_pick1 = -1;
    GPhase phase = GPhase::TEAM_TURN;
    GLoss loss = GLoss::NONE;

    uint32_t rooms_mask = 0;
    uint8_t room_ids[9]{};
    uint8_t room_zones[9]{};
    uint8_t helper_pos[4]{};
    Vec<uint8_t, 3> boxed_rooms;

    Vec<uint8_t, 8> carried[4];
#ifdef GAZ2_ALL4_MODE
    Vec<uint8_t, 6> chore_row;
#else
    Vec<uint8_t, 4> chore_row;
#endif
    Vec<uint8_t, 18> chore_deck;
    Vec<uint8_t, 18> done_chores;
    Vec<uint8_t, 18> boxed_chores;
    uint32_t done_mask = 0;

    Vec<uint8_t, 8> clock_row;
    Vec<uint8_t, 6> boxed_clocks;
    uint8_t clock_flipped = 0;
    Vec<uint8_t, 3> clock_shields;

    Vec<uint8_t, 3> ready_tools;
    Vec<uint8_t, 10> tool_deck;
    Vec<uint8_t, 10> tool_discard;
    Vec<uint8_t, 3> boxed_tools;

    Vec<uint8_t, 3> gremlin_hand;
    Vec<uint8_t, 18> gremlin_deck;
    Vec<uint8_t, 18> gremlin_discard;
    Vec<uint8_t, 2> boxed_slows;

    uint16_t lures_used = 0, abba_guards = 0, handoffs_used = 0;
    uint16_t abba_solo_cleanups = 0, nael_learning_towers = 0;
    uint16_t mommy_free_errands = 0, mommy_cluttered_errands = 0;
    uint16_t mekimi_turbo_crawls = 0;
    uint16_t ice_coffee_uses = 0, snack_summons_uses = 0, aviel_uses = 0;
    uint8_t clock_rem() const noexcept { return static_cast<uint8_t>(clock_row.sz - clock_flipped); }
};

struct TeamCanon {
    int8_t prev_move = -1;
    bool did_ho = false;
    int8_t last_ho = -1;
    void reset() noexcept { *this = TeamCanon{}; }
    void reset_ho() noexcept { did_ho = false; last_ho = -1; }
};

// STRICT Team Observable State (NO gremlin_hand, gremlin_deck, chore_deck, tool_deck, seed!)
struct TeamObs {
    uint8_t total_chores = 6, gremlin_helper = 0, step_in_round = 0, round_num = 1;
    GremConfig cfg{};
#ifdef GAZ2_ALL4_MODE
    uint8_t gremlin_pos = 4;
    uint8_t team_order[4]{}, active_helper = 0, actions_rem = 2;
#else
    uint8_t team_order[3]{}, active_helper = 0, actions_rem = 2;
#endif
    bool mommy_free_used = false;
    int8_t ic_pick1 = -1;
    GPhase phase = GPhase::TEAM_TURN;
    uint32_t rooms_mask = 0;
    uint8_t room_zones[9]{};
    uint8_t helper_pos[4]{};
    Vec<uint8_t, 8> carried[4];
#ifdef GAZ2_ALL4_MODE
    Vec<uint8_t, 6> chore_row;
#else
    Vec<uint8_t, 4> chore_row;
#endif
    uint8_t chore_deck_sz = 0, done_sz = 0;
    uint32_t seen_mission_mask = 0;
    uint8_t clock_rem = 6, clock_shields_sz = 0;
    Vec<uint8_t, 3> ready_tools;
    uint8_t tool_deck_sz = 0, boxed_tools_sz = 0;
    uint8_t gremlin_hand_sz = 0, gremlin_deck_sz = 0;
    Vec<uint8_t, 18> gremlin_discard;
    uint8_t boxed_slows_sz = 0;

    bool operator==(const TeamObs& o) const noexcept {
        if (total_chores != o.total_chores || !(cfg == o.cfg) || gremlin_helper != o.gremlin_helper ||
#ifdef GAZ2_ALL4_MODE
            gremlin_pos != o.gremlin_pos ||
#endif
            step_in_round != o.step_in_round || round_num != o.round_num ||
            active_helper != o.active_helper || actions_rem != o.actions_rem ||
            mommy_free_used != o.mommy_free_used || ic_pick1 != o.ic_pick1 ||
            phase != o.phase || rooms_mask != o.rooms_mask || chore_deck_sz != o.chore_deck_sz ||
            done_sz != o.done_sz || seen_mission_mask != o.seen_mission_mask ||
            clock_rem != o.clock_rem || clock_shields_sz != o.clock_shields_sz ||
            tool_deck_sz != o.tool_deck_sz || boxed_tools_sz != o.boxed_tools_sz ||
            gremlin_hand_sz != o.gremlin_hand_sz ||
            gremlin_deck_sz != o.gremlin_deck_sz || boxed_slows_sz != o.boxed_slows_sz) return false;
        for (int i = 0; i < 9; ++i) if (room_zones[i] != o.room_zones[i]) return false;
        for (int h = 0; h < 4; ++h) if (helper_pos[h] != o.helper_pos[h] || !(carried[h] == o.carried[h])) return false;
        return chore_row == o.chore_row && ready_tools == o.ready_tools && gremlin_discard == o.gremlin_discard;
    }
};

// STRICT Gremlin Observable State (sees OWN hand; NO chore_deck, tool_deck, boxed_rooms/chores/clocks, seed!)
struct GremObs {
    uint8_t total_chores = 6, gremlin_helper = 0, step_in_round = 0, round_num = 1;
    GremConfig cfg{};
#ifdef GAZ2_ALL4_MODE
    uint8_t gremlin_pos = 4;
    int8_t dt_z2 = -1;
    int8_t dt_ci = -1;
#endif
    uint32_t rooms_mask = 0;
    uint8_t room_zones[9]{};
    uint8_t helper_pos[4]{};
    Vec<uint8_t, 8> carried[4];
#ifdef GAZ2_ALL4_MODE
    Vec<uint8_t, 6> chore_row;
#else
    Vec<uint8_t, 4> chore_row;
#endif
    uint8_t done_sz = 0, clock_rem = 6, clock_shields_sz = 0;
    uint8_t ready_tool_counts[3]{};
    uint8_t boxed_tools_sz = 0;
    Vec<uint8_t, 3> gremlin_hand;
    uint8_t gremlin_deck_sz = 0;
    Vec<uint8_t, 18> gremlin_discard;
    uint8_t boxed_slows_sz = 0;

    bool operator==(const GremObs& o) const noexcept {
        if (total_chores != o.total_chores || !(cfg == o.cfg) || gremlin_helper != o.gremlin_helper ||
#ifdef GAZ2_ALL4_MODE
            gremlin_pos != o.gremlin_pos || dt_z2 != o.dt_z2 || dt_ci != o.dt_ci ||
#endif
            step_in_round != o.step_in_round || round_num != o.round_num ||
            rooms_mask != o.rooms_mask || done_sz != o.done_sz ||
            clock_rem != o.clock_rem || clock_shields_sz != o.clock_shields_sz ||
            boxed_tools_sz != o.boxed_tools_sz ||
            gremlin_deck_sz != o.gremlin_deck_sz || boxed_slows_sz != o.boxed_slows_sz) return false;
        for (int i = 0; i < 9; ++i) if (room_zones[i] != o.room_zones[i]) return false;
        for (int h = 0; h < 4; ++h) if (helper_pos[h] != o.helper_pos[h] || !(carried[h] == o.carried[h])) return false;
        for (int k = 0; k < 3; ++k) if (ready_tool_counts[k] != o.ready_tool_counts[k]) return false;
        return chore_row == o.chore_row && gremlin_hand == o.gremlin_hand && gremlin_discard == o.gremlin_discard;
    }
};

template <typename ObsT>
static uint8_t grem_pos_of(const ObsT& o) noexcept {
#ifdef GAZ2_ALL4_MODE
    return (o.gremlin_helper < 4) ? o.helper_pos[o.gremlin_helper] : o.gremlin_pos;
#else
    return o.helper_pos[o.gremlin_helper];
#endif
}

static void set_grem_pos(GremState& s, uint8_t sl) noexcept {
#ifdef GAZ2_ALL4_MODE
    if (s.gremlin_helper < 4) s.helper_pos[s.gremlin_helper] = sl;
    else s.gremlin_pos = sl;
#else
    s.helper_pos[s.gremlin_helper] = sl;
#endif
}

// ---------------------------------------------------------------------------
// Core Game Mechanics (identical to gremlin_lab.cpp + tool_on_tc & grem_plays)
// ---------------------------------------------------------------------------
static uint8_t ready_tc(const GremState& s, uint8_t k) noexcept {
    uint8_t c = 0;
    for (uint8_t i = 0; i < s.ready_tools.sz; ++i) if (TOOL_KIND_BY_IDX[s.ready_tools.d[i]] == k) ++c;
    return c;
}

static void draw_gremlin_cards(GremState& s) noexcept {
#ifdef GAZ2_ALL4_MODE
    const uint8_t target = static_cast<uint8_t>(std::clamp<int>(s.cfg.grem_hand_size, 2, 3));
    while (s.gremlin_hand.sz < target) {
#else
    while (s.gremlin_hand.sz < 3) {
#endif
        if (s.gremlin_deck.empty()) {
            if (s.gremlin_discard.empty()) break;
            Mulberry32 rng(static_cast<uint32_t>(s.seed + static_cast<uint32_t>(s.total_turns) * 6151u + static_cast<uint32_t>(s.round_num) * 97u + s.gremlin_hand.sz));
            s.gremlin_deck = s.gremlin_discard;
            shuffle_with_mulberry(s.gremlin_deck.d, s.gremlin_deck.sz, rng);
            s.gremlin_discard.clear();
        }
        s.gremlin_hand.push(s.gremlin_deck.pop_front());
    }
}

static void flip_one_tool(GremState& s) noexcept {
    if (s.ready_tools.sz >= 3) return;
    if (s.tool_deck.empty()) {
        if (s.tool_discard.empty()) return;
        Mulberry32 rng(static_cast<uint32_t>(s.seed + static_cast<uint32_t>(s.total_turns) * 4099u + static_cast<uint32_t>(s.round_num) * 257u));
        s.tool_deck = s.tool_discard;
        shuffle_with_mulberry(s.tool_deck.d, s.tool_deck.sz, rng);
        s.tool_discard.clear();
    }
    s.ready_tools.push(s.tool_deck.pop_front());
}

static GremState create_initial(uint8_t total_chores, uint32_t seed, int8_t forced_grem = -1, const GremConfig& cfg_in = GremConfig{}) noexcept {
    Mulberry32 rng(seed);
    GremState s{};
    GremConfig cfg = cfg_in;
    cfg.clock_len = static_cast<uint8_t>(std::clamp<int>(cfg.clock_len, 4, 8));
#ifdef GAZ2_ALL4_MODE
    cfg.start_tools = static_cast<uint8_t>(std::clamp<int>(cfg.start_tools, 0, 3));
    cfg.start_clutter = static_cast<uint8_t>(std::clamp<int>(cfg.start_clutter, 1, 9));
    cfg.chore_row_size = static_cast<uint8_t>(std::clamp<int>(cfg.chore_row_size, 4, 6));
    cfg.grem_hand_size = static_cast<uint8_t>(std::clamp<int>(cfg.grem_hand_size, 2, 3));
#else
    cfg.start_tools = static_cast<uint8_t>(std::clamp<int>(cfg.start_tools, 1, 3));
#endif
    cfg.balagan_limit = static_cast<uint8_t>(std::clamp<int>(cfg.balagan_limit, 3, 7));
#ifdef GAZ2_ALL4_MODE
    cfg.grem_plays = canonical_grem_plays_for(cfg.rhythm);
#else
    if (cfg.rhythm == 3) { cfg.rhythm = 3; cfg.grem_plays = 3; }
    else if (cfg.rhythm == 2) { cfg.grem_plays = static_cast<uint8_t>(std::clamp<int>(cfg.grem_plays, 2, 3)); }
    else { cfg.grem_plays = (cfg.rhythm == 0) ? 3 : 2; }
#endif

    s.seed = seed;
    s.total_chores = total_chores;
    s.cfg = cfg;
    s.total_turns = 1;
#ifdef GAZ2_ALL4_MODE
    if (cfg.rhythm >= 4) {
        s.gremlin_helper = 4;
        for (uint8_t h = 0; h < 4; ++h) s.team_order[h] = h;
        s.gremlin_pos = 4;
    } else {
        s.gremlin_helper = (forced_grem >= 0 && forced_grem < 4)
            ? static_cast<uint8_t>(forced_grem)
            : static_cast<uint8_t>(rng.next_u32() >> 30);
        uint8_t ti = 0;
        for (uint8_t h = 0; h < 4; ++h) if (h != s.gremlin_helper) s.team_order[ti++] = h;
        s.team_order[3] = s.gremlin_helper;
        s.gremlin_pos = 4;
    }
#else
    // Match TS: options.gremlinHelperId ?? SEAT_ORDER[Math.floor(rng() * 4)]
    s.gremlin_helper = (forced_grem >= 0 && forced_grem < 4)
        ? static_cast<uint8_t>(forced_grem)
        : static_cast<uint8_t>(rng.next_u32() >> 30);
    uint8_t ti = 0;
    for (uint8_t h = 0; h < 4; ++h) if (h != s.gremlin_helper) s.team_order[ti++] = h;
#endif

    // 2. Rooms shuffle
    uint8_t sr[12];
    for (uint8_t i = 0; i < 12; ++i) sr[i] = i;
    shuffle_with_mulberry(sr, 12, rng);
    for (int i = 0; i < 9; ++i) s.room_ids[i] = sr[i];
    for (int i = 9; i < 12; ++i) s.boxed_rooms.push(sr[i]);
    uint8_t pmask = 0;
    for (int i = 0; i < 9; ++i) pmask |= 1u << ROOM_ZONES_BY_IDX[s.room_ids[i]];
    for (uint8_t z = 0; z < 4; ++z) {
        if ((pmask & (1u << z)) == 0) {
            for (int j = 0; j < 3; ++j) {
                if (ROOM_ZONES_BY_IDX[s.boxed_rooms.d[j]] == z) {
                    std::swap(s.room_ids[8], s.boxed_rooms.d[j]);
                    break;
                }
            }
            break;
        }
    }
    for (int i = 0; i < 9; ++i) s.room_zones[i] = ROOM_ZONES_BY_IDX[s.room_ids[i]];
#ifdef GAZ2_ALL4_MODE
    s.rooms_mask = 0;
    uint16_t cl_bits = 0;
    switch (cfg.start_clutter) {
        case 1: cl_bits = (1u << 4); break;
        case 2: cl_bits = (1u << 1) | (1u << 7); break;
        case 3: cl_bits = (1u << 1) | (1u << 4) | (1u << 7); break;
        case 4: cl_bits = (1u << 1) | (1u << 3) | (1u << 5) | (1u << 7); break;
        case 5: cl_bits = (1u << 1) | (1u << 3) | (1u << 4) | (1u << 5) | (1u << 7); break;
        case 6: cl_bits = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 6) | (1u << 7) | (1u << 8); break;
        case 7: cl_bits = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 4) | (1u << 6) | (1u << 7) | (1u << 8); break;
        case 8: cl_bits = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 6) | (1u << 7) | (1u << 8); break;
        default: cl_bits = (1u << 9) - 1u; break;
    }
    for (uint8_t sl = 0; sl < 9; ++sl) {
        if (cl_bits & (1u << sl)) s.rooms_mask = set_room_state(s.rooms_mask, sl, ROOM_CLUTTERED);
    }
    if (cfg.rhythm >= 4 && cfg.start_center) {
        for (uint8_t h = 0; h < 4; ++h) s.helper_pos[h] = 4;
    } else if (cfg.rhythm >= 4 && cfg.start_pairs) {
        s.helper_pos[0] = 0; s.helper_pos[1] = 0; // Abba + Nael corner
        s.helper_pos[2] = 8; s.helper_pos[3] = 8; // Mommy + Mekimi opposite corner
    } else if (cfg.rhythm >= 4 && cfg.nael_with_mommy) {
        s.helper_pos[0] = 0; // Abba top-left
        s.helper_pos[1] = 8; // Nael starts with Mommy
        s.helper_pos[2] = 8; // Mommy bottom-right
        s.helper_pos[3] = 6; // Mekimi bottom-left
    } else {
        for (uint8_t h = 0; h < 4; ++h) s.helper_pos[h] = (h == s.gremlin_helper) ? 4 : HELPER_START_SLOTS[h];
    }
#else
    s.rooms_mask = set_room_state(set_room_state(0, 1, ROOM_CLUTTERED), 7, ROOM_CLUTTERED);
    for (uint8_t h = 0; h < 4; ++h) s.helper_pos[h] = (h == s.gremlin_helper) ? 4 : HELPER_START_SLOTS[h];
#endif

    // 4. Separate Tools (matches TS order: Tools -> Slow-Downs -> Chores)
    uint8_t tl[10];
    for (uint8_t i = 0; i < 10; ++i) tl[i] = i;
    shuffle_with_mulberry(tl, 10, rng);
    for (uint8_t i = 0; i < cfg.start_tools; ++i) s.ready_tools.push(tl[i]);
    for (uint8_t i = cfg.start_tools; i < 10; ++i) s.tool_deck.push(tl[i]);

    // 5. Separate Slow-Downs
    uint8_t sl[18];
    for (uint8_t i = 0; i < 18; ++i) sl[i] = static_cast<uint8_t>(10 + i);
    shuffle_with_mulberry(sl, 18, rng);
    for (uint8_t i = 0; i < 18; ++i) s.gremlin_deck.push(sl[i]);
#ifdef GAZ2_ALL4_MODE
    if (!(cfg.r1_grem_skip && cfg.rhythm >= 4)) draw_gremlin_cards(s);
#else
    draw_gremlin_cards(s);
#endif

    // 6. Deal Missions
#ifdef GAZ2_ALL4_MODE
    if (cfg.all_team_chores && total_chores >= 10) {
        uint8_t active[18], err[8];
        uint8_t na = 0, ne = 0;
        for (uint8_t c = 0; c < 18; ++c) {
            if (!CHORE_IS_ERRAND[c]) active[na++] = c;
            else err[ne++] = c;
        }
        shuffle_with_mulberry(err, ne, rng);
        uint8_t n_err_use = static_cast<uint8_t>(std::min<int>(ne, int(total_chores) - int(na)));
        for (uint8_t i = 0; i < n_err_use; ++i) active[na++] = err[i];
        for (uint8_t i = n_err_use; i < ne; ++i) s.boxed_chores.push(err[i]);
        shuffle_with_mulberry(active, na, rng);
        uint8_t deal_row = std::min(cfg.chore_row_size, na);
        for (uint8_t i = 0; i < deal_row; ++i) s.chore_row.push(active[i]);
        for (uint8_t i = deal_row; i < na; ++i) s.chore_deck.push(active[i]);
    } else {
        uint8_t ch[18];
        for (uint8_t i = 0; i < 18; ++i) ch[i] = i;
        shuffle_with_mulberry(ch, 18, rng);
        uint8_t deal_row = std::min(cfg.chore_row_size, total_chores);
        for (uint8_t i = 0; i < deal_row; ++i) s.chore_row.push(ch[i]);
        for (uint8_t i = deal_row; i < total_chores; ++i) s.chore_deck.push(ch[i]);
        for (uint8_t i = total_chores; i < 18; ++i) s.boxed_chores.push(ch[i]);
    }
#else
    uint8_t ch[18];
    for (uint8_t i = 0; i < 18; ++i) ch[i] = i;
    shuffle_with_mulberry(ch, 18, rng);
    for (uint8_t i = 0; i < 4; ++i) s.chore_row.push(ch[i]);
    for (uint8_t i = 4; i < total_chores; ++i) s.chore_deck.push(ch[i]);
    for (uint8_t i = total_chores; i < 18; ++i) s.boxed_chores.push(ch[i]);
#endif

    // 7. Shabbat Clock
    uint8_t afternoon_clocks = static_cast<uint8_t>(cfg.clock_len - 1);
    for (uint8_t i = 0; i < afternoon_clocks; ++i) s.clock_row.push(i);
    s.clock_row.push(SHABBAT_BEGINS_CLOCK_IDX);
    for (uint8_t i = afternoon_clocks; i < 9; ++i) s.boxed_clocks.push(i);

    s.active_helper = s.team_order[0];
    return s;
}

static bool verify_72(const GremState& s, std::string* err = nullptr) {
    auto fail = [&](const char* m) { if (err) *err = m; return false; };
    uint32_t rb = 0;
    for (int i = 0; i < 9; ++i) rb |= 1u << s.room_ids[i];
    for (uint8_t i = 0; i < s.boxed_rooms.sz; ++i) rb |= 1u << s.boxed_rooms.d[i];
    if (rb != (1u << 12) - 1u) return fail("rooms");

    uint32_t cb = 0; int cn = 0;
    auto ac = [&](uint8_t c) { cb |= 1u << c; ++cn; };
    for (uint8_t i = 0; i < s.chore_row.sz; ++i) ac(s.chore_row.d[i]);
    for (uint8_t i = 0; i < s.chore_deck.sz; ++i) ac(s.chore_deck.d[i]);
    for (uint8_t i = 0; i < s.done_chores.sz; ++i) ac(s.done_chores.d[i]);
    for (uint8_t i = 0; i < s.boxed_chores.sz; ++i) ac(s.boxed_chores.d[i]);
    for (int h = 0; h < 4; ++h) for (uint8_t i = 0; i < s.carried[h].sz; ++i) ac(s.carried[h].d[i]);
    if (cn != 18 || cb != (1u << 18) - 1u) return fail("chores");

    uint32_t clkb = 0; int clkn = 0;
    for (uint8_t i = 0; i < s.clock_row.sz; ++i) { clkb |= 1u << s.clock_row.d[i]; ++clkn; }
    for (uint8_t i = 0; i < s.boxed_clocks.sz; ++i) { clkb |= 1u << s.boxed_clocks.d[i]; ++clkn; }
    if (clkn != 10 || clkb != (1u << 10) - 1u) return fail("clocks");

    uint32_t tb = 0; int tn = 0;
    auto at = [&](uint8_t t) { tb |= 1u << t; ++tn; };
    for (uint8_t i = 0; i < s.ready_tools.sz; ++i) at(s.ready_tools.d[i]);
    for (uint8_t i = 0; i < s.tool_deck.sz; ++i) at(s.tool_deck.d[i]);
    for (uint8_t i = 0; i < s.tool_discard.sz; ++i) at(s.tool_discard.d[i]);
    for (uint8_t i = 0; i < s.clock_shields.sz; ++i) at(s.clock_shields.d[i]);
    for (uint8_t i = 0; i < s.boxed_tools.sz; ++i) at(s.boxed_tools.d[i]);
    if (tn != 10 || tb != (1u << 10) - 1u) return fail("tools");

    uint32_t sb = 0; int sn = 0;
    auto asl = [&](uint8_t x) { sb |= 1u << x; ++sn; };
    for (uint8_t i = 0; i < s.gremlin_hand.sz; ++i) asl(static_cast<uint8_t>(s.gremlin_hand.d[i] - 10));
    for (uint8_t i = 0; i < s.gremlin_deck.sz; ++i) asl(static_cast<uint8_t>(s.gremlin_deck.d[i] - 10));
    for (uint8_t i = 0; i < s.gremlin_discard.sz; ++i) asl(static_cast<uint8_t>(s.gremlin_discard.d[i] - 10));
    for (uint8_t i = 0; i < s.boxed_slows.sz; ++i) asl(s.boxed_slows.d[i]);
    if (sn != 18 || sb != (1u << 18) - 1u) return fail("slows");
    return true;
}

static TeamObs to_team_obs(const GremState& s) noexcept {
    TeamObs o{};
    o.total_chores = s.total_chores; o.cfg = s.cfg; o.gremlin_helper = s.gremlin_helper;
#ifdef GAZ2_ALL4_MODE
    o.gremlin_pos = s.gremlin_pos;
    for (int i = 0; i < 4; ++i) o.team_order[i] = s.team_order[i];
#else
    for (int i = 0; i < 3; ++i) o.team_order[i] = s.team_order[i];
#endif
    o.step_in_round = s.step_in_round; o.round_num = s.round_num;
    o.active_helper = s.active_helper; o.actions_rem = s.actions_rem;
    o.mommy_free_used = s.mommy_free_used; o.ic_pick1 = s.ic_pick1; o.phase = s.phase;
    o.rooms_mask = s.rooms_mask;
    std::memcpy(o.room_zones, s.room_zones, 9);
    for (int h = 0; h < 4; ++h) { o.helper_pos[h] = s.helper_pos[h]; o.carried[h] = s.carried[h]; }
    o.chore_row = s.chore_row; o.chore_deck_sz = s.chore_deck.sz; o.done_sz = s.done_chores.sz;
    uint32_t seen = s.done_mask;
    for (uint8_t i = 0; i < s.chore_row.sz; ++i) seen |= 1u << s.chore_row.d[i];
    for (int h = 0; h < 4; ++h) for (uint8_t i = 0; i < s.carried[h].sz; ++i) seen |= 1u << s.carried[h].d[i];
    o.seen_mission_mask = seen;
    o.clock_rem = s.clock_rem(); o.clock_shields_sz = s.clock_shields.sz;
    o.ready_tools = s.ready_tools; o.tool_deck_sz = s.tool_deck.sz; o.boxed_tools_sz = s.boxed_tools.sz;
    o.gremlin_hand_sz = s.gremlin_hand.sz; o.gremlin_deck_sz = s.gremlin_deck.sz;
    o.gremlin_discard = s.gremlin_discard; o.boxed_slows_sz = s.boxed_slows.sz;
    return o;
}

static GremObs to_grem_obs(const GremState& s) noexcept {
    GremObs o{};
    o.total_chores = s.total_chores; o.cfg = s.cfg; o.gremlin_helper = s.gremlin_helper;
#ifdef GAZ2_ALL4_MODE
    o.gremlin_pos = s.gremlin_pos;
    o.dt_z2 = s.dt_z2;
    o.dt_ci = s.dt_ci;
#endif
    o.step_in_round = s.step_in_round; o.round_num = s.round_num;
    o.rooms_mask = s.rooms_mask;
    std::memcpy(o.room_zones, s.room_zones, 9);
    for (int h = 0; h < 4; ++h) { o.helper_pos[h] = s.helper_pos[h]; o.carried[h] = s.carried[h]; }
    o.chore_row = s.chore_row; o.done_sz = s.done_chores.sz;
    o.clock_rem = s.clock_rem(); o.clock_shields_sz = s.clock_shields.sz;
    for (uint8_t k = 0; k < 3; ++k) o.ready_tool_counts[k] = ready_tc(s, k);
    o.boxed_tools_sz = s.boxed_tools.sz;
    o.gremlin_hand = s.gremlin_hand; o.gremlin_deck_sz = s.gremlin_deck.sz;
    o.gremlin_discard = s.gremlin_discard; o.boxed_slows_sz = s.boxed_slows.sz;
    return o;
}

static GremState det_from_team(const TeamObs& o, FastRng& rng) noexcept {
    GremState s{};
    s.seed = rng.next_u32() | 1u;
    s.total_chores = o.total_chores; s.cfg = o.cfg; s.gremlin_helper = o.gremlin_helper;
#ifdef GAZ2_ALL4_MODE
    s.gremlin_pos = o.gremlin_pos;
    for (int i = 0; i < 4; ++i) s.team_order[i] = o.team_order[i];
#else
    for (int i = 0; i < 3; ++i) s.team_order[i] = o.team_order[i];
#endif
    s.step_in_round = o.step_in_round; s.round_num = o.round_num;
    s.active_helper = o.active_helper; s.actions_rem = o.actions_rem;
    s.mommy_free_used = o.mommy_free_used; s.ic_pick1 = o.ic_pick1; s.phase = o.phase;
    s.rooms_mask = o.rooms_mask;
    std::memcpy(s.room_zones, o.room_zones, 9);
    for (int h = 0; h < 4; ++h) { s.helper_pos[h] = o.helper_pos[h]; s.carried[h] = o.carried[h]; }
    s.chore_row = o.chore_row;
#ifdef GAZ2_ALL4_MODE
    if (o.cfg.all_team_chores) {
        uint8_t u_tc[10], n_tc = 0, u_err[8], n_err = 0;
        for (uint8_t c = 0; c < 18; ++c) {
            if ((o.seen_mission_mask & (1u << c)) != 0) continue;
            if (CHORE_IS_ERRAND[c]) u_err[n_err++] = c;
            else u_tc[n_tc++] = c;
        }
        rng.shuffle(u_tc, n_tc);
        rng.shuffle(u_err, n_err);
        uint8_t deck_pool[18], n_dp = 0;
        for (uint8_t i = 0; i < n_tc; ++i) deck_pool[n_dp++] = u_tc[i];
        uint8_t n_err_deck = static_cast<uint8_t>(std::min<int>(n_err, std::max(0, int(o.chore_deck_sz) - int(n_tc))));
        for (uint8_t i = 0; i < n_err_deck; ++i) deck_pool[n_dp++] = u_err[i];
        rng.shuffle(deck_pool, n_dp);
        for (uint8_t i = 0; i < n_dp; ++i) s.chore_deck.push(deck_pool[i]);
        for (uint8_t i = n_err_deck; i < n_err; ++i) s.boxed_chores.push(u_err[i]);
    } else {
        uint8_t uc[18], n = 0;
        for (uint8_t c = 0; c < 18; ++c) if ((o.seen_mission_mask & (1u << c)) == 0) uc[n++] = c;
        rng.shuffle(uc, n);
        for (uint8_t i = 0; i < o.chore_deck_sz && i < n; ++i) s.chore_deck.push(uc[i]);
        for (uint8_t i = o.chore_deck_sz; i < n; ++i) s.boxed_chores.push(uc[i]);
    }
#else
    uint8_t uc[18], n = 0;
    for (uint8_t c = 0; c < 18; ++c) if ((o.seen_mission_mask & (1u << c)) == 0) uc[n++] = c;
    rng.shuffle(uc, n);
    for (uint8_t i = 0; i < o.chore_deck_sz && i < n; ++i) s.chore_deck.push(uc[i]);
    for (uint8_t i = o.chore_deck_sz; i < n; ++i) s.boxed_chores.push(uc[i]);
#endif
    for (uint8_t i = 0; i < o.done_sz; ++i) s.done_chores.push(i);

    uint8_t afternoon_clocks = static_cast<uint8_t>(o.cfg.clock_len - 1);
    for (uint8_t i = 0; i < afternoon_clocks; ++i) s.clock_row.push(i);
    s.clock_row.push(SHABBAT_BEGINS_CLOCK_IDX);
    for (uint8_t i = afternoon_clocks; i < 9; ++i) s.boxed_clocks.push(i);
    s.clock_flipped = static_cast<uint8_t>(o.cfg.clock_len - o.clock_rem);

    s.ready_tools = o.ready_tools;
    uint16_t used_t = 0;
    for (uint8_t i = 0; i < o.ready_tools.sz; ++i) used_t |= 1u << o.ready_tools.d[i];
    for (uint8_t t = 7; t <= 9; ++t) {
        if (used_t & (1u << t)) continue;
        if (s.clock_shields.sz < o.clock_shields_sz) { s.clock_shields.push(t); used_t |= 1u << t; }
        else if (s.boxed_tools.sz < o.boxed_tools_sz) { s.boxed_tools.push(t); used_t |= 1u << t; }
    }
    uint8_t ut[10], nt = 0;
    for (uint8_t t = 0; t < 10; ++t) if ((used_t & (1u << t)) == 0) ut[nt++] = t;
    rng.shuffle(ut, nt);
    for (uint8_t i = 0; i < o.tool_deck_sz && i < nt; ++i) s.tool_deck.push(ut[i]);
    for (uint8_t i = o.tool_deck_sz; i < nt; ++i) s.tool_discard.push(ut[i]);

    s.gremlin_discard = o.gremlin_discard;
    uint32_t disc_m = 0;
    for (uint8_t i = 0; i < o.gremlin_discard.sz; ++i) disc_m |= 1u << (o.gremlin_discard.d[i] - 10);
    if (o.boxed_slows_sz > 0) { s.boxed_slows.push(TIME_FLIES_SLOW_IDX); disc_m |= 1u << TIME_FLIES_SLOW_IDX; }
    uint8_t us[18], ns = 0;
    for (uint8_t i = 0; i < 18; ++i) if ((disc_m & (1u << i)) == 0) us[ns++] = static_cast<uint8_t>(10 + i);
    rng.shuffle(us, ns);
    for (uint8_t i = 0; i < o.gremlin_hand_sz && i < ns; ++i) s.gremlin_hand.push(us[i]);
    for (uint8_t i = o.gremlin_hand_sz; i < ns; ++i) s.gremlin_deck.push(us[i]);
    return s;
}

static GremState det_from_grem(const GremObs& o, FastRng& rng) noexcept {
    GremState s{};
    s.seed = rng.next_u32() | 1u;
    s.total_chores = o.total_chores; s.cfg = o.cfg; s.gremlin_helper = o.gremlin_helper;
#ifdef GAZ2_ALL4_MODE
    s.gremlin_pos = o.gremlin_pos;
    s.dt_z2 = o.dt_z2;
    s.dt_ci = o.dt_ci;
#endif
    s.step_in_round = o.step_in_round; s.round_num = o.round_num;
    s.phase = GPhase::GREMLIN_TURN; s.rooms_mask = o.rooms_mask;
    std::memcpy(s.room_zones, o.room_zones, 9);
    uint8_t ti = 0;
    for (uint8_t h = 0; h < 4; ++h) {
        s.helper_pos[h] = o.helper_pos[h];
        s.carried[h] = o.carried[h];
        if (h != s.gremlin_helper) s.team_order[ti++] = h;
    }
    s.active_helper = s.team_order[0];
    s.chore_row = o.chore_row;

    // Sample unseen missions into chore_deck + boxed_chores strictly from GremObs
    uint32_t seen_m = 0;
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) seen_m |= 1u << o.chore_row.d[i];
    for (int h = 0; h < 4; ++h) for (uint8_t i = 0; i < o.carried[h].sz; ++i) seen_m |= 1u << o.carried[h].d[i];
#ifdef GAZ2_ALL4_MODE
    if (o.cfg.all_team_chores) {
        uint8_t u_tc[10], n_tc = 0, u_err[8], n_err = 0;
        for (uint8_t c = 0; c < 18; ++c) {
            if ((seen_m & (1u << c)) != 0) continue;
            if (CHORE_IS_ERRAND[c]) u_err[n_err++] = c;
            else u_tc[n_tc++] = c;
        }
        rng.shuffle(u_err, n_err);
        uint8_t n_box = static_cast<uint8_t>(std::min<int>(n_err, std::max(0, 18 - int(o.total_chores))));
        for (uint8_t i = 0; i < n_box; ++i) s.boxed_chores.push(u_err[i]);
        uint8_t active_u[18], na = 0;
        for (uint8_t i = 0; i < n_tc; ++i) active_u[na++] = u_tc[i];
        for (uint8_t i = n_box; i < n_err; ++i) active_u[na++] = u_err[i];
        rng.shuffle(active_u, na);
        uint8_t p = 0;
        for (uint8_t i = 0; i < o.done_sz && p < na; ++i) s.done_chores.push(active_u[p++]);
        while (p < na) s.chore_deck.push(active_u[p++]);
    } else {
        uint8_t uc[18], nc = 0;
        for (uint8_t c = 0; c < 18; ++c) if ((seen_m & (1u << c)) == 0) uc[nc++] = c;
        rng.shuffle(uc, nc);
        uint8_t carried_cnt = 0;
        for (int h = 0; h < 4; ++h) if (h != s.gremlin_helper) carried_cnt = static_cast<uint8_t>(carried_cnt + o.carried[h].sz);
        int rem_in_deck = static_cast<int>(o.total_chores) - static_cast<int>(o.done_sz) - static_cast<int>(o.chore_row.sz) - static_cast<int>(carried_cnt);
        if (rem_in_deck < 0) rem_in_deck = 0;
        uint8_t p = 0;
        for (uint8_t i = 0; i < o.done_sz && p < nc; ++i) s.done_chores.push(uc[p++]);
        for (int i = 0; i < rem_in_deck && p < nc; ++i) s.chore_deck.push(uc[p++]);
        while (p < nc) s.boxed_chores.push(uc[p++]);
    }
#else
    uint8_t uc[18], nc = 0;
    for (uint8_t c = 0; c < 18; ++c) if ((seen_m & (1u << c)) == 0) uc[nc++] = c;
    rng.shuffle(uc, nc);
    uint8_t carried_cnt = 0;
    for (int h = 0; h < 4; ++h) if (h != s.gremlin_helper) carried_cnt = static_cast<uint8_t>(carried_cnt + o.carried[h].sz);
    int rem_in_deck = static_cast<int>(o.total_chores) - static_cast<int>(o.done_sz) - static_cast<int>(o.chore_row.sz) - static_cast<int>(carried_cnt);
    if (rem_in_deck < 0) rem_in_deck = 0;
    uint8_t p = 0;
    for (uint8_t i = 0; i < o.done_sz && p < nc; ++i) s.done_chores.push(uc[p++]);
    for (int i = 0; i < rem_in_deck && p < nc; ++i) s.chore_deck.push(uc[p++]);
    while (p < nc) s.boxed_chores.push(uc[p++]);
#endif

    uint8_t afternoon_clocks = static_cast<uint8_t>(o.cfg.clock_len - 1);
    for (uint8_t i = 0; i < afternoon_clocks; ++i) s.clock_row.push(i);
    s.clock_row.push(SHABBAT_BEGINS_CLOCK_IDX);
    for (uint8_t i = afternoon_clocks; i < 9; ++i) s.boxed_clocks.push(i);
    s.clock_flipped = static_cast<uint8_t>(o.cfg.clock_len - o.clock_rem);

    uint8_t kbase[3] = {0, 4, 7};
    uint16_t used_t = 0;
    for (uint8_t k = 0; k < 3; ++k) {
        for (uint8_t c = 0; c < o.ready_tool_counts[k]; ++c) {
            uint8_t id = static_cast<uint8_t>(kbase[k] + c);
            s.ready_tools.push(id);
            used_t |= 1u << id;
        }
    }
    for (uint8_t t = 7; t <= 9; ++t) {
        if (used_t & (1u << t)) continue;
        if (s.clock_shields.sz < o.clock_shields_sz) { s.clock_shields.push(t); used_t |= 1u << t; }
        else if (s.boxed_tools.sz < o.boxed_tools_sz) { s.boxed_tools.push(t); used_t |= 1u << t; }
    }
    uint8_t ut[10], nt = 0;
    for (uint8_t t = 0; t < 10; ++t) if ((used_t & (1u << t)) == 0) ut[nt++] = t;
    rng.shuffle(ut, nt);
    for (uint8_t i = 0; i < nt; ++i) s.tool_deck.push(ut[i]);

    s.gremlin_hand = o.gremlin_hand;
    s.gremlin_discard = o.gremlin_discard;
    uint32_t used_s = 0;
    for (uint8_t i = 0; i < s.gremlin_hand.sz; ++i) used_s |= 1u << (s.gremlin_hand.d[i] - 10);
    for (uint8_t i = 0; i < s.gremlin_discard.sz; ++i) used_s |= 1u << (s.gremlin_discard.d[i] - 10);
    if (o.boxed_slows_sz > 0) { s.boxed_slows.push(TIME_FLIES_SLOW_IDX); used_s |= 1u << TIME_FLIES_SLOW_IDX; }
    uint8_t us[18], ns = 0;
    for (uint8_t i = 0; i < 18; ++i) if ((used_s & (1u << i)) == 0) us[ns++] = static_cast<uint8_t>(10 + i);
    rng.shuffle(us, ns);
    for (uint8_t i = 0; i < ns; ++i) s.gremlin_deck.push(us[i]);
    return s;
}

static void get_team_actions(const GremState& s, const TeamCanon& canon, Vec<uint8_t, 40>& out, Mask73* mask = nullptr) noexcept {
    out.clear();
    if (mask) mask->clear();
    auto push = [&](uint8_t a) { if (mask) mask->set(a); out.push(a); };
    if (s.phase == GPhase::TEAM_IC2) {
        push(TA_IC_OK);
        for (uint8_t r = static_cast<uint8_t>(s.ic_pick1 + 1); r < 9; ++r) {
            if (get_room_state(s.rooms_mask, r) == ROOM_CLUTTERED) push(static_cast<uint8_t>(TA_IC + r));
        }
        return;
    }
    if (s.phase != GPhase::TEAM_TURN) return;
    uint8_t act = s.active_helper, sl = s.helper_pos[act], rz = s.room_zones[sl];
    uint8_t rst = get_room_state(s.rooms_mask, sl);
    bool has_ap = s.actions_rem > 0;
    bool mf = (act == HELPER_MOMMY && !s.mommy_free_used);
    bool mate = false;
    for (uint8_t h = 0; h < 4; ++h) if (h != act && h != s.gremlin_helper && s.helper_pos[h] == sl) mate = true;
    bool nael_here = (s.gremlin_helper != HELPER_NAEL && s.helper_pos[HELPER_NAEL] == sl && rst == ROOM_CLUTTERED && mate);

    if (has_ap) {
        for (uint8_t dst = 0; dst < 9; ++dst) {
            if (dst == sl || static_cast<int8_t>(dst) == canon.prev_move) continue;
            if (act == HELPER_MEKIMI || (ORTHO_NEIGHBOR_MASKS[sl] & (1u << dst))) push(static_cast<uint8_t>(TA_MOVE + dst));
        }
        if (!canon.did_ho) {
            if (rst == ROOM_CLUTTERED || (rst == ROOM_BLOCKED && (mate || act == HELPER_ABBA))) push(TA_TIDY);
            if (mate && (rst == ROOM_CLEAR || nael_here)) {
                for (uint8_t i = 0; i < s.chore_row.sz; ++i) {
                    if (!CHORE_IS_ERRAND[s.chore_row.d[i]] && CHORE_START_ZONE[s.chore_row.d[i]] == rz) { push(TA_TEAM); break; }
                }
            }
            if (ready_tc(s, TOOL_ICE_COFFEE) > 0) {
                for (uint8_t r = 0; r < 9; ++r) if (get_room_state(s.rooms_mask, r) == ROOM_CLUTTERED) push(static_cast<uint8_t>(TA_IC + r));
            }
            if (ready_tc(s, TOOL_SNACK_SUMMONS) > 0) {
                for (uint8_t h = 0; h < 4; ++h) if (h != act && h != s.gremlin_helper && s.helper_pos[h] != sl) push(static_cast<uint8_t>(TA_SNACK + h));
            }
            if (ready_tc(s, TOOL_EARLY_PREP) > 0 && s.clock_shields.sz < s.clock_rem()) push(TA_AVIEL);
            if (s.cfg.allow_lure && s.gremlin_helper < 4 && s.helper_pos[s.gremlin_helper] == sl) {
                for (uint8_t dst = 0; dst < 9; ++dst) {
                    if (dst != sl && get_room_state(s.rooms_mask, dst) == ROOM_CLEAR) push(static_cast<uint8_t>(TA_LURE + dst));
                }
            }
        }
    }
    if ((has_ap || mf) && (rst == ROOM_CLEAR || (rst == ROOM_CLUTTERED && act == HELPER_MOMMY))) {
        if (!canon.did_ho) {
            uint8_t ezm = 0;
            for (uint8_t i = 0; i < s.chore_row.sz; ++i) {
                uint8_t c = s.chore_row.d[i];
                if (CHORE_IS_ERRAND[c] && CHORE_START_ZONE[c] == rz) {
                    uint8_t ez = static_cast<uint8_t>(CHORE_END_ZONE[c]);
                    if ((ezm & (1u << ez)) == 0) { ezm |= 1u << ez; push(static_cast<uint8_t>(TA_PU + ez)); }
                }
            }
        }
        for (uint8_t i = 0; i < s.carried[act].sz; ++i) {
            if (CHORE_END_ZONE[s.carried[act].d[i]] == static_cast<int8_t>(rz)) { push(TA_DEL); break; }
        }
    }
    if (mate) {
        for (uint8_t h = 0; h < 4; ++h) {
            if (h == act || h == s.gremlin_helper || s.helper_pos[h] != sl) continue;
            uint8_t ezm = 0;
            for (uint8_t i = 0; i < s.carried[h].sz; ++i) ezm |= 1u << CHORE_END_ZONE[s.carried[h].d[i]];
            for (uint8_t ez = 0; ez < 4; ++ez) {
                int8_t code = static_cast<int8_t>((h << 2) | ez);
                if ((ezm & (1u << ez)) && code >= canon.last_ho) push(static_cast<uint8_t>(TA_TAKE + code));
            }
        }
        uint8_t aez = 0;
        for (uint8_t i = 0; i < s.carried[act].sz; ++i) aez |= 1u << CHORE_END_ZONE[s.carried[act].d[i]];
        for (uint8_t h = 0; h < 4; ++h) {
            if (h == act || h == s.gremlin_helper || s.helper_pos[h] != sl) continue;
            for (uint8_t ez = 0; ez < 4; ++ez) {
                int8_t code = static_cast<int8_t>(16 | (h << 2) | ez);
                if ((aez & (1u << ez)) && code >= canon.last_ho) push(static_cast<uint8_t>(TA_GIVE + ((h << 2) | ez)));
            }
        }
    }
    push(TA_END);
}

static bool trigger_clock(GremState& s) noexcept {
    if (!s.clock_shields.empty()) {
        uint8_t sh = s.clock_shields.pop_front();
        if (s.cfg.box_aviel) s.boxed_tools.push(sh);
        else s.tool_discard.push(sh);
        return false;
    }
    if (s.clock_flipped < s.clock_row.sz) {
        uint8_t cid = s.clock_row.d[s.clock_flipped++];
        if (clock_is_shabbat_begins(cid)) {
            s.phase = GPhase::GREMLIN_WIN;
            s.loss = GLoss::SHABBAT_CLOCK;
            return true;
        }
    }
    return false;
}

static void advance_turn(GremState& s, TeamCanon& canon) noexcept {
    canon.reset();
    ++s.step_in_round;
    uint8_t spr = steps_per_round_for(s.cfg, s.round_num);
    if (s.step_in_round >= spr) {
        if (trigger_clock(s)) return;
        if (count_blocked_rooms(s.rooms_mask) >= s.cfg.balagan_limit) {
            s.phase = GPhase::GREMLIN_WIN;
            s.loss = GLoss::TOTAL_BALAGAN;
            return;
        }
        ++s.round_num;
        s.step_in_round = 0;
#ifdef GAZ2_ALL4_MODE
        if (s.cfg.r1_grem_skip && s.cfg.rhythm >= 4 && s.round_num == 2 && s.gremlin_hand.empty()) {
            draw_gremlin_cards(s);
        }
#endif
    }
    ++s.total_turns;
    if (is_grem_step(s.cfg, s.step_in_round, s.round_num)) {
        s.phase = GPhase::GREMLIN_TURN;
    } else {
        uint8_t ti = team_idx_for_step(s.cfg, s.step_in_round, s.round_num);
        s.active_helper = s.team_order[ti];
        s.actions_rem = 2;
        s.mommy_free_used = false;
        s.phase = GPhase::TEAM_TURN;
    }
}

static void finish_team_step(GremState& s, TeamCanon& canon, bool allow_ap0_handoff = false) noexcept {
#ifdef GAZ2_ALL4_MODE
    while (s.chore_row.sz < s.cfg.chore_row_size && !s.chore_deck.empty()) s.chore_row.push(s.chore_deck.pop_front());
#else
    while (s.chore_row.sz < 4 && !s.chore_deck.empty()) s.chore_row.push(s.chore_deck.pop_front());
#endif
    if (s.done_chores.sz >= s.total_chores) { s.phase = GPhase::TEAM_WIN; return; }
    s.phase = GPhase::TEAM_TURN;
    s.ic_pick1 = -1;
    if (s.actions_rem == 0) {
        uint8_t act = s.active_helper, sl = s.helper_pos[act];
        bool mf = (act == HELPER_MOMMY && !s.mommy_free_used && get_room_state(s.rooms_mask, sl) != ROOM_BLOCKED);
        if (mf) {
            uint8_t rz = s.room_zones[sl];
            for (uint8_t i = 0; i < s.chore_row.sz; ++i) {
                if (CHORE_IS_ERRAND[s.chore_row.d[i]] && CHORE_START_ZONE[s.chore_row.d[i]] == rz) return;
            }
            for (uint8_t i = 0; i < s.carried[act].sz; ++i) {
                if (CHORE_END_ZONE[s.carried[act].d[i]] == static_cast<int8_t>(rz)) return;
            }
        }
        if (allow_ap0_handoff) {
            for (uint8_t h = 0; h < 4; ++h) {
                if (h == act || h == s.gremlin_helper || s.helper_pos[h] != sl) continue;
                if (!s.carried[act].empty() || !s.carried[h].empty()) return;
            }
        }
        advance_turn(s, canon);
    }
}

static bool apply_team_action(GremState& s, TeamCanon& canon, uint8_t a, bool allow_ap0_handoff = false) noexcept {
    if (s.phase == GPhase::TEAM_IC2) {
        uint8_t tid = 255;
        for (uint8_t i = 0; i < s.ready_tools.sz; ++i) if (TOOL_KIND_BY_IDX[s.ready_tools.d[i]] == TOOL_ICE_COFFEE) { tid = s.ready_tools.d[i]; break; }
        if (tid == 255) return false;
        if (a >= TA_IC && a < TA_IC + 9) {
            uint8_t r2 = static_cast<uint8_t>(a - TA_IC);
            if (get_room_state(s.rooms_mask, r2) != ROOM_CLUTTERED) return false;
            s.rooms_mask = set_room_state(s.rooms_mask, r2, ROOM_CLEAR);
        } else if (a != TA_IC_OK) return false;
        s.rooms_mask = set_room_state(s.rooms_mask, static_cast<uint8_t>(s.ic_pick1), ROOM_CLEAR);
        s.ready_tools.erase_first(tid);
        s.tool_discard.push(tid);
        ++s.ice_coffee_uses;
        --s.actions_rem; canon.prev_move = -1;
        finish_team_step(s, canon, allow_ap0_handoff);
        return true;
    }
    if (s.phase != GPhase::TEAM_TURN) return false;
    uint8_t act = s.active_helper, sl = s.helper_pos[act], rz = s.room_zones[sl];
    uint8_t rst = get_room_state(s.rooms_mask, sl);
    if (a < 9) {
        if (s.actions_rem == 0) return false;
        if (act == HELPER_MEKIMI && (ORTHO_NEIGHBOR_MASKS[sl] & (1u << a)) == 0u) ++s.mekimi_turbo_crawls;
        canon.prev_move = static_cast<int8_t>(sl); canon.reset_ho();
        s.helper_pos[act] = a; --s.actions_rem;
        finish_team_step(s, canon, allow_ap0_handoff); return true;
    }
    if (a >= TA_IC && a < TA_IC + 9) {
        uint8_t r1 = static_cast<uint8_t>(a - TA_IC);
        bool hi = false;
        for (uint8_t r2 = static_cast<uint8_t>(r1 + 1); r2 < 9; ++r2) if (get_room_state(s.rooms_mask, r2) == ROOM_CLUTTERED) { hi = true; break; }
        if (!hi) {
            uint8_t tid = 255;
            for (uint8_t i = 0; i < s.ready_tools.sz; ++i) if (TOOL_KIND_BY_IDX[s.ready_tools.d[i]] == TOOL_ICE_COFFEE) { tid = s.ready_tools.d[i]; break; }
            if (tid == 255) return false;
            s.rooms_mask = set_room_state(s.rooms_mask, r1, ROOM_CLEAR);
            s.ready_tools.erase_first(tid); s.tool_discard.push(tid);
            ++s.ice_coffee_uses;
            --s.actions_rem; canon.prev_move = -1; finish_team_step(s, canon, allow_ap0_handoff); return true;
        }
        s.ic_pick1 = static_cast<int8_t>(r1); s.phase = GPhase::TEAM_IC2; return true;
    }
    if (a == TA_TIDY) {
        if (rst == ROOM_BLOCKED && act == HELPER_ABBA) {
            bool solo = true;
            for (uint8_t h = 0; h < 4; ++h) {
                if (h != HELPER_ABBA && h != s.gremlin_helper && s.helper_pos[h] == sl) { solo = false; break; }
            }
            if (solo) ++s.abba_solo_cleanups;
        }
        s.rooms_mask = set_room_state(s.rooms_mask, sl, ROOM_CLEAR);
        --s.actions_rem; canon.prev_move = -1; finish_team_step(s, canon, allow_ap0_handoff); return true;
    }
    if (a == TA_TEAM) {
        int8_t ch = -1;
        for (uint8_t i = 0; i < s.chore_row.sz; ++i) if (!CHORE_IS_ERRAND[s.chore_row.d[i]] && CHORE_START_ZONE[s.chore_row.d[i]] == rz) { ch = s.chore_row.d[i]; break; }
        if (ch < 0) return false;
        if (rst == ROOM_CLUTTERED && s.gremlin_helper != HELPER_NAEL && s.helper_pos[HELPER_NAEL] == sl) {
            ++s.nael_learning_towers;
        }
        s.chore_row.erase_first(static_cast<uint8_t>(ch));
        s.done_chores.push(static_cast<uint8_t>(ch)); s.done_mask |= 1u << ch;
        if (s.cfg.tool_on_team_chore) flip_one_tool(s);
        --s.actions_rem; canon.prev_move = -1; finish_team_step(s, canon, allow_ap0_handoff); return true;
    }
    if (a >= TA_PU && a < TA_PU + 4) {
        uint8_t ez = static_cast<uint8_t>(a - TA_PU);
        bool mf = (act == HELPER_MOMMY && !s.mommy_free_used);
        int8_t ch = -1;
        for (uint8_t i = 0; i < s.chore_row.sz; ++i) {
            uint8_t c = s.chore_row.d[i];
            if (CHORE_IS_ERRAND[c] && CHORE_START_ZONE[c] == rz && CHORE_END_ZONE[c] == static_cast<int8_t>(ez)) { ch = c; break; }
        }
        if (ch < 0) return false;
        s.chore_row.erase_first(static_cast<uint8_t>(ch)); s.carried[act].push(static_cast<uint8_t>(ch));
        if (mf) { s.mommy_free_used = true; ++s.mommy_free_errands; } else --s.actions_rem;
        if (act == HELPER_MOMMY && rst == ROOM_CLUTTERED) ++s.mommy_cluttered_errands;
        canon.prev_move = -1; finish_team_step(s, canon, allow_ap0_handoff); return true;
    }
    if (a == TA_DEL) {
        bool mf = (act == HELPER_MOMMY && !s.mommy_free_used);
        int8_t ch = -1;
        for (uint8_t i = 0; i < s.carried[act].sz; ++i) if (CHORE_END_ZONE[s.carried[act].d[i]] == static_cast<int8_t>(rz)) { ch = s.carried[act].d[i]; break; }
        if (ch < 0) return false;
        s.carried[act].erase_first(static_cast<uint8_t>(ch));
        s.done_chores.push(static_cast<uint8_t>(ch)); s.done_mask |= 1u << ch;
        if (mf) { s.mommy_free_used = true; ++s.mommy_free_errands; } else --s.actions_rem;
        if (act == HELPER_MOMMY && rst == ROOM_CLUTTERED) ++s.mommy_cluttered_errands;
        canon.prev_move = -1; finish_team_step(s, canon, allow_ap0_handoff); return true;
    }
    if (a >= TA_SNACK && a < TA_SNACK + 4) {
        uint8_t mate = static_cast<uint8_t>(a - TA_SNACK);
        uint8_t tid = 255;
        for (uint8_t i = 0; i < s.ready_tools.sz; ++i) if (TOOL_KIND_BY_IDX[s.ready_tools.d[i]] == TOOL_SNACK_SUMMONS) { tid = s.ready_tools.d[i]; break; }
        if (tid == 255 || mate == act || mate == s.gremlin_helper) return false;
        s.helper_pos[mate] = sl; s.ready_tools.erase_first(tid); s.tool_discard.push(tid);
        ++s.snack_summons_uses;
        --s.actions_rem; canon.prev_move = -1; canon.reset_ho(); finish_team_step(s, canon, allow_ap0_handoff); return true;
    }
    if (a == TA_AVIEL) {
        uint8_t tid = 255;
        for (uint8_t i = 0; i < s.ready_tools.sz; ++i) if (TOOL_KIND_BY_IDX[s.ready_tools.d[i]] == TOOL_EARLY_PREP) { tid = s.ready_tools.d[i]; break; }
        if (tid == 255 || s.clock_shields.sz >= s.clock_rem()) return false;
        s.ready_tools.erase_first(tid); s.clock_shields.push(tid);
        ++s.aviel_uses;
        --s.actions_rem; canon.prev_move = -1; finish_team_step(s, canon, allow_ap0_handoff); return true;
    }
    if (a == TA_END) { advance_turn(s, canon); return true; }
    if (a >= TA_LURE && a < TA_LURE + 9) {
        if (!s.cfg.allow_lure || s.gremlin_helper >= 4) return false;
        uint8_t dst = static_cast<uint8_t>(a - TA_LURE);
        if (s.helper_pos[s.gremlin_helper] != sl || get_room_state(s.rooms_mask, dst) != ROOM_CLEAR) return false;
        s.helper_pos[s.gremlin_helper] = dst; ++s.lures_used;
        --s.actions_rem; canon.prev_move = -1; finish_team_step(s, canon, allow_ap0_handoff); return true;
    }
    if (a >= TA_GIVE && a < TA_TAKE) {
        uint8_t c16 = static_cast<uint8_t>(a - TA_GIVE);
        uint8_t mate = c16 >> 2, ez = c16 & 3;
        int8_t ch = -1;
        for (uint8_t i = 0; i < s.carried[act].sz; ++i) if (CHORE_END_ZONE[s.carried[act].d[i]] == static_cast<int8_t>(ez)) { ch = s.carried[act].d[i]; break; }
        if (ch < 0) return false;
        s.carried[act].erase_first(static_cast<uint8_t>(ch)); s.carried[mate].push(static_cast<uint8_t>(ch));
        ++s.handoffs_used;
        canon.prev_move = -1; canon.did_ho = true; canon.last_ho = static_cast<int8_t>(16 | c16);
        finish_team_step(s, canon, allow_ap0_handoff); return true;
    }
    if (a >= TA_TAKE && a < TEAM_ACTS) {
        uint8_t c16 = static_cast<uint8_t>(a - TA_TAKE);
        uint8_t mate = c16 >> 2, ez = c16 & 3;
        int8_t ch = -1;
        for (uint8_t i = 0; i < s.carried[mate].sz; ++i) if (CHORE_END_ZONE[s.carried[mate].d[i]] == static_cast<int8_t>(ez)) { ch = s.carried[mate].d[i]; break; }
        if (ch < 0) return false;
        s.carried[mate].erase_first(static_cast<uint8_t>(ch)); s.carried[act].push(static_cast<uint8_t>(ch));
        ++s.handoffs_used;
        canon.prev_move = -1; canon.did_ho = true; canon.last_ho = static_cast<int8_t>(c16);
        finish_team_step(s, canon, allow_ap0_handoff); return true;
    }
    return false;
}

static void hit_slot_as_gremlin(GremState& s, uint8_t sl) noexcept {
    uint8_t cur = get_room_state(s.rooms_mask, sl);
    if (cur == ROOM_CLEAR) s.rooms_mask = set_room_state(s.rooms_mask, sl, ROOM_CLUTTERED);
    else if (cur == ROOM_CLUTTERED) {
        if (s.gremlin_helper != HELPER_ABBA && s.helper_pos[HELPER_ABBA] == sl) { ++s.abba_guards; return; }
        s.rooms_mask = set_room_state(s.rooms_mask, sl, ROOM_BLOCKED);
    }
}

static void hit_zone_auto(GremState& s, uint8_t z) noexcept {
    int8_t fc = -1, fclr = -1;
    for (uint8_t sl = 0; sl < 9; ++sl) {
        if (s.room_zones[sl] != z) continue;
        uint8_t st = get_room_state(s.rooms_mask, sl);
        if (st == ROOM_CLUTTERED && fc < 0) fc = static_cast<int8_t>(sl);
        if (st == ROOM_CLEAR && fclr < 0) fclr = static_cast<int8_t>(sl);
    }
    int8_t t = (fc >= 0) ? fc : fclr;
    if (t >= 0) hit_slot_as_gremlin(s, static_cast<uint8_t>(t));
}

static void get_grem_actions(const GremState& s, Vec<uint8_t, 27>& out) noexcept {
    out.clear();
    if (s.phase != GPhase::GREMLIN_TURN) return;
#ifdef GAZ2_ALL4_MODE
    if (s.dt_z2 >= 0) {
        uint8_t z = static_cast<uint8_t>(s.dt_z2);
        uint8_t ci = static_cast<uint8_t>(s.dt_ci);
        int8_t first_zone_sl = -1;
        uint8_t non_blk_cnt = 0;
        for (uint8_t sl = 0; sl < 9; ++sl) {
            if (s.room_zones[sl] != z) continue;
            if (first_zone_sl < 0) first_zone_sl = static_cast<int8_t>(sl);
            if (get_room_state(s.rooms_mask, sl) != ROOM_BLOCKED) {
                out.push(static_cast<uint8_t>(ci * 9 + sl));
                ++non_blk_cnt;
            }
        }
        if (non_blk_cnt == 0 && first_zone_sl >= 0) {
            out.push(static_cast<uint8_t>(ci * 9 + static_cast<uint8_t>(first_zone_sl)));
        }
        return;
    }
#endif
    for (uint8_t ci = 0; ci < s.gremlin_hand.sz; ++ci) {
        uint8_t sidx = static_cast<uint8_t>(s.gremlin_hand.d[ci] - 10);
        uint8_t z1 = SLOW_ZONE1_BY_IDX[sidx];
        int8_t z2 = (SLOW_KIND_BY_IDX[sidx] == SLOW_DOUBLE_TROUBLE) ? SLOW_ZONE2_BY_IDX[sidx] : -1;
        int8_t first_zone_sl = -1;
        uint8_t non_blk_cnt = 0;
        for (uint8_t sl = 0; sl < 9; ++sl) {
            uint8_t rz = s.room_zones[sl];
            if (rz != z1 && static_cast<int8_t>(rz) != z2) continue;
            if (first_zone_sl < 0) first_zone_sl = static_cast<int8_t>(sl);
            if (get_room_state(s.rooms_mask, sl) != ROOM_BLOCKED) {
                out.push(static_cast<uint8_t>(ci * 9 + sl));
                ++non_blk_cnt;
            }
        }
        if (non_blk_cnt == 0 && first_zone_sl >= 0) {
            out.push(static_cast<uint8_t>(ci * 9 + static_cast<uint8_t>(first_zone_sl)));
        }
    }
}

static bool apply_grem_action(GremState& s, uint8_t ga) noexcept {
    if (s.phase != GPhase::GREMLIN_TURN) return false;
    uint8_t ci = ga / 9, sl = ga % 9;
#ifdef GAZ2_ALL4_MODE
    auto pop_and_discard = [&](uint8_t idx, uint8_t card_id) {
        for (uint8_t i = static_cast<uint8_t>(idx + 1); i < s.gremlin_hand.sz; ++i) {
            s.gremlin_hand.d[i - 1] = s.gremlin_hand.d[i];
        }
        --s.gremlin_hand.sz;
        s.gremlin_discard.push(card_id);
    };
    if (s.dt_z2 >= 0) {
        if (ci != static_cast<uint8_t>(s.dt_ci) || ci >= s.gremlin_hand.sz || sl >= 9 ||
            s.room_zones[sl] != static_cast<uint8_t>(s.dt_z2)) return false;
        uint8_t card = s.gremlin_hand.d[ci];
        set_grem_pos(s, sl);
        hit_slot_as_gremlin(s, sl);
        pop_and_discard(ci, card);
        s.dt_z2 = -1;
        s.dt_ci = -1;
        draw_gremlin_cards(s);
        if (count_blocked_rooms(s.rooms_mask) >= s.cfg.balagan_limit) {
            s.phase = GPhase::GREMLIN_WIN;
            s.loss = GLoss::TOTAL_BALAGAN;
            return true;
        }
        TeamCanon dummy;
        advance_turn(s, dummy);
        return true;
    }
#endif
    if (ci >= s.gremlin_hand.sz || sl >= 9) return false;
    uint8_t card = s.gremlin_hand.d[ci];
    uint8_t sidx = static_cast<uint8_t>(card - 10);
    uint8_t sk = SLOW_KIND_BY_IDX[sidx];
#ifdef GAZ2_ALL4_MODE
    if (sk == SLOW_DOUBLE_TROUBLE && s.cfg.dt_choose_both) {
        uint8_t z1 = SLOW_ZONE1_BY_IDX[sidx], z2 = static_cast<uint8_t>(SLOW_ZONE2_BY_IDX[sidx]);
        uint8_t rz = s.room_zones[sl];
        set_grem_pos(s, sl);
        hit_slot_as_gremlin(s, sl);
        if (count_blocked_rooms(s.rooms_mask) >= s.cfg.balagan_limit) {
            pop_and_discard(ci, card);
            draw_gremlin_cards(s);
            s.phase = GPhase::GREMLIN_WIN;
            s.loss = GLoss::TOTAL_BALAGAN;
            return true;
        }
        uint8_t other_z = (rz == z1) ? z2 : z1;
        uint8_t non_blk_cnt = 0, only_sl = 0;
        for (uint8_t r = 0; r < 9; ++r) {
            if (s.room_zones[r] == other_z && get_room_state(s.rooms_mask, r) != ROOM_BLOCKED) {
                only_sl = r;
                ++non_blk_cnt;
            }
        }
        if (non_blk_cnt >= 2) {
            s.dt_z2 = static_cast<int8_t>(other_z);
            s.dt_ci = static_cast<int8_t>(ci);
            return true;
        }
        if (non_blk_cnt == 1) hit_slot_as_gremlin(s, only_sl);
        pop_and_discard(ci, card);
        draw_gremlin_cards(s);
        if (count_blocked_rooms(s.rooms_mask) >= s.cfg.balagan_limit) {
            s.phase = GPhase::GREMLIN_WIN;
            s.loss = GLoss::TOTAL_BALAGAN;
            return true;
        }
        TeamCanon dummy;
        advance_turn(s, dummy);
        return true;
    }
#endif
    for (uint8_t i = static_cast<uint8_t>(ci + 1); i < s.gremlin_hand.sz; ++i) {
        s.gremlin_hand.d[i - 1] = s.gremlin_hand.d[i];
    }
    --s.gremlin_hand.sz;
    set_grem_pos(s, sl);

    if (sk == SLOW_TIME_FLIES) {
        s.boxed_slows.push(sidx);
        if (trigger_clock(s)) {
            draw_gremlin_cards(s);
            return true;
        }
        hit_slot_as_gremlin(s, sl);
    } else if (sk == SLOW_SINGLE_ZONE) {
        s.gremlin_discard.push(card);
        hit_slot_as_gremlin(s, sl);
    } else {
        s.gremlin_discard.push(card);
        uint8_t z1 = SLOW_ZONE1_BY_IDX[sidx], z2 = static_cast<uint8_t>(SLOW_ZONE2_BY_IDX[sidx]);
        uint8_t rz = s.room_zones[sl];
        hit_slot_as_gremlin(s, sl);
        hit_zone_auto(s, (rz == z1) ? z2 : z1);
    }
    draw_gremlin_cards(s);
    // Instant Total Balagan check (shipped 635d257): Gremlin wins immediately on 5 Red Blocked even on Play 1/2
    if (count_blocked_rooms(s.rooms_mask) >= s.cfg.balagan_limit) {
        s.phase = GPhase::GREMLIN_WIN;
        s.loss = GLoss::TOTAL_BALAGAN;
        return true;
    }
    TeamCanon dummy;
    advance_turn(s, dummy);
    return true;
}

// ---------------------------------------------------------------------------
// Fast Old-Prototype Heuristics (identical to gremlin_lab.cpp for A/B proofs)
// ---------------------------------------------------------------------------
static uint8_t team_heuristic(const GremState& s, const TeamCanon& canon) noexcept {
    Vec<uint8_t, 40> acts; Mask73 m;
    get_team_actions(s, canon, acts, &m);
    if (s.phase == GPhase::TEAM_IC2) {
        int best_sc = -1; uint8_t best_a = TA_IC_OK;
        for (uint8_t i = 0; i < acts.sz; ++i) {
            if (acts.d[i] < TA_IC || acts.d[i] >= TA_IC + 9) continue;
            uint8_t r = static_cast<uint8_t>(acts.d[i] - TA_IC);
            uint8_t rz = s.room_zones[r];
            int sc = (r == s.helper_pos[s.active_helper] ? 3 : 0);
            for (uint8_t j = 0; j < s.chore_row.sz; ++j) if (CHORE_START_ZONE[s.chore_row.d[j]] == rz) sc += 2;
            for (int h = 0; h < 4; ++h) if (h != s.gremlin_helper)
                for (uint8_t j = 0; j < s.carried[h].sz; ++j) if (CHORE_END_ZONE[s.carried[h].d[j]] == static_cast<int8_t>(rz)) sc += 2;
            if (sc > best_sc) { best_sc = sc; best_a = acts.d[i]; }
        }
        return best_a;
    }
    uint8_t act = s.active_helper, sl = s.helper_pos[act], rz = s.room_zones[sl];
    uint8_t rst = get_room_state(s.rooms_mask, sl);
    uint8_t n_blk = count_blocked_rooms(s.rooms_mask), n_clut = count_cluttered_rooms(s.rooms_mask);
    uint8_t bal_lim = s.cfg.balagan_limit;
    if (m.test(TA_DEL)) return TA_DEL;
    if (m.test(TA_TEAM)) return TA_TEAM;
    if (m.test(TA_TIDY) && rst == ROOM_BLOCKED && n_blk + 1 >= bal_lim) return TA_TIDY;
    if (m.test(TA_AVIEL) && s.clock_rem() <= 3 && s.clock_shields.sz == 0) return TA_AVIEL;
    if (ready_tc(s, TOOL_ICE_COFFEE) > 0 && (n_clut >= 2 || (n_clut >= 1 && n_blk >= 2))) {
        int best_sc = -1; uint8_t best_ic = TA_END;
        for (uint8_t r = 0; r < 9; ++r) {
            if (!m.test(static_cast<uint8_t>(TA_IC + r))) continue;
            uint8_t z = s.room_zones[r];
            int sc = (r == sl ? 4 : 0);
            for (uint8_t j = 0; j < s.chore_row.sz; ++j) if (CHORE_START_ZONE[s.chore_row.d[j]] == z) sc += 2;
            if (sc > best_sc) { best_sc = sc; best_ic = static_cast<uint8_t>(TA_IC + r); }
        }
        if (best_ic != TA_END) return best_ic;
    }
    if (ready_tc(s, TOOL_SNACK_SUMMONS) > 0 && s.actions_rem >= 2) {
        bool want_tc = false;
        if (rst == ROOM_CLEAR) {
            for (uint8_t i = 0; i < s.chore_row.sz; ++i)
                if (!CHORE_IS_ERRAND[s.chore_row.d[i]] && CHORE_START_ZONE[s.chore_row.d[i]] == rz) want_tc = true;
        }
        bool want_blk = (rst == ROOM_BLOCKED && act != HELPER_ABBA && n_blk >= 2);
        bool mate_here = false;
        for (uint8_t h = 0; h < 4; ++h) if (h != act && h != s.gremlin_helper && s.helper_pos[h] == sl) mate_here = true;
        if (!mate_here && (want_tc || want_blk)) {
            int best_h = -1, best_pen = 999;
            for (uint8_t h = 0; h < 4; ++h) {
                if (!m.test(static_cast<uint8_t>(TA_SNACK + h))) continue;
                int pen = s.carried[h].sz * 2;
                if (h == HELPER_ABBA && get_room_state(s.rooms_mask, s.helper_pos[h]) == ROOM_CLUTTERED) pen += 4;
                if (pen < best_pen) { best_pen = pen; best_h = h; }
            }
            if (best_h >= 0) return static_cast<uint8_t>(TA_SNACK + best_h);
        }
    }
    if (m.test(TA_TIDY) && rst == ROOM_BLOCKED) return TA_TIDY;
    for (uint8_t ez = 0; ez < 4; ++ez) if (m.test(static_cast<uint8_t>(TA_PU + ez))) return static_cast<uint8_t>(TA_PU + ez);
    if (m.test(TA_TIDY) && rst == ROOM_CLUTTERED && n_blk + 2 >= bal_lim) return TA_TIDY;
    if (m.test(TA_AVIEL) && s.clock_rem() <= 4 && s.clock_shields.sz == 0) return TA_AVIEL;
    if (n_blk >= (bal_lim >= 5 ? 3 : 2)) {
        int best_d = 99; uint8_t best_a = TA_END;
        for (uint8_t dst = 0; dst < 9; ++dst) {
            if (!m.test(dst)) continue;
            for (uint8_t tgt = 0; tgt < 9; ++tgt) {
                uint8_t tst = get_room_state(s.rooms_mask, tgt);
                if (tst != ROOM_BLOCKED && !(n_blk + 1 >= bal_lim && tst == ROOM_CLUTTERED)) continue;
                bool can_help = (tst == ROOM_CLUTTERED) || (act == HELPER_ABBA);
                if (!can_help) for (uint8_t h = 0; h < 4; ++h) if (h != act && h != s.gremlin_helper && s.helper_pos[h] == tgt) can_help = true;
                int d = helper_dist(act, dst, tgt) + (can_help ? 0 : 2);
                if (d < best_d) { best_d = d; best_a = dst; }
            }
        }
        if (best_a != TA_END) return best_a;
    }
    uint8_t tm = 0;
    for (uint8_t i = 0; i < s.carried[act].sz; ++i) tm |= 1u << CHORE_END_ZONE[s.carried[act].d[i]];
    if (tm == 0) for (uint8_t i = 0; i < s.chore_row.sz; ++i) tm |= 1u << CHORE_START_ZONE[s.chore_row.d[i]];
    int best_d = 99; uint8_t best_a = TA_END;
    for (uint8_t dst = 0; dst < 9; ++dst) {
        if (!m.test(dst)) continue;
        for (uint8_t tgt = 0; tgt < 9; ++tgt) {
            if ((tm & (1u << s.room_zones[tgt])) == 0) continue;
            int d = helper_dist(act, dst, tgt) + (get_room_state(s.rooms_mask, tgt) == ROOM_BLOCKED ? 2 : 0);
            if (d < best_d) { best_d = d; best_a = dst; }
        }
    }
    if (best_a != TA_END) return best_a;
    if (m.test(TA_TIDY)) return TA_TIDY;
    return TA_END;
}

static uint8_t grem_heuristic(const GremState& s) noexcept {
    Vec<uint8_t, 27> acts;
    get_grem_actions(s, acts);
    if (acts.empty()) return 0;
    int best_sc = -1000; uint8_t best_a = acts.d[0];
    for (uint8_t i = 0; i < acts.sz; ++i) {
        uint8_t a = acts.d[i], ci = a / 9, sl = a % 9;
        uint8_t card = s.gremlin_hand.d[ci], st = get_room_state(s.rooms_mask, sl);
        int sc = 0;
        if (st == ROOM_CLUTTERED && !(s.gremlin_helper != HELPER_ABBA && s.helper_pos[HELPER_ABBA] == sl)) sc += 30;
        else if (st == ROOM_CLEAR) sc += 10;
        if (SLOW_KIND_BY_IDX[card - 10] == SLOW_DOUBLE_TROUBLE) sc += 14;
        if (card == TIME_FLIES_EVENT_CARD) sc += (s.clock_shields.sz == 0 && s.clock_rem() <= 2) ? 60 : -5;
        for (uint8_t j = 0; j < s.chore_row.sz; ++j) if (CHORE_START_ZONE[s.chore_row.d[j]] == s.room_zones[sl]) sc += 5;
        if (sc > best_sc) { best_sc = sc; best_a = a; }
    }
    return best_a;
}

static float team_progress(const GremState& s) noexcept {
    uint8_t carried = 0;
    for (int h = 0; h < 4; ++h) if (h != s.gremlin_helper) carried = static_cast<uint8_t>(carried + s.carried[h].sz);
    float tot = static_cast<float>(std::max<uint8_t>(1, s.total_chores));
    float blk_cap = static_cast<float>(std::max<uint8_t>(1, s.cfg.balagan_limit));
    float clk_cap = static_cast<float>(std::max<uint8_t>(1, s.cfg.clock_len));
    float p = 0.12f + 0.62f * (static_cast<float>(s.done_chores.sz) / tot)
            + 0.12f * (static_cast<float>(carried) / tot)
            - 0.20f * (static_cast<float>(count_blocked_rooms(s.rooms_mask)) / blk_cap)
            - 0.04f * (static_cast<float>(count_cluttered_rooms(s.rooms_mask)) / 6.0f)
            + 0.10f * (static_cast<float>(s.clock_rem() + s.clock_shields.sz) / clk_cap);
    return std::clamp(p, 0.02f, 0.98f);
}

// ---------------------------------------------------------------------------
// GAZ2 Zero-Cheating Card-Counting Features (strictly from TeamObs or GremObs!)
// ---------------------------------------------------------------------------
static void fill_team_feat(const TeamObs& o, ObsFeat& f) noexcept {
    f = ObsFeat{};
    uint8_t zcnt[4]{}, z_clr[4]{}, z_clut[4]{}, z_blk[4]{};
    int8_t fc_z[4] = {-1, -1, -1, -1}, fclr_z[4] = {-1, -1, -1, -1};
    for (uint8_t sl = 0; sl < 9; ++sl) {
        uint8_t z = o.room_zones[sl];
        f.room_zones[sl] = z;
        ++zcnt[z];
        uint8_t st = get_room_state(o.rooms_mask, sl);
        if (st == ROOM_CLEAR) { ++z_clr[z]; if (fclr_z[z] < 0) fclr_z[z] = int8_t(sl); }
        else if (st == ROOM_CLUTTERED) { ++z_clut[z]; if (fc_z[z] < 0) fc_z[z] = int8_t(sl); }
        else ++z_blk[z];
    }
    uint8_t z_tc[4]{}, z_epu[4]{}, z_del_act[4]{}, z_del_all[4]{};
    uint8_t carried_ez[4][4]{};
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) {
        uint8_t c = o.chore_row.d[i];
        if (CHORE_IS_ERRAND[c]) ++z_epu[CHORE_START_ZONE[c]];
        else ++z_tc[CHORE_START_ZONE[c]];
    }
    uint8_t carried_tot = 0;
    for (uint8_t h = 0; h < 4; ++h) {
        if (h == o.gremlin_helper) continue;
        carried_tot = static_cast<uint8_t>(carried_tot + o.carried[h].sz);
        for (uint8_t i = 0; i < o.carried[h].sz; ++i) {
            uint8_t ez = static_cast<uint8_t>(CHORE_END_ZONE[o.carried[h].d[i]]);
            ++carried_ez[h][ez];
            ++z_del_all[ez];
            if (h == o.active_helper) ++z_del_act[ez];
        }
    }
    uint8_t act_sl = o.helper_pos[o.active_helper];
    f.active_slot = act_sl;
    int clut_unguarded = 0;
    for (uint8_t sl = 0; sl < 9; ++sl) {
        float* s = f.slot[sl];
        uint8_t st = get_room_state(o.rooms_mask, sl);
        uint8_t z = o.room_zones[sl];
        s[st] = 1.0f;
        s[3 + z] = 1.0f;
        uint8_t team_here = 0;
        for (uint8_t h = 0; h < 4; ++h) {
            if (o.helper_pos[h] == sl) {
                s[7 + h] = 1.0f;
                if (h != o.gremlin_helper) ++team_here;
            }
        }
        s[11] = (grem_pos_of(o) == sl) ? 1.0f : 0.0f;
        s[12] = (act_sl == sl) ? 1.0f : 0.0f;
        s[13] = (team_here > 0) ? 1.0f : 0.0f;
        s[14] = static_cast<float>(helper_dist(o.active_helper, act_sl, sl)) * 0.25f;
        s[15] = static_cast<float>(z_tc[z]) * 0.5f;
        s[16] = static_cast<float>(z_epu[z]) * 0.5f;
        s[17] = static_cast<float>(z_del_act[z]) * 0.5f;
        s[18] = static_cast<float>(z_del_all[z]) * 0.5f;
        s[19] = (zcnt[z] == 1) ? 1.0f : 0.0f;
        // Enhanced spatial/tactical slot features (20..31)
        s[20] = (sl == 4) ? 1.0f : 0.0f;
        s[21] = (sl == 0 || sl == 2 || sl == 6 || sl == 8) ? 1.0f : 0.0f;
        s[22] = static_cast<float>(ORTHO_NEIGHBORS[sl].count) * 0.25f;
        bool abba_g = (o.gremlin_helper != HELPER_ABBA && o.helper_pos[HELPER_ABBA] == sl && st == ROOM_CLUTTERED);
        bool will_b = (st == ROOM_CLUTTERED && !abba_g);
        if (will_b) ++clut_unguarded;
        bool nael_b = (o.gremlin_helper != HELPER_NAEL && o.helper_pos[HELPER_NAEL] == sl && st == ROOM_CLUTTERED && team_here >= 2);
        s[23] = abba_g ? 1.0f : 0.0f;
        s[24] = will_b ? 1.0f : 0.0f;
        s[25] = nael_b ? 1.0f : 0.0f;
        s[26] = (fc_z[z] == int8_t(sl)) ? 1.0f : 0.0f;
        s[27] = (fclr_z[z] == int8_t(sl)) ? 1.0f : 0.0f;
        int min_td = 4;
        for (uint8_t h = 0; h < 4; ++h) {
            if (h == o.gremlin_helper) continue;
            int d = helper_dist(h, o.helper_pos[h], sl);
            if (d < min_td) min_td = d;
        }
        s[28] = static_cast<float>(min_td) * 0.25f;
        s[29] = static_cast<float>(z_blk[z]) * 0.333333f;
        s[30] = static_cast<float>(z_clut[z]) * 0.333333f;
        s[31] = static_cast<float>(z_clr[z]) * 0.333333f;
    }

    float* g = f.glob;
    float tot = static_cast<float>(std::max<uint8_t>(1, o.total_chores));
    float clen = static_cast<float>(std::max<uint8_t>(1, o.cfg.clock_len));
    float blim = static_cast<float>(std::max<uint8_t>(1, o.cfg.balagan_limit));
    uint8_t n_blk = count_blocked_rooms(o.rooms_mask);
    g[0] = static_cast<float>(o.done_sz) / tot;
    g[1] = static_cast<float>(std::max(0, int(o.total_chores) - int(o.done_sz))) * 0.1f;
    g[2] = tot * 0.1f;
    g[3] = static_cast<float>(o.clock_rem) / clen;
    g[4] = clen / 7.0f;
    g[5] = static_cast<float>(o.clock_shields_sz) / 3.0f;
    g[6] = static_cast<float>(n_blk) / blim;
    g[7] = static_cast<float>(count_cluttered_rooms(o.rooms_mask)) / 6.0f;
    g[8] = blim / 5.0f;
#ifdef GAZ2_ALL4_MODE
    g[9] = static_cast<float>(o.step_in_round) / static_cast<float>(std::max<uint8_t>(1, steps_per_round_for(o.cfg, o.round_num)));
#else
    g[9] = static_cast<float>(o.step_in_round) / 6.0f;
#endif
    g[10] = static_cast<float>(o.actions_rem) * 0.5f;
    g[11] = (o.active_helper == HELPER_MOMMY && !o.mommy_free_used) ? 1.0f : 0.0f;
    g[12] = (o.phase == GPhase::TEAM_IC2) ? 1.0f : 0.0f;
#ifdef GAZ2_ALL4_MODE
    if (o.gremlin_helper < 4) g[13 + o.gremlin_helper] = 1.0f;
#else
    g[13 + o.gremlin_helper] = 1.0f;
#endif
    g[17 + o.active_helper] = 1.0f;
    for (uint8_t i = 0; i < o.ready_tools.sz; ++i) g[21 + TOOL_KIND_BY_IDX[o.ready_tools.d[i]]] += (1.0f / 3.0f);
    g[24] = static_cast<float>(o.tool_deck_sz) * 0.1f;
    g[25] = static_cast<float>(o.boxed_tools_sz) / 3.0f;
    g[26] = static_cast<float>(o.gremlin_hand_sz) / 3.0f;
    g[27] = static_cast<float>(o.gremlin_deck_sz) / 18.0f;
    g[28] = static_cast<float>(o.boxed_slows_sz);
    uint32_t disc_mask = 0;
    for (uint8_t i = 0; i < o.gremlin_discard.sz; ++i) {
        uint8_t si = static_cast<uint8_t>(o.gremlin_discard.d[i] - 10);
        disc_mask |= 1u << si;
        g[29 + SLOW_ZONE1_BY_IDX[si]] += 0.25f;
        if (SLOW_KIND_BY_IDX[si] == SLOW_DOUBLE_TROUBLE) g[29 + SLOW_ZONE2_BY_IDX[si]] += 0.25f;
    }
    if (o.boxed_slows_sz > 0) disc_mask |= 1u << TIME_FLIES_SLOW_IDX;
    g[33] = static_cast<float>(carried_tot) / 6.0f;
#ifdef GAZ2_ALL4_MODE
    g[34] = (o.cfg.rhythm == 8) ? 1.0f : (o.cfg.rhythm >= 4 ? 0.0f : static_cast<float>(o.cfg.rhythm) / 3.0f);
#else
    g[34] = static_cast<float>(o.cfg.rhythm) / 3.0f;
#endif
    g[35] = static_cast<float>(o.cfg.grem_plays) / 3.0f;
    g[36] = o.cfg.tool_on_team_chore ? 1.0f : 0.0f;
    g[37] = static_cast<float>(o.cfg.start_tools) / 3.0f;

    // 38..49: Exact Zero-Cheating Gremlin Unseen Slow-Down Card Counting!
    int unseen_sz[4]{}, unseen_hits[4]{}, unseen_tot = 0;
    int unseen_dt0 = 0, unseen_dt1 = 0, unseen_tf = 0;
    for (uint8_t si = 0; si < 18; ++si) {
        if (disc_mask & (1u << si)) continue;
        ++unseen_tot;
        uint8_t sk = SLOW_KIND_BY_IDX[si];
        uint8_t z1 = SLOW_ZONE1_BY_IDX[si];
        if (sk == SLOW_SINGLE_ZONE) { ++unseen_sz[z1]; ++unseen_hits[z1]; }
        else if (sk == SLOW_DOUBLE_TROUBLE) {
            uint8_t z2 = static_cast<uint8_t>(SLOW_ZONE2_BY_IDX[si]);
            ++unseen_hits[z1]; ++unseen_hits[z2];
            if (z1 == ZONE_KITCHEN) unseen_dt0 = 1; else unseen_dt1 = 1;
        } else { ++unseen_hits[ZONE_KITCHEN]; unseen_tf = 1; }
    }
    for (int z = 0; z < 4; ++z) g[38 + z] = static_cast<float>(unseen_sz[z]) * 0.25f;
    g[42] = static_cast<float>(unseen_dt0);
    g[43] = static_cast<float>(unseen_dt1);
    g[44] = static_cast<float>(unseen_tf);
    float h_scale = (unseen_tot > 0) ? (static_cast<float>(o.gremlin_hand_sz) / static_cast<float>(unseen_tot)) : 0.0f;
    for (int z = 0; z < 4; ++z) g[45 + z] = std::min(1.0f, static_cast<float>(unseen_hits[z]) * h_scale);
    g[49] = static_cast<float>(unseen_tot) / 18.0f;

    // 50..57: Exact Unseen Mission Deck Zone Demand (strictly from seen_mission_mask!)
    int u_tc[4]{}, u_err[4]{}, u_m = 0;
#ifdef GAZ2_ALL4_MODE
    int n_u_tc = 0, n_u_err = 0;
#endif
    for (uint8_t c = 0; c < 18; ++c) {
        if (o.seen_mission_mask & (1u << c)) continue;
        ++u_m;
#ifdef GAZ2_ALL4_MODE
        if (CHORE_IS_ERRAND[c]) { ++u_err[CHORE_START_ZONE[c]]; ++n_u_err; }
        else { ++u_tc[CHORE_START_ZONE[c]]; ++n_u_tc; }
#else
        if (CHORE_IS_ERRAND[c]) ++u_err[CHORE_START_ZONE[c]]; else ++u_tc[CHORE_START_ZONE[c]];
#endif
    }
#ifdef GAZ2_ALL4_MODE
    if (o.cfg.all_team_chores) {
        int rem_err = std::max(0, static_cast<int>(o.chore_deck_sz) - n_u_tc);
        float es = (n_u_err > 0) ? (static_cast<float>(rem_err) / static_cast<float>(n_u_err)) * 0.25f : 0.0f;
        for (int z = 0; z < 4; ++z) g[50 + z] = static_cast<float>(u_tc[z]) * 0.25f;
        for (int z = 0; z < 4; ++z) g[54 + z] = static_cast<float>(u_err[z]) * es;
    } else
#endif
    {
        float ms = (u_m > 0) ? (static_cast<float>(o.chore_deck_sz) / static_cast<float>(u_m)) * 0.25f : 0.0f;
        for (int z = 0; z < 4; ++z) g[50 + z] = static_cast<float>(u_tc[z]) * ms;
        for (int z = 0; z < 4; ++z) g[54 + z] = static_cast<float>(u_err[z]) * ms;
    }

    // 58..73: Per-Helper Carried Destination Counts (4x4)
    for (int h = 0; h < 4; ++h)
        for (int ez = 0; ez < 4; ++ez)
            g[58 + h * 4 + ez] = static_cast<float>(carried_ez[h][ez]) * 0.333333f;

    // 74..85: Per-Zone Geometry & Rendezvous Summary (4x3)
    for (uint8_t z = 0; z < 4; ++z) {
        int m1 = 5, m2 = 8;
        for (uint8_t sl = 0; sl < 9; ++sl) {
            if (o.room_zones[sl] != z) continue;
            uint8_t st = get_room_state(o.rooms_mask, sl);
            if (st == ROOM_BLOCKED) continue;
            int da = helper_dist(o.active_helper, act_sl, sl) + ((st == ROOM_CLUTTERED && o.active_helper != HELPER_MOMMY) ? 1 : 0);
            if (da < m1) m1 = da;
            for (uint8_t h1 = 0; h1 < 4; ++h1) {
                if (h1 == o.gremlin_helper) continue;
                for (uint8_t h2 = h1 + 1; h2 < 4; ++h2) {
                    if (h2 == o.gremlin_helper) continue;
                    int pen = (st == ROOM_CLUTTERED && h1 != HELPER_NAEL && h2 != HELPER_NAEL) ? 1 : 0;
                    int d = helper_dist(h1, o.helper_pos[h1], sl) + helper_dist(h2, o.helper_pos[h2], sl) + pen;
                    if (d < m2) m2 = d;
                }
            }
        }
        g[74 + z * 3 + 0] = static_cast<float>(std::min(m1, 5)) * 0.2f;
        g[74 + z * 3 + 1] = static_cast<float>(std::min(m2, 8)) * 0.125f;
        g[74 + z * 3 + 2] = (z_blk[z] == zcnt[z] && zcnt[z] > 0) ? 1.0f : 0.0f;
    }

    // 86..95: Tempo & Tactical Flags
#ifdef GAZ2_ALL4_MODE
    int rem_team_ap = static_cast<int>(o.actions_rem) + rem_team_helpers_after(o.cfg, o.step_in_round, o.round_num) * 2;
    g[86] = static_cast<float>(rem_team_ap) / 8.0f;
#else
    int rem_team_ap = static_cast<int>(o.actions_rem) + std::max(0, 2 - int(o.step_in_round)) * 2;
    g[86] = static_cast<float>(rem_team_ap) / 6.0f;
#endif
    g[87] = static_cast<float>(std::max(0, int(o.cfg.balagan_limit) - int(n_blk))) / 5.0f;
    g[88] = static_cast<float>(clut_unguarded) / 6.0f;
    for (uint8_t h = 0; h < 4; ++h) g[89 + h] = (h != o.gremlin_helper) ? 1.0f : 0.0f;
    g[93] = (o.clock_rem <= 1) ? 1.0f : 0.0f;
    g[94] = (o.clock_rem <= 2) ? 1.0f : 0.0f;
    g[95] = (o.chore_deck_sz == 0) ? 1.0f : 0.0f;
#ifdef GAZ2_ALL4_MODE
    if constexpr (GAZ2_SPARE_GLOB >= 16) {
        g[96] = (o.gremlin_helper == 4) ? 1.0f : 0.0f;
        g[97] = static_cast<float>(o.step_in_round) / static_cast<float>(std::max<uint8_t>(1, steps_per_round_for(o.cfg, o.round_num)));
        g[98] = static_cast<float>(o.cfg.grem_plays) / 5.0f;
        g[99] = static_cast<float>(rem_team_helpers_after(o.cfg, o.step_in_round, o.round_num)) / 4.0f;
        g[100] = static_cast<float>(rem_grem_plays_from(o.cfg, o.step_in_round, o.round_num)) / 5.0f;
        if (o.cfg.rhythm >= 4 && o.cfg.rhythm <= 7) g[101 + (o.cfg.rhythm - 4)] = 1.0f;
        else if (o.cfg.rhythm >= 8) g[105] = 1.0f;
        g[106] = static_cast<float>(int(o.cfg.chore_row_size) - 4) * 0.5f;
        g[107] = static_cast<float>(int(o.cfg.start_clutter) - 2) * 0.25f;
        g[108] = o.cfg.start_center ? 1.0f : (o.cfg.start_pairs ? -1.0f : (o.cfg.nael_with_mommy ? -0.5f : 0.0f));
        g[109] = o.cfg.all_team_chores ? 1.0f : 0.0f;
        g[110] = static_cast<float>(int(o.cfg.grem_hand_size) - 3);
        g[111] = o.cfg.dt_choose_both ? 0.5f : 0.0f;
    }
#endif
}

static void fill_grem_feat(const GremObs& o, ObsFeat& f) noexcept {
    f = ObsFeat{};
    uint8_t zcnt[4]{}, z_clr[4]{}, z_clut[4]{}, z_blk[4]{};
    int8_t fc_z[4] = {-1, -1, -1, -1}, fclr_z[4] = {-1, -1, -1, -1};
    for (uint8_t sl = 0; sl < 9; ++sl) {
        uint8_t z = o.room_zones[sl];
        f.room_zones[sl] = z;
        ++zcnt[z];
        uint8_t st = get_room_state(o.rooms_mask, sl);
        if (st == ROOM_CLEAR) { ++z_clr[z]; if (fclr_z[z] < 0) fclr_z[z] = int8_t(sl); }
        else if (st == ROOM_CLUTTERED) { ++z_clut[z]; if (fc_z[z] < 0) fc_z[z] = int8_t(sl); }
        else ++z_blk[z];
    }
    uint8_t z_tc[4]{}, z_epu[4]{}, z_del_all[4]{};
    uint8_t carried_ez[4][4]{};
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) {
        uint8_t c = o.chore_row.d[i];
        if (CHORE_IS_ERRAND[c]) ++z_epu[CHORE_START_ZONE[c]];
        else ++z_tc[CHORE_START_ZONE[c]];
    }
    uint8_t carried_tot = 0;
    for (uint8_t h = 0; h < 4; ++h) {
        if (h == o.gremlin_helper) continue;
        carried_tot = static_cast<uint8_t>(carried_tot + o.carried[h].sz);
        for (uint8_t i = 0; i < o.carried[h].sz; ++i) {
            uint8_t ez = static_cast<uint8_t>(CHORE_END_ZONE[o.carried[h].d[i]]);
            ++carried_ez[h][ez];
            ++z_del_all[ez];
        }
    }
    f.active_slot = grem_pos_of(o);
    int clut_unguarded = 0;
    for (uint8_t sl = 0; sl < 9; ++sl) {
        float* s = f.slot[sl];
        uint8_t st = get_room_state(o.rooms_mask, sl);
        uint8_t z = o.room_zones[sl];
        s[st] = 1.0f;
        s[3 + z] = 1.0f;
        uint8_t team_here = 0;
        for (uint8_t h = 0; h < 4; ++h) {
            if (o.helper_pos[h] == sl) {
                s[7 + h] = 1.0f;
                if (h != o.gremlin_helper) ++team_here;
            }
        }
        s[11] = (grem_pos_of(o) == sl) ? 1.0f : 0.0f;
        s[12] = 0.0f;
        s[13] = (team_here > 0) ? 1.0f : 0.0f;
        s[14] = 0.0f;
        s[15] = static_cast<float>(z_tc[z]) * 0.5f;
        s[16] = static_cast<float>(z_epu[z]) * 0.5f;
        s[17] = static_cast<float>(z_del_all[z]) * 0.5f;
        s[18] = static_cast<float>(z_del_all[z]) * 0.5f;
        s[19] = (zcnt[z] == 1) ? 1.0f : 0.0f;
        s[20] = (sl == 4) ? 1.0f : 0.0f;
        s[21] = (sl == 0 || sl == 2 || sl == 6 || sl == 8) ? 1.0f : 0.0f;
        s[22] = static_cast<float>(ORTHO_NEIGHBORS[sl].count) * 0.25f;
        bool abba_g = (o.gremlin_helper != HELPER_ABBA && o.helper_pos[HELPER_ABBA] == sl && st == ROOM_CLUTTERED);
        bool will_b = (st == ROOM_CLUTTERED && !abba_g);
        if (will_b) ++clut_unguarded;
        bool nael_b = (o.gremlin_helper != HELPER_NAEL && o.helper_pos[HELPER_NAEL] == sl && st == ROOM_CLUTTERED && team_here >= 2);
        s[23] = abba_g ? 1.0f : 0.0f;
        s[24] = will_b ? 1.0f : 0.0f;
        s[25] = nael_b ? 1.0f : 0.0f;
        s[26] = (fc_z[z] == int8_t(sl)) ? 1.0f : 0.0f;
        s[27] = (fclr_z[z] == int8_t(sl)) ? 1.0f : 0.0f;
        int min_td = 4;
        for (uint8_t h = 0; h < 4; ++h) {
            if (h == o.gremlin_helper) continue;
            int d = helper_dist(h, o.helper_pos[h], sl);
            if (d < min_td) min_td = d;
        }
        s[28] = static_cast<float>(min_td) * 0.25f;
        s[29] = static_cast<float>(z_blk[z]) * 0.333333f;
        s[30] = static_cast<float>(z_clut[z]) * 0.333333f;
        s[31] = static_cast<float>(z_clr[z]) * 0.333333f;
    }

    float* g = f.glob;
    float tot = static_cast<float>(std::max<uint8_t>(1, o.total_chores));
    float clen = static_cast<float>(std::max<uint8_t>(1, o.cfg.clock_len));
    float blim = static_cast<float>(std::max<uint8_t>(1, o.cfg.balagan_limit));
    uint8_t n_blk = count_blocked_rooms(o.rooms_mask);
    g[0] = static_cast<float>(o.done_sz) / tot;
    g[1] = static_cast<float>(std::max(0, int(o.total_chores) - int(o.done_sz))) * 0.1f;
    g[2] = tot * 0.1f;
    g[3] = static_cast<float>(o.clock_rem) / clen;
    g[4] = clen / 7.0f;
    g[5] = static_cast<float>(o.clock_shields_sz) / 3.0f;
    g[6] = static_cast<float>(n_blk) / blim;
    g[7] = static_cast<float>(count_cluttered_rooms(o.rooms_mask)) / 6.0f;
    g[8] = blim / 5.0f;
#ifdef GAZ2_ALL4_MODE
    g[9] = static_cast<float>(o.step_in_round) / static_cast<float>(std::max<uint8_t>(1, steps_per_round_for(o.cfg, o.round_num)));
    if (o.gremlin_helper < 4) g[13 + o.gremlin_helper] = 1.0f;
#else
    g[9] = static_cast<float>(o.step_in_round) / 6.0f;
    g[13 + o.gremlin_helper] = 1.0f;
#endif
    for (int k = 0; k < 3; ++k) g[21 + k] = static_cast<float>(o.ready_tool_counts[k]) / 3.0f;
    g[24] = 0.0f; // tool deck hidden from Gremlin
    g[25] = static_cast<float>(o.boxed_tools_sz) / 3.0f;
    g[26] = static_cast<float>(o.gremlin_hand.sz) / 3.0f;
    g[27] = static_cast<float>(o.gremlin_deck_sz) / 18.0f;
    g[28] = static_cast<float>(o.boxed_slows_sz);
    uint32_t known_out = 0;
    for (uint8_t i = 0; i < o.gremlin_discard.sz; ++i) {
        uint8_t si = static_cast<uint8_t>(o.gremlin_discard.d[i] - 10);
        known_out |= 1u << si;
        g[29 + SLOW_ZONE1_BY_IDX[si]] += 0.25f;
        if (SLOW_KIND_BY_IDX[si] == SLOW_DOUBLE_TROUBLE) g[29 + SLOW_ZONE2_BY_IDX[si]] += 0.25f;
    }
    if (o.boxed_slows_sz > 0) known_out |= 1u << TIME_FLIES_SLOW_IDX;
    g[33] = static_cast<float>(carried_tot) / 6.0f;
#ifdef GAZ2_ALL4_MODE
    g[34] = (o.cfg.rhythm == 8) ? 1.0f : (o.cfg.rhythm >= 4 ? 0.0f : static_cast<float>(o.cfg.rhythm) / 3.0f);
#else
    g[34] = static_cast<float>(o.cfg.rhythm) / 3.0f;
#endif
    g[35] = static_cast<float>(o.cfg.grem_plays) / 3.0f;
    g[36] = o.cfg.tool_on_team_chore ? 1.0f : 0.0f;
    g[37] = static_cast<float>(o.cfg.start_tools) / 3.0f;

    // 38..43: Gremlin's OWN private 3-card hand exact composition (compatible with GAZ1 indices!)
    for (uint8_t i = 0; i < o.gremlin_hand.sz; ++i) {
        uint8_t si = static_cast<uint8_t>(o.gremlin_hand.d[i] - 10);
        known_out |= 1u << si;
        g[38 + SLOW_ZONE1_BY_IDX[si]] += 0.5f;
        if (SLOW_KIND_BY_IDX[si] == SLOW_DOUBLE_TROUBLE) {
            g[38 + SLOW_ZONE2_BY_IDX[si]] += 0.5f;
            g[42] += 0.5f;
        }
        if (SLOW_KIND_BY_IDX[si] == SLOW_TIME_FLIES) g[43] = 1.0f;
    }
    // 44..50: Exact remaining cards in Gremlin Deck (strictly 18 - hand - discard - boxed!)
    int dk_sz[4]{}, dk_dt0 = 0, dk_dt1 = 0, dk_tf = 0;
    for (uint8_t si = 0; si < 18; ++si) {
        if (known_out & (1u << si)) continue;
        uint8_t sk = SLOW_KIND_BY_IDX[si];
        uint8_t z1 = SLOW_ZONE1_BY_IDX[si];
        if (sk == SLOW_SINGLE_ZONE) ++dk_sz[z1];
        else if (sk == SLOW_DOUBLE_TROUBLE) { if (z1 == ZONE_KITCHEN) dk_dt0 = 1; else dk_dt1 = 1; }
        else dk_tf = 1;
    }
    for (int z = 0; z < 4; ++z) g[44 + z] = static_cast<float>(dk_sz[z]) * 0.25f;
    g[48] = static_cast<float>(dk_dt0);
    g[49] = static_cast<float>(dk_dt1);
    g[50] = static_cast<float>(dk_tf);

    // 58..73: Per-Helper Carried Destination Counts (public!)
    for (int h = 0; h < 4; ++h)
        for (int ez = 0; ez < 4; ++ez)
            g[58 + h * 4 + ez] = static_cast<float>(carried_ez[h][ez]) * 0.333333f;

    // 74..85: Per-Zone Team Danger Summary
    for (uint8_t z = 0; z < 4; ++z) {
        int m2 = 8;
        for (uint8_t sl = 0; sl < 9; ++sl) {
            if (o.room_zones[sl] != z || get_room_state(o.rooms_mask, sl) == ROOM_BLOCKED) continue;
            uint8_t st = get_room_state(o.rooms_mask, sl);
            for (uint8_t h1 = 0; h1 < 4; ++h1) {
                if (h1 == o.gremlin_helper) continue;
                for (uint8_t h2 = h1 + 1; h2 < 4; ++h2) {
                    if (h2 == o.gremlin_helper) continue;
                    int pen = (st == ROOM_CLUTTERED && h1 != HELPER_NAEL && h2 != HELPER_NAEL) ? 1 : 0;
                    int d = helper_dist(h1, o.helper_pos[h1], sl) + helper_dist(h2, o.helper_pos[h2], sl) + pen;
                    if (d < m2) m2 = d;
                }
            }
        }
        g[74 + z * 3 + 0] = static_cast<float>(z_clut[z]) * 0.333333f;
        g[74 + z * 3 + 1] = static_cast<float>(std::min(m2, 8)) * 0.125f;
        g[74 + z * 3 + 2] = (z_blk[z] == zcnt[z] && zcnt[z] > 0) ? 1.0f : 0.0f;
    }

    // 86..95: Gremlin Tempo & Tactical Flags
#ifdef GAZ2_ALL4_MODE
    int plays_rem = std::max(1, rem_grem_plays_from(o.cfg, o.step_in_round, o.round_num));
    g[86] = static_cast<float>(plays_rem) / 4.0f;
#else
    int plays_rem = std::max(1, int(steps_per_round_for(o.cfg, o.round_num)) - int(o.step_in_round));
    g[86] = static_cast<float>(plays_rem) / 3.0f;
#endif
    g[87] = static_cast<float>(std::max(0, int(o.cfg.balagan_limit) - int(n_blk))) / 5.0f;
    g[88] = static_cast<float>(clut_unguarded) / 6.0f;
    for (uint8_t h = 0; h < 4; ++h) g[89 + h] = (h != o.gremlin_helper) ? 1.0f : 0.0f;
    g[93] = (o.clock_rem <= 1) ? 1.0f : 0.0f;
    g[94] = (o.clock_rem <= 2) ? 1.0f : 0.0f;
    g[95] = (o.done_sz + o.chore_row.sz + carried_tot >= o.total_chores) ? 1.0f : 0.0f;
#ifdef GAZ2_ALL4_MODE
    if constexpr (GAZ2_SPARE_GLOB >= 16) {
        g[96] = (o.gremlin_helper == 4) ? 1.0f : 0.0f;
        g[97] = static_cast<float>(o.step_in_round) / static_cast<float>(std::max<uint8_t>(1, steps_per_round_for(o.cfg, o.round_num)));
        g[98] = static_cast<float>(o.cfg.grem_plays) / 5.0f;
        g[99] = static_cast<float>(rem_team_helpers_after(o.cfg, o.step_in_round, o.round_num)) / 4.0f;
        g[100] = static_cast<float>(rem_grem_plays_from(o.cfg, o.step_in_round, o.round_num)) / 5.0f;
        if (o.cfg.rhythm >= 4 && o.cfg.rhythm <= 7) g[101 + (o.cfg.rhythm - 4)] = 1.0f;
        else if (o.cfg.rhythm >= 8) g[105] = 1.0f;
        g[106] = static_cast<float>(int(o.cfg.chore_row_size) - 4) * 0.5f;
        g[107] = static_cast<float>(int(o.cfg.start_clutter) - 2) * 0.25f;
        g[108] = o.cfg.start_center ? 1.0f : (o.cfg.start_pairs ? -1.0f : (o.cfg.nael_with_mommy ? -0.5f : 0.0f));
        g[109] = o.cfg.all_team_chores ? 1.0f : 0.0f;
        g[110] = static_cast<float>(int(o.cfg.grem_hand_size) - 3);
        g[111] = (o.dt_z2 >= 0) ? 1.0f : (o.cfg.dt_choose_both ? 0.5f : 0.0f);
    }
#endif
}

// ---------------------------------------------------------------------------
// Fast 1-Turn Tactical Win Checks (zero-cheating, operates on observable state)
// ---------------------------------------------------------------------------
static int8_t find_team_immediate_win(const GremState& root, const TeamCanon& rcanon) noexcept {
    if (root.phase != GPhase::TEAM_TURN) return -1;
    if (root.done_chores.sz + 2 < root.total_chores) return -1;
    Vec<uint8_t, 40> a1;
    get_team_actions(root, rcanon, a1);
    for (uint8_t i = 0; i < a1.sz; ++i) {
        GremState s1 = root; TeamCanon c1 = rcanon;
        if (!apply_team_action(s1, c1, a1.d[i])) continue;
        if (s1.phase == GPhase::TEAM_WIN) return static_cast<int8_t>(a1.d[i]);
    }
    if (root.done_chores.sz + 1 >= root.total_chores && (root.actions_rem >= 2 || (root.active_helper == HELPER_MOMMY && !root.mommy_free_used))) {
        uint8_t act_h = root.active_helper;
        for (uint8_t i = 0; i < a1.sz; ++i) {
            if (a1.d[i] == TA_END || a1.d[i] == TA_AVIEL) continue;
            GremState s1 = root; TeamCanon c1 = rcanon;
            if (!apply_team_action(s1, c1, a1.d[i])) continue;
            if (s1.phase != GPhase::TEAM_TURN || s1.active_helper != act_h) continue;
            Vec<uint8_t, 40> a2;
            get_team_actions(s1, c1, a2);
            for (uint8_t j = 0; j < a2.sz; ++j) {
                GremState s2 = s1; TeamCanon c2 = c1;
                if (apply_team_action(s2, c2, a2.d[j]) && s2.phase == GPhase::TEAM_WIN) return static_cast<int8_t>(a1.d[i]);
            }
        }
    }
    return -1;
}

static int8_t find_grem_immediate_win(const GremState& root) noexcept {
    if (root.phase != GPhase::GREMLIN_TURN) return -1;
    Vec<uint8_t, 27> acts;
    get_grem_actions(root, acts);
    for (uint8_t i = 0; i < acts.sz; ++i) {
        GremState s1 = root;
        if (!apply_grem_action(s1, acts.d[i])) continue;
        if (s1.phase == GPhase::GREMLIN_WIN) return static_cast<int8_t>(acts.d[i]);
#ifdef GAZ2_ALL4_MODE
        if (s1.dt_z2 >= 0) {
            Vec<uint8_t, 27> a2;
            get_grem_actions(s1, a2);
            for (uint8_t j = 0; j < a2.sz; ++j) {
                GremState s2 = s1;
                if (apply_grem_action(s2, a2.d[j]) && s2.phase == GPhase::GREMLIN_WIN) {
                    return static_cast<int8_t>(acts.d[i]);
                }
            }
        }
#endif
    }
    return -1;
}

// ---------------------------------------------------------------------------
// True Multi-Ply Two-Player Information-Set MCTS (GremISMCTS, GAZ2 + GAZ1)
// ---------------------------------------------------------------------------
struct HashKey {
    uint64_t a = 0, b = 0;
    bool operator==(const HashKey& o) const noexcept { return a == o.a && b == o.b; }
};

static inline void mix_u64(HashKey& k, uint64_t x) noexcept {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    x = x ^ (x >> 31);
    k.a ^= x;
    k.a = (k.a << 13) | (k.a >> 51);
    k.a *= 0x5851F42D4C957F2DULL;
    k.b = (k.b * 0x2545F4914F6CDD1DULL) ^ (x + 0xA0761D6478BD642FULL);
}

static HashKey key_team_obs(const TeamObs& o, const TeamCanon& c) noexcept {
    HashKey k{0x1122334455667788ULL, 0x99AABBCCDDEEFF00ULL};
    mix_u64(k, (uint64_t(o.rooms_mask) << 16) | (uint64_t(o.phase) << 8) | o.active_helper);
    mix_u64(k, (uint64_t(o.step_in_round) << 24) | (uint64_t(o.actions_rem) << 16) | (uint64_t(o.mommy_free_used) << 8) | uint8_t(o.ic_pick1 + 1));
    mix_u64(k, (uint64_t(o.clock_rem) << 24) | (uint64_t(o.clock_shields_sz) << 16) | (uint64_t(o.done_sz) << 8) | o.boxed_slows_sz);
    mix_u64(k, (uint64_t(o.helper_pos[0]) << 24) | (uint64_t(o.helper_pos[1]) << 16) | (uint64_t(o.helper_pos[2]) << 8) | o.helper_pos[3]);
#ifdef GAZ2_ALL4_MODE
    mix_u64(k, (uint64_t(o.gremlin_helper) << 8) | o.gremlin_pos);
#endif
    uint64_t cm = 0;
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) cm |= 1ULL << o.chore_row.d[i];
    mix_u64(k, cm);
    for (int h = 0; h < 4; ++h) {
        uint64_t hm = 0;
        for (uint8_t i = 0; i < o.carried[h].sz; ++i) hm |= 1ULL << o.carried[h].d[i];
        mix_u64(k, hm);
    }
    uint64_t tm = 0;
    for (uint8_t i = 0; i < o.ready_tools.sz; ++i) tm |= 1ULL << o.ready_tools.d[i];
    mix_u64(k, tm ^ (uint64_t(o.tool_deck_sz) << 16) ^ (uint64_t(o.boxed_tools_sz) << 24));
    uint64_t dm = 0;
    for (uint8_t i = 0; i < o.gremlin_discard.sz; ++i) dm |= 1ULL << (o.gremlin_discard.d[i] - 10);
    mix_u64(k, dm ^ (uint64_t(o.gremlin_hand_sz) << 32) ^ (uint64_t(o.gremlin_deck_sz) << 40));
    mix_u64(k, uint64_t(uint8_t(c.prev_move + 1)) | (uint64_t(c.did_ho) << 8) | (uint64_t(uint8_t(c.last_ho + 1)) << 16));
    return k;
}

static HashKey key_grem_obs(const GremObs& o) noexcept {
    HashKey k{0xF0E1D2C3B4A59687ULL, 0x0123456789ABCDEFULL};
    mix_u64(k, (uint64_t(o.rooms_mask) << 16) | (uint64_t(o.step_in_round) << 8) | o.gremlin_helper);
    mix_u64(k, (uint64_t(o.clock_rem) << 24) | (uint64_t(o.clock_shields_sz) << 16) | (uint64_t(o.done_sz) << 8) | o.boxed_slows_sz);
    mix_u64(k, (uint64_t(o.helper_pos[0]) << 24) | (uint64_t(o.helper_pos[1]) << 16) | (uint64_t(o.helper_pos[2]) << 8) | o.helper_pos[3]);
#ifdef GAZ2_ALL4_MODE
    mix_u64(k, (uint64_t(uint8_t(o.dt_z2 + 1)) << 16) | (uint64_t(uint8_t(o.dt_ci + 1)) << 8) | o.gremlin_pos);
#endif
    uint64_t cm = 0;
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) cm |= 1ULL << o.chore_row.d[i];
    mix_u64(k, cm);
    for (int h = 0; h < 4; ++h) {
        uint64_t hm = 0;
        for (uint8_t i = 0; i < o.carried[h].sz; ++i) hm |= 1ULL << o.carried[h].d[i];
        mix_u64(k, hm);
    }
    mix_u64(k, (uint64_t(o.ready_tool_counts[0]) << 16) | (uint64_t(o.ready_tool_counts[1]) << 8) | o.ready_tool_counts[2] | (uint64_t(o.boxed_tools_sz) << 24));
    uint64_t hm = 0;
    for (uint8_t i = 0; i < o.gremlin_hand.sz; ++i) hm |= (uint64_t(o.gremlin_hand.d[i]) << (i * 8));
    mix_u64(k, hm);
    uint64_t dm = 0;
    for (uint8_t i = 0; i < o.gremlin_discard.sz; ++i) dm |= 1ULL << (o.gremlin_discard.d[i] - 10);
    mix_u64(k, dm ^ (uint64_t(o.gremlin_deck_sz) << 32));
    return k;
}

struct SearchCfg {
    int simulations = 160;
    float c_puct = 0.85f;
    float fpu_red = 0.10f;
    bool dirichlet = false;
    float dir_eps = 0.25f;
    float temperature = 0.0f;
    int max_depth = 40;
    bool use_tactical = true;
    bool collect_trace = false;
    const Gaz1Model* legacy_gaz1 = nullptr;
};

struct GremStepTrace {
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

struct SearchOut {
    uint8_t action = 0;
    float root_q = 0.5f;
    float pi[73]{};
    Vec<uint8_t, 27> grem_acts;
    Mask73 team_mask;
    bool used_tactical = false;
    GremStepTrace step_trace{};
};

class GremISMCTS {
public:
    GremISMCTS() { nodes_.reserve(4096); edges_.reserve(65536); links_.reserve(32768); }

    SearchOut search_team(const TeamObs& obs, const TeamCanon& canon, const GremAZModel* model, const SearchCfg& cfg, FastRng& rng) {
        SearchOut res{};
        FastRng det_rng = rng;
        GremState root_det = det_from_team(obs, det_rng);
        Vec<uint8_t, 40> root_acts;
        get_team_actions(root_det, canon, root_acts, &res.team_mask);
        if (root_acts.empty()) { res.action = TA_END; return res; }
        if (root_acts.sz == 1) {
            res.action = root_acts.d[0];
            res.pi[root_acts.d[0]] = 1.0f;
            float v = 0.5f;
            if (model) {
                ObsFeat ff;
                fill_team_feat(obs, ff);
                v = model->team.eval_value(ff);
            } else if (cfg.legacy_gaz1 && cfg.legacy_gaz1->loaded) {
                ObsFeat ff;
                fill_team_feat(obs, ff);
                v = cfg.legacy_gaz1->eval_val(cfg.legacy_gaz1->team_v, ff);
            } else {
                v = team_progress(root_det);
            }
            res.root_q = std::clamp(v, 0.0f, 1.0f);
            if (cfg.collect_trace) {
                res.step_trace = {true, res.root_q, res.root_q, res.root_q, res.root_q, 1, 0.0f, 0};
            }
            return res;
        }

        if (cfg.use_tactical) {
            int8_t fw = find_team_immediate_win(root_det, canon);
            if (fw >= 0) {
                res.action = static_cast<uint8_t>(fw);
                res.root_q = 1.0f;
                res.pi[res.action] = 1.0f;
                res.used_tactical = true;
                return res;
            }
        }

        reset();
        int32_t root = alloc_node(true, key_team_obs(obs, canon), 0.5f);
        expand_team(root, obs, canon, model, cfg.legacy_gaz1, cfg.dirichlet, cfg.dir_eps, rng);

        for (int sim = 0; sim < cfg.simulations; ++sim) {
            GremState d = det_from_team(obs, rng);
            TeamCanon dc = canon;
            run_sim(root, d, dc, model, cfg, rng);
        }

        const Node& rn = nodes_[root];
        int total_v = 0;
        float best_score = -1e30f;
        uint8_t best_a = root_acts.d[0];
        float wsum = 0.0f;
        float weights[73]{};
        for (int i = 0; i < rn.num_edges; ++i) {
            const Edge& e = edges_[rn.first_edge + i];
            total_v += static_cast<int>(e.visits);
            float q = (e.visits > 0) ? (e.value_sum / static_cast<float>(e.visits)) : rn.v_prior;
            if (cfg.temperature > 0.05f && e.visits > 0) {
                weights[e.action] = std::pow(static_cast<float>(e.visits), 1.0f / cfg.temperature);
                wsum += weights[e.action];
            } else {
                float sc = static_cast<float>(e.visits) + 0.001f * q;
                if (sc > best_score) { best_score = sc; best_a = e.action; }
            }
        }
        float inv_v = (total_v > 0) ? (1.0f / static_cast<float>(total_v)) : 0.0f;
        for (int i = 0; i < rn.num_edges; ++i) {
            const Edge& e = edges_[rn.first_edge + i];
            res.pi[e.action] = static_cast<float>(e.visits) * inv_v;
        }
        if (cfg.temperature > 0.05f && wsum > 0.0f) {
            float pick = rng.next_float() * wsum, acc = 0.0f;
            for (int i = 0; i < rn.num_edges; ++i) {
                uint8_t a = edges_[rn.first_edge + i].action;
                acc += weights[a];
                if (pick <= acc) { best_a = a; break; }
            }
        }
        res.action = best_a;
        res.root_q = std::clamp((rn.visits > 0) ? (rn.value_sum / static_cast<float>(rn.visits)) : rn.v_prior, 0.0f, 1.0f);
        if (cfg.collect_trace) {
            GremStepTrace st{};
            st.valid = true;
            st.n_legal = root_acts.sz;
            float q_root = std::clamp(res.root_q, 0.0f, 1.0f);
            float fpu_fb = std::clamp(rn.v_prior - cfg.fpu_red, 0.0f, 1.0f);
            uint32_t min_vis_best = std::max<uint32_t>(2u, static_cast<uint32_t>(std::ceil(0.02 * static_cast<double>(total_v))));
            int best_i = -1;
            float q_best = -1.0f;
            for (int i = 0; i < rn.num_edges; ++i) {
                const Edge& e = edges_[rn.first_edge + i];
                if (e.visits >= min_vis_best) {
                    float q = std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f);
                    if (best_i < 0 || q > q_best) { best_i = i; q_best = q; }
                }
            }
            if (best_i < 0) {
                for (int i = 0; i < rn.num_edges; ++i) {
                    const Edge& e = edges_[rn.first_edge + i];
                    if (e.visits >= 1u) {
                        float q = std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f);
                        if (best_i < 0 || q > q_best) { best_i = i; q_best = q; }
                    }
                }
            }
            if (best_i < 0) q_best = std::clamp(rn.v_prior, 0.0f, 1.0f);
            st.q_best = q_best;

            bool has_q2 = false;
            float q_2nd = -1.0f;
            for (int i = 0; i < rn.num_edges; ++i) {
                if (i == best_i) continue;
                const Edge& e = edges_[rn.first_edge + i];
                if (e.visits >= 2u) {
                    float q = std::min(q_best, std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f));
                    if (!has_q2 || q > q_2nd) { has_q2 = true; q_2nd = q; }
                }
            }
            if (!has_q2) {
                for (int i = 0; i < rn.num_edges; ++i) {
                    if (i == best_i) continue;
                    const Edge& e = edges_[rn.first_edge + i];
                    if (e.visits >= 1u) {
                        float q = std::min(q_best, std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f));
                        if (!has_q2 || q > q_2nd) { has_q2 = true; q_2nd = q; }
                    }
                }
            }
            st.q_2nd = has_q2 ? q_2nd : std::min(q_best, fpu_fb);

            float alt_sum = 0.0f;
            int n_alt = 0;
            for (int i = 0; i < rn.num_edges; ++i) {
                if (i == best_i) continue;
                const Edge& e = edges_[rn.first_edge + i];
                if (e.visits >= 1u) {
                    float q_sh = std::clamp((e.value_sum + 1.0f * q_root) / (static_cast<float>(e.visits) + 1.0f), 0.0f, 1.0f);
                    alt_sum += std::min(q_best, q_sh);
                    ++n_alt;
                }
            }
            st.q_top50 = (n_alt > 0) ? (alt_sum / static_cast<float>(n_alt)) : std::min(q_best, fpu_fb);

            uint8_t cush = 0;
            int n_cush_pool = 0;
            for (int i = 0; i < rn.num_edges; ++i) {
                const Edge& e = edges_[rn.first_edge + i];
                if (e.visits >= min_vis_best) {
                    float q = std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f);
                    ++n_cush_pool;
                    if (q_best - q <= 0.04f) ++cush;
                }
            }
            if (n_cush_pool == 0) {
                for (int i = 0; i < rn.num_edges; ++i) {
                    const Edge& e = edges_[rn.first_edge + i];
                    if (e.visits >= 1u) {
                        float q = std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f);
                        if (q_best - q <= 0.04f) ++cush;
                    }
                }
            }
            st.n_cushion = cush;
            float h_pi = 0.0f;
            if (total_v > 0) {
                for (int i = 0; i < rn.num_edges; ++i) {
                    const Edge& e = edges_[rn.first_edge + i];
                    if (e.visits > 0) {
                        float p = static_cast<float>(e.visits) * inv_v;
                        h_pi -= p * std::log(p);
                    }
                }
            }
            st.h_pi = std::max(0.0f, h_pi);
            uint8_t cas_a = team_heuristic(root_det, canon);
            st.q_cas = -1.0f;
            st.cas_fpu_fallback = false;
            if (res.team_mask.test(cas_a)) {
                st.q_cas = std::clamp(rn.v_prior - cfg.fpu_red, 0.0f, 1.0f);
                bool cas_visited = false;
                for (int i = 0; i < rn.num_edges; ++i) {
                    const Edge& e = edges_[rn.first_edge + i];
                    if (e.action == cas_a) {
                        if (e.visits > 0) {
                            st.q_cas = std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f);
                            cas_visited = true;
                        }
                        break;
                    }
                }
                st.cas_fpu_fallback = !cas_visited;
            }
            res.step_trace = st;
        }
        return res;
    }

    SearchOut search_grem(const GremObs& obs, const GremAZModel* model, const SearchCfg& cfg, FastRng& rng) {
        SearchOut res{};
        FastRng det_rng = rng;
        GremState root_det = det_from_grem(obs, det_rng);
        get_grem_actions(root_det, res.grem_acts);
        if (res.grem_acts.empty()) { res.action = 0; return res; }
        if (res.grem_acts.sz == 1) {
            res.action = res.grem_acts.d[0];
            res.pi[0] = 1.0f;
            float v = 0.5f;
            if (model) {
                ObsFeat ff;
                fill_grem_feat(obs, ff);
                v = model->grem.eval_value(ff);
            } else if (cfg.legacy_gaz1 && cfg.legacy_gaz1->loaded) {
                ObsFeat ff;
                fill_grem_feat(obs, ff);
                v = cfg.legacy_gaz1->eval_val(cfg.legacy_gaz1->grem_v, ff);
            } else {
                v = 1.0f - team_progress(root_det);
            }
            res.root_q = std::clamp(v, 0.0f, 1.0f);
            if (cfg.collect_trace) {
                res.step_trace = {true, res.root_q, res.root_q, res.root_q, res.root_q, 1, 0.0f, 0};
            }
            return res;
        }

        if (cfg.use_tactical) {
            int8_t fw = find_grem_immediate_win(root_det);
            if (fw >= 0) {
                res.action = static_cast<uint8_t>(fw);
                res.root_q = 1.0f;
                for (uint8_t i = 0; i < res.grem_acts.sz; ++i) if (res.grem_acts.d[i] == res.action) res.pi[i] = 1.0f;
                res.used_tactical = true;
                return res;
            }
        }

        reset();
        int32_t root = alloc_node(false, key_grem_obs(obs), 0.5f);
        expand_grem(root, obs, model, cfg.legacy_gaz1, cfg.dirichlet, cfg.dir_eps, rng);

        for (int sim = 0; sim < cfg.simulations; ++sim) {
            GremState d = det_from_grem(obs, rng);
            TeamCanon dc;
            run_sim(root, d, dc, model, cfg, rng);
        }

        const Node& rn = nodes_[root];
        int total_v = 0;
        float best_score = -1e30f;
        uint8_t best_a = res.grem_acts.d[0];
        float wsum = 0.0f;
        float weights[27]{};
        for (int i = 0; i < rn.num_edges; ++i) {
            const Edge& e = edges_[rn.first_edge + i];
            total_v += static_cast<int>(e.visits);
            float q = (e.visits > 0) ? (e.value_sum / static_cast<float>(e.visits)) : rn.v_prior;
            if (cfg.temperature > 0.05f && e.visits > 0) {
                weights[i] = std::pow(static_cast<float>(e.visits), 1.0f / cfg.temperature);
                wsum += weights[i];
            } else {
                float sc = static_cast<float>(e.visits) + 0.001f * q;
                if (sc > best_score) { best_score = sc; best_a = e.action; }
            }
        }
        float inv_v = (total_v > 0) ? (1.0f / static_cast<float>(total_v)) : 0.0f;
        for (int i = 0; i < rn.num_edges && i < res.grem_acts.sz; ++i) {
            res.pi[i] = static_cast<float>(edges_[rn.first_edge + i].visits) * inv_v;
        }
        if (cfg.temperature > 0.05f && wsum > 0.0f) {
            float pick = rng.next_float() * wsum, acc = 0.0f;
            for (int i = 0; i < rn.num_edges && i < res.grem_acts.sz; ++i) {
                acc += weights[i];
                if (pick <= acc) { best_a = edges_[rn.first_edge + i].action; break; }
            }
        }
        res.action = best_a;
        res.root_q = std::clamp((rn.visits > 0) ? (rn.value_sum / static_cast<float>(rn.visits)) : rn.v_prior, 0.0f, 1.0f);
        if (cfg.collect_trace) {
            GremStepTrace st{};
            st.valid = true;
            st.n_legal = res.grem_acts.sz;
            float q_root = std::clamp(res.root_q, 0.0f, 1.0f);
            float fpu_fb = std::clamp(rn.v_prior - cfg.fpu_red, 0.0f, 1.0f);
            uint32_t min_vis_best = std::max<uint32_t>(2u, static_cast<uint32_t>(std::ceil(0.02 * static_cast<double>(total_v))));
            int best_i = -1;
            float q_best = -1.0f;
            for (int i = 0; i < rn.num_edges; ++i) {
                const Edge& e = edges_[rn.first_edge + i];
                if (e.visits >= min_vis_best) {
                    float q = std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f);
                    if (best_i < 0 || q > q_best) { best_i = i; q_best = q; }
                }
            }
            if (best_i < 0) {
                for (int i = 0; i < rn.num_edges; ++i) {
                    const Edge& e = edges_[rn.first_edge + i];
                    if (e.visits >= 1u) {
                        float q = std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f);
                        if (best_i < 0 || q > q_best) { best_i = i; q_best = q; }
                    }
                }
            }
            if (best_i < 0) q_best = std::clamp(rn.v_prior, 0.0f, 1.0f);
            st.q_best = q_best;

            bool has_q2 = false;
            float q_2nd = -1.0f;
            for (int i = 0; i < rn.num_edges; ++i) {
                if (i == best_i) continue;
                const Edge& e = edges_[rn.first_edge + i];
                if (e.visits >= 2u) {
                    float q = std::min(q_best, std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f));
                    if (!has_q2 || q > q_2nd) { has_q2 = true; q_2nd = q; }
                }
            }
            if (!has_q2) {
                for (int i = 0; i < rn.num_edges; ++i) {
                    if (i == best_i) continue;
                    const Edge& e = edges_[rn.first_edge + i];
                    if (e.visits >= 1u) {
                        float q = std::min(q_best, std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f));
                        if (!has_q2 || q > q_2nd) { has_q2 = true; q_2nd = q; }
                    }
                }
            }
            st.q_2nd = has_q2 ? q_2nd : std::min(q_best, fpu_fb);

            float alt_sum = 0.0f;
            int n_alt = 0;
            for (int i = 0; i < rn.num_edges; ++i) {
                if (i == best_i) continue;
                const Edge& e = edges_[rn.first_edge + i];
                if (e.visits >= 1u) {
                    float q_sh = std::clamp((e.value_sum + 1.0f * q_root) / (static_cast<float>(e.visits) + 1.0f), 0.0f, 1.0f);
                    alt_sum += std::min(q_best, q_sh);
                    ++n_alt;
                }
            }
            st.q_top50 = (n_alt > 0) ? (alt_sum / static_cast<float>(n_alt)) : std::min(q_best, fpu_fb);

            uint8_t cush = 0;
            int n_cush_pool = 0;
            for (int i = 0; i < rn.num_edges; ++i) {
                const Edge& e = edges_[rn.first_edge + i];
                if (e.visits >= min_vis_best) {
                    float q = std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f);
                    ++n_cush_pool;
                    if (q_best - q <= 0.04f) ++cush;
                }
            }
            if (n_cush_pool == 0) {
                for (int i = 0; i < rn.num_edges; ++i) {
                    const Edge& e = edges_[rn.first_edge + i];
                    if (e.visits >= 1u) {
                        float q = std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f);
                        if (q_best - q <= 0.04f) ++cush;
                    }
                }
            }
            st.n_cushion = cush;
            float h_pi = 0.0f;
            if (total_v > 0) {
                for (int i = 0; i < rn.num_edges; ++i) {
                    const Edge& e = edges_[rn.first_edge + i];
                    if (e.visits > 0) {
                        float p = static_cast<float>(e.visits) * inv_v;
                        h_pi -= p * std::log(p);
                    }
                }
            }
            st.h_pi = std::max(0.0f, h_pi);
            uint8_t cas_a = grem_heuristic(root_det);
            st.q_cas = -1.0f;
            st.cas_fpu_fallback = false;
            if (res.grem_acts.contains(cas_a)) {
                st.q_cas = std::clamp(rn.v_prior - cfg.fpu_red, 0.0f, 1.0f);
                bool cas_visited = false;
                for (int i = 0; i < rn.num_edges; ++i) {
                    const Edge& e = edges_[rn.first_edge + i];
                    if (e.action == cas_a) {
                        if (e.visits > 0) {
                            st.q_cas = std::clamp(e.value_sum / static_cast<float>(e.visits), 0.0f, 1.0f);
                            cas_visited = true;
                        }
                        break;
                    }
                }
                st.cas_fpu_fallback = !cas_visited;
            }
            res.step_trace = st;
        }
        return res;
    }

private:
    struct Edge {
        uint8_t action = 0;
        uint32_t visits = 0;
        uint32_t avail = 0;
        float value_sum = 0.0f;
        float prior = 0.0f;
        int32_t first_link = -1;
    };
    struct ChildLink {
        HashKey key;
        bool is_team = true;
        int32_t node_idx = -1;
        int32_t next_link = -1;
    };
    struct Node {
        HashKey key;
        bool is_team = true;
        bool expanded = false;
        uint8_t num_edges = 0;
        uint32_t visits = 0;
        float value_sum = 0.0f;
        float v_prior = 0.5f;
        int32_t first_edge = -1;
    };

    std::vector<Node> nodes_;
    std::vector<Edge> edges_;
    std::vector<ChildLink> links_;

    void reset() noexcept { nodes_.clear(); edges_.clear(); links_.clear(); }

    int32_t alloc_node(bool is_team, const HashKey& k, float vp) noexcept {
        int32_t idx = static_cast<int32_t>(nodes_.size());
        Node n{}; n.key = k; n.is_team = is_team; n.v_prior = vp;
        nodes_.push_back(n);
        return idx;
    }

    static void add_dirichlet(float* p, int n, float eps, FastRng& rng) noexcept {
        if (n <= 1 || eps <= 0.0f) return;
        float alpha = std::clamp(10.0f / static_cast<float>(n), 0.15f, 1.0f);
        float noise[73]{}, sum = 0.0f;
        for (int i = 0; i < n; ++i) {
            float u = std::max(1e-6f, rng.next_float());
            float e = -std::log(u);
            float g = std::pow(e, 1.0f / std::max(0.25f, alpha));
            noise[i] = g; sum += g;
        }
        if (sum <= 0.0f) return;
        for (int i = 0; i < n; ++i) p[i] = (1.0f - eps) * p[i] + eps * (noise[i] / sum);
    }

    float expand_team(int32_t ni, const TeamObs& obs, const TeamCanon& canon, const GremAZModel* model, const Gaz1Model* g1, bool dir, float eps, FastRng& rng) noexcept {
        FastRng dummy(1234ULL);
        GremState det = det_from_team(obs, dummy);
        Vec<uint8_t, 40> acts; Mask73 mask;
        get_team_actions(det, canon, acts, &mask);
        float v_team = 0.5f;
        float priors[73]{};
        if (model) {
            ObsFeat feat; fill_team_feat(obs, feat);
            model->team.eval_both(feat, mask, v_team, priors);
        } else if (g1 && g1->loaded) {
            ObsFeat feat; fill_team_feat(obs, feat);
            g1->eval_team(feat, mask, v_team, priors);
        } else {
            v_team = team_progress(det);
            uint8_t ha = team_heuristic(det, canon);
            float sum = 0.0f;
            for (uint8_t i = 0; i < acts.sz; ++i) {
                priors[acts.d[i]] = (acts.d[i] == ha) ? 3.0f : 1.0f;
                sum += priors[acts.d[i]];
            }
            for (uint8_t i = 0; i < acts.sz; ++i) priors[acts.d[i]] /= sum;
        }
        float lp[40]{};
        for (uint8_t i = 0; i < acts.sz; ++i) lp[i] = priors[acts.d[i]];
        if (dir) add_dirichlet(lp, acts.sz, eps, rng);
        int32_t fe = static_cast<int32_t>(edges_.size());
        for (uint8_t i = 0; i < acts.sz; ++i) {
            Edge e{}; e.action = acts.d[i]; e.prior = lp[i];
            edges_.push_back(e);
        }
        nodes_[ni].first_edge = fe;
        nodes_[ni].num_edges = acts.sz;
        nodes_[ni].v_prior = v_team;
        nodes_[ni].expanded = true;
        return v_team;
    }

    float expand_grem(int32_t ni, const GremObs& obs, const GremAZModel* model, const Gaz1Model* g1, bool dir, float eps, FastRng& rng) noexcept {
        FastRng dummy(5678ULL);
        GremState det = det_from_grem(obs, dummy);
        Vec<uint8_t, 27> acts;
        get_grem_actions(det, acts);
        float v_grem = 0.5f;
        float lp[27]{};
        if (model) {
            ObsFeat feat; fill_grem_feat(obs, feat);
            model->grem.eval_both(feat, obs.gremlin_hand, acts, v_grem, lp);
        } else if (g1 && g1->loaded) {
            ObsFeat feat; fill_grem_feat(obs, feat);
            g1->eval_grem(feat, obs.gremlin_hand, acts, v_grem, lp);
        } else {
            v_grem = 1.0f - team_progress(det);
            uint8_t ha = grem_heuristic(det);
            float sum = 0.0f;
            for (uint8_t i = 0; i < acts.sz; ++i) {
                lp[i] = (acts.d[i] == ha) ? 3.0f : 1.0f;
                sum += lp[i];
            }
            for (uint8_t i = 0; i < acts.sz; ++i) lp[i] /= sum;
        }
        if (dir) add_dirichlet(lp, acts.sz, eps, rng);
        int32_t fe = static_cast<int32_t>(edges_.size());
        for (uint8_t i = 0; i < acts.sz; ++i) {
            Edge e{}; e.action = acts.d[i]; e.prior = lp[i];
            edges_.push_back(e);
        }
        nodes_[ni].first_edge = fe;
        nodes_[ni].num_edges = acts.sz;
        nodes_[ni].v_prior = v_grem;
        nodes_[ni].expanded = true;
        return 1.0f - v_grem;
    }

    int32_t find_or_create_child(int32_t edge_idx, bool is_team, const HashKey& k) noexcept {
        int32_t li = edges_[edge_idx].first_link;
        while (li >= 0) {
            if (links_[li].is_team == is_team && links_[li].key == k) return links_[li].node_idx;
            li = links_[li].next_link;
        }
        int32_t child = alloc_node(is_team, k, 0.5f);
        int32_t nl = static_cast<int32_t>(links_.size());
        ChildLink cl{k, is_team, child, edges_[edge_idx].first_link};
        links_.push_back(cl);
        edges_[edge_idx].first_link = nl;
        return child;
    }

    void run_sim(int32_t root, GremState& d, TeamCanon& dc, const GremAZModel* model, const SearchCfg& cfg, FastRng& rng) noexcept {
        struct PathItem { int32_t node_idx; int32_t edge_idx; bool is_team; };
        PathItem path[48];
        int plen = 0;
        int32_t cur = root;
        float leaf_v_team = 0.5f;
        const Gaz1Model* g1 = cfg.legacy_gaz1;

        for (int depth = 0; depth < cfg.max_depth; ++depth) {
            if (d.phase == GPhase::TEAM_WIN) { leaf_v_team = 1.0f; break; }
            if (d.phase == GPhase::GREMLIN_WIN) { leaf_v_team = 0.0f; break; }
            bool is_team = (d.phase != GPhase::GREMLIN_TURN);

            if (!nodes_[cur].expanded) {
                if (is_team) leaf_v_team = expand_team(cur, to_team_obs(d), dc, model, g1, false, 0.0f, rng);
                else leaf_v_team = expand_grem(cur, to_grem_obs(d), model, g1, false, 0.0f, rng);
                if (!model && (!g1 || !g1->loaded)) {
                    for (int k = 0; k < 18 && d.phase != GPhase::TEAM_WIN && d.phase != GPhase::GREMLIN_WIN; ++k) {
                        if (d.phase == GPhase::GREMLIN_TURN) apply_grem_action(d, grem_heuristic(d));
                        else apply_team_action(d, dc, team_heuristic(d, dc));
                    }
                    leaf_v_team = (d.phase == GPhase::TEAM_WIN) ? 1.0f : ((d.phase == GPhase::GREMLIN_WIN) ? 0.0f : team_progress(d));
                }
                break;
            }

            int32_t chosen_e = -1;
            uint8_t chosen_a = 0;
            if (is_team) {
                Vec<uint8_t, 40> legal; Mask73 lm;
                get_team_actions(d, dc, legal, &lm);
                if (legal.empty()) { leaf_v_team = 0.0f; break; }
                uint32_t avail_n = 0;
                const Node& nd = nodes_[cur];
                for (int i = 0; i < nd.num_edges; ++i) {
                    Edge& e = edges_[nd.first_edge + i];
                    if (lm.test(e.action)) { ++e.avail; avail_n += e.visits; }
                }
                float fpu = std::max(0.0f, nd.v_prior - ((cur == root) ? 0.0f : cfg.fpu_red));
                float sqn = std::sqrt(static_cast<float>(avail_n + 1));
                float bs = -1e30f;
                for (int i = 0; i < nd.num_edges; ++i) {
                    const Edge& e = edges_[nd.first_edge + i];
                    if (!lm.test(e.action)) continue;
                    float q = (e.visits > 0) ? (e.value_sum / static_cast<float>(e.visits)) : fpu;
                    float u = cfg.c_puct * e.prior * sqn / static_cast<float>(1 + e.visits);
                    if (q + u > bs) { bs = q + u; chosen_e = nd.first_edge + i; chosen_a = e.action; }
                }
                if (chosen_e < 0) { leaf_v_team = nd.v_prior; break; }
                apply_team_action(d, dc, chosen_a);
            } else {
                Vec<uint8_t, 27> legal;
                get_grem_actions(d, legal);
                if (legal.empty()) { leaf_v_team = 1.0f; break; }
                uint32_t avail_n = 0;
                const Node& nd = nodes_[cur];
                auto is_leg = [&](uint8_t a) { for (uint8_t j = 0; j < legal.sz; ++j) if (legal.d[j] == a) return true; return false; };
                for (int i = 0; i < nd.num_edges; ++i) {
                    Edge& e = edges_[nd.first_edge + i];
                    if (is_leg(e.action)) { ++e.avail; avail_n += e.visits; }
                }
                float fpu = std::max(0.0f, nd.v_prior - ((cur == root) ? 0.0f : cfg.fpu_red));
                float sqn = std::sqrt(static_cast<float>(avail_n + 1));
                float bs = -1e30f;
                for (int i = 0; i < nd.num_edges; ++i) {
                    const Edge& e = edges_[nd.first_edge + i];
                    if (!is_leg(e.action)) continue;
                    float q = (e.visits > 0) ? (e.value_sum / static_cast<float>(e.visits)) : fpu;
                    float u = cfg.c_puct * e.prior * sqn / static_cast<float>(1 + e.visits);
                    if (q + u > bs) { bs = q + u; chosen_e = nd.first_edge + i; chosen_a = e.action; }
                }
                if (chosen_e < 0) { leaf_v_team = 1.0f - nd.v_prior; break; }
                apply_grem_action(d, chosen_a);
            }

            path[plen++] = {cur, chosen_e, is_team};
            if (d.phase == GPhase::TEAM_WIN) { leaf_v_team = 1.0f; break; }
            if (d.phase == GPhase::GREMLIN_WIN) { leaf_v_team = 0.0f; break; }
            if (depth + 1 >= cfg.max_depth) {
                if (model) {
                    ObsFeat ff;
                    if (d.phase == GPhase::GREMLIN_TURN) { fill_grem_feat(to_grem_obs(d), ff); leaf_v_team = 1.0f - model->grem.eval_value(ff); }
                    else { fill_team_feat(to_team_obs(d), ff); leaf_v_team = model->team.eval_value(ff); }
                } else if (g1 && g1->loaded) {
                    ObsFeat ff;
                    if (d.phase == GPhase::GREMLIN_TURN) { fill_grem_feat(to_grem_obs(d), ff); leaf_v_team = 1.0f - g1->eval_val(g1->grem_v, ff); }
                    else { fill_team_feat(to_team_obs(d), ff); leaf_v_team = g1->eval_val(g1->team_v, ff); }
                } else {
                    leaf_v_team = team_progress(d);
                }
                break;
            }
            bool nxt_team = (d.phase != GPhase::GREMLIN_TURN);
            HashKey nk = nxt_team ? key_team_obs(to_team_obs(d), dc) : key_grem_obs(to_grem_obs(d));
            cur = find_or_create_child(chosen_e, nxt_team, nk);
        }

        for (int i = 0; i < plen; ++i) {
            float v = path[i].is_team ? leaf_v_team : (1.0f - leaf_v_team);
            nodes_[path[i].node_idx].visits++;
            nodes_[path[i].node_idx].value_sum += v;
            edges_[path[i].edge_idx].visits++;
            edges_[path[i].edge_idx].value_sum += v;
        }
        if (plen == 0) {
            float v = nodes_[root].is_team ? leaf_v_team : (1.0f - leaf_v_team);
            nodes_[root].visits++;
            nodes_[root].value_sum += v;
        }
    }
};

// ---------------------------------------------------------------------------
// GAZ2 Training Loop: Aux Targets + Historical Opponent Pool (70% latest / 30% past)
// ---------------------------------------------------------------------------
struct TeamSample { ObsFeat f; Mask73 legal; float pi[TEAM_ACTS]{}; float z = 0.0f; GazAux aux{}; bool has_pol = false; };
struct GremSample { ObsFeat f; Vec<uint8_t, 3> hand; Vec<uint8_t, 27> acts; float pi[27]{}; float z = 0.0f; GazAux aux{}; bool has_pol = false; };

struct GremTrainConfig {
    std::string out_path = "gaz.bin";
    std::string init_model_path;
    int gens = 8;
    int gpg = 600;
    int gen0_games = 1000;
    int threads = 4;
    GremConfig base_cfg{};
    uint8_t min_m = 6;
    uint8_t max_m = 9;
    uint8_t min_c = 6;
    uint8_t max_c = 6;
    int fast_sims = 48;
    int full_sims = 160;
    uint64_t seed = 2026ULL;

    bool skip_gen0 = false;
    float lr_scale = 1.0f;
    float l2sp = 0.0f;
    bool early_stop = false;
    bool freeze_team = false;
    bool freeze_grem = false;
    int val_pairs = 24;
    int val_sims = 48;
    int steps_override = 0;
};

struct GremValGateStats {
    double dup_score = 0.5;
    double brier_t = 0.0;
    double brier_g = 0.0;
    double val_brier = 0.0;
};

static GremValGateStats eval_gremlin_dup_gate(
    uint8_t tc_n,
    const GremConfig& cfg,
    const GremAZModel& cand,
    const GremAZModel& anchor,
    int pairs,
    int sims,
    int threads,
    uint32_t seed_start) {
    GremValGateStats out{};
    if (pairs <= 0) return out;
    int nt = std::max(1, std::min(threads, pairs));
    std::vector<int> ct_win(static_cast<size_t>(pairs), 0);
    std::vector<int> cg_win(static_cast<size_t>(pairs), 0);
    std::vector<double> bt_sum(static_cast<size_t>(pairs), 0.0);
    std::vector<size_t> bt_cnt(static_cast<size_t>(pairs), 0);
    std::vector<double> bg_sum(static_cast<size_t>(pairs), 0.0);
    std::vector<size_t> bg_cnt(static_cast<size_t>(pairs), 0);

    std::vector<std::thread> ws;
    for (int t = 0; t < nt; ++t) {
        ws.emplace_back([&, t]() {
            GremISMCTS mcts;
            SearchCfg sc{};
            sc.simulations = sims;
            sc.use_tactical = true;
            sc.dirichlet = false;
            sc.temperature = 0.0f;
            for (int gi = t; gi < pairs; gi += nt) {
                uint32_t sd = seed_start + static_cast<uint32_t>(gi);
                int8_t gh = static_cast<int8_t>(gi % 4);
                // Match A: cand Team vs anchor Gremlin
                {
                    FastRng rng(90901ULL + static_cast<uint64_t>(sd) * 37ULL);
                    GremState s = create_initial(tc_n, sd, gh, cfg);
                    TeamCanon tc;
                    std::vector<float> vr;
                    uint8_t last_r = 0;
#ifdef GAZ2_ALL4_MODE
                    for (int st = 0; st < 300 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
#else
                    for (int st = 0; st < 200 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
#endif
                        if (s.phase == GPhase::GREMLIN_TURN) {
                            apply_grem_action(s, mcts.search_grem(to_grem_obs(s), &anchor, sc, rng).action);
                        } else {
                            bool need_v = (s.round_num > last_r);
                            SearchOut so = mcts.search_team(to_team_obs(s), tc, &cand, sc, rng);
                            if (need_v) { vr.push_back(std::clamp(so.root_q, 0.0f, 1.0f)); last_r = s.round_num; }
                            apply_team_action(s, tc, so.action);
                        }
                    }
                    int won = (s.phase == GPhase::TEAM_WIN) ? 1 : 0;
                    ct_win[static_cast<size_t>(gi)] = won;
                    double y = static_cast<double>(won);
                    double bs = 0.0;
                    for (float v : vr) { double d = static_cast<double>(v) - y; bs += d * d; }
                    bt_sum[static_cast<size_t>(gi)] = bs;
                    bt_cnt[static_cast<size_t>(gi)] = vr.size();
                }
                // Match B: anchor Team vs cand Gremlin (identical RNG seed so cand==anchor yields exact 0.5000)
                {
                    FastRng rng(90901ULL + static_cast<uint64_t>(sd) * 37ULL);
                    GremState s = create_initial(tc_n, sd, gh, cfg);
                    TeamCanon tc;
                    std::vector<float> vrg;
                    uint8_t last_r = 0;
#ifdef GAZ2_ALL4_MODE
                    for (int st = 0; st < 300 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
#else
                    for (int st = 0; st < 200 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
#endif
                        if (s.phase == GPhase::GREMLIN_TURN) {
                            bool need_v = (s.round_num > last_r);
                            SearchOut so = mcts.search_grem(to_grem_obs(s), &cand, sc, rng);
                            if (need_v) { vrg.push_back(std::clamp(so.root_q, 0.0f, 1.0f)); last_r = s.round_num; }
                            apply_grem_action(s, so.action);
                        } else {
                            apply_team_action(s, tc, mcts.search_team(to_team_obs(s), tc, &anchor, sc, rng).action);
                        }
                    }
                    int won = (s.phase == GPhase::GREMLIN_WIN) ? 1 : 0;
                    cg_win[static_cast<size_t>(gi)] = won;
                    double y = static_cast<double>(won);
                    double bs = 0.0;
                    for (float v : vrg) { double d = static_cast<double>(v) - y; bs += d * d; }
                    bg_sum[static_cast<size_t>(gi)] = bs;
                    bg_cnt[static_cast<size_t>(gi)] = vrg.size();
                }
            }
        });
    }
    for (auto& w : ws) w.join();

    int tw = 0, gw = 0;
    double t_bs = 0.0, g_bs = 0.0;
    size_t t_cn = 0, g_cn = 0;
    for (int i = 0; i < pairs; ++i) {
        tw += ct_win[static_cast<size_t>(i)];
        gw += cg_win[static_cast<size_t>(i)];
        t_bs += bt_sum[static_cast<size_t>(i)];
        t_cn += bt_cnt[static_cast<size_t>(i)];
        g_bs += bg_sum[static_cast<size_t>(i)];
        g_cn += bg_cnt[static_cast<size_t>(i)];
    }
    out.dup_score = static_cast<double>(tw + gw) / static_cast<double>(2 * pairs);
    out.brier_t = (t_cn > 0) ? (t_bs / static_cast<double>(t_cn)) : 0.0;
    out.brier_g = (g_cn > 0) ? (g_bs / static_cast<double>(g_cn)) : 0.0;
    out.val_brier = 0.5 * (out.brier_t + out.brier_g);
    return out;
}

static void train(const GremTrainConfig& tcfg) {
    const bool is_finetune = !tcfg.init_model_path.empty();
    if (tcfg.skip_gen0 && !is_finetune) {
        throw std::runtime_error("--skip-gen0 requires --init-model");
    }
    if (tcfg.l2sp > 0.0f && !is_finetune) {
        throw std::runtime_error("--l2sp > 0 requires --init-model");
    }

    GremAZModel model;
    std::vector<float> theta_base_t, theta_base_g;
    std::string init_sha;
    std::vector<GremAZModel> hist_pool;
    bool hist_pool_seeded = false;

    if (is_finetune) {
        if (!model.load(tcfg.init_model_path)) {
            throw std::runtime_error("Failed to load --init-model: " + tcfg.init_model_path);
        }
        init_sha = shabbat::sha256_file_hex(tcfg.init_model_path);
        theta_base_t = model.team.params;
        theta_base_g = model.grem.params;
        hist_pool.push_back(model);
        hist_pool_seeded = true;
    } else {
        model.init(tcfg.seed);
    }

    const GremAZModel anchor = model;
    AdamW opt_t, opt_g;
    opt_t.init(Gaz2TeamNet::PARAM_COUNT);
    opt_g.init(Gaz2GremNet::PARAM_COUNT);

    std::vector<TeamSample> tbuf;
    std::vector<GremSample> gbuf;
    tbuf.reserve(120000);
    gbuf.reserve(60000);
    std::vector<std::string> gen_logs;
    int mspan = std::max(1, int(tcfg.max_m) - int(tcfg.min_m) + 1);
    int cspan = std::max(1, int(tcfg.max_c) - int(tcfg.min_c) + 1);
    const uint8_t val_m = static_cast<uint8_t>((int(tcfg.min_m) + int(tcfg.max_m)) / 2);

    bool has_baseline = false;
    double baseline_val_brier = 0.0;
    double best_score = -1e9;
    double prev_brier = 0.0;
    double prev_dup = 0.5;
    int plateau_streak = 0;
    bool early_stopped = false;

    auto write_train_json = [&]() {
        std::ofstream log(tcfg.out_path + ".train.json");
        std::string g_sha = shabbat::sha256_file_hex(tcfg.out_path);
        GremFullConfig base_fc{tcfg.min_m, tcfg.base_cfg};
        log << "{\"config\":\"" << cfg_label(tcfg.base_cfg)
            << "\",\"min_m\":" << int(tcfg.min_m) << ",\"max_m\":" << int(tcfg.max_m)
            << ",\"min_c\":" << int(tcfg.min_c) << ",\"max_c\":" << int(tcfg.max_c)
            << ",\"is_finetune\":" << (is_finetune ? "true" : "false")
            << ",\"skip_gen0\":" << (tcfg.skip_gen0 ? "true" : "false")
            << ",\"init_model_sha256\":" << (init_sha.empty() ? "null" : ("\"" + init_sha + "\""))
            << ",\"lr_scale\":" << tcfg.lr_scale
            << ",\"l2sp\":" << tcfg.l2sp
            << ",\"freeze_team\":" << (tcfg.freeze_team ? "true" : "false")
            << ",\"freeze_grem\":" << (tcfg.freeze_grem ? "true" : "false")
            << ",\"hist_pool_seeded\":" << (hist_pool_seeded ? "true" : "false")
            << ",\"early_stop_enabled\":" << (tcfg.early_stop ? "true" : "false")
            << ",\"early_stopped\":" << (early_stopped ? "true" : "false")
            << ",\"baseline_val_brier\":";
        if (has_baseline) log << baseline_val_brier; else log << "null";
        log << ",\"support_manifest\":{\"model_sha256\":" << (g_sha.empty() ? "null" : ("\"" + g_sha + "\""))
#ifdef GAZ2_ALL4_MODE
            << ",\"feature_schema_version\":\"gaz2_all4_36x112\""
#else
            << ",\"feature_schema_version\":\"gaz2_v1_32x96\""
#endif
            << ",\"base_config\":" << grem_config_to_json(base_fc)
            << ",\"varied_ranges\":{\"total_chores\":[" << int(tcfg.min_m) << "," << int(tcfg.max_m)
            << "],\"clock_len\":[" << int(tcfg.min_c) << "," << int(tcfg.max_c) << "]}"
            << ",\"collision_groups\":[],\"unencoded_fields\":[\"box_aviel\",\"allow_lure\"]}"
            << ",\"generations\":[";
        for (size_t i = 0; i < gen_logs.size(); ++i) log << (i ? "," : "") << gen_logs[i];
        log << "]}\n";
    };

    if (is_finetune && tcfg.gens > 0) {
        // Save initial baseline checkpoint immediately so degraded updates cannot overwrite it
        if (!model.save(tcfg.out_path)) {
            throw std::runtime_error("Failed to write initial baseline checkpoint: " + tcfg.out_path);
        }
        GremValGateStats base_vs = eval_gremlin_dup_gate(
            val_m, tcfg.base_cfg, anchor, anchor, tcfg.val_pairs, tcfg.val_sims, tcfg.threads, 500000u);
        has_baseline = true;
        baseline_val_brier = base_vs.val_brier;
        best_score = base_vs.dup_score - 1.0 * base_vs.val_brier;
        prev_brier = base_vs.val_brier;
        prev_dup = base_vs.dup_score;
    }

    std::cout << "=== GAZ2 Grid-ResNet Training (Team=" << Gaz2TeamNet::PARAM_COUNT
              << " + Grem=" << Gaz2GremNet::PARAM_COUNT << " = "
              << (Gaz2TeamNet::PARAM_COUNT + Gaz2GremNet::PARAM_COUNT)
              << " params, finetune=" << (is_finetune ? 1 : 0)
              << ", skip_gen0=" << (tcfg.skip_gen0 ? 1 : 0)
              << ", l2sp=" << tcfg.l2sp
              << ", freeze_t=" << (tcfg.freeze_team ? 1 : 0)
              << ", freeze_g=" << (tcfg.freeze_grem ? 1 : 0) << ") ===\n" << std::flush;

    const int start_gen = tcfg.skip_gen0 ? 1 : 0;
    const int end_gen = tcfg.skip_gen0 ? tcfg.gens : (tcfg.gens - 1);

    for (int gen = start_gen; gen <= end_gen; ++gen) {
        auto t0 = std::chrono::steady_clock::now();
        int ng = (gen == 0) ? tcfg.gen0_games : tcfg.gpg;
        const GremAZModel* cur_mp = (gen == 0 && !is_finetune) ? nullptr : &model;
        const int pool_sz = static_cast<int>(hist_pool.size());
        std::vector<std::vector<TeamSample>> per_game_t(static_cast<size_t>(std::max(0, ng)));
        std::vector<std::vector<GremSample>> per_game_g(static_cast<size_t>(std::max(0, ng)));
        std::atomic<int> tw{0}, bal{0}, clk{0}, pool_games{0};
        std::atomic<long long> tot_r{0};

        int nt_sp = std::max(1, std::min(tcfg.threads, std::max(1, ng)));
        std::vector<std::thread> ws;
        for (int t = 0; t < nt_sp; ++t) {
            ws.emplace_back([&, t]() {
                GremISMCTS mcts;
                for (int gi = t; gi < ng; gi += nt_sp) {
                    FastRng rng(tcfg.seed + static_cast<uint64_t>(gen + 1) * 1000003ULL + static_cast<uint64_t>(gi) * 7919ULL);
                    GremConfig cfg = tcfg.base_cfg;
                    cfg.clock_len = static_cast<uint8_t>(tcfg.min_c + ((gi / 4) % cspan));
                    uint8_t tc_n = static_cast<uint8_t>(tcfg.min_m + ((gi / (4 * cspan)) % mspan));
                    GremState s = create_initial(tc_n, 4000000u + static_cast<uint32_t>(gen) * 50000u + static_cast<uint32_t>(gi), static_cast<int8_t>(gi % 4), cfg);
                    TeamCanon tc;

                    // 70% latest vs latest, 15% latest Team vs past Gremlin, 15% past Team vs latest Gremlin
                    const GremAZModel* team_mp = cur_mp;
                    const GremAZModel* grem_mp = cur_mp;
                    bool rec_team = true, rec_grem = true;
                    if (gaz_should_use_hist_pool(gen, is_finetune, pool_sz)) {
                        int r100 = gi % 20;
                        if (r100 >= 14 && r100 < 17) {
                            grem_mp = &hist_pool[rng.next_below(static_cast<uint32_t>(pool_sz))];
                            rec_grem = false;
                            pool_games.fetch_add(1);
                        } else if (r100 >= 17) {
                            team_mp = &hist_pool[rng.next_below(static_cast<uint32_t>(pool_sz))];
                            rec_team = false;
                            pool_games.fetch_add(1);
                        }
                    }

                    std::vector<TeamSample> ep_t; std::vector<GremSample> ep_g;
#ifdef GAZ2_ALL4_MODE
                    for (int st = 0; st < 300 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
#else
                    for (int st = 0; st < 180 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
#endif
                        bool full = (rng.next_float() < (gen == 0 ? 0.35f : 0.30f));
                        SearchCfg sc{};
                        sc.simulations = full ? (gen == 0 ? 64 : tcfg.full_sims) : (gen == 0 ? 24 : tcfg.fast_sims);
                        sc.dirichlet = full;
                        sc.temperature = (s.round_num <= 2) ? 0.55f : 0.12f;
                        sc.use_tactical = true;
                        if (s.phase == GPhase::GREMLIN_TURN) {
                            GremObs go = to_grem_obs(s);
                            SearchOut out = mcts.search_grem(go, grem_mp, sc, rng);
                            if (rec_grem && !out.grem_acts.empty()) {
                                GremSample gs{};
                                fill_grem_feat(go, gs.f);
                                gs.hand = go.gremlin_hand;
                                gs.acts = out.grem_acts;
                                gs.has_pol = full && (out.grem_acts.sz >= 2);
                                if (gs.has_pol) std::memcpy(gs.pi, out.pi, sizeof(float) * 27);
                                ep_g.push_back(gs);
                            }
                            apply_grem_action(s, out.action);
                        } else {
                            TeamObs to = to_team_obs(s);
                            SearchOut out = mcts.search_team(to, tc, team_mp, sc, rng);
                            if (rec_team && out.team_mask.count() >= 1) {
                                TeamSample ts{};
                                fill_team_feat(to, ts.f);
                                ts.legal = out.team_mask;
                                ts.has_pol = full && (out.team_mask.count() >= 2);
                                if (ts.has_pol) std::memcpy(ts.pi, out.pi, sizeof(float) * TEAM_ACTS);
                                ep_t.push_back(ts);
                            }
                            apply_team_action(s, tc, out.action);
                        }
                    }
                    bool won_t = (s.phase == GPhase::TEAM_WIN);
                    float zt = won_t ? 1.0f : 0.0f;
                    if (won_t) tw.fetch_add(1);
                    else if (s.loss == GLoss::TOTAL_BALAGAN) bal.fetch_add(1);
                    else if (s.loss == GLoss::SHABBAT_CLOCK) clk.fetch_add(1);
                    tot_r.fetch_add(s.round_num);

                    uint8_t m_left = static_cast<uint8_t>(std::max(0, int(s.total_chores) - int(s.done_chores.sz)));
                    int spare_clk = won_t ? std::max(0, int(s.clock_rem()) - 1 + int(s.clock_shields.sz)) : 0;
                    GazAux aux{};
                    aux.missions_left_frac = std::clamp(float(m_left) / float(std::max<uint8_t>(1, s.total_chores)), 0.0f, 1.0f);
                    aux.spare_clocks_frac = std::clamp(float(spare_clk) / float(std::max<uint8_t>(1, s.cfg.clock_len)), 0.0f, 1.0f);
                    aux.blocked_frac = std::clamp(float(count_blocked_rooms(s.rooms_mask)) / 9.0f, 0.0f, 1.0f);

                    for (auto& x : ep_t) { x.z = zt; x.aux = aux; }
                    for (auto& x : ep_g) { x.z = 1.0f - zt; x.aux = aux; }
                    per_game_t[static_cast<size_t>(gi)] = std::move(ep_t);
                    per_game_g[static_cast<size_t>(gi)] = std::move(ep_g);
                }
            });
        }
        for (auto& w : ws) w.join();
        if (gen == 1 && !tcfg.skip_gen0) {
            tbuf.clear();
            gbuf.clear();
            opt_t.init(Gaz2TeamNet::PARAM_COUNT);
            opt_g.init(Gaz2GremNet::PARAM_COUNT);
        }
        for (int gi = 0; gi < ng; ++gi) {
            auto& xt = per_game_t[static_cast<size_t>(gi)];
            auto& xg = per_game_g[static_cast<size_t>(gi)];
            tbuf.insert(tbuf.end(), xt.begin(), xt.end());
            gbuf.insert(gbuf.end(), xg.begin(), xg.end());
        }
        if (tbuf.size() > 120000) tbuf.erase(tbuf.begin(), tbuf.begin() + static_cast<ptrdiff_t>(tbuf.size() - 120000));
        if (gbuf.size() > 60000) gbuf.erase(gbuf.begin(), gbuf.begin() + static_cast<ptrdiff_t>(gbuf.size() - 60000));

        // Parallel Mini-Batch AdamW Updates (Cosine LR + Differential Trunk LR + L2-SP + Freeze)
        FastRng sr(tcfg.seed + 77777ULL + static_cast<uint64_t>(gen));
        const float lr = gaz_gen_lr(gen, tcfg.gens, tcfg.skip_gen0, is_finetune, tcfg.lr_scale);
        const float trunk_lr_scale = (is_finetune && gen == 1) ? 0.25f : 1.0f;
        const size_t trunk_end = (is_finetune && gen == 1) ? GazTrunkLayout::OFF_W_TRUNK : 0u;
        const std::vector<float>* l2sp_t = (is_finetune && tcfg.l2sp > 0.0f) ? &theta_base_t : nullptr;
        const std::vector<float>* l2sp_g = (is_finetune && tcfg.l2sp > 0.0f) ? &theta_base_g : nullptr;
        const int steps = (tcfg.steps_override > 0)
            ? tcfg.steps_override
            : ((gen == 0) ? 320 : (is_finetune ? 160 : 280));
        constexpr int BS = 128;

        const bool train_team = !tcfg.freeze_team && !tbuf.empty();
        const bool train_grem = !tcfg.freeze_grem && !gbuf.empty();

        std::vector<std::vector<float>> t_gt(static_cast<size_t>(tcfg.threads), std::vector<float>(Gaz2TeamNet::PARAM_COUNT));
        std::vector<std::vector<float>> t_gg(static_cast<size_t>(tcfg.threads), std::vector<float>(Gaz2GremNet::PARAM_COUNT));
        std::vector<float> sum_gt(Gaz2TeamNet::PARAM_COUNT), sum_gg(Gaz2GremNet::PARAM_COUNT);
        double ltv = 0, ltp = 0, lgv = 0, lgp = 0;
        size_t tp_n = 0, gp_n = 0;

        for (int step = 0; step < steps; ++step) {
            uint32_t t_idx[BS]{}, g_idx[BS]{};
            for (int b = 0; b < BS; ++b) {
                if (train_team) t_idx[b] = sr.next_below(static_cast<uint32_t>(tbuf.size()));
                if (train_grem) g_idx[b] = sr.next_below(static_cast<uint32_t>(gbuf.size()));
            }
            std::vector<double> tvl(static_cast<size_t>(tcfg.threads), 0), tpl(static_cast<size_t>(tcfg.threads), 0);
            std::vector<double> gvl(static_cast<size_t>(tcfg.threads), 0), gpl(static_cast<size_t>(tcfg.threads), 0);
            std::vector<size_t> tpc(static_cast<size_t>(tcfg.threads), 0), gpc(static_cast<size_t>(tcfg.threads), 0);
            std::vector<std::thread> bws;
            for (int tid = 0; tid < tcfg.threads; ++tid) {
                bws.emplace_back([&, tid]() {
                    auto& gt = t_gt[static_cast<size_t>(tid)];
                    auto& gg = t_gg[static_cast<size_t>(tid)];
                    if (train_team) std::fill(gt.begin(), gt.end(), 0.0f);
                    if (train_grem) std::fill(gg.begin(), gg.end(), 0.0f);
                    for (int b = tid; b < BS; b += tcfg.threads) {
                        if (train_team) {
                            const auto& s1 = tbuf[t_idx[b]];
                            float vl = 0, pl = 0;
                            model.team.forward_backward(s1.f, s1.z, s1.aux, s1.has_pol, s1.legal, s1.pi, gt.data(), 0.25f, &vl, &pl);
                            tvl[static_cast<size_t>(tid)] += vl;
                            if (s1.has_pol) { tpl[static_cast<size_t>(tid)] += pl; ++tpc[static_cast<size_t>(tid)]; }
                        }
                        if (train_grem) {
                            const auto& s2 = gbuf[g_idx[b]];
                            float vl2 = 0, pl2 = 0;
                            model.grem.forward_backward(s2.f, s2.z, s2.aux, s2.has_pol, s2.hand, s2.acts, s2.pi, gg.data(), 0.25f, &vl2, &pl2);
                            gvl[static_cast<size_t>(tid)] += vl2;
                            if (s2.has_pol) { gpl[static_cast<size_t>(tid)] += pl2; ++gpc[static_cast<size_t>(tid)]; }
                        }
                    }
                });
            }
            for (auto& w : bws) w.join();
            float inv_bs = 1.0f / static_cast<float>(BS);
            if (train_team) {
                std::fill(sum_gt.begin(), sum_gt.end(), 0.0f);
                for (int tid = 0; tid < tcfg.threads; ++tid) {
                    ltv += tvl[static_cast<size_t>(tid)];
                    ltp += tpl[static_cast<size_t>(tid)];
                    tp_n += tpc[static_cast<size_t>(tid)];
                    for (size_t k = 0; k < Gaz2TeamNet::PARAM_COUNT; ++k) sum_gt[k] += t_gt[static_cast<size_t>(tid)][k];
                }
                for (float& x : sum_gt) x *= inv_bs;
                opt_t.update(model.team.params, sum_gt, lr, 1e-4f, 2.0f, trunk_end, trunk_lr_scale, l2sp_t, tcfg.l2sp);
            }
            if (train_grem) {
                std::fill(sum_gg.begin(), sum_gg.end(), 0.0f);
                for (int tid = 0; tid < tcfg.threads; ++tid) {
                    lgv += gvl[static_cast<size_t>(tid)];
                    lgp += gpl[static_cast<size_t>(tid)];
                    gp_n += gpc[static_cast<size_t>(tid)];
                    for (size_t k = 0; k < Gaz2GremNet::PARAM_COUNT; ++k) sum_gg[k] += t_gg[static_cast<size_t>(tid)][k];
                }
                for (float& x : sum_gg) x *= inv_bs;
                opt_g.update(model.grem.params, sum_gg, lr, 1e-4f, 2.0f, trunk_end, trunk_lr_scale, l2sp_g, tcfg.l2sp);
            }
        }

        // Save per-generation snapshot
        model.save(tcfg.out_path + ".gen" + std::to_string(gen) + ".bin");

        bool saved_best = false;
        double val_dup_score = 0.5;
        double val_brier = 0.0;
        bool trigger_early_stop = false;

        if (is_finetune) {
            GremValGateStats vs = eval_gremlin_dup_gate(
                val_m, tcfg.base_cfg, model, anchor, tcfg.val_pairs, tcfg.val_sims, tcfg.threads, 500000u);
            val_dup_score = vs.dup_score;
            val_brier = vs.val_brier;
            double score = val_dup_score - 1.0 * val_brier;
            double min_dup = std::max(
                0.35,
                0.50 - 1.25 * 0.5 / std::sqrt(static_cast<double>(2 * std::max(1, tcfg.val_pairs))));
            if (score > best_score + 1e-9 && val_dup_score >= min_dup) {
                best_score = score;
                model.save(tcfg.out_path);
                saved_best = true;
            }
            if (tcfg.early_stop && gen >= 1) {
                double brier_improv = prev_brier - val_brier;
                double dup_delta = std::fabs(val_dup_score - prev_dup);
                if (brier_improv < 0.005 && dup_delta < 0.02) {
                    ++plateau_streak;
                } else {
                    plateau_streak = 0;
                }
                prev_brier = val_brier;
                prev_dup = val_dup_score;
                if (plateau_streak >= 2) {
                    early_stopped = true;
                    trigger_early_stop = true;
                }
            }
        } else {
            model.save(tcfg.out_path);
            saved_best = true;
        }

        if (gen >= 1) {
            hist_pool.push_back(model);
            if (hist_pool.size() > 8) hist_pool.erase(hist_pool.begin());
        }

        double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        double twr = static_cast<double>(tw.load()) / std::max(1, ng);
        double ar = static_cast<double>(tot_r.load()) / std::max(1, ng);
        double denom = static_cast<double>(std::max(1, steps)) * BS;
        double t_pl = tp_n ? (ltp / tp_n) : 0.0;
        double g_pl = gp_n ? (lgp / gp_n) : 0.0;
        std::cout << "[GAZ2 " << cfg_label(tcfg.base_cfg) << " Gen " << gen << "] team_wr=" << std::fixed << std::setprecision(3) << twr
                  << " clk=" << clk.load() << " bal=" << bal.load()
                  << " avgR=" << std::setprecision(2) << ar
                  << " tloss=(" << std::setprecision(3) << (ltv / denom) << "," << t_pl << ")"
                  << " gloss=(" << (lgv / denom) << "," << g_pl << ")"
                  << " val=(" << val_dup_score << "," << val_brier << ")"
                  << " pool=" << hist_pool.size() << "(g=" << pool_games.load() << ")"
                  << " buf=(" << tbuf.size() << "," << gbuf.size() << ")"
                  << " best=" << (saved_best ? "YES" : "no")
                  << " sec=" << std::setprecision(1) << el << "\n" << std::flush;
        std::ostringstream oss;
        oss << "{\"gen\":" << gen << ",\"team_wr\":" << twr << ",\"clk\":" << clk.load()
            << ",\"bal\":" << bal.load() << ",\"avg_r\":" << ar << ",\"tv_loss\":" << (ltv / denom)
            << ",\"tp_loss\":" << t_pl << ",\"gv_loss\":" << (lgv / denom)
            << ",\"gp_loss\":" << g_pl
            << ",\"lr\":" << lr
            << ",\"trunk_lr_scale\":" << trunk_lr_scale
            << ",\"pool_size_before\":" << pool_sz
            << ",\"hist_pool_games\":" << pool_games.load()
            << ",\"val_dup_score\":" << val_dup_score
            << ",\"val_brier\":" << val_brier
            << ",\"saved_best\":" << (saved_best ? "true" : "false")
            << ",\"sec\":" << el << "}";
        gen_logs.push_back(oss.str());
        write_train_json();
        if (trigger_early_stop) {
            std::cout << "=== GAZ2 adaptive early stop triggered after gen " << gen << " ===\n" << std::flush;
            break;
        }
    }
    if (is_finetune && gen_logs.empty() && tcfg.gens == 0) {
        write_train_json();
    }
}

// ---------------------------------------------------------------------------
// Evaluation + 200-Pair Head-to-Head Duplicate Benchmark (GAZ2 vs Wave 9 GAZ1)
// ---------------------------------------------------------------------------
static double compute_gremlin_layout_score(const GremState& init) noexcept {
    uint8_t z_cnt[4]{};
    uint8_t z_slots[4][9]{};
    for (uint8_t sl = 0; sl < 9; ++sl) {
        uint8_t z = init.room_zones[sl];
        z_slots[z][z_cnt[z]++] = sl;
    }
    auto mdist = [](uint8_t a, uint8_t b) noexcept -> int {
        int ra = a / 3, ca = a % 3, rb = b / 3, cb = b % 3;
        return std::abs(ra - rb) + std::abs(ca - cb);
    };
    double spread = 0.0;
    for (uint8_t z = 0; z < 4; ++z) {
        uint8_t ns = z_cnt[z];
        if (ns >= 2) {
            int d_sum = 0;
            for (uint8_t i = 0; i < ns; ++i) {
                for (uint8_t j = i + 1; j < ns; ++j) {
                    d_sum += mdist(z_slots[z][i], z_slots[z][j]);
                }
            }
            spread += static_cast<double>(d_sum) / (static_cast<double>(ns * (ns - 1)) * 0.5);
        }
    }
    int corner_dist = 0;
    for (uint8_t h = 0; h < 4; ++h) {
        uint8_t z = h;
        int best = 99;
        for (uint8_t i = 0; i < z_cnt[z]; ++i) {
            int d = mdist(init.helper_pos[h], z_slots[z][i]);
            if (d < best) best = d;
        }
        if (best < 99) corner_dist += best;
    }
    return spread + 0.25 * static_cast<double>(corner_dist);
}

static const char* gloss_name(GLoss l) noexcept;

static void eval(
    uint8_t tc_n, const GremAZModel* m_team, const GremAZModel* m_grem,
    int team_sims, int grem_sims, uint32_t seed_start, int count, int threads,
    const std::string& out_path, const GremConfig& cfg,
    const std::string& tpol, const std::string& gpol,
    bool summary_only = false, bool trace_metrics = false,
    const Gaz1Model* g1_team = nullptr, const Gaz1Model* g1_grem = nullptr,
    const std::string& model_path = "",
    const std::string& model_team_sha = "",
    const std::string& model_grem_sha = "") {
    if (tpol != "az" && tpol != "gaz1" && tpol != "mixed" &&
        tpol != "heur" && tpol != "heuristic" && tpol != "random") {
        throw std::runtime_error("Unknown team policy: " + tpol);
    }
    if (gpol != "az" && gpol != "gaz1" &&
        gpol != "heur" && gpol != "heuristic" && gpol != "random") {
        throw std::runtime_error("Unknown gremlin policy: " + gpol);
    }
    auto t0 = std::chrono::steady_clock::now();
    struct Row {
        uint32_t seed = 0;
        bool tw = false;
        uint8_t grem = 0, rounds = 0, done = 0, m_left = 0, blk = 0;
        uint8_t clock_rem = 0, shields = 0;
        GLoss loss = GLoss::NONE;
        uint16_t handoffs = 0, guards = 0;
        uint16_t abba_solo = 0, nael_lt = 0, mommy_free = 0, mommy_clut = 0, mekimi_tc = 0;
        uint16_t ic = 0, snack = 0, aviel = 0;
        double layout_score = 0.0;
        std::vector<float> v_r;
        std::vector<float> v_r_grem;
        uint16_t n_team_tac = 0, n_grem_tac = 0;
        uint16_t n_team_cas_fpu = 0, n_grem_cas_fpu = 0, n_qcas_gt_qbest = 0;
        std::vector<GremStepTrace> team_traces;
        std::vector<GremStepTrace> grem_traces;
    };
    std::vector<Row> rows(static_cast<size_t>(count));
    int nt = std::max(1, std::min(threads, std::max(1, count)));
    std::vector<std::thread> ws;
    for (int t = 0; t < nt; ++t) {
        ws.emplace_back([&, t]() {
            GremISMCTS mcts;
            SearchCfg tcfg{};
            tcfg.simulations = team_sims;
            tcfg.use_tactical = true;
            tcfg.collect_trace = trace_metrics;
            tcfg.legacy_gaz1 = g1_team;
            SearchCfg gcfg{};
            gcfg.simulations = grem_sims;
            gcfg.use_tactical = true;
            gcfg.collect_trace = trace_metrics;
            gcfg.legacy_gaz1 = g1_grem;
            for (int gi = t; gi < count; gi += nt) {
                uint32_t sd = seed_start + static_cast<uint32_t>(gi);
                FastRng rng(80809ULL + sd * 31ULL);
                GremState s = create_initial(tc_n, sd, static_cast<int8_t>(gi % 4), cfg);
                double lscore = compute_gremlin_layout_score(s);
                TeamCanon tc;
                Row row{};
                row.seed = sd;
                row.layout_score = lscore;
                uint8_t last_tr = 0, last_gr = 0;
#ifdef GAZ2_ALL4_MODE
                for (int st = 0; st < 300 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
#else
                for (int st = 0; st < 200 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
#endif
                    if (s.phase == GPhase::GREMLIN_TURN) {
                        bool need_gv = trace_metrics && (s.round_num > last_gr);
                        uint8_t ga = 0;
                        if (gpol == "az" || gpol == "gaz1") {
                            GremObs go = to_grem_obs(s);
                            SearchOut out = mcts.search_grem(go, m_grem, gcfg, rng);
                            ga = out.action;
                            if (need_gv) { row.v_r_grem.push_back(std::clamp(out.root_q, 0.0f, 1.0f)); last_gr = s.round_num; }
                            if (trace_metrics) {
                                if (out.used_tactical) ++row.n_grem_tac;
                                else if (out.step_trace.valid) {
                                    if (out.step_trace.n_legal >= 2) {
                                        if (out.step_trace.cas_fpu_fallback) ++row.n_grem_cas_fpu;
                                        if (out.step_trace.q_cas > out.step_trace.q_best + 1e-4f) ++row.n_qcas_gt_qbest;
                                    }
                                    row.grem_traces.push_back(out.step_trace);
                                }
                            }
                        } else {
                            if (need_gv) {
                                float gv = 1.0f - team_progress(s);
                                if (m_grem) { ObsFeat ff; fill_grem_feat(to_grem_obs(s), ff); gv = m_grem->grem.eval_value(ff); }
                                row.v_r_grem.push_back(std::clamp(gv, 0.0f, 1.0f));
                                last_gr = s.round_num;
                            }
                            if (gpol == "random") {
                                Vec<uint8_t, 27> la;
                                get_grem_actions(s, la);
                                ga = la.empty() ? 0 : la.d[rng.next_below(la.sz)];
                            } else {
                                ga = grem_heuristic(s);
                            }
                        }
                        apply_grem_action(s, ga);
                    } else {
                        bool need_tv = trace_metrics && (s.round_num > last_tr);
                        bool kid_turn = (tpol == "mixed") &&
                            (s.active_helper == HELPER_NAEL || s.active_helper == HELPER_MEKIMI);
                        uint8_t ta = TA_END;
                        if ((tpol == "az" || tpol == "gaz1" || (tpol == "mixed" && !kid_turn))) {
                            TeamObs to = to_team_obs(s);
                            SearchOut out = mcts.search_team(to, tc, m_team, tcfg, rng);
                            ta = out.action;
                            if (need_tv) { row.v_r.push_back(std::clamp(out.root_q, 0.0f, 1.0f)); last_tr = s.round_num; }
                            if (trace_metrics) {
                                if (out.used_tactical) ++row.n_team_tac;
                                else if (out.step_trace.valid) {
                                    if (out.step_trace.n_legal >= 2) {
                                        if (out.step_trace.cas_fpu_fallback) ++row.n_team_cas_fpu;
                                        if (out.step_trace.q_cas > out.step_trace.q_best + 1e-4f) ++row.n_qcas_gt_qbest;
                                    }
                                    row.team_traces.push_back(out.step_trace);
                                }
                            }
                        } else {
                            if (need_tv) {
                                float tv = team_progress(s);
                                if (m_team) { ObsFeat ff; fill_team_feat(to_team_obs(s), ff); tv = m_team->team.eval_value(ff); }
                                row.v_r.push_back(std::clamp(tv, 0.0f, 1.0f));
                                last_tr = s.round_num;
                            }
                            if (tpol == "random") {
                                Vec<uint8_t, 40> la;
                                get_team_actions(s, tc, la);
                                ta = la.empty() ? TA_END : la.d[rng.next_below(la.sz)];
                            } else {
                                ta = team_heuristic(s, tc);
                            }
                        }
                        apply_team_action(s, tc, ta);
                    }
                }
                row.tw = (s.phase == GPhase::TEAM_WIN);
                row.grem = s.gremlin_helper;
                row.rounds = s.round_num;
                row.done = s.done_chores.sz;
                row.m_left = static_cast<uint8_t>(std::max(0, int(s.total_chores) - int(s.done_chores.sz)));
                row.blk = count_blocked_rooms(s.rooms_mask);
                row.clock_rem = s.clock_rem();
                row.shields = s.clock_shields.sz;
                row.loss = s.loss;
                row.handoffs = s.handoffs_used;
                row.guards = s.abba_guards;
                row.abba_solo = s.abba_solo_cleanups;
                row.nael_lt = s.nael_learning_towers;
                row.mommy_free = s.mommy_free_errands;
                row.mommy_clut = s.mommy_cluttered_errands;
                row.mekimi_tc = s.mekimi_turbo_crawls;
                row.ic = s.ice_coffee_uses;
                row.snack = s.snack_summons_uses;
                row.aviel = s.aviel_uses;
                rows[static_cast<size_t>(gi)] = std::move(row);
            }
        });
    }
    for (auto& w : ws) w.join();
    int tw = 0, l_clk = 0, l_bal = 0, bw[4]{}, bn[4]{}, nb = 0, ew = 0;
    double sr = 0, sd_sum = 0, sho = 0, sgd = 0, sblk = 0;
    double s_abba_s = 0, s_nael = 0, s_mom_f = 0, s_mom_c = 0, s_mek = 0;
    double s_ic = 0, s_sn = 0, s_av = 0;
    double s_spare_win = 0, s_mleft_loss = 0;
    for (const auto& r : rows) {
        if (r.grem < 4) ++bn[r.grem];
        if (r.tw) {
            ++tw; if (r.grem < 4) ++bw[r.grem];
            int spare = std::max(0, int(r.clock_rem) - 1 + int(r.shields));
            s_spare_win += spare;
            if (r.clock_rem <= 1 && r.shields == 0) ++nb;
        } else {
            if (r.loss == GLoss::SHABBAT_CLOCK) ++l_clk;
            else if (r.loss == GLoss::TOTAL_BALAGAN) ++l_bal;
            s_mleft_loss += r.m_left;
            if (r.m_left <= 2) ++nb;
            if (r.rounds <= 3) ++ew;
        }
        sr += r.rounds; sd_sum += r.done; sho += r.handoffs; sgd += r.guards; sblk += r.blk;
        s_abba_s += r.abba_solo; s_nael += r.nael_lt; s_mom_f += r.mommy_free;
        s_mom_c += r.mommy_clut; s_mek += r.mekimi_tc;
        s_ic += r.ic; s_sn += r.snack; s_av += r.aviel;
    }
    double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double inv = 1.0 / std::max(1, count);
    double inv_w = tw > 0 ? 1.0 / tw : 0.0;
    double inv_l = (count - tw) > 0 ? 1.0 / (count - tw) : 0.0;
    std::string lbl = cfg_label(cfg);
    GremFullConfig fc{tc_n, cfg};
    std::string m_sha_single = (!model_team_sha.empty() && model_team_sha == model_grem_sha)
        ? model_team_sha
        : (model_team_sha.empty() ? model_grem_sha : model_team_sha);
    if (!out_path.empty()) {
        std::ofstream ofs(out_path);
        ofs << std::fixed << std::setprecision(4)
            << "{\"engine\":\"gremlin_az2\",\"config\":\"" << lbl
            << "\",\"config_json\":" << grem_config_to_json(fc)
            << ",\"team_policy\":\"" << tpol << "\",\"grem_policy\":\"" << gpol
            << "\",\"team_sims\":" << team_sims << ",\"grem_sims\":" << grem_sims
            << ",\"trace_metrics\":" << (trace_metrics ? "true" : "false")
            << ",\"model_path\":" << (model_path.empty() ? "null" : shabbat::json_escape(model_path))
            << ",\"model_sha256\":" << (m_sha_single.empty() ? "null" : shabbat::json_escape(m_sha_single))
            << ",\"model_team_sha256\":" << (model_team_sha.empty() ? "null" : shabbat::json_escape(model_team_sha))
            << ",\"model_grem_sha256\":" << (model_grem_sha.empty() ? "null" : shabbat::json_escape(model_grem_sha))
            << ",\"seed_start\":" << seed_start << ",\"total_chores\":" << int(tc_n)
            << ",\"games\":" << count << ",\"team_wins\":" << tw << ",\"gremlin_wins\":" << (count - tw)
            << ",\"team_win_rate\":" << (tw * inv) << ",\"gremlin_win_rate\":" << ((count - tw) * inv)
            << ",\"loss_shabbat_clock\":" << l_clk << ",\"loss_total_balagan\":" << l_bal
            << ",\"avg_rounds\":" << (sr * inv) << ",\"avg_missions_done\":" << (sd_sum * inv)
            << ",\"avg_blocked_end\":" << (sblk * inv)
            << ",\"nail_biter_rate\":" << (nb * inv)
            << ",\"early_wipe_rate\":" << (ew * inv)
            << ",\"avg_spare_rounds_on_win\":" << (s_spare_win * inv_w)
            << ",\"avg_missions_left_on_loss\":" << (s_mleft_loss * inv_l)
            << ",\"seed_wins\":[";
        for (int i = 0; i < count; ++i) ofs << (i ? "," : "") << (rows[static_cast<size_t>(i)].tw ? 1 : 0);
        if (cfg.rhythm >= 4) {
            double wr = tw * inv;
            ofs << "],\"subset_wins\":[" << tw << "," << tw << "," << tw << "," << tw
                << "],\"subset_counts\":[" << count << "," << count << "," << count << "," << count
                << "],\"subset_wrs\":[" << wr << "," << wr << "," << wr << "," << wr;
        } else {
            ofs << "],\"subset_wins\":[" << bw[0] << "," << bw[1] << "," << bw[2] << "," << bw[3]
                << "],\"subset_counts\":[" << bn[0] << "," << bn[1] << "," << bn[2] << "," << bn[3]
                << "],\"subset_wrs\":[";
            for (int k = 0; k < 4; ++k) ofs << (k ? "," : "") << (bn[k] > 0 ? double(bw[k]) / bn[k] : 0.0);
        }
        ofs << "],\"helper_equity\":{"
            << "\"abba_solo_cleanups_per_game\":" << (s_abba_s * inv)
            << ",\"abba_clutter_guards_per_game\":" << (sgd * inv)
            << ",\"nael_learning_towers_per_game\":" << (s_nael * inv)
            << ",\"mommy_free_errands_per_game\":" << (s_mom_f * inv)
            << ",\"mommy_cluttered_errands_per_game\":" << (s_mom_c * inv)
            << ",\"mekimi_turbo_crawls_per_game\":" << (s_mek * inv)
            << "},\"tool_usage\":{"
            << "\"ice_coffee_per_game\":" << (s_ic * inv)
            << ",\"snack_summons_per_game\":" << (s_sn * inv)
            << ",\"aviel_per_game\":" << (s_av * inv)
            << "},\"elapsed_sec\":" << el;
        if (!summary_only) {
            auto wr_traces = [&](const char* key, const std::vector<GremStepTrace>& trs) {
                ofs << ",\"" << key << "\":[";
                for (size_t i = 0; i < trs.size(); ++i) {
                    const auto& t = trs[i];
                    if (i > 0) ofs << ",";
                    ofs << "[" << t.q_best << "," << t.q_2nd << "," << t.q_top50 << ","
                        << t.q_cas << "," << int(t.n_legal) << "," << t.h_pi << "," << int(t.n_cushion) << "]";
                }
                ofs << "]";
            };
            ofs << ",\"rows\":[";
            for (int i = 0; i < count; ++i) {
                const auto& r = rows[static_cast<size_t>(i)];
                if (i > 0) ofs << ",";
                ofs << std::setprecision(6)
                    << "{\"seed\":" << r.seed
                    << ",\"won\":" << (r.tw ? "true" : "false")
                    << ",\"gremlin_helper\":" << int(r.grem)
                    << ",\"rounds_played\":" << int(r.rounds)
                    << ",\"missions_done\":" << int(r.done)
                    << ",\"missions_left\":" << int(r.m_left)
                    << ",\"blocked_end\":" << int(r.blk)
                    << ",\"clock_remaining\":" << int(r.clock_rem)
                    << ",\"clock_shields_left\":" << int(r.shields)
                    << ",\"loss_category\":\"" << gloss_name(r.loss) << "\""
                    << ",\"layout_score\":" << r.layout_score
                    << ",\"abba_solo_cleanups\":" << r.abba_solo
                    << ",\"abba_clutter_guards\":" << r.guards
                    << ",\"nael_learning_towers\":" << r.nael_lt
                    << ",\"mommy_free_errands\":" << r.mommy_free
                    << ",\"mommy_cluttered_errands\":" << r.mommy_clut
                    << ",\"mekimi_turbo_crawls\":" << r.mekimi_tc
                    << ",\"ice_coffee_uses\":" << r.ic
                    << ",\"snack_summons_uses\":" << r.snack
                    << ",\"aviel_uses\":" << r.aviel;
                if (trace_metrics) {
                    ofs << ",\"v_r\":[";
                    for (size_t j = 0; j < r.v_r.size(); ++j) ofs << (j ? "," : "") << r.v_r[j];
                    ofs << "],\"v_r_grem\":[";
                    for (size_t j = 0; j < r.v_r_grem.size(); ++j) ofs << (j ? "," : "") << r.v_r_grem[j];
                    ofs << "],\"n_team_tactical_steps\":" << r.n_team_tac
                        << ",\"n_grem_tactical_steps\":" << r.n_grem_tac
                        << ",\"n_team_cas_fpu\":" << r.n_team_cas_fpu
                        << ",\"n_grem_cas_fpu\":" << r.n_grem_cas_fpu
                        << ",\"n_qcas_gt_qbest\":" << r.n_qcas_gt_qbest;
                    wr_traces("team_traces", r.team_traces);
                    wr_traces("grem_traces", r.grem_traces);
                }
                ofs << "}";
            }
            ofs << "]";
        }
        ofs << "}\n";
    }
    std::cout << "[GAZ2-EVAL " << lbl << " " << int(tc_n) << "M " << tpol << "(" << team_sims << ")/" << gpol << "(" << grem_sims << ")] "
              << "Team=" << tw << "/" << count << " (" << std::fixed << std::setprecision(1) << (100.0 * tw * inv) << "%) "
              << "clk=" << l_clk << " bal=" << l_bal
              << " avgR=" << std::setprecision(2) << (sr * inv)
              << " done=" << (sd_sum * inv)
              << " [AB=" << bw[0] << "/" << bn[0] << " NA=" << bw[1] << "/" << bn[1]
              << " MO=" << bw[2] << "/" << bn[2] << " ME=" << bw[3] << "/" << bn[3]
              << "] " << std::setprecision(1) << el << "s\n" << std::flush;
}

static void bench_vs_gaz1(
    uint8_t tc_n, const GremAZModel& gaz2, const Gaz1Model& gaz1,
    int sims, uint32_t seed_start, int count, int threads, const GremConfig& cfg, const std::string& out_path) {
    auto t0 = std::chrono::steady_clock::now();
    std::vector<int> gaz2_t_win(count, 0), gaz2_g_win(count, 0);
    std::vector<std::thread> ws;
    for (int t = 0; t < threads; ++t) {
        ws.emplace_back([&, t]() {
            GremISMCTS mcts;
            for (int gi = t; gi < count; gi += threads) {
                uint32_t sd = seed_start + static_cast<uint32_t>(gi);
                // Match A: GAZ2 Team vs GAZ1 Gremlin
                {
                    FastRng rng(90901ULL + sd * 37ULL);
                    GremState s = create_initial(tc_n, sd, static_cast<int8_t>(gi % 4), cfg);
                    TeamCanon tc;
                    SearchCfg tcfg{}; tcfg.simulations = sims; tcfg.use_tactical = true;
                    SearchCfg gcfg{}; gcfg.simulations = sims; gcfg.use_tactical = true; gcfg.legacy_gaz1 = &gaz1;
                    for (int st = 0; st < 200 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
                        if (s.phase == GPhase::GREMLIN_TURN) apply_grem_action(s, mcts.search_grem(to_grem_obs(s), nullptr, gcfg, rng).action);
                        else apply_team_action(s, tc, mcts.search_team(to_team_obs(s), tc, &gaz2, tcfg, rng).action);
                    }
                    gaz2_t_win[gi] = (s.phase == GPhase::TEAM_WIN) ? 1 : 0;
                }
                // Match B: GAZ1 Team vs GAZ2 Gremlin
                {
                    FastRng rng(90902ULL + sd * 37ULL);
                    GremState s = create_initial(tc_n, sd, static_cast<int8_t>(gi % 4), cfg);
                    TeamCanon tc;
                    SearchCfg tcfg{}; tcfg.simulations = sims; tcfg.use_tactical = true; tcfg.legacy_gaz1 = &gaz1;
                    SearchCfg gcfg{}; gcfg.simulations = sims; gcfg.use_tactical = true;
                    for (int st = 0; st < 200 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
                        if (s.phase == GPhase::GREMLIN_TURN) apply_grem_action(s, mcts.search_grem(to_grem_obs(s), &gaz2, gcfg, rng).action);
                        else apply_team_action(s, tc, mcts.search_team(to_team_obs(s), tc, nullptr, tcfg, rng).action);
                    }
                    gaz2_g_win[gi] = (s.phase == GPhase::GREMLIN_WIN) ? 1 : 0;
                }
            }
        });
    }
    for (auto& w : ws) w.join();
    int tw = 0, gw = 0, both = 0, split = 0, lost_both = 0;
    for (int i = 0; i < count; ++i) {
        tw += gaz2_t_win[i]; gw += gaz2_g_win[i];
        int sc = gaz2_t_win[i] + gaz2_g_win[i];
        if (sc == 2) ++both; else if (sc == 1) ++split; else ++lost_both;
    }
    double total_score = double(tw + gw) / double(2 * count);
    double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::cout << "[BENCH GAZ2 vs Wave9 GAZ1 | " << int(tc_n) << "M | " << count << " duplicate pairs (" << (2 * count) << " games) | sims=" << sims << "] "
              << "GAZ2 Score=" << (tw + gw) << "/" << (2 * count) << " (" << std::fixed << std::setprecision(1) << (100.0 * total_score) << "%) "
              << "| GAZ2 Team=" << tw << "/" << count << " (" << (100.0 * tw / count) << "%) "
              << "| GAZ2 Grem=" << gw << "/" << count << " (" << (100.0 * gw / count) << "%) "
              << "| Pairs W/D/L=" << both << "/" << split << "/" << lost_both
              << " | " << el << "s\n" << std::flush;
    if (!out_path.empty()) {
        std::ofstream ofs(out_path);
        ofs << std::fixed << std::setprecision(4)
            << "{\"missions\":" << int(tc_n) << ",\"pairs\":" << count << ",\"sims\":" << sims
            << ",\"gaz2_total_wins\":" << (tw + gw) << ",\"total_games\":" << (2 * count)
            << ",\"gaz2_score\":" << total_score
            << ",\"gaz2_team_wins\":" << tw << ",\"gaz2_grem_wins\":" << gw
            << ",\"pairs_win\":" << both << ",\"pairs_split\":" << split << ",\"pairs_loss\":" << lost_both
            << ",\"elapsed_sec\":" << el << "}\n";
    }
}

// ---------------------------------------------------------------------------
// Interactive & PvP Zero-Cheating CLI (identical UX to gremlin_lab.cpp)
// ---------------------------------------------------------------------------
struct PlaySession {
    uint8_t side = 2;
    int team_sims = 200, grem_sims = 200;
    uint32_t rng_step = 1;
    std::string model_path;
    GremState s{};
    TeamCanon canon{};
    std::vector<std::string> last_team_log, last_grem_log;
};

template <typename T, uint8_t Cap>
static void write_vec(std::ostream& os, const Vec<T, Cap>& v) {
    os << int(v.sz); for (uint8_t i = 0; i < v.sz; ++i) os << " " << int(v.d[i]); os << "\n";
}
template <typename T, uint8_t Cap>
static bool read_vec(std::istream& is, Vec<T, Cap>& v) {
    int n = 0; if (!(is >> n) || n < 0 || n > int(Cap)) return false;
    v.clear();
    for (int i = 0; i < n; ++i) { int x = 0; if (!(is >> x)) return false; v.push(static_cast<T>(x)); }
    return true;
}
static void write_sv(std::ostream& os, const std::vector<std::string>& v) {
    os << v.size() << "\n"; for (const auto& s : v) os << s << "\n";
}
static void read_sv(std::istream& is, std::vector<std::string>& v) {
    v.clear(); size_t n = 0; if (!(is >> n)) return;
    std::string d; std::getline(is, d);
    for (size_t i = 0; i < n && i < 200; ++i) { std::string l; if (!std::getline(is, l)) break; v.push_back(l); }
}

static bool save_sess(const std::string& path, const PlaySession& ps) {
    std::ofstream os(path); if (!os) return false;
    const GremState& s = ps.s;
    os << int(ps.side) << " " << ps.team_sims << " " << ps.grem_sims << " " << ps.rng_step << "\n";
    os << ps.model_path << "\n";
    os << s.seed << " " << int(s.total_chores) << " " << int(s.cfg.rhythm) << " " << int(s.cfg.balagan_limit)
       << " " << int(s.cfg.clock_len) << " " << int(s.cfg.start_tools) << " " << int(s.cfg.box_aviel)
       << " " << int(s.cfg.allow_lure) << " " << int(s.cfg.tool_on_team_chore) << " " << int(s.cfg.grem_plays)
#ifdef GAZ2_ALL4_MODE
       << " " << int(s.cfg.start_clutter) << " " << int(s.cfg.chore_row_size)
       << " " << int(s.cfg.start_center) << " " << int(s.cfg.all_team_chores)
       << " " << int(s.cfg.grem_hand_size) << " " << int(s.cfg.dt_choose_both)
       << " " << int(s.cfg.r1_grem_skip) << " " << int(s.cfg.start_pairs) << " " << int(s.cfg.nael_with_mommy)
#endif
       << "\n";
    os << int(s.gremlin_helper) << " " << int(s.team_order[0]) << " " << int(s.team_order[1]) << " "
       << int(s.team_order[2]) << " "
#ifdef GAZ2_ALL4_MODE
       << int(s.team_order[3]) << " " << int(s.gremlin_pos) << " " << int(s.dt_z2) << " " << int(s.dt_ci) << " "
#endif
       << int(s.step_in_round) << " " << int(s.round_num) << " "
       << int(s.active_helper) << " " << int(s.actions_rem) << " " << int(s.mommy_free_used) << " "
       << int(s.ic_pick1) << " " << int(s.phase) << " " << int(s.loss) << "\n";
    os << s.rooms_mask << " " << int(s.clock_flipped) << " " << s.done_mask << " "
       << s.lures_used << " " << s.abba_guards << " " << s.handoffs_used << "\n";
    for (int i = 0; i < 9; ++i) os << (i ? " " : "") << int(s.room_ids[i]);
    os << "\n";
    for (int i = 0; i < 9; ++i) os << (i ? " " : "") << int(s.room_zones[i]);
    os << "\n";
    for (int i = 0; i < 4; ++i) os << (i ? " " : "") << int(s.helper_pos[i]);
    os << "\n";
    write_vec(os, s.boxed_rooms);
    for (int h = 0; h < 4; ++h) write_vec(os, s.carried[h]);
    write_vec(os, s.chore_row); write_vec(os, s.chore_deck); write_vec(os, s.done_chores); write_vec(os, s.boxed_chores);
    write_vec(os, s.clock_row); write_vec(os, s.boxed_clocks); write_vec(os, s.clock_shields);
    write_vec(os, s.ready_tools); write_vec(os, s.tool_deck); write_vec(os, s.tool_discard); write_vec(os, s.boxed_tools);
    write_vec(os, s.gremlin_hand); write_vec(os, s.gremlin_deck); write_vec(os, s.gremlin_discard); write_vec(os, s.boxed_slows);
    os << int(ps.canon.prev_move) << " " << int(ps.canon.did_ho) << " " << int(ps.canon.last_ho) << "\n";
    write_sv(os, ps.last_team_log); write_sv(os, ps.last_grem_log);
    return os.good();
}

static bool load_sess(const std::string& path, PlaySession& ps) {
    std::ifstream is(path); if (!is) return false;
    int side = 0, tc = 0, rh = 0, bl = 0, cl = 0, st = 0, ba = 0, al = 0, ttc = 1, gp = 2;
    if (!(is >> side >> ps.team_sims >> ps.grem_sims >> ps.rng_step)) return false;
    ps.side = static_cast<uint8_t>(side);
    std::string d; std::getline(is, d); std::getline(is, ps.model_path);
    GremState& s = ps.s;
#ifdef GAZ2_ALL4_MODE
    std::string cfg_line;
    if (!std::getline(is, cfg_line)) return false;
    std::istringstream css(cfg_line);
    int scl = 2, crs = 4, sctr = 0, atc = 0, ghs = 3, dtcb = 0, r1s = 0, sprs = 0, nwm = 0;
    if (!(css >> s.seed >> tc >> rh >> bl >> cl >> st >> ba >> al >> ttc >> gp >> scl >> crs >> sctr >> atc >> ghs >> dtcb >> r1s >> sprs)) return false;
    css >> nwm;
    s.total_chores = static_cast<uint8_t>(tc);
    s.cfg = GremConfig{static_cast<uint8_t>(rh), static_cast<uint8_t>(bl), static_cast<uint8_t>(cl),
                       static_cast<uint8_t>(st), ba != 0, al != 0, ttc != 0, static_cast<uint8_t>(gp),
                       static_cast<uint8_t>(scl), static_cast<uint8_t>(crs),
                       sctr != 0, atc != 0, static_cast<uint8_t>(ghs), dtcb != 0, r1s != 0, sprs != 0, nwm != 0};
#else
    if (!(is >> s.seed >> tc >> rh >> bl >> cl >> st >> ba >> al >> ttc >> gp)) return false;
    s.total_chores = static_cast<uint8_t>(tc);
    s.cfg = GremConfig{static_cast<uint8_t>(rh), static_cast<uint8_t>(bl), static_cast<uint8_t>(cl),
                       static_cast<uint8_t>(st), ba != 0, al != 0, ttc != 0, static_cast<uint8_t>(gp)};
#endif
#ifdef GAZ2_ALL4_MODE
    int gh=0,t0=0,t1=0,t2=0,t3=3,gpos=4,dtz2=-1,dtci=-1,sir=0,rn=0,ah=0,ar=0,mf=0,icp=0,ph=0,ls=0;
    if (!(is >> gh >> t0 >> t1 >> t2 >> t3 >> gpos >> dtz2 >> dtci >> sir >> rn >> ah >> ar >> mf >> icp >> ph >> ls)) return false;
    s.gremlin_helper = static_cast<uint8_t>(gh); s.team_order[0]=static_cast<uint8_t>(t0); s.team_order[1]=static_cast<uint8_t>(t1); s.team_order[2]=static_cast<uint8_t>(t2); s.team_order[3]=static_cast<uint8_t>(t3);
    s.gremlin_pos = static_cast<uint8_t>(gpos);
    s.dt_z2 = static_cast<int8_t>(dtz2);
    s.dt_ci = static_cast<int8_t>(dtci);
#else
    int gh=0,t0=0,t1=0,t2=0,sir=0,rn=0,ah=0,ar=0,mf=0,icp=0,ph=0,ls=0;
    if (!(is >> gh >> t0 >> t1 >> t2 >> sir >> rn >> ah >> ar >> mf >> icp >> ph >> ls)) return false;
    s.gremlin_helper = static_cast<uint8_t>(gh); s.team_order[0]=static_cast<uint8_t>(t0); s.team_order[1]=static_cast<uint8_t>(t1); s.team_order[2]=static_cast<uint8_t>(t2);
#endif
    s.step_in_round=static_cast<uint8_t>(sir); s.round_num=static_cast<uint8_t>(rn); s.active_helper=static_cast<uint8_t>(ah); s.actions_rem=static_cast<uint8_t>(ar);
    s.mommy_free_used=(mf!=0); s.ic_pick1=static_cast<int8_t>(icp); s.phase=static_cast<GPhase>(ph); s.loss=static_cast<GLoss>(ls);
    int cfl = 0;
    if (!(is >> s.rooms_mask >> cfl >> s.done_mask >> s.lures_used >> s.abba_guards >> s.handoffs_used)) return false;
    s.clock_flipped = static_cast<uint8_t>(cfl);
    for (int i = 0; i < 9; ++i) { int x = 0; if (!(is >> x)) return false; s.room_ids[i] = static_cast<uint8_t>(x); }
    for (int i = 0; i < 9; ++i) { int x = 0; if (!(is >> x)) return false; s.room_zones[i] = static_cast<uint8_t>(x); }
    for (int i = 0; i < 4; ++i) { int x = 0; if (!(is >> x)) return false; s.helper_pos[i] = static_cast<uint8_t>(x); }
    if (!read_vec(is, s.boxed_rooms)) return false;
    for (int h = 0; h < 4; ++h) if (!read_vec(is, s.carried[h])) return false;
    if (!read_vec(is, s.chore_row) || !read_vec(is, s.chore_deck) || !read_vec(is, s.done_chores) || !read_vec(is, s.boxed_chores) ||
        !read_vec(is, s.clock_row) || !read_vec(is, s.boxed_clocks) || !read_vec(is, s.clock_shields) ||
        !read_vec(is, s.ready_tools) || !read_vec(is, s.tool_deck) || !read_vec(is, s.tool_discard) || !read_vec(is, s.boxed_tools) ||
        !read_vec(is, s.gremlin_hand) || !read_vec(is, s.gremlin_deck) || !read_vec(is, s.gremlin_discard) || !read_vec(is, s.boxed_slows)) return false;
    int pm=-1, dh=0, lh=-1; if (!(is >> pm >> dh >> lh)) return false;
    ps.canon.prev_move = static_cast<int8_t>(pm); ps.canon.did_ho = (dh != 0); ps.canon.last_ho = static_cast<int8_t>(lh);
    read_sv(is, ps.last_team_log); read_sv(is, ps.last_grem_log);
    return true;
}

static const char* zlab(uint8_t z) noexcept { static const char* Z[4]={"Kitchen","Downstairs","Table","Upstairs"}; return z<4?Z[z]:"?"; }
static const char* rslab(uint8_t st) noexcept { return st==ROOM_BLOCKED?"BLOCKED":(st==ROOM_CLUTTERED?"CLUT":"CLEAR"); }
static const char* tlab(uint8_t tid) noexcept { uint8_t k=TOOL_KIND_BY_IDX[tid]; return k==0?"IceCoffee":(k==1?"SnackSummons":"CousinAviel"); }
static const char* gloss_name(GLoss l) noexcept { return l==GLoss::SHABBAT_CLOCK?"SHABBAT_CLOCK":(l==GLoss::TOTAL_BALAGAN?"TOTAL_BALAGAN":"NONE"); }
static std::string slab(uint8_t ec) {
    uint8_t si = static_cast<uint8_t>(ec - 10);
    std::string id = SLOW_IDS[si];
    if (SLOW_KIND_BY_IDX[si] == SLOW_TIME_FLIES) return id + "[TIME_FLIES:+Clock+Kitchen]";
    if (SLOW_KIND_BY_IDX[si] == SLOW_DOUBLE_TROUBLE) return id + "[DOUBLE:" + zlab(SLOW_ZONE1_BY_IDX[si]) + "+" + zlab(static_cast<uint8_t>(SLOW_ZONE2_BY_IDX[si])) + "]";
    return id + "[SINGLE:" + zlab(SLOW_ZONE1_BY_IDX[si]) + "]";
}
static std::string clab(uint8_t cid) {
    if (!CHORE_IS_ERRAND[cid]) return std::string(CHORE_IDS[cid]) + "[TEAM " + zlab(CHORE_START_ZONE[cid]) + "]";
    return std::string(CHORE_IDS[cid]) + "[ERRAND " + zlab(CHORE_START_ZONE[cid]) + "->" + zlab(static_cast<uint8_t>(CHORE_END_ZONE[cid])) + "]";
}
static std::string tact_cmd(uint8_t a) {
    if (a < 9) return "move " + std::to_string(a);
    if (a >= TA_IC && a < TA_IC + 9) return "ic " + std::to_string(a - TA_IC);
    if (a == TA_IC_OK) return "ic_ok";
    if (a == TA_TIDY) return "tidy";
    if (a == TA_TEAM) return "team";
    if (a >= TA_PU && a < TA_PU + 4) return "pickup " + std::to_string(a - TA_PU);
    if (a == TA_DEL) return "deliver";
    if (a >= TA_SNACK && a < TA_SNACK + 4) return "snack " + std::to_string(a - TA_SNACK);
    if (a == TA_AVIEL) return "aviel";
    if (a == TA_END) return "end";
    if (a >= TA_LURE && a < TA_LURE + 9) return "lure " + std::to_string(a - TA_LURE);
    if (a >= TA_GIVE && a < TA_TAKE) { uint8_t c=a-TA_GIVE; return "give " + std::to_string(c>>2) + " " + std::to_string(c&3); }
    if (a >= TA_TAKE && a < TEAM_ACTS) { uint8_t c=a-TA_TAKE; return "take " + std::to_string(c>>2) + " " + std::to_string(c&3); }
    return "end";
}
static bool parse_tcmd(const std::string& s, uint8_t& out) {
    std::istringstream iss(s); std::string w; if (!(iss >> w)) return false;
    int x = 0, y = 0;
    if (w == "move" && (iss >> x) && x >= 0 && x < 9) { out = uint8_t(x); return true; }
    if (w == "ic" && (iss >> x) && x >= 0 && x < 9) { out = uint8_t(TA_IC + x); return true; }
    if (w == "ic_ok") { out = TA_IC_OK; return true; }
    if (w == "tidy") { out = TA_TIDY; return true; }
    if (w == "team") { out = TA_TEAM; return true; }
    if (w == "pickup" && (iss >> x) && x >= 0 && x < 4) { out = uint8_t(TA_PU + x); return true; }
    if (w == "deliver") { out = TA_DEL; return true; }
    if (w == "snack" && (iss >> x) && x >= 0 && x < 4) { out = uint8_t(TA_SNACK + x); return true; }
    if (w == "aviel") { out = TA_AVIEL; return true; }
    if (w == "end") { out = TA_END; return true; }
    if (w == "lure" && (iss >> x) && x >= 0 && x < 9) { out = uint8_t(TA_LURE + x); return true; }
    if (w == "give" && (iss >> x >> y) && x >= 0 && x < 4 && y >= 0 && y < 4) { out = uint8_t(TA_GIVE + (x << 2) + y); return true; }
    if (w == "take" && (iss >> x >> y) && x >= 0 && x < 4 && y >= 0 && y < 4) { out = uint8_t(TA_TAKE + (x << 2) + y); return true; }
    return false;
}
static bool parse_gcmd(const std::string& s, uint8_t& out) {
    std::istringstream iss(s); std::string w; int c = 0, sl = 0;
    if (!(iss >> w >> c >> sl) || w != "play" || c < 0 || c >= 3 || sl < 0 || sl >= 9) return false;
    out = uint8_t(c * 9 + sl); return true;
}

static void print_grid(uint32_t rm, const uint8_t rz[9], const uint8_t hp[4], uint8_t gh) {
    for (int r = 0; r < 3; ++r) {
        std::cout << "+---------------------------+---------------------------+---------------------------+\n";
        for (int line = 0; line < 2; ++line) {
            for (int c = 0; c < 3; ++c) {
                int sl = r * 3 + c; std::ostringstream cell;
                if (line == 0) cell << "[" << sl << "] " << zlab(rz[sl]) << " | " << rslab(get_room_state(rm, uint8_t(sl)));
                else {
                    std::string hs;
                    for (int h = 0; h < 4; ++h) if (hp[h] == sl) { if (!hs.empty()) hs += ","; hs += (h == gh ? std::string(SEAT_ORDER[h]) + "(G)" : std::string(SEAT_ORDER[h])); }
                    cell << hs;
                }
                std::string str = cell.str(); if (str.size() > 25) str.resize(25);
                std::cout << "| " << std::left << std::setw(25) << str << " ";
            }
            std::cout << "|\n";
        }
    }
    std::cout << "+---------------------------+---------------------------+---------------------------+\n";
}

static void render_team(const TeamObs& o, const TeamCanon& tc, const std::vector<std::string>& log) {
    if (!log.empty()) { std::cout << "--- Opponent / Step Log ---\n"; for (const auto& l : log) std::cout << "  " << l << "\n"; }
    std::cout << "=== BALAGAN GREMLIN [YOU=TEAM SHABBAT] | Round " << int(o.round_num)
              << " | Step " << int(o.step_in_round) << " (Order: " << SEAT_ORDER[o.team_order[0]] << "->" << SEAT_ORDER[o.team_order[1]] << "->" << SEAT_ORDER[o.team_order[2]]
#ifdef GAZ2_ALL4_MODE
              << (o.gremlin_helper == 4 ? (std::string("->") + SEAT_ORDER[o.team_order[3]]) : std::string(""))
#endif
              << "->GREM(" << grem_seat_name(o.gremlin_helper) << ")x" << int(o.cfg.grem_plays) << "->Clock | ToolOnTC=" << (o.cfg.tool_on_team_chore ? "YES" : "NO") << ") ===\n";
    print_grid(o.rooms_mask, o.room_zones, o.helper_pos, o.gremlin_helper);
    std::cout << "Blocked: " << int(count_blocked_rooms(o.rooms_mask)) << "/" << int(o.cfg.balagan_limit)
              << " | Clock: " << int(o.clock_rem) << "/" << int(o.cfg.clock_len) << " unflipped | Shields: " << int(o.clock_shields_sz)
              << " | Missions: " << int(o.done_sz) << "/" << int(o.total_chores) << " (Deck:" << int(o.chore_deck_sz) << ")\n";
    std::cout << "Active: " << SEAT_ORDER[o.active_helper] << " (slot " << int(o.helper_pos[o.active_helper]) << ") | AP: " << int(o.actions_rem) << "/2"
              << (o.active_helper == HELPER_MOMMY ? (o.mommy_free_used ? " | MommyFree:USED" : " | MommyFree:READY") : "")
              << " | Phase: " << (o.phase == GPhase::TEAM_IC2 ? "TEAM_IC2" : "TEAM_TURN") << "\nChore Row: ";
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) std::cout << (i ? " | " : "") << clab(o.chore_row.d[i]);
    std::cout << "\nCarried: "; bool anyc = false;
    for (uint8_t h = 0; h < 4; ++h) if (h != o.gremlin_helper && !o.carried[h].empty()) {
        anyc = true; std::cout << SEAT_ORDER[h] << "=[";
        for (uint8_t i = 0; i < o.carried[h].sz; ++i) std::cout << (i ? "," : "") << clab(o.carried[h].d[i]);
        std::cout << "] ";
    }
    if (!anyc) std::cout << "none";
    std::cout << "\nToolbox (" << int(o.ready_tools.sz) << "): ";
    for (uint8_t i = 0; i < o.ready_tools.sz; ++i) std::cout << (i ? ", " : "") << tlab(o.ready_tools.d[i]);
    if (o.ready_tools.empty()) std::cout << "empty";
    std::cout << " | ToolDeck: " << int(o.tool_deck_sz) << " | BoxedAviel: " << int(o.boxed_tools_sz)
              << "\nGremlin: Hand=" << int(o.gremlin_hand_sz) << " | Deck=" << int(o.gremlin_deck_sz)
              << " | BoxedTimeFlies=" << int(o.boxed_slows_sz) << " | Discard(" << int(o.gremlin_discard.sz) << "): ";
    for (uint8_t i = 0; i < o.gremlin_discard.sz; ++i) std::cout << (i ? " " : "") << slab(o.gremlin_discard.d[i]);
    std::cout << "\nLegal Commands (zones 0=K 1=D 2=T 3=U; mates 0=ABBA 1=NAEL 2=MOMMY 3=MEKIMI):\n";
    FastRng dummy(999ULL); GremState det = det_from_team(o, dummy); Vec<uint8_t, 40> acts; get_team_actions(det, tc, acts);
    for (uint8_t i = 0; i < acts.sz; ++i) std::cout << "  " << tact_cmd(acts.d[i]) << "\n";
}

static void render_grem(const GremObs& o, const std::vector<std::string>& log) {
    if (!log.empty()) { std::cout << "--- Team Shabbat Visible Log ---\n"; for (const auto& l : log) std::cout << "  " << l << "\n"; }
    int pn = grem_play_num_for_step(o.cfg, o.step_in_round, o.round_num);
    std::cout << "=== BALAGAN GREMLIN [YOU=GREMLIN (" << grem_seat_name(o.gremlin_helper) << ")] | Round " << int(o.round_num)
              << " | Gremlin Play " << pn << "/" << int(o.cfg.grem_plays) << " (ToolOnTC=" << (o.cfg.tool_on_team_chore ? "YES" : "NO") << ") ===\n";
    print_grid(o.rooms_mask, o.room_zones, o.helper_pos, o.gremlin_helper);
    std::cout << "Blocked: " << int(count_blocked_rooms(o.rooms_mask)) << "/" << int(o.cfg.balagan_limit)
              << " | Clock: " << int(o.clock_rem) << "/" << int(o.cfg.clock_len) << " unflipped | Shields: " << int(o.clock_shields_sz)
              << " | Team Missions Done: " << int(o.done_sz) << "/" << int(o.total_chores) << "\nChore Row: ";
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) std::cout << (i ? " | " : "") << clab(o.chore_row.d[i]);
    std::cout << "\nTeam Toolbox Counts: IceCoffee=" << int(o.ready_tool_counts[0]) << " SnackSummons=" << int(o.ready_tool_counts[1])
              << " CousinAviel=" << int(o.ready_tool_counts[2]) << " | BoxedAviel=" << int(o.boxed_tools_sz)
              << "\nYour Hand (" << int(o.gremlin_hand.sz) << ") | Deck=" << int(o.gremlin_deck_sz)
              << " | BoxedTimeFlies=" << int(o.boxed_slows_sz) << " | Discard=" << int(o.gremlin_discard.sz) << ":\n";
    for (uint8_t ci = 0; ci < o.gremlin_hand.sz; ++ci) std::cout << "  card " << int(ci) << ": " << slab(o.gremlin_hand.d[ci]) << "\n";
    std::cout << "Legal Commands (play ONE card per command; hand refills immediately after):\n";
    for (uint8_t ci = 0; ci < o.gremlin_hand.sz; ++ci) {
        uint8_t si = static_cast<uint8_t>(o.gremlin_hand.d[ci] - 10);
        uint8_t z1 = SLOW_ZONE1_BY_IDX[si];
        int8_t z2 = (SLOW_KIND_BY_IDX[si] == SLOW_DOUBLE_TROUBLE) ? SLOW_ZONE2_BY_IDX[si] : -1;
        int8_t first_sl = -1;
        int non_blk = 0;
        for (uint8_t sl = 0; sl < 9; ++sl) {
            uint8_t rz = o.room_zones[sl];
            if (rz != z1 && int8_t(rz) != z2) continue;
            if (first_sl < 0) first_sl = int8_t(sl);
            if (get_room_state(o.rooms_mask, sl) != ROOM_BLOCKED) {
                std::cout << "  play " << int(ci) << " " << int(sl) << "  (" << zlab(rz) << " " << rslab(get_room_state(o.rooms_mask, sl)) << ")\n";
                ++non_blk;
            }
        }
        if (non_blk == 0 && first_sl >= 0) {
            uint8_t sl = static_cast<uint8_t>(first_sl);
            std::cout << "  play " << int(ci) << " " << int(sl) << "  (" << zlab(o.room_zones[sl]) << " BLOCKED no-op)\n";
        }
    }
}

static void write_result_json(const std::string& path, const PlaySession& ps) {
    bool tw = (ps.s.phase == GPhase::TEAM_WIN);
    std::ofstream ofs(path);
    ofs << "{\n  \"seed\": " << ps.s.seed << ",\n  \"side\": \"" << (ps.side == 2 ? "pvp" : (ps.side == 0 ? "team" : "gremlin"))
        << "\",\n  \"gremlin_helper\": \"" << grem_seat_name(ps.s.gremlin_helper)
        << "\",\n  \"total_chores\": " << int(ps.s.total_chores)
        << ",\n  \"clock_len\": " << int(ps.s.cfg.clock_len)
        << ",\n  \"grem_plays\": " << int(ps.s.cfg.grem_plays)
        << ",\n  \"tool_on_team_chore\": " << (ps.s.cfg.tool_on_team_chore ? "true" : "false")
        << ",\n  \"winner\": \"" << (tw ? "TEAM_WIN" : "GREMLIN_WIN")
        << "\",\n  \"team_won\": " << (tw ? "true" : "false")
        << ",\n  \"loss\": \"" << gloss_name(ps.s.loss)
        << "\",\n  \"rounds\": " << int(ps.s.round_num)
        << ",\n  \"missions_done\": " << int(ps.s.done_chores.sz)
        << ",\n  \"blocked_end\": " << int(count_blocked_rooms(ps.s.rooms_mask)) << "\n}\n";
}

// ---------------------------------------------------------------------------
// Mandatory Test Suite (Conservation, Zero-Cheating Invariance, Gradchecks!)
// ---------------------------------------------------------------------------
static void run_tests() {
    FastRng rng(20261221ULL);
#ifdef GAZ2_ALL4_MODE
    const std::array<GremConfig, 8> cfgs = {{
        {4, 5, 6, 2, true, false, true, 4, 2, 4},   // raw4 standard
        {5, 5, 6, 2, true, false, true, 3, 3, 4},   // skip_abba, clutter 3
        {6, 5, 6, 0, true, false, true, 2, 4, 5},   // kids_only, tools 0, clutter 4, row 5
        {7, 6, 6, 1, true, false, true, 5, 5, 6},   // raw5, b6, tools 1, clutter 5, row 6
        {8, 5, 6, 2, true, false, true, 4, 2, 4},   // end4
        {9, 6, 6, 2, true, false, true, 2, 4, 4},   // end2_4
        {10, 6, 6, 1, true, false, true, 3, 3, 5},  // end3_4
        {11, 7, 5, 3, true, false, true, 5, 5, 6},  // end5_4
    }};
    constexpr uint8_t test_missions = 14;
    constexpr int test_max_steps = 300;
#else
    const std::array<GremConfig, 5> cfgs = {{
        {2, 4, 6, 2, true, false, true, 2},   // end2 standard
        {2, 4, 5, 2, true, false, true, 2},   // end2 5 clocks
        {2, 4, 6, 2, true, false, false, 2},  // end2 no tool refill
        {3, 4, 6, 2, true, false, true, 3},   // end3 3 gremlin plays
        {1, 5, 6, 3, true, false, true, 2},   // inter2 5 balagan 3 tools
    }};
    constexpr uint8_t test_missions = 10;
    constexpr int test_max_steps = 200;
#endif
    GremAZModel model; model.init(1337ULL);
    GremISMCTS mcts;
    int ti = 0, gi_chk = 0;
    for (size_t ci = 0; ci < cfgs.size(); ++ci) {
        int tc_cap = int((ci + 1) * 20), gc_cap = int((ci + 1) * 20);
        for (int g = 0; g < 80; ++g) {
            GremState s = create_initial(test_missions, uint32_t(12000 + ci * 500 + g), int8_t(g % 4), cfgs[ci]);
            TeamCanon tc; std::string err;
            for (int st = 0; st < test_max_steps && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
                if (!verify_72(s, &err)) { std::cerr << "FAIL 72 (" << cfg_label(cfgs[ci]) << "): " << err << "\n"; std::exit(1); }
                if (s.phase == GPhase::TEAM_TURN && ti < tc_cap && s.round_num >= 2) {
                    TeamObs o = to_team_obs(s);
                    GremState p = s;
                    rng.shuffle(p.gremlin_hand.d, p.gremlin_hand.sz);
                    rng.shuffle(p.gremlin_deck.d, p.gremlin_deck.sz);
                    rng.shuffle(p.chore_deck.d, p.chore_deck.sz);
                    rng.shuffle(p.tool_deck.d, p.tool_deck.sz);
                    p.seed ^= 0x13579BDFu;
                    TeamObs po = to_team_obs(p);
                    if (!(po == o)) { std::cerr << "FAIL TeamObs leak!\n"; std::exit(1); }
                    SearchCfg sc{}; sc.simulations = 20;
                    FastRng r1(444ULL + ti), r2(444ULL + ti);
                    if (mcts.search_team(o, tc, &model, sc, r1).action != mcts.search_team(po, tc, &model, sc, r2).action) {
                        std::cerr << "FAIL Team GremISMCTS invariance!\n"; std::exit(1);
                    }
                    ++ti;
                }
                if (s.phase == GPhase::GREMLIN_TURN && gi_chk < gc_cap && s.round_num >= 2) {
                    GremObs o = to_grem_obs(s);
                    GremState p = s;
                    rng.shuffle(p.gremlin_deck.d, p.gremlin_deck.sz);
                    rng.shuffle(p.chore_deck.d, p.chore_deck.sz);
                    rng.shuffle(p.tool_deck.d, p.tool_deck.sz);
                    p.seed ^= 0x2468ACE0u;
                    GremObs po = to_grem_obs(p);
                    if (!(po == o)) { std::cerr << "FAIL GremObs leak!\n"; std::exit(1); }
                    SearchCfg sc{}; sc.simulations = 20;
                    FastRng r1(555ULL + gi_chk), r2(555ULL + gi_chk);
                    if (mcts.search_grem(o, &model, sc, r1).action != mcts.search_grem(po, &model, sc, r2).action) {
                        std::cerr << "FAIL Gremlin GremISMCTS invariance!\n"; std::exit(1);
                    }
                    ++gi_chk;
                }
                if (s.phase == GPhase::GREMLIN_TURN) apply_grem_action(s, grem_heuristic(s));
                else apply_team_action(s, tc, team_heuristic(s, tc));
            }
        }
    }
    std::cout << "[PASS] " << (cfgs.size() * 80) << "/" << (cfgs.size() * 80) << " 72-card conservation (" << cfgs.size() << " configs) + " << ti << "/" << (cfgs.size() * 20) << " Team + " << gi_chk << "/" << (cfgs.size() * 20) << " Gremlin multi-ply IS-MCTS zero-cheating checks\n";

#ifdef GAZ2_ALL4_MODE
    // Targeted Wave 4 Tier 1 checks
    {
        auto req_t = [](bool cond, const char* msg) {
            if (!cond) { std::cerr << "FAIL W4 unit: " << msg << "\n"; std::exit(1); }
        };
        // 1. Confirm g[108..111] == 0.0f for Wave 3 default config
        GremConfig w3c{4, 6, 6, 1, true, false, true, 4, 5, 5, false, false, 3, false};
        GremState sw3 = create_initial(13, 55001u, -1, w3c);
        ObsFeat tkw3{}; fill_team_feat(to_team_obs(sw3), tkw3);
        for (int k = 108; k <= 111; ++k) req_t(tkw3.glob[k] == 0.0f, "W3 team g[108..111] must be 0");
        TeamCanon tcw3; while (sw3.phase != GPhase::GREMLIN_TURN) apply_team_action(sw3, tcw3, TA_END);
        ObsFeat gkw3{}; fill_grem_feat(to_grem_obs(sw3), gkw3);
        for (int k = 108; k <= 111; ++k) req_t(gkw3.glob[k] == 0.0f, "W3 grem g[108..111] must be 0");

        // 2. start_center + start_clutter=9 (and start_clutter=1)
        GremConfig c1{4, 5, 6, 1, true, false, true, 4, 1, 4, true, false, 3, false};
        GremState s1c = create_initial(13, 55000u, -1, c1);
        req_t(verify_72(s1c) && count_cluttered_rooms(s1c.rooms_mask) == 1 && get_room_state(s1c.rooms_mask, 4) == ROOM_CLUTTERED, "clutter=1 center only");
        GremConfig cc{4, 7, 6, 1, true, false, true, 4, 9, 4, true, false, 3, false};
        GremState sc = create_initial(13, 55002u, -1, cc);
        req_t(verify_72(sc), "center+cl9 verify_72");
        req_t(count_cluttered_rooms(sc.rooms_mask) == 9, "clutter=9 count");
        for (int h = 0; h < 4; ++h) req_t(sc.helper_pos[h] == 4, "all helpers start center");
        // 2b. start_pairs spawns {0,0,8,8}, encodes g[108]==-1.0f, rejects start_center && start_pairs
        GremConfig cp{4, 5, 6, 2, true, false, true, 4, 8, 4, false, false, 3, false, true, true};
        GremState sp = create_initial(13, 55003u, -1, cp);
        req_t(verify_72(sp) && sp.helper_pos[0] == 0 && sp.helper_pos[1] == 0 && sp.helper_pos[2] == 8 && sp.helper_pos[3] == 8, "start_pairs spawns {0,0,8,8}");
        ObsFeat tkp{}; fill_team_feat(to_team_obs(sp), tkp);
        req_t(tkp.glob[108] == -1.0f, "start_pairs team g[108] == -1.0f");
        { TeamCanon tcp; while (sp.phase != GPhase::GREMLIN_TURN) apply_team_action(sp, tcp, TA_END); }
        ObsFeat gkp{}; fill_grem_feat(to_grem_obs(sp), gkp);
        req_t(gkp.glob[108] == -1.0f, "start_pairs grem g[108] == -1.0f");
        bool threw_excl = false;
        try { GremFullConfig bad{13, cp}; bad.cfg.start_center = true; validate_grem_config(bad); } catch (const std::runtime_error&) { threw_excl = true; }
        req_t(threw_excl, "start_center && start_pairs must throw");
        // 2c. nael_with_mommy spawns {0,8,8,6}, encodes g[108]==-0.5f, rejects conflict with start_center/start_pairs
        GremConfig cnwm{4, 6, 6, 2, true, false, true, 4, 6, 4, false, false, 3, false, false, false, true};
        GremState snwm = create_initial(14, 55004u, -1, cnwm);
        req_t(verify_72(snwm) && snwm.helper_pos[0] == 0 && snwm.helper_pos[1] == 8 && snwm.helper_pos[2] == 8 && snwm.helper_pos[3] == 6, "nael_with_mommy spawns {0,8,8,6}");
        ObsFeat tkn{}; fill_team_feat(to_team_obs(snwm), tkn);
        req_t(tkn.glob[108] == -0.5f, "nael_with_mommy team g[108] == -0.5f");
        { TeamCanon tcp; while (snwm.phase != GPhase::GREMLIN_TURN) apply_team_action(snwm, tcp, TA_END); }
        ObsFeat gkn{}; fill_grem_feat(to_grem_obs(snwm), gkn);
        req_t(gkn.glob[108] == -0.5f, "nael_with_mommy grem g[108] == -0.5f");
        bool threw_nwm1 = false, threw_nwm2 = false;
        try { GremFullConfig bad{14, cnwm}; bad.cfg.start_center = true; validate_grem_config(bad); } catch (const std::runtime_error&) { threw_nwm1 = true; }
        try { GremFullConfig bad{14, cnwm}; bad.cfg.start_pairs = true; validate_grem_config(bad); } catch (const std::runtime_error&) { threw_nwm2 = true; }
        req_t(threw_nwm1 && threw_nwm2, "nael_with_mommy mutual exclusion must throw");

        // 3. all_team_chores + det_from_team/det_from_grem conservation
        GremConfig atc{4, 6, 6, 1, true, false, true, 4, 5, 4, false, true, 3, false};
        for (uint32_t sd = 55100u; sd < 55120u; ++sd) {
            GremState sa = create_initial(13, sd, -1, atc);
            req_t(verify_72(sa), "atc verify_72");
            int tc_in_active = 0;
            for (uint8_t i = 0; i < sa.chore_row.sz; ++i) if (!CHORE_IS_ERRAND[sa.chore_row.d[i]]) ++tc_in_active;
            for (uint8_t i = 0; i < sa.chore_deck.sz; ++i) if (!CHORE_IS_ERRAND[sa.chore_deck.d[i]]) ++tc_in_active;
            req_t(tc_in_active == 10, "atc all 10 team chores active");
            for (uint8_t i = 0; i < sa.boxed_chores.sz; ++i) req_t(CHORE_IS_ERRAND[sa.boxed_chores.d[i]], "atc no team chores boxed");
            FastRng drng(sd + 99u);
            TeamObs tao = to_team_obs(sa);
            GremState dt = det_from_team(tao, drng);
            req_t(dt.chore_deck.sz == sa.chore_deck.sz, "atc det_from_team deck sz");
            for (uint8_t i = 0; i < dt.boxed_chores.sz; ++i) req_t(CHORE_IS_ERRAND[dt.boxed_chores.d[i]], "atc det_from_team boxed errands only");
            TeamCanon tca; while (sa.phase != GPhase::GREMLIN_TURN) apply_team_action(sa, tca, TA_END);
            GremObs gao = to_grem_obs(sa);
            GremState dg = det_from_grem(gao, drng);
            uint32_t mbit = 0; int mcnt = 0;
            auto am = [&](uint8_t c) { mbit |= 1u << c; ++mcnt; };
            for (uint8_t i = 0; i < dg.chore_row.sz; ++i) am(dg.chore_row.d[i]);
            for (uint8_t i = 0; i < dg.chore_deck.sz; ++i) am(dg.chore_deck.d[i]);
            for (uint8_t i = 0; i < dg.done_chores.sz; ++i) am(dg.done_chores.d[i]);
            for (uint8_t i = 0; i < dg.boxed_chores.sz; ++i) am(dg.boxed_chores.d[i]);
            for (int h = 0; h < 4; ++h) for (uint8_t i = 0; i < dg.carried[h].sz; ++i) am(dg.carried[h].d[i]);
            req_t(mcnt == 18 && mbit == (1u << 18) - 1u, "atc det_from_grem 18-mission conservation");
            req_t(dg.boxed_chores.sz == 5 && dg.chore_deck.sz == sa.chore_deck.sz, "atc det_from_grem counts");
            for (uint8_t i = 0; i < dg.boxed_chores.sz; ++i) req_t(CHORE_IS_ERRAND[dg.boxed_chores.d[i]], "atc det_from_grem boxed errands only");
        }

        // 4. grem_hand_size=2
        GremConfig gh2{4, 6, 6, 1, true, false, true, 4, 5, 4, false, false, 2, false};
        GremState sh = create_initial(13, 55003u, -1, gh2);
        req_t(verify_72(sh) && sh.gremlin_hand.sz == 2, "gh2 init hand sz==2");
        TeamCanon tch; while (sh.phase != GPhase::GREMLIN_TURN) apply_team_action(sh, tch, TA_END);
        apply_grem_action(sh, 0);
        req_t(verify_72(sh) && sh.gremlin_hand.sz == 2, "gh2 post-play hand sz==2");

        // 5. dt_choose_both mid-DT2 verify_72 & completion
        GremConfig dtc{4, 6, 6, 1, true, false, true, 4, 5, 4, false, false, 3, true};
        GremState sdt = create_initial(13, 55004u, -1, dtc);
        TeamCanon tcdt; while (sdt.phase != GPhase::GREMLIN_TURN) apply_team_action(sdt, tcdt, TA_END);
        // Ensure a Double Trouble card is at hand slot 0 (swap with deck/discard cleanly)
        uint8_t old0 = sdt.gremlin_hand.d[0];
        if (SLOW_KIND_BY_IDX[old0 - 10] != SLOW_DOUBLE_TROUBLE) {
            bool swapped = false;
            for (uint8_t i = 1; i < sdt.gremlin_hand.sz && !swapped; ++i) {
                if (SLOW_KIND_BY_IDX[sdt.gremlin_hand.d[i] - 10] == SLOW_DOUBLE_TROUBLE) {
                    std::swap(sdt.gremlin_hand.d[0], sdt.gremlin_hand.d[i]); swapped = true;
                }
            }
            for (uint8_t i = 0; i < sdt.gremlin_deck.sz && !swapped; ++i) {
                if (SLOW_KIND_BY_IDX[sdt.gremlin_deck.d[i] - 10] == SLOW_DOUBLE_TROUBLE) {
                    std::swap(sdt.gremlin_hand.d[0], sdt.gremlin_deck.d[i]); swapped = true;
                }
            }
            req_t(swapped, "dt2 found DT card");
        }
        sdt.rooms_mask = 0; // all clear -> guaranteed >= 2 non-blocked in both zones
        uint8_t dt_z1 = SLOW_ZONE1_BY_IDX[sdt.gremlin_hand.d[0] - 10];
        uint8_t dt_z2 = static_cast<uint8_t>(SLOW_ZONE2_BY_IDX[sdt.gremlin_hand.d[0] - 10]);
        uint8_t pick1 = 255;
        for (uint8_t sl = 0; sl < 9; ++sl) if (sdt.room_zones[sl] == dt_z1) { pick1 = sl; break; }
        req_t(pick1 < 9, "dt2 found z1 slot");
        req_t(apply_grem_action(sdt, pick1), "dt2 pick1 ok");
        req_t(verify_72(sdt), "dt2 mid-pick verify_72");
        if (sdt.dt_z2 >= 0) {
            req_t(sdt.dt_z2 == int8_t(dt_z2) && sdt.dt_ci == 0 && sdt.phase == GPhase::GREMLIN_TURN, "dt2 state set");
            Vec<uint8_t, 27> a2; get_grem_actions(sdt, a2);
            req_t(a2.sz >= 2, "dt2 second pick has >=2 actions");
            req_t(apply_grem_action(sdt, a2.d[0]), "dt2 pick2 ok");
            req_t(sdt.dt_z2 == -1 && sdt.dt_ci == -1, "dt2 reset after pick2");
            req_t(verify_72(sdt), "dt2 post-pick2 verify_72");
        }
        // Test save/load roundtrip with dt_z2 >= 0
        PlaySession ps_dt{}; ps_dt.s = sdt; ps_dt.s.dt_z2 = 1; ps_dt.s.dt_ci = 0;
        req_t(save_sess("/tmp/w4_dt_sess.txt", ps_dt), "dt2 save_sess");
        PlaySession ps_dt2{};
        req_t(load_sess("/tmp/w4_dt_sess.txt", ps_dt2), "dt2 load_sess");
        std::remove("/tmp/w4_dt_sess.txt");
        req_t(ps_dt2.s.cfg == dtc && ps_dt2.s.dt_z2 == 1 && ps_dt2.s.dt_ci == 0, "dt2 sess roundtrip");

        // 6. r1_grem_skip: 4 consecutive Team turns in R1 with empty Gremlin hand, draw 3 at R2, normal R2 Gremlin turn
        GremConfig r1c{4, 6, 6, 2, true, false, true, 4, 9, 4, false, true, 3, false, true};
        GremState sr1 = create_initial(14, 55005u, -1, r1c);
        TeamCanon tcr1{};
        req_t(sr1.round_num == 1 && sr1.gremlin_hand.sz == 0 && verify_72(sr1), "r1s init empty hand verify_72");
        PlaySession ps_r1{}; ps_r1.s = sr1;
        req_t(save_sess("/tmp/w5_r1s_sess.txt", ps_r1), "r1s save_sess");
        PlaySession ps_r1_2{};
        req_t(load_sess("/tmp/w5_r1s_sess.txt", ps_r1_2), "r1s load_sess");
        std::remove("/tmp/w5_r1s_sess.txt");
        req_t(ps_r1_2.s.cfg == r1c && ps_r1_2.s.gremlin_hand.sz == 0 && ps_r1_2.s.round_num == 1, "r1s sess roundtrip");
        for (uint8_t h = 0; h < 4; ++h) {
            req_t(sr1.phase == GPhase::TEAM_TURN && sr1.round_num == 1 && sr1.active_helper == h && sr1.gremlin_hand.sz == 0, "r1s R1 team order");
            req_t(apply_team_action(sr1, tcr1, TA_END), "r1s R1 TA_END");
            req_t(verify_72(sr1), "r1s R1 verify_72");
        }
        req_t(sr1.round_num == 2 && sr1.clock_flipped == 1 && sr1.gremlin_hand.sz == 3 && sr1.phase == GPhase::TEAM_TURN, "r1s R2 start hand==3 clock==1");
        req_t(apply_team_action(sr1, tcr1, TA_END), "r1s R2 Abba TA_END");
        req_t(sr1.phase == GPhase::GREMLIN_TURN && sr1.gremlin_hand.sz == 3 && verify_72(sr1), "r1s R2 gremlin turn active");
        std::cout << "[PASS] Wave 4/5 Tier 1 targeted checks (W3 spare=0, center+cl9, all_team_chores, gh2, dt_choose_both, r1_grem_skip, sess)\n";
    }
#endif

    // Finite-difference gradient checks on both GAZ2 Grid-ResNet networks!
    GremState s = create_initial(10, 7777, 0, GremConfig{});
    TeamCanon tc; apply_team_action(s, tc, TA_END); apply_team_action(s, tc, TA_END);
    TeamObs to = to_team_obs(s); ObsFeat tf; fill_team_feat(to, tf);
    Vec<uint8_t, 40> ta; Mask73 tm; get_team_actions(s, tc, ta, &tm);
    float tpi[TEAM_ACTS]{}; for (uint8_t i = 0; i < ta.sz; ++i) tpi[ta.d[i]] = 1.0f / ta.sz;
    apply_team_action(s, tc, TA_END);
    GremObs go = to_grem_obs(s); ObsFeat gf; fill_grem_feat(go, gf);
    Vec<uint8_t, 27> ga; get_grem_actions(s, ga);
    float gpi[27]{}; for (uint8_t i = 0; i < ga.sz; ++i) gpi[i] = 1.0f / ga.sz;
    GazAux aux{0.3f, 0.2f, 0.4f};

    constexpr float EPS = 1e-3f;
    auto check_grad = [&](const char* name, std::vector<float>& params, auto fn) {
        std::vector<float> grad(params.size(), 0.0f);
        fn(grad.data());
        double max_err = 0.0;
        FastRng gr(9191ULL);
        std::vector<float> d1(params.size(), 0.0f);
        for (int k = 0; k < 64; ++k) {
            size_t idx = gr.next_below(static_cast<uint32_t>(params.size()));
            float orig = params[idx];
            std::fill(d1.begin(), d1.end(), 0.0f);
            params[idx] = orig + EPS; float lp = fn(d1.data());
            std::fill(d1.begin(), d1.end(), 0.0f);
            params[idx] = orig - EPS; float lm = fn(d1.data());
            params[idx] = orig;
            double fd = (double(lp) - double(lm)) / (2.0 * EPS);
            double err = std::abs(fd - double(grad[idx])) / std::max(1.0, std::abs(fd) + std::abs(double(grad[idx])));
            if (err > max_err) max_err = err;
        }
        if (max_err > 2e-3) { std::cerr << "FAIL gradcheck " << name << ": max_err=" << max_err << "\n"; std::exit(1); }
        std::cout << "[PASS] gradcheck " << name << " (params=" << params.size() << ", max_err=" << max_err << ")\n";
    };
    check_grad("Gaz2TeamNet", model.team.params, [&](float* g) { return model.team.forward_backward(tf, 0.8f, aux, true, tm, tpi, g); });
    check_grad("Gaz2GremNet", model.grem.params, [&](float* g) { return model.grem.forward_backward(gf, 0.2f, aux, true, go.gremlin_hand, ga, gpi, g); });

    // Save/load + export Int8 JSON roundtrip
    if (!model.save("/tmp/gaz2_rt.bin")) { std::cerr << "FAIL save\n"; std::exit(1); }
    GremAZModel m2;
    if (!m2.load("/tmp/gaz2_rt.bin") || !m2.export_int8_json("/tmp/gaz2_rt.json")) { std::cerr << "FAIL load/export\n"; std::exit(1); }
    if (std::abs(model.team.eval_value(tf) - m2.team.eval_value(tf)) > 1e-6f) { std::cerr << "FAIL roundtrip mismatch\n"; std::exit(1); }
    std::remove("/tmp/gaz2_rt.bin"); std::remove("/tmp/gaz2_rt.json");

    // Speed check
    auto ts0 = std::chrono::steady_clock::now();
    SearchCfg sc{}; sc.simulations = 200;
    mcts.search_team(to, tc, &model, sc, rng);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ts0).count();
    std::cout << "[PASS] GAZ2 save/load/export-int8 verified; 200-sim multi-ply IS-MCTS speed: " << std::fixed << std::setprecision(2) << ms << " ms/step (1 core)\n";
}

static int parse_int_strict_grem(const std::string& s, const std::string& flag) {
    size_t pos = 0;
    int val = 0;
    try {
        val = std::stoi(s, &pos);
    } catch (const std::exception&) {
        throw std::runtime_error("Invalid integer for " + flag + ": " + s);
    }
    if (pos != s.size()) {
        throw std::runtime_error("Invalid integer for " + flag + ": " + s);
    }
    return val;
}

static uint8_t parse_u8_flag(const std::string& s, const std::string& flag) {
    int val = parse_int_strict_grem(s, flag);
    if (val < 0 || val > 255) {
        throw std::runtime_error("Out of range " + flag + ": " + std::to_string(val));
    }
    return static_cast<uint8_t>(val);
}

static bool is_cfg_flag(const std::string& a) {
    return a == "--rhythm" || a == "--balagan" || a == "--clocks" || a == "--start-tools" ||
           a == "--box-aviel" || a == "--allow-lure" || a == "--tool-on-tc" || a == "--grem-plays"
#ifdef GAZ2_ALL4_MODE
           || a == "--start-clutter" || a == "--chore-row"
           || a == "--start-center" || a == "--start-pairs" || a == "--nael-with-mommy" || a == "--all-team-chores"
           || a == "--grem-hand" || a == "--dt-choose-both"
           || a == "--r1-grem-skip"
#endif
    ;
}

static void parse_cfg_flags(int argc, char** argv, GremConfig& cfg) {
    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        if (!is_cfg_flag(a)) continue;
        if (i + 1 >= argc) {
            throw std::runtime_error("Missing value for " + a);
        }
        std::string v = argv[++i];
#ifdef GAZ2_ALL4_MODE
        if (a == "--rhythm") { cfg.rhythm = parse_rhythm(v); cfg.grem_plays = canonical_grem_plays_for(cfg.rhythm); }
#else
        if (a == "--rhythm") { cfg.rhythm = parse_rhythm(v); if (cfg.rhythm == 3) cfg.grem_plays = 3; }
#endif
        else if (a == "--balagan") cfg.balagan_limit = parse_u8_flag(v, a);
        else if (a == "--clocks") cfg.clock_len = parse_u8_flag(v, a);
        else if (a == "--start-tools") cfg.start_tools = parse_u8_flag(v, a);
        else if (a == "--box-aviel") cfg.box_aviel = (parse_int_strict_grem(v, a) != 0);
        else if (a == "--allow-lure") cfg.allow_lure = (parse_int_strict_grem(v, a) != 0);
        else if (a == "--tool-on-tc") cfg.tool_on_team_chore = (parse_int_strict_grem(v, a) != 0);
        else if (a == "--grem-plays") cfg.grem_plays = parse_u8_flag(v, a);
#ifdef GAZ2_ALL4_MODE
        else if (a == "--start-clutter") cfg.start_clutter = parse_u8_flag(v, a);
        else if (a == "--chore-row") cfg.chore_row_size = parse_u8_flag(v, a);
        else if (a == "--start-center") cfg.start_center = (parse_int_strict_grem(v, a) != 0);
        else if (a == "--start-pairs") cfg.start_pairs = (parse_int_strict_grem(v, a) != 0);
        else if (a == "--nael-with-mommy") cfg.nael_with_mommy = (parse_int_strict_grem(v, a) != 0);
        else if (a == "--all-team-chores") cfg.all_team_chores = (parse_int_strict_grem(v, a) != 0);
        else if (a == "--grem-hand") cfg.grem_hand_size = parse_u8_flag(v, a);
        else if (a == "--dt-choose-both") cfg.dt_choose_both = (parse_int_strict_grem(v, a) != 0);
        else if (a == "--r1-grem-skip") cfg.r1_grem_skip = (parse_int_strict_grem(v, a) != 0);
#endif
    }
}

static void verify_ts_parity(const std::string& path) {
    std::ifstream ifs(path);
    if (!ifs) { std::cerr << "FAIL: cannot open " << path << "\n"; std::exit(1); }
    std::ostringstream oss; oss << ifs.rdbuf();
    shabbat::JsonValue root = shabbat::parse_json(oss.str());

    auto req = [](bool cond, const std::string& msg) {
        if (!cond) { std::cerr << "FAIL GREMLIN PARITY: " << msg << "\n"; std::exit(1); }
    };
    auto check_state = [&](const GremState& s, const shabbat::JsonValue& exp, const std::string& lab) {
        std::string err;
        req(verify_72(s, &err), lab + " 72-card: " + err);
#ifdef GAZ2_ALL4_MODE
        const std::string exp_gh = (s.gremlin_helper == 4) ? "BALAGAN_GREMLIN" : std::string(shabbat::SEAT_ORDER[s.gremlin_helper]);
        req(exp_gh == exp.at("gremlinHelperId").as_string(), lab + " gremlinHelperId got=" + exp_gh + " exp=" + exp.at("gremlinHelperId").as_string());
        if (exp.has("gremlinPos")) req(int(s.gremlin_pos) == exp.at("gremlinPos").as_int(), lab + " gremlinPos got=" + std::to_string(int(s.gremlin_pos)) + " exp=" + std::to_string(exp.at("gremlinPos").as_int()));
#else
        req(std::string(shabbat::SEAT_ORDER[s.gremlin_helper]) == exp.at("gremlinHelperId").as_string(), lab + " gremlinHelperId");
#endif
        req(int(s.round_num) == exp.at("round").as_int(), lab + " round");
        req(int(s.step_in_round) == exp.at("stepInRound").as_int(), lab + " stepInRound");
        req(int(s.total_turns) == exp.at("totalTurns").as_int(), lab + " totalTurns");
        const std::string eph = exp.at("phase").as_string();
        std::string cph = (s.phase == GPhase::TEAM_WIN) ? "TEAM_WIN"
                        : (s.phase == GPhase::GREMLIN_WIN) ? "GREMLIN_WIN"
                        : (s.phase == GPhase::GREMLIN_TURN) ? "GREMLIN_TURN"
                        : (s.phase == GPhase::TEAM_IC2) ? "TEAM_SUBSTEP" : "TEAM_TURN";
        req(cph == eph, lab + " phase got=" + cph + " exp=" + eph);
        const std::string eloss = exp.at("lossKind").is_null() ? "NONE" : exp.at("lossKind").as_string();
        req(std::string(gloss_name(s.loss)) == eloss, lab + " lossKind");
        const auto& rms = exp.at("rooms").as_array();
        req(rms.size() == 9, lab + " rooms.size");
        for (int i = 0; i < 9; ++i) {
            req(rms[i].at("cardId").as_string() == shabbat::ROOM_IDS[s.room_ids[i]], lab + " room id " + std::to_string(i));
            req(rms[i].at("state").as_string() == shabbat::ROOM_STATE_NAMES[shabbat::get_room_state(s.rooms_mask, uint8_t(i))], lab + " room state " + std::to_string(i));
        }
        const auto& hs = exp.at("helperPos").as_array();
        for (int h = 0; h < 4; ++h) req(hs[h].as_int() == int(s.helper_pos[h]), lab + " helperPos " + std::to_string(h));
        auto chk_ids = [&](const char* k, const auto& vec, const auto& tbl, int off) {
            const auto& arr = exp.at(k).as_array();
            req(arr.size() == vec.sz, lab + " " + k + " size got=" + std::to_string(vec.sz) + " exp=" + std::to_string(arr.size()));
            for (size_t i = 0; i < arr.size(); ++i) {
                req(arr[i].as_string() == tbl[vec.d[i] - off], lab + " " + k + "[" + std::to_string(i) + "]");
            }
        };
        chk_ids("choreRow", s.chore_row, shabbat::CHORE_IDS, 0);
        chk_ids("choreDeck", s.chore_deck, shabbat::CHORE_IDS, 0);
        chk_ids("doneChores", s.done_chores, shabbat::CHORE_IDS, 0);
        chk_ids("readyTools", s.ready_tools, shabbat::TOOL_IDS, 0);
        chk_ids("toolDeck", s.tool_deck, shabbat::TOOL_IDS, 0);
        chk_ids("toolDiscard", s.tool_discard, shabbat::TOOL_IDS, 0);
        chk_ids("clockShields", s.clock_shields, shabbat::TOOL_IDS, 0);
        chk_ids("boxedTools", s.boxed_tools, shabbat::TOOL_IDS, 0);
        chk_ids("gremlinHand", s.gremlin_hand, shabbat::SLOW_IDS, 10);
        chk_ids("gremlinDeck", s.gremlin_deck, shabbat::SLOW_IDS, 10);
        chk_ids("gremlinDiscard", s.gremlin_discard, shabbat::SLOW_IDS, 10);
        chk_ids("boxedSlowDowns", s.boxed_slows, shabbat::SLOW_IDS, 0);
        req(int(s.clock_flipped) == exp.at("clockFlipped").as_int(), lab + " clockFlipped");
    };

#ifdef GAZ2_ALL4_MODE
    auto default_m12_cfg = []() {
        GremConfig c{};
        c.rhythm = 4;
        c.grem_plays = 4;
        c.balagan_limit = 5;
        c.clock_len = 6;
        c.start_clutter = 9;
        c.chore_row_size = 4;
        c.start_tools = 2;
        c.tool_on_team_chore = true;
        c.box_aviel = true;
        c.allow_lure = false;
        c.start_center = false;
        c.start_pairs = false;
        c.nael_with_mommy = false;
        c.all_team_chores = false;
        c.grem_hand_size = 3;
        c.dt_choose_both = false;
        c.r1_grem_skip = true;
        return c;
    };
    auto cfg_for_entry = [&](const shabbat::JsonValue& entry, uint8_t tm) {
        if (entry.has("config") && entry.at("config").is_object()) {
            GremFullConfig fc = parse_grem_config_json(entry.at("config"));
            (void)tm;
            return fc.cfg;
        }
        return default_m12_cfg();
    };
#else
    GremConfig shipped{}; // end3, 5-Blocked, 6 clocks, 2 tools, box_aviel=true, tool_on_tc=true, 3 plays
#endif
    int setups_ok = 0;
    for (const auto& entry : root.at("setups").as_array()) {
        uint32_t seed = static_cast<uint32_t>(entry.at("seed").as_int());
        uint8_t tm = static_cast<uint8_t>(entry.at("totalMissions").as_int());
        int8_t fg = entry.at("forcedGremlin").is_null() ? -1 : static_cast<int8_t>(entry.at("forcedGremlin").as_int());
#ifdef GAZ2_ALL4_MODE
        GremState s = create_initial(tm, seed, fg, cfg_for_entry(entry, tm));
#else
        GremState s = create_initial(tm, seed, fg, shipped);
#endif
        check_state(s, entry.at("state"), "setup s" + std::to_string(seed));
        ++setups_ok;
    }

    int steps_ok = 0;
    for (const auto& tr : root.at("traces").as_array()) {
        const std::string tname = tr.at("name").as_string();
        uint32_t seed = static_cast<uint32_t>(tr.at("seed").as_int());
        uint8_t tm = static_cast<uint8_t>(tr.at("totalMissions").as_int());
        int8_t fg = tr.at("forcedGremlin").is_null() ? -1 : static_cast<int8_t>(tr.at("forcedGremlin").as_int());
#ifdef GAZ2_ALL4_MODE
        GremState s = create_initial(tm, seed, fg, cfg_for_entry(tr, tm));
#else
        GremState s = create_initial(tm, seed, fg, shipped);
#endif
        TeamCanon tc{};
        check_state(s, tr.at("initial"), tname + " init");
        for (const auto& st : tr.at("steps").as_array()) {
            std::string lab = tname + " step=" + std::to_string(st.at("step").as_int());
            const std::string side = st.at("side").as_string();
            if (side == "GREMLIN") {
                // Verify exact legal action codes match TS getGremlinLegalPlays!
                Vec<uint8_t, 27> legal;
                get_grem_actions(s, legal);
                const auto& exp_la = st.at("legalCodes").as_array();
                req(legal.sz == exp_la.size(), lab + " legalCodes size got=" + std::to_string(legal.sz) + " exp=" + std::to_string(exp_la.size()));
                for (size_t i = 0; i < exp_la.size(); ++i) {
                    req(int(legal.d[i]) == exp_la[i].as_int(), lab + " legalCodes[" + std::to_string(i) + "]");
                }
                uint8_t code = static_cast<uint8_t>(st.at("code").as_int());
                req(apply_grem_action(s, code), lab + " apply_grem_action failed");
            } else {
                uint8_t code = static_cast<uint8_t>(st.at("code").as_int());
                req(apply_team_action(s, tc, code), lab + " apply_team_action failed code=" + std::to_string(code));
            }
            check_state(s, st.at("post"), lab);
            ++steps_ok;
        }
    }
    std::cout << "[PASS] Gremlin TS<->C++ bit-for-bit parity verified: " << setups_ok << " setups, " << steps_ok << " trace steps!\n";
}

static void run_fuzz_configs(int n) {
    if (n <= 0) throw std::runtime_error("--fuzz-configs requires N > 0");
    FastRng rng(20261226ULL);
    GremAZModel model;
    model.init(4242ULL);
    GremISMCTS mcts;
#ifdef GAZ2_ALL4_MODE
    static constexpr uint8_t kRhythms[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
    int invar_team = 0, invar_grem = 0;

    for (int i = 0; i < n; ++i) {
        GremFullConfig fc{};
        fc.total_chores = static_cast<uint8_t>(4 + rng.next_below(15)); // [4, 18]
        uint8_t rh = (i < 12) ? kRhythms[i] : static_cast<uint8_t>(rng.next_below(12));
        fc.cfg.rhythm = rh;
        fc.cfg.grem_plays = canonical_grem_plays_for(rh);
        fc.cfg.balagan_limit = static_cast<uint8_t>(3 + rng.next_below(5)); // [3, 7]
        fc.cfg.clock_len = static_cast<uint8_t>(4 + rng.next_below(5));     // [4, 8]
        fc.cfg.start_tools = static_cast<uint8_t>(rng.next_below(4));       // [0, 3]
        fc.cfg.start_clutter = static_cast<uint8_t>(1 + rng.next_below(9)); // [1, 9]
        fc.cfg.chore_row_size = static_cast<uint8_t>(4 + rng.next_below(3));// [4, 6]
        fc.cfg.tool_on_team_chore = (rng.next_below(2) != 0);
        fc.cfg.box_aviel = (rng.next_below(2) != 0);
        fc.cfg.allow_lure = (rh >= 4) ? false : (rng.next_below(2) != 0);
        fc.cfg.start_center = (rh >= 4) ? (rng.next_below(2) != 0) : false;
        fc.cfg.start_pairs = (rh >= 4 && !fc.cfg.start_center) ? (rng.next_below(2) != 0) : false;
        fc.cfg.nael_with_mommy = (rh >= 4 && !fc.cfg.start_center && !fc.cfg.start_pairs) ? (rng.next_below(2) != 0) : false;
        fc.cfg.all_team_chores = (rh >= 4 && fc.total_chores >= 10) ? (rng.next_below(2) != 0) : false;
        fc.cfg.grem_hand_size = (rh >= 4) ? static_cast<uint8_t>(2 + rng.next_below(2)) : 3;
        fc.cfg.dt_choose_both = (rh >= 4) ? (rng.next_below(2) != 0) : false;
        fc.cfg.r1_grem_skip = (rh >= 4) ? (rng.next_below(2) != 0) : false;
#else
    static constexpr uint8_t kRhythms[4] = {0, 1, 2, 3};
    int invar_team = 0, invar_grem = 0;

    for (int i = 0; i < n; ++i) {
        GremFullConfig fc{};
        fc.total_chores = static_cast<uint8_t>(4 + rng.next_below(15)); // [4, 18]
        uint8_t rh = (i < 4) ? kRhythms[i] : static_cast<uint8_t>(rng.next_below(4));
        fc.cfg.rhythm = rh;
        fc.cfg.grem_plays = canonical_grem_plays_for(rh);
        fc.cfg.balagan_limit = static_cast<uint8_t>(3 + rng.next_below(5)); // [3, 7]
        fc.cfg.clock_len = static_cast<uint8_t>(4 + rng.next_below(5));     // [4, 8]
        fc.cfg.start_tools = static_cast<uint8_t>(1 + rng.next_below(3));   // [1, 3]
        fc.cfg.tool_on_team_chore = (rng.next_below(2) != 0);
        fc.cfg.box_aviel = (rng.next_below(2) != 0);
        fc.cfg.allow_lure = (rng.next_below(2) != 0);
#endif
        validate_grem_config(fc);

        std::string j1 = grem_config_to_json(fc);
        GremFullConfig fc2 = parse_grem_config_json(shabbat::parse_json(j1));
        std::string j2 = grem_config_to_json(fc2);
        if (j1 != j2) {
            std::cerr << "FAIL gremlin fuzz JSON roundtrip: " << j1 << " vs " << j2 << "\n";
            std::exit(1);
        }

        GremState s = create_initial(fc.total_chores, static_cast<uint32_t>(30000 + i), static_cast<int8_t>(i % 4), fc.cfg);
        TeamCanon tc{};
        std::string err;
        bool checked_t = false, checked_g = false;
#ifdef GAZ2_ALL4_MODE
        for (int st = 0; st < 300 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
#else
        for (int st = 0; st < 200 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
#endif
            if (!verify_72(s, &err)) {
                std::cerr << "FAIL gremlin fuzz 72-card cfg=" << j1 << " err=" << err << "\n";
                std::exit(1);
            }
            if (s.phase == GPhase::TEAM_TURN && !checked_t && s.round_num >= 2) {
                TeamObs o = to_team_obs(s);
                GremState p = s;
                if (p.gremlin_hand.sz > 1) rng.shuffle(p.gremlin_hand.d, p.gremlin_hand.sz);
                if (p.gremlin_deck.sz > 1) rng.shuffle(p.gremlin_deck.d, p.gremlin_deck.sz);
                if (p.chore_deck.sz > 1) rng.shuffle(p.chore_deck.d, p.chore_deck.sz);
                if (p.tool_deck.sz > 1) rng.shuffle(p.tool_deck.d, p.tool_deck.sz);
                p.seed ^= 0x13579BDFu;
                TeamObs po = to_team_obs(p);
                if (!(po == o)) {
                    std::cerr << "FAIL gremlin fuzz TeamObs leak cfg=" << j1 << "\n";
                    std::exit(1);
                }
                SearchCfg sc{}; sc.simulations = 16;
                FastRng r1(1100ULL + i), r2(1100ULL + i);
                if (mcts.search_team(o, tc, &model, sc, r1).action != mcts.search_team(po, tc, &model, sc, r2).action) {
                    std::cerr << "FAIL gremlin fuzz Team IS-MCTS invariance cfg=" << j1 << "\n";
                    std::exit(1);
                }
                checked_t = true;
                ++invar_team;
            }
            if (s.phase == GPhase::GREMLIN_TURN && !checked_g && s.round_num >= 2) {
                GremObs o = to_grem_obs(s);
                GremState p = s;
                if (p.gremlin_deck.sz > 1) rng.shuffle(p.gremlin_deck.d, p.gremlin_deck.sz);
                if (p.chore_deck.sz > 1) rng.shuffle(p.chore_deck.d, p.chore_deck.sz);
                if (p.tool_deck.sz > 1) rng.shuffle(p.tool_deck.d, p.tool_deck.sz);
                p.seed ^= 0x2468ACE0u;
                GremObs po = to_grem_obs(p);
                if (!(po == o)) {
                    std::cerr << "FAIL gremlin fuzz GremObs leak cfg=" << j1 << "\n";
                    std::exit(1);
                }
                SearchCfg sc{}; sc.simulations = 16;
                FastRng r1(2200ULL + i), r2(2200ULL + i);
                if (mcts.search_grem(o, &model, sc, r1).action != mcts.search_grem(po, &model, sc, r2).action) {
                    std::cerr << "FAIL gremlin fuzz Grem IS-MCTS invariance cfg=" << j1 << "\n";
                    std::exit(1);
                }
                checked_g = true;
                ++invar_grem;
            }
            if (s.phase == GPhase::GREMLIN_TURN) apply_grem_action(s, grem_heuristic(s));
            else apply_team_action(s, tc, team_heuristic(s, tc));
        }
    }

    // Verify single-legal-action root_q evaluates the value net (not hardcoded 0.5f)
    {
        GremState st = create_initial(10, 40001u, 0, GremConfig{});
        st.phase = GPhase::TEAM_TURN;
        st.actions_rem = 0;
        st.mommy_free_used = true;
        while (!st.ready_tools.empty()) { st.tool_discard.push(st.ready_tools.d[--st.ready_tools.sz]); }
        for (int h = 0; h < 4; ++h) {
            while (!st.carried[h].empty()) { st.done_chores.push(st.carried[h].d[--st.carried[h].sz]); }
        }
        TeamCanon tc{};
        Vec<uint8_t, 40> ta;
        get_team_actions(st, tc, ta);
        if (ta.sz != 1) {
            std::cerr << "FAIL expected 1 team action in single-action check, got " << int(ta.sz) << "\n";
            std::exit(1);
        }
        TeamObs to = to_team_obs(st);
        ObsFeat ff;
        fill_team_feat(to, ff);
        float exp_v = std::clamp(model.team.eval_value(ff), 0.0f, 1.0f);
        SearchCfg sc{}; sc.simulations = 8; sc.collect_trace = true;
        FastRng r(77ULL);
        SearchOut out = mcts.search_team(to, tc, &model, sc, r);
        if (std::fabs(out.root_q - exp_v) > 1e-5f || out.step_trace.n_legal != 1) {
            std::cerr << "FAIL team single-action root_q mismatch: got=" << out.root_q << " exp=" << exp_v << "\n";
            std::exit(1);
        }
    }
    {
        GremState sg = create_initial(10, 40002u, 0, GremConfig{});
        sg.phase = GPhase::GREMLIN_TURN;
        // Keep only 1 card in hand and block every room so canonical no-op emits exactly 1 play
        while (sg.gremlin_hand.sz > 1) { sg.gremlin_deck.push(sg.gremlin_hand.d[--sg.gremlin_hand.sz]); }
        for (uint8_t sl = 0; sl < 9; ++sl) sg.rooms_mask = shabbat::set_room_state(sg.rooms_mask, sl, shabbat::ROOM_BLOCKED);
        Vec<uint8_t, 27> ga;
        get_grem_actions(sg, ga);
        if (ga.sz != 1) {
            std::cerr << "FAIL expected 1 grem action in single-action check, got " << int(ga.sz) << "\n";
            std::exit(1);
        }
        GremObs go = to_grem_obs(sg);
        ObsFeat ff;
        fill_grem_feat(go, ff);
        float exp_v = std::clamp(model.grem.eval_value(ff), 0.0f, 1.0f);
        SearchCfg sc{}; sc.simulations = 8; sc.collect_trace = true;
        FastRng r(88ULL);
        SearchOut out = mcts.search_grem(go, &model, sc, r);
        if (std::fabs(out.root_q - exp_v) > 1e-5f || out.step_trace.n_legal != 1) {
            std::cerr << "FAIL grem single-action root_q mismatch: got=" << out.root_q << " exp=" << exp_v << "\n";
            std::exit(1);
        }
    }

    std::cout << "[PASS] Gremlin fuzz-configs verified: " << n << " configs, "
              << invar_team << " team + " << invar_grem << " grem invariance checks, single-action root_q exact\n";
}

static const char* zch(uint8_t z) noexcept { static const char* Z[4] = {"K", "D", "T", "U"}; return z < 4 ? Z[z] : "?"; }
static const char* rsch(uint8_t st) noexcept { return st == ROOM_BLOCKED ? "B" : (st == ROOM_CLUTTERED ? "c" : "."); }

static void get_team_text_play_actions(const GremState& s, Vec<uint8_t, 64>& out) noexcept {
    out.clear();
    auto push = [&](uint8_t a) { out.push(a); };
    if (s.phase == GPhase::TEAM_IC2) {
        push(TA_IC_OK);
        for (uint8_t r = 0; r < 9; ++r) {
            if (static_cast<int8_t>(r) != s.ic_pick1 && get_room_state(s.rooms_mask, r) == ROOM_CLUTTERED) {
                push(static_cast<uint8_t>(TA_IC + r));
            }
        }
        return;
    }
    if (s.phase != GPhase::TEAM_TURN) return;
    uint8_t act = s.active_helper, sl = s.helper_pos[act], rz = s.room_zones[sl];
    uint8_t rst = get_room_state(s.rooms_mask, sl);
    bool has_ap = s.actions_rem > 0;
    bool mf = (act == HELPER_MOMMY && !s.mommy_free_used);
    bool mate = false;
    for (uint8_t h = 0; h < 4; ++h) if (h != act && h != s.gremlin_helper && s.helper_pos[h] == sl) mate = true;
    bool nael_here = (s.gremlin_helper != HELPER_NAEL && s.helper_pos[HELPER_NAEL] == sl && rst == ROOM_CLUTTERED && mate);

    if (has_ap) {
        for (uint8_t dst = 0; dst < 9; ++dst) {
            if (dst == sl) continue;
            if (act == HELPER_MEKIMI || (ORTHO_NEIGHBOR_MASKS[sl] & (1u << dst))) push(static_cast<uint8_t>(TA_MOVE + dst));
        }
        if (rst == ROOM_CLUTTERED || (rst == ROOM_BLOCKED && (mate || act == HELPER_ABBA))) push(TA_TIDY);
        if (mate && (rst == ROOM_CLEAR || nael_here)) {
            for (uint8_t i = 0; i < s.chore_row.sz; ++i) {
                if (!CHORE_IS_ERRAND[s.chore_row.d[i]] && CHORE_START_ZONE[s.chore_row.d[i]] == rz) { push(TA_TEAM); break; }
            }
        }
        if (ready_tc(s, TOOL_ICE_COFFEE) > 0) {
            for (uint8_t r = 0; r < 9; ++r) if (get_room_state(s.rooms_mask, r) == ROOM_CLUTTERED) push(static_cast<uint8_t>(TA_IC + r));
        }
        if (ready_tc(s, TOOL_SNACK_SUMMONS) > 0) {
            for (uint8_t h = 0; h < 4; ++h) if (h != act && h != s.gremlin_helper && s.helper_pos[h] != sl) push(static_cast<uint8_t>(TA_SNACK + h));
        }
        if (ready_tc(s, TOOL_EARLY_PREP) > 0 && s.clock_shields.sz < s.clock_rem()) push(TA_AVIEL);
        if (s.cfg.allow_lure && s.gremlin_helper < 4 && s.helper_pos[s.gremlin_helper] == sl) {
            for (uint8_t dst = 0; dst < 9; ++dst) {
                if (dst != sl && get_room_state(s.rooms_mask, dst) == ROOM_CLEAR) push(static_cast<uint8_t>(TA_LURE + dst));
            }
        }
    }
    if ((has_ap || mf) && (rst == ROOM_CLEAR || (rst == ROOM_CLUTTERED && act == HELPER_MOMMY))) {
        uint8_t ezm = 0;
        for (uint8_t i = 0; i < s.chore_row.sz; ++i) {
            uint8_t c = s.chore_row.d[i];
            if (CHORE_IS_ERRAND[c] && CHORE_START_ZONE[c] == rz) {
                uint8_t ez = static_cast<uint8_t>(CHORE_END_ZONE[c]);
                if ((ezm & (1u << ez)) == 0) { ezm |= 1u << ez; push(static_cast<uint8_t>(TA_PU + ez)); }
            }
        }
        for (uint8_t i = 0; i < s.carried[act].sz; ++i) {
            if (CHORE_END_ZONE[s.carried[act].d[i]] == static_cast<int8_t>(rz)) { push(TA_DEL); break; }
        }
    }
    if (mate) {
        for (uint8_t h = 0; h < 4; ++h) {
            if (h == act || h == s.gremlin_helper || s.helper_pos[h] != sl) continue;
            uint8_t ezm = 0;
            for (uint8_t i = 0; i < s.carried[h].sz; ++i) ezm |= 1u << CHORE_END_ZONE[s.carried[h].d[i]];
            for (uint8_t ez = 0; ez < 4; ++ez) {
                if (ezm & (1u << ez)) push(static_cast<uint8_t>(TA_TAKE + ((h << 2) | ez)));
            }
        }
        uint8_t aez = 0;
        for (uint8_t i = 0; i < s.carried[act].sz; ++i) aez |= 1u << CHORE_END_ZONE[s.carried[act].d[i]];
        for (uint8_t h = 0; h < 4; ++h) {
            if (h == act || h == s.gremlin_helper || s.helper_pos[h] != sl) continue;
            for (uint8_t ez = 0; ez < 4; ++ez) {
                if (aez & (1u << ez)) push(static_cast<uint8_t>(TA_GIVE + ((h << 2) | ez)));
            }
        }
    }
    push(TA_END);
}

static bool apply_team_text_play_action(GremState& s, TeamCanon& canon, uint8_t a) noexcept {
    if (s.phase == GPhase::TEAM_TURN && a >= TA_IC && a < TA_IC + 9) {
        uint8_t r1 = static_cast<uint8_t>(a - TA_IC);
        if (get_room_state(s.rooms_mask, r1) != ROOM_CLUTTERED) return false;
        uint8_t clut_cnt = 0;
        for (uint8_t r = 0; r < 9; ++r) {
            if (get_room_state(s.rooms_mask, r) == ROOM_CLUTTERED) ++clut_cnt;
        }
        if (clut_cnt <= 1) {
            return apply_team_action(s, canon, a, true);
        }
        s.ic_pick1 = static_cast<int8_t>(r1);
        s.phase = GPhase::TEAM_IC2;
        return true;
    }
    bool ok = apply_team_action(s, canon, a, true);
    if (ok) {
        // Human turns never apply canonical symmetry pruning locks
        canon.reset();
    }
    return ok;
}

static const char* hname_tp(uint8_t h) noexcept {
    static const char* H[4] = {"Abba", "Nael", "Mommy", "Mekimi"};
    return h < 4 ? H[h] : "?";
}

static std::string slab_short_tp(uint8_t ec) {
    uint8_t si = static_cast<uint8_t>(ec - 10);
    if (SLOW_KIND_BY_IDX[si] == SLOW_TIME_FLIES) return "[TIME_FLIES:+Clock+Kitchen]";
    if (SLOW_KIND_BY_IDX[si] == SLOW_DOUBLE_TROUBLE) {
        return std::string("[DOUBLE:") + zlab(SLOW_ZONE1_BY_IDX[si]) + "+" + zlab(static_cast<uint8_t>(SLOW_ZONE2_BY_IDX[si])) + "]";
    }
    return std::string("[") + zlab(SLOW_ZONE1_BY_IDX[si]) + "]";
}

static std::string tact_tp_label(const uint8_t room_zones[9], uint8_t a) {
    if (a < 9) return "MOVE(s" + std::to_string(a) + " " + zlab(room_zones[a]) + ")";
    if (a >= TA_IC && a < TA_IC + 9) {
        uint8_t r = static_cast<uint8_t>(a - TA_IC);
        return "IC_PICK(s" + std::to_string(r) + " " + zlab(room_zones[r]) + ")";
    }
    if (a == TA_IC_OK) return "IC_DONE";
    if (a == TA_TIDY) return "TIDY";
    if (a == TA_TEAM) return "TEAM_CHORE";
    if (a >= TA_PU && a < TA_PU + 4) return std::string("PICKUP(->") + zlab(static_cast<uint8_t>(a - TA_PU)) + ")";
    if (a == TA_DEL) return "DELIVER";
    if (a >= TA_SNACK && a < TA_SNACK + 4) return std::string("SNACK(") + hname_tp(static_cast<uint8_t>(a - TA_SNACK)) + ")";
    if (a == TA_AVIEL) return "AVIEL";
    if (a == TA_END) return "END_TURN";
    if (a >= TA_LURE && a < TA_LURE + 9) {
        uint8_t r = static_cast<uint8_t>(a - TA_LURE);
        return "LURE(s" + std::to_string(r) + " " + zlab(room_zones[r]) + ")";
    }
    if (a >= TA_GIVE && a < TA_TAKE) {
        uint8_t c = static_cast<uint8_t>(a - TA_GIVE);
        return std::string("GIVE(") + hname_tp(static_cast<uint8_t>(c >> 2)) + ",->" + zlab(static_cast<uint8_t>(c & 3)) + ")";
    }
    if (a >= TA_TAKE && a < TEAM_ACTS) {
        uint8_t c = static_cast<uint8_t>(a - TA_TAKE);
        return std::string("TAKE(") + hname_tp(static_cast<uint8_t>(c >> 2)) + ",->" + zlab(static_cast<uint8_t>(c & 3)) + ")";
    }
    return "END_TURN";
}

static std::string tp_event_tags(
    const GremState& s, uint8_t /*target_sl*/,
    uint16_t prev_guards, uint8_t prev_ready_sz,
    uint8_t prev_clk_flips, uint8_t prev_shields, bool played_aviel) {
    std::string tags;
    if (s.abba_guards > prev_guards) tags += " ABBA_GUARD(s" + std::to_string(s.helper_pos[HELPER_ABBA]) + ")";
    if (s.ready_tools.sz > prev_ready_sz) {
        tags += std::string(" TOOL_FLIP(+") + tlab(s.ready_tools.d[s.ready_tools.sz - 1]) + ")";
    }
    if (!played_aviel && s.clock_shields.sz < prev_shields) tags += " AVIEL_BLOCKED_CLOCK";
    if (s.clock_flipped > prev_clk_flips) tags += " CLOCK_FLIP(rem=" + std::to_string(s.clock_rem()) + ")";
    return tags;
}

static void print_tp_recap(const char* prefix, const std::vector<std::string>& log) {
    if (log.empty()) return;
    std::cout << prefix;
    for (size_t i = 0; i < log.size(); ++i) {
        std::cout << (i == 0 ? " " : " ; ") << log[i];
    }
    std::cout << "\n";
}

static void render_tp_team(
    const TeamObs& o, const Vec<uint8_t, 64>& acts,
    const std::vector<std::string>& opp_log, const std::vector<std::string>& self_log) {
    print_tp_recap("Recap:", opp_log);
    if (!self_log.empty()) std::cout << "Last: " << self_log.back() << "\n";
    std::cout << "TEAM R" << int(o.round_num) << " S" << int(o.step_in_round)
              << " Act=" << hname_tp(o.active_helper) << "@s" << int(o.helper_pos[o.active_helper])
              << " AP=" << int(o.actions_rem) << "/2";
    if (o.active_helper == HELPER_MOMMY) {
        std::cout << " MommyFree:" << (o.mommy_free_used ? "USED" : "READY");
    }
    std::cout << " Grem=" << grem_hname_tp(o.gremlin_helper)
              << " Blk=" << int(count_blocked_rooms(o.rooms_mask)) << "/" << int(o.cfg.balagan_limit)
              << " Clk=" << int(o.clock_rem) << "/" << int(o.cfg.clock_len)
              << " Done=" << int(o.done_sz) << "/" << int(o.total_chores) << "\n";
    std::cout << "Rooms:";
    for (uint8_t sl = 0; sl < 9; ++sl) {
        std::cout << " s" << int(sl) << ":" << zch(o.room_zones[sl]) << rsch(get_room_state(o.rooms_mask, sl));
    }
    std::cout << " | Pos:";
    for (uint8_t h = 0; h < 4; ++h) {
        std::cout << " " << hname_tp(h) << (h == o.gremlin_helper ? "(G)" : "") << "@s" << int(o.helper_pos[h]);
    }
    std::cout << "\nChores:";
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) {
        uint8_t cid = o.chore_row.d[i];
        std::cout << " " << (CHORE_IS_ERRAND[cid] ? "ERR(" : "TEAM(") << zlab(CHORE_START_ZONE[cid]);
        if (CHORE_IS_ERRAND[cid]) std::cout << "->" << zlab(static_cast<uint8_t>(CHORE_END_ZONE[cid]));
        std::cout << ")";
    }
    int ic = 0, sn = 0, av = 0;
    for (uint8_t i = 0; i < o.ready_tools.sz; ++i) {
        uint8_t k = TOOL_KIND_BY_IDX[o.ready_tools.d[i]];
        if (k == 0) ++ic; else if (k == 1) ++sn; else ++av;
    }
    std::cout << "\nTools: IC=" << ic << " SN=" << sn << " AV=" << av
              << " | Shd=" << int(o.clock_shields_sz)
              << " | Pile:M=" << int(o.chore_deck_sz)
              << " T=" << int(o.tool_deck_sz)
              << " G=" << int(o.gremlin_deck_sz)
              << " Disc=" << int(o.gremlin_discard.sz)
              << " TF=" << (o.boxed_slows_sz > 0 ? "OUT" : "IN") << "\n";
    bool anyc = false;
    for (uint8_t h = 0; h < 4; ++h) if (h != o.gremlin_helper && !o.carried[h].empty()) {
        if (!anyc) { std::cout << "Carry:"; anyc = true; }
        std::cout << " " << hname_tp(h) << "=[";
        for (uint8_t i = 0; i < o.carried[h].sz; ++i) {
            std::cout << (i ? "," : "") << "->" << zlab(static_cast<uint8_t>(CHORE_END_ZONE[o.carried[h].d[i]]));
        }
        std::cout << "]";
    }
    if (anyc) std::cout << "\n";
    if (o.phase == GPhase::TEAM_IC2) {
        std::cout << "Ice Coffee: picked s" << int(o.ic_pick1) << " (" << zlab(o.room_zones[o.ic_pick1])
                  << "). Pick 2nd room or IC_DONE:\n";
    } else if (o.actions_rem == 0) {
        std::cout << "Moves (AP:0 free actions / end turn):\n";
    } else {
        std::cout << "Moves:\n";
    }
    for (uint8_t i = 0; i < acts.sz; ++i) {
        std::string lbl = tact_tp_label(o.room_zones, acts.d[i]);
#ifdef GAZ2_ALL4_MODE
        if (acts.d[i] == TA_TIDY && get_room_state(o.rooms_mask, o.helper_pos[o.active_helper]) == ROOM_BLOCKED) {
            lbl = "UNBLOCK";
        }
#endif
        std::cout << int(i) << ": " << lbl << "\n";
    }
}

static void render_tp_grem(
    const GremObs& o, uint8_t chore_deck_sz, uint8_t tool_deck_sz,
    const Vec<uint8_t, 27>& acts, const std::vector<std::string>& opp_log,
    const std::vector<std::string>& self_log) {
    print_tp_recap("Recap:", opp_log);
    if (!self_log.empty()) std::cout << "Last: " << self_log.back() << "\n";
    int pn = grem_play_num_for_step(o.cfg, o.step_in_round, o.round_num);
    std::cout << "GREM(" << grem_hname_tp(o.gremlin_helper) << ") R" << int(o.round_num)
              << " P" << pn << "/" << int(o.cfg.grem_plays)
              << " Blk=" << int(count_blocked_rooms(o.rooms_mask)) << "/" << int(o.cfg.balagan_limit)
              << " Clk=" << int(o.clock_rem) << "/" << int(o.cfg.clock_len)
              << " Done=" << int(o.done_sz) << "/" << int(o.total_chores) << "\n";
    std::cout << "Rooms:";
    for (uint8_t sl = 0; sl < 9; ++sl) {
        std::cout << " s" << int(sl) << ":" << zch(o.room_zones[sl]) << rsch(get_room_state(o.rooms_mask, sl));
    }
    std::cout << " | Pos:";
    for (uint8_t h = 0; h < 4; ++h) {
        std::cout << " " << hname_tp(h) << (h == o.gremlin_helper ? "(G)" : "") << "@s" << int(o.helper_pos[h]);
    }
    std::cout << "\nChores:";
    for (uint8_t i = 0; i < o.chore_row.sz; ++i) {
        uint8_t cid = o.chore_row.d[i];
        std::cout << " " << (CHORE_IS_ERRAND[cid] ? "ERR(" : "TEAM(") << zlab(CHORE_START_ZONE[cid]);
        if (CHORE_IS_ERRAND[cid]) std::cout << "->" << zlab(static_cast<uint8_t>(CHORE_END_ZONE[cid]));
        std::cout << ")";
    }
    std::cout << "\nTools: IC=" << int(o.ready_tool_counts[0]) << " SN=" << int(o.ready_tool_counts[1])
              << " AV=" << int(o.ready_tool_counts[2])
              << " | Shd=" << int(o.clock_shields_sz)
              << " | Pile:M=" << int(chore_deck_sz)
              << " T=" << int(tool_deck_sz)
              << " G=" << int(o.gremlin_deck_sz)
              << " Disc=" << int(o.gremlin_discard.sz)
              << " TF=" << (o.boxed_slows_sz > 0 ? "OUT" : "IN") << "\n";
    bool anyc = false;
    for (uint8_t h = 0; h < 4; ++h) if (h != o.gremlin_helper && !o.carried[h].empty()) {
        if (!anyc) { std::cout << "Carry:"; anyc = true; }
        std::cout << " " << hname_tp(h) << "=[";
        for (uint8_t i = 0; i < o.carried[h].sz; ++i) {
            std::cout << (i ? "," : "") << "->" << zlab(static_cast<uint8_t>(CHORE_END_ZONE[o.carried[h].d[i]]));
        }
        std::cout << "]";
    }
    if (anyc) std::cout << "\n";
    std::cout << "Your Hand (" << int(o.gremlin_hand.sz) << "):\n";
    for (uint8_t ci = 0; ci < o.gremlin_hand.sz; ++ci) {
        std::cout << "  card " << int(ci) << ": " << slab_short_tp(o.gremlin_hand.d[ci]) << "\n";
    }
    std::cout << "Moves:\n";
#ifdef GAZ2_ALL4_MODE
    if (o.dt_z2 >= 0) {
        std::cout << "[DOUBLE TROUBLE 2ND PICK: " << zlab(static_cast<uint8_t>(o.dt_z2)) << "]\n";
    }
#endif
    for (uint8_t i = 0; i < acts.sz; ++i) {
        uint8_t ga = acts.d[i];
        uint8_t ci = ga / 9, sl = ga % 9;
        uint8_t rst = get_room_state(o.rooms_mask, sl);
        std::cout << int(i) << ": PLAY card " << int(ci) << " " << slab_short_tp(o.gremlin_hand.d[ci])
                  << " -> s" << int(sl) << " (" << zlab(o.room_zones[sl])
                  << " " << rslab(rst) << ")";
#ifdef GAZ2_ALL4_MODE
        if (rst == ROOM_CLUTTERED && o.gremlin_helper != HELPER_ABBA && o.helper_pos[HELPER_ABBA] == sl) {
            std::cout << " [GUARDED]";
        }
#endif
        std::cout << "\n";
    }
}

static void tp_auto_advance_ai(PlaySession& ps, const GremAZModel* model, GremISMCTS& mcts) {
    FastRng rng(0x9E3779B97F4A7C15ULL ^ (uint64_t(ps.s.seed) * 1315423911ULL) ^ (uint64_t(ps.rng_step) * 2654435761ULL));
    while (ps.s.phase != GPhase::TEAM_WIN && ps.s.phase != GPhase::GREMLIN_WIN) {
        bool human_turn = (ps.side == 0) ? (ps.s.phase != GPhase::GREMLIN_TURN) : (ps.s.phase == GPhase::GREMLIN_TURN);
        if (human_turn) break;
        ++ps.rng_step;
        uint16_t pg = ps.s.abba_guards;
        uint8_t pr = ps.s.ready_tools.sz, pc = ps.s.clock_flipped, psh = ps.s.clock_shields.sz;
        if (ps.s.phase == GPhase::GREMLIN_TURN) {
            uint8_t ga = 0;
            if (model) {
                SearchCfg sc{}; sc.simulations = ps.grem_sims; sc.temperature = 0.0f;
                ga = mcts.search_grem(to_grem_obs(ps.s), model, sc, rng).action;
            } else {
                ga = grem_heuristic(ps.s);
            }
            uint8_t ci = ga / 9, sl = ga % 9;
            std::string card = (ci < ps.s.gremlin_hand.sz) ? slab_short_tp(ps.s.gremlin_hand.d[ci]) : "?";
            apply_grem_action(ps.s, ga);
            std::string entry = "GREM " + card + "->s" + std::to_string(sl)
                + "(" + zlab(ps.s.room_zones[sl]) + " " + rslab(get_room_state(ps.s.rooms_mask, sl)) + ")"
                + tp_event_tags(ps.s, sl, pg, pr, pc, psh, false);
            ps.last_grem_log.push_back(entry);
        } else {
            uint8_t act = 0;
            uint8_t ah = ps.s.active_helper;
            if (model) {
                SearchCfg sc{}; sc.simulations = ps.team_sims; sc.temperature = 0.0f;
                act = mcts.search_team(to_team_obs(ps.s), ps.canon, model, sc, rng).action;
            } else {
                act = team_heuristic(ps.s, ps.canon);
            }
            std::string lbl = tact_tp_label(ps.s.room_zones, act);
#ifdef GAZ2_ALL4_MODE
            if (act == TA_TIDY && get_room_state(ps.s.rooms_mask, ps.s.helper_pos[ah]) == ROOM_BLOCKED) {
                lbl = "UNBLOCK";
            }
#endif
            apply_team_action(ps.s, ps.canon, act);
            std::string extra;
#ifdef GAZ2_ALL4_MODE
            if (act == TA_TEAM && ps.s.cfg.tool_on_team_chore && pr >= 3) extra = " [TOOLBOX FULL - no flip]";
#endif
            std::string entry = std::string(hname_tp(ah)) + ":" + lbl
                + tp_event_tags(ps.s, ps.s.helper_pos[ah], pg, pr, pc, psh, act == TA_AVIEL) + extra;
            ps.last_team_log.push_back(entry);
        }
    }
}

static void tp_render_state(const PlaySession& ps) {
    if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) {
        std::cout << "GAME_OVER: " << (ps.s.phase == GPhase::TEAM_WIN ? "TEAM_WIN" : "GREMLIN_WIN")
                  << " | Loss=" << gloss_name(ps.s.loss)
                  << " | R=" << int(ps.s.round_num)
                  << " | Done=" << int(ps.s.done_chores.sz) << "/" << int(ps.s.total_chores)
                  << " | Blk=" << int(count_blocked_rooms(ps.s.rooms_mask)) << "/" << int(ps.s.cfg.balagan_limit) << "\n";
        std::cout << "Rooms:";
        for (uint8_t sl = 0; sl < 9; ++sl) {
            std::cout << " s" << int(sl) << ":" << zch(ps.s.room_zones[sl]) << rsch(get_room_state(ps.s.rooms_mask, sl));
        }
        std::cout << " | Pos:";
        for (uint8_t h = 0; h < 4; ++h) {
            std::cout << " " << hname_tp(h) << (h == ps.s.gremlin_helper ? "(G)" : "") << "@s" << int(ps.s.helper_pos[h]);
        }
        std::cout << "\n";
#ifdef GAZ2_ALL4_MODE
        const auto& self_log = (ps.side == 0) ? ps.last_team_log : ps.last_grem_log;
        if (!self_log.empty()) std::cout << "Last: " << self_log.back() << "\n";
#endif
        print_tp_recap("FinalRecap:", ps.side == 0 ? ps.last_grem_log : ps.last_team_log);
        return;
    }
    if (ps.side == 0) {
        TeamObs to = to_team_obs(ps.s);
        FastRng dummy(999ULL);
        GremState det = det_from_team(to, dummy);
        Vec<uint8_t, 64> acts;
        get_team_text_play_actions(det, acts);
        render_tp_team(to, acts, ps.last_grem_log, ps.last_team_log);
    } else {
        GremObs go = to_grem_obs(ps.s);
        Vec<uint8_t, 27> acts;
        get_grem_actions(ps.s, acts);
        render_tp_grem(go, ps.s.chore_deck.sz, ps.s.tool_deck.sz, acts, ps.last_team_log, ps.last_grem_log);
    }
}

static int run_text_play(int argc, char** argv) {
    std::string cfg_json, model_path, sess_path, side_s = "team";
    uint32_t seed = 1001;
    int ai_sims = 40, move_id = -1;
    bool has_move = false;
#ifdef GAZ2_ALL4_MODE
    bool has_missions = false;
    uint8_t missions_cli = 14;
#endif
    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        if (is_cfg_flag(a)) {
            if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a);
            ++i;
            continue;
        }
        if (a == "--config-json") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); cfg_json = argv[++i]; }
        else if (a == "--seed") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); seed = static_cast<uint32_t>(std::stoul(argv[++i])); }
        else if (a == "--side") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); side_s = argv[++i]; }
        else if (a == "--model") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); model_path = argv[++i]; }
        else if (a == "--ai-sims") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); ai_sims = parse_int_strict_grem(argv[++i], a); }
        else if (a == "--session") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); sess_path = argv[++i]; }
        else if (a == "--move") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); move_id = parse_int_strict_grem(argv[++i], a); has_move = true; }
#ifdef GAZ2_ALL4_MODE
        else if (a == "--missions") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); missions_cli = parse_u8_flag(argv[++i], a); has_missions = true; }
#endif
        else throw std::runtime_error("Unknown flag for --text-play: " + a);
    }

    PlaySession ps{};
    if (has_move) {
        if (sess_path.empty()) { std::cerr << "ERROR: --session required with --move\n"; return 1; }
        if (!load_sess(sess_path, ps)) { std::cerr << "ERROR: Cannot load session: " << sess_path << "\n"; return 1; }
        if (!model_path.empty()) ps.model_path = model_path;
        ps.team_sims = ai_sims > 0 ? ai_sims : ps.team_sims;
        ps.grem_sims = ai_sims > 0 ? ai_sims : ps.grem_sims;
    } else {
        if (side_s != "team" && side_s != "gremlin") {
            std::cerr << "ERROR: --side must be team or gremlin\n"; return 1;
        }
        GremFullConfig fc{};
        if (!cfg_json.empty()) fc = load_grem_config_json_file(cfg_json);
        parse_cfg_flags(argc, argv, fc.cfg);
#ifdef GAZ2_ALL4_MODE
        if (has_missions) fc.total_chores = missions_cli;
#endif
        validate_grem_config(fc);
        ps.side = (side_s == "team") ? 0 : 1;
        ps.team_sims = ai_sims;
        ps.grem_sims = ai_sims;
        ps.model_path = model_path;
        ps.s = create_initial(fc.total_chores, seed, -1, fc.cfg);
    }

    GremAZModel model;
    const GremAZModel* mp = nullptr;
    if (!ps.model_path.empty()) {
        if (!model.load(ps.model_path)) { std::cerr << "ERROR: Failed load model: " << ps.model_path << "\n"; return 1; }
        mp = &model;
    }
    GremISMCTS mcts;

    auto apply_human_move = [&](int mid) -> bool {
        if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) return false;
        uint16_t pg = ps.s.abba_guards;
        uint8_t pr = ps.s.ready_tools.sz, pc = ps.s.clock_flipped, psh = ps.s.clock_shields.sz;
        if (ps.side == 0) {
            if (ps.s.phase == GPhase::GREMLIN_TURN) return false;
            Vec<uint8_t, 64> acts; get_team_text_play_actions(ps.s, acts);
            if (mid < 0 || mid >= int(acts.sz)) return false;
            uint8_t ah = ps.s.active_helper, act = acts.d[mid];
            std::string lbl = tact_tp_label(ps.s.room_zones, act);
#ifdef GAZ2_ALL4_MODE
            if (act == TA_TIDY && get_room_state(ps.s.rooms_mask, ps.s.helper_pos[ah]) == ROOM_BLOCKED) {
                lbl = "UNBLOCK";
            }
#endif
            if (!apply_team_text_play_action(ps.s, ps.canon, act)) return false;
            std::string extra;
#ifdef GAZ2_ALL4_MODE
            if (act == TA_TEAM && ps.s.cfg.tool_on_team_chore && pr >= 3) extra = " [TOOLBOX FULL - no flip]";
#endif
            ps.last_team_log.push_back(std::string("YOU ") + hname_tp(ah) + ":" + lbl
                + tp_event_tags(ps.s, ps.s.helper_pos[ah], pg, pr, pc, psh, act == TA_AVIEL) + extra);
            if (ps.s.phase == GPhase::GREMLIN_TURN) ps.last_grem_log.clear();
        } else {
            if (ps.s.phase != GPhase::GREMLIN_TURN) return false;
            Vec<uint8_t, 27> acts; get_grem_actions(ps.s, acts);
            if (mid < 0 || mid >= int(acts.sz)) return false;
            uint8_t ga = acts.d[mid];
            uint8_t ci = ga / 9, sl = ga % 9;
            std::string card = (ci < ps.s.gremlin_hand.sz) ? slab_short_tp(ps.s.gremlin_hand.d[ci]) : "?";
            if (!apply_grem_action(ps.s, ga)) return false;
            ps.last_grem_log.push_back("YOU " + card + "->s" + std::to_string(sl)
                + "(" + zlab(ps.s.room_zones[sl]) + " " + rslab(get_room_state(ps.s.rooms_mask, sl)) + ")"
                + tp_event_tags(ps.s, sl, pg, pr, pc, psh, false));
            if (ps.s.phase != GPhase::GREMLIN_TURN) ps.last_team_log.clear();
        }
        return true;
    };

    if (has_move) {
        if (!apply_human_move(move_id)) {
            std::cerr << "ERROR: Invalid move index: " << move_id << "\n";
            return 1;
        }
        tp_auto_advance_ai(ps, mp, mcts);
        if (!save_sess(sess_path, ps)) { std::cerr << "ERROR: Failed save session\n"; return 1; }
        tp_render_state(ps);
        return 0;
    }

    tp_auto_advance_ai(ps, mp, mcts);
    if (!sess_path.empty()) {
        if (!save_sess(sess_path, ps)) { std::cerr << "ERROR: Failed save session\n"; return 1; }
        tp_render_state(ps);
        return 0;
    }

    tp_render_state(ps);
    std::string line;
    while (ps.s.phase != GPhase::TEAM_WIN && ps.s.phase != GPhase::GREMLIN_WIN && std::getline(std::cin, line)) {
        size_t b = line.find_first_not_of(" \t\r\n");
        if (b == std::string::npos) continue;
        line = line.substr(b, line.find_last_not_of(" \t\r\n") - b + 1);
        if (line == "quit" || line == "exit" || line == "q") break;
        int mid = -1;
        try {
            size_t pos = 0;
            mid = std::stoi(line, &pos);
            if (pos != line.size()) throw std::runtime_error("trailing");
        } catch (...) {
            std::cerr << "ERROR: Invalid move index: " << line << "\n";
            continue;
        }
        if (!apply_human_move(mid)) {
            std::cerr << "ERROR: Illegal move index: " << mid << "\n";
            continue;
        }
        tp_auto_advance_ai(ps, mp, mcts);
        tp_render_state(ps);
    }
    return 0;
}

static void run_gremlin_phase1b_tests() {
    auto req = [](bool cond, const std::string& msg) {
        if (!cond) throw std::runtime_error("GAZ2 Phase 1B test failed: " + msg);
    };

    // 1. Step-0 identity (< 1e-6) across 50 states (25 Team + 25 Gremlin across all 4 gh exclusions)
    {
        GremAZModel m1, m2;
        std::string mpath = "sim/runs/wave10/gaz2_gen22_gremlin.bin";
        if (!m1.load(mpath)) {
            mpath = "../sim/runs/wave10/gaz2_gen22_gremlin.bin";
            req(m1.load(mpath), "Failed to load Wave 10 GAZ2 checkpoint");
        }
        req(m2.load(mpath), "Failed to load second GAZ2 copy");

        AdamW ot, og;
        ot.init(Gaz2TeamNet::PARAM_COUNT);
        og.init(Gaz2GremNet::PARAM_COUNT);
        std::vector<float> gt(Gaz2TeamNet::PARAM_COUNT, 0.5f), gg(Gaz2GremNet::PARAM_COUNT, 0.5f);
        std::vector<float> bt = m2.team.params, bg = m2.grem.params;
        ot.update(m2.team.params, gt, 0.0f, 1e-4f, 2.0f, GazTrunkLayout::OFF_W_TRUNK, 0.25f, &bt, 0.0f);
        og.update(m2.grem.params, gg, 0.0f, 1e-4f, 2.0f, GazTrunkLayout::OFF_W_TRUNK, 0.25f, &bg, 0.0f);

        GremConfig cfg{};
        int t_checked = 0, g_checked = 0;
        float max_diff = 0.0f;
        for (int game = 0; game < 30 && (t_checked < 25 || g_checked < 25); ++game) {
            GremState s = create_initial(10, static_cast<uint32_t>(8100 + game), static_cast<int8_t>(game % 4), cfg);
            TeamCanon tc;
            int t_cap = 0, g_cap = 0;
            for (int st = 0; st < 100 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
                if (s.phase == GPhase::GREMLIN_TURN) {
                    if (g_checked < 25 && g_cap < 2) {
                        GremObs go = to_grem_obs(s);
                        ObsFeat gf;
                        fill_grem_feat(go, gf);
                        Vec<uint8_t, 27> ga;
                        get_grem_actions(s, ga);
                        if (!ga.empty()) {
                            float v1 = 0.0f, v2 = 0.0f, p1[27]{}, p2[27]{};
                            m1.grem.eval_logits(gf, go.gremlin_hand, ga, v1, p1);
                            m2.grem.eval_logits(gf, go.gremlin_hand, ga, v2, p2);
                            max_diff = std::max(max_diff, std::fabs(v1 - v2));
                            for (uint8_t k = 0; k < ga.sz; ++k) max_diff = std::max(max_diff, std::fabs(p1[k] - p2[k]));
                            ++g_checked;
                            ++g_cap;
                        }
                    }
                    apply_grem_action(s, grem_heuristic(s));
                } else {
                    if (t_checked < 25 && t_cap < 2 && (st % 2 == 0)) {
                        TeamObs to = to_team_obs(s);
                        ObsFeat tf;
                        fill_team_feat(to, tf);
                        float v1 = 0.0f, v2 = 0.0f, p1[TEAM_ACTS]{}, p2[TEAM_ACTS]{};
                        m1.team.eval_logits(tf, v1, p1);
                        m2.team.eval_logits(tf, v2, p2);
                        max_diff = std::max(max_diff, std::fabs(v1 - v2));
                        for (int a = 0; a < TEAM_ACTS; ++a) max_diff = std::max(max_diff, std::fabs(p1[a] - p2[a]));
                        ++t_checked;
                        ++t_cap;
                    }
                    apply_team_action(s, tc, team_heuristic(s, tc));
                }
            }
        }
        req(t_checked == 25 && g_checked == 25, "Expected 25 Team + 25 Gremlin states");
        req(max_diff < 1e-6f, "Step-0 identity exceeded 1e-6: " + std::to_string(max_diff));
        std::cout << "[PASS] gaz_phase1b_step0_identity_50 (team=" << t_checked
                  << ", grem=" << g_checked << ", max_diff=" << max_diff << ")\n";
    }

    // 2. Differential trunk LR [OFF_W_SLOT, OFF_W_TRUNK) = 0.25x vs heads = 1.0x on both Team and Grem nets
    {
        auto check_diff_lr = [&](size_t n_params, const char* label) {
            std::vector<float> p(n_params, 0.1f);
            std::vector<float> p0 = p;
            std::vector<float> grads(n_params, 1.0f);
            AdamW opt;
            opt.init(n_params);
            const float lr = 1.0e-3f;
            opt.update(p, grads, lr, 0.0f, 2.0f, GazTrunkLayout::OFF_W_TRUNK, 0.25f, nullptr, 0.0f);
            const float hd = p0[GazTrunkLayout::OFF_W_TRUNK] - p[GazTrunkLayout::OFF_W_TRUNK];
            const float bd = p0[GazTrunkLayout::OFF_W_TRUNK - 1] - p[GazTrunkLayout::OFF_W_TRUNK - 1];
            req(hd > 0.9e-3f && hd < 1.1e-3f, std::string(label) + " unexpected head step");
            req(std::fabs(bd / hd - 0.25f) < 1e-4f, std::string(label) + " boundary OFF_W_TRUNK-1 ratio mismatch");
            float max_err = 0.0f;
            for (size_t i = 0; i < n_params; ++i) {
                float d = p0[i] - p[i];
                float exp_r = (i < GazTrunkLayout::OFF_W_TRUNK) ? 0.25f : 1.0f;
                max_err = std::max(max_err, std::fabs(d / hd - exp_r));
            }
            req(max_err < 1e-4f, std::string(label) + " differential LR error=" + std::to_string(max_err));
        };
        check_diff_lr(Gaz2TeamNet::PARAM_COUNT, "Gaz2TeamNet");
        check_diff_lr(Gaz2GremNet::PARAM_COUNT, "Gaz2GremNet");
        std::cout << "[PASS] gaz_phase1b_diff_trunk_lr (trunk_end=" << GazTrunkLayout::OFF_W_TRUNK << ")\n";
    }

    // 3. Zero-grad L2-SP anchor preserving RMSNorm gammas at 1.0 and pulling perturbed params toward theta_base
    {
        GremAZModel m;
        m.init(999ULL);
        const std::vector<float> base_t = m.team.params;
        std::vector<float> p_wd = base_t;
        std::vector<float> p_l2sp = base_t;

        const size_t idx_p = GazTrunkLayout::OFF_W_TRUNK + 5;
        const size_t idx_n = GazTrunkLayout::OFF_W_VAL + 2;
        p_l2sp[idx_p] = base_t[idx_p] + 0.30f;
        p_l2sp[idx_n] = base_t[idx_n] - 0.50f;

        std::vector<float> zg(Gaz2TeamNet::PARAM_COUNT, 0.0f);
        AdamW owd, ol2;
        owd.init(Gaz2TeamNet::PARAM_COUNT);
        ol2.init(Gaz2TeamNet::PARAM_COUNT);
        const float lr = 0.1f, lam = 0.05f;
        owd.update(p_wd, zg, lr, lam, 2.0f);
        ol2.update(p_l2sp, zg, lr, 0.0f, 2.0f, 0u, 1.0f, &base_t, lam);

        const size_t first_gs = GazTrunkLayout::OFF_BLOCKS + GazTrunkLayout::BLK_OFF_GS;
        req(p_wd[first_gs] < 0.996f, "Expected standard WD to decay GAZ2 RMSNorm gamma toward 0");
        float max_g_drift = 0.0f;
        for (int b = 0; b < GAZ2_BLOCKS; ++b) {
            size_t bo = GazTrunkLayout::OFF_BLOCKS + static_cast<size_t>(b) * GazTrunkLayout::BLOCK_SZ;
            for (int d = 0; d < GAZ2_D; ++d) {
                max_g_drift = std::max(max_g_drift, std::fabs(p_l2sp[bo + GazTrunkLayout::BLK_OFF_GS + d] - 1.0f));
                max_g_drift = std::max(max_g_drift, std::fabs(p_l2sp[bo + GazTrunkLayout::BLK_OFF_GG + d] - 1.0f));
            }
        }
        req(max_g_drift < 1e-6f, "L2-SP drifted GAZ2 RMSNorm gammas away from 1.0");
        req(std::fabs(p_l2sp[idx_p] - (base_t[idx_p] + 0.30f * (1.0f - lr * lam))) < 1e-6f, "L2-SP +delta mismatch");
        req(std::fabs(p_l2sp[idx_n] - (base_t[idx_n] - 0.50f * (1.0f - lr * lam))) < 1e-6f, "L2-SP -delta mismatch");
        std::cout << "[PASS] gaz_phase1b_l2sp_anchor (max_gamma_drift=" << max_g_drift << ")\n";
    }

    // 4. Fine-tune cosine LR (2.5e-4 -> 5e-5, safe for gens==1) and Gen-1 hist_pool guard
    {
        float lr1 = gaz_gen_lr(1, 1, true, true, 1.0f);
        req(std::isfinite(lr1) && std::fabs(lr1 - 2.5e-4f) < 1e-7f, "Single-gen GAZ2 fine-tune LR mismatch");
        float g1 = gaz_gen_lr(1, 4, true, true, 1.0f);
        float g2 = gaz_gen_lr(2, 4, true, true, 1.0f);
        float g3 = gaz_gen_lr(3, 4, true, true, 1.0f);
        float g4 = gaz_gen_lr(4, 4, true, true, 1.0f);
        req(std::fabs(g1 - 2.5e-4f) < 1e-7f && std::fabs(g4 - 5.0e-5f) < 1e-7f, "GAZ2 cosine endpoints mismatch");
        req(g1 > g2 && g2 > g3 && g3 > g4, "GAZ2 fine-tune cosine LR not strictly decreasing");
        req(gaz_gen_lr(1, 4, true, true, 0.0f) == 0.0f, "GAZ2 lr_scale=0 must yield 0.0");

        req(gaz_should_use_hist_pool(1, true, 1), "hist_pool must be active on Gen 1 during fine-tuning");
        req(!gaz_should_use_hist_pool(1, false, 1), "scratch Gen 1 should keep hist_pool inactive");
        req(!gaz_should_use_hist_pool(1, true, 0), "empty hist_pool must not activate");
        req(gaz_should_use_hist_pool(2, false, 1), "scratch Gen 2 with non-empty pool should activate");
        std::cout << "[PASS] gaz_phase1b_finetune_lr_and_pool_guard\n";
    }
}

static void run_gremlin_phase5_tests() {
    auto req = [](bool cond, const std::string& msg) {
        if (!cond) throw std::runtime_error("GAZ2 Phase 5 test failed: " + msg);
    };

    GremAZModel base;
    std::string mpath = "sim/runs/wave10/gaz2_gen22_gremlin.bin";
    if (!base.load(mpath)) {
        mpath = "../sim/runs/wave10/gaz2_gen22_gremlin.bin";
        req(base.load(mpath), "Failed to load Wave 10 GAZ2 checkpoint");
    }

    constexpr int WS = 36, WG = 112, WA = 63;
    const auto tl = GremAZModel::make_trunk_layout(WS, WG);
    std::vector<float> wt, wg;
    req(GremAZModel::load_partial_team_params(base.team.params, 32, 96, 55, wt, WS, WG, WA),
        "load_partial_team_params failed");
    req(GremAZModel::load_partial_grem_params(base.grem.params, 32, 96, wg, WS, WG),
        "load_partial_grem_params failed");
    req(wt.size() == GremAZModel::team_param_count_for_dims(WS, WG, WA), "Wide team size mismatch");
    req(wg.size() == GremAZModel::grem_param_count_for_dims(WS, WG), "Wide grem size mismatch");

    constexpr size_t t_slot_head =
        Gaz2TeamNet::W_PS1_SZ + Gaz2TeamNet::B_PS1_SZ +
        Gaz2TeamNet::W_PS2_SZ + Gaz2TeamNet::B_PS2_SZ;
    const size_t t_off_pg = tl.off_pol_head + t_slot_head;
    const size_t t_off_bg = t_off_pg + size_t(WA) * GAZ2_TRUNK_HID;

    for (int r = 0; r < GAZ2_D; ++r) {
        for (int c = 32; c < WS; ++c) {
            req(wt[size_t(r) * WS + c] == 0.0f, "Team W_SLOT spare col not zero");
            req(wg[size_t(r) * WS + c] == 0.0f, "Grem W_SLOT spare col not zero");
        }
        for (int c = 96; c < WG; ++c) {
            req(wt[tl.off_w_glob + size_t(r) * WG + c] == 0.0f, "Team W_GLOB spare col not zero");
            req(wg[tl.off_w_glob + size_t(r) * WG + c] == 0.0f, "Grem W_GLOB spare col not zero");
        }
    }
    for (int a = 55; a < WA; ++a) {
        req(wt[t_off_bg + a] == 0.0f, "Team B_PG spare bias not zero");
        for (int i = 0; i < GAZ2_TRUNK_HID; ++i) req(wt[t_off_pg + size_t(a) * GAZ2_TRUNK_HID + i] == 0.0f, "Team W_PG spare row not zero");
    }

    auto trunk_wide = [&](const std::vector<float>& p, const ObsFeat& f, float slot_sp[9][4], float glob_sp[16],
                          float out_HL[9][GAZ2_D], float out_th[GAZ2_TRUNK_HID]) {
        using L = GazTrunkLayout;
        constexpr int D = GAZ2_D;
        constexpr float inv9 = 1.0f / 9.0f;
        int zc[4]{};
        for (int sl = 0; sl < 9; ++sl) ++zc[f.room_zones[sl] & 3u];
        float H[2][9][D]{}, g[2][D]{};
        for (int sl = 0; sl < 9; ++sl) {
            for (int o = 0; o < D; ++o) {
                float s = p[tl.off_b_slot + o];
                const float* row = p.data() + size_t(o) * WS;
                for (int i = 0; i < 32; ++i) s += row[i] * f.slot[sl][i];
                for (int i = 0; i < 4; ++i) s += row[32 + i] * slot_sp[sl][i];
                H[0][sl][o] = s > 0.0f ? s : 0.0f;
            }
        }
        for (int o = 0; o < D; ++o) {
            float s = p[tl.off_b_glob + o];
            const float* row = p.data() + tl.off_w_glob + size_t(o) * WG;
            for (int i = 0; i < 96; ++i) s += row[i] * f.glob[i];
            for (int i = 0; i < 16; ++i) s += row[96 + i] * glob_sp[i];
            g[0][o] = s > 0.0f ? s : 0.0f;
        }
        static constexpr uint8_t ON[9][4] = {{1,3,0,0},{0,2,4,0},{1,5,0,0},{0,4,6,0},{1,3,5,7},{2,4,8,0},{3,7,0,0},{4,6,8,0},{5,7,0,0}};
        static constexpr uint8_t OC[9] = {2,3,2,3,4,3,2,3,2};
        const size_t off_blks = tl.off_b_glob + L::B_GLOB_SZ;
        for (int b = 0; b < GAZ2_BLOCKS; ++b) {
            const float(*Hin)[D] = H[b & 1];
            const float* gin = g[b & 1];
            float(*Hout)[D] = H[(b + 1) & 1];
            float* gout = g[(b + 1) & 1];
            const float* bp = p.data() + off_blks + size_t(b) * L::BLOCK_SZ;
            const float* w1 = bp + L::BLK_OFF_W1;
            const float* wgm = bp + L::BLK_OFF_WG;
            const float* b1 = bp + L::BLK_OFF_B1;
            const float* w2 = bp + L::BLK_OFF_W2;
            const float* b2 = bp + L::BLK_OFF_B2;
            const float* gs = bp + L::BLK_OFF_GS;
            const float* wgu = bp + L::BLK_OFF_WGU;
            const float* bgu = bp + L::BLK_OFF_BGU;
            const float* gg = bp + L::BLK_OFF_GG;
            float zsum[4][D]{};
            for (int sl = 0; sl < 9; ++sl) {
                uint8_t z = f.room_zones[sl] & 3u;
                for (int i = 0; i < D; ++i) zsum[z][i] += Hin[sl][i];
            }
            float gb[D]{};
            for (int o = 0; o < D; ++o) {
                float s = b1[o];
                for (int i = 0; i < D; ++i) s += wgm[size_t(o) * D + i] * gin[i];
                gb[o] = s;
            }
            for (int sl = 0; sl < 9; ++sl) {
                float x[3 * D];
                uint8_t z = f.room_zones[sl] & 3u;
                float iz = zc[z] > 0 ? (1.0f / float(zc[z])) : 0.0f;
                float io = 1.0f / float(OC[sl]);
                for (int i = 0; i < D; ++i) {
                    x[i] = Hin[sl][i];
                    float ns = 0.0f;
                    for (uint8_t k = 0; k < OC[sl]; ++k) ns += Hin[ON[sl][k]][i];
                    x[D + i] = ns * io;
                    x[2 * D + i] = zsum[z][i] * iz;
                }
                float z1[D];
                for (int o = 0; o < D; ++o) {
                    float s = gb[o];
                    for (int i = 0; i < 3 * D; ++i) s += w1[size_t(o) * (3 * D) + i] * x[i];
                    z1[o] = s > 0.0f ? s : 0.0f;
                }
                float res[D];
                for (int o = 0; o < D; ++o) {
                    float s = b2[o];
                    for (int i = 0; i < D; ++i) s += w2[size_t(o) * D + i] * z1[i];
                    res[o] = Hin[sl][o] + s;
                }
                detail::rms_fwd(res, gs, Hout[sl], D);
            }
            float gp[3 * D];
            for (int i = 0; i < D; ++i) {
                gp[i] = gin[i];
                float sm = 0.0f, mx = Hout[0][i];
                for (int sl = 0; sl < 9; ++sl) { sm += Hout[sl][i]; if (Hout[sl][i] > mx) mx = Hout[sl][i]; }
                gp[D + i] = sm * inv9;
                gp[2 * D + i] = mx;
            }
            float rg[D];
            for (int o = 0; o < D; ++o) {
                float s = bgu[o];
                for (int i = 0; i < 3 * D; ++i) s += wgu[size_t(o) * (3 * D) + i] * gp[i];
                rg[o] = gin[o] + (s > 0.0f ? s : 0.0f);
            }
            detail::rms_fwd(rg, gg, gout, D);
        }
        std::memcpy(out_HL, H[GAZ2_BLOCKS & 1], sizeof(float) * 9 * D);
        const float* gL = g[GAZ2_BLOCKS & 1];
        float tin[GAZ2_TRUNK_IN];
        for (int i = 0; i < D; ++i) {
            float sm = 0.0f, mx = out_HL[0][i];
            for (int sl = 0; sl < 9; ++sl) { sm += out_HL[sl][i]; if (out_HL[sl][i] > mx) mx = out_HL[sl][i]; }
            tin[i] = sm * inv9;
            tin[D + i] = mx;
            tin[2 * D + i] = gL[i];
            tin[3 * D + i] = out_HL[f.active_slot][i];
        }
        const size_t off_wt = off_blks + size_t(GAZ2_BLOCKS) * L::BLOCK_SZ;
        const size_t off_bt = off_wt + L::W_TRUNK_SZ;
        for (int o = 0; o < GAZ2_TRUNK_HID; ++o) {
            float s = p[off_bt + o];
            for (int i = 0; i < GAZ2_TRUNK_IN; ++i) s += p[off_wt + size_t(o) * GAZ2_TRUNK_IN + i] * tin[i];
            out_th[o] = s > 0.0f ? s : 0.0f;
        }
    };

    const size_t off_val_w = tl.off_b_glob + GazTrunkLayout::B_GLOB_SZ +
                             size_t(GAZ2_BLOCKS) * GazTrunkLayout::BLOCK_SZ +
                             GazTrunkLayout::W_TRUNK_SZ + GazTrunkLayout::B_TRUNK_SZ;
    const size_t off_val_b = off_val_w + GazTrunkLayout::W_VAL_SZ;

    auto eval_team_wide = [&](const ObsFeat& f, float slot_sp[9][4], float glob_sp[16],
                              float& out_v, float out_logits[73], float out_spare[8]) {
        float HL[9][GAZ2_D], th[GAZ2_TRUNK_HID];
        trunk_wide(wt, f, slot_sp, glob_sp, HL, th);
        float vz = wt[off_val_b];
        for (int i = 0; i < GAZ2_TRUNK_HID; ++i) vz += wt[off_val_w + i] * th[i];
        out_v = detail::sigm(vz);
        const float* ps1 = wt.data() + tl.off_pol_head;
        const float* bs1 = ps1 + Gaz2TeamNet::W_PS1_SZ;
        const float* ps2 = bs1 + Gaz2TeamNet::B_PS1_SZ;
        const float* bs2 = ps2 + Gaz2TeamNet::W_PS2_SZ;
        float hp[GAZ2_T_POL_SHID];
        for (int k = 0; k < GAZ2_T_POL_SHID; ++k) {
            float s = bs1[k];
            const float* w1h = ps1 + size_t(k) * GAZ2_T_SLOT_IN + GAZ2_D;
            for (int i = 0; i < GAZ2_TRUNK_HID; ++i) s += w1h[i] * th[i];
            hp[k] = s;
        }
        for (int sl = 0; sl < 9; ++sl) {
            float s0 = bs2[0], s1 = bs2[1];
            for (int k = 0; k < GAZ2_T_POL_SHID; ++k) {
                float pre = hp[k];
                const float* w1e = ps1 + size_t(k) * GAZ2_T_SLOT_IN;
                for (int i = 0; i < GAZ2_D; ++i) pre += w1e[i] * HL[sl][i];
                float a = pre > 0.0f ? pre : 0.0f;
                s0 += ps2[k] * a;
                s1 += ps2[GAZ2_T_POL_SHID + k] * a;
            }
            out_logits[sl] = s0;
            out_logits[9 + sl] = s1;
        }
        for (int a = 0; a < 55; ++a) {
            float s = wt[t_off_bg + a];
            const float* row = wt.data() + t_off_pg + size_t(a) * GAZ2_TRUNK_HID;
            for (int i = 0; i < GAZ2_TRUNK_HID; ++i) s += row[i] * th[i];
            out_logits[18 + a] = s;
        }
        for (int k = 0; k < 8; ++k) {
            int a = 55 + k;
            float s = wt[t_off_bg + a];
            const float* row = wt.data() + t_off_pg + size_t(a) * GAZ2_TRUNK_HID;
            for (int i = 0; i < GAZ2_TRUNK_HID; ++i) s += row[i] * th[i];
            out_spare[k] = s;
        }
    };

    auto eval_grem_wide = [&](const ObsFeat& f, const Vec<uint8_t, 3>& hand, const Vec<uint8_t, 27>& acts,
                              float slot_sp[9][4], float glob_sp[16], float& out_v, float out_logits[27]) {
        float HL[9][GAZ2_D], th[GAZ2_TRUNK_HID];
        trunk_wide(wg, f, slot_sp, glob_sp, HL, th);
        float vz = wg[off_val_b];
        for (int i = 0; i < GAZ2_TRUNK_HID; ++i) vz += wg[off_val_w + i] * th[i];
        out_v = detail::sigm(vz);
        float cf[3][GAZ2_CFEAT_DIM];
        for (uint8_t ci = 0; ci < hand.sz; ++ci) fill_card_feat16(hand.d[ci], cf[ci]);
        const float* p1 = wg.data() + tl.off_pol_head;
        const float* bp1 = p1 + Gaz2GremNet::W_P1_SZ;
        const float* p2 = bp1 + Gaz2GremNet::B_P1_SZ;
        float bp2 = p2[Gaz2GremNet::W_P2_SZ];
        float hp[GAZ2_G_POL_HID];
        for (int j = 0; j < GAZ2_G_POL_HID; ++j) {
            float s = bp1[j];
            const float* w1h = p1 + size_t(j) * GAZ2_G_POL_IN + GAZ2_D;
            for (int i = 0; i < GAZ2_TRUNK_HID; ++i) s += w1h[i] * th[i];
            hp[j] = s;
        }
        for (uint8_t k = 0; k < acts.sz; ++k) {
            uint8_t a = acts.d[k], ci = a / 9, sl = a % 9;
            float l = bp2;
            for (int j = 0; j < GAZ2_G_POL_HID; ++j) {
                const float* w1 = p1 + size_t(j) * GAZ2_G_POL_IN;
                float z = hp[j];
                for (int i = 0; i < GAZ2_D; ++i) z += w1[i] * HL[sl][i];
                for (int i = 0; i < GAZ2_CFEAT_DIM; ++i) z += w1[GAZ2_D + GAZ2_TRUNK_HID + i] * cf[ci][i];
                if (z > 0.0f) l += z * p2[j];
            }
            out_logits[k] = l;
        }
    };

    float slot_sp[9][4], glob_sp[16];
    for (int sl = 0; sl < 9; ++sl) for (int i = 0; i < 4; ++i) slot_sp[sl][i] = 0.67f * float(i + 1) - 0.11f * float(sl);
    for (int i = 0; i < 16; ++i) glob_sp[i] = -0.37f + 0.05f * float(i);
    GremConfig cfg{};
    int t_chk = 0, g_chk = 0;
    float max_diff = 0.0f;
    ObsFeat saved_tf{};
    for (int game = 0; game < 30 && (t_chk < 25 || g_chk < 25); ++game) {
        GremState s = create_initial(10, static_cast<uint32_t>(9200 + game), static_cast<int8_t>(game % 4), cfg);
        TeamCanon tc;
        int t_cap = 0, g_cap = 0;
        for (int st = 0; st < 100 && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++st) {
            if (s.phase == GPhase::GREMLIN_TURN) {
                if (g_chk < 25 && g_cap < 2) {
                    GremObs go = to_grem_obs(s); ObsFeat gf; fill_grem_feat(go, gf);
                    Vec<uint8_t, 27> ga; get_grem_actions(s, ga);
                    if (!ga.empty()) {
                        float vb = 0.0f, lb[27]{}, vw = 0.0f, lw[27]{};
                        base.grem.eval_logits(gf, go.gremlin_hand, ga, vb, lb);
                        eval_grem_wide(gf, go.gremlin_hand, ga, slot_sp, glob_sp, vw, lw);
                        max_diff = std::max(max_diff, std::fabs(vb - vw));
                        for (uint8_t k = 0; k < ga.sz; ++k) max_diff = std::max(max_diff, std::fabs(lb[k] - lw[k]));
                        ++g_chk; ++g_cap;
                    }
                }
                apply_grem_action(s, grem_heuristic(s));
            } else {
                if (t_chk < 25 && t_cap < 2 && (st % 2 == 0)) {
                    TeamObs to = to_team_obs(s); ObsFeat tf; fill_team_feat(to, tf);
                    float vb = 0.0f, lb[73]{}, vw = 0.0f, lw[73]{}, spw[8]{};
                    base.team.eval_logits(tf, vb, lb);
                    eval_team_wide(tf, slot_sp, glob_sp, vw, lw, spw);
                    max_diff = std::max(max_diff, std::fabs(vb - vw));
                    for (int a = 0; a < 73; ++a) max_diff = std::max(max_diff, std::fabs(lb[a] - lw[a]));
                    for (int k = 0; k < 8; ++k) req(spw[k] == 0.0f, "Team spare logit not exact 0.0");
                    if (t_chk == 0) saved_tf = tf;
                    ++t_chk; ++t_cap;
                }
                apply_team_action(s, tc, team_heuristic(s, tc));
            }
        }
    }
    req(t_chk == 25 && g_chk == 25, "Expected 25 Team + 25 Gremlin states");
    req(max_diff < 1e-6f, "GAZ2 wide Step-0 identity exceeded 1e-6: " + std::to_string(max_diff));
    std::cout << "[PASS] gaz_phase5_load_partial_step0_50 (max_diff=" << max_diff << ")\n";

    // 2. Step-1 non-zero gradients on spare Team weights
    {
        float eps = 1e-3f;
        float g_slot = 0.0f, g_glob = 0.0f;
        for (int o = 0; o < GAZ2_D; ++o) {
            float sv = wt[size_t(o) * WS + 32];
            float vp = 0.0f, lp[73]{}, spp[8]{}, vm = 0.0f, lm[73]{}, spm[8]{};
            wt[size_t(o) * WS + 32] = sv + eps;
            eval_team_wide(saved_tf, slot_sp, glob_sp, vp, lp, spp);
            wt[size_t(o) * WS + 32] = sv - eps;
            eval_team_wide(saved_tf, slot_sp, glob_sp, vm, lm, spm);
            wt[size_t(o) * WS + 32] = sv;
            g_slot = std::max(g_slot, std::fabs(vp - vm) / (2.0f * eps));

            float sg = wt[tl.off_w_glob + size_t(o) * WG + 96];
            wt[tl.off_w_glob + size_t(o) * WG + 96] = sg + eps;
            eval_team_wide(saved_tf, slot_sp, glob_sp, vp, lp, spp);
            wt[tl.off_w_glob + size_t(o) * WG + 96] = sg - eps;
            eval_team_wide(saved_tf, slot_sp, glob_sp, vm, lm, spm);
            wt[tl.off_w_glob + size_t(o) * WG + 96] = sg;
            g_glob = std::max(g_glob, std::fabs(vp - vm) / (2.0f * eps));
        }
        auto loss_pg = [&](int col, float dw, float db) {
            size_t wi = t_off_pg + 55 * GAZ2_TRUNK_HID + size_t(col);
            float svw = wt[wi], svb = wt[t_off_bg + 55];
            wt[wi] += dw; wt[t_off_bg + 55] += db;
            float vw = 0.0f, lw[73]{}, spw[8]{};
            eval_team_wide(saved_tf, slot_sp, glob_sp, vw, lw, spw);
            wt[wi] = svw; wt[t_off_bg + 55] = svb;
            return (spw[0] - 1.0f) * (spw[0] - 1.0f);
        };
        float g_wpg = 0.0f;
        for (int i = 0; i < GAZ2_TRUNK_HID; ++i) {
            g_wpg = std::max(g_wpg, std::fabs(loss_pg(i, eps, 0.0f) - loss_pg(i, -eps, 0.0f)) / (2.0f * eps));
            if (g_wpg > 1e-4f) break;
        }
        float g_bpg = std::fabs(loss_pg(0, 0.0f, eps) - loss_pg(0, 0.0f, -eps)) / (2.0f * eps);
        req(g_slot > 1e-6f && g_glob > 1e-6f && g_wpg > 1e-6f && g_bpg > 1e-6f,
            "GAZ2 spare grad check failed: slot=" + std::to_string(g_slot) +
            " glob=" + std::to_string(g_glob) + " wpg=" + std::to_string(g_wpg) + " bpg=" + std::to_string(g_bpg));
        std::cout << "[PASS] gaz_phase5_spare_grad_nonzero\n";
    }

    // 3. GAZ3 round-trip & shrink rejection
    {
        std::string tmp_w = "/tmp/shabbat_p5_gaz3_wide.bin";
        std::string tmp_b = "/tmp/shabbat_p5_gaz3_base.bin";
        req(GremAZModel::save_gaz3_file(tmp_w, wt, wg, WS, WG, WA), "save_gaz3_file wide failed");
        req(GremAZModel::save_gaz3_file(tmp_b, base.team.params, base.grem.params, 32, 96, 55), "save_gaz3_file base failed");
        GremAZModel rl, narrow;
        req(rl.load_partial(tmp_b), "Failed to load base-dims GAZ3");
        req(rl.team.params == base.team.params && rl.grem.params == base.grem.params, "Base-dims GAZ3 mismatch");
        req(!narrow.load_partial(tmp_w), "Narrow GAZ2 must reject wider GAZ3");
        std::vector<float> sh;
        req(!GremAZModel::load_partial_team_params(wt, WS, WG, WA, sh, 32, 96, 55), "Team shrink must fail");
        req(!GremAZModel::load_partial_grem_params(wg, WS, WG, sh, 32, 96), "Grem shrink must fail");
        std::remove(tmp_w.c_str());
        std::remove(tmp_b.c_str());
        std::cout << "[PASS] gaz_phase5_gaz3_roundtrip_and_reject\n";
    }
}

}  // namespace shabbat::gaz

int main(int argc, char** argv) {
    try {
    using namespace shabbat::gaz;
    if (argc >= 2 && std::string(argv[1]) == "--test") { run_tests(); return 0; }
    if (argc >= 2 && std::string(argv[1]) == "--test-phase1b") { run_gremlin_phase1b_tests(); return 0; }
    if (argc >= 2 && std::string(argv[1]) == "--test-phase5") { run_gremlin_phase5_tests(); return 0; }
    if (argc >= 3 && std::string(argv[1]) == "--fuzz-configs") {
        run_fuzz_configs(std::stoi(argv[2]));
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--dump-config") {
        std::string cfg_json;
        bool has_missions = false;
        uint8_t missions_cli = 6;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (is_cfg_flag(a)) {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a);
                ++i;
                continue;
            }
            if (a == "--config-json") {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a);
                cfg_json = argv[++i];
            } else if (a == "--missions") {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a);
                missions_cli = parse_u8_flag(argv[++i], a);
                has_missions = true;
            } else {
                throw std::runtime_error("Unknown flag for --dump-config: " + a);
            }
        }
        GremFullConfig fc{};
        if (!cfg_json.empty()) fc = load_grem_config_json_file(cfg_json);
        else parse_cfg_flags(argc, argv, fc.cfg);
        if (has_missions) fc.total_chores = missions_cli;
        validate_grem_config(fc);
        std::cout << grem_config_to_json(fc) << "\n";
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--text-play") {
        return run_text_play(argc, argv);
    }
    if (argc >= 3 && std::string(argv[1]) == "--verify-ts-parity") { verify_ts_parity(argv[2]); return 0; }
    if (argc >= 3 && std::string(argv[1]) == "--verify-feat-parity") {
        std::ifstream ifs(argv[2]);
        if (!ifs) { std::cerr << "FAIL: cannot open " << argv[2] << "\n"; return 1; }
        std::ostringstream oss; oss << ifs.rdbuf();
        shabbat::JsonValue root = shabbat::parse_json(oss.str());
#ifndef GAZ2_ALL4_MODE
        GremConfig cfg{};
#endif
        double max_diff = 0.0;
        int t_cnt = 0, g_cnt = 0;
        auto chk_feat = [&](const ObsFeat& f, const shabbat::JsonValue& e, const std::string& lab) {
            const auto& sl = e.at("slot").as_array();
            const auto& gl = e.at("glob").as_array();
            const auto& zn = e.at("zones").as_array();
            if (sl.size() != 9 * GAZ2_SLOT_DIM || gl.size() != GAZ2_GLOB_DIM || zn.size() != 9) {
                std::cerr << "FAIL GREM FEAT PARITY size mismatch: " << lab << "\n"; std::exit(1);
            }
            if (int(f.active_slot) != e.at("active_slot").as_int()) {
                std::cerr << "FAIL GREM FEAT PARITY active_slot: " << lab << "\n"; std::exit(1);
            }
            for (int i = 0; i < 9; ++i) {
                if (int(f.room_zones[i]) != zn[i].as_int()) {
                    std::cerr << "FAIL GREM FEAT PARITY zone[" << i << "]: " << lab << "\n"; std::exit(1);
                }
            }
            for (int s_i = 0; s_i < 9; ++s_i) {
                for (int k = 0; k < GAZ2_SLOT_DIM; ++k) {
                    double d = std::fabs(double(f.slot[s_i][k]) - sl[size_t(s_i * GAZ2_SLOT_DIM + k)].as_double());
                    if (d > max_diff) max_diff = d;
                    if (d >= 1e-5) {
                        std::cerr << "FAIL GREM FEAT PARITY slot[" << s_i << "][" << k << "] " << lab << " diff=" << d << "\n";
                        std::exit(1);
                    }
                }
            }
            for (int k = 0; k < GAZ2_GLOB_DIM; ++k) {
                double d = std::fabs(double(f.glob[k]) - gl[size_t(k)].as_double());
                if (d > max_diff) max_diff = d;
                if (d >= 1e-5) {
                    std::cerr << "FAIL GREM FEAT PARITY glob[" << k << "] " << lab << " diff=" << d << "\n";
                    std::exit(1);
                }
            }
        };
#ifdef GAZ2_ALL4_MODE
        GremConfig default_cfg{};
        default_cfg.rhythm = 4; default_cfg.grem_plays = 4; default_cfg.balagan_limit = 5;
        default_cfg.clock_len = 6; default_cfg.start_clutter = 9; default_cfg.chore_row_size = 4;
        default_cfg.start_tools = 2; default_cfg.tool_on_team_chore = true; default_cfg.box_aviel = true;
        default_cfg.allow_lure = false; default_cfg.start_center = false; default_cfg.start_pairs = false; default_cfg.nael_with_mommy = false; default_cfg.all_team_chores = false;
        default_cfg.grem_hand_size = 3; default_cfg.dt_choose_both = false; default_cfg.r1_grem_skip = true;
        auto load_fc = [&](const shabbat::JsonValue& e) -> GremFullConfig {
            if (e.has("config") && e.at("config").is_object()) return parse_grem_config_json(e.at("config"));
            return GremFullConfig{12, default_cfg};
        };
        for (const auto& e : root.at("team_states").as_array()) {
            uint32_t sd = static_cast<uint32_t>(e.at("seed").as_int());
            GremFullConfig fc = load_fc(e);
            GremState s = create_initial(fc.total_chores, sd, -1, fc.cfg);
            int end_turns = e.has("end_turns") ? e.at("end_turns").as_int() : 0;
            TeamCanon tc;
            for (int t = 0; t < end_turns; ++t) apply_team_action(s, tc, TA_END);
            ObsFeat tf; fill_team_feat(to_team_obs(s), tf);
            chk_feat(tf, e, "team_all4_s" + std::to_string(sd) + "_t" + std::to_string(end_turns));
            ++t_cnt;
        }
        for (const auto& e : root.at("grem_states").as_array()) {
            uint32_t sd = static_cast<uint32_t>(e.at("seed").as_int());
            GremFullConfig fc = load_fc(e);
            int end_turns = e.at("end_turns").as_int();
            GremState s = create_initial(fc.total_chores, sd, -1, fc.cfg);
            TeamCanon tc;
            for (int t = 0; t < end_turns; ++t) apply_team_action(s, tc, TA_END);
            if (s.phase != GPhase::GREMLIN_TURN) {
                std::cerr << "FAIL GREM FEAT PARITY not GREMLIN_TURN seed=" << sd << " end_turns=" << end_turns << "\n";
                return 1;
            }
            ObsFeat gf; fill_grem_feat(to_grem_obs(s), gf);
            chk_feat(gf, e, "grem_all4_s" + std::to_string(sd) + "_t" + std::to_string(end_turns));
            ++g_cnt;
        }
#else
        for (const auto& e : root.at("team_states").as_array()) {
            uint32_t sd = static_cast<uint32_t>(e.at("seed").as_int());
            int8_t gh = static_cast<int8_t>(e.at("gh").as_int());
            GremState s = create_initial(10, sd, gh, cfg);
            ObsFeat tf; fill_team_feat(to_team_obs(s), tf);
            chk_feat(tf, e, "team_gh" + std::to_string(int(gh)) + "_s" + std::to_string(sd));
            ++t_cnt;
        }
        for (const auto& e : root.at("grem_states").as_array()) {
            uint32_t sd = static_cast<uint32_t>(e.at("seed").as_int());
            int8_t gh = static_cast<int8_t>(e.at("gh").as_int());
            int end_turns = e.at("end_turns").as_int();
            GremState s = create_initial(10, sd, gh, cfg);
            TeamCanon tc;
            for (int t = 0; t < end_turns; ++t) apply_team_action(s, tc, TA_END);
            if (s.phase != GPhase::GREMLIN_TURN) {
                std::cerr << "FAIL GREM FEAT PARITY not GREMLIN_TURN gh=" << int(gh) << "\n";
                return 1;
            }
            ObsFeat gf; fill_grem_feat(to_grem_obs(s), gf);
            chk_feat(gf, e, "grem_gh" + std::to_string(int(gh)) + "_s" + std::to_string(sd));
            ++g_cnt;
        }
#endif
        if (t_cnt < 4 || g_cnt < 4) { std::cerr << "FAIL GREM FEAT PARITY expected >=4 team & >=4 grem states\n"; return 1; }
        std::cout << "[PASS] Live TS<->C++ Gremlin feature extraction parity: "
                  << t_cnt << " Team + " << g_cnt << " Gremlin states (maxDiff=" << max_diff << ")\n";
        return 0;
    }
    if (argc >= 2 && (std::string(argv[1]) == "--export-int8" || std::string(argv[1]) == "--export-json")) {
        std::string mp, out;
        for (int i = 2; i + 1 < argc; ++i) {
            std::string a = argv[i];
            if (a == "--model") mp = argv[++i];
            else if (a == "--out") out = argv[++i];
        }
        GremAZModel m;
        if (!m.load(mp) || !m.export_int8_json(out)) { std::cerr << "Export failed\n"; return 1; }
        std::cout << "Exported GAZ2_INT8 to " << out << "\n"; return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--ref-vec") {
        std::string mp, out, cfg_json;
        bool multi = false;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--model" && i + 1 < argc) mp = argv[++i];
            else if (a == "--out" && i + 1 < argc) out = argv[++i];
            else if (a == "--multi" && i + 1 < argc) multi = (parse_int_strict_grem(argv[++i], a) != 0);
#ifdef GAZ2_ALL4_MODE
            else if (a == "--config-json" && i + 1 < argc) cfg_json = argv[++i];
#endif
            else throw std::runtime_error("Unknown or incomplete flag for --ref-vec: " + a);
        }
        GremAZModel m;
        if (!m.load(mp)) { std::cerr << "ERROR: Load failed\n"; return 1; }
        sim_quant_inplace(m.team.params, Gaz2TeamNet::mats());
        sim_quant_inplace(m.grem.params, Gaz2GremNet::mats());

        std::ofstream ofs(out);
        ofs << std::setprecision(7);
        auto wr_f = [&](const char* k, const float* v, int n, bool comma, const char* ind) {
            ofs << ind << "\"" << k << "\": [";
            for (int i = 0; i < n; ++i) ofs << (i ? "," : "") << v[i];
            ofs << "]" << (comma ? "," : "") << "\n";
        };
#ifdef GAZ2_ALL4_MODE
        GremConfig cfg{};
        int ref_tc = 12;
        if (!cfg_json.empty()) {
            GremFullConfig fc = load_grem_config_json_file(cfg_json);
            ref_tc = fc.total_chores;
            cfg = fc.cfg;
        } else {
            cfg.rhythm = 4;
            cfg.grem_plays = 4;
            cfg.balagan_limit = 5;
            cfg.clock_len = 6;
            cfg.start_clutter = 9;
            cfg.chore_row_size = 4;
            cfg.start_tools = 2;
            cfg.tool_on_team_chore = true;
            cfg.box_aviel = true;
            cfg.allow_lure = false;
            cfg.start_center = false;
            cfg.start_pairs = false;
            cfg.nael_with_mommy = false;
            cfg.all_team_chores = false;
            cfg.grem_hand_size = 3;
            cfg.dt_choose_both = false;
            cfg.r1_grem_skip = true;
        }
#else
        GremConfig cfg{};
        int ref_tc = 10;
        (void)cfg_json;
        (void)ref_tc;
#endif
        if (!multi) {
#ifdef GAZ2_ALL4_MODE
            GremState s = create_initial(uint8_t(ref_tc), 202u, -1, cfg);
            TeamObs to = to_team_obs(s); ObsFeat tf; fill_team_feat(to, tf);
            float tv = 0.0f, tp[73]{};
            m.team.eval_logits(tf, tv, tp);

            TeamCanon tc;
            for (int k = 0; k < 20 && s.phase != GPhase::GREMLIN_TURN && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++k) {
                if (!apply_team_action(s, tc, TA_END)) break;
            }
#else
            GremState s = create_initial(10, 202u, 0, GremConfig{});
            TeamObs to = to_team_obs(s); ObsFeat tf; fill_team_feat(to, tf);
            float tv = 0.0f, tp[73]{};
            m.team.eval_logits(tf, tv, tp);

            TeamCanon tc; apply_team_action(s, tc, TA_END); apply_team_action(s, tc, TA_END); apply_team_action(s, tc, TA_END);
#endif
            GremObs go = to_grem_obs(s); ObsFeat gf; fill_grem_feat(go, gf);
            Vec<uint8_t, 27> ga; get_grem_actions(s, ga);
            float gv = 0.0f, gp[27]{};
            m.grem.eval_logits(gf, go.gremlin_hand, ga, gv, gp);

            ofs << "{\n";
            wr_f("team_slot", &tf.slot[0][0], 9 * GAZ2_SLOT_DIM, true, "  ");
            wr_f("team_glob", tf.glob, GAZ2_GLOB_DIM, true, "  ");
            ofs << "  \"team_zones\": ["; for (int i = 0; i < 9; ++i) ofs << (i ? "," : "") << int(tf.room_zones[i]); ofs << "],\n";
            ofs << "  \"team_active_slot\": " << int(tf.active_slot) << ",\n";
            ofs << "  \"team_v\": " << tv << ",\n";
            wr_f("team_p_logits", tp, 73, true, "  ");
            wr_f("grem_slot", &gf.slot[0][0], 9 * GAZ2_SLOT_DIM, true, "  ");
            wr_f("grem_glob", gf.glob, GAZ2_GLOB_DIM, true, "  ");
            ofs << "  \"grem_zones\": ["; for (int i = 0; i < 9; ++i) ofs << (i ? "," : "") << int(gf.room_zones[i]); ofs << "],\n";
            ofs << "  \"grem_active_slot\": " << int(gf.active_slot) << ",\n";
            ofs << "  \"grem_hand_ids\": ["; for (uint8_t i = 0; i < go.gremlin_hand.sz; ++i) ofs << (i ? "," : "") << "\"" << shabbat::SLOW_IDS[go.gremlin_hand.d[i] - 10] << "\""; ofs << "],\n";
            ofs << "  \"grem_v\": " << gv << ",\n";
            ofs << "  \"grem_p_acts\": ["; for (uint8_t i = 0; i < ga.sz; ++i) ofs << (i ? "," : "") << int(ga.d[i]); ofs << "],\n";
            wr_f("grem_p_logits", gp, ga.sz, false, "  ");
            ofs << "}\n";
            return 0;
        }

        // Multi-state: 4 team states + 4 gremlin states
        auto step_to_grem = [&](GremState& s, TeamCanon& tc, int team_steps_before) {
            for (int k = 0; k < team_steps_before && s.phase == GPhase::TEAM_TURN; ++k) {
                uint8_t ta = team_heuristic(s, tc);
                apply_team_action(s, tc, ta);
            }
            for (int k = 0; k < 40 && s.phase != GPhase::GREMLIN_TURN && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++k) {
                uint8_t ta = team_heuristic(s, tc);
                apply_team_action(s, tc, ta);
            }
        };
        (void)step_to_grem;
        auto step_to_mid_team = [&](GremState& s, TeamCanon& tc, int rounds_adv) {
            for (int r = 0; r < rounds_adv; ++r) {
                for (int k = 0; k < 60 && s.phase != GPhase::GREMLIN_TURN && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++k) {
                    apply_team_action(s, tc, team_heuristic(s, tc));
                }
                for (int k = 0; k < 10 && s.phase == GPhase::GREMLIN_TURN; ++k) {
                    apply_grem_action(s, grem_heuristic(s));
                }
            }
        };

        ofs << "{\n  \"team_states\": [\n";
#ifdef GAZ2_ALL4_MODE
        static constexpr const char* kTeamTags[4] = {"r1_start", "r1_late", "r2_post_wakeup", "r3_mid"};
        for (int idx = 0; idx < 4; ++idx) {
            uint32_t sd = 202u + static_cast<uint32_t>(idx * 7);
            GremState s = create_initial(uint8_t(ref_tc), sd, -1, cfg);
            TeamCanon tc;
            if (idx == 1) {
                for (int k = 0; k < 4 && s.phase == GPhase::TEAM_TURN; ++k) apply_team_action(s, tc, team_heuristic(s, tc));
            } else if (idx == 2) {
                step_to_mid_team(s, tc, 1);
            } else if (idx == 3) {
                step_to_mid_team(s, tc, 2);
            }
            if (s.phase == GPhase::TEAM_WIN || s.phase == GPhase::GREMLIN_WIN) {
                s = create_initial(uint8_t(ref_tc), sd, -1, cfg);
            }
            if (s.phase == GPhase::GREMLIN_TURN) {
                for (int k = 0; k < 10 && s.phase == GPhase::GREMLIN_TURN; ++k) apply_grem_action(s, grem_heuristic(s));
            }
            TeamObs to = to_team_obs(s); ObsFeat tf; fill_team_feat(to, tf);
            float tv = 0.0f, tp[73]{};
            m.team.eval_logits(tf, tv, tp);
            std::string tag = std::string("team_") + kTeamTags[idx] + "_r" + std::to_string(int(s.round_num));
            ofs << "    {\n      \"tag\": " << shabbat::json_escape(tag) << ",\n";
            wr_f("slot", &tf.slot[0][0], 9 * GAZ2_SLOT_DIM, true, "      ");
            wr_f("glob", tf.glob, GAZ2_GLOB_DIM, true, "      ");
            ofs << "      \"zones\": ["; for (int i = 0; i < 9; ++i) ofs << (i ? "," : "") << int(tf.room_zones[i]); ofs << "],\n";
            ofs << "      \"active_slot\": " << int(tf.active_slot) << ",\n";
            ofs << "      \"v\": " << tv << ",\n";
            if constexpr (GAZ2_SPARE_T_ACTS > 0) {
                float sp[GAZ2_SPARE_T_ACTS]{};
                m.team.eval_spare_logits(tf, sp);
                wr_f("p_logits", tp, 73, true, "      ");
                wr_f("spare_p_logits", sp, GAZ2_SPARE_T_ACTS, false, "      ");
            } else {
                wr_f("p_logits", tp, 73, false, "      ");
            }
            ofs << "    }" << (idx < 3 ? "," : "") << "\n";
        }
        ofs << "  ],\n  \"grem_states\": [\n";
        static constexpr const char* kGremTags[4] = {"r2_p1", "r2_p3", "r3_mid", "r4_mid"};
        for (int idx = 0; idx < 4; ++idx) {
            uint32_t sd = 302u + static_cast<uint32_t>(idx * 11);
            GremState s = create_initial(uint8_t(ref_tc), sd, -1, cfg);
            TeamCanon tc;
            auto adv_to_next_grem = [&](int n_grem_plays) {
                int gp_done = 0;
                for (int k = 0; k < 120 && gp_done < n_grem_plays && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++k) {
                    if (s.phase == GPhase::GREMLIN_TURN) { apply_grem_action(s, grem_heuristic(s)); ++gp_done; }
                    else apply_team_action(s, tc, team_heuristic(s, tc));
                }
                for (int k = 0; k < 60 && s.phase != GPhase::GREMLIN_TURN && s.phase != GPhase::TEAM_WIN && s.phase != GPhase::GREMLIN_WIN; ++k) {
                    apply_team_action(s, tc, team_heuristic(s, tc));
                }
            };
            const int skip_plays = (idx == 0) ? 0 : (idx == 1) ? 2 : (idx == 2) ? 5 : 8;
            adv_to_next_grem(skip_plays);
            if (s.phase != GPhase::GREMLIN_TURN || s.gremlin_hand.empty()) {
                s = create_initial(uint8_t(ref_tc), sd, -1, cfg);
                tc.reset();
                for (int k = 0; k < 20 && s.phase != GPhase::GREMLIN_TURN; ++k) apply_team_action(s, tc, TA_END);
            }
            GremObs go = to_grem_obs(s); ObsFeat gf; fill_grem_feat(go, gf);
            Vec<uint8_t, 27> ga; get_grem_actions(s, ga);
            float gv = 0.0f, gp[27]{};
            m.grem.eval_logits(gf, go.gremlin_hand, ga, gv, gp);
            std::string tag = std::string("grem_") + kGremTags[idx] + "_r" + std::to_string(int(s.round_num));
            ofs << "    {\n      \"tag\": " << shabbat::json_escape(tag) << ",\n";
            wr_f("slot", &gf.slot[0][0], 9 * GAZ2_SLOT_DIM, true, "      ");
            wr_f("glob", gf.glob, GAZ2_GLOB_DIM, true, "      ");
            ofs << "      \"zones\": ["; for (int i = 0; i < 9; ++i) ofs << (i ? "," : "") << int(gf.room_zones[i]); ofs << "],\n";
            ofs << "      \"active_slot\": " << int(gf.active_slot) << ",\n";
            ofs << "      \"hand_ids\": ["; for (uint8_t i = 0; i < go.gremlin_hand.sz; ++i) ofs << (i ? "," : "") << "\"" << shabbat::SLOW_IDS[go.gremlin_hand.d[i] - 10] << "\""; ofs << "],\n";
            ofs << "      \"v\": " << gv << ",\n";
            ofs << "      \"p_acts\": ["; for (uint8_t i = 0; i < ga.sz; ++i) ofs << (i ? "," : "") << int(ga.d[i]); ofs << "],\n";
            wr_f("p_logits", gp, ga.sz, false, "      ");
            ofs << "    }" << (idx < 3 ? "," : "") << "\n";
        }
#else
        for (int gh = 0; gh < 4; ++gh) {
            uint32_t sd = 202u + static_cast<uint32_t>(gh * 7);
            GremState s = create_initial(10, sd, static_cast<int8_t>(gh), cfg);
            TeamCanon tc;
            if (gh >= 2) step_to_mid_team(s, tc, gh - 1);
            if (s.phase == GPhase::GREMLIN_TURN) {
                while (s.phase == GPhase::GREMLIN_TURN) apply_grem_action(s, grem_heuristic(s));
            }
            TeamObs to = to_team_obs(s); ObsFeat tf; fill_team_feat(to, tf);
            float tv = 0.0f, tp[73]{};
            m.team.eval_logits(tf, tv, tp);
            std::string tag = "team_gh" + std::to_string(gh) + "_r" + std::to_string(int(s.round_num));
            ofs << "    {\n      \"tag\": " << shabbat::json_escape(tag) << ",\n";
            wr_f("slot", &tf.slot[0][0], 9 * GAZ2_SLOT_DIM, true, "      ");
            wr_f("glob", tf.glob, GAZ2_GLOB_DIM, true, "      ");
            ofs << "      \"zones\": ["; for (int i = 0; i < 9; ++i) ofs << (i ? "," : "") << int(tf.room_zones[i]); ofs << "],\n";
            ofs << "      \"active_slot\": " << int(tf.active_slot) << ",\n";
            ofs << "      \"v\": " << tv << ",\n";
            if constexpr (GAZ2_SPARE_T_ACTS > 0) {
                float sp[GAZ2_SPARE_T_ACTS]{};
                m.team.eval_spare_logits(tf, sp);
                wr_f("p_logits", tp, 73, true, "      ");
                wr_f("spare_p_logits", sp, GAZ2_SPARE_T_ACTS, false, "      ");
            } else {
                wr_f("p_logits", tp, 73, false, "      ");
            }
            ofs << "    }" << (gh < 3 ? "," : "") << "\n";
        }
        ofs << "  ],\n  \"grem_states\": [\n";
        for (int gh = 0; gh < 4; ++gh) {
            uint32_t sd = 302u + static_cast<uint32_t>(gh * 11);
            GremState s = create_initial(10, sd, static_cast<int8_t>(gh), cfg);
            TeamCanon tc;
            if (gh >= 2) step_to_mid_team(s, tc, 1);
            step_to_grem(s, tc, 0);
            GremObs go = to_grem_obs(s); ObsFeat gf; fill_grem_feat(go, gf);
            Vec<uint8_t, 27> ga; get_grem_actions(s, ga);
            float gv = 0.0f, gp[27]{};
            m.grem.eval_logits(gf, go.gremlin_hand, ga, gv, gp);
            std::string tag = "grem_gh" + std::to_string(gh) + "_r" + std::to_string(int(s.round_num));
            ofs << "    {\n      \"tag\": " << shabbat::json_escape(tag) << ",\n";
            wr_f("slot", &gf.slot[0][0], 9 * GAZ2_SLOT_DIM, true, "      ");
            wr_f("glob", gf.glob, GAZ2_GLOB_DIM, true, "      ");
            ofs << "      \"zones\": ["; for (int i = 0; i < 9; ++i) ofs << (i ? "," : "") << int(gf.room_zones[i]); ofs << "],\n";
            ofs << "      \"active_slot\": " << int(gf.active_slot) << ",\n";
            ofs << "      \"hand_ids\": ["; for (uint8_t i = 0; i < go.gremlin_hand.sz; ++i) ofs << (i ? "," : "") << "\"" << shabbat::SLOW_IDS[go.gremlin_hand.d[i] - 10] << "\""; ofs << "],\n";
            ofs << "      \"v\": " << gv << ",\n";
            ofs << "      \"p_acts\": ["; for (uint8_t i = 0; i < ga.sz; ++i) ofs << (i ? "," : "") << int(ga.d[i]); ofs << "],\n";
            wr_f("p_logits", gp, ga.sz, false, "      ");
            ofs << "    }" << (gh < 3 ? "," : "") << "\n";
        }
#endif
        ofs << "  ]\n}\n";
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--bench-vs-gaz1") {
        GremConfig cfg{}; parse_cfg_flags(argc, argv, cfg);
        std::string m2p, g1p, out;
        int tc = 10, sims = 200, count = 200, threads = 4, use_int8 = 0; uint32_t s0 = 2001;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--model" && i + 1 < argc) m2p = argv[++i];
            else if (a == "--gaz1-json" && i + 1 < argc) g1p = argv[++i];
            else if (a == "--missions" && i + 1 < argc) tc = std::stoi(argv[++i]);
            else if (a == "--sims" && i + 1 < argc) sims = std::stoi(argv[++i]);
            else if (a == "--seeds" && i + 2 < argc) { s0 = static_cast<uint32_t>(std::stoul(argv[++i])); count = std::stoi(argv[++i]); }
            else if (a == "--threads" && i + 1 < argc) threads = std::stoi(argv[++i]);
            else if (a == "--int8" && i + 1 < argc) use_int8 = std::stoi(argv[++i]);
            else if (a == "--out" && i + 1 < argc) out = argv[++i];
        }
        GremAZModel m2; Gaz1Model g1;
        if (!m2.load(m2p)) { std::cerr << "Failed load GAZ2: " << m2p << "\n"; return 1; }
        if (!g1.load_json(g1p)) { std::cerr << "Failed load GAZ1: " << g1p << "\n"; return 1; }
        if (use_int8 != 0) {
            sim_quant_inplace(m2.team.params, Gaz2TeamNet::mats());
            sim_quant_inplace(m2.grem.params, Gaz2GremNet::mats());
        }
        bench_vs_gaz1(uint8_t(tc), m2, g1, sims, s0, count, threads, cfg, out);
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--train") {
        std::string cfg_json;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--config-json") {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for --config-json");
                cfg_json = argv[++i];
            }
        }
        GremTrainConfig tcfg{};
        bool has_min_m = false, has_max_m = false, has_min_c = false, has_max_c = false;
        if (!cfg_json.empty()) {
            GremFullConfig fc = load_grem_config_json_file(cfg_json);
            tcfg.base_cfg = fc.cfg;
            tcfg.min_m = fc.total_chores;
            tcfg.max_m = fc.total_chores;
            tcfg.min_c = fc.cfg.clock_len;
            tcfg.max_c = fc.cfg.clock_len;
        }
        parse_cfg_flags(argc, argv, tcfg.base_cfg);
        if (cfg_json.empty()) {
            tcfg.min_c = tcfg.base_cfg.clock_len;
            tcfg.max_c = tcfg.base_cfg.clock_len;
        }
        int min_m = tcfg.min_m, max_m = tcfg.max_m, min_c = tcfg.min_c, max_c = tcfg.max_c;
        auto parse_double_strict = [](const std::string& s, const std::string& flag) -> double {
            size_t pos = 0;
            double v = 0.0;
            try { v = std::stod(s, &pos); } catch (...) { throw std::runtime_error("Invalid float for " + flag + ": " + s); }
            if (pos != s.size() || !std::isfinite(v)) throw std::runtime_error("Invalid float for " + flag + ": " + s);
            return v;
        };
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (is_cfg_flag(a)) {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a);
                ++i;
                continue;
            }
            if (a == "--config-json") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); ++i; }
            else if (a == "--out") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tcfg.out_path = argv[++i]; }
            else if (a == "--init-model") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tcfg.init_model_path = argv[++i]; }
            else if (a == "--gens") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tcfg.gens = parse_int_strict_grem(argv[++i], a); }
            else if (a == "--games") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tcfg.gpg = parse_int_strict_grem(argv[++i], a); }
            else if (a == "--gen0-games") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tcfg.gen0_games = parse_int_strict_grem(argv[++i], a); }
            else if (a == "--threads") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tcfg.threads = parse_int_strict_grem(argv[++i], a); }
            else if (a == "--min-m") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); min_m = parse_int_strict_grem(argv[++i], a); has_min_m = true; }
            else if (a == "--max-m") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); max_m = parse_int_strict_grem(argv[++i], a); has_max_m = true; }
            else if (a == "--min-c") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); min_c = parse_int_strict_grem(argv[++i], a); has_min_c = true; }
            else if (a == "--max-c") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); max_c = parse_int_strict_grem(argv[++i], a); has_max_c = true; }
            else if (a == "--fast-sims") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tcfg.fast_sims = parse_int_strict_grem(argv[++i], a); }
            else if (a == "--full-sims") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tcfg.full_sims = parse_int_strict_grem(argv[++i], a); }
            else if (a == "--seed") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tcfg.seed = std::stoull(argv[++i]); }
            else if (a == "--skip-gen0") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tcfg.skip_gen0 = (parse_int_strict_grem(argv[++i], a) != 0); }
            else if (a == "--lr-scale") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); double v = parse_double_strict(argv[++i], a); if (v < 0.0) throw std::runtime_error("Negative --lr-scale"); tcfg.lr_scale = static_cast<float>(v); }
            else if (a == "--l2sp") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); double v = parse_double_strict(argv[++i], a); if (v < 0.0) throw std::runtime_error("Negative --l2sp"); tcfg.l2sp = static_cast<float>(v); }
            else if (a == "--early-stop") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tcfg.early_stop = (parse_int_strict_grem(argv[++i], a) != 0); }
            else if (a == "--freeze-team") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tcfg.freeze_team = (parse_int_strict_grem(argv[++i], a) != 0); }
            else if (a == "--freeze-grem") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tcfg.freeze_grem = (parse_int_strict_grem(argv[++i], a) != 0); }
            else if (a == "--val-pairs") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tcfg.val_pairs = parse_int_strict_grem(argv[++i], a); }
            else if (a == "--val-sims") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tcfg.val_sims = parse_int_strict_grem(argv[++i], a); }
            else if (a == "--steps") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tcfg.steps_override = parse_int_strict_grem(argv[++i], a); }
            else throw std::runtime_error("Unknown flag for --train: " + a);
        }
        (void)has_min_m; (void)has_max_m; (void)has_min_c; (void)has_max_c;
        if (min_m < 4 || max_m > 18 || min_m > max_m) throw std::runtime_error("Invalid --min-m/--max-m range");
        if (min_c < 4 || max_c > 8 || min_c > max_c) throw std::runtime_error("Invalid --min-c/--max-c range");
        tcfg.min_m = static_cast<uint8_t>(min_m);
        tcfg.max_m = static_cast<uint8_t>(max_m);
        tcfg.min_c = static_cast<uint8_t>(min_c);
        tcfg.max_c = static_cast<uint8_t>(max_c);
        validate_grem_config({tcfg.min_m, tcfg.base_cfg});
        validate_grem_config({tcfg.max_m, tcfg.base_cfg});
        train(tcfg);
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--eval") {
        std::string cfg_json, mp, mtp, mgp, out, tpol = "az", gpol = "az";
#ifdef GAZ2_ALL4_MODE
        int tc = 14, tsims = 300, gsims = 300, count = 200, threads = 4; uint32_t s0 = 1001;
#else
        int tc = 6, tsims = 300, gsims = 300, count = 200, threads = 4; uint32_t s0 = 1001;
#endif
        bool summary_only = false, trace_metrics = false;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--config-json") {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for --config-json");
                cfg_json = argv[++i];
            }
        }
        GremConfig cfg{};
        if (!cfg_json.empty()) {
            GremFullConfig fc = load_grem_config_json_file(cfg_json);
            tc = fc.total_chores;
            cfg = fc.cfg;
        }
        parse_cfg_flags(argc, argv, cfg);
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (is_cfg_flag(a)) {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a);
                ++i;
                continue;
            }
            if (a == "--seeds") {
                if (i + 2 >= argc) throw std::runtime_error("Missing value for --seeds (requires start count)");
                s0 = static_cast<uint32_t>(std::stoul(argv[++i]));
                count = parse_int_strict_grem(argv[++i], a);
            } else if (a == "--missions") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tc = parse_int_strict_grem(argv[++i], a); }
            else if (a == "--model") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); mp = argv[++i]; }
            else if (a == "--model-team") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); mtp = argv[++i]; }
            else if (a == "--model-grem") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); mgp = argv[++i]; }
            else if (a == "--team-sims") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tsims = parse_int_strict_grem(argv[++i], a); }
            else if (a == "--grem-sims") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); gsims = parse_int_strict_grem(argv[++i], a); }
            else if (a == "--team-policy") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); tpol = argv[++i]; }
            else if (a == "--grem-policy") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); gpol = argv[++i]; }
            else if (a == "--out") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); out = argv[++i]; }
            else if (a == "--threads") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); threads = parse_int_strict_grem(argv[++i], a); }
            else if (a == "--summary-only") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); summary_only = (parse_int_strict_grem(argv[++i], a) != 0); }
            else if (a == "--trace-metrics") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); trace_metrics = (parse_int_strict_grem(argv[++i], a) != 0); }
            else if (a == "--config-json") { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); ++i; }
            else throw std::runtime_error("Unknown flag for --eval: " + a);
        }
        if (tc < 0 || tc > 255) {
            throw std::runtime_error("Out of range --missions: " + std::to_string(tc));
        }
        validate_grem_config({static_cast<uint8_t>(tc), cfg});
        GremAZModel mt, mg; const GremAZModel* pt = nullptr; const GremAZModel* pg = nullptr;
        std::string t_sha, g_sha, m_disp = mp;
        if (!mp.empty()) {
            if (!mt.load(mp)) { std::cerr << "Failed load: " << mp << "\n"; return 1; }
            pt = &mt; pg = &mt;
            std::string h = shabbat::sha256_file_hex(mp);
            t_sha = h; g_sha = h;
        }
        if (!mtp.empty()) {
            if (!mt.load(mtp)) { std::cerr << "Failed load team: " << mtp << "\n"; return 1; }
            pt = &mt; t_sha = shabbat::sha256_file_hex(mtp);
            if (m_disp.empty()) m_disp = mtp;
        }
        if (!mgp.empty()) {
            if (!mg.load(mgp)) { std::cerr << "Failed load grem: " << mgp << "\n"; return 1; }
            pg = &mg; g_sha = shabbat::sha256_file_hex(mgp);
            if (m_disp.empty()) m_disp = mgp;
        }
        bool t_uses = (tpol == "az" || tpol == "mixed");
        bool g_uses = (gpol == "az");
        eval(uint8_t(tc), pt, pg, tsims, gsims, s0, count, threads, out, cfg, tpol, gpol, summary_only, trace_metrics,
             nullptr, nullptr, (t_uses || g_uses) ? m_disp : "", t_uses ? t_sha : "", g_uses ? g_sha : "");
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--pvp-new") {
        GremConfig cfg{}; parse_cfg_flags(argc, argv, cfg);
        std::string sess; int tc = 6, fg = -1; uint32_t seed = 3501;
        for (int i = 2; i + 1 < argc; ++i) {
            std::string a = argv[i];
            if (a == "--missions") tc = std::stoi(argv[++i]);
            else if (a == "--seed") seed = static_cast<uint32_t>(std::stoul(argv[++i]));
            else if (a == "--forced-gremlin") fg = std::stoi(argv[++i]);
            else if (a == "--session") sess = argv[++i];
        }
        if (sess.empty()) { std::cerr << "ERROR: --session required\n"; return 1; }
        PlaySession ps{}; ps.side = 2; ps.s = create_initial(uint8_t(tc), seed, int8_t(fg), cfg);
        if (!save_sess(sess, ps)) return 1;
        std::cout << "PVP_READY PHASE=TEAM_TURN ROUND=1 STEP=0 GREMLIN=" << grem_seat_name(ps.s.gremlin_helper)
                  << " DONE=0/" << int(ps.s.total_chores) << " BLOCKED=" << int(shabbat::count_blocked_rooms(ps.s.rooms_mask))
                  << "/" << int(ps.s.cfg.balagan_limit) << " CLOCK=" << int(ps.s.clock_rem()) << "/" << int(ps.s.cfg.clock_len) << "\n";
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--pvp-status") {
        std::string sess, rout;
        for (int i = 2; i + 1 < argc; ++i) {
            std::string a = argv[i];
            if (a == "--session") sess = argv[++i];
            else if (a == "--result-out") rout = argv[++i];
        }
        PlaySession ps{}; if (!load_sess(sess, ps)) return 1;
        const char* pstr = ps.s.phase==GPhase::TEAM_WIN?"TEAM_WIN":(ps.s.phase==GPhase::GREMLIN_WIN?"GREMLIN_WIN":(ps.s.phase==GPhase::GREMLIN_TURN?"GREMLIN_TURN":"TEAM_TURN"));
        if ((ps.s.phase==GPhase::TEAM_WIN || ps.s.phase==GPhase::GREMLIN_WIN) && !rout.empty()) write_result_json(rout, ps);
        std::cout << "PHASE=" << pstr << " ROUND=" << int(ps.s.round_num) << " STEP=" << int(ps.s.step_in_round)
                  << " ACTIVE=" << shabbat::SEAT_ORDER[ps.s.active_helper] << " GREMLIN=" << grem_seat_name(ps.s.gremlin_helper)
                  << " DONE=" << int(ps.s.done_chores.sz) << "/" << int(ps.s.total_chores)
                  << " BLOCKED=" << int(shabbat::count_blocked_rooms(ps.s.rooms_mask)) << "/" << int(ps.s.cfg.balagan_limit)
                  << " CLOCK=" << int(ps.s.clock_rem()) << "/" << int(ps.s.cfg.clock_len) << " LOSS=" << gloss_name(ps.s.loss) << "\n";
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--pvp-view") {
        std::string sess, side_s = "team", rout;
        for (int i = 2; i + 1 < argc; ++i) {
            std::string a = argv[i];
            if (a == "--session") sess = argv[++i];
            else if (a == "--side") side_s = argv[++i];
            else if (a == "--result-out") rout = argv[++i];
        }
        PlaySession ps{}; if (!load_sess(sess, ps)) return 1;
        if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) {
            if (!rout.empty()) write_result_json(rout, ps);
            std::cout << "=== GAME OVER === Winner: " << (ps.s.phase==GPhase::TEAM_WIN?"TEAM_WIN":"GREMLIN_WIN")
                      << " | Loss: " << gloss_name(ps.s.loss) << " | Round: " << int(ps.s.round_num)
                      << " | Done: " << int(ps.s.done_chores.sz) << "/" << int(ps.s.total_chores)
                      << " | Blocked: " << int(shabbat::count_blocked_rooms(ps.s.rooms_mask)) << "/" << int(ps.s.cfg.balagan_limit) << "\n";
            return 0;
        }
        if (side_s == "team") { if (ps.s.phase == GPhase::GREMLIN_TURN) { std::cout << "WAIT_FOR_GREMLIN\n"; return 0; } render_team(to_team_obs(ps.s), ps.canon, ps.last_grem_log); }
        else { if (ps.s.phase != GPhase::GREMLIN_TURN) { std::cout << "WAIT_FOR_TEAM\n"; return 0; } render_grem(to_grem_obs(ps.s), ps.last_team_log); }
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--pvp-act") {
        std::string sess, side_s = "team", seq, rout;
        for (int i = 2; i + 1 < argc; ++i) {
            std::string a = argv[i];
            if (a == "--session") sess = argv[++i];
            else if (a == "--side") side_s = argv[++i];
            else if (a == "--seq") seq = argv[++i];
            else if (a == "--result-out") rout = argv[++i];
        }
        PlaySession ps{}; if (!load_sess(sess, ps)) return 1;
        if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) {
            if (!rout.empty()) write_result_json(rout, ps);
            std::cout << "=== GAME OVER ===\n"; return 0;
        }
        bool is_team = (side_s == "team");
        if (is_team && ps.s.phase == GPhase::GREMLIN_TURN) { std::cerr << "ERROR: Not Team turn\n"; return 1; }
        if (!is_team && ps.s.phase != GPhase::GREMLIN_TURN) { std::cerr << "ERROR: Not Gremlin turn\n"; return 1; }
        std::istringstream parts(seq); std::string tok; std::vector<std::string> slog;
        while (std::getline(parts, tok, ';')) {
            size_t b = tok.find_first_not_of(" \t\r\n"); if (b == std::string::npos) continue;
            tok = tok.substr(b, tok.find_last_not_of(" \t\r\n") - b + 1);
            if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) break;
            if (is_team) {
                if (ps.s.phase == GPhase::GREMLIN_TURN) break;
                uint8_t act_h = ps.s.active_helper, act = 0;
                if (!parse_tcmd(tok, act)) { std::cerr << "ERROR: Bad cmd: " << tok << "\n"; return 1; }
                Vec<uint8_t, 40> legal; get_team_actions(ps.s, ps.canon, legal);
                if (!legal.contains(act) || !apply_team_action(ps.s, ps.canon, act)) { std::cerr << "ERROR: Illegal: " << tok << "\n"; return 1; }
                ps.last_team_log.push_back("TEAM " + std::string(shabbat::SEAT_ORDER[act_h]) + ": " + tok + " (done=" + std::to_string(ps.s.done_chores.sz) + "/" + std::to_string(ps.s.total_chores) + ")");
                slog.push_back("YOU: " + tok);
            } else {
                if (ps.s.phase != GPhase::GREMLIN_TURN) break;
                uint8_t ga = 0;
                if (!parse_gcmd(tok, ga)) { std::cerr << "ERROR: Bad cmd: " << tok << "\n"; return 1; }
                Vec<uint8_t, 27> legal; get_grem_actions(ps.s, legal);
                if (!legal.contains(ga)) { std::cerr << "ERROR: Illegal: " << tok << "\n"; return 1; }
                uint8_t ci = ga / 9, sl = ga % 9;
                std::string card = (ci < ps.s.gremlin_hand.sz) ? slab(ps.s.gremlin_hand.d[ci]) : "?";
                if (!apply_grem_action(ps.s, ga)) return 1;
                ps.last_grem_log.push_back("GREMLIN(" + std::string(grem_seat_name(ps.s.gremlin_helper)) + ") played " + card + " on slot " + std::to_string(sl) + " (" + zlab(ps.s.room_zones[sl]) + " -> " + rslab(shabbat::get_room_state(ps.s.rooms_mask, sl)) + ")");
                slog.push_back("YOU(GREMLIN): " + tok + " [" + card + "]");
            }
        }
        if (is_team && ps.s.phase == GPhase::GREMLIN_TURN) ps.last_grem_log.clear();
        if (!is_team && ps.s.phase == GPhase::TEAM_TURN) ps.last_team_log.clear();
        if (!save_sess(sess, ps)) return 1;
        if (ps.s.phase == GPhase::TEAM_WIN || ps.s.phase == GPhase::GREMLIN_WIN) {
            if (!rout.empty()) write_result_json(rout, ps);
            std::cout << "=== GAME OVER === Winner: " << (ps.s.phase==GPhase::TEAM_WIN?"TEAM_WIN":"GREMLIN_WIN")
                      << " | Loss: " << gloss_name(ps.s.loss) << " | Round: " << int(ps.s.round_num)
                      << " | Done: " << int(ps.s.done_chores.sz) << "/" << int(ps.s.total_chores)
                      << " | Blocked: " << int(shabbat::count_blocked_rooms(ps.s.rooms_mask)) << "/" << int(ps.s.cfg.balagan_limit) << "\n";
        } else if (is_team) {
            if (ps.s.phase == GPhase::GREMLIN_TURN) std::cout << "HANDOFF_TO=GREMLIN | Round " << int(ps.s.round_num) << " | Done=" << int(ps.s.done_chores.sz) << "/" << int(ps.s.total_chores) << " | Blocked=" << int(shabbat::count_blocked_rooms(ps.s.rooms_mask)) << "/" << int(ps.s.cfg.balagan_limit) << "\n";
            else render_team(to_team_obs(ps.s), ps.canon, slog);
        } else {
            if (ps.s.phase != GPhase::GREMLIN_TURN) std::cout << "HANDOFF_TO=TEAM | NextRound=" << int(ps.s.round_num) << " | Clock=" << int(ps.s.clock_rem()) << "/" << int(ps.s.cfg.clock_len) << " | Blocked=" << int(shabbat::count_blocked_rooms(ps.s.rooms_mask)) << "/" << int(ps.s.cfg.balagan_limit) << "\n";
            else render_grem(to_grem_obs(ps.s), slog);
        }
        return 0;
    }
    std::cerr << "Usage: shabbat_gremlin_az --test | --fuzz-configs N | --dump-config | --text-play | --train | --eval | --export-json | --pvp-new/status/view/act\n";
    return 1;
    } catch (const std::exception& ex) {
        std::cerr << "ERROR: " << ex.what() << "\n";
        return 1;
    }
}

