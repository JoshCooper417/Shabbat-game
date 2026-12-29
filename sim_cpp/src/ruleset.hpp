#pragma once

#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

#include "json_min.hpp"

namespace shabbat {

enum class Difficulty : uint8_t {
    BEGINNER = 0,
    STANDARD = 1,
    HARD = 2,
};

constexpr const char* difficulty_name(Difficulty d) noexcept {
    switch (d) {
        case Difficulty::BEGINNER: return "BEGINNER";
        case Difficulty::STANDARD: return "STANDARD";
        case Difficulty::HARD: return "HARD";
    }
    return "STANDARD";
}

inline Difficulty parse_difficulty(std::string_view s) {
    if (s == "BEGINNER") return Difficulty::BEGINNER;
    if (s == "STANDARD") return Difficulty::STANDARD;
    if (s == "HARD") return Difficulty::HARD;
    throw std::runtime_error("Unknown difficulty: " + std::string(s));
}

enum class RefillTiming : uint8_t { IMMEDIATE = 0, END_OF_TURN = 1 };
enum class ZoneOverflowRule : uint8_t { NONE = 0, CLOCK_FLIP = 1, EXTRA_EVENT = 2, NEXT_CLEAR_SCAN = 3 };
enum class CleanHouseWin : uint8_t { NONE = 0, NO_BLOCKED = 1, MAX_1_BLOCKED = 2, MAX_2_BLOCKED = 3 };
enum class ReshufflePenalty : uint8_t { NONE = 0, CLOCK_FLIP = 1, BONUS_SLOWDOWN = 2 };
enum class PriorityLeftmostRule : uint8_t { NONE = 0, EOR_EXTRA_EVENT = 1, EOR_CLOCK_FLIP = 2 };

constexpr const char* refill_timing_name(RefillTiming v) noexcept {
    return (v == RefillTiming::END_OF_TURN) ? "END_OF_TURN" : "IMMEDIATE";
}
inline RefillTiming parse_refill_timing(std::string_view s) {
    if (s == "IMMEDIATE") return RefillTiming::IMMEDIATE;
    if (s == "END_OF_TURN") return RefillTiming::END_OF_TURN;
    throw std::runtime_error("Unknown refill_timing: " + std::string(s));
}

constexpr const char* zone_overflow_rule_name(ZoneOverflowRule v) noexcept {
    switch (v) {
        case ZoneOverflowRule::NONE: return "NONE";
        case ZoneOverflowRule::CLOCK_FLIP: return "CLOCK_FLIP";
        case ZoneOverflowRule::EXTRA_EVENT: return "EXTRA_EVENT";
        case ZoneOverflowRule::NEXT_CLEAR_SCAN: return "NEXT_CLEAR_SCAN";
    }
    return "NONE";
}
inline ZoneOverflowRule parse_zone_overflow_rule(std::string_view s) {
    if (s == "NONE") return ZoneOverflowRule::NONE;
    if (s == "CLOCK_FLIP") return ZoneOverflowRule::CLOCK_FLIP;
    if (s == "EXTRA_EVENT") return ZoneOverflowRule::EXTRA_EVENT;
    if (s == "NEXT_CLEAR_SCAN") return ZoneOverflowRule::NEXT_CLEAR_SCAN;
    throw std::runtime_error("Unknown zone_overflow_rule: " + std::string(s));
}

constexpr const char* clean_house_win_name(CleanHouseWin v) noexcept {
    switch (v) {
        case CleanHouseWin::NONE: return "NONE";
        case CleanHouseWin::NO_BLOCKED: return "NO_BLOCKED";
        case CleanHouseWin::MAX_1_BLOCKED: return "MAX_1_BLOCKED";
        case CleanHouseWin::MAX_2_BLOCKED: return "MAX_2_BLOCKED";
    }
    return "NONE";
}
inline CleanHouseWin parse_clean_house_win(std::string_view s) {
    if (s == "NONE") return CleanHouseWin::NONE;
    if (s == "NO_BLOCKED") return CleanHouseWin::NO_BLOCKED;
    if (s == "MAX_1_BLOCKED") return CleanHouseWin::MAX_1_BLOCKED;
    if (s == "MAX_2_BLOCKED") return CleanHouseWin::MAX_2_BLOCKED;
    throw std::runtime_error("Unknown clean_house_to_win: " + std::string(s));
}

constexpr const char* reshuffle_penalty_name(ReshufflePenalty v) noexcept {
    switch (v) {
        case ReshufflePenalty::NONE: return "NONE";
        case ReshufflePenalty::CLOCK_FLIP: return "CLOCK_FLIP";
        case ReshufflePenalty::BONUS_SLOWDOWN: return "BONUS_SLOWDOWN";
    }
    return "NONE";
}
inline ReshufflePenalty parse_reshuffle_penalty(std::string_view s) {
    if (s == "NONE") return ReshufflePenalty::NONE;
    if (s == "CLOCK_FLIP") return ReshufflePenalty::CLOCK_FLIP;
    if (s == "BONUS_SLOWDOWN") return ReshufflePenalty::BONUS_SLOWDOWN;
    throw std::runtime_error("Unknown reshuffle_penalty: " + std::string(s));
}

constexpr const char* priority_leftmost_rule_name(PriorityLeftmostRule v) noexcept {
    switch (v) {
        case PriorityLeftmostRule::NONE: return "NONE";
        case PriorityLeftmostRule::EOR_EXTRA_EVENT: return "EOR_EXTRA_EVENT";
        case PriorityLeftmostRule::EOR_CLOCK_FLIP: return "EOR_CLOCK_FLIP";
    }
    return "NONE";
}
inline PriorityLeftmostRule parse_priority_leftmost_rule(std::string_view s) {
    if (s == "NONE") return PriorityLeftmostRule::NONE;
    if (s == "EOR_EXTRA_EVENT") return PriorityLeftmostRule::EOR_EXTRA_EVENT;
    if (s == "EOR_CLOCK_FLIP") return PriorityLeftmostRule::EOR_CLOCK_FLIP;
    throw std::runtime_error("Unknown priority_leftmost_mission: " + std::string(s));
}

// Flat trivially-copyable POD RuleSet mirroring sim/rulesets.py RuleSet 1:1.
struct RuleSet {
    char name[48] = "v3_official";
    Difficulty difficulty = Difficulty::STANDARD;

    // Setup & Numeric Scaling
    uint8_t total_chores = 13;
    uint8_t chore_row_target = 4;
    RefillTiming refill_timing = RefillTiming::IMMEDIATE;
    uint8_t clock_length = 6;
    uint8_t starting_clutter_count = 2;
    uint8_t starting_clutter_slots[9] = {1, 7, 0, 0, 0, 0, 0, 0, 0};
    uint8_t starting_blocked_count = 0;
    uint8_t starting_blocked_slots[9] = {0, 0, 0, 0, 0, 0, 0, 0, 0};
    uint8_t setup_slowdown_flips = 0;
    uint8_t starting_toolbox_count = 2;
    uint8_t event_deck_tool_count = 4;
    uint8_t max_aviel_in_play = 3;
    int8_t toolbox_cap = -1;                 // -1 = None
    bool box_time_flies = false;
    int8_t helpers_start_together_slot = -1; // -1 = None

    // Threat & Pacing Mechanics
    bool zone_blocked_lockout = false;
    int8_t max_blocked_meltdown = -1;        // -1 = None
    ZoneOverflowRule zone_overflow_rule = ZoneOverflowRule::NONE;
    CleanHouseWin clean_house_to_win = CleanHouseWin::NONE;
    int8_t errand_carry_limit = -1;          // -1 = None
    int8_t event_draw_on_clock_remaining = -1; // -1 = None
    bool extra_event_on_mekimi_turn = false;
    int8_t end_of_round_blocked_tax_threshold = -1; // -1 = None
    ReshufflePenalty reshuffle_penalty = ReshufflePenalty::NONE;

    // Fun-Amplifying / Positive-Agency Mechanics
    bool telegraphed_next_event = false;
    PriorityLeftmostRule priority_leftmost_mission = PriorityLeftmostRule::NONE;

    // Unlock-Gated Minor Card Override (Tier 1)
    bool blocked_stops_movement = false;

    // Wave 5 Creative Rulebooks (Track A)
    bool balagan_spillover = false;
    bool one_more_thing = false;
    bool baton_pass = false;
    bool rush_hour_surge = false;
    bool double_or_nothing = false;

    // Iteration 3 Simple Track B Rules (Spare-Slot Wired)
    bool final_sprint_boost = false;
    bool buddy_tidy_free = false;

    // Wave 5 Family-Friendly Clean-House Rules (Spare-Slot Wired)
    bool calm_cleanup = false;

    void set_name(std::string_view n) noexcept {
        std::memset(name, 0, sizeof(name));
        size_t len = n.size() < sizeof(name) - 1 ? n.size() : sizeof(name) - 1;
        std::memcpy(name, n.data(), len);
    }

    void set_official_setup(Difficulty diff) noexcept {
        difficulty = diff;
        starting_blocked_count = 0;
        setup_slowdown_flips = 0;
        chore_row_target = 4;
        starting_toolbox_count = 2;
        event_deck_tool_count = 4;
        max_aviel_in_play = 3;
        if (diff == Difficulty::BEGINNER) {
            total_chores = 10;
            clock_length = 7;
            starting_clutter_count = 1;
            starting_clutter_slots[0] = 4;
            box_time_flies = true;
        } else if (diff == Difficulty::STANDARD) {
            total_chores = 13;
            clock_length = 6;
            starting_clutter_count = 2;
            starting_clutter_slots[0] = 1;
            starting_clutter_slots[1] = 7;
            box_time_flies = false;
        } else {
            total_chores = 15;
            clock_length = 6;
            starting_clutter_count = 2;
            starting_clutter_slots[0] = 1;
            starting_clutter_slots[1] = 7;
            box_time_flies = false;
        }
    }

    bool operator==(const RuleSet& o) const noexcept {
        if (difficulty != o.difficulty || total_chores != o.total_chores ||
            chore_row_target != o.chore_row_target || refill_timing != o.refill_timing ||
            clock_length != o.clock_length || starting_clutter_count != o.starting_clutter_count ||
            starting_blocked_count != o.starting_blocked_count ||
            setup_slowdown_flips != o.setup_slowdown_flips ||
            starting_toolbox_count != o.starting_toolbox_count ||
            event_deck_tool_count != o.event_deck_tool_count ||
            max_aviel_in_play != o.max_aviel_in_play || toolbox_cap != o.toolbox_cap ||
            box_time_flies != o.box_time_flies ||
            helpers_start_together_slot != o.helpers_start_together_slot ||
            zone_blocked_lockout != o.zone_blocked_lockout ||
            max_blocked_meltdown != o.max_blocked_meltdown ||
            zone_overflow_rule != o.zone_overflow_rule ||
            clean_house_to_win != o.clean_house_to_win ||
            errand_carry_limit != o.errand_carry_limit ||
            event_draw_on_clock_remaining != o.event_draw_on_clock_remaining ||
            extra_event_on_mekimi_turn != o.extra_event_on_mekimi_turn ||
            end_of_round_blocked_tax_threshold != o.end_of_round_blocked_tax_threshold ||
            reshuffle_penalty != o.reshuffle_penalty ||
            telegraphed_next_event != o.telegraphed_next_event ||
            priority_leftmost_mission != o.priority_leftmost_mission ||
            blocked_stops_movement != o.blocked_stops_movement ||
            balagan_spillover != o.balagan_spillover ||
            one_more_thing != o.one_more_thing ||
            baton_pass != o.baton_pass ||
            rush_hour_surge != o.rush_hour_surge ||
            double_or_nothing != o.double_or_nothing ||
            final_sprint_boost != o.final_sprint_boost ||
            buddy_tidy_free != o.buddy_tidy_free ||
            calm_cleanup != o.calm_cleanup) {
            return false;
        }
        for (uint8_t i = 0; i < starting_clutter_count; ++i) {
            if (starting_clutter_slots[i] != o.starting_clutter_slots[i]) return false;
        }
        for (uint8_t i = 0; i < starting_blocked_count; ++i) {
            if (starting_blocked_slots[i] != o.starting_blocked_slots[i]) return false;
        }
        return true;
    }

    void validate() const {
        if (name[0] == '\0') {
            throw std::runtime_error("RuleSet invalid: name must be non-empty");
        }
        if (total_chores < 4 || total_chores > 18) {
            throw std::runtime_error("RuleSet invalid: total_chores must be in [4, 18]");
        }
        if (chore_row_target < 1 || chore_row_target > total_chores) {
            throw std::runtime_error("RuleSet invalid: chore_row_target must be in [1, total_chores]");
        }
        if (clock_length < 2 || clock_length > 10) {
            throw std::runtime_error("RuleSet invalid: clock_length must be in [2, 10]");
        }
        if (starting_clutter_count > 9 || starting_blocked_count > 9) {
            throw std::runtime_error("RuleSet invalid: starting slot counts must be <= 9");
        }
        bool seen_clut[9]{};
        for (uint8_t i = 0; i < starting_clutter_count; ++i) {
            uint8_t sl = starting_clutter_slots[i];
            if (sl > 8) throw std::runtime_error("RuleSet invalid: clutter slot out of range [0, 8]");
            if (seen_clut[sl]) throw std::runtime_error("RuleSet invalid: duplicate clutter slot");
            seen_clut[sl] = true;
        }
        bool seen_blk[9]{};
        for (uint8_t i = 0; i < starting_blocked_count; ++i) {
            uint8_t sl = starting_blocked_slots[i];
            if (sl > 8) throw std::runtime_error("RuleSet invalid: blocked slot out of range [0, 8]");
            if (seen_blk[sl]) throw std::runtime_error("RuleSet invalid: duplicate blocked slot");
            if (seen_clut[sl]) throw std::runtime_error("RuleSet invalid: clutter and blocked slots overlap");
            seen_blk[sl] = true;
        }
        if (setup_slowdown_flips > 17) {
            throw std::runtime_error("RuleSet invalid: setup_slowdown_flips must be in [0, 17]");
        }
        if (max_aviel_in_play > 3) {
            throw std::runtime_error("RuleSet invalid: max_aviel_in_play must be in [0, 3]");
        }
        if (static_cast<int>(starting_toolbox_count) + static_cast<int>(event_deck_tool_count) >
            7 + static_cast<int>(max_aviel_in_play)) {
            throw std::runtime_error("RuleSet invalid: starting_toolbox_count + event_deck_tool_count > 7 + max_aviel_in_play");
        }
        if (toolbox_cap != -1 &&
            (toolbox_cap < 1 || toolbox_cap > 10 || starting_toolbox_count > static_cast<uint8_t>(toolbox_cap))) {
            throw std::runtime_error("RuleSet invalid: toolbox_cap must be null/-1 or in [max(1, starting_toolbox_count), 10]");
        }
        if (helpers_start_together_slot != -1 &&
            (helpers_start_together_slot < 0 || helpers_start_together_slot > 8)) {
            throw std::runtime_error("RuleSet invalid: helpers_start_together_slot must be null/-1 or in [0, 8]");
        }
        if (max_blocked_meltdown != -1 && (max_blocked_meltdown < 1 || max_blocked_meltdown > 9)) {
            throw std::runtime_error("RuleSet invalid: max_blocked_meltdown must be null/-1 or in [1, 9]");
        }
        if (errand_carry_limit != -1 && (errand_carry_limit < 1 || errand_carry_limit > 18)) {
            throw std::runtime_error("RuleSet invalid: errand_carry_limit must be null/-1 or in [1, 18]");
        }
        if (event_draw_on_clock_remaining != -1 &&
            (event_draw_on_clock_remaining < 0 || event_draw_on_clock_remaining > static_cast<int8_t>(clock_length))) {
            throw std::runtime_error("RuleSet invalid: event_draw_on_clock_remaining must be null/-1 or in [0, clock_length]");
        }
        if (end_of_round_blocked_tax_threshold != -1 &&
            (end_of_round_blocked_tax_threshold < 1 || end_of_round_blocked_tax_threshold > 9)) {
            throw std::runtime_error("RuleSet invalid: end_of_round_blocked_tax_threshold must be null/-1 or in [1, 9]");
        }
    }

    std::string to_json() const {
        auto opt_i8 = [](int8_t v) -> std::string {
            return (v == -1) ? "null" : std::to_string(static_cast<int>(v));
        };
        std::ostringstream oss;
        oss << "{"
            << "\"name\":" << json_escape(name)
            << ",\"difficulty\":" << json_escape(difficulty_name(difficulty))
            << ",\"total_chores\":" << static_cast<int>(total_chores)
            << ",\"chore_row_target\":" << static_cast<int>(chore_row_target)
            << ",\"refill_timing\":" << json_escape(refill_timing_name(refill_timing))
            << ",\"clock_length\":" << static_cast<int>(clock_length)
            << ",\"starting_clutter_slots\":[";
        for (uint8_t i = 0; i < starting_clutter_count; ++i) {
            if (i > 0) oss << ",";
            oss << static_cast<int>(starting_clutter_slots[i]);
        }
        oss << "],\"starting_blocked_slots\":[";
        for (uint8_t i = 0; i < starting_blocked_count; ++i) {
            if (i > 0) oss << ",";
            oss << static_cast<int>(starting_blocked_slots[i]);
        }
        oss << "]"
            << ",\"setup_slowdown_flips\":" << static_cast<int>(setup_slowdown_flips)
            << ",\"starting_toolbox_count\":" << static_cast<int>(starting_toolbox_count)
            << ",\"event_deck_tool_count\":" << static_cast<int>(event_deck_tool_count)
            << ",\"max_aviel_in_play\":" << static_cast<int>(max_aviel_in_play)
            << ",\"toolbox_cap\":" << opt_i8(toolbox_cap)
            << ",\"box_time_flies\":" << (box_time_flies ? "true" : "false")
            << ",\"helpers_start_together_slot\":" << opt_i8(helpers_start_together_slot)
            << ",\"zone_blocked_lockout\":" << (zone_blocked_lockout ? "true" : "false")
            << ",\"max_blocked_meltdown\":" << opt_i8(max_blocked_meltdown)
            << ",\"zone_overflow_rule\":" << json_escape(zone_overflow_rule_name(zone_overflow_rule))
            << ",\"clean_house_to_win\":" << json_escape(clean_house_win_name(clean_house_to_win))
            << ",\"errand_carry_limit\":" << opt_i8(errand_carry_limit)
            << ",\"event_draw_on_clock_remaining\":" << opt_i8(event_draw_on_clock_remaining)
            << ",\"extra_event_on_mekimi_turn\":" << (extra_event_on_mekimi_turn ? "true" : "false")
            << ",\"end_of_round_blocked_tax_threshold\":" << opt_i8(end_of_round_blocked_tax_threshold)
            << ",\"reshuffle_penalty\":" << json_escape(reshuffle_penalty_name(reshuffle_penalty))
            << ",\"telegraphed_next_event\":" << (telegraphed_next_event ? "true" : "false")
            << ",\"priority_leftmost_mission\":" << json_escape(priority_leftmost_rule_name(priority_leftmost_mission))
            << ",\"blocked_stops_movement\":" << (blocked_stops_movement ? "true" : "false")
            << ",\"balagan_spillover\":" << (balagan_spillover ? "true" : "false")
            << ",\"one_more_thing\":" << (one_more_thing ? "true" : "false")
            << ",\"baton_pass\":" << (baton_pass ? "true" : "false")
            << ",\"rush_hour_surge\":" << (rush_hour_surge ? "true" : "false")
            << ",\"double_or_nothing\":" << (double_or_nothing ? "true" : "false")
            << ",\"final_sprint_boost\":" << (final_sprint_boost ? "true" : "false")
            << ",\"buddy_tidy_free\":" << (buddy_tidy_free ? "true" : "false")
            << ",\"calm_cleanup\":" << (calm_cleanup ? "true" : "false")
            << "}";
        return oss.str();
    }

    static RuleSet from_json(const JsonValue& j) {
        if (!j.is_object()) {
            throw std::runtime_error("RuleSet JSON must be an object");
        }
        auto parse_u8 = [](const JsonValue& v, const char* field, int lo, int hi) -> uint8_t {
            int64_t x = v.as_strict_i64();
            if (x < lo || x > hi) {
                throw std::runtime_error(std::string("RuleSet field out of bounds: ") + field);
            }
            return static_cast<uint8_t>(x);
        };
        auto parse_opt_i8 = [](const JsonValue& v, const char* field, int lo, int hi) -> int8_t {
            if (v.is_null()) return -1;
            int64_t x = v.as_strict_i64();
            if (x == -1) return -1;
            if (x < lo || x > hi) {
                throw std::runtime_error(std::string("RuleSet field out of bounds: ") + field);
            }
            return static_cast<int8_t>(x);
        };

        RuleSet rs;
        // Validate all keys against exact 36-key whitelist first
        for (const auto& [k, v] : j.as_object()) {
            (void)v;
            if (k != "name" && k != "difficulty" && k != "total_chores" &&
                k != "chore_row_target" && k != "refill_timing" && k != "clock_length" &&
                k != "starting_clutter_slots" && k != "starting_blocked_slots" &&
                k != "setup_slowdown_flips" && k != "starting_toolbox_count" &&
                k != "event_deck_tool_count" && k != "max_aviel_in_play" &&
                k != "toolbox_cap" && k != "box_time_flies" &&
                k != "helpers_start_together_slot" && k != "zone_blocked_lockout" &&
                k != "max_blocked_meltdown" && k != "zone_overflow_rule" &&
                k != "clean_house_to_win" && k != "errand_carry_limit" &&
                k != "event_draw_on_clock_remaining" && k != "extra_event_on_mekimi_turn" &&
                k != "end_of_round_blocked_tax_threshold" && k != "reshuffle_penalty" &&
                k != "telegraphed_next_event" && k != "priority_leftmost_mission" &&
                k != "blocked_stops_movement" && k != "balagan_spillover" &&
                k != "one_more_thing" && k != "baton_pass" &&
                k != "rush_hour_surge" && k != "double_or_nothing" &&
                k != "final_sprint_boost" && k != "buddy_tidy_free" &&
                k != "calm_cleanup") {
                throw std::runtime_error("Unknown RuleSet key: " + k);
            }
        }

        // Apply preset difficulty first so explicit fields override preset defaults.
        if (j.has("difficulty")) {
            rs.set_official_setup(parse_difficulty(j.at("difficulty").as_string()));
        }
        if (j.has("name")) {
            const std::string& nm = j.at("name").as_string();
            if (nm.empty()) throw std::runtime_error("RuleSet invalid: name must be non-empty");
            rs.set_name(nm);
        }
        if (j.has("total_chores")) rs.total_chores = parse_u8(j.at("total_chores"), "total_chores", 4, 18);
        if (j.has("chore_row_target")) rs.chore_row_target = parse_u8(j.at("chore_row_target"), "chore_row_target", 1, 18);
        if (j.has("refill_timing")) rs.refill_timing = parse_refill_timing(j.at("refill_timing").as_string());
        if (j.has("clock_length")) rs.clock_length = parse_u8(j.at("clock_length"), "clock_length", 2, 10);
        if (j.has("starting_clutter_slots")) {
            const auto& arr = j.at("starting_clutter_slots").as_array();
            if (arr.size() > 9) throw std::runtime_error("RuleSet invalid: starting_clutter_slots length > 9");
            rs.starting_clutter_count = static_cast<uint8_t>(arr.size());
            for (size_t i = 0; i < arr.size(); ++i) {
                rs.starting_clutter_slots[i] = parse_u8(arr[i], "starting_clutter_slots[]", 0, 8);
            }
        }
        if (j.has("starting_blocked_slots")) {
            const auto& arr = j.at("starting_blocked_slots").as_array();
            if (arr.size() > 9) throw std::runtime_error("RuleSet invalid: starting_blocked_slots length > 9");
            rs.starting_blocked_count = static_cast<uint8_t>(arr.size());
            for (size_t i = 0; i < arr.size(); ++i) {
                rs.starting_blocked_slots[i] = parse_u8(arr[i], "starting_blocked_slots[]", 0, 8);
            }
        }
        if (j.has("setup_slowdown_flips")) rs.setup_slowdown_flips = parse_u8(j.at("setup_slowdown_flips"), "setup_slowdown_flips", 0, 17);
        if (j.has("starting_toolbox_count")) rs.starting_toolbox_count = parse_u8(j.at("starting_toolbox_count"), "starting_toolbox_count", 0, 10);
        if (j.has("event_deck_tool_count")) rs.event_deck_tool_count = parse_u8(j.at("event_deck_tool_count"), "event_deck_tool_count", 0, 10);
        if (j.has("max_aviel_in_play")) rs.max_aviel_in_play = parse_u8(j.at("max_aviel_in_play"), "max_aviel_in_play", 0, 3);
        if (j.has("toolbox_cap")) rs.toolbox_cap = parse_opt_i8(j.at("toolbox_cap"), "toolbox_cap", 1, 10);
        if (j.has("box_time_flies")) rs.box_time_flies = j.at("box_time_flies").as_bool();
        if (j.has("helpers_start_together_slot")) {
            rs.helpers_start_together_slot = parse_opt_i8(j.at("helpers_start_together_slot"), "helpers_start_together_slot", 0, 8);
        }
        if (j.has("zone_blocked_lockout")) rs.zone_blocked_lockout = j.at("zone_blocked_lockout").as_bool();
        if (j.has("max_blocked_meltdown")) {
            rs.max_blocked_meltdown = parse_opt_i8(j.at("max_blocked_meltdown"), "max_blocked_meltdown", 1, 9);
        }
        if (j.has("zone_overflow_rule")) rs.zone_overflow_rule = parse_zone_overflow_rule(j.at("zone_overflow_rule").as_string());
        if (j.has("clean_house_to_win")) rs.clean_house_to_win = parse_clean_house_win(j.at("clean_house_to_win").as_string());
        if (j.has("errand_carry_limit")) {
            rs.errand_carry_limit = parse_opt_i8(j.at("errand_carry_limit"), "errand_carry_limit", 1, 18);
        }
        if (j.has("event_draw_on_clock_remaining")) {
            rs.event_draw_on_clock_remaining = parse_opt_i8(j.at("event_draw_on_clock_remaining"), "event_draw_on_clock_remaining", 0, 10);
        }
        if (j.has("extra_event_on_mekimi_turn")) rs.extra_event_on_mekimi_turn = j.at("extra_event_on_mekimi_turn").as_bool();
        if (j.has("end_of_round_blocked_tax_threshold")) {
            rs.end_of_round_blocked_tax_threshold = parse_opt_i8(j.at("end_of_round_blocked_tax_threshold"), "end_of_round_blocked_tax_threshold", 1, 9);
        }
        if (j.has("reshuffle_penalty")) rs.reshuffle_penalty = parse_reshuffle_penalty(j.at("reshuffle_penalty").as_string());
        if (j.has("telegraphed_next_event")) rs.telegraphed_next_event = j.at("telegraphed_next_event").as_bool();
        if (j.has("priority_leftmost_mission")) {
            rs.priority_leftmost_mission = parse_priority_leftmost_rule(j.at("priority_leftmost_mission").as_string());
        }
        if (j.has("blocked_stops_movement")) rs.blocked_stops_movement = j.at("blocked_stops_movement").as_bool();
        if (j.has("balagan_spillover")) rs.balagan_spillover = j.at("balagan_spillover").as_bool();
        if (j.has("one_more_thing")) rs.one_more_thing = j.at("one_more_thing").as_bool();
        if (j.has("baton_pass")) rs.baton_pass = j.at("baton_pass").as_bool();
        if (j.has("rush_hour_surge")) rs.rush_hour_surge = j.at("rush_hour_surge").as_bool();
        if (j.has("double_or_nothing")) rs.double_or_nothing = j.at("double_or_nothing").as_bool();
        if (j.has("final_sprint_boost")) rs.final_sprint_boost = j.at("final_sprint_boost").as_bool();
        if (j.has("buddy_tidy_free")) rs.buddy_tidy_free = j.at("buddy_tidy_free").as_bool();
        if (j.has("calm_cleanup")) rs.calm_cleanup = j.at("calm_cleanup").as_bool();
        rs.validate();
        return rs;
    }
};

inline RuleSet load_ruleset_json_file(const std::string& path) {
    std::ifstream ifs(path);
    if (!ifs) throw std::runtime_error("Cannot open ruleset JSON file: " + path);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    JsonValue j = parse_json(oss.str());
    return RuleSet::from_json(j);
}

// All registered rulesets mirroring sim/rulesets.py RULESET_REGISTRY
inline RuleSet get_ruleset(std::string_view name, Difficulty diff = Difficulty::STANDARD) {
    RuleSet rs;
    rs.set_name(name);
    rs.set_official_setup(diff);

    if (name == "v3_official") {
        return rs;
    }
    if (name == "crunch_balagan_tax_printed") {
        rs.event_draw_on_clock_remaining = 2;
        rs.end_of_round_blocked_tax_threshold = 3;
        return rs;
    }
    if (name == "crunch_balagan_tax") {
        rs.event_draw_on_clock_remaining = 2;
        rs.end_of_round_blocked_tax_threshold = 3;
        rs.clock_length = (diff == Difficulty::BEGINNER) ? 8 : 7;
        return rs;
    }
    if (name == "balagan_tax_1rule") {
        rs.end_of_round_blocked_tax_threshold = 3;
        return rs;
    }
    if (name == "zone_lockout_1rule") {
        rs.zone_blocked_lockout = true;
        return rs;
    }
    if (name == "forecast_balagan_tax") {
        rs.end_of_round_blocked_tax_threshold = 3;
        rs.telegraphed_next_event = true;
        return rs;
    }
    if (name == "forecast_lockout_tax") {
        rs.zone_blocked_lockout = true;
        rs.end_of_round_blocked_tax_threshold = 3;
        rs.telegraphed_next_event = true;
        return rs;
    }
    if (name == "forecast_zone_lockout") {
        rs.zone_blocked_lockout = true;
        rs.telegraphed_next_event = true;
        if (diff == Difficulty::STANDARD) rs.total_chores = 12;
        else if (diff == Difficulty::HARD) rs.total_chores = 14;
        return rs;
    }
    if (name == "forecast_zone_lockout_v2") {
        rs.zone_blocked_lockout = true;
        rs.telegraphed_next_event = true;
        if (diff == Difficulty::BEGINNER) rs.clock_length = 8;
        else if (diff == Difficulty::STANDARD) rs.total_chores = 14;
        return rs;
    }
    if (name == "shabbat_ready_house") {
        rs.zone_overflow_rule = ZoneOverflowRule::NEXT_CLEAR_SCAN;
        rs.clean_house_to_win = CleanHouseWin::NO_BLOCKED;
        rs.errand_carry_limit = 1;
        rs.clock_length = (diff == Difficulty::BEGINNER) ? 8 : 7;
        return rs;
    }
    if (name == "priority_friday_rush") {
        rs.zone_overflow_rule = ZoneOverflowRule::CLOCK_FLIP;
        rs.event_draw_on_clock_remaining = 2;
        rs.priority_leftmost_mission = PriorityLeftmostRule::EOR_CLOCK_FLIP;
        return rs;
    }
    if (name == "balagan_sunset_tax") {
        rs.end_of_round_blocked_tax_threshold = 3;
        rs.chore_row_target = 3;
        rs.clock_length = (diff == Difficulty::BEGINNER) ? 8 : 7;
        return rs;
    }
    // New crisp candidate House Rulesets for Milestone 4 exploration:
    if (name == "crunch_balagan_tax_14m") {
        rs.event_draw_on_clock_remaining = 2;
        rs.end_of_round_blocked_tax_threshold = 3;
        if (diff == Difficulty::STANDARD) rs.total_chores = 14;
        else if (diff == Difficulty::HARD) rs.total_chores = 16;
        return rs;
    }
    if (name == "crunch_tax2_printed") {
        rs.event_draw_on_clock_remaining = 2;
        rs.end_of_round_blocked_tax_threshold = 2;
        return rs;
    }
    if (name == "zone_lockout_crunch_printed") {
        rs.zone_blocked_lockout = true;
        rs.event_draw_on_clock_remaining = 2;
        return rs;
    }
    if (name == "zone_lockout_crunch_beg8") {
        rs.zone_blocked_lockout = true;
        rs.event_draw_on_clock_remaining = 2;
        if (diff == Difficulty::BEGINNER) rs.total_chores = 8;
        return rs;
    }
    if (name == "zone_lockout_tax3_printed") {
        rs.zone_blocked_lockout = true;
        rs.end_of_round_blocked_tax_threshold = 3;
        return rs;
    }
    if (name == "zone_lockout_tax3_crunch_printed") {
        rs.zone_blocked_lockout = true;
        rs.end_of_round_blocked_tax_threshold = 3;
        rs.event_draw_on_clock_remaining = 2;
        return rs;
    }
    if (name == "mekimi_double_tax3_printed") {
        rs.extra_event_on_mekimi_turn = true;
        rs.end_of_round_blocked_tax_threshold = 3;
        return rs;
    }
    if (name == "crunch3_tax3_printed") {
        rs.event_draw_on_clock_remaining = 3;
        rs.end_of_round_blocked_tax_threshold = 3;
        return rs;
    }
    if (name == "tax2_printed") {
        rs.end_of_round_blocked_tax_threshold = 2;
        return rs;
    }
    // Wave 5 Creative Rulebooks (Track A)
    if (name == "balagan_spillover") {
        rs.balagan_spillover = true;
        return rs;
    }
    if (name == "one_more_thing") {
        rs.one_more_thing = true;
        return rs;
    }
    if (name == "baton_pass") {
        rs.baton_pass = true;
        return rs;
    }
    if (name == "rush_hour_surge") {
        rs.rush_hour_surge = true;
        return rs;
    }
    if (name == "double_or_nothing") {
        rs.double_or_nothing = true;
        rs.total_chores = static_cast<uint8_t>(rs.total_chores + 2);
        return rs;
    }
    if (name == "rush_hour_surge_14m") {
        rs.rush_hour_surge = true;
        if (diff == Difficulty::STANDARD) rs.total_chores = 14;
        else if (diff == Difficulty::HARD) rs.total_chores = 16;
        return rs;
    }
    if (name == "balagan_spillover_14m") {
        rs.balagan_spillover = true;
        if (diff == Difficulty::STANDARD) rs.total_chores = 14;
        else if (diff == Difficulty::HARD) rs.total_chores = 16;
        return rs;
    }
    if (name == "double_or_nothing_16m") {
        rs.double_or_nothing = true;
        if (diff == Difficulty::BEGINNER) rs.total_chores = 12;
        else if (diff == Difficulty::STANDARD) rs.total_chores = 16;
        else rs.total_chores = 18;
        return rs;
    }
    // Wave 7 Optimization Presets for Balagan Sunset Tax + Friday Crunch
    if (name == "crunch2_tax3_7c") {
        rs.event_draw_on_clock_remaining = 2;
        rs.end_of_round_blocked_tax_threshold = 3;
        rs.clock_length = 7;
        if (diff == Difficulty::BEGINNER) rs.total_chores = 9;
        else if (diff == Difficulty::STANDARD) rs.total_chores = 16;
        else rs.total_chores = 18;
        return rs;
    }
    if (name == "crunch3_tax4_6c") {
        rs.event_draw_on_clock_remaining = 3;
        rs.end_of_round_blocked_tax_threshold = 4;
        if (diff == Difficulty::BEGINNER) rs.total_chores = 9;
        else if (diff == Difficulty::STANDARD) rs.total_chores = 14;
        else rs.total_chores = 16;
        return rs;
    }
    if (name == "crunch2_tax4_6c") {
        rs.event_draw_on_clock_remaining = 2;
        rs.end_of_round_blocked_tax_threshold = 4;
        if (diff == Difficulty::BEGINNER) rs.total_chores = 9;
        else if (diff == Difficulty::STANDARD) rs.total_chores = 14;
        else rs.total_chores = 16;
        return rs;
    }
    if (name == "crunch3_only_final") {
        rs.event_draw_on_clock_remaining = 3;
        if (diff == Difficulty::BEGINNER) rs.total_chores = 10;
        else if (diff == Difficulty::STANDARD) rs.total_chores = 15;
        else rs.total_chores = 17;
        return rs;
    }
    if (name == "crunch3_only_6c") {
        rs.event_draw_on_clock_remaining = 3;
        if (diff == Difficulty::BEGINNER) rs.total_chores = 10;
        else if (diff == Difficulty::STANDARD) rs.total_chores = 14;
        else rs.total_chores = 16;
        return rs;
    }
    if (name == "crunch2_only_6c") {
        rs.event_draw_on_clock_remaining = 2;
        if (diff == Difficulty::BEGINNER) rs.total_chores = 10;
        else if (diff == Difficulty::STANDARD) rs.total_chores = 14;
        else rs.total_chores = 16;
        return rs;
    }
    if (name == "tax3_only_6c") {
        rs.end_of_round_blocked_tax_threshold = 3;
        if (diff == Difficulty::BEGINNER) rs.total_chores = 9;
        else if (diff == Difficulty::STANDARD) rs.total_chores = 14;
        else rs.total_chores = 16;
        return rs;
    }
    throw std::runtime_error("Unknown ruleset: " + std::string(name));
}

}  // namespace shabbat
