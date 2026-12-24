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

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc >= 3 && std::string(argv[1]) == "--cross-parity") {
            run_cross_parity_batch(argv[2]);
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
        std::cout << "=== ALL MILESTONE 1, 2, 3 & WAVE 5 TRACK A GATES PASSED ===\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "EXCEPTION: " << ex.what() << "\n";
        return 1;
    }
}
