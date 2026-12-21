#pragma once

#include <array>
#include <cstdint>

#include "cards.hpp"
#include "game_state.hpp"
#include "ruleset.hpp"

namespace shabbat {

// ---------------------------------------------------------------------------
// Strict Compile-Time Zero-Cheating Firewall: ObservableState
// Contains ZERO hidden deck/boxed/seed fields:
//   - NO chore_deck, NO boxed_chores, NO boxed_rooms, NO boxed_clock_cards
//   - NO event_deck (top_event_card ONLY populated when telegraphed_next_event)
//   - NO boxed_tools, NO boxed_slow_downs, NO seed
// Every player, MCTS, Neural Network, and Expectimax API accepts ONLY this type!
// ---------------------------------------------------------------------------
struct ObservableState {
    const BoardContext* ctx = nullptr;

    uint16_t total_turns = 1;
    uint8_t round_num = 1;
    uint8_t turn_in_round = 1;
    uint8_t active_helper = HELPER_ABBA;
    uint8_t actions_remaining = 2;
    bool mommy_free_errand_used = false;
    Phase phase = Phase::TURN;
    LossCategory loss_category = LossCategory::NONE;

    uint32_t rooms_mask = 0;
    uint8_t helper_pos[4] = {0, 2, 8, 6};
    SmallVec<uint8_t, 8> carried_errands[4];
    SmallVec<uint8_t, 18> chore_row;
    uint8_t chore_deck_count = 0;
    SmallVec<uint8_t, 18> done_chores;
    uint32_t done_mask = 0;
    uint32_t seen_mission_mask = 0;

    uint8_t clock_length = 6;
    uint8_t clock_flipped_count = 0;
    uint8_t clock_remaining = 6;
    uint8_t clock_shields_count = 0;

    SmallVec<uint8_t, 10> ready_tools;
    uint8_t ready_tool_counts[3] = {0, 0, 0};

    uint8_t event_deck_count = 0;
    SmallVec<uint8_t, 28> event_discard;
    uint8_t discarded_tool_counts[3] = {0, 0, 0};
    uint8_t boxed_slow_downs_count = 0;
    bool time_flies_in_deck = false;
    uint8_t reshuffle_count = 0;

    uint8_t initial_tool_pool[3] = {4, 3, 3};
    uint16_t ever_revealed_tool_mask = 0;
    uint8_t unknown_tool_count_in_deck = 0;
    uint8_t known_tools_in_deck[3] = {0, 0, 0};
    uint8_t remaining_slowdown_counts[7] = {0, 0, 0, 0, 0, 0, 0};  // EVT 3..9

    // Telegraphed top card ONLY if ruleset.telegraphed_next_event && event_deck_count > 0; else -1
    int8_t top_event_card = -1;
    int8_t top_event_type = -1;

    int8_t priority_chore_id = -1;

    // Pending substep (public UI state, e.g., Ice Coffee room 1 picked)
    SubstepKind substep_kind = SubstepKind::NONE;
    uint8_t substep_tool_idx = 0;
    SmallVec<uint8_t, 2> substep_selected_slots;

    // Wave 5 strictly-observable rule state
    bool overtime_used = false;
    uint8_t acted_helpers_mask = 0;
    bool in_rush = false;
    uint8_t rush_zone_mask = 0;
    uint8_t rush_pushes = 0;
    uint8_t surge_layer_sz[2] = {0, 0};
    uint8_t surge_layer_type_counts[2][NUM_EVENT_TYPES]{};
    uint16_t surge_layer_tool_masks[2] = {0, 0};

    std::array<uint8_t, 3> unseen_tool_pool_counts() const noexcept {
        int ic = initial_tool_pool[0];
        int ss = initial_tool_pool[1];
        int av = initial_tool_pool[2];
        for (uint8_t tid = 0; tid < 10; ++tid) {
            if (ever_revealed_tool_mask & (1u << tid)) {
                uint8_t k = TOOL_KIND_BY_IDX[tid];
                if (k == TOOL_ICE_COFFEE) --ic;
                else if (k == TOOL_SNACK_SUMMONS) --ss;
                else --av;
            }
        }
        return {
            static_cast<uint8_t>(ic > 0 ? ic : 0),
            static_cast<uint8_t>(ss > 0 ? ss : 0),
            static_cast<uint8_t>(av > 0 ? av : 0),
        };
    }

    // Exact Bayesian probability distribution over Event Types 0..9 for next draw
    std::array<double, NUM_EVENT_TYPES> next_event_type_probs() const noexcept {
        std::array<double, NUM_EVENT_TYPES> probs{};
        if (top_event_type >= 0) {
            probs[static_cast<size_t>(top_event_type)] = 1.0;
            return probs;
        }
        if (surge_layer_sz[0] > 0) {
            double inv = 1.0 / static_cast<double>(surge_layer_sz[0]);
            for (int et = 0; et < NUM_EVENT_TYPES; ++et) {
                probs[static_cast<size_t>(et)] = static_cast<double>(surge_layer_type_counts[0][et]) * inv;
            }
            return probs;
        }
        if (event_deck_count == 0) {
            if (event_discard.empty()) return probs;
            double inv = 1.0 / static_cast<double>(event_discard.sz);
            for (uint8_t i = 0; i < event_discard.sz; ++i) {
                probs[event_card_type(event_discard[i])] += inv;
            }
            return probs;
        }
        double inv_n = 1.0 / static_cast<double>(event_deck_count);
        for (int i = 0; i < 7; ++i) {
            if (remaining_slowdown_counts[i] > 0) {
                probs[3 + i] = static_cast<double>(remaining_slowdown_counts[i]) * inv_n;
            }
        }
        probs[EVT_TOOL_ICE_COFFEE] += static_cast<double>(known_tools_in_deck[0]) * inv_n;
        probs[EVT_TOOL_SNACK_SUMMONS] += static_cast<double>(known_tools_in_deck[1]) * inv_n;
        probs[EVT_TOOL_EARLY_PREP] += static_cast<double>(known_tools_in_deck[2]) * inv_n;

        if (unknown_tool_count_in_deck > 0) {
            auto u = unseen_tool_pool_counts();
            int u_tot = u[0] + u[1] + u[2];
            if (u_tot > 0) {
                double scale = (static_cast<double>(unknown_tool_count_in_deck) * inv_n) / static_cast<double>(u_tot);
                probs[EVT_TOOL_ICE_COFFEE] += static_cast<double>(u[0]) * scale;
                probs[EVT_TOOL_SNACK_SUMMONS] += static_cast<double>(u[1]) * scale;
                probs[EVT_TOOL_EARLY_PREP] += static_cast<double>(u[2]) * scale;
            }
        }
        return probs;
    }

    bool operator==(const ObservableState& o) const noexcept {
        if (ctx != o.ctx) {
            if (!ctx || !o.ctx) return false;
            if (!(ctx->ruleset == o.ctx->ruleset)) return false;
            for (int i = 0; i < 9; ++i) {
                if (ctx->room_ids[i] != o.ctx->room_ids[i]) return false;
            }
        }
        if (total_turns != o.total_turns || round_num != o.round_num ||
            turn_in_round != o.turn_in_round || active_helper != o.active_helper ||
            actions_remaining != o.actions_remaining ||
            mommy_free_errand_used != o.mommy_free_errand_used ||
            phase != o.phase || loss_category != o.loss_category ||
            rooms_mask != o.rooms_mask || chore_deck_count != o.chore_deck_count ||
            done_mask != o.done_mask || seen_mission_mask != o.seen_mission_mask ||
            clock_length != o.clock_length || clock_flipped_count != o.clock_flipped_count ||
            clock_remaining != o.clock_remaining || clock_shields_count != o.clock_shields_count ||
            event_deck_count != o.event_deck_count ||
            boxed_slow_downs_count != o.boxed_slow_downs_count ||
            time_flies_in_deck != o.time_flies_in_deck || reshuffle_count != o.reshuffle_count ||
            ever_revealed_tool_mask != o.ever_revealed_tool_mask ||
            unknown_tool_count_in_deck != o.unknown_tool_count_in_deck ||
            top_event_card != o.top_event_card || top_event_type != o.top_event_type ||
            priority_chore_id != o.priority_chore_id ||
            substep_kind != o.substep_kind || substep_tool_idx != o.substep_tool_idx ||
            !(substep_selected_slots == o.substep_selected_slots) ||
            overtime_used != o.overtime_used || acted_helpers_mask != o.acted_helpers_mask ||
            in_rush != o.in_rush || rush_zone_mask != o.rush_zone_mask ||
            rush_pushes != o.rush_pushes ||
            surge_layer_sz[0] != o.surge_layer_sz[0] || surge_layer_sz[1] != o.surge_layer_sz[1] ||
            surge_layer_tool_masks[0] != o.surge_layer_tool_masks[0] ||
            surge_layer_tool_masks[1] != o.surge_layer_tool_masks[1]) {
            return false;
        }
        for (int li = 0; li < 2; ++li) {
            for (int et = 0; et < NUM_EVENT_TYPES; ++et) {
                if (surge_layer_type_counts[li][et] != o.surge_layer_type_counts[li][et]) return false;
            }
        }
        for (int h = 0; h < 4; ++h) {
            if (helper_pos[h] != o.helper_pos[h]) return false;
            if (!(carried_errands[h] == o.carried_errands[h])) return false;
        }
        for (int k = 0; k < 3; ++k) {
            if (ready_tool_counts[k] != o.ready_tool_counts[k] ||
                discarded_tool_counts[k] != o.discarded_tool_counts[k] ||
                initial_tool_pool[k] != o.initial_tool_pool[k] ||
                known_tools_in_deck[k] != o.known_tools_in_deck[k]) {
                return false;
            }
        }
        for (int i = 0; i < 7; ++i) {
            if (remaining_slowdown_counts[i] != o.remaining_slowdown_counts[i]) return false;
        }
        return (chore_row == o.chore_row) && (done_chores == o.done_chores) &&
               (ready_tools == o.ready_tools) && (event_discard == o.event_discard);
    }
};

}  // namespace shabbat
