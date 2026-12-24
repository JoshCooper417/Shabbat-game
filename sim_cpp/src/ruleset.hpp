#pragma once

#include <cstdint>
#include <cstring>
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
enum class CleanHouseWin : uint8_t { NONE = 0, NO_BLOCKED = 1, MAX_1_BLOCKED = 2 };
enum class ReshufflePenalty : uint8_t { NONE = 0, CLOCK_FLIP = 1, BONUS_SLOWDOWN = 2 };
enum class PriorityLeftmostRule : uint8_t { NONE = 0, EOR_EXTRA_EVENT = 1, EOR_CLOCK_FLIP = 2 };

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
            double_or_nothing != o.double_or_nothing) {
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

    static RuleSet from_json(const JsonValue& j) {
        RuleSet rs;
        if (j.has("name") && j.at("name").is_string()) rs.set_name(j.at("name").as_string());
        if (j.has("difficulty") && j.at("difficulty").is_string()) {
            rs.set_official_setup(parse_difficulty(j.at("difficulty").as_string()));
        }
        if (j.has("total_chores")) rs.total_chores = static_cast<uint8_t>(j.at("total_chores").as_int());
        if (j.has("chore_row_target")) rs.chore_row_target = static_cast<uint8_t>(j.at("chore_row_target").as_int());
        if (j.has("refill_timing")) {
            const auto& s = j.at("refill_timing").as_string();
            rs.refill_timing = (s == "END_OF_TURN") ? RefillTiming::END_OF_TURN : RefillTiming::IMMEDIATE;
        }
        if (j.has("clock_length")) rs.clock_length = static_cast<uint8_t>(j.at("clock_length").as_int());
        if (j.has("starting_clutter_slots")) {
            const auto& arr = j.at("starting_clutter_slots").as_array();
            rs.starting_clutter_count = static_cast<uint8_t>(arr.size());
            for (size_t i = 0; i < arr.size() && i < 9; ++i) {
                rs.starting_clutter_slots[i] = static_cast<uint8_t>(arr[i].as_int());
            }
        }
        if (j.has("starting_blocked_slots")) {
            const auto& arr = j.at("starting_blocked_slots").as_array();
            rs.starting_blocked_count = static_cast<uint8_t>(arr.size());
            for (size_t i = 0; i < arr.size() && i < 9; ++i) {
                rs.starting_blocked_slots[i] = static_cast<uint8_t>(arr[i].as_int());
            }
        }
        if (j.has("setup_slowdown_flips")) rs.setup_slowdown_flips = static_cast<uint8_t>(j.at("setup_slowdown_flips").as_int());
        if (j.has("starting_toolbox_count")) rs.starting_toolbox_count = static_cast<uint8_t>(j.at("starting_toolbox_count").as_int());
        if (j.has("event_deck_tool_count")) rs.event_deck_tool_count = static_cast<uint8_t>(j.at("event_deck_tool_count").as_int());
        if (j.has("max_aviel_in_play")) rs.max_aviel_in_play = static_cast<uint8_t>(j.at("max_aviel_in_play").as_int());
        if (j.has("toolbox_cap")) rs.toolbox_cap = j.at("toolbox_cap").is_null() ? -1 : static_cast<int8_t>(j.at("toolbox_cap").as_int());
        if (j.has("box_time_flies")) rs.box_time_flies = j.at("box_time_flies").as_bool();
        if (j.has("helpers_start_together_slot")) {
            rs.helpers_start_together_slot = j.at("helpers_start_together_slot").is_null()
                ? -1
                : static_cast<int8_t>(j.at("helpers_start_together_slot").as_int());
        }
        if (j.has("zone_blocked_lockout")) rs.zone_blocked_lockout = j.at("zone_blocked_lockout").as_bool();
        if (j.has("max_blocked_meltdown")) {
            rs.max_blocked_meltdown = j.at("max_blocked_meltdown").is_null()
                ? -1
                : static_cast<int8_t>(j.at("max_blocked_meltdown").as_int());
        }
        if (j.has("zone_overflow_rule")) {
            const auto& s = j.at("zone_overflow_rule").as_string();
            if (s == "CLOCK_FLIP") rs.zone_overflow_rule = ZoneOverflowRule::CLOCK_FLIP;
            else if (s == "EXTRA_EVENT") rs.zone_overflow_rule = ZoneOverflowRule::EXTRA_EVENT;
            else if (s == "NEXT_CLEAR_SCAN") rs.zone_overflow_rule = ZoneOverflowRule::NEXT_CLEAR_SCAN;
            else rs.zone_overflow_rule = ZoneOverflowRule::NONE;
        }
        if (j.has("clean_house_to_win")) {
            const auto& s = j.at("clean_house_to_win").as_string();
            if (s == "NO_BLOCKED") rs.clean_house_to_win = CleanHouseWin::NO_BLOCKED;
            else if (s == "MAX_1_BLOCKED") rs.clean_house_to_win = CleanHouseWin::MAX_1_BLOCKED;
            else rs.clean_house_to_win = CleanHouseWin::NONE;
        }
        if (j.has("errand_carry_limit")) {
            rs.errand_carry_limit = j.at("errand_carry_limit").is_null()
                ? -1
                : static_cast<int8_t>(j.at("errand_carry_limit").as_int());
        }
        if (j.has("event_draw_on_clock_remaining")) {
            rs.event_draw_on_clock_remaining = j.at("event_draw_on_clock_remaining").is_null()
                ? -1
                : static_cast<int8_t>(j.at("event_draw_on_clock_remaining").as_int());
        }
        if (j.has("extra_event_on_mekimi_turn")) rs.extra_event_on_mekimi_turn = j.at("extra_event_on_mekimi_turn").as_bool();
        if (j.has("end_of_round_blocked_tax_threshold")) {
            rs.end_of_round_blocked_tax_threshold = j.at("end_of_round_blocked_tax_threshold").is_null()
                ? -1
                : static_cast<int8_t>(j.at("end_of_round_blocked_tax_threshold").as_int());
        }
        if (j.has("reshuffle_penalty")) {
            const auto& s = j.at("reshuffle_penalty").as_string();
            if (s == "CLOCK_FLIP") rs.reshuffle_penalty = ReshufflePenalty::CLOCK_FLIP;
            else if (s == "BONUS_SLOWDOWN") rs.reshuffle_penalty = ReshufflePenalty::BONUS_SLOWDOWN;
            else rs.reshuffle_penalty = ReshufflePenalty::NONE;
        }
        if (j.has("telegraphed_next_event")) rs.telegraphed_next_event = j.at("telegraphed_next_event").as_bool();
        if (j.has("priority_leftmost_mission")) {
            const auto& s = j.at("priority_leftmost_mission").as_string();
            if (s == "EOR_CLOCK_FLIP") rs.priority_leftmost_mission = PriorityLeftmostRule::EOR_CLOCK_FLIP;
            else if (s == "EOR_EXTRA_EVENT") rs.priority_leftmost_mission = PriorityLeftmostRule::EOR_EXTRA_EVENT;
            else rs.priority_leftmost_mission = PriorityLeftmostRule::NONE;
        }
        if (j.has("blocked_stops_movement")) rs.blocked_stops_movement = j.at("blocked_stops_movement").as_bool();
        if (j.has("balagan_spillover")) rs.balagan_spillover = j.at("balagan_spillover").as_bool();
        if (j.has("one_more_thing")) rs.one_more_thing = j.at("one_more_thing").as_bool();
        if (j.has("baton_pass")) rs.baton_pass = j.at("baton_pass").as_bool();
        if (j.has("rush_hour_surge")) rs.rush_hour_surge = j.at("rush_hour_surge").as_bool();
        if (j.has("double_or_nothing")) rs.double_or_nothing = j.at("double_or_nothing").as_bool();
        return rs;
    }
};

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
