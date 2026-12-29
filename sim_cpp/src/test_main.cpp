#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "baseline_policies.hpp"
#include "canonical_actions.hpp"
#include "cards.hpp"
#include "determinizer.hpp"
#include "engine.hpp"
#include "expectimax.hpp"
#include "features.hpp"
#include "ismcts.hpp"
#include "json_min.hpp"
#include "nn.hpp"
#include "observable_state.hpp"
#include "oracle.hpp"
#include "sha256_min.hpp"
#include "prng.hpp"
#include "ruleset.hpp"
#include "trainer.hpp"

#include <set>
#include <unordered_set>

using namespace shabbat;

namespace {

std::string read_file(const std::string& path) {
    std::ifstream ifs(path);
    if (!ifs) throw std::runtime_error("Cannot open file: " + path);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

void require(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "FAIL: " << msg << "\n";
        std::exit(1);
    }
}

void assert_state_matches_golden(
    const BoardContext& ctx,
    const GameState& s,
    const EventTrace& last_ev,
    const JsonValue& exp,
    const std::string& label) {
    std::string err;
    require(verify_72_cards(ctx, s, &err), label + " 72-card check: " + err);

    require(static_cast<int>(s.seed) == exp.at("seed").as_int(), label + " seed");
    require(std::string(difficulty_name(ctx.ruleset.difficulty)) == exp.at("difficulty").as_string(), label + " difficulty");
    require(static_cast<int>(s.round_num) == exp.at("round").as_int(), label + " round");
    require(static_cast<int>(s.turn_in_round) == exp.at("turnInRound").as_int(), label + " turnInRound");
    require(static_cast<int>(s.total_turns) == exp.at("totalTurns").as_int(), label + " totalTurns");
    require(std::string(SEAT_ORDER[s.active_helper]) == exp.at("activeHelperId").as_string(), label + " activeHelperId");
    require(static_cast<int>(s.actions_remaining) == exp.at("actionsRemaining").as_int(), label + " actionsRemaining");
    require(s.mommy_free_errand_used == exp.at("mommyFreeErrandUsed").as_bool(), label + " mommyFreeErrandUsed");
    require(std::string(phase_name(s.phase)) == exp.at("phase").as_string(), label + " phase");

    // Rooms
    const auto& exp_rooms = exp.at("rooms").as_array();
    require(exp_rooms.size() == 9, label + " rooms.size");
    for (int i = 0; i < 9; ++i) {
        require(exp_rooms[i].at("slotIndex").as_int() == i, label + " room slotIndex");
        require(exp_rooms[i].at("cardId").as_string() == ROOM_IDS[ctx.room_ids[i]], label + " room cardId");
        require(exp_rooms[i].at("zone").as_string() == ZONE_IDS[ctx.room_zones[i]], label + " room zone");
        require(exp_rooms[i].at("state").as_string() == ROOM_STATE_NAMES[get_room_state(s.rooms_mask, static_cast<uint8_t>(i))], label + " room state");
    }

    // Boxed rooms
    const auto& exp_br = exp.at("boxedRooms").as_array();
    require(exp_br.size() == s.boxed_rooms.sz, label + " boxedRooms size");
    for (size_t i = 0; i < exp_br.size(); ++i) {
        require(exp_br[i].as_string() == ROOM_IDS[s.boxed_rooms[static_cast<uint8_t>(i)]], label + " boxedRooms");
    }

    // Helpers
    const auto& exp_helpers = exp.at("helpers");
    for (int h = 0; h < 4; ++h) {
        const auto& eh = exp_helpers.at(SEAT_ORDER[h]);
        require(eh.at("slotIndex").as_int() == static_cast<int>(s.helper_pos[h]), label + " helper pos");
        const auto& ce = eh.at("carriedErrands").as_array();
        require(ce.size() == s.carried_errands[h].sz, label + " carriedErrands size");
        for (size_t i = 0; i < ce.size(); ++i) {
            require(ce[i].as_string() == CHORE_IDS[s.carried_errands[h][static_cast<uint8_t>(i)]], label + " carriedErrands");
        }
    }

    auto check_chore_vec = [&](const char* key, const SmallVec<uint8_t, 18>& v) {
        const auto& arr = exp.at(key).as_array();
        require(arr.size() == v.sz, label + " " + key + " size");
        for (size_t i = 0; i < arr.size(); ++i) {
            require(arr[i].as_string() == CHORE_IDS[v[static_cast<uint8_t>(i)]], label + " " + key);
        }
    };
    check_chore_vec("choreRow", s.chore_row);
    check_chore_vec("choreDeck", s.chore_deck);
    check_chore_vec("doneChores", s.done_chores);
    check_chore_vec("boxedChores", s.boxed_chores);

    // Clock
    const auto& exp_clock = exp.at("clockRow").as_array();
    require(exp_clock.size() == s.clock_row.sz, label + " clockRow size");
    require(exp.at("clockRowLength").as_int() == static_cast<int>(s.clock_row.sz), label + " clockRowLength");
    for (size_t i = 0; i < exp_clock.size(); ++i) {
        uint8_t cid = s.clock_row[static_cast<uint8_t>(i)];
        require(exp_clock[i].at("id").as_string() == CLOCK_IDS[cid], label + " clock id");
        require(exp_clock[i].at("isShabbatBegins").as_bool() == clock_is_shabbat_begins(cid), label + " clock isShabbatBegins");
        require(exp_clock[i].at("flipped").as_bool() == (static_cast<uint8_t>(i) < s.clock_flipped_count), label + " clock flipped");
    }
    const auto& exp_bc = exp.at("boxedClockCards").as_array();
    require(exp_bc.size() == s.boxed_clock_cards.sz, label + " boxedClockCards size");
    for (size_t i = 0; i < exp_bc.size(); ++i) {
        require(exp_bc[i].as_string() == CLOCK_IDS[s.boxed_clock_cards[static_cast<uint8_t>(i)]], label + " boxedClockCards");
    }

    auto check_tool_vec = [&](const char* key, const auto& v) {
        const auto& arr = exp.at(key).as_array();
        require(arr.size() == v.sz, label + " " + key + " size");
        for (size_t i = 0; i < arr.size(); ++i) {
            require(arr[i].as_string() == TOOL_IDS[v[static_cast<uint8_t>(i)]], label + " " + key);
        }
    };
    check_tool_vec("clockShields", s.clock_shields);
    check_tool_vec("boxedTools", s.boxed_tools);
    check_tool_vec("readyTools", s.ready_tools);

    auto check_event_vec = [&](const char* key, const SmallVec<uint8_t, 28>& v) {
        const auto& arr = exp.at(key).as_array();
        require(arr.size() == v.sz, label + " " + key + " size");
        for (size_t i = 0; i < arr.size(); ++i) {
            uint8_t ec = v[static_cast<uint8_t>(i)];
            require(arr[i].at("category").as_string() == event_card_category(ec), label + " " + key + " cat");
            require(arr[i].at("cardId").as_string() == event_card_id(ec), label + " " + key + " id");
        }
    };
    check_event_vec("eventDeck", s.event_deck);
    check_event_vec("eventDiscard", s.event_discard);

    const auto& exp_bs = exp.at("boxedSlowDowns").as_array();
    require(exp_bs.size() == s.boxed_slow_downs.sz, label + " boxedSlowDowns size");
    for (size_t i = 0; i < exp_bs.size(); ++i) {
        require(exp_bs[i].as_string() == SLOW_IDS[s.boxed_slow_downs[static_cast<uint8_t>(i)]], label + " boxedSlowDowns");
    }

    // lastEvent parity
    const auto& exp_le = exp.at("lastEvent");
    if (exp_le.is_null()) {
        require(!last_ev.valid, label + " expected null lastEvent");
    } else {
        require(last_ev.valid, label + " expected non-null lastEvent");
        const auto& dc = exp_le.at("drawnCard");
        if (dc.is_null()) {
            require(last_ev.drawn_card < 0, label + " lastEvent drawnCard null");
        } else {
            require(last_ev.drawn_card >= 0, label + " lastEvent drawnCard non-null");
            uint8_t ec = static_cast<uint8_t>(last_ev.drawn_card);
            require(dc.at("category").as_string() == event_card_category(ec), label + " lastEvent cat");
            require(dc.at("cardId").as_string() == event_card_id(ec), label + " lastEvent id");
        }
        require(exp_le.at("reshuffledDiscard").as_bool() == last_ev.reshuffled_discard, label + " lastEvent reshuffled");
        const auto& nk = exp_le.at("noteKinds").as_array();
        require(nk.size() == last_ev.note_kinds.sz, label + " lastEvent noteKinds size");
        for (size_t i = 0; i < nk.size(); ++i) {
            require(nk[i].as_string() == note_kind_name(last_ev.note_kinds[static_cast<uint8_t>(i)]), label + " lastEvent noteKind");
        }
        const auto& hl = exp_le.at("highlightedSlots").as_array();
        require(hl.size() == last_ev.highlighted_slots.sz, label + " lastEvent highlightedSlots size");
        for (size_t i = 0; i < hl.size(); ++i) {
            require(hl[i].as_int() == static_cast<int>(last_ev.highlighted_slots[static_cast<uint8_t>(i)]), label + " lastEvent hl");
        }
    }
}

void execute_golden_command(
    const BoardContext& ctx,
    GameState& s,
    EventTrace& last_ev,
    const JsonValue& cmd,
    const std::string& label) {
    const std::string& kind = cmd.at("kind").as_string();
    if (kind == "MOVE") {
        require(apply_move(ctx, s, static_cast<uint8_t>(cmd.at("targetSlot").as_int())), label + " MOVE failed");
        return;
    }
    if (kind == "ACTION") {
        require(apply_action_by_id(ctx, s, cmd.at("actionId").as_string()), label + " ACTION failed");
        return;
    }
    if (kind == "USE_ICE_COFFEE") {
        const auto& slots_j = cmd.at("slots").as_array();
        uint8_t slots[2];
        for (size_t i = 0; i < slots_j.size(); ++i) slots[i] = static_cast<uint8_t>(slots_j[i].as_int());
        int tid = find_tool_idx(cmd.at("toolId").as_string());
        require(tid >= 0, label + " bad toolId");

        // Verify BOTH atomic wrapper and substep path produce bit-for-bit identical GameState
        GameState via_sub = s;
        require(apply_action_by_id(ctx, via_sub, cmd.at("actionId").as_string()), label + " substep begin IC");
        require(via_sub.phase == Phase::SUBSTEP, label + " substep phase");
        for (size_t i = 0; i < slots_j.size(); ++i) {
            require(toggle_ice_coffee_slot(ctx, via_sub, slots[i]), label + " toggle IC");
        }
        require(confirm_ice_coffee(ctx, via_sub), label + " confirm IC");

        require(apply_ice_coffee(ctx, s, slots, static_cast<uint8_t>(slots_j.size()), static_cast<int8_t>(tid)), label + " atomic IC");
        require(std::memcmp(&s, &via_sub, sizeof(GameState)) == 0, label + " atomic vs substep IC mismatch");
        return;
    }
    if (kind == "USE_SNACK_SUMMONS") {
        int th = find_helper_idx(cmd.at("targetHelperId").as_string());
        int tid = find_tool_idx(cmd.at("toolId").as_string());
        require(th >= 0 && tid >= 0, label + " bad snack args");

        GameState via_sub = s;
        require(apply_action_by_id(ctx, via_sub, cmd.at("actionId").as_string()), label + " substep begin SNACK");
        require(via_sub.phase == Phase::SUBSTEP, label + " substep snack phase");
        require(pick_snack_helper(ctx, via_sub, static_cast<uint8_t>(th)), label + " pick snack helper");

        require(apply_snack_summons(ctx, s, static_cast<uint8_t>(th), static_cast<int8_t>(tid)), label + " atomic SNACK");
        require(std::memcmp(&s, &via_sub, sizeof(GameState)) == 0, label + " atomic vs substep SNACK mismatch");
        return;
    }
    if (kind == "END_TURN_ACTIONS") {
        require(apply_end_turn_actions(ctx, s), label + " END_TURN_ACTIONS failed");
        return;
    }
    if (kind == "EVENT_FLIP") {
        require(resolve_event_flip(ctx, s, &last_ev), label + " EVENT_FLIP failed");
        return;
    }
    if (kind == "ADVANCE_TURN") {
        EventTrace eor_ev;
        require(advance_after_event(ctx, s, &eor_ev), label + " ADVANCE_TURN failed");
        if (eor_ev.valid) last_ev = eor_ev;
        else last_ev.reset();
        return;
    }
    throw std::runtime_error("Unknown golden command: " + kind);
}

void run_ts_golden_parity(const std::string& golden_path) {
    JsonValue g = parse_json(read_file(golden_path));

    // 1. All 10 standard setups + extra missing-zone swap setup (Seed 61)
    int setups_checked = 0;
    auto check_setup_list = [&](const JsonValue& list) {
        for (const auto& entry : list.as_array()) {
            Difficulty diff = parse_difficulty(entry.at("difficulty").as_string());
            uint32_t seed = static_cast<uint32_t>(entry.at("seed").as_int());
            RuleSet rs = get_ruleset("v3_official", diff);
            const auto& exp_st = entry.at("state");
            rs.total_chores = static_cast<uint8_t>(
                exp_st.at("choreRow").as_array().size() + exp_st.at("choreDeck").as_array().size());
            BoardContext ctx;
            GameState s;
            create_initial_game_state(rs, seed, ctx, s);
            EventTrace empty_ev;
            assert_state_matches_golden(ctx, s, empty_ev, exp_st,
                std::string("setup ") + difficulty_name(diff) + " s" + std::to_string(seed));
            ++setups_checked;
        }
    };
    check_setup_list(g.at("setups"));
    check_setup_list(g.at("extra_setups"));
    require(setups_checked == 11, "Expected 11 setups");

    // 2. Main golden trace + 3 edge branches (202 total steps)
    struct SavedSnap {
        BoardContext ctx;
        GameState state;
        EventTrace last_ev;
    };
    std::vector<SavedSnap> main_snaps;
    int total_steps_checked = 0;

    auto replay_trace = [&](const JsonValue& trace, BoardContext ctx, GameState s, EventTrace last_ev, bool save_snaps) {
        const std::string& tname = trace.at("name").as_string();
        assert_state_matches_golden(ctx, s, last_ev, trace.at("initial_state"), tname + " init");

        for (const auto& step_obj : trace.at("steps").as_array()) {
            int step_idx = step_obj.at("step").as_int();
            std::string label = tname + " step=" + std::to_string(step_idx) + " (" + step_obj.at("tag").as_string() + ")";
            if (save_snaps) main_snaps.push_back({ctx, s, last_ev});

            assert_state_matches_golden(ctx, s, last_ev, step_obj.at("pre_state"), "pre " + label);

            // Legal moves exact match
            SmallVec<LegalMoveEntry, 8> lm;
            get_legal_moves(ctx, s, lm);
            const auto& exp_lm = step_obj.at("legal_moves").as_array();
            require(lm.sz == exp_lm.size(), "legal_moves size " + label);
            for (size_t i = 0; i < exp_lm.size(); ++i) {
                require(static_cast<int>(lm[static_cast<uint8_t>(i)].target_slot) == exp_lm[i].at("targetSlot").as_int(),
                        "legal_moves slot " + label);
                std::string k = lm[static_cast<uint8_t>(i)].is_turbo_crawl ? "TURBO_CRAWL" : "WALK";
                require(k == exp_lm[i].at("kind").as_string(), "legal_moves kind " + label);
            }

            // Legal action IDs exact match
            std::vector<LegalActionEntry> la;
            get_legal_actions(ctx, s, la);
            const auto& exp_la = step_obj.at("legal_action_ids").as_array();
            require(la.size() == exp_la.size(), "legal_action_ids size " + label);
            for (size_t i = 0; i < exp_la.size(); ++i) {
                require(la[i].action_id() == exp_la[i].as_string(), "legal_action_ids " + label + " got " + la[i].action_id() + " vs " + exp_la[i].as_string());
            }

            execute_golden_command(ctx, s, last_ev, step_obj.at("command"), label);
            assert_state_matches_golden(ctx, s, last_ev, step_obj.at("post_state"), "post " + label);
            ++total_steps_checked;
        }
        require(std::string(phase_name(s.phase)) == trace.at("final_phase").as_string(), tname + " final_phase");
    };

    const auto& main_trace = g.at("golden_trace");
    {
        Difficulty diff = parse_difficulty(main_trace.at("difficulty").as_string());
        uint32_t seed = static_cast<uint32_t>(main_trace.at("seed").as_int());
        RuleSet rs = get_ruleset("v3_official", diff);
        BoardContext ctx;
        GameState s;
        create_initial_game_state(rs, seed, ctx, s);
        EventTrace ev;
        replay_trace(main_trace, ctx, s, ev, true);
    }

    for (const auto& br : g.at("edge_branches").as_array()) {
        if (br.has("fork_from_trace") && !br.at("fork_from_trace").is_null() &&
            br.at("fork_from_trace").as_string() == main_trace.at("name").as_string()) {
            size_t fk = static_cast<size_t>(br.at("fork_from_step").as_int());
            require(fk < main_snaps.size(), "fork_from_step out of range");
            replay_trace(br, main_snaps[fk].ctx, main_snaps[fk].state, main_snaps[fk].last_ev, false);
        } else {
            Difficulty diff = parse_difficulty(br.at("difficulty").as_string());
            uint32_t seed = static_cast<uint32_t>(br.at("seed").as_int());
            RuleSet rs = get_ruleset("v3_official", diff);
            const auto& br_init = br.at("initial_state");
            rs.total_chores = static_cast<uint8_t>(
                br_init.at("choreRow").as_array().size() + br_init.at("choreDeck").as_array().size());
            BoardContext ctx;
            GameState s;
            create_initial_game_state(rs, seed, ctx, s);
            EventTrace ev;
            replay_trace(br, ctx, s, ev, false);
        }
    }

    std::cout << "[PASS] Bit-for-bit TypeScript golden parity: "
              << setups_checked << "/11 setups, "
              << total_steps_checked << "/202 trace & edge steps (100% match)\n";
}

void run_crunch_golden_parity(const std::string& golden_path) {
    JsonValue g = parse_json(read_file(golden_path));
    int feat_checks = 0;
    double max_feat_diff = 0.0;
    bool saw_clock_shield = false;

    auto assert_feat_matches_ts = [&](const BoardContext& ctx, const GameState& s, const TurnCanonState& canon,
                                      const JsonValue& ts_f, const std::string& label) {
        ObservableState obs = to_observable(ctx, s);
        SmallVec<uint8_t, 32> acts;
        uint64_t lmask = 0;
        get_canonical_actions(obs, canon, acts, &lmask);
        ObsFeatures feat;
        extract_observable_features(obs, canon, lmask, feat);

        const auto& sx = ts_f.at("slot_x").as_array();
        const auto& gx = ts_f.at("glob_x").as_array();
        const auto& rz = ts_f.at("room_zones").as_array();
        require(sx.size() == 9 * SLOT_FEAT_DIM, label + " ts_feat.slot_x size");
        require(gx.size() == GLOB_FEAT_DIM, label + " ts_feat.glob_x size");
        require(rz.size() == 9, label + " ts_feat.room_zones size");
        require(int(feat.active_slot) == ts_f.at("active_slot").as_int(), label + " ts_feat.active_slot");
        for (int i = 0; i < 9; ++i) {
            require(int(feat.room_zones[i]) == rz[i].as_int(), label + " ts_feat.room_zones[" + std::to_string(i) + "]");
        }
        for (int sl = 0; sl < 9; ++sl) {
            for (int f = 0; f < SLOT_FEAT_DIM; ++f) {
                double d = std::fabs(double(feat.slot_x[sl][f]) - sx[size_t(sl * SLOT_FEAT_DIM + f)].as_double());
                if (d > max_feat_diff) max_feat_diff = d;
                require(d < 1e-5, label + " ts_feat.slot_x[" + std::to_string(sl) + "][" + std::to_string(f) + "] diff=" + std::to_string(d));
            }
        }
        for (int f = 0; f < GLOB_FEAT_DIM; ++f) {
            double d = std::fabs(double(feat.glob_x[f]) - gx[size_t(f)].as_double());
            if (d > max_feat_diff) max_feat_diff = d;
            require(d < 1e-5, label + " ts_feat.glob_x[" + std::to_string(f) + "] diff=" + std::to_string(d));
        }
        if (s.clock_shields.sz > 0) saw_clock_shield = true;
        ++feat_checks;
    };

    int setups_checked = 0;
    for (const auto& entry : g.at("setups").as_array()) {
        Difficulty diff = parse_difficulty(entry.at("difficulty").as_string());
        uint32_t seed = static_cast<uint32_t>(entry.at("seed").as_int());
        RuleSet rs = get_ruleset("crunch3_only_final", diff);
        const auto& exp_st = entry.at("state");
        rs.total_chores = static_cast<uint8_t>(
            exp_st.at("choreRow").as_array().size() + exp_st.at("choreDeck").as_array().size());
        BoardContext ctx;
        GameState s;
        create_initial_game_state(rs, seed, ctx, s);
        EventTrace empty_ev;
        std::string lab = std::string("crunch setup ") + difficulty_name(diff) + " s" + std::to_string(seed);
        assert_state_matches_golden(ctx, s, empty_ev, exp_st, lab);
        if (entry.has("ts_feat")) {
            TurnCanonState tc;
            assert_feat_matches_ts(ctx, s, tc, entry.at("ts_feat"), lab);
        }
        ++setups_checked;
    }
    require(setups_checked >= 4, "Expected at least 4 crunch setups");

    const auto& main_trace = g.at("golden_trace");
    Difficulty diff = parse_difficulty(main_trace.at("difficulty").as_string());
    uint32_t seed = static_cast<uint32_t>(main_trace.at("seed").as_int());
    RuleSet rs = get_ruleset("crunch3_only_final", diff);
    BoardContext ctx;
    GameState s;
    create_initial_game_state(rs, seed, ctx, s);
    EventTrace last_ev;
    TurnCanonState trace_canon;
    const std::string& tname = main_trace.at("name").as_string();
    assert_state_matches_golden(ctx, s, last_ev, main_trace.at("initial_state"), tname + " init");
    int steps = 0;
    bool saw_crunch_2ev = false;
    for (const auto& step_obj : main_trace.at("steps").as_array()) {
        int step_idx = step_obj.at("step").as_int();
        std::string label = tname + " step=" + std::to_string(step_idx) + " (" + step_obj.at("tag").as_string() + ")";
        assert_state_matches_golden(ctx, s, last_ev, step_obj.at("pre_state"), "pre " + label);
        if (step_obj.has("ts_feat")) {
            assert_feat_matches_ts(ctx, s, trace_canon, step_obj.at("ts_feat"), "pre " + label);
        }
        SmallVec<LegalMoveEntry, 8> lm;
        get_legal_moves(ctx, s, lm);
        const auto& exp_lm = step_obj.at("legal_moves").as_array();
        require(lm.sz == exp_lm.size(), "legal_moves size " + label);
        for (size_t i = 0; i < exp_lm.size(); ++i) {
            require(static_cast<int>(lm[static_cast<uint8_t>(i)].target_slot) == exp_lm[i].at("targetSlot").as_int(),
                    "legal_moves slot " + label);
            std::string k = lm[static_cast<uint8_t>(i)].is_turbo_crawl ? "TURBO_CRAWL" : "WALK";
            require(k == exp_lm[i].at("kind").as_string(), "legal_moves kind " + label);
        }
        std::vector<LegalActionEntry> la;
        get_legal_actions(ctx, s, la);
        const auto& exp_la = step_obj.at("legal_action_ids").as_array();
        require(la.size() == exp_la.size(), "legal_action_ids size " + label);
        for (size_t i = 0; i < exp_la.size(); ++i) {
            require(la[i].action_id() == exp_la[i].as_string(),
                    "legal_action_ids " + label + " got " + la[i].action_id() + " vs " + exp_la[i].as_string());
        }
        const std::string& cmd_kind = step_obj.at("command").at("kind").as_string();
        execute_golden_command(ctx, s, last_ev, step_obj.at("command"), label);
        if (cmd_kind == "ADVANCE_TURN") trace_canon.reset_for_new_turn();
        assert_state_matches_golden(ctx, s, last_ev, step_obj.at("post_state"), "post " + label);
        if (s.clock_remaining() <= 3 && get_turn_event_draw_count(ctx, s) == 2) saw_crunch_2ev = true;
        ++steps;
    }
    require(saw_crunch_2ev, "Crunch parity trace must exercise a clock_remaining<=3 2-event turn");
    require(feat_checks >= 15, "Expected >= 15 live TS<->C++ Co-op feature parity checks");
    require(saw_clock_shield, "Expected at least one live clock_shields>0 TS<->C++ feature parity check");
    std::cout << "[PASS] Bit-for-bit crunch3_only_final TS parity: "
              << setups_checked << " setups, " << steps << " steps, "
              << feat_checks << " live extractCoopFeatures checks (maxDiff=" << max_feat_diff
              << ", Friday Crunch + clockShield verified)\n";
}

void run_determinizer_and_zero_leak_tests() {
    FastRng rng(424242ULL);
    const char* presets[] = {
        "v3_official",
        "crunch_balagan_tax_printed",
        "forecast_balagan_tax",
        "zone_lockout_1rule",
        "shabbat_ready_house",
        "priority_friday_rush",
    };

    int checked_states = 0;
    int pre_reshuf_checked = 0;
    int post_reshuf_checked = 0;
    int stratified_checked = 0;

    for (const char* pname : presets) {
        RuleSet rs = get_ruleset(pname, Difficulty::STANDARD);
        for (uint32_t seed = 1; seed <= 8; ++seed) {
            BoardContext ctx;
            GameState cur;
            create_initial_game_state(rs, seed, ctx, cur);

            for (int step = 0; step < 120 && cur.phase != Phase::WON && cur.phase != Phase::LOST; ++step) {
                std::string err;
                require(verify_72_cards(ctx, cur, &err), std::string("72-card fail: ") + err);

                if (cur.phase == Phase::TURN) {
                    ObservableState obs = to_observable(ctx, cur);

                    // 1. Determinization conservation & exact ObservableState identity
                    GameState det = sample_determinization(obs, rng);
                    bool ok_det = verify_72_cards(ctx, det, &err);
                    require(ok_det, std::string("det 72-card fail on ") + pname + " seed=" + std::to_string(seed) + " step=" + std::to_string(step) + ": " + err);
                    ObservableState det_obs = to_observable(ctx, det);
                    require(det_obs == obs, std::string("det_obs != obs on ") + pname);
                    if (obs.reshuffle_count == 0) ++pre_reshuf_checked;
                    else ++post_reshuf_checked;

                    // Verify post-reshuffle ever_revealed_tool_mask fix:
                    // every tool in det.event_deck must already be marked in obs.ever_revealed_tool_mask!
                    if (obs.reshuffle_count >= 1) {
                        for (uint8_t ec : det.event_deck) {
                            if (ec < 10) {
                                require((obs.ever_revealed_tool_mask & (1u << ec)) != 0,
                                        "post-reshuffle determinizer leaked unrevealed tool into event_deck!");
                            }
                        }
                    }

                    // 2. Stratified top-event conditional sampling check
                    if (obs.top_event_card < 0 && obs.event_deck_count > 0) {
                        auto probs = obs.next_event_type_probs();
                        double psum = 0.0;
                        for (double p : probs) psum += p;
                        require(std::fabs(psum - 1.0) < 1e-9, "probs sum != 1.0");
                        for (uint8_t et = 0; et < NUM_EVENT_TYPES; ++et) {
                            if (probs[et] > 1e-9) {
                                GameState sdet = sample_determinization_given_top_event(obs, et, rng);
                                require(verify_72_cards(ctx, sdet, &err), std::string("strat det 72-card fail: ") + err);
                                require(event_card_type(sdet.event_deck[0]) == et, "strat top event type mismatch");
                                require(to_observable(ctx, sdet) == obs, "strat det_obs != obs");
                                ++stratified_checked;
                            }
                        }
                    }

                    // 3. Adversarial hidden-deck + seed permutation invariance test
                    GameState perm = cur;
                    perm.seed = cur.seed + 99991u;
                    // Shuffle hidden chore_deck & swap freely with boxed_chores
                    {
                        uint8_t hidden_ch[18];
                        uint8_t nh = 0;
                        for (uint8_t c : perm.chore_deck) hidden_ch[nh++] = c;
                        for (uint8_t c : perm.boxed_chores) hidden_ch[nh++] = c;
                        rng.shuffle(hidden_ch, nh);
                        uint8_t dsz = perm.chore_deck.sz;
                        perm.chore_deck.clear();
                        perm.boxed_chores.clear();
                        for (uint8_t i = 0; i < dsz; ++i) perm.chore_deck.push_back(hidden_ch[i]);
                        for (uint8_t i = dsz; i < nh; ++i) perm.boxed_chores.push_back(hidden_ch[i]);
                    }
                    // Permute hidden event_deck (preserving event_deck[0] ONLY if telegraphed)
                    {
                        uint8_t start_i = (rs.telegraphed_next_event && perm.event_deck.sz > 0) ? 1 : 0;
                        if (perm.event_deck.sz > start_i + 1) {
                            rng.shuffle(perm.event_deck.data + start_i, perm.event_deck.sz - start_i);
                        }
                    }
                    // Pre-reshuffle: swap unrevealed tools between hidden event_deck and boxed_tools
                    if (perm.reshuffle_count == 0) {
                        uint8_t start_i = (rs.telegraphed_next_event && perm.event_deck.sz > 0) ? 1 : 0;
                        SmallVec<uint8_t, 10> deck_tool_pos;
                        SmallVec<uint8_t, 10> unrev_pool;
                        for (uint8_t i = start_i; i < perm.event_deck.sz; ++i) {
                            uint8_t c = perm.event_deck[i];
                            if (c < 10 && ((perm.ever_revealed_tool_mask & (1u << c)) == 0)) {
                                deck_tool_pos.push_back(i);
                                unrev_pool.push_back(c);
                            }
                        }
                        SmallVec<uint8_t, 10> box_tool_pos;
                        for (uint8_t i = 0; i < perm.boxed_tools.sz; ++i) {
                            uint8_t c = perm.boxed_tools[i];
                            if (c < static_cast<uint8_t>(7 + rs.max_aviel_in_play) &&
                                ((perm.ever_revealed_tool_mask & (1u << c)) == 0)) {
                                box_tool_pos.push_back(i);
                                unrev_pool.push_back(c);
                            }
                        }
                        rng.shuffle(unrev_pool.data, unrev_pool.sz);
                        uint8_t idx = 0;
                        for (uint8_t pos : deck_tool_pos) perm.event_deck[pos] = unrev_pool[idx++];
                        for (uint8_t pos : box_tool_pos) perm.boxed_tools[pos] = unrev_pool[idx++];
                    }
                    require(verify_72_cards(ctx, perm, &err), std::string("perm 72-card fail: ") + err);
                    ObservableState perm_obs = to_observable(ctx, perm);
                    require(perm_obs == obs, std::string("ZERO-LEAK VIOLATION on ") + pname);

                    PlanStep s1 = choose_casual_step(obs);
                    PlanStep s2 = choose_casual_step(perm_obs);
                    require(s1.kind == s2.kind && s1.arg1 == s2.arg1 && s1.arg2 == s2.arg2 && s1.count == s2.count,
                            "CasualPolicy diverged under hidden permutation!");

                    GameTelemetry dummy{};
                    if (!apply_plan_step_with_telemetry(ctx, cur, s1, dummy)) {
                        apply_end_turn_actions(ctx, cur);
                    }
                    ++checked_states;
                } else if (cur.phase == Phase::EVENT_READY) {
                    resolve_event_flip(ctx, cur, nullptr);
                } else if (cur.phase == Phase::EVENT_RESOLVED) {
                    advance_after_event(ctx, cur, nullptr);
                }
            }
        }
    }

    require(pre_reshuf_checked > 500 && post_reshuf_checked > 20, "Insufficient pre/post reshuffle coverage");
    std::cout << "[PASS] Determinizer, 72-card conservation & zero-leak permutation invariance: "
              << checked_states << " states (" << pre_reshuf_checked << " pre-reshuffle, "
              << post_reshuf_checked << " post-reshuffle, " << stratified_checked << " stratified checks)\n";
}

void run_rollout_speed_benchmark() {
    RuleSet rs = get_ruleset("crunch_balagan_tax_printed", Difficulty::STANDARD);
    const int threads = 4;
    const int games_per_thread = 25000;  // 100,000 full rollouts total!
    std::atomic<uint64_t> total_turns{0};
    std::atomic<uint64_t> total_wins{0};

    auto t0 = std::chrono::steady_clock::now();
    std::vector<std::thread> workers;
    for (int tid = 0; tid < threads; ++tid) {
        workers.emplace_back([&, tid]() {
            FastRng rng(1000001ULL + static_cast<uint64_t>(tid) * 7919ULL);
            uint64_t local_turns = 0;
            uint64_t local_wins = 0;
            for (int g = 0; g < games_per_thread; ++g) {
                BoardContext ctx;
                GameState cur;
                uint32_t seed = static_cast<uint32_t>(tid * games_per_thread + g + 1);
                create_initial_game_state(rs, seed, ctx, cur);
                int guard = 0;
                while (cur.phase != Phase::WON && cur.phase != Phase::LOST && guard < 200) {
                    ++guard;
                    if (cur.phase == Phase::TURN) {
                        ObservableState obs = to_observable(ctx, cur);
                        PlanStep step = choose_casual_step(obs);
                        GameTelemetry dummy{};
                        if (!apply_plan_step_with_telemetry(ctx, cur, step, dummy)) {
                            apply_end_turn_actions(ctx, cur);
                        }
                    } else if (cur.phase == Phase::EVENT_READY) {
                        resolve_event_flip(ctx, cur, nullptr);
                    } else if (cur.phase == Phase::EVENT_RESOLVED) {
                        advance_after_event(ctx, cur, nullptr);
                    }
                }
                local_turns += cur.total_turns;
                if (cur.phase == Phase::WON) ++local_wins;
            }
            total_turns += local_turns;
            total_wins += local_wins;
        });
    }
    for (auto& w : workers) w.join();
    auto t1 = std::chrono::steady_clock::now();
    double secs = std::chrono::duration<double>(t1 - t0).count();
    double total_games = static_cast<double>(threads * games_per_thread);
    double gps = total_games / secs;

    std::cout << "[PASS] Speed benchmark (" << threads << " threads, CasualPolicy full rollouts): "
              << static_cast<int>(total_games) << " games in " << secs << "s = "
              << static_cast<uint64_t>(gps) << " full rollouts/sec (avg turns="
              << (static_cast<double>(total_turns) / total_games)
              << ", wins=" << total_wins.load() << ")\n";
    require(gps >= 10000.0, "Speed gate failed: below 10,000 rollouts/sec!");
}

// JSON bridge mode for cross-parity against Python sim/engine.py
void run_cross_parity_batch(const std::string& json_req_path) {
    JsonValue req = parse_json(read_file(json_req_path));
    std::cout << "[\n";
    const auto& cases = req.as_array();
    for (size_t i = 0; i < cases.size(); ++i) {
        const auto& c = cases[i];
        RuleSet rs = RuleSet::from_json(c.at("ruleset"));
        uint32_t seed = static_cast<uint32_t>(c.at("seed").as_int());
        GameTelemetry tel = simulate_game_with_policy(rs, seed, "CasualPolicy", choose_casual_step);
        // Also capture final rooms_mask and helper_pos for extra-tight verification
        BoardContext ctx;
        GameState cur;
        create_initial_game_state(rs, seed, ctx, cur);
        GameTelemetry dummy{};
        int guard = 0;
        while (cur.phase != Phase::WON && cur.phase != Phase::LOST && guard < 400) {
            ++guard;
            if (cur.phase == Phase::TURN) {
                ObservableState obs = to_observable(ctx, cur);
                PlanStep step = choose_casual_step(obs);
                if (!apply_plan_step_with_telemetry(ctx, cur, step, dummy)) apply_end_turn_actions(ctx, cur);
            } else if (cur.phase == Phase::EVENT_READY) {
                resolve_event_flip(ctx, cur, nullptr);
            } else if (cur.phase == Phase::EVENT_RESOLVED) {
                advance_after_event(ctx, cur, nullptr);
            }
        }
        std::string err;
        require(verify_72_cards(ctx, cur, &err), "cross-parity 72-card fail: " + err);
        std::cout << "{\"telemetry\":" << tel.to_json()
                  << ",\"rooms_mask\":" << cur.rooms_mask
                  << ",\"done_mask\":" << cur.done_mask
                  << ",\"helper_pos\":[" << static_cast<int>(cur.helper_pos[0]) << ","
                  << static_cast<int>(cur.helper_pos[1]) << ","
                  << static_cast<int>(cur.helper_pos[2]) << ","
                  << static_cast<int>(cur.helper_pos[3]) << "]}";
        if (i + 1 < cases.size()) std::cout << ",";
        std::cout << "\n";
    }
    std::cout << "]\n";
}

// ---------------------------------------------------------------------------
// Milestone 2 Unit Tests:
// 1. Exhaustive Canonical Action Losslessness (0 missed end-of-turn / WON states!)
// 2. Backprop Finite-Difference Gradient Check (ValueNet & PolicyNet)
// 3. Exact Endgame Expectimax Math Verification
// 4. Full AtomicISMCTS Adversarial Hidden-Deck Permutation Invariance & Speed
// ---------------------------------------------------------------------------

struct EndTurnSig {
    uint32_t rooms_mask;
    uint8_t helper_pos[4];
    uint8_t carried_ez[4][4];
    uint8_t row_func[NUM_FUNC_MISSION_TYPES];
    uint8_t done_cnt;
    uint8_t shields;
    uint8_t ready_tools[3];
    uint8_t phase;

    bool operator==(const EndTurnSig& o) const noexcept {
        return std::memcmp(this, &o, sizeof(EndTurnSig)) == 0;
    }
};

struct EndTurnSigHash {
    size_t operator()(const EndTurnSig& s) const noexcept {
        const uint8_t* p = reinterpret_cast<const uint8_t*>(&s);
        uint64_t h = 14695981039346656037ULL;
        for (size_t i = 0; i < sizeof(EndTurnSig); ++i) {
            h ^= p[i];
            h *= 1099511628211ULL;
        }
        return static_cast<size_t>(h);
    }
};

EndTurnSig make_end_sig(const GameState& s) noexcept {
    EndTurnSig sig{};
    std::memset(&sig, 0, sizeof(sig));
    sig.rooms_mask = s.rooms_mask;
    for (int h = 0; h < 4; ++h) {
        sig.helper_pos[h] = s.helper_pos[h];
        for (uint8_t c : s.carried_errands[h]) ++sig.carried_ez[h][CHORE_END_ZONE[c]];
    }
    for (uint8_t c : s.chore_row) ++sig.row_func[CHORE_FUNC_TYPE[c]];
    sig.done_cnt = s.done_chores.sz;
    sig.shields = s.clock_shields.sz;
    for (int k = 0; k < 3; ++k) sig.ready_tools[k] = s.ready_tool_counts[k];
    sig.phase = static_cast<uint8_t>(s.phase);
    return sig;
}

void collect_bruteforce_endpoints(
    const BoardContext& ctx,
    const GameState& s,
    std::unordered_set<EndTurnSig, EndTurnSigHash>& out_ends,
    std::unordered_set<uint64_t>& visited,
    int depth) {
    if (s.phase == Phase::EVENT_READY || s.phase == Phase::WON) {
        out_ends.insert(make_end_sig(s));
        return;
    }
    if (s.phase != Phase::TURN || depth > 7) return;

    // Dedup intermediate states
    EndTurnSig mid = make_end_sig(s);
    uint64_t mk = EndTurnSigHash{}(mid) ^ (static_cast<uint64_t>(s.actions_remaining) << 56) ^
                  (static_cast<uint64_t>(s.mommy_free_errand_used ? 1 : 0) << 60);
    if (!visited.insert(mk).second) return;

    // End turn
    {
        GameState ns = s;
        apply_end_turn_actions(ctx, ns);
        out_ends.insert(make_end_sig(ns));
    }
    // Moves
    SmallVec<LegalMoveEntry, 8> lm;
    get_legal_moves(ctx, s, lm);
    for (uint8_t i = 0; i < lm.sz; ++i) {
        GameState ns = s;
        if (apply_move(ctx, ns, lm[i].target_slot)) {
            collect_bruteforce_endpoints(ctx, ns, out_ends, visited, depth + 1);
        }
    }
    // Actions
    std::vector<LegalActionEntry> la;
    get_legal_actions(ctx, s, la);
    for (const auto& a : la) {
        if (a.type == ActionType::USE_ICE_COFFEE) {
            uint8_t clut[9];
            uint8_t nc = 0;
            for (uint8_t sl = 0; sl < 9; ++sl) if (get_room_state(s.rooms_mask, sl) == ROOM_CLUTTERED) clut[nc++] = sl;
            for (uint8_t i = 0; i < nc; ++i) {
                GameState ns1 = s;
                if (apply_ice_coffee(ctx, ns1, &clut[i], 1)) {
                    collect_bruteforce_endpoints(ctx, ns1, out_ends, visited, depth + 1);
                }
                for (uint8_t j = static_cast<uint8_t>(i + 1); j < nc; ++j) {
                    uint8_t pair[2] = {clut[i], clut[j]};
                    GameState ns2 = s;
                    if (apply_ice_coffee(ctx, ns2, pair, 2)) {
                        collect_bruteforce_endpoints(ctx, ns2, out_ends, visited, depth + 1);
                    }
                }
            }
        } else if (a.type == ActionType::USE_SNACK_SUMMONS) {
            for (uint8_t h = 0; h < 4; ++h) {
                if (h != s.active_helper && s.helper_pos[h] != s.helper_pos[s.active_helper]) {
                    GameState ns = s;
                    if (apply_snack_summons(ctx, ns, h)) {
                        collect_bruteforce_endpoints(ctx, ns, out_ends, visited, depth + 1);
                    }
                }
            }
        } else {
            GameState ns = s;
            if (apply_action_by_id(ctx, ns, a.action_id())) {
                collect_bruteforce_endpoints(ctx, ns, out_ends, visited, depth + 1);
            }
        }
    }
}

void collect_canonical_endpoints(
    const BoardContext& ctx,
    const GameState& s,
    const TurnCanonState& canon,
    std::unordered_set<EndTurnSig, EndTurnSigHash>& out_ends,
    std::unordered_set<BeliefKey, BeliefKeyHash>& visited,
    int depth) {
    if (s.phase == Phase::EVENT_READY || s.phase == Phase::WON) {
        out_ends.insert(make_end_sig(s));
        return;
    }
    if ((s.phase != Phase::TURN && s.phase != Phase::SUBSTEP) || depth > 9) return;

    BeliefKey bk1 = compute_belief_key(to_observable(ctx, s), canon);
    BeliefKey bk2 = compute_belief_key_from_state(ctx, s, canon);
    require(bk1 == bk2, "BeliefKey mismatch between ObservableState and GameState!");
    if (!visited.insert(bk1).second) return;

    SmallVec<uint8_t, 32> acts;
    get_canonical_actions_from_state(ctx, s, canon, acts);
    for (uint8_t act : acts) {
        GameState ns = s;
        TurnCanonState nc = canon;
        require(apply_canonical_action(ctx, ns, nc, act), "canonical action failed to apply: " + canonical_action_name(act));
        collect_canonical_endpoints(ctx, ns, nc, out_ends, visited, depth + 1);
    }
}

void run_canonical_losslessness_test() {
    int turns_tested = 0;
    size_t total_endpoints = 0;

    // 1. Test across real turns of crunch_balagan_tax_printed (unlimited carry) & shabbat_ready_house (carry_limit=1)
    const char* rules[] = {"crunch_balagan_tax_printed", "shabbat_ready_house"};
    for (const char* rname : rules) {
        RuleSet rs = get_ruleset(rname, Difficulty::STANDARD);
        for (uint32_t seed = 1; seed <= 3; ++seed) {
            BoardContext ctx;
            GameState cur;
            create_initial_game_state(rs, seed, ctx, cur);
            for (int step = 0; step < 30 && cur.phase != Phase::WON && cur.phase != Phase::LOST; ++step) {
                if (cur.phase == Phase::TURN && cur.actions_remaining == 2) {
                    // Only compare turns where total carried <= 2 so brute force finishes instantaneously
                    int tot_car = cur.carried_errands[0].sz + cur.carried_errands[1].sz +
                                  cur.carried_errands[2].sz + cur.carried_errands[3].sz;
                    if (tot_car <= 2) {
                        std::unordered_set<EndTurnSig, EndTurnSigHash> bf_ends, can_ends;
                        std::unordered_set<uint64_t> bf_vis;
                        std::unordered_set<BeliefKey, BeliefKeyHash> can_vis;
                        collect_bruteforce_endpoints(ctx, cur, bf_ends, bf_vis, 0);
                        TurnCanonState c0{};
                        collect_canonical_endpoints(ctx, cur, c0, can_ends, can_vis, 0);
                        for (const auto& sig : bf_ends) {
                            require(can_ends.count(sig) == 1,
                                    std::string("CANONICAL LOST AN END-OF-TURN STATE on ") + rname + " seed=" + std::to_string(seed) + " turn=" + std::to_string(cur.total_turns));
                        }
                        total_endpoints += bf_ends.size();
                        ++turns_tested;
                    }
                }
                if (cur.phase == Phase::TURN) {
                    GameTelemetry dummy{};
                    PlanStep ps = choose_casual_step(to_observable(ctx, cur));
                    if (!apply_plan_step_with_telemetry(ctx, cur, ps, dummy)) apply_end_turn_actions(ctx, cur);
                } else if (cur.phase == Phase::EVENT_READY) {
                    resolve_event_flip(ctx, cur, nullptr);
                } else if (cur.phase == Phase::EVENT_RESOLVED) {
                    advance_after_event(ctx, cur, nullptr);
                }
            }
        }
    }

    // 2. Explicit synthetic carry_limit=1 3-helper swap test (GIVE before TAKE!)
    {
        RuleSet rs = get_ruleset("shabbat_ready_house", Difficulty::STANDARD);
        BoardContext ctx;
        GameState s;
        create_initial_game_state(rs, 1, ctx, s);
        // Put Abba(0), Nael(1), Mommy(2) all in slot 4; Abba carries Errand 10(->T), Nael carries Errand 13(->U), Mommy carries none
        s.helper_pos[0] = s.helper_pos[1] = s.helper_pos[2] = 4;
        for (int h = 0; h < 4; ++h) s.carried_errands[h].clear();
        s.chore_row.clear();
        s.chore_deck.clear();
        s.carried_errands[0].push_back(10);
        s.carried_errands[1].push_back(13);
        s.ready_tools.clear();
        s.ready_tool_counts[0] = s.ready_tool_counts[1] = s.ready_tool_counts[2] = 0;
        s.actions_remaining = 0;  // Only free handoffs!

        std::unordered_set<EndTurnSig, EndTurnSigHash> bf_ends, can_ends;
        std::unordered_set<uint64_t> bf_vis;
        std::unordered_set<BeliefKey, BeliefKeyHash> can_vis;
        collect_bruteforce_endpoints(ctx, s, bf_ends, bf_vis, 0);
        TurnCanonState c0{};
        collect_canonical_endpoints(ctx, s, c0, can_ends, can_vis, 0);
        for (const auto& sig : bf_ends) {
            require(can_ends.count(sig) == 1, "carry_limit=1 3-way swap missed by canonical actions!");
        }
        ++turns_tested;
        total_endpoints += bf_ends.size();
    }

    std::cout << "[PASS] Lossless Canonical Atomic proof: 0 missed states across "
              << turns_tested << " turns (" << total_endpoints << " verified end-of-turn states, incl. carry_limit=1 3-way swap)\n";
}

void run_nn_gradcheck_and_save_test() {
    RuleSet rs = get_ruleset("crunch_balagan_tax_printed", Difficulty::STANDARD);
    BoardContext ctx;
    GameState s;
    create_initial_game_state(rs, 27, ctx, s);
    ObservableState obs = to_observable(ctx, s);
    TurnCanonState canon{};
    SmallVec<uint8_t, 32> acts;
    uint64_t lmask = 0;
    get_canonical_actions(obs, canon, acts, &lmask);
    ObsFeatures feat;
    extract_observable_features(obs, canon, lmask, feat);

    MiniAlphaZeroModel model;
    model.init(1337ULL);

    // 1. Shared-Trunk MAZ2 Grid-ResNet central finite-difference gradient check (Value + Aux + Policy)
    {
        float target_pi[NUM_CANONICAL_ACTIONS]{};
        float wsum = 0.0f;
        for (uint8_t i = 0; i < acts.sz; ++i) {
            target_pi[acts[i]] = static_cast<float>(i + 1);
            wsum += static_cast<float>(i + 1);
        }
        for (uint8_t i = 0; i < acts.sz; ++i) target_pi[acts[i]] /= wsum;
        float target_v = 0.73f;
        AuxTargets aux{0.25f, 0.40f, 0.22f};

        std::vector<float> grads(model.net.params.size(), 0.0f);
        model.net.forward_backward(feat, target_v, aux, true, lmask, target_pi, grads.data());

        FastRng rng(777ULL);
        double max_err = 0.0;
        const float eps = 1e-3f;
        std::vector<float> dummy(model.net.params.size(), 0.0f);
        for (int trial = 0; trial < 120; ++trial) {
            size_t idx = 0;
            if (trial < 20) idx = GridResNet::OFF_W_VAL + (trial * 37) % (GridResNet::W_VAL_SZ + GridResNet::B_VAL_SZ);
            else if (trial < 40) idx = GridResNet::OFF_BLOCKS + GridResNet::BLK_OFF_GS + (trial % MAZ2_D);
            else if (trial < 60) idx = GridResNet::OFF_BLOCKS + GridResNet::BLK_OFF_GG + (trial % MAZ2_D);
            else idx = static_cast<size_t>(rng.next_below(static_cast<uint32_t>(model.net.params.size())));

            float orig = model.net.params[idx];
            std::fill(dummy.begin(), dummy.end(), 0.0f);
            model.net.params[idx] = orig + eps;
            float lp = model.net.forward_backward(feat, target_v, aux, true, lmask, target_pi, dummy.data());
            std::fill(dummy.begin(), dummy.end(), 0.0f);
            model.net.params[idx] = orig - eps;
            float lm = model.net.forward_backward(feat, target_v, aux, true, lmask, target_pi, dummy.data());
            model.net.params[idx] = orig;

            double num = static_cast<double>(lp - lm) / (2.0 * eps);
            double ana = static_cast<double>(grads[idx]);
            double err = std::fabs(num - ana) / std::max(1.0, std::fabs(num) + std::fabs(ana));
            if (err > max_err) max_err = err;
        }
        require(max_err < 2e-3, "MAZ2 GridResNet gradcheck failed: max_err=" + std::to_string(max_err));
    }

    // 2. Binary save/load bit-exact roundtrip + Int8 export
    const std::string tmp_path = "/tmp/shabbat_test_model.bin";
    require(model.save(tmp_path), "model.save failed");
    MiniAlphaZeroModel loaded;
    require(loaded.load(tmp_path), "model.load failed");
    require(loaded.net.params == model.net.params, "GridResNet save/load mismatch");
    require(model.export_int8_json("/tmp/shabbat_test_maz2_int8.json"), "export_int8_json failed");
    std::remove("/tmp/shabbat_test_maz2_int8.json");

    // 3. 100/100 hidden-deck permutation invariance check on MAZ2 features + network outputs!
    {
        FastRng prng(20261223ULL);
        RuleSet crs = get_ruleset("crunch3_only_final", Difficulty::HARD);
        int inv_ok = 0;
        for (int g = 0; g < 100; ++g) {
            BoardContext cctx; GameState cs;
            create_initial_game_state(crs, static_cast<uint32_t>(3000 + g), cctx, cs);
            for (int st = 0; st < 6 && cs.phase != Phase::WON && cs.phase != Phase::LOST; ++st) {
                if (cs.phase == Phase::TURN) {
                    PlanStep ps = choose_casual_step(to_observable(cctx, cs));
                    GameTelemetry dummy{};
                    if (!apply_plan_step_with_telemetry(cctx, cs, ps, dummy)) apply_end_turn_actions(cctx, cs);
                } else if (cs.phase == Phase::EVENT_READY) resolve_event_flip(cctx, cs, nullptr);
                else if (cs.phase == Phase::EVENT_RESOLVED) advance_after_event(cctx, cs, nullptr);
                else break;
            }
            GameState perm = cs;
            prng.shuffle(perm.chore_deck.data, perm.chore_deck.sz);
            prng.shuffle(perm.boxed_chores.data, perm.boxed_chores.sz);
            prng.shuffle(perm.event_deck.data, perm.event_deck.sz);
            prng.shuffle(perm.boxed_tools.data, perm.boxed_tools.sz);
            perm.seed ^= 0x9E3779B9u;
            ObservableState o1 = to_observable(cctx, cs);
            ObservableState o2 = to_observable(cctx, perm);
            require(o1 == o2, "MAZ2 ObservableState hidden-deck leak!");
            TurnCanonState tc{};
            SmallVec<uint8_t, 32> a1, a2; uint64_t m1 = 0, m2 = 0;
            get_canonical_actions(o1, tc, a1, &m1);
            get_canonical_actions(o2, tc, a2, &m2);
            require(m1 == m2, "MAZ2 legal_mask leak!");
            ObsFeatures f1, f2;
            extract_observable_features(o1, tc, m1, f1);
            extract_observable_features(o2, tc, m2, f2);
            float v1 = 0, v2 = 0, p1[NUM_CANONICAL_ACTIONS]{}, p2[NUM_CANONICAL_ACTIONS]{};
            model.net.eval_both(f1, m1, v1, p1);
            model.net.eval_both(f2, m2, v2, p2);
            require(v1 == v2, "MAZ2 value leak!");
            for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) require(p1[a] == p2[a], "MAZ2 policy leak!");
            ++inv_ok;
        }
        require(inv_ok == 100, "Expected 100/100 MAZ2 invariance checks");
    }

    // 4. Microbenchmark NN inference speed
    auto t0 = std::chrono::steady_clock::now();
    float sink = 0.0f;
    float p_out[NUM_CANONICAL_ACTIONS];
    for (int i = 0; i < 2000; ++i) {
        float v = 0.0f;
        model.net.eval_both(feat, lmask, v, p_out);
        sink += v + p_out[acts[0]];
    }
    auto t1 = std::chrono::steady_clock::now();
    double us_per_eval = std::chrono::duration<double, std::micro>(t1 - t0).count() / 2000.0;
    require(sink > 0.0f, "sink");
    std::cout << "[PASS] MAZ2 Grid-ResNet finite-diff gradcheck + 100/100 hidden-deck invariance ("
              << GridResNet::PARAM_COUNT << " params, " << us_per_eval << " us per shared V+P eval on 1 core)\n";
}

void run_expectimax_exact_tests() {
    // Test 1: Exact Time Flies survival probability vs Cousin Aviel shield!
    // Setup: Final Round (clock_remaining=1, shields=0), Abba(0) on Turn 1 at Clear Kitchen(0)
    // with 1 Errand K->T (CHORE_17, id=10) in chore_row, Nael(1) on Turn 2 at Clear Table(1).
    // Abba has 1 Aviel in ready_tools. Event deck has 4 cards: 3x Downstairs Slow-Down + 1x Time Flies!
    // Line A: Abba PickUp(10) + Move(1) + Give(Nael) -> 0 Aviels played -> Event flip hits Time Flies 1/4 = loses 25% -> p_win = 0.75!
    // Line B: Wait — if Abba plays PickUp + Aviel, he didn't move to slot 1, so Nael can't deliver on Turn 2 unless Nael moves to slot 0, takes, moves back (2 moves, 0 AP left for deliver!).
    // So if Mommy(2) is on slot 0 (with Free Errand!), Abba PickUp(10) + Aviel + Give(Mommy) -> Time Flies shielded (100% survive!),
    // wait: Turn 2 Nael passes (100% survive because Time Flies is only 1/4 or already gone), Turn 3 Mommy moves to slot 1 & Delivers FREE -> 100.0% WIN!
    RuleSet rs = get_ruleset("v3_official", Difficulty::STANDARD);
    uint8_t rids[9] = {0, 6, 3, 9, 1, 7, 4, 10, 2};  // slot 0=Kitchen, slot 1=Table, slot 2=Downstairs, slot 3=Upstairs...
    BoardContext ctx = BoardContext::make(rids, rs);

    GameState s{};
    s.round_num = 6;
    s.turn_in_round = 1;
    s.total_turns = 21;
    s.active_helper = HELPER_ABBA;
    s.actions_remaining = 2;
    s.phase = Phase::TURN;
    s.rooms_mask = 0;  // all Clear
    s.helper_pos[HELPER_ABBA] = 0;   // Kitchen
    s.helper_pos[HELPER_NAEL] = 2;   // Downstairs
    s.helper_pos[HELPER_MOMMY] = 0;  // Kitchen (with Abba!)
    s.helper_pos[HELPER_MEKIMI] = 3; // Upstairs
    s.chore_row.push_back(10);       // Errand K -> T
    for (uint8_t c = 0; c < 12; ++c) {
        if (c == 10) continue;
        s.done_chores.push_back(c);
        s.done_mask |= 1u << c;
    }
    s.clock_row.push_back(0);
    s.clock_row.push_back(1);
    s.clock_row.push_back(2);
    s.clock_row.push_back(3);
    s.clock_row.push_back(4);
    s.clock_row.push_back(SHABBAT_BEGINS_CLOCK_IDX);
    s.clock_flipped_count = 5;       // clock_remaining = 1 (FINAL ROUND!)
    s.ready_tools.push_back(7);      // 1 Cousin Aviel ready!
    s.ready_tool_counts[TOOL_EARLY_PREP] = 1;
    s.ever_revealed_tool_mask = 1u << 7;
    // Event deck: 3 Downstairs Slow-Downs + Time Flies (4 cards total)
    s.event_deck.push_back(10 + 3);
    s.event_deck.push_back(10 + 4);
    s.event_deck.push_back(10 + 5);
    s.event_deck.push_back(TIME_FLIES_EVENT_CARD);

    ObservableState obs1 = to_observable(ctx, s);
    TurnCanonState c0{};
    ExpectimaxResult ex1 = solve_endgame_expectimax(obs1, c0);
    require(ex1.solved && std::fabs(ex1.win_prob - 1.0) < 1e-6,
            "Expectimax Test 1 failed: expected 1.0 win_prob with Aviel shield, got " + std::to_string(ex1.win_prob));

    // Test 2: Remove Cousin Aviel -> Abba MUST survive Time Flies on Turn 1 AND Turn 2!
    // Wait: Turn 1 (Abba) draws 1 of 4 (1/4 Time Flies -> lose; 3/4 safe).
    // Turn 2 (Nael) draws 1 of 3 (1/3 Time Flies -> lose; 2/3 safe).
    // Turn 3 (Mommy) moves to Table & Delivers FREE -> WINS BEFORE Event Flip!
    // Exact win probability = (3/4) * (2/3) = 0.50!
    // Wait: can Mekimi or Abba+Nael win on Turn 2 instead? Abba PickUp(10) + Move(1, Table) -> 0 AP left!
    // What if Abba PickUp(10) + Move(1) -> Turn 1 Event (3/4 survive) -> Turn 2 Nael at slot 2 moves to slot 1, Takes(10), delivers?
    // Slot 2->1 is 1 AP, Take is 0 AP, Deliver is 1 AP -> Nael WINS ON TURN 2! Only 1 Event flip -> exact win_prob = 3/4 = 0.75!
    s.ready_tools.clear();
    s.ready_tool_counts[TOOL_EARLY_PREP] = 0;
    ObservableState obs2 = to_observable(ctx, s);
    ExpectimaxResult ex2 = solve_endgame_expectimax(obs2, c0);
    require(ex2.solved && std::fabs(ex2.win_prob - 0.75) < 1e-6,
            "Expectimax Test 2 failed: expected exact 0.75 (Abba relay to Nael T2 win), got " + std::to_string(ex2.win_prob));

    // Test 3: Turn-4 Mekimi asymmetry — 0 shields, clock_remaining=1, Mekimi on Turn 4 with 2 missions left
    // and 1 Aviel in deck (NOT in ready_tools). Even though Aviel is in event_deck, Mekimi CANNOT win because
    // drawing Aviel on Turn 4 happens AFTER actions and EOR Clock Flip loses immediately -> exact 0.0!
    s.turn_in_round = 4;
    s.active_helper = HELPER_MEKIMI;
    s.helper_pos[HELPER_MEKIMI] = 0;
    s.chore_row.push_back(11);  // Now 2 unpicked errands = needs 4 actions, Mekimi only has 2 AP!
    s.event_deck.clear();
    s.event_deck.push_back(8);  // Cousin Aviel in event_deck
    s.event_deck.push_back(10 + 3);
    ObservableState obs3 = to_observable(ctx, s);
    ExpectimaxResult ex3 = solve_endgame_expectimax(obs3, c0);
    require(ex3.solved && std::fabs(ex3.win_prob - 0.0) < 1e-6,
            "Expectimax Test 3 failed: Turn-4 Mekimi should be exact 0.0, got " + std::to_string(ex3.win_prob));

    // Test 4: 1-turn forced win check (Mekimi carries 1 errand -> Table, 2 AP: Turbo Crawl + Deliver = 100% WIN!)
    s.chore_row.clear();
    s.carried_errands[HELPER_MEKIMI].push_back(10);  // K->T
    ObservableState obs4 = to_observable(ctx, s);
    ForcedWinResult fw4 = find_one_turn_forced_win(obs4, c0);
    require(fw4.found && (fw4.first_action == ACT_MOVE_BASE + 1 || fw4.first_action == ACT_MOVE_BASE + 5),
            "1-turn forced win failed on Mekimi Turbo Crawl + Deliver!");

    std::cout << "[PASS] Exact Endgame Expectimax math verification (Aviel 1.00, Relay 0.75, Turn-4 Aviel 0.00, 1-Turn Forced Win)\n";
}

void run_ismcts_zero_cheating_and_speed_test() {
    MiniAlphaZeroModel model;
    model.init(2026ULL);

    const char* presets[] = {
        "crunch_balagan_tax_printed",
        "forecast_balagan_tax",
        "zone_lockout_1rule",
        "shabbat_ready_house",
    };

    FastRng perm_rng(55555ULL);
    AtomicISMCTS mcts;
    ISMCTSConfig cfg;
    cfg.simulations = 80;
    cfg.add_dirichlet_noise = false;
    cfg.stratify_root_events = true;
    cfg.use_one_turn_win = true;
    cfg.use_expectimax = true;

    int tested = 0;
    for (const char* pname : presets) {
        RuleSet rs = get_ruleset(pname, Difficulty::STANDARD);
        for (uint32_t seed = 1; seed <= 5; ++seed) {
            BoardContext ctx;
            GameState cur;
            create_initial_game_state(rs, seed, ctx, cur);

            // Advance ~15 steps and then land on the next TURN phase
            for (int k = 0; k < 25 && cur.phase != Phase::WON && cur.phase != Phase::LOST; ++k) {
                if (k >= 15 && cur.phase == Phase::TURN) break;
                if (cur.phase == Phase::TURN) {
                    GameTelemetry dummy{};
                    PlanStep ps = choose_casual_step(to_observable(ctx, cur));
                    if (!apply_plan_step_with_telemetry(ctx, cur, ps, dummy)) apply_end_turn_actions(ctx, cur);
                } else if (cur.phase == Phase::EVENT_READY) {
                    resolve_event_flip(ctx, cur, nullptr);
                } else if (cur.phase == Phase::EVENT_RESOLVED) {
                    advance_after_event(ctx, cur, nullptr);
                }
            }
            if (cur.phase != Phase::TURN) continue;

            // Adversarially permute ALL hidden cards + seed
            GameState perm = cur;
            perm.seed = cur.seed ^ 0x5A5A5A5Au;
            {
                uint8_t hidden_ch[18];
                uint8_t nh = 0;
                for (uint8_t c : perm.chore_deck) hidden_ch[nh++] = c;
                for (uint8_t c : perm.boxed_chores) hidden_ch[nh++] = c;
                perm_rng.shuffle(hidden_ch, nh);
                uint8_t dsz = perm.chore_deck.sz;
                perm.chore_deck.clear();
                perm.boxed_chores.clear();
                for (uint8_t i = 0; i < dsz; ++i) perm.chore_deck.push_back(hidden_ch[i]);
                for (uint8_t i = dsz; i < nh; ++i) perm.boxed_chores.push_back(hidden_ch[i]);
            }
            {
                uint8_t start_i = (rs.telegraphed_next_event && perm.event_deck.sz > 0) ? 1 : 0;
                if (perm.event_deck.sz > start_i + 1) {
                    perm_rng.shuffle(perm.event_deck.data + start_i, perm.event_deck.sz - start_i);
                }
            }
            if (perm.reshuffle_count == 0) {
                uint8_t start_i = (rs.telegraphed_next_event && perm.event_deck.sz > 0) ? 1 : 0;
                SmallVec<uint8_t, 10> dpos, bpos, pool;
                for (uint8_t i = start_i; i < perm.event_deck.sz; ++i) {
                    uint8_t c = perm.event_deck[i];
                    if (c < 10 && ((perm.ever_revealed_tool_mask & (1u << c)) == 0)) {
                        dpos.push_back(i);
                        pool.push_back(c);
                    }
                }
                for (uint8_t i = 0; i < perm.boxed_tools.sz; ++i) {
                    uint8_t c = perm.boxed_tools[i];
                    if (c < static_cast<uint8_t>(7 + rs.max_aviel_in_play) &&
                        ((perm.ever_revealed_tool_mask & (1u << c)) == 0)) {
                        bpos.push_back(i);
                        pool.push_back(c);
                    }
                }
                perm_rng.shuffle(pool.data, pool.sz);
                uint8_t idx = 0;
                for (uint8_t p : dpos) perm.event_deck[p] = pool[idx++];
                for (uint8_t p : bpos) perm.boxed_tools[p] = pool[idx++];
            }

            ObservableState o1 = to_observable(ctx, cur);
            ObservableState o2 = to_observable(ctx, perm);
            require(o1 == o2, "ObservableState mismatch under adversarial hidden permutation");

            TurnCanonState c0{};
            mcts.clear_tree();
            FastRng srng1(777777ULL + tested);
            ISMCTSResult r1 = mcts.search(o1, c0, &model, cfg, srng1);

            mcts.clear_tree();
            FastRng srng2(777777ULL + tested);
            ISMCTSResult r2 = mcts.search(o2, c0, &model, cfg, srng2);

            require(r1.chosen_action == r2.chosen_action, "AtomicISMCTS chosen_action leaked hidden state!");
            require(std::fabs(r1.root_q - r2.root_q) < 1e-6f, "AtomicISMCTS root_q leaked hidden state!");
            for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) {
                require(std::fabs(r1.visit_probs[a] - r2.visit_probs[a]) < 1e-6f, "AtomicISMCTS visit_probs leaked!");
            }

            // Also verify Gen-0 CasualPolicy rollout bootstrap is 100% invariant to hidden deck permutations!
            ISMCTSConfig g0cfg = cfg;
            g0cfg.simulations = 32;
            g0cfg.use_gen0_bootstrap = true;
            mcts.clear_tree();
            FastRng gr1(999111ULL + tested);
            ISMCTSResult g1 = mcts.search(o1, c0, nullptr, g0cfg, gr1);
            mcts.clear_tree();
            FastRng gr2(999111ULL + tested);
            ISMCTSResult g2 = mcts.search(o2, c0, nullptr, g0cfg, gr2);
            require(g1.chosen_action == g2.chosen_action && std::fabs(g1.root_q - g2.root_q) < 1e-6f,
                    "Gen-0 bootstrap rollout leaked hidden state!");
            ++tested;
        }
    }

    // Speed check: 2,000 sims on Seed 27 Turn 1 on 1 core
    RuleSet rs27 = get_ruleset("crunch_balagan_tax_printed", Difficulty::STANDARD);
    BoardContext ctx27;
    GameState s27;
    create_initial_game_state(rs27, 27, ctx27, s27);
    ObservableState o27 = to_observable(ctx27, s27);
    TurnCanonState c0{};
    cfg.simulations = 2000;
    mcts.clear_tree();
    FastRng bench_rng(12345ULL);
    auto t0 = std::chrono::steady_clock::now();
    ISMCTSResult br = mcts.search(o27, c0, &model, cfg, bench_rng);
    auto t1 = std::chrono::steady_clock::now();
    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    std::cout << "[PASS] AtomicISMCTS adversarial hidden-deck zero-cheating (" << tested
              << " states 100% invariant incl. Gen-0 rollouts) & 2,000-sim speed: " << ms << " ms/step ("
              << static_cast<int>(2000.0 / (ms * 1e-3)) << " sims/sec on 1 core, action="
              << canonical_action_name(br.chosen_action) << ")\n";
}

void run_oracle_replay_verification_test() {
    RuleSet v3 = get_ruleset("v3_official", Difficulty::STANDARD);
    for (uint32_t seed = 1; seed <= 5; ++seed) {
        OracleResult r = solve_clairvoyant_oracle(v3, seed, 500, 2000);
        require(r.solved && r.verified,
                "Oracle failed to solve/verify v3_official Standard seed=" + std::to_string(seed));
    }
    RuleSet cb = get_ruleset("crunch_balagan_tax_printed", Difficulty::STANDARD);
    OracleResult r27 = solve_clairvoyant_oracle(cb, 27, 800, 4000);
    require(r27.solved && r27.verified,
            "Oracle failed to solve/verify crunch_balagan_tax_printed Standard seed=27");
    std::cout << "[PASS] Clairvoyant Oracle independent replay & 72-card conservation verified: "
              << "v3_official s1..5 (5/5), crunch_balagan_tax_printed s27 (R"
              << static_cast<int>(r27.win_round) << " T" << static_cast<int>(r27.win_turn)
              << ", beam=" << r27.beam_used << ", " << r27.elapsed_sec << "s)\n";
}

void test_casual_canonical_mapping() {
    const char* presets[] = {
        "crunch_balagan_tax_printed",
        "zone_lockout_1rule",
        "shabbat_ready_house",
    };
    int games = 0;
    int mapped_steps = 0;
    int aviel_ap2_steps = 0;
    int coffee2_steps = 0;

    for (int gi = 0; gi < 50; ++gi) {
        const char* rname = presets[gi % 3];
        RuleSet rs = get_ruleset(rname, Difficulty::STANDARD);
        uint32_t seed = static_cast<uint32_t>(100 + gi);
        BoardContext ctx;
        GameState cur;
        create_initial_game_state(rs, seed, ctx, cur);
        TurnCanonState canon{};

        for (int step = 0; step < 300 && cur.phase != Phase::WON && cur.phase != Phase::LOST; ++step) {
            std::string err;
            require(verify_72_cards(ctx, cur, &err), "casual_map 72-card fail: " + err);
            if (cur.phase == Phase::TURN) {
                ObservableState obs = to_observable(ctx, cur);
                PlanStep ps = choose_casual_step(obs);
                if (ps.kind == PlanStepKind::AVIEL && cur.actions_remaining == 2) {
                    require(apply_early_prep(ctx, cur), "casual_map AVIEL AP2 failed");
                    ++aviel_ap2_steps;
                } else if (ps.kind == PlanStepKind::COFFEE && ps.count == 2) {
                    uint8_t s1 = std::min(ps.arg1, ps.arg2);
                    uint8_t s2 = std::max(ps.arg1, ps.arg2);
                    uint8_t act1 = 0;
                    require(map_casual_step_to_canonical(ctx, obs, canon, ps, act1) &&
                            act1 == static_cast<uint8_t>(ACT_IC_PICK_BASE + s1),
                            "casual_map COFFEE pick 1 illegal!");
                    require(apply_canonical_action(ctx, cur, canon, act1), "casual_map COFFEE apply 1 failed");
                    if (cur.phase == Phase::SUBSTEP) {
                        ObservableState obs2 = to_observable(ctx, cur);
                        SmallVec<uint8_t, 32> acts2;
                        uint64_t lmask2 = 0;
                        get_canonical_actions(obs2, canon, acts2, &lmask2);
                        uint8_t act2 = static_cast<uint8_t>(ACT_IC_PICK_BASE + s2);
                        require((lmask2 & (1ULL << act2)) != 0, "casual_map COFFEE pick 2 illegal!");
                        require(apply_canonical_action(ctx, cur, canon, act2), "casual_map COFFEE apply 2 failed");
                    }
                    ++coffee2_steps;
                    ++mapped_steps;
                } else {
                    uint8_t act = 0;
                    bool ok = map_casual_step_to_canonical(ctx, obs, canon, ps, act);
                    if (ok) {
                        require(apply_canonical_action(ctx, cur, canon, act),
                                "casual_map apply_canonical_action failed for " + canonical_action_name(act));
                        ++mapped_steps;
                    } else {
                        // Only valid fallback is an immediate empty A->B->A backtrack MOVE
                        require(ps.kind == PlanStepKind::MOVE,
                                std::string("casual_map non-MOVE unmappable on ") + rname + " seed=" + std::to_string(seed));
                        GameTelemetry dummy{};
                        require(apply_plan_step_with_telemetry(ctx, cur, ps, dummy), "casual_map fallback MOVE failed");
                        canon.prev_pure_move_slot = -1;
                        canon.reset_room_handoffs();
                    }
                }
            } else if (cur.phase == Phase::EVENT_READY) {
                resolve_event_flip(ctx, cur, nullptr);
            } else if (cur.phase == Phase::EVENT_RESOLVED) {
                advance_after_event(ctx, cur, nullptr);
                canon.reset_for_new_turn();
            } else {
                require(false, "casual_map unexpected phase");
            }
        }
        ++games;
    }

    std::cout << "[PASS] CasualPolicy->Canonical mapping verified: " << games << "/50 games, "
              << mapped_steps << " canonical steps (" << coffee2_steps << " 2-room Ice Coffee, "
              << aviel_ap2_steps << " AP=2 Aviel, 0 illegal)\n";
}

void test_wave5_track_a() {
    const char* w5_rules[] = {
        "balagan_spillover",
        "one_more_thing",
        "baton_pass",
        "rush_hour_surge",
        "double_or_nothing",
    };
    FastRng rng(555123ULL);
    int total_games = 0;
    int total_invar_states = 0;

    for (const char* rname : w5_rules) {
        RuleSet rs = get_ruleset(rname, Difficulty::STANDARD);
        int invar_checked = 0;
        for (int gi = 0; gi < 50; ++gi) {
            uint32_t seed = static_cast<uint32_t>(5000 + gi);
            BoardContext ctx;
            GameState cur;
            create_initial_game_state(rs, seed, ctx, cur);
            TurnCanonState canon{};
            std::string err;

            for (int step = 0; step < 400 && cur.phase != Phase::WON && cur.phase != Phase::LOST; ++step) {
                require(verify_72_cards(ctx, cur, &err),
                        std::string("Wave5 72-card fail on ") + rname + ": " + err);
                if (cur.phase == Phase::TURN || cur.phase == Phase::SUBSTEP) {
                    ObservableState obs = to_observable(ctx, cur);
                    BeliefKey k1 = compute_belief_key(obs, canon);
                    BeliefKey k2 = compute_belief_key_from_state(ctx, cur, canon);
                    require(k1 == k2, std::string("Wave5 belief key mismatch on ") + rname);

                    // Check determinizer 72-card conservation + exact observable match!
                    GameState det = sample_determinization(obs, rng);
                    require(verify_72_cards(ctx, det, &err),
                            std::string("Wave5 determinizer 72-card fail on ") + rname + ": " + err);
                    ObservableState det_obs = to_observable(ctx, det);
                    require(det_obs == obs,
                            std::string("Wave5 determinizer obs mismatch on ") + rname);

                    // Adversarial zero-cheating hidden-deck permutation invariance on 10 mid-game states
                    if (invar_checked < 10 && cur.round_num >= 2 && (step % 5 == 0)) {
                        GameState pert = cur;
                        // Shuffle ONLY hidden portions (within each Surge layer independently for rush_hour_surge!)
                        uint8_t s0 = std::min(pert.surge_layer_sz[0], pert.event_deck.sz);
                        uint8_t s1 = std::min(pert.surge_layer_sz[1], static_cast<uint8_t>(pert.event_deck.sz - s0));
                        if (s0 > 1) rng.shuffle(pert.event_deck.data, s0);
                        if (s1 > 1) rng.shuffle(pert.event_deck.data + s0, s1);
                        if (pert.event_deck.sz > s0 + s1 + 1) {
                            rng.shuffle(pert.event_deck.data + s0 + s1,
                                        static_cast<uint8_t>(pert.event_deck.sz - s0 - s1));
                        }
                        if (pert.chore_deck.sz > 1) rng.shuffle(pert.chore_deck.data, pert.chore_deck.sz);
                        pert.seed ^= 0xCAFEBABEu;
                        ObservableState pobs = to_observable(ctx, pert);
                        require(pobs == obs,
                                std::string("Wave5 hidden-deck leak in to_observable on ") + rname);

                        AtomicISMCTS m1, m2;
                        ISMCTSConfig icfg;
                        icfg.simulations = 48;
                        icfg.stratify_root_events = true;
                        icfg.use_gen0_bootstrap = true;
                        icfg.use_expectimax = false;
                        icfg.temperature = 0.0f;
                        FastRng r1(77777ULL + static_cast<uint64_t>(invar_checked));
                        FastRng r2(77777ULL + static_cast<uint64_t>(invar_checked));
                        ISMCTSResult res1 = m1.search(obs, canon, nullptr, icfg, r1);
                        ISMCTSResult res2 = m2.search(pobs, canon, nullptr, icfg, r2);
                        require(res1.chosen_action == res2.chosen_action && res1.root_q == res2.root_q,
                                std::string("Wave5 ISMCTS invariance fail on ") + rname);
                        ++invar_checked;
                        ++total_invar_states;
                    }

                    SmallVec<uint8_t, 32> acts;
                    get_canonical_actions(obs, canon, acts);
                    require(!acts.empty(), std::string("Wave5 empty actions on ") + rname);
                    uint8_t pick = acts[static_cast<uint8_t>(rng.next_below(acts.sz))];
                    require(apply_canonical_action(ctx, cur, canon, pick),
                            std::string("Wave5 apply failed on ") + rname + " act=" + canonical_action_name(pick));
                } else if (cur.phase == Phase::EVENT_READY) {
                    resolve_event_flip(ctx, cur, nullptr);
                } else if (cur.phase == Phase::EVENT_RESOLVED) {
                    advance_after_event(ctx, cur, nullptr);
                    canon.reset_for_new_turn();
                } else {
                    break;
                }
            }
            ++total_games;
        }
        require(invar_checked == 10,
                std::string("Wave5 checked < 10 invar states on ") + rname + ": " + std::to_string(invar_checked));
    }
    std::cout << "[PASS] Wave 5 Track A verified: " << total_games << "/250 random games, "
              << "72-card conservation + belief-key parity + " << total_invar_states
              << "/50 adversarial hidden-deck invariance checks (including Surge layers)\n";
}

void run_phase1a_tests() {
    // 1. Strict RuleSet::from_json rejection & 32-field lossless round-trip
    auto expect_reject = [](const std::string& raw, const char* label) {
        bool threw = false;
        try {
            RuleSet rs = RuleSet::from_json(parse_json(raw));
            (void)rs;
        } catch (const std::exception&) {
            threw = true;
        }
        require(threw, std::string("RuleSet::from_json should reject ") + label);
    };
    expect_reject(R"({"clock_len":6})", "unknown key clock_len");
    expect_reject(R"({"difficulty":"BOGUS"})", "invalid difficulty enum");
    expect_reject(R"({"total_chores":14.5})", "float total_chores");
    expect_reject(R"({"starting_toolbox_count":6,"event_deck_tool_count":6,"max_aviel_in_play":3})", "tool conservation");
    expect_reject(R"({"starting_clutter_slots":[3],"starting_blocked_slots":[3]})", "overlapping clutter/blocked");
    expect_reject(R"({"total_chores":14} junk)", "trailing garbage");

    RuleSet custom = get_ruleset("crunch3_only_final", Difficulty::HARD);
    custom.set_name("phase1a_rt");
    custom.total_chores = 16;
    custom.chore_row_target = 5;
    custom.refill_timing = RefillTiming::END_OF_TURN;
    custom.clock_length = 7;
    custom.starting_clutter_count = 3;
    custom.starting_clutter_slots[0] = 0;
    custom.starting_clutter_slots[1] = 4;
    custom.starting_clutter_slots[2] = 8;
    custom.starting_blocked_count = 2;
    custom.starting_blocked_slots[0] = 2;
    custom.starting_blocked_slots[1] = 6;
    custom.setup_slowdown_flips = 2;
    custom.starting_toolbox_count = 3;
    custom.event_deck_tool_count = 5;
    custom.max_aviel_in_play = 2;
    custom.toolbox_cap = 4;
    custom.box_time_flies = true;
    custom.helpers_start_together_slot = 4;
    custom.zone_blocked_lockout = true;
    custom.max_blocked_meltdown = 5;
    custom.zone_overflow_rule = ZoneOverflowRule::NEXT_CLEAR_SCAN;
    custom.clean_house_to_win = CleanHouseWin::MAX_1_BLOCKED;
    custom.errand_carry_limit = 2;
    custom.event_draw_on_clock_remaining = 3;
    custom.extra_event_on_mekimi_turn = true;
    custom.end_of_round_blocked_tax_threshold = 4;
    custom.reshuffle_penalty = ReshufflePenalty::BONUS_SLOWDOWN;
    custom.telegraphed_next_event = true;
    custom.priority_leftmost_mission = PriorityLeftmostRule::EOR_EXTRA_EVENT;
    custom.blocked_stops_movement = true;
    custom.balagan_spillover = true;
    custom.one_more_thing = true;
    custom.baton_pass = true;
    custom.rush_hour_surge = true;
    custom.double_or_nothing = true;
    custom.validate();
    RuleSet rt = RuleSet::from_json(parse_json(custom.to_json()));
    require(rt == custom, "RuleSet 32-field JSON round-trip mismatch");

    // 2. FPU fallback check when N(a_Cas) == 0
    MiniAlphaZeroModel m;
    m.init(1337ULL);
    RuleSet std_rs = get_ruleset("crunch3_only_final", Difficulty::STANDARD);
    bool fpu_checked = false;
    for (uint32_t seed = 1001u; seed <= 1040u && !fpu_checked; ++seed) {
        BoardContext ctx;
        GameState cur;
        create_initial_game_state(std_rs, seed, ctx, cur);
        TurnCanonState canon{};
        ObservableState obs = to_observable(ctx, cur);
        if (obs.phase != Phase::TURN) continue;
        SmallVec<uint8_t, 32> acts;
        uint64_t lmask = 0;
        get_canonical_actions(obs, canon, acts, &lmask);
        if (acts.sz < 2) continue;
        PlanStep ps = choose_casual_step(obs);
        uint8_t cas_act = ACT_END_TURN;
        if (!map_casual_step_to_canonical(*obs.ctx, obs, canon, ps, cas_act)) continue;

        AtomicISMCTS mcts;
        ISMCTSConfig scfg{};
        scfg.simulations = 1;
        scfg.use_one_turn_win = false;
        scfg.use_expectimax = false;
        scfg.use_gen0_bootstrap = false;
        scfg.fpu_reduction = 0.12f;
        scfg.collect_step_trace = true;
        scfg.temperature = 0.0f;
        FastRng rng(9001ULL + seed);
        ISMCTSResult res = mcts.search(obs, canon, &m, scfg, rng);
        if (res.visit_probs[cas_act] == 0.0f) {
            ObsFeatures feat;
            extract_observable_features(obs, canon, lmask, feat);
            float exp_fpu = std::clamp(m.net.eval_value(feat) - scfg.fpu_reduction, 0.0f, 1.0f);
            require(res.step_trace.valid, "FPU check step_trace invalid");
            require(std::fabs(res.step_trace.q_cas - exp_fpu) < 1e-5f,
                    "FPU fallback mismatch: got=" + std::to_string(res.step_trace.q_cas) +
                    " exp=" + std::to_string(exp_fpu));
            float exp_alt = std::min(res.step_trace.q_best, exp_fpu);
            require(std::fabs(res.step_trace.q_2nd - exp_alt) < 1e-5f,
                    "q_2nd n_vis==1 fallback mismatch: got=" + std::to_string(res.step_trace.q_2nd) +
                    " exp=" + std::to_string(exp_alt));
            require(std::fabs(res.step_trace.q_top50 - exp_alt) < 1e-5f,
                    "q_alt n_vis==1 fallback mismatch: got=" + std::to_string(res.step_trace.q_top50) +
                    " exp=" + std::to_string(exp_alt));
            fpu_checked = true;
        }
    }
    require(fpu_checked, "Failed to find N(a_Cas)==0 state for FPU fallback check");

    // 3. spare_clock_tiebreak default false & Q clamping to [0, 1]
    require(!ISMCTSConfig{}.spare_clock_tiebreak, "ISMCTSConfig::spare_clock_tiebreak must default to false");
    // 3b. SHA-256 known vectors
    {
        const std::string h_empty = sha256_bytes_hex(nullptr, 0);
        require(h_empty == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
                "SHA-256 empty mismatch: " + h_empty);
        const char* abc = "abc";
        const std::string h_abc = sha256_bytes_hex(reinterpret_cast<const uint8_t*>(abc), 3);
        require(h_abc == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
                "SHA-256 abc mismatch: " + h_abc);
    }
    {
        BoardContext ctx;
        GameState cur;
        create_initial_game_state(std_rs, 1001u, ctx, cur);
        int team_idx = -1;
        for (uint8_t i = 0; i < cur.chore_row.sz; ++i) {
            if (!CHORE_IS_ERRAND[cur.chore_row[i]]) { team_idx = i; break; }
        }
        uint8_t team_cid = 0;
        if (team_idx >= 0) {
            team_cid = cur.chore_row[static_cast<uint8_t>(team_idx)];
            for (uint8_t i = 0; i < cur.chore_row.sz; ++i) {
                if (static_cast<int>(i) == team_idx) continue;
                uint8_t c = cur.chore_row[i];
                cur.done_chores.push_back(c);
                cur.done_mask |= (1u << c);
            }
        } else {
            int d_idx = -1;
            for (uint8_t i = 0; i < cur.chore_deck.sz; ++i) {
                if (!CHORE_IS_ERRAND[cur.chore_deck[i]]) { d_idx = i; break; }
            }
            require(d_idx >= 0, "No team chore available for spare_clock_tiebreak test");
            team_cid = cur.chore_deck[static_cast<uint8_t>(d_idx)];
            for (uint8_t i = 0; i < cur.chore_row.sz; ++i) {
                uint8_t c = cur.chore_row[i];
                cur.done_chores.push_back(c);
                cur.done_mask |= (1u << c);
            }
            for (uint8_t i = 0; i < cur.chore_deck.sz; ++i) {
                if (static_cast<int>(i) == d_idx) continue;
                uint8_t c = cur.chore_deck[i];
                cur.done_chores.push_back(c);
                cur.done_mask |= (1u << c);
            }
            cur.chore_deck.clear();
        }
        while (!cur.chore_deck.empty()) {
            uint8_t c = cur.chore_deck.data[--cur.chore_deck.sz];
            cur.done_chores.push_back(c);
            cur.done_mask |= (1u << c);
        }
        cur.chore_row.clear();
        cur.chore_row.push_back(team_cid);
        uint8_t z = CHORE_START_ZONE[team_cid];
        uint8_t target_slot = ctx.zone_slots[z][0];
        cur.rooms_mask = set_room_state(cur.rooms_mask, target_slot, ROOM_CLEAR);
        cur.helper_pos[HELPER_ABBA] = target_slot;
        cur.helper_pos[HELPER_NAEL] = target_slot;
        cur.active_helper = HELPER_ABBA;
        cur.actions_remaining = 2;
        cur.phase = Phase::TURN;
        std::string verr;
        require(verify_72_cards(ctx, cur, &verr), "spare_clock_tiebreak state 72-card fail: " + verr);

        ObservableState obs = to_observable(ctx, cur);
        TurnCanonState canon{};
        AtomicISMCTS mcts;
        ISMCTSConfig scfg{};
        scfg.simulations = 32;
        scfg.spare_clock_tiebreak = true;
        scfg.collect_step_trace = true;
        scfg.use_one_turn_win = false;
        scfg.use_expectimax = false;
        scfg.use_gen0_bootstrap = false;
        scfg.temperature = 0.0f;
        FastRng rng(424242ULL);
        ISMCTSResult res = mcts.search(obs, canon, &m, scfg, rng);
        auto chk01 = [](float v, const char* name) {
            require(v >= 0.0f && v <= 1.0f, std::string(name) + " out of [0,1]: " + std::to_string(v));
        };
        chk01(res.root_q, "root_q");
        chk01(res.step_trace.q_best, "q_best");
        chk01(res.step_trace.q_2nd, "q_2nd");
        chk01(res.step_trace.q_top50, "q_top50");
        require(res.step_trace.q_cas == -1.0f ||
                (res.step_trace.q_cas >= 0.0f && res.step_trace.q_cas <= 1.0f),
                "q_cas out of range");
    }

    // 4. eval_validation_wr thread invariance (1 vs 4 threads)
    double wr1 = eval_validation_wr(std_rs, 1001u, 8, 12, 1, m);
    double wr4 = eval_validation_wr(std_rs, 1001u, 8, 12, 4, m);
    require(wr1 == wr4, "eval_validation_wr thread mismatch: t1=" + std::to_string(wr1) + " t4=" + std::to_string(wr4));

    std::cout << "[PASS] Phase 1A internal invariants verified\n";
}

void run_coop_fuzz_configs(int n) {
    require(n > 0, "--fuzz-configs requires N > 0");
    FastRng rng(20261227ULL);
    int invar_checked = 0;

    for (int i = 0; i < n; ++i) {
        RuleSet rs;
        rs.set_name("fuzz_" + std::to_string(i));
        rs.difficulty = static_cast<Difficulty>(rng.next_below(3));
        rs.total_chores = static_cast<uint8_t>(6 + rng.next_below(13)); // [6, 18]
        uint8_t max_row = std::min<uint8_t>(6, rs.total_chores);
        rs.chore_row_target = static_cast<uint8_t>(1 + rng.next_below(max_row));
        rs.refill_timing = static_cast<RefillTiming>(rng.next_below(2));
        rs.clock_length = static_cast<uint8_t>(3 + rng.next_below(7)); // [3, 9]

        // Disjoint random clutter / blocked slots
        uint8_t slots[9] = {0, 1, 2, 3, 4, 5, 6, 7, 8};
        rng.shuffle(slots, 9);
        rs.starting_clutter_count = static_cast<uint8_t>(rng.next_below(4)); // [0, 3]
        rs.starting_blocked_count = static_cast<uint8_t>(rng.next_below(3)); // [0, 2]
        for (uint8_t k = 0; k < rs.starting_clutter_count; ++k) rs.starting_clutter_slots[k] = slots[k];
        for (uint8_t k = 0; k < rs.starting_blocked_count; ++k) {
            rs.starting_blocked_slots[k] = slots[rs.starting_clutter_count + k];
        }
        rs.setup_slowdown_flips = static_cast<uint8_t>(rng.next_below(3));

        rs.max_aviel_in_play = static_cast<uint8_t>(rng.next_below(4)); // [0, 3]
        uint8_t max_tools = static_cast<uint8_t>(7 + rs.max_aviel_in_play);
        rs.starting_toolbox_count = static_cast<uint8_t>(rng.next_below(std::min<uint8_t>(4, max_tools + 1)));
        uint8_t rem_tools = static_cast<uint8_t>(max_tools - rs.starting_toolbox_count);
        rs.event_deck_tool_count = static_cast<uint8_t>(rng.next_below(std::min<uint8_t>(6, rem_tools + 1)));
        if (rng.next_below(2) == 0) {
            rs.toolbox_cap = -1;
        } else {
            uint8_t lo = std::max<uint8_t>(1, rs.starting_toolbox_count);
            rs.toolbox_cap = static_cast<int8_t>(lo + rng.next_below(11 - lo));
        }
        rs.box_time_flies = (rng.next_below(2) != 0);
        rs.helpers_start_together_slot = (rng.next_below(2) == 0) ? -1 : static_cast<int8_t>(rng.next_below(9));

        rs.zone_blocked_lockout = (rng.next_below(2) != 0);
        if (rng.next_below(2) == 0) {
            rs.max_blocked_meltdown = -1;
        } else {
            int lo = std::max<int>(4, static_cast<int>(rs.starting_blocked_count) + 2);
            rs.max_blocked_meltdown = (lo <= 9) ? static_cast<int8_t>(lo + rng.next_below(10 - lo)) : -1;
        }
        rs.zone_overflow_rule = static_cast<ZoneOverflowRule>(rng.next_below(4));
        rs.clean_house_to_win = static_cast<CleanHouseWin>(rng.next_below(4));
        rs.errand_carry_limit = (rng.next_below(2) == 0) ? -1 : static_cast<int8_t>(1 + rng.next_below(4));
        rs.event_draw_on_clock_remaining = (rng.next_below(2) == 0) ? -1 : static_cast<int8_t>(rng.next_below(rs.clock_length + 1));
        rs.extra_event_on_mekimi_turn = (rng.next_below(2) != 0);
        rs.end_of_round_blocked_tax_threshold = (rng.next_below(2) == 0) ? -1 : static_cast<int8_t>(1 + rng.next_below(9));
        rs.reshuffle_penalty = static_cast<ReshufflePenalty>(rng.next_below(3));
        rs.telegraphed_next_event = (rng.next_below(2) != 0);
        rs.priority_leftmost_mission = static_cast<PriorityLeftmostRule>(rng.next_below(3));
        rs.blocked_stops_movement = (rng.next_below(2) != 0);
        rs.balagan_spillover = (rng.next_below(2) != 0);
        rs.one_more_thing = (rng.next_below(2) != 0);
        rs.baton_pass = (rng.next_below(2) != 0);
        rs.rush_hour_surge = (rng.next_below(2) != 0);
        rs.double_or_nothing = (rng.next_below(2) != 0);

        rs.validate();
        RuleSet rs2 = RuleSet::from_json(parse_json(rs.to_json()));
        require(rs2 == rs, "Co-op fuzz JSON round-trip mismatch on " + std::string(rs.name));

        BoardContext ctx;
        GameState cur;
        create_initial_game_state(rs, static_cast<uint32_t>(20000 + i), ctx, cur);
        TurnCanonState canon{};
        std::string err;
        bool did_invar = false;

        for (int step = 0; step < 400 && cur.phase != Phase::WON && cur.phase != Phase::LOST; ++step) {
            require(verify_72_cards(ctx, cur, &err),
                    "Co-op fuzz 72-card fail on " + std::string(rs.name) + ": " + err);
            if (cur.phase == Phase::TURN || cur.phase == Phase::SUBSTEP) {
                ObservableState obs = to_observable(ctx, cur);
                if (!did_invar && step >= 3) {
                    GameState pert = cur;
                    uint8_t s0 = std::min(pert.surge_layer_sz[0], pert.event_deck.sz);
                    uint8_t s1 = std::min(pert.surge_layer_sz[1], static_cast<uint8_t>(pert.event_deck.sz - s0));
                    uint8_t fix0 = (rs.telegraphed_next_event && pert.event_deck.sz > 0) ? 1 : 0;
                    if (s0 > fix0 + 1) rng.shuffle(pert.event_deck.data + fix0, static_cast<uint8_t>(s0 - fix0));
                    uint8_t l1_start = std::max(s0, fix0);
                    if (s0 + s1 > l1_start + 1) {
                        rng.shuffle(pert.event_deck.data + l1_start, static_cast<uint8_t>(s0 + s1 - l1_start));
                    }
                    uint8_t rem_start = std::max(static_cast<uint8_t>(s0 + s1), fix0);
                    if (pert.event_deck.sz > rem_start + 1) {
                        rng.shuffle(pert.event_deck.data + rem_start, static_cast<uint8_t>(pert.event_deck.sz - rem_start));
                    }
                    if (pert.chore_deck.sz > 1) rng.shuffle(pert.chore_deck.data, pert.chore_deck.sz);
                    pert.seed ^= 0xCAFEBABEu;
                    ObservableState pobs = to_observable(ctx, pert);
                    require(pobs == obs, "Co-op fuzz hidden-deck leak on " + std::string(rs.name));

                    AtomicISMCTS m1, m2;
                    ISMCTSConfig icfg{};
                    icfg.simulations = 16;
                    icfg.use_gen0_bootstrap = true;
                    icfg.use_expectimax = false;
                    icfg.temperature = 0.0f;
                    FastRng r1(55555ULL + static_cast<uint64_t>(i));
                    FastRng r2(55555ULL + static_cast<uint64_t>(i));
                    ISMCTSResult res1 = m1.search(obs, canon, nullptr, icfg, r1);
                    ISMCTSResult res2 = m2.search(pobs, canon, nullptr, icfg, r2);
                    require(res1.chosen_action == res2.chosen_action && res1.root_q == res2.root_q,
                            "Co-op fuzz ISMCTS invariance fail on " + std::string(rs.name));
                    did_invar = true;
                    ++invar_checked;
                }
                SmallVec<uint8_t, 32> acts;
                get_canonical_actions(obs, canon, acts);
                require(!acts.empty(), "Co-op fuzz empty actions on " + std::string(rs.name));
                uint8_t pick = acts[static_cast<uint8_t>(rng.next_below(acts.sz))];
                require(apply_canonical_action(ctx, cur, canon, pick),
                        "Co-op fuzz apply failed on " + std::string(rs.name));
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
    std::cout << "[PASS] Co-op fuzz-configs verified: " << n << " configs, "
              << invar_checked << " invariance checks\n";
}

void run_phase1b_tests() {
    // 1. Step-0 identity (< 1e-6) across 50 diverse observable states
    {
        MiniAlphaZeroModel m1, m2;
        std::string mpath = "sim/runs/wave10/maz2_gen4_coop.bin";
        if (!m1.load(mpath)) {
            mpath = "../sim/runs/wave10/maz2_gen4_coop.bin";
            require(m1.load(mpath), "Failed to load Wave 10 MAZ2 checkpoint for Step-0 identity check");
        }
        require(m2.load(mpath), "Failed to load second copy of Wave 10 MAZ2 checkpoint");

        // Zero-LR AdamW update must preserve weights and outputs within < 1e-6
        AdamWState opt0;
        opt0.init(GridResNet::PARAM_COUNT);
        std::vector<float> dummy_grads(GridResNet::PARAM_COUNT, 0.5f);
        std::vector<float> base_copy = m2.net.params;
        opt0.update(m2.net.params, dummy_grads, 0.0f, 3e-4f, 1.5f, GridResNet::OFF_W_TRUNK, 0.25f, &base_copy, 0.0f);

        int states_checked = 0;
        float max_v_diff = 0.0f;
        float max_p_diff = 0.0f;
        RuleSet rs_std = get_ruleset("crunch3_only_final", Difficulty::STANDARD);
        RuleSet rs_hard = get_ruleset("crunch3_only_final", Difficulty::HARD);
        for (int g = 0; g < 15 && states_checked < 50; ++g) {
            const RuleSet& rs = (g % 2 == 0) ? rs_std : rs_hard;
            BoardContext ctx;
            GameState cur;
            create_initial_game_state(rs, static_cast<uint32_t>(7100 + g), ctx, cur);
            TurnCanonState canon{};
            int cap_this_game = 0;
            for (int step = 0; step < 120 && cur.phase != Phase::WON && cur.phase != Phase::LOST && states_checked < 50; ++step) {
                if (cur.phase == Phase::TURN) {
                    ObservableState obs = to_observable(ctx, cur);
                    SmallVec<uint8_t, 32> acts;
                    uint64_t lmask = 0;
                    get_canonical_actions(obs, canon, acts, &lmask);
                    if (!acts.empty() && cap_this_game < 5 && (step % 3 == 0)) {
                        ObsFeatures feat;
                        extract_observable_features(obs, canon, lmask, feat);
                        float v1 = 0.0f, v2 = 0.0f;
                        float p1[NUM_CANONICAL_ACTIONS]{}, p2[NUM_CANONICAL_ACTIONS]{};
                        m1.net.eval_both(feat, lmask, v1, p1);
                        m2.net.eval_both(feat, lmask, v2, p2);
                        max_v_diff = std::max(max_v_diff, std::fabs(v1 - v2));
                        for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) {
                            max_p_diff = std::max(max_p_diff, std::fabs(p1[a] - p2[a]));
                        }
                        ++states_checked;
                        ++cap_this_game;
                    }
                    PlanStep ps = choose_casual_step(obs);
                    uint8_t act = ACT_END_TURN;
                    if (map_casual_step_to_canonical(ctx, obs, canon, ps, act)) {
                        if (!apply_canonical_action(ctx, cur, canon, act)) apply_end_turn_actions(ctx, cur);
                    } else {
                        GameTelemetry dummy{};
                        if (!apply_plan_step_with_telemetry(ctx, cur, ps, dummy)) apply_end_turn_actions(ctx, cur);
                        canon.reset_for_new_turn();
                    }
                } else if (cur.phase == Phase::SUBSTEP) {
                    if (!apply_canonical_action(ctx, cur, canon, ACT_IC_CONFIRM)) cancel_substep(cur);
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
        require(states_checked == 50, "Expected 50 states checked, got " + std::to_string(states_checked));
        require(max_v_diff < 1e-6f && max_p_diff < 1e-6f, "Step-0 identity diff exceeded 1e-6");
        std::cout << "[PASS] phase1b_step0_identity_50 (states=" << states_checked
                  << ", max_v_diff=" << max_v_diff << ", max_p_diff=" << max_p_diff << ")\n";
    }

    // 2. Differential trunk LR slice check: [OFF_W_SLOT, OFF_W_TRUNK) = 0.25x vs [OFF_W_TRUNK, PARAM_COUNT) = 1.0x
    {
        FastRng rng(12345ULL);
        GridResNet net;
        net.init(rng);
        std::vector<float> p_before = net.params;
        std::vector<float> grads(GridResNet::PARAM_COUNT, 1.0f);
        AdamWState opt;
        opt.init(GridResNet::PARAM_COUNT);
        const float lr = 1.0e-3f;
        opt.update(net.params, grads, lr, 0.0f, 1.5f, GridResNet::OFF_W_TRUNK, 0.25f, nullptr, 0.0f);

        const float head_delta = p_before[GridResNet::OFF_W_TRUNK] - net.params[GridResNet::OFF_W_TRUNK];
        const float trunk_boundary_delta = p_before[GridResNet::OFF_W_TRUNK - 1] - net.params[GridResNet::OFF_W_TRUNK - 1];
        require(head_delta > 0.9e-3f && head_delta < 1.1e-3f, "Unexpected head step magnitude");
        require(std::fabs(trunk_boundary_delta / head_delta - 0.25f) < 1e-4f,
                "Boundary OFF_W_TRUNK - 1 did not scale by 0.25x");

        float max_ratio_err = 0.0f;
        for (size_t i = 0; i < GridResNet::PARAM_COUNT; ++i) {
            float d = p_before[i] - net.params[i];
            float expected_ratio = (i < GridResNet::OFF_W_TRUNK) ? 0.25f : 1.0f;
            float err = std::fabs((d / head_delta) - expected_ratio);
            if (err > max_ratio_err) max_ratio_err = err;
        }
        require(max_ratio_err < 1e-4f, "Differential trunk LR slice mismatch, max_ratio_err=" + std::to_string(max_ratio_err));
        std::cout << "[PASS] phase1b_diff_trunk_lr (trunk_end=" << GridResNet::OFF_W_TRUNK
                  << ", max_ratio_err=" << max_ratio_err << ")\n";
    }

    // 3. Zero-gradient L2-SP anchor: preserves RMSNorm gammas at 1.0 and pulls perturbed params toward theta_base
    {
        FastRng rng(67890ULL);
        GridResNet net;
        net.init(rng);
        const std::vector<float> theta_base = net.params;
        std::vector<float> p_std = theta_base;
        std::vector<float> p_l2sp = theta_base;

        const size_t idx_pos = GridResNet::OFF_W_TRUNK + 7;
        const size_t idx_neg = GridResNet::OFF_W_VAL + 3;
        const float delta_pos = 0.25f;
        const float delta_neg = -0.40f;
        p_l2sp[idx_pos] = theta_base[idx_pos] + delta_pos;
        p_l2sp[idx_neg] = theta_base[idx_neg] + delta_neg;

        std::vector<float> zero_grads(GridResNet::PARAM_COUNT, 0.0f);
        AdamWState opt_std, opt_l2sp;
        opt_std.init(GridResNet::PARAM_COUNT);
        opt_l2sp.init(GridResNet::PARAM_COUNT);
        const float lr = 0.1f;
        const float lam = 0.05f;
        opt_std.update(p_std, zero_grads, lr, lam, 2.0f);
        opt_l2sp.update(p_l2sp, zero_grads, lr, 0.0f, 2.0f, 0u, 1.0f, &theta_base, lam);

        // Standard WD shrinks RMSNorm gammas away from 1.0 toward 0.0
        const size_t first_gs = GridResNet::OFF_BLOCKS + GridResNet::BLK_OFF_GS;
        require(p_std[first_gs] < 0.996f, "Expected standard WD to decay RMSNorm gamma toward 0");

        // L2-SP preserves all RMSNorm gammas at 1.0 (since gamma == theta_base)
        float max_gamma_drift = 0.0f;
        for (int b = 0; b < MAZ2_BLOCKS; ++b) {
            size_t bo = GridResNet::OFF_BLOCKS + static_cast<size_t>(b) * GridResNet::BLOCK_SZ;
            for (int d = 0; d < MAZ2_D; ++d) {
                max_gamma_drift = std::max(max_gamma_drift, std::fabs(p_l2sp[bo + GridResNet::BLK_OFF_GS + d] - 1.0f));
                max_gamma_drift = std::max(max_gamma_drift, std::fabs(p_l2sp[bo + GridResNet::BLK_OFF_GG + d] - 1.0f));
            }
        }
        require(max_gamma_drift < 1e-6f, "L2-SP drifted RMSNorm gammas away from 1.0");

        // Perturbed parameters pull strictly toward theta_base by -lr * lam * delta
        const float exp_pos = theta_base[idx_pos] + delta_pos * (1.0f - lr * lam);
        const float exp_neg = theta_base[idx_neg] + delta_neg * (1.0f - lr * lam);
        require(std::fabs(p_l2sp[idx_pos] - exp_pos) < 1e-6f, "L2-SP positive perturbation pull mismatch");
        require(std::fabs(p_l2sp[idx_neg] - exp_neg) < 1e-6f, "L2-SP negative perturbation pull mismatch");
        std::cout << "[PASS] phase1b_l2sp_anchor (max_gamma_drift=" << max_gamma_drift << ")\n";
    }

    // 4. Gen-1 pure terminal z vs Gen-2 blended value target
    {
        float ft_g1_loss = compute_value_target(1, true, true, 0.0f, 0.92f);
        float ft_g1_win = compute_value_target(1, true, true, 1.0f, 0.11f);
        float ft_g2_full = compute_value_target(2, true, true, 0.0f, 0.92f);
        float ft_g2_fast = compute_value_target(2, true, false, 0.0f, 0.92f);
        float scr_g1_full = compute_value_target(1, false, true, 0.0f, 0.80f);
        require(ft_g1_loss == 0.0f && ft_g1_win == 1.0f, "Fine-tune Gen-1 target_v must be pure terminal z in {0, 1}");
        require(std::fabs(ft_g2_full - 0.46f) < 1e-6f, "Fine-tune Gen-2 full target_v must blend 0.5*z + 0.5*root_q");
        require(ft_g2_fast == 0.0f, "Fine-tune Gen-2 fast target_v must be z");
        require(std::fabs(scr_g1_full - 0.40f) < 1e-6f, "Scratch Gen-1 full target_v changed unexpectedly");
        std::cout << "[PASS] phase1b_gen1_pure_z_target\n";
    }

    // 5. --skip-gen0-safe fine-tune cosine LR schedule (2.5e-4 -> 5e-5) + scratch preservation
    {
        float ft1_single = compute_gen_lr(1, 1, true, true, 1.0f);
        require(std::isfinite(ft1_single) && std::fabs(ft1_single - 2.5e-4f) < 1e-7f, "Single-gen skip-gen0 LR mismatch");
        float ft4_g1 = compute_gen_lr(1, 4, true, true, 1.0f);
        float ft4_g2 = compute_gen_lr(2, 4, true, true, 1.0f);
        float ft4_g3 = compute_gen_lr(3, 4, true, true, 1.0f);
        float ft4_g4 = compute_gen_lr(4, 4, true, true, 1.0f);
        require(std::fabs(ft4_g1 - 2.5e-4f) < 1e-7f && std::fabs(ft4_g4 - 5.0e-5f) < 1e-7f, "4-gen fine-tune cosine endpoints mismatch");
        require(ft4_g1 > ft4_g2 && ft4_g2 > ft4_g3 && ft4_g3 > ft4_g4, "Fine-tune cosine LR not strictly decreasing");
        require(compute_gen_lr(1, 4, true, true, 0.0f) == 0.0f, "lr_scale=0 must yield 0.0");
        require(std::fabs(compute_gen_lr(1, 4, true, true, 2.0f) - 5.0e-4f) < 1e-7f, "lr_scale=2 scaling mismatch");

        // Scratch schedule preserved
        require(std::fabs(compute_gen_lr(0, 8, false, false, 1.0f) - 8.0e-4f) < 1e-7f, "Scratch Gen 0 LR mismatch");
        require(std::fabs(compute_gen_lr(1, 8, false, false, 1.0f) - 5.0e-4f) < 1e-7f, "Scratch Gen 1 LR mismatch");
        require(std::fabs(compute_gen_lr(7, 8, false, false, 1.0f) - 1.0e-4f) < 1e-7f, "Scratch final Gen LR mismatch");
        std::cout << "[PASS] phase1b_finetune_gen_lr\n";
    }
}

void run_phase5_tests() {
    auto req = [](bool cond, const std::string& msg) {
        if (!cond) throw std::runtime_error("Phase 5 test failed: " + msg);
    };

    MiniAlphaZeroModel base;
    std::string mpath = "sim/runs/wave10/maz2_gen4_coop.bin";
    if (!base.load(mpath)) {
        mpath = "../sim/runs/wave10/maz2_gen4_coop.bin";
        req(base.load(mpath), "Failed to load Wave 10 MAZ2 checkpoint");
    }

    constexpr int WS = 36, WG = 160, WA = 54;
    const size_t w_slot_sz = size_t(MAZ2_D) * WS;
    const size_t w_glob_sz = size_t(MAZ2_D) * WG;
    const size_t off_b_slot = w_slot_sz;
    const size_t off_w_glob = off_b_slot + GridResNet::B_SLOT_SZ;
    const size_t off_b_glob = off_w_glob + w_glob_sz;
    const size_t off_blocks = off_b_glob + GridResNet::B_GLOB_SZ;
    const size_t off_w_trunk = off_blocks + size_t(MAZ2_BLOCKS) * GridResNet::BLOCK_SZ;
    const size_t off_b_trunk = off_w_trunk + GridResNet::W_TRUNK_SZ;
    const size_t off_w_val = off_b_trunk + GridResNet::B_TRUNK_SZ;
    const size_t off_b_val = off_w_val + GridResNet::W_VAL_SZ;
    const size_t off_w_ps1 = off_b_val + GridResNet::B_VAL_SZ;
    const size_t off_b_ps1 = off_w_ps1 + GridResNet::W_PS1_SZ;
    const size_t off_w_ps2 = off_b_ps1 + GridResNet::B_PS1_SZ;
    const size_t off_b_ps2 = off_w_ps2 + GridResNet::W_PS2_SZ;
    const size_t off_w_pg = off_b_ps2 + GridResNet::B_PS2_SZ;
    const size_t off_b_pg = off_w_pg + size_t(WA) * MAZ2_TRUNK_HID;
    const size_t wide_total = off_b_pg + WA;
    req(wide_total == maz2_param_count_for_dims(WS, WG, WA), "Wide MAZ2 param count mismatch");

    std::vector<float> wp;
    req(load_partial_maz2_params(base.net.params, 32, 144, 46, wp, WS, WG, WA), "load_partial_maz2_params failed");
    req(wp.size() == wide_total, "Unexpected wide parameter vector size");

    // Verify all newly introduced columns & action rows are exact 0.0f
    for (int r = 0; r < MAZ2_D; ++r) {
        for (int c = 32; c < WS; ++c) req(wp[size_t(r) * WS + c] == 0.0f, "W_SLOT spare col not zero");
        for (int c = 144; c < WG; ++c) req(wp[off_w_glob + size_t(r) * WG + c] == 0.0f, "W_GLOB spare col not zero");
    }
    for (int a = 46; a < WA; ++a) {
        req(wp[off_b_pg + a] == 0.0f, "B_PG spare bias not zero");
        for (int i = 0; i < MAZ2_TRUNK_HID; ++i) req(wp[off_w_pg + size_t(a) * MAZ2_TRUNK_HID + i] == 0.0f, "W_PG spare row not zero");
    }

    auto rms_norm_local = [](const float* x, const float* gamma, float* y, int D) {
        float ss = 0.0f;
        for (int i = 0; i < D; ++i) ss += x[i] * x[i];
        float ir = 1.0f / std::sqrt(ss * (1.0f / float(D)) + 1e-5f);
        for (int i = 0; i < D; ++i) y[i] = x[i] * ir * gamma[i];
    };
    auto eval_wide = [&](const ObsFeatures& feat, float slot_spare[9][4], float glob_spare[16],
                         float& out_v, float out_logits[64], float out_spare[8],
                         float out_trunk_h[MAZ2_TRUNK_HID], float out_d_H0[9][MAZ2_D], float out_d_g0[MAZ2_D],
                         bool save_act) {
        (void)out_d_H0; (void)out_d_g0; (void)save_act;
        constexpr int D = MAZ2_D;
        constexpr float inv9 = 1.0f / 9.0f;
        int zc[4]{};
        for (int sl = 0; sl < 9; ++sl) ++zc[feat.room_zones[sl] & 3u];
        float H[2][9][D]{}, g[2][D]{};
        for (int sl = 0; sl < 9; ++sl) {
            for (int o = 0; o < D; ++o) {
                float s = wp[off_b_slot + o];
                const float* row = wp.data() + size_t(o) * WS;
                for (int i = 0; i < 32; ++i) s += row[i] * feat.slot_x[sl][i];
                for (int i = 0; i < 4; ++i) s += row[32 + i] * slot_spare[sl][i];
                H[0][sl][o] = s > 0.0f ? s : 0.0f;
            }
        }
        for (int o = 0; o < D; ++o) {
            float s = wp[off_b_glob + o];
            const float* row = wp.data() + off_w_glob + size_t(o) * WG;
            for (int i = 0; i < 144; ++i) s += row[i] * feat.glob_x[i];
            for (int i = 0; i < 16; ++i) s += row[144 + i] * glob_spare[i];
            g[0][o] = s > 0.0f ? s : 0.0f;
        }
        static constexpr uint8_t ON[9][4] = {{1,3,0,0},{0,2,4,0},{1,5,0,0},{0,4,6,0},{1,3,5,7},{2,4,8,0},{3,7,0,0},{4,6,8,0},{5,7,0,0}};
        static constexpr uint8_t OC[9] = {2,3,2,3,4,3,2,3,2};
        for (int b = 0; b < MAZ2_BLOCKS; ++b) {
            const float(*Hin)[D] = H[b & 1];
            const float* gin = g[b & 1];
            float(*Hout)[D] = H[(b + 1) & 1];
            float* gout = g[(b + 1) & 1];
            const float* bp = wp.data() + off_blocks + size_t(b) * GridResNet::BLOCK_SZ;
            const float* w1 = bp + GridResNet::BLK_OFF_W1;
            const float* wg = bp + GridResNet::BLK_OFF_WG;
            const float* b1 = bp + GridResNet::BLK_OFF_B1;
            const float* w2 = bp + GridResNet::BLK_OFF_W2;
            const float* b2 = bp + GridResNet::BLK_OFF_B2;
            const float* gs = bp + GridResNet::BLK_OFF_GS;
            const float* wgu = bp + GridResNet::BLK_OFF_WGU;
            const float* bgu = bp + GridResNet::BLK_OFF_BGU;
            const float* gg = bp + GridResNet::BLK_OFF_GG;
            float zsum[4][D]{};
            for (int sl = 0; sl < 9; ++sl) {
                uint8_t z = feat.room_zones[sl] & 3u;
                for (int i = 0; i < D; ++i) zsum[z][i] += Hin[sl][i];
            }
            float gb[D]{};
            for (int o = 0; o < D; ++o) {
                float s = b1[o];
                for (int i = 0; i < D; ++i) s += wg[size_t(o) * D + i] * gin[i];
                gb[o] = s;
            }
            for (int sl = 0; sl < 9; ++sl) {
                float x[3 * D];
                uint8_t z = feat.room_zones[sl] & 3u;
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
                rms_norm_local(res, gs, Hout[sl], D);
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
            rms_norm_local(rg, gg, gout, D);
        }
        const float(*HL)[D] = H[MAZ2_BLOCKS & 1];
        const float* gL = g[MAZ2_BLOCKS & 1];
        float tin[MAZ2_TRUNK_IN];
        for (int i = 0; i < D; ++i) {
            float sm = 0.0f, mx = HL[0][i];
            for (int sl = 0; sl < 9; ++sl) { sm += HL[sl][i]; if (HL[sl][i] > mx) mx = HL[sl][i]; }
            tin[i] = sm * inv9;
            tin[D + i] = mx;
            tin[2 * D + i] = gL[i];
            tin[3 * D + i] = HL[feat.active_slot][i];
        }
        for (int o = 0; o < MAZ2_TRUNK_HID; ++o) {
            float s = wp[off_b_trunk + o];
            for (int i = 0; i < MAZ2_TRUNK_IN; ++i) s += wp[off_w_trunk + size_t(o) * MAZ2_TRUNK_IN + i] * tin[i];
            out_trunk_h[o] = s > 0.0f ? s : 0.0f;
        }
        float vz = wp[off_b_val];
        for (int i = 0; i < MAZ2_TRUNK_HID; ++i) vz += wp[off_w_val + i] * out_trunk_h[i];
        out_v = vz >= 0.0f ? (1.0f / (1.0f + std::exp(-vz))) : (std::exp(vz) / (1.0f + std::exp(vz)));

        float hp[MAZ2_SLOT_HEAD_HID];
        for (int k = 0; k < MAZ2_SLOT_HEAD_HID; ++k) {
            float s = wp[off_b_ps1 + k];
            const float* w1h = wp.data() + off_w_ps1 + size_t(k) * MAZ2_SLOT_HEAD_IN + D;
            for (int i = 0; i < MAZ2_TRUNK_HID; ++i) s += w1h[i] * out_trunk_h[i];
            hp[k] = s;
        }
        for (int sl = 0; sl < 9; ++sl) {
            float s0 = wp[off_b_ps2], s1 = wp[off_b_ps2 + 1];
            for (int k = 0; k < MAZ2_SLOT_HEAD_HID; ++k) {
                float pre = hp[k];
                const float* w1e = wp.data() + off_w_ps1 + size_t(k) * MAZ2_SLOT_HEAD_IN;
                for (int i = 0; i < D; ++i) pre += w1e[i] * HL[sl][i];
                float a = pre > 0.0f ? pre : 0.0f;
                s0 += wp[off_w_ps2 + k] * a;
                s1 += wp[off_w_ps2 + MAZ2_SLOT_HEAD_HID + k] * a;
            }
            out_logits[sl] = s0;
            out_logits[9 + sl] = s1;
        }
        for (int a = 0; a < 46; ++a) {
            float s = wp[off_b_pg + a];
            const float* row = wp.data() + off_w_pg + size_t(a) * MAZ2_TRUNK_HID;
            for (int i = 0; i < MAZ2_TRUNK_HID; ++i) s += row[i] * out_trunk_h[i];
            out_logits[18 + a] = s;
        }
        for (int k = 0; k < 8; ++k) {
            int a = 46 + k;
            float s = wp[off_b_pg + a];
            const float* row = wp.data() + off_w_pg + size_t(a) * MAZ2_TRUNK_HID;
            for (int i = 0; i < MAZ2_TRUNK_HID; ++i) s += row[i] * out_trunk_h[i];
            out_spare[k] = s;
        }
    };

    // 1. Step-0 identity across 50 real states WITH non-zero spare inputs
    RuleSet rs = get_ruleset("crunch3_only_final", Difficulty::STANDARD);
    float max_diff = 0.0f;
    int checked = 0;
    float slot_sp[9][4], glob_sp[16];
    for (int sl = 0; sl < 9; ++sl) for (int i = 0; i < 4; ++i) slot_sp[sl][i] = 0.73f * float(i + 1) - 0.15f * float(sl);
    for (int i = 0; i < 16; ++i) glob_sp[i] = -0.41f + 0.07f * float(i);
    ObsFeatures saved_feat{};
    float saved_th[MAZ2_TRUNK_HID]{};
    for (uint32_t sd = 9101u; sd < 9125u && checked < 50; ++sd) {
        BoardContext ctx; GameState s;
        create_initial_game_state(rs, sd, ctx, s);
        TurnCanonState tc{};
        for (int st = 0; st < 20 && checked < 50 && s.phase != Phase::WON && s.phase != Phase::LOST; ++st) {
            if (s.phase == Phase::TURN) {
                ObservableState obs = to_observable(ctx, s);
                SmallVec<uint8_t, 32> acts; uint64_t lmask = 0;
                get_canonical_actions(obs, tc, acts, &lmask);
                ObsFeatures feat; extract_observable_features(obs, tc, lmask, feat);
                float v_b = base.net.eval_value(feat);
                float l_b[64]{}; base.net.eval_policy_logits(feat, l_b);
                float v_w = 0.0f, l_w[64]{}, sp_w[8]{}, th[MAZ2_TRUNK_HID]{};
                float v_z = 0.0f, l_z[64]{}, sp_z[8]{}, th_z[MAZ2_TRUNK_HID]{};
                float slot_zero[9][4]{}, glob_zero[16]{};
                eval_wide(feat, slot_sp, glob_sp, v_w, l_w, sp_w, th, nullptr, nullptr, false);
                eval_wide(feat, slot_zero, glob_zero, v_z, l_z, sp_z, th_z, nullptr, nullptr, false);
                // Exact IEEE identity between non-zero spare inputs and zero spare inputs
                req(v_w == v_z, "Non-zero spare inputs changed value at Step 0");
                for (int a = 0; a < 64; ++a) req(l_w[a] == l_z[a], "Non-zero spare inputs changed logit at Step 0");
                // Agreement with NN_CXXFLAGS (-fassociative-math) compiled base model
                max_diff = std::max(max_diff, std::fabs(v_b - v_w));
                for (int a = 0; a < 64; ++a) max_diff = std::max(max_diff, std::fabs(l_b[a] - l_w[a]));
                for (int k = 0; k < 8; ++k) req(sp_w[k] == 0.0f, "Spare logit not exact 0.0 at Step 0");
                if (checked == 0) { saved_feat = feat; std::memcpy(saved_th, th, sizeof(saved_th)); }
                ++checked;
                PlanStep ps = choose_casual_step(obs);
                uint8_t act = ACT_END_TURN;
                if (map_casual_step_to_canonical(ctx, obs, tc, ps, act) && apply_canonical_action(ctx, s, tc, act)) {}
                else { apply_end_turn_actions(ctx, s); tc.reset_for_new_turn(); }
            } else if (s.phase == Phase::SUBSTEP) {
                if (!apply_canonical_action(ctx, s, tc, ACT_IC_CONFIRM)) cancel_substep(s);
            } else if (s.phase == Phase::EVENT_READY) {
                resolve_event_flip(ctx, s, nullptr);
            } else if (s.phase == Phase::EVENT_RESOLVED) {
                advance_after_event(ctx, s, nullptr); tc.reset_for_new_turn();
            }
        }
    }
    req(checked == 50, "Expected 50 states checked");
    req(max_diff < 1e-5f, "Wide MAZ2 vs fast-math base exceeded 1e-5: " + std::to_string(max_diff));
    std::cout << "[PASS] phase5_coop_load_partial_step0_50 (max_diff=" << max_diff << ")\n";

    // 2. Step-1 gradient check: spare W_SLOT cols, W_GLOB cols, W_PG rows, B_PG biases receive non-zero gradients
    {
        float eps = 1e-3f;
        float g_slot = 0.0f, g_glob = 0.0f, g_wpg = 0.0f;
        for (int o = 0; o < MAZ2_D; ++o) {
            float saved_w = wp[size_t(o) * WS + 32];
            wp[size_t(o) * WS + 32] = saved_w + eps;
            float vp = 0.0f, lp[64]{}, spp[8]{}, th[MAZ2_TRUNK_HID]{};
            eval_wide(saved_feat, slot_sp, glob_sp, vp, lp, spp, th, nullptr, nullptr, false);
            wp[size_t(o) * WS + 32] = saved_w - eps;
            float vm = 0.0f, lm[64]{}, spm[8]{};
            eval_wide(saved_feat, slot_sp, glob_sp, vm, lm, spm, th, nullptr, nullptr, false);
            wp[size_t(o) * WS + 32] = saved_w;
            g_slot = std::max(g_slot, std::fabs(vp - vm) / (2.0f * eps));

            float saved_g = wp[off_w_glob + size_t(o) * WG + 144];
            wp[off_w_glob + size_t(o) * WG + 144] = saved_g + eps;
            eval_wide(saved_feat, slot_sp, glob_sp, vp, lp, spp, th, nullptr, nullptr, false);
            wp[off_w_glob + size_t(o) * WG + 144] = saved_g - eps;
            eval_wide(saved_feat, slot_sp, glob_sp, vm, lm, spm, th, nullptr, nullptr, false);
            wp[off_w_glob + size_t(o) * WG + 144] = saved_g;
            g_glob = std::max(g_glob, std::fabs(vp - vm) / (2.0f * eps));
        }
        auto loss_pg = [&](int col, float dw, float db) {
            size_t wi = off_w_pg + 46 * MAZ2_TRUNK_HID + size_t(col);
            float svw = wp[wi], svb = wp[off_b_pg + 46];
            wp[wi] += dw; wp[off_b_pg + 46] += db;
            float vw = 0.0f, lw[64]{}, spw[8]{}, th[MAZ2_TRUNK_HID]{};
            eval_wide(saved_feat, slot_sp, glob_sp, vw, lw, spw, th, nullptr, nullptr, false);
            wp[wi] = svw; wp[off_b_pg + 46] = svb;
            return (spw[0] - 1.0f) * (spw[0] - 1.0f);
        };
        for (int i = 0; i < MAZ2_TRUNK_HID; ++i) {
            if (saved_th[i] > 0.0f) {
                g_wpg = std::max(g_wpg, std::fabs(loss_pg(i, eps, 0.0f) - loss_pg(i, -eps, 0.0f)) / (2.0f * eps));
                if (g_wpg > 1e-4f) break;
            }
        }
        float g_bpg = std::fabs(loss_pg(0, 0.0f, eps) - loss_pg(0, 0.0f, -eps)) / (2.0f * eps);
        req(g_slot > 1e-6f && g_glob > 1e-6f && g_wpg > 1e-6f && g_bpg > 1e-6f,
            "Spare param gradient check failed: slot=" + std::to_string(g_slot) +
            " glob=" + std::to_string(g_glob) + " wpg=" + std::to_string(g_wpg) + " bpg=" + std::to_string(g_bpg));
        std::cout << "[PASS] phase5_coop_spare_grad_nonzero\n";
    }

    // 3. v4 round-trip & strict shrink/corrupt rejection
    {
        std::string tmp_v4 = "/tmp/shabbat_p5_coop_v4_test.bin";
        std::string tmp_base_v4 = "/tmp/shabbat_p5_coop_base_v4.bin";
        req(save_maz2_v4_file(tmp_v4, wp, WS, WG, WA), "save_maz2_v4_file wide failed");
        req(save_maz2_v4_file(tmp_base_v4, base.net.params, 32, 144, 46), "save_maz2_v4_file base failed");

        // Reload same-dims v4 cleanly
        MiniAlphaZeroModel reloaded;
        req(reloaded.load_partial(tmp_base_v4), "Failed to load base-dims v4 via load_partial");
        req(reloaded.net.params == base.net.params, "Base-dims v4 reload mismatch");

        // Narrow model MUST reject wider v4
        MiniAlphaZeroModel narrow;
        req(!narrow.load_partial(tmp_v4), "Narrow model must reject wider v4 checkpoint");

        // Corrupt header/length must reject
        std::string tmp_bad = "/tmp/shabbat_p5_coop_bad.bin";
        { std::ofstream ofs(tmp_bad, std::ios::binary); uint32_t bad[6] = {0x4D415A32u, 4u, 123u, 32u, 144u, 46u}; ofs.write(reinterpret_cast<const char*>(bad), sizeof(bad)); }
        req(!narrow.load_partial(tmp_bad), "Corrupt v4 param count must fail");
        std::vector<float> shrunk;
        req(!load_partial_maz2_params(wp, WS, WG, WA, shrunk, 32, 144, 46), "Shrinking dims must fail");
        std::remove(tmp_v4.c_str());
        std::remove(tmp_base_v4.c_str());
        std::remove(tmp_bad.c_str());
        std::cout << "[PASS] phase5_coop_v4_roundtrip_and_reject\n";
    }
}

void test_iter3_track_b() {
    // 1. final_sprint_boost: 3 AP iff clock_remaining() <= 1, 2 AP when >= 2, zero diff when false
    RuleSet base = get_ruleset("crunch3_only_final", Difficulty::STANDARD);
    RuleSet sp = base;
    sp.final_sprint_boost = true;
    require(sp.to_json().find("\"final_sprint_boost\":true") != std::string::npos, "sprint to_json");
    RuleSet sp_rt = RuleSet::from_json(parse_json(sp.to_json()));
    require(sp_rt == sp, "sprint roundtrip");

    {
        BoardContext ctx_b, ctx_s;
        GameState sb, ss;
        create_initial_game_state(base, 4242, ctx_b, sb);
        create_initial_game_state(sp, 4242, ctx_s, ss);
        require(sb.actions_remaining == 2 && ss.actions_remaining == 2, "sprint initial AP == 2");
        require(ss.clock_remaining() >= 2, "sprint initial clock >= 2");

        // Force clock_remaining == 1 (flip all but 1 clock card) and advance to next turn
        ss.clock_flipped_count = static_cast<uint8_t>(ss.clock_row.sz - 1);
        ss.actions_remaining = 0;
        ss.phase = Phase::EVENT_RESOLVED;
        ss.turn_in_round = 1;
        require(advance_after_event(ctx_s, ss, nullptr), "sprint advance to turn 2");
        require(ss.clock_remaining() == 1 && ss.actions_remaining == 3, "sprint grants 3 AP at clock==1");

        // Compare base vs sprint=false identical state
        RuleSet base2 = base;
        base2.final_sprint_boost = false;
        BoardContext ctx_b2;
        GameState sb2;
        create_initial_game_state(base2, 4242, ctx_b2, sb2);
        require(sb.actions_remaining == sb2.actions_remaining && sb.rooms_mask == sb2.rooms_mask, "sprint off identity");
    }

    // 2. buddy_tidy_free: 0 AP iff mate shares room, 1 AP solo, keeps turn alive at 0 AP until clear
    RuleSet bt = base;
    bt.buddy_tidy_free = true;
    require(bt.to_json().find("\"buddy_tidy_free\":true") != std::string::npos, "buddytidy to_json");
    RuleSet bt_rt = RuleSet::from_json(parse_json(bt.to_json()));
    require(bt_rt == bt, "buddytidy roundtrip");

    {
        BoardContext ctx;
        GameState s;
        create_initial_game_state(bt, 4243, ctx, s);
        uint8_t active = s.active_helper;
        uint8_t slot = s.helper_pos[active];
        uint8_t mate = static_cast<uint8_t>((active + 1) % 4);
        // Move mate away first -> solo tidy costs 1 AP
        s.helper_pos[mate] = static_cast<uint8_t>((slot + 1) % 9);
        for (uint8_t h = 0; h < 4; ++h) {
            if (h != active) s.helper_pos[h] = static_cast<uint8_t>((slot + 1) % 9);
        }
        s.rooms_mask = set_room_state(s.rooms_mask, slot, ROOM_CLUTTERED);
        s.actions_remaining = 2;
        require(apply_tidy(ctx, s), "solo tidy legal");
        require(s.actions_remaining == 1, "solo tidy costs 1 AP");

        // Place mate in same room, set cluttered, 0 AP -> free action keeps turn alive & costs 0 AP
        s.helper_pos[mate] = slot;
        s.rooms_mask = set_room_state(s.rooms_mask, slot, ROOM_CLUTTERED);
        s.actions_remaining = 0;
        s.phase = Phase::TURN;
        require(has_any_free_action(ctx, s), "buddy_tidy keeps turn alive at 0 AP");
        std::vector<LegalActionEntry> leg;
        get_legal_actions(ctx, s, leg);
        bool saw_free_tidy = false;
        for (const auto& e : leg) {
            if (e.type == ActionType::TIDY_CLUTTERED && e.is_free) saw_free_tidy = true;
        }
        require(saw_free_tidy, "get_legal_actions emits free TIDY_CLUTTERED");
        require(apply_tidy(ctx, s), "buddy tidy succeeds at 0 AP");
        require(get_room_state(s.rooms_mask, slot) == ROOM_CLEAR, "buddy tidy clears room");
        require(s.actions_remaining == 0, "buddy tidy costs 0 AP");
        // Verify canonical_actions emits ACT_TIDY at 0 AP with mate present
        s.rooms_mask = set_room_state(s.rooms_mask, slot, ROOM_CLUTTERED);
        s.phase = Phase::TURN;
        TurnCanonState canon{};
        SmallVec<uint8_t, 32> cout;
        uint64_t cmask = 0;
        get_canonical_actions_from_state(ctx, s, canon, cout, &cmask);
        require((cmask & (1ULL << ACT_TIDY)) != 0, "canonical ACT_TIDY legal at 0 AP with mate");
    }

    // 3. Wave 5 / baseline 72-card conservation sanity over 30 seeds per new rule
    const bool modes[2][2] = {{true, false}, {false, true}};
    for (int m = 0; m < 2; ++m) {
        RuleSet r = base;
        r.final_sprint_boost = modes[m][0];
        r.buddy_tidy_free = modes[m][1];
        for (uint32_t seed = 6100; seed < 6130; ++seed) {
            BoardContext ctx;
            GameState cur;
            create_initial_game_state(r, seed, ctx, cur);
            TurnCanonState tc{};
            std::string err;
            for (int step = 0; step < 300 && cur.phase != Phase::WON && cur.phase != Phase::LOST; ++step) {
                require(verify_72_cards(ctx, cur, &err), "iter3 72-card conservation: " + err);
                if (cur.phase == Phase::TURN) {
                    ObservableState obs = to_observable(ctx, cur);
                    PlanStep ps = choose_casual_step(obs);
                    uint8_t act = ACT_END_TURN;
                    if (map_casual_step_to_canonical(ctx, obs, tc, ps, act) && apply_canonical_action(ctx, cur, tc, act)) {
                    } else {
                        apply_end_turn_actions(ctx, cur);
                        tc.reset_for_new_turn();
                    }
                } else if (cur.phase == Phase::SUBSTEP) {
                    if (!apply_canonical_action(ctx, cur, tc, ACT_IC_CONFIRM)) cancel_substep(cur);
                } else if (cur.phase == Phase::EVENT_READY) {
                    resolve_event_flip(ctx, cur, nullptr);
                } else if (cur.phase == Phase::EVENT_RESOLVED) {
                    advance_after_event(ctx, cur, nullptr);
                    tc.reset_for_new_turn();
                }
            }
        }
    }
    // 4. Wave 5 Clean-House rules: MAX_2_BLOCKED, calm_cleanup
    {
        RuleSet m2 = base;
        m2.clean_house_to_win = CleanHouseWin::MAX_2_BLOCKED;
        m2.calm_cleanup = true;
        RuleSet m2_rt = RuleSet::from_json(parse_json(m2.to_json()));
        require(m2_rt == m2, "wave5 cleanhouse roundtrip");

        BoardContext ctx;
        GameState s;
        create_initial_game_state(m2, 4244, ctx, s);
        s.chore_deck.clear();
        s.chore_row.clear();
        for (int h = 0; h < 4; ++h) s.carried_errands[h].clear();
        s.rooms_mask = 0;
        s.rooms_mask = set_room_state(s.rooms_mask, 0, ROOM_BLOCKED);
        s.rooms_mask = set_room_state(s.rooms_mask, 1, ROOM_BLOCKED);
        require(is_win_condition_met(ctx, s), "MAX_2_BLOCKED wins with 2 blocked");
        s.rooms_mask = set_room_state(s.rooms_mask, 2, ROOM_BLOCKED);
        require(!is_win_condition_met(ctx, s), "MAX_2_BLOCKED does not win with 3 blocked");

        // calm_cleanup overrides crunch when all chores done
        m2.event_draw_on_clock_remaining = 3;
        BoardContext ctx_c = BoardContext::make(ctx.room_ids, m2);
        s.clock_flipped_count = static_cast<uint8_t>(s.clock_row.sz - 2);  // clock_rem = 2 <= 3
        require(get_turn_event_draw_count(ctx_c, s) == 1, "calm_cleanup drops crunch to 1 event");
        s.chore_row.push_back(0);
        require(get_turn_event_draw_count(ctx_c, s) == 2, "calm_cleanup keeps crunch=2 before chores done");
    }

    std::cout << "[PASS] iter3_track_b (final_sprint_boost + buddy_tidy_free + wave5_cleanhouse): AP/free/roundtrip/72-card OK\n";
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc >= 2 && std::string(argv[1]) == "--phase1a-tests") {
            run_phase1a_tests();
            return 0;
        }
        if (argc >= 2 && std::string(argv[1]) == "--phase1b-tests") {
            run_phase1b_tests();
            return 0;
        }
        if (argc >= 2 && std::string(argv[1]) == "--phase5-tests") {
            run_phase5_tests();
            return 0;
        }
        if (argc >= 3 && std::string(argv[1]) == "--fuzz-configs") {
            run_coop_fuzz_configs(std::stoi(argv[2]));
            return 0;
        }
        if (argc >= 3 && std::string(argv[1]) == "--cross-parity") {
            run_cross_parity_batch(argv[2]);
            return 0;
        }
        if (argc >= 3 && std::string(argv[1]) == "--verify-crunch-parity") {
            run_crunch_golden_parity(argv[2]);
            return 0;
        }
        std::string golden = (argc >= 2) ? argv[1] : "../sim/tests/ts_parity_golden.json";
        std::cout << "=== Preparing for Shabbat C++20 Engine & Mini-AlphaZero Test Suite (sizeof(GameState)="
                  << sizeof(GameState) << " bytes) ===\n";
        run_ts_golden_parity(golden);
        run_determinizer_and_zero_leak_tests();
        run_rollout_speed_benchmark();
        run_canonical_losslessness_test();
        test_casual_canonical_mapping();
        run_nn_gradcheck_and_save_test();
        run_expectimax_exact_tests();
        run_ismcts_zero_cheating_and_speed_test();
        run_oracle_replay_verification_test();
        test_wave5_track_a();
        test_iter3_track_b();
        std::cout << "=== ALL MILESTONE 1, 2, 3 & WAVE 5 TRACK A GATES PASSED ===\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "EXCEPTION: " << ex.what() << "\n";
        return 1;
    }
}

