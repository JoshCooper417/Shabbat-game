#include "engine.hpp"

#include <algorithm>

#include "prng.hpp"

namespace shabbat {

namespace {

constexpr uint8_t MAX_OVERFLOW_DEPTH = 1;

inline void refill_chore_row_inplace(const BoardContext& ctx, GameState& s) noexcept {
    uint8_t target = ctx.ruleset.chore_row_target;
    while (s.chore_row.sz < target && s.chore_deck.sz > 0) {
        s.chore_row.push_back(s.chore_deck.pop_front());
    }
}

inline bool zone_is_locked_out(const BoardContext& ctx, const GameState& s, uint8_t zone) noexcept {
    return ctx.ruleset.zone_blocked_lockout && ((s.rooms_mask & ctx.zone_blocked_masks[zone]) != 0u);
}

inline uint8_t turn_start_ap(const RuleSet& rs, const GameState& s) noexcept {
    return (rs.final_sprint_boost && s.clock_remaining() <= 1) ? 3 : 2;
}

inline void finalize_action_step_inplace(const BoardContext& ctx, GameState& s) noexcept {
    if (ctx.ruleset.refill_timing == RefillTiming::IMMEDIATE) {
        refill_chore_row_inplace(ctx, s);
    }
    if (is_win_condition_met(ctx, s)) {
        s.phase = Phase::WON;
        s.substep_kind = SubstepKind::NONE;
        s.substep_selected_slots.clear();
        return;
    }
    s.phase = Phase::TURN;
    s.substep_kind = SubstepKind::NONE;
    s.substep_selected_slots.clear();

    if (s.actions_remaining > 0) return;
    if (has_any_free_action(ctx, s)) return;

    if (ctx.ruleset.double_or_nothing && s.in_rush) {
        s.phase = Phase::SUBSTEP;
        s.substep_kind = SubstepKind::RUSH_DECISION;
        return;
    }
    if (ctx.ruleset.one_more_thing && !s.overtime_used) {
        s.phase = Phase::SUBSTEP;
        s.substep_kind = SubstepKind::OVERTIME_DECISION;
        return;
    }

    if (ctx.ruleset.refill_timing == RefillTiming::END_OF_TURN) {
        refill_chore_row_inplace(ctx, s);
    }
    s.phase = Phase::EVENT_READY;
}

inline void execute_surge_inplace(
    const BoardContext& ctx,
    GameState& s,
    uint8_t bottom_draws,
    EventTrace* trace) noexcept;

// Returns true if game LOST immediately
inline bool trigger_clock_flip_inplace(
    const BoardContext& ctx,
    GameState& s,
    LossCategory loss_cat,
    EventTrace* trace) noexcept {
    if (s.clock_shields.sz > 0) {
        uint8_t spent = s.clock_shields.pop_front();
        s.boxed_tools.push_back(spent);
        if (trace) trace->note_kinds.push_back(NoteKind::CLOCK_SHIELDED);
        return false;
    }
    if (s.clock_flipped_count < s.clock_row.sz) {
        uint8_t flipped_idx = s.clock_row[s.clock_flipped_count++];
        if (trace) trace->note_kinds.push_back(NoteKind::CLOCK_FLIP);
        if (clock_is_shabbat_begins(flipped_idx)) {
            s.phase = Phase::LOST;
            s.loss_category = loss_cat;
            return true;
        }
        if (ctx.ruleset.rush_hour_surge) {
            if (s.clock_flipped_count == 2) {
                execute_surge_inplace(ctx, s, 1, trace);
            } else if (s.clock_flipped_count == 4) {
                execute_surge_inplace(ctx, s, 2, trace);
            }
        }
    }
    return false;
}

// Outcome: 0=CLUTTERED, 1=BARRIER, 2=BLOCKED
inline uint8_t apply_room_hit_inplace(GameState& s, uint8_t target_slot) noexcept {
    uint8_t cur = get_room_state(s.rooms_mask, target_slot);
    if (cur == ROOM_CLEAR) {
        s.rooms_mask = set_room_state(s.rooms_mask, target_slot, ROOM_CLUTTERED);
        return 0;
    }
    // cur == ROOM_CLUTTERED -> Abba's Always-On Clutter Guard
    if (s.helper_pos[HELPER_ABBA] == target_slot) {
        return 1;
    }
    s.rooms_mask = set_room_state(s.rooms_mask, target_slot, ROOM_BLOCKED);
    return 2;
}

inline void spill_to_clear_neighbor_inplace(GameState& s, uint8_t src_slot, EventTrace* trace) noexcept {
    uint16_t nmask = ORTHO_NEIGHBOR_MASKS[src_slot];
    for (uint8_t sl = 0; sl < 9; ++sl) {
        if ((nmask & (1u << sl)) && get_room_state(s.rooms_mask, sl) == ROOM_CLEAR) {
            s.rooms_mask = set_room_state(s.rooms_mask, sl, ROOM_CLUTTERED);
            if (trace) {
                trace->add_highlight(sl);
                trace->note_kinds.push_back(NoteKind::CLUTTERED);
            }
            return;
        }
    }
}

inline void execute_surge_inplace(
    const BoardContext& ctx,
    GameState& s,
    uint8_t bottom_draws,
    EventTrace* trace) noexcept {
    const RuleSet& rs = ctx.ruleset;
    for (uint8_t d = 0; d < bottom_draws; ++d) {
        bool found_slow = false;
        while (!found_slow) {
            if (s.event_deck.empty()) {
                if (s.event_discard.empty()) break;
                Mulberry32 rng = make_reshuffle_rng(s.seed, s.total_turns, s.round_num);
                s.event_deck = s.event_discard;
                shuffle_with_mulberry(s.event_deck.data, s.event_deck.sz, rng);
                s.event_discard.clear();
                s.surge_layer_sz[0] = 0;
                s.surge_layer_sz[1] = 0;
                ++s.reshuffle_count;
            }
            uint8_t card = s.event_deck.data[--s.event_deck.sz];
            if (s.surge_layer_sz[0] + s.surge_layer_sz[1] > s.event_deck.sz) {
                if (s.surge_layer_sz[1] > 0) --s.surge_layer_sz[1];
                else if (s.surge_layer_sz[0] > 0) --s.surge_layer_sz[0];
            }
            if (card < 10) {
                s.ever_revealed_tool_mask |= static_cast<uint16_t>(1u << card);
                if (rs.toolbox_cap >= 0 && s.ready_tools.sz >= static_cast<uint8_t>(rs.toolbox_cap)) {
                    s.event_discard.push_back(card);
                } else {
                    s.ready_tools.push_back(card);
                    ++s.ready_tool_counts[TOOL_KIND_BY_IDX[card]];
                }
                if (trace) trace->note_kinds.push_back(NoteKind::TOOL_READY);
                continue;
            }
            found_slow = true;
            uint8_t sidx = static_cast<uint8_t>(card - 10);
            uint8_t skind = SLOW_KIND_BY_IDX[sidx];
            if (skind == SLOW_TIME_FLIES) {
                s.boxed_slow_downs.push_back(sidx);
            } else {
                s.event_discard.push_back(card);
            }
            uint8_t zones[2] = {SLOW_ZONE1_BY_IDX[sidx], 0};
            uint8_t nz = 1;
            if (skind == SLOW_DOUBLE_TROUBLE) {
                zones[1] = static_cast<uint8_t>(SLOW_ZONE2_BY_IDX[sidx]);
                nz = 2;
            }
            for (uint8_t zi = 0; zi < nz; ++zi) {
                int8_t t = pick_cluttered_first_in_zone(ctx, s.rooms_mask, zones[zi]);
                if (t < 0) {
                    if (trace) trace->note_kinds.push_back(NoteKind::ALL_BLOCKED);
                    continue;
                }
                uint8_t sl = static_cast<uint8_t>(t);
                uint8_t cur = get_room_state(s.rooms_mask, sl);
                if (trace) trace->add_highlight(sl);
                if (cur == ROOM_CLUTTERED && s.helper_pos[HELPER_ABBA] == sl) {
                    if (trace) trace->note_kinds.push_back(NoteKind::BARRIER);
                } else {
                    s.rooms_mask = set_room_state(s.rooms_mask, sl, ROOM_BLOCKED);
                    if (trace) trace->note_kinds.push_back(NoteKind::BLOCKED);
                }
            }
        }
    }

    if (!s.event_discard.empty()) {
        uint8_t add_sz = s.event_discard.sz;
        uint8_t buf[28];
        for (uint8_t i = 0; i < add_sz; ++i) buf[i] = s.event_discard[i];
        uint32_t mix_r = static_cast<uint32_t>(s.round_num) + static_cast<uint32_t>(s.clock_flipped_count) * 17u +
                         static_cast<uint32_t>(s.reshuffle_count) * 31u;
        Mulberry32 rng = make_reshuffle_rng(s.seed, s.total_turns, mix_r);
        shuffle_with_mulberry(buf, add_sz, rng);
        s.event_discard.clear();
        // Prepend shuffled discard ON TOP of existing event_deck
        uint8_t old_sz = s.event_deck.sz;
        for (int i = static_cast<int>(old_sz) - 1; i >= 0; --i) {
            s.event_deck.data[static_cast<uint8_t>(i) + add_sz] = s.event_deck.data[i];
        }
        for (uint8_t i = 0; i < add_sz; ++i) {
            s.event_deck.data[i] = buf[i];
        }
        s.event_deck.sz = static_cast<uint8_t>(old_sz + add_sz);
        s.surge_layer_sz[1] = s.surge_layer_sz[0];
        s.surge_layer_sz[0] = add_sz;
        if (trace) trace->reshuffled_discard = true;
    }
}

// Returns {lost_now, trig_overflow_extra}
struct ZoneHitResult {
    bool lost;
    bool trig_overflow_extra;
};

inline ZoneHitResult resolve_zone_slowdown_inplace(
    const BoardContext& ctx,
    GameState& s,
    uint8_t zone,
    uint8_t overflow_depth,
    EventTrace* trace) noexcept {
    const RuleSet& rs = ctx.ruleset;
    int8_t target = pick_cluttered_first_in_zone(ctx, s.rooms_mask, zone);

    if (target >= 0) {
        uint8_t slot = static_cast<uint8_t>(target);
        uint8_t out = apply_room_hit_inplace(s, slot);
        if (trace) trace->add_highlight(slot);
        if (out == 0) {
            if (trace) trace->note_kinds.push_back(NoteKind::CLUTTERED);
            return {false, false};
        }
        if (out == 1) {
            if (trace) trace->note_kinds.push_back(NoteKind::BARRIER);
            return {false, false};
        }
        if (trace) trace->note_kinds.push_back(NoteKind::BLOCKED);
        if (rs.balagan_spillover) {
            spill_to_clear_neighbor_inplace(s, slot, trace);
        }
        if (rs.max_blocked_meltdown >= 0 &&
            count_blocked_rooms(s.rooms_mask) >= static_cast<uint8_t>(rs.max_blocked_meltdown)) {
            s.phase = Phase::LOST;
            s.loss_category = LossCategory::MELTDOWN;
            return {true, false};
        }
        return {false, false};
    }

    // All rooms in zone are Blocked -> Balagan Spillover adjacent hit (if enabled)
    if (rs.balagan_spillover) {
        uint16_t adj_mask = 0;
        for (uint8_t i = 0; i < ctx.zone_slot_counts[zone]; ++i) {
            adj_mask |= ORTHO_NEIGHBOR_MASKS[ctx.zone_slots[zone][i]];
        }
        int8_t spill_t = -1;
        int8_t first_clr = -1;
        for (uint8_t sl = 0; sl < 9; ++sl) {
            if ((adj_mask & (1u << sl)) == 0) continue;
            uint8_t st = get_room_state(s.rooms_mask, sl);
            if (st == ROOM_CLUTTERED) { spill_t = static_cast<int8_t>(sl); break; }
            if (st == ROOM_CLEAR && first_clr < 0) first_clr = static_cast<int8_t>(sl);
        }
        if (spill_t < 0) spill_t = first_clr;
        if (spill_t >= 0) {
            uint8_t ssl = static_cast<uint8_t>(spill_t);
            uint8_t out = apply_room_hit_inplace(s, ssl);
            if (trace) trace->add_highlight(ssl);
            if (out == 0) {
                if (trace) trace->note_kinds.push_back(NoteKind::CLUTTERED);
            } else if (out == 1) {
                if (trace) trace->note_kinds.push_back(NoteKind::BARRIER);
            } else {
                if (trace) trace->note_kinds.push_back(NoteKind::BLOCKED);
                spill_to_clear_neighbor_inplace(s, ssl, trace);
            }
            return {false, false};
        }
        if (trace) trace->note_kinds.push_back(NoteKind::ALL_BLOCKED);
        return {false, false};
    }

    // All rooms in zone are Blocked -> Zone Overflow Rule
    switch (rs.zone_overflow_rule) {
        case ZoneOverflowRule::NONE:
            if (trace) trace->note_kinds.push_back(NoteKind::ALL_BLOCKED);
            return {false, false};

        case ZoneOverflowRule::CLOCK_FLIP: {
            bool lost = trigger_clock_flip_inplace(ctx, s, LossCategory::OVERFLOW, trace);
            return {lost, false};
        }

        case ZoneOverflowRule::NEXT_CLEAR_SCAN: {
            int8_t fb = pick_cluttered_first_all_board(s.rooms_mask);
            if (fb < 0) {
                if (trace) trace->note_kinds.push_back(NoteKind::ALL_BLOCKED);
                return {false, false};
            }
            uint8_t fslot = static_cast<uint8_t>(fb);
            uint8_t out = apply_room_hit_inplace(s, fslot);
            if (trace) trace->add_highlight(fslot);
            if (out == 0) {
                if (trace) trace->note_kinds.push_back(NoteKind::CLUTTERED);
                return {false, false};
            }
            if (out == 1) {
                if (trace) trace->note_kinds.push_back(NoteKind::BARRIER);
                return {false, false};
            }
            if (trace) trace->note_kinds.push_back(NoteKind::BLOCKED);
            if (rs.max_blocked_meltdown >= 0 &&
                count_blocked_rooms(s.rooms_mask) >= static_cast<uint8_t>(rs.max_blocked_meltdown)) {
                s.phase = Phase::LOST;
                s.loss_category = LossCategory::MELTDOWN;
                return {true, false};
            }
            return {false, false};
        }

        case ZoneOverflowRule::EXTRA_EVENT: {
            if (all_rooms_blocked(s.rooms_mask)) {
                s.phase = Phase::LOST;
                s.loss_category = LossCategory::MELTDOWN;
                if (trace) trace->note_kinds.push_back(NoteKind::ALL_BLOCKED);
                return {true, false};
            }
            if (trace) trace->note_kinds.push_back(NoteKind::ALL_BLOCKED);
            return {false, overflow_depth < MAX_OVERFLOW_DEPTH};
        }
    }
    return {false, false};
}

struct DrawOneResult {
    bool lost;
    bool reshuffled;
    bool trig_overflow_extra;
    bool trig_reshuffle_bonus;
    int8_t drawn_card;
};

inline DrawOneResult draw_and_resolve_one_event_inplace(
    const BoardContext& ctx,
    GameState& s,
    uint8_t overflow_depth,
    bool allow_reshuffle_bonus,
    EventTrace* trace) noexcept {
    const RuleSet& rs = ctx.ruleset;
    bool reshuffled = false;
    bool trig_reshuf_bonus = false;

    if (s.event_deck.empty()) {
        if (!s.event_discard.empty()) {
            Mulberry32 rng = make_reshuffle_rng(s.seed, s.total_turns, s.round_num);
            s.event_deck = s.event_discard;
            shuffle_with_mulberry(s.event_deck.data, s.event_deck.sz, rng);
            s.event_discard.clear();
            s.surge_layer_sz[0] = 0;
            s.surge_layer_sz[1] = 0;
            ++s.reshuffle_count;
            reshuffled = true;
            if (rs.telegraphed_next_event && s.event_deck.sz > 0 && s.event_deck[0] < 10) {
                s.ever_revealed_tool_mask |= static_cast<uint16_t>(1u << s.event_deck[0]);
            }
            if (rs.reshuffle_penalty == ReshufflePenalty::CLOCK_FLIP) {
                bool lost = trigger_clock_flip_inplace(ctx, s, LossCategory::RESHUFFLE, trace);
                if (lost) return {true, reshuffled, false, false, -1};
            } else if (rs.reshuffle_penalty == ReshufflePenalty::BONUS_SLOWDOWN && allow_reshuffle_bonus) {
                trig_reshuf_bonus = true;
            }
        } else {
            if (trace) trace->note_kinds.push_back(NoteKind::DECK_EMPTY);
            return {false, false, false, false, -1};
        }
    }

    uint8_t drawn = s.event_deck.pop_front();
    if (s.surge_layer_sz[0] > 0) {
        --s.surge_layer_sz[0];
        if (s.surge_layer_sz[0] == 0 && s.surge_layer_sz[1] > 0) {
            s.surge_layer_sz[0] = s.surge_layer_sz[1];
            s.surge_layer_sz[1] = 0;
        }
    }
    if (trace) {
        trace->drawn_cards.push_back(drawn);
        trace->drawn_card = static_cast<int8_t>(drawn);
    }

    if (drawn < 10) {
        s.ever_revealed_tool_mask |= static_cast<uint16_t>(1u << drawn);
    }
    if (rs.telegraphed_next_event && s.event_deck.sz > 0 && s.event_deck[0] < 10) {
        s.ever_revealed_tool_mask |= static_cast<uint16_t>(1u << s.event_deck[0]);
    }

    // Case A: Tool
    if (drawn < 10) {
        if (rs.toolbox_cap >= 0 && s.ready_tools.sz >= static_cast<uint8_t>(rs.toolbox_cap)) {
            s.event_discard.push_back(drawn);
        } else {
            s.ready_tools.push_back(drawn);
            ++s.ready_tool_counts[TOOL_KIND_BY_IDX[drawn]];
        }
        if (trace) trace->note_kinds.push_back(NoteKind::TOOL_READY);
        return {false, reshuffled, false, trig_reshuf_bonus, static_cast<int8_t>(drawn)};
    }

    // Case B: Slow-Down
    uint8_t slow_idx = static_cast<uint8_t>(drawn - 10);
    uint8_t skind = SLOW_KIND_BY_IDX[slow_idx];

    if (skind == SLOW_SINGLE_ZONE) {
        s.event_discard.push_back(drawn);
        auto res = resolve_zone_slowdown_inplace(ctx, s, SLOW_ZONE1_BY_IDX[slow_idx], overflow_depth, trace);
        return {res.lost, reshuffled, res.trig_overflow_extra, trig_reshuf_bonus, static_cast<int8_t>(drawn)};
    }

    if (skind == SLOW_DOUBLE_TROUBLE) {
        s.event_discard.push_back(drawn);
        auto r1 = resolve_zone_slowdown_inplace(ctx, s, SLOW_ZONE1_BY_IDX[slow_idx], overflow_depth, trace);
        if (r1.lost) return {true, reshuffled, false, false, static_cast<int8_t>(drawn)};
        auto r2 = resolve_zone_slowdown_inplace(ctx, s, static_cast<uint8_t>(SLOW_ZONE2_BY_IDX[slow_idx]), overflow_depth, trace);
        if (r2.lost) return {true, reshuffled, false, false, static_cast<int8_t>(drawn)};
        return {false, reshuffled, r1.trig_overflow_extra || r2.trig_overflow_extra, trig_reshuf_bonus, static_cast<int8_t>(drawn)};
    }

    // SLOW_TIME_FLIES
    s.boxed_slow_downs.push_back(slow_idx);
    if (trigger_clock_flip_inplace(ctx, s, LossCategory::TIME_FLIES, trace)) {
        return {true, reshuffled, false, false, static_cast<int8_t>(drawn)};
    }
    auto rk = resolve_zone_slowdown_inplace(ctx, s, ZONE_KITCHEN, overflow_depth, trace);
    return {rk.lost, reshuffled, rk.trig_overflow_extra, trig_reshuf_bonus, static_cast<int8_t>(drawn)};
}

}  // namespace

// ---------------------------------------------------------------------------
// Setup (100% Bit-for-Bit TS & Python Parity)
// ---------------------------------------------------------------------------
void create_initial_game_state(
    const RuleSet& ruleset,
    uint32_t seed,
    BoardContext& out_ctx,
    GameState& out_state) noexcept {
    Mulberry32 rng(seed);

    // 1. Build 3x3 House (exact ROOM_DECK order & missing-zone bottom-right swap)
    uint8_t shuffled_rooms[12];
    for (uint8_t i = 0; i < 12; ++i) shuffled_rooms[i] = i;
    shuffle_with_mulberry(shuffled_rooms, 12, rng);

    uint8_t grid_cards[9];
    uint8_t boxed_rooms[3];
    for (int i = 0; i < 9; ++i) grid_cards[i] = shuffled_rooms[i];
    for (int i = 0; i < 3; ++i) boxed_rooms[i] = shuffled_rooms[9 + i];

    uint8_t present_zones = 0;
    for (int i = 0; i < 9; ++i) present_zones |= static_cast<uint8_t>(1u << ROOM_ZONES_BY_IDX[grid_cards[i]]);
    for (uint8_t z = 0; z < 4; ++z) {
        if ((present_zones & (1u << z)) == 0) {
            for (int swap_idx = 0; swap_idx < 3; ++swap_idx) {
                if (ROOM_ZONES_BY_IDX[boxed_rooms[swap_idx]] == z) {
                    uint8_t displaced = grid_cards[8];
                    grid_cards[8] = boxed_rooms[swap_idx];
                    boxed_rooms[swap_idx] = displaced;
                    break;
                }
            }
            break;
        }
    }

    out_ctx = BoardContext::make(grid_cards, ruleset);
    GameState s{};
    s.seed = seed;
    s.total_turns = 1;
    s.round_num = 1;
    s.turn_in_round = 1;
    s.active_helper = HELPER_ABBA;
    s.actions_remaining = 2;
    s.mommy_free_errand_used = false;
    s.phase = Phase::TURN;
    s.loss_category = LossCategory::NONE;

    for (int i = 0; i < 3; ++i) s.boxed_rooms.push_back(boxed_rooms[i]);

    // 2. Starting Clutter & Blocked slots
    uint32_t rooms_mask = 0;
    for (uint8_t i = 0; i < ruleset.starting_clutter_count; ++i) {
        rooms_mask = set_room_state(rooms_mask, ruleset.starting_clutter_slots[i], ROOM_CLUTTERED);
    }
    for (uint8_t i = 0; i < ruleset.starting_blocked_count; ++i) {
        rooms_mask = set_room_state(rooms_mask, ruleset.starting_blocked_slots[i], ROOM_BLOCKED);
    }
    s.rooms_mask = rooms_mask;

    // 3. Place 4 Helpers
    if (ruleset.helpers_start_together_slot >= 0) {
        uint8_t h = static_cast<uint8_t>(ruleset.helpers_start_together_slot);
        s.helper_pos[0] = s.helper_pos[1] = s.helper_pos[2] = s.helper_pos[3] = h;
    } else {
        for (int i = 0; i < 4; ++i) s.helper_pos[i] = HELPER_START_SLOTS[i];
    }

    // 4. Single-shuffle Chore deal
    uint8_t shuffled_chores[18];
    for (uint8_t i = 0; i < 18; ++i) shuffled_chores[i] = i;
    shuffle_with_mulberry(shuffled_chores, 18, rng);

    uint8_t row_len = ruleset.chore_row_target < ruleset.total_chores
        ? ruleset.chore_row_target
        : ruleset.total_chores;
    for (uint8_t i = 0; i < row_len; ++i) s.chore_row.push_back(shuffled_chores[i]);
    for (uint8_t i = row_len; i < ruleset.total_chores; ++i) s.chore_deck.push_back(shuffled_chores[i]);
    for (uint8_t i = ruleset.total_chores; i < 18; ++i) s.boxed_chores.push_back(shuffled_chores[i]);

    // 5. Shabbat Clock
    uint8_t afternoon_count = static_cast<uint8_t>(ruleset.clock_length - 1);
    for (uint8_t i = 0; i < afternoon_count; ++i) s.clock_row.push_back(i);
    s.clock_row.push_back(SHABBAT_BEGINS_CLOCK_IDX);
    for (uint8_t i = afternoon_count; i < 9; ++i) s.boxed_clock_cards.push_back(i);
    s.actions_remaining = turn_start_ap(ruleset, s);

    // 6. Tools & Slow-Downs
    uint8_t eligible_tools[10];
    uint8_t n_eligible = static_cast<uint8_t>(7 + ruleset.max_aviel_in_play);
    for (uint8_t i = 0; i < n_eligible; ++i) eligible_tools[i] = i;
    shuffle_with_mulberry(eligible_tools, n_eligible, rng);

    uint8_t n_ready = ruleset.starting_toolbox_count;
    uint8_t n_ev_tools = ruleset.event_deck_tool_count;
    for (uint8_t i = 0; i < n_ready; ++i) {
        uint8_t tid = eligible_tools[i];
        s.ready_tools.push_back(tid);
        ++s.ready_tool_counts[TOOL_KIND_BY_IDX[tid]];
        s.ever_revealed_tool_mask |= static_cast<uint16_t>(1u << tid);
    }

    uint8_t ev_buf[28];
    uint8_t ev_len = 0;
    for (uint8_t i = n_ready; i < n_ready + n_ev_tools; ++i) {
        ev_buf[ev_len++] = eligible_tools[i];
    }
    for (uint8_t i = static_cast<uint8_t>(n_ready + n_ev_tools); i < n_eligible; ++i) {
        s.boxed_tools.push_back(eligible_tools[i]);
    }
    for (uint8_t i = n_eligible; i < 10; ++i) {
        s.boxed_tools.push_back(i);
    }

    uint8_t slow_n = ruleset.box_time_flies ? 17 : 18;
    for (uint8_t i = 0; i < slow_n; ++i) {
        ev_buf[ev_len++] = static_cast<uint8_t>(10 + i);
    }
    if (ruleset.box_time_flies) {
        s.boxed_slow_downs.push_back(TIME_FLIES_SLOW_IDX);
    }

    shuffle_with_mulberry(ev_buf, ev_len, rng);

    // Optional setup_slowdown_flips (skips Tools & Time Flies; NO Abba Clutter Guard)
    if (ruleset.setup_slowdown_flips > 0) {
        uint8_t flips_left = ruleset.setup_slowdown_flips;
        for (uint8_t i = 0; i < ev_len; ++i) {
            uint8_t card = ev_buf[i];
            if (flips_left > 0 && card >= 10 && card != TIME_FLIES_EVENT_CARD) {
                uint8_t sidx = static_cast<uint8_t>(card - 10);
                uint8_t zones[2] = {SLOW_ZONE1_BY_IDX[sidx], 0};
                uint8_t nz = 1;
                if (SLOW_KIND_BY_IDX[sidx] == SLOW_DOUBLE_TROUBLE) {
                    zones[1] = static_cast<uint8_t>(SLOW_ZONE2_BY_IDX[sidx]);
                    nz = 2;
                }
                for (uint8_t zi = 0; zi < nz; ++zi) {
                    int8_t slot = pick_cluttered_first_in_zone(out_ctx, s.rooms_mask, zones[zi]);
                    if (slot >= 0) {
                        uint8_t sl = static_cast<uint8_t>(slot);
                        uint8_t cur = get_room_state(s.rooms_mask, sl);
                        s.rooms_mask = set_room_state(s.rooms_mask, sl, cur == ROOM_CLEAR ? ROOM_CLUTTERED : ROOM_BLOCKED);
                    }
                }
                s.event_discard.push_back(card);
                --flips_left;
            } else {
                s.event_deck.push_back(card);
            }
        }
    } else {
        for (uint8_t i = 0; i < ev_len; ++i) s.event_deck.push_back(ev_buf[i]);
    }

    if (ruleset.telegraphed_next_event && s.event_deck.sz > 0 && s.event_deck[0] < 10) {
        s.ever_revealed_tool_mask |= static_cast<uint16_t>(1u << s.event_deck[0]);
    }

    if (ruleset.priority_leftmost_mission != PriorityLeftmostRule::NONE && s.chore_row.sz > 0) {
        s.priority_chore_id = static_cast<int8_t>(s.chore_row[0]);
    } else {
        s.priority_chore_id = -1;
    }

    out_state = s;
}

// ---------------------------------------------------------------------------
// 72-Card Conservation & Unique-ID Audit
// ---------------------------------------------------------------------------
bool verify_72_cards(const BoardContext& ctx, const GameState& s, std::string* err_out) {
    auto fail = [&](const char* msg) {
        if (err_out) *err_out = msg;
        return false;
    };

    uint32_t room_bits = 0;
    int room_n = 0;
    for (int i = 0; i < 9; ++i) {
        if (ctx.room_ids[i] >= 12) return fail("invalid board room_id");
        room_bits |= 1u << ctx.room_ids[i];
        ++room_n;
    }
    for (uint8_t r : s.boxed_rooms) {
        if (r >= 12) return fail("invalid boxed room_id");
        room_bits |= 1u << r;
        ++room_n;
    }
    if (room_n != 12 || room_bits != ((1u << 12) - 1u)) return fail("rooms conservation failed");

    uint32_t chore_bits = 0;
    int chore_n = 0;
    auto add_chore = [&](uint8_t c) {
        if (c < 18) chore_bits |= 1u << c;
        ++chore_n;
    };
    for (uint8_t c : s.chore_row) add_chore(c);
    for (uint8_t c : s.chore_deck) add_chore(c);
    for (uint8_t c : s.done_chores) add_chore(c);
    for (uint8_t c : s.boxed_chores) add_chore(c);
    for (int h = 0; h < 4; ++h) {
        for (uint8_t c : s.carried_errands[h]) add_chore(c);
    }
    if (chore_n != 18 || chore_bits != ((1u << 18) - 1u)) return fail("chores conservation failed");

    uint32_t clock_bits = 0;
    int clock_n = 0;
    for (uint8_t c : s.clock_row) { clock_bits |= 1u << c; ++clock_n; }
    for (uint8_t c : s.boxed_clock_cards) { clock_bits |= 1u << c; ++clock_n; }
    if (clock_n != 10 || clock_bits != ((1u << 10) - 1u)) return fail("clock conservation failed");

    uint32_t tool_bits = 0;
    int tool_n = 0;
    uint32_t slow_bits = 0;
    int slow_n = 0;
    for (uint8_t t : s.ready_tools) { tool_bits |= 1u << t; ++tool_n; }
    for (uint8_t t : s.boxed_tools) { tool_bits |= 1u << t; ++tool_n; }
    for (uint8_t t : s.clock_shields) { tool_bits |= 1u << t; ++tool_n; }
    for (uint8_t e : s.event_deck) {
        if (e < 10) { tool_bits |= 1u << e; ++tool_n; }
        else { slow_bits |= 1u << (e - 10); ++slow_n; }
    }
    for (uint8_t e : s.event_discard) {
        if (e < 10) { tool_bits |= 1u << e; ++tool_n; }
        else { slow_bits |= 1u << (e - 10); ++slow_n; }
    }
    for (uint8_t sl : s.boxed_slow_downs) { slow_bits |= 1u << sl; ++slow_n; }

    if (tool_n != 10 || tool_bits != ((1u << 10) - 1u)) return fail("tools conservation failed");
    if (slow_n != 18 || slow_bits != ((1u << 18) - 1u)) return fail("slow_downs conservation failed");

    // Verify derived ready_tool_counts & done_mask stay synced
    uint8_t tc[3] = {0, 0, 0};
    for (uint8_t t : s.ready_tools) ++tc[TOOL_KIND_BY_IDX[t]];
    if (tc[0] != s.ready_tool_counts[0] || tc[1] != s.ready_tool_counts[1] || tc[2] != s.ready_tool_counts[2]) {
        return fail("ready_tool_counts desync");
    }
    uint32_t dm = 0;
    for (uint8_t c : s.done_chores) dm |= 1u << c;
    if (dm != s.done_mask) return fail("done_mask desync");

    return true;
}

// ---------------------------------------------------------------------------
// Strictly Leak-Free Projection: GameState -> ObservableState
// ---------------------------------------------------------------------------
ObservableState to_observable(const BoardContext& ctx, const GameState& s) noexcept {
    ObservableState o{};
    o.ctx = &ctx;
    o.total_turns = s.total_turns;
    o.round_num = s.round_num;
    o.turn_in_round = s.turn_in_round;
    o.active_helper = s.active_helper;
    o.actions_remaining = s.actions_remaining;
    o.mommy_free_errand_used = s.mommy_free_errand_used;
    o.phase = s.phase;
    o.loss_category = s.loss_category;

    o.rooms_mask = s.rooms_mask;
    for (int h = 0; h < 4; ++h) {
        o.helper_pos[h] = s.helper_pos[h];
        o.carried_errands[h] = s.carried_errands[h];
    }
    o.chore_row = s.chore_row;
    o.chore_deck_count = s.chore_deck.sz;
    o.done_chores = s.done_chores;
    o.done_mask = s.done_mask;

    uint32_t seen_mask = s.done_mask;
    for (uint8_t cid : s.chore_row) seen_mask |= 1u << cid;
    for (int h = 0; h < 4; ++h) {
        for (uint8_t cid : s.carried_errands[h]) seen_mask |= 1u << cid;
    }
    o.seen_mission_mask = seen_mask;

    o.clock_length = s.clock_row.sz;
    o.clock_flipped_count = s.clock_flipped_count;
    o.clock_remaining = s.clock_remaining();
    o.clock_shields_count = s.clock_shields.sz;

    o.ready_tools = s.ready_tools;
    for (int k = 0; k < 3; ++k) o.ready_tool_counts[k] = s.ready_tool_counts[k];

    o.event_deck_count = s.event_deck.sz;
    o.event_discard = s.event_discard;
    for (uint8_t ec : s.event_discard) {
        if (ec < 10) ++o.discarded_tool_counts[TOOL_KIND_BY_IDX[ec]];
    }
    o.boxed_slow_downs_count = s.boxed_slow_downs.sz;
    o.reshuffle_count = s.reshuffle_count;

    o.initial_tool_pool[0] = 4;
    o.initial_tool_pool[1] = 3;
    o.initial_tool_pool[2] = ctx.ruleset.max_aviel_in_play;

    if (ctx.ruleset.telegraphed_next_event && s.event_deck.sz > 0) {
        o.top_event_card = static_cast<int8_t>(s.event_deck[0]);
        o.top_event_type = static_cast<int8_t>(event_card_type(s.event_deck[0]));
    } else {
        o.top_event_card = -1;
        o.top_event_type = -1;
    }

    uint8_t tools_in_deck = 0;
    uint8_t k_ic = 0, k_ss = 0, k_av = 0;
    uint8_t sl_sz0 = std::min(s.surge_layer_sz[0], s.event_deck.sz);
    uint8_t sl_sz1 = std::min(s.surge_layer_sz[1], static_cast<uint8_t>(s.event_deck.sz - sl_sz0));
    o.surge_layer_sz[0] = sl_sz0;
    o.surge_layer_sz[1] = sl_sz1;
    uint8_t layer_tools_cnt = 0;
    for (uint8_t idx = 0; idx < s.event_deck.sz; ++idx) {
        uint8_t c = s.event_deck[idx];
        uint8_t et = event_card_type(c);
        int li = (idx < sl_sz0) ? 0 : ((idx < static_cast<uint8_t>(sl_sz0 + sl_sz1)) ? 1 : -1);
        if (li >= 0) {
            ++o.surge_layer_type_counts[li][et];
            if (c < 10) {
                o.surge_layer_tool_masks[li] |= static_cast<uint16_t>(1u << c);
                ++layer_tools_cnt;
            }
        }
        if (c >= 10) {
            ++o.remaining_slowdown_counts[et - 3];
        } else {
            ++tools_in_deck;
            if (s.reshuffle_count >= 1 || li >= 0) {
                uint8_t tk = TOOL_KIND_BY_IDX[c];
                if (tk == TOOL_ICE_COFFEE) ++k_ic;
                else if (tk == TOOL_SNACK_SUMMONS) ++k_ss;
                else ++k_av;
            }
        }
    }
    o.time_flies_in_deck = (o.remaining_slowdown_counts[EVT_TIME_FLIES - 3] > 0);

    if (s.reshuffle_count >= 1) {
        o.unknown_tool_count_in_deck = 0;
        o.known_tools_in_deck[0] = k_ic;
        o.known_tools_in_deck[1] = k_ss;
        o.known_tools_in_deck[2] = k_av;
    } else {
        // Pre-reshuffle: NEVER expose hidden tool identities in lower unrevealed event_deck!
        uint8_t extra_top = 0;
        if (o.top_event_card >= 0 && o.top_event_card < 10 && sl_sz0 == 0) {
            uint8_t tk = TOOL_KIND_BY_IDX[o.top_event_card];
            if (tk == TOOL_ICE_COFFEE) ++k_ic;
            else if (tk == TOOL_SNACK_SUMMONS) ++k_ss;
            else ++k_av;
            extra_top = 1;
        }
        o.known_tools_in_deck[0] = k_ic;
        o.known_tools_in_deck[1] = k_ss;
        o.known_tools_in_deck[2] = k_av;
        uint8_t known_tot = static_cast<uint8_t>(layer_tools_cnt + extra_top);
        o.unknown_tool_count_in_deck = (tools_in_deck > known_tot) ? static_cast<uint8_t>(tools_in_deck - known_tot) : 0;
    }

    uint16_t rev_mask = s.ever_revealed_tool_mask;
    if (o.top_event_card >= 0 && o.top_event_card < 10) {
        rev_mask |= static_cast<uint16_t>(1u << o.top_event_card);
    }
    o.ever_revealed_tool_mask = rev_mask;

    o.priority_chore_id = s.priority_chore_id;
    o.substep_kind = s.substep_kind;
    o.substep_tool_idx = s.substep_tool_idx;
    o.substep_selected_slots = s.substep_selected_slots;
    o.overtime_used = s.overtime_used;
    o.acted_helpers_mask = s.acted_helpers_mask;
    o.in_rush = s.in_rush;
    o.rush_zone_mask = s.rush_zone_mask;
    o.rush_pushes = s.rush_pushes;
    return o;
}

// ---------------------------------------------------------------------------
// Fast Rule Predicates & Queries
// ---------------------------------------------------------------------------
bool is_all_chores_done(const GameState& s) noexcept {
    if (!s.chore_row.empty() || !s.chore_deck.empty()) return false;
    return s.carried_errands[0].empty() && s.carried_errands[1].empty() &&
           s.carried_errands[2].empty() && s.carried_errands[3].empty();
}

bool is_win_condition_met(const BoardContext& ctx, const GameState& s) noexcept {
    if (!is_all_chores_done(s)) return false;
    if (ctx.ruleset.clean_house_to_win == CleanHouseWin::NONE) return true;
    uint8_t blocked = count_blocked_rooms(s.rooms_mask);
    if (ctx.ruleset.clean_house_to_win == CleanHouseWin::NO_BLOCKED) return blocked == 0;
    if (ctx.ruleset.clean_house_to_win == CleanHouseWin::MAX_1_BLOCKED) return blocked <= 1;
    return blocked <= 2;
}

bool has_nael_cluttered_boost(uint32_t rooms_mask, const uint8_t helper_pos[4], uint8_t slot) noexcept {
    if (get_room_state(rooms_mask, slot) != ROOM_CLUTTERED) return false;
    if (helper_pos[HELPER_NAEL] != slot) return false;
    return helper_pos[HELPER_ABBA] == slot ||
           helper_pos[HELPER_MOMMY] == slot ||
           helper_pos[HELPER_MEKIMI] == slot;
}

bool has_any_free_action(const BoardContext& ctx, const GameState& s) noexcept {
    uint8_t active = s.active_helper;
    uint8_t slot = s.helper_pos[active];
    int8_t clim = ctx.ruleset.errand_carry_limit;
    const auto& ac = s.carried_errands[active];

    for (uint8_t h = 0; h < 4; ++h) {
        if (h != active && s.helper_pos[h] == slot) {
            if (ctx.ruleset.buddy_tidy_free && get_room_state(s.rooms_mask, slot) != ROOM_CLEAR) {
                return true;
            }
            const auto& mc = s.carried_errands[h];
            if (!ac.empty() && (clim < 0 || mc.sz < static_cast<uint8_t>(clim))) return true;
            if (!mc.empty() && (clim < 0 || ac.sz < static_cast<uint8_t>(clim))) return true;
        }
    }

    if (active == HELPER_MOMMY && !s.mommy_free_errand_used) {
        if (get_room_state(s.rooms_mask, slot) != ROOM_BLOCKED) {
            uint8_t rz = ctx.room_zones[slot];
            if (!zone_is_locked_out(ctx, s, rz)) {
                if (clim < 0 || ac.sz < static_cast<uint8_t>(clim)) {
                    for (uint8_t cid : s.chore_row) {
                        if (CHORE_IS_ERRAND[cid] && CHORE_START_ZONE[cid] == rz) return true;
                    }
                }
                for (uint8_t cid : ac) {
                    if (CHORE_END_ZONE[cid] == static_cast<int8_t>(rz)) return true;
                }
            }
        }
    }
    return false;
}

uint8_t get_turn_event_draw_count(const BoardContext& ctx, const GameState& s) noexcept {
    const RuleSet& rs = ctx.ruleset;
    bool crunch = (rs.event_draw_on_clock_remaining >= 0) &&
                  (s.clock_remaining() <= static_cast<uint8_t>(rs.event_draw_on_clock_remaining));
    if (rs.calm_cleanup && is_all_chores_done(s)) crunch = false;
    bool mekimi_extra = rs.extra_event_on_mekimi_turn && (s.active_helper == HELPER_MEKIMI);
    uint8_t base = (crunch || mekimi_extra) ? 2 : 1;
    if (rs.one_more_thing && s.overtime_used) base = static_cast<uint8_t>(base + 1);
    return base;
}

int8_t pick_cluttered_first_in_zone(const BoardContext& ctx, uint32_t rooms_mask, uint8_t zone) noexcept {
    int8_t first_clear = -1;
    uint8_t n = ctx.zone_slot_counts[zone];
    for (uint8_t i = 0; i < n; ++i) {
        uint8_t sl = ctx.zone_slots[zone][i];
        uint8_t st = get_room_state(rooms_mask, sl);
        if (st == ROOM_CLUTTERED) return static_cast<int8_t>(sl);
        if (st == ROOM_CLEAR && first_clear < 0) first_clear = static_cast<int8_t>(sl);
    }
    return first_clear;
}

int8_t pick_cluttered_first_all_board(uint32_t rooms_mask) noexcept {
    int8_t first_clear = -1;
    for (uint8_t sl = 0; sl < 9; ++sl) {
        uint8_t st = get_room_state(rooms_mask, sl);
        if (st == ROOM_CLUTTERED) return static_cast<int8_t>(sl);
        if (st == ROOM_CLEAR && first_clear < 0) first_clear = static_cast<int8_t>(sl);
    }
    return first_clear;
}

void get_legal_moves(const BoardContext& ctx, const GameState& s, SmallVec<LegalMoveEntry, 8>& out) noexcept {
    out.clear();
    if (s.phase != Phase::TURN || s.actions_remaining == 0) return;

    uint8_t active = s.active_helper;
    uint8_t start = s.helper_pos[active];
    if (ctx.ruleset.blocked_stops_movement && get_room_state(s.rooms_mask, start) == ROOM_BLOCKED) return;

    uint16_t omask = ORTHO_NEIGHBOR_MASKS[start];
    if (active == HELPER_MEKIMI) {
        for (uint8_t sl = 0; sl < 9; ++sl) {
            if (sl == start) continue;
            bool ortho = (omask & (1u << sl)) != 0u;
            out.push_back({sl, !ortho});
        }
        return;
    }

    const auto& nbrs = ORTHO_NEIGHBORS[start];
    for (uint8_t i = 0; i < nbrs.count; ++i) {
        out.push_back({nbrs.slots[i], false});
    }
}

void get_legal_actions(const BoardContext& ctx, const GameState& s, std::vector<LegalActionEntry>& out) {
    out.clear();
    if (s.phase != Phase::TURN) return;

    const RuleSet& rs = ctx.ruleset;
    uint8_t active = s.active_helper;
    uint8_t slot = s.helper_pos[active];
    uint8_t rst = get_room_state(s.rooms_mask, slot);
    uint8_t rz = ctx.room_zones[slot];
    bool has_mate = false;
    for (uint8_t h = 0; h < 4; ++h) {
        if (h != active && s.helper_pos[h] == slot) { has_mate = true; break; }
    }
    bool nael_boost = has_nael_cluttered_boost(s.rooms_mask, s.helper_pos, slot);
    bool can_errand = (rst == ROOM_CLEAR) || (rst == ROOM_CLUTTERED && active == HELPER_MOMMY);
    bool can_team = (rst == ROOM_CLEAR) || nael_boost;
    bool z_locked = zone_is_locked_out(ctx, s, rz);
    bool has_ap = s.actions_remaining > 0;
    bool mommy_free = (active == HELPER_MOMMY) && !s.mommy_free_errand_used;
    int8_t clim = rs.errand_carry_limit;

    // 1. Tidy Room
    bool tidy_free = rs.buddy_tidy_free && has_mate;
    if (has_ap || tidy_free) {
        if (rst == ROOM_CLUTTERED) {
            out.push_back({ActionType::TIDY_CLUTTERED, tidy_free, 0, 0, 0});
        } else if (rst == ROOM_BLOCKED && (has_mate || active == HELPER_ABBA)) {
            out.push_back({ActionType::TIDY_BLOCKED, tidy_free, 0, 0, 0});
        }
    }

    // 2. Team Chores
    if (has_ap && has_mate && can_team && !z_locked) {
        for (uint8_t cid : s.chore_row) {
            if (!CHORE_IS_ERRAND[cid] && CHORE_START_ZONE[cid] == rz) {
                out.push_back({ActionType::TEAM_CHORE, false, cid, 0, 0});
            }
        }
    }

    // 3. Errands: Pick Up & Deliver
    const auto& ac = s.carried_errands[active];
    if ((has_ap || mommy_free) && can_errand && !z_locked) {
        if (clim < 0 || ac.sz < static_cast<uint8_t>(clim)) {
            for (uint8_t cid : s.chore_row) {
                if (CHORE_IS_ERRAND[cid] && CHORE_START_ZONE[cid] == rz) {
                    out.push_back({ActionType::PICK_UP_ERRAND, mommy_free, cid, 0, 0});
                }
            }
        }
        for (uint8_t cid : ac) {
            if (CHORE_END_ZONE[cid] == static_cast<int8_t>(rz)) {
                out.push_back({ActionType::DELIVER_ERRAND, mommy_free, cid, 0, 0});
            }
        }
    }

    // 4. Free Handoffs (exact SEAT_ORDER, Give then Take)
    if (has_mate) {
        for (uint8_t mate = 0; mate < 4; ++mate) {
            if (mate == active || s.helper_pos[mate] != slot) continue;
            const auto& mc = s.carried_errands[mate];
            if (clim < 0 || mc.sz < static_cast<uint8_t>(clim)) {
                for (uint8_t cid : ac) {
                    out.push_back({ActionType::GIVE_ERRAND, true, cid, 0, mate});
                }
            }
            if (clim < 0 || ac.sz < static_cast<uint8_t>(clim)) {
                for (uint8_t cid : mc) {
                    out.push_back({ActionType::TAKE_ERRAND, true, cid, 0, mate});
                }
            }
        }
    }

    // 5. Household Tools (ready_tools order, deduplicated by kind)
    if (has_ap) {
        uint8_t seen_kinds = 0;
        bool any_clut = has_any_cluttered(s.rooms_mask);
        uint8_t rem_clock = s.clock_remaining();
        bool has_summon = false;
        for (uint8_t h = 0; h < 4; ++h) {
            if (h != active && s.helper_pos[h] != slot) { has_summon = true; break; }
        }
        for (uint8_t tid : s.ready_tools) {
            uint8_t kind = TOOL_KIND_BY_IDX[tid];
            uint8_t kbit = static_cast<uint8_t>(1u << kind);
            if (seen_kinds & kbit) continue;
            seen_kinds |= kbit;

            if (kind == TOOL_ICE_COFFEE && any_clut) {
                out.push_back({ActionType::USE_ICE_COFFEE, false, 0, tid, 0});
            } else if (kind == TOOL_SNACK_SUMMONS && has_summon) {
                out.push_back({ActionType::USE_SNACK_SUMMONS, false, 0, tid, 0});
            } else if (kind == TOOL_EARLY_PREP && s.clock_shields.sz < rem_clock) {
                out.push_back({ActionType::USE_EARLY_PREP, false, 0, tid, 0});
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Core Action & Move Reducers
// ---------------------------------------------------------------------------
bool apply_move(const BoardContext& ctx, GameState& s, uint8_t target_slot) noexcept {
    if (s.phase != Phase::TURN || s.actions_remaining == 0 || target_slot >= 9) return false;
    uint8_t active = s.active_helper;
    uint8_t start = s.helper_pos[active];
    if (target_slot == start) return false;
    if (ctx.ruleset.blocked_stops_movement && get_room_state(s.rooms_mask, start) == ROOM_BLOCKED) return false;
    if (active != HELPER_MEKIMI && ((ORTHO_NEIGHBOR_MASKS[start] & (1u << target_slot)) == 0u)) return false;

    s.helper_pos[active] = target_slot;
    --s.actions_remaining;
    finalize_action_step_inplace(ctx, s);
    return true;
}

bool apply_tidy(const BoardContext& ctx, GameState& s) noexcept {
    if (s.phase != Phase::TURN) return false;
    uint8_t active = s.active_helper;
    uint8_t slot = s.helper_pos[active];
    uint8_t rst = get_room_state(s.rooms_mask, slot);
    if (rst == ROOM_CLEAR) return false;
    bool mate = false;
    for (uint8_t h = 0; h < 4; ++h) {
        if (h != active && s.helper_pos[h] == slot) { mate = true; break; }
    }
    bool tidy_free = ctx.ruleset.buddy_tidy_free && mate;
    if (s.actions_remaining == 0 && !tidy_free) return false;
    if (rst == ROOM_BLOCKED && active != HELPER_ABBA && !mate) return false;
    s.rooms_mask = set_room_state(s.rooms_mask, slot, ROOM_CLEAR);
    if (!tidy_free) --s.actions_remaining;
    finalize_action_step_inplace(ctx, s);
    return true;
}

bool apply_team_chore(const BoardContext& ctx, GameState& s, uint8_t chore_idx) noexcept {
    if (s.phase != Phase::TURN || s.actions_remaining == 0 || chore_idx >= 18) return false;
    if (CHORE_IS_ERRAND[chore_idx]) return false;
    uint8_t active = s.active_helper;
    uint8_t slot = s.helper_pos[active];
    uint8_t rz = ctx.room_zones[slot];
    if (CHORE_START_ZONE[chore_idx] != rz) return false;
    if (zone_is_locked_out(ctx, s, rz)) return false;
    uint8_t rst = get_room_state(s.rooms_mask, slot);
    if (rst != ROOM_CLEAR && !has_nael_cluttered_boost(s.rooms_mask, s.helper_pos, slot)) return false;
    bool mate = false;
    for (uint8_t h = 0; h < 4; ++h) {
        if (h != active && s.helper_pos[h] == slot) { mate = true; break; }
    }
    if (!mate) return false;
    if (!s.chore_row.erase_first(chore_idx)) return false;

    if (s.priority_chore_id == static_cast<int8_t>(chore_idx)) s.priority_chore_id = -1;
    s.done_chores.push_back(chore_idx);
    s.done_mask |= 1u << chore_idx;
    --s.actions_remaining;
    finalize_action_step_inplace(ctx, s);
    return true;
}

bool apply_pickup_errand(const BoardContext& ctx, GameState& s, uint8_t chore_idx) noexcept {
    if (s.phase != Phase::TURN || chore_idx >= 18 || !CHORE_IS_ERRAND[chore_idx]) return false;
    uint8_t active = s.active_helper;
    bool mommy_free = (active == HELPER_MOMMY) && !s.mommy_free_errand_used;
    if (s.actions_remaining == 0 && !mommy_free) return false;
    uint8_t slot = s.helper_pos[active];
    uint8_t rz = ctx.room_zones[slot];
    if (CHORE_START_ZONE[chore_idx] != rz) return false;
    if (zone_is_locked_out(ctx, s, rz)) return false;
    uint8_t rst = get_room_state(s.rooms_mask, slot);
    if (rst != ROOM_CLEAR && !(rst == ROOM_CLUTTERED && active == HELPER_MOMMY)) return false;
    int8_t clim = ctx.ruleset.errand_carry_limit;
    if (clim >= 0 && s.carried_errands[active].sz >= static_cast<uint8_t>(clim)) return false;
    if (!s.chore_row.erase_first(chore_idx)) return false;

    if (s.priority_chore_id == static_cast<int8_t>(chore_idx)) s.priority_chore_id = -1;
    s.carried_errands[active].push_back(chore_idx);
    if (mommy_free) s.mommy_free_errand_used = true;
    else --s.actions_remaining;
    finalize_action_step_inplace(ctx, s);
    return true;
}

bool apply_deliver_errand(const BoardContext& ctx, GameState& s, uint8_t chore_idx) noexcept {
    if (s.phase != Phase::TURN || chore_idx >= 18) return false;
    uint8_t active = s.active_helper;
    bool mommy_free = (active == HELPER_MOMMY) && !s.mommy_free_errand_used;
    if (s.actions_remaining == 0 && !mommy_free) return false;
    uint8_t slot = s.helper_pos[active];
    uint8_t rz = ctx.room_zones[slot];
    if (CHORE_END_ZONE[chore_idx] != static_cast<int8_t>(rz)) return false;
    if (zone_is_locked_out(ctx, s, rz)) return false;
    uint8_t rst = get_room_state(s.rooms_mask, slot);
    if (rst != ROOM_CLEAR && !(rst == ROOM_CLUTTERED && active == HELPER_MOMMY)) return false;
    if (!s.carried_errands[active].erase_first(chore_idx)) return false;

    s.done_chores.push_back(chore_idx);
    s.done_mask |= 1u << chore_idx;
    if (mommy_free) s.mommy_free_errand_used = true;
    else --s.actions_remaining;
    finalize_action_step_inplace(ctx, s);
    return true;
}

bool apply_give_errand(const BoardContext& ctx, GameState& s, uint8_t chore_idx, uint8_t target_helper) noexcept {
    if (s.phase != Phase::TURN || target_helper >= 4) return false;
    uint8_t active = s.active_helper;
    if (target_helper == active || s.helper_pos[target_helper] != s.helper_pos[active]) return false;
    int8_t clim = ctx.ruleset.errand_carry_limit;
    if (clim >= 0 && s.carried_errands[target_helper].sz >= static_cast<uint8_t>(clim)) return false;
    if (!s.carried_errands[active].erase_first(chore_idx)) return false;

    s.carried_errands[target_helper].push_back(chore_idx);
    finalize_action_step_inplace(ctx, s);
    return true;
}

bool apply_take_errand(const BoardContext& ctx, GameState& s, uint8_t chore_idx, uint8_t target_helper) noexcept {
    if (s.phase != Phase::TURN || target_helper >= 4) return false;
    uint8_t active = s.active_helper;
    if (target_helper == active || s.helper_pos[target_helper] != s.helper_pos[active]) return false;
    int8_t clim = ctx.ruleset.errand_carry_limit;
    if (clim >= 0 && s.carried_errands[active].sz >= static_cast<uint8_t>(clim)) return false;
    if (!s.carried_errands[target_helper].erase_first(chore_idx)) return false;

    s.carried_errands[active].push_back(chore_idx);
    finalize_action_step_inplace(ctx, s);
    return true;
}

bool apply_early_prep(const BoardContext& ctx, GameState& s, int8_t preferred_tool_idx) noexcept {
    if (s.phase != Phase::TURN || s.actions_remaining == 0) return false;
    if (s.clock_shields.sz >= s.clock_remaining()) return false;
    int8_t tid = -1;
    for (uint8_t t : s.ready_tools) {
        if (TOOL_KIND_BY_IDX[t] == TOOL_EARLY_PREP) {
            if (preferred_tool_idx < 0 || preferred_tool_idx == static_cast<int8_t>(t)) {
                tid = static_cast<int8_t>(t);
                break;
            }
        }
    }
    if (tid < 0) return false;
    s.ready_tools.erase_first(static_cast<uint8_t>(tid));
    --s.ready_tool_counts[TOOL_EARLY_PREP];
    s.clock_shields.push_back(static_cast<uint8_t>(tid));
    --s.actions_remaining;
    finalize_action_step_inplace(ctx, s);
    return true;
}

bool apply_end_turn_actions(const BoardContext& ctx, GameState& s) noexcept {
    if (s.phase != Phase::TURN) return false;
    if (ctx.ruleset.double_or_nothing && s.in_rush) {
        s.actions_remaining = 0;
        s.phase = Phase::SUBSTEP;
        s.substep_kind = SubstepKind::RUSH_DECISION;
        return true;
    }
    if (ctx.ruleset.one_more_thing && !s.overtime_used) {
        s.actions_remaining = 0;
        s.phase = Phase::SUBSTEP;
        s.substep_kind = SubstepKind::OVERTIME_DECISION;
        return true;
    }
    if (ctx.ruleset.refill_timing == RefillTiming::END_OF_TURN) {
        refill_chore_row_inplace(ctx, s);
    }
    s.actions_remaining = 0;
    s.phase = Phase::EVENT_READY;
    return true;
}

bool apply_overtime_choice(const BoardContext& ctx, GameState& s, bool take_overtime) noexcept {
    if (s.phase != Phase::SUBSTEP || s.substep_kind != SubstepKind::OVERTIME_DECISION) return false;
    s.substep_kind = SubstepKind::NONE;
    if (take_overtime) {
        s.overtime_used = true;
        s.actions_remaining = 1;
        s.phase = Phase::TURN;
    } else {
        if (ctx.ruleset.refill_timing == RefillTiming::END_OF_TURN) {
            refill_chore_row_inplace(ctx, s);
        }
        s.actions_remaining = 0;
        s.phase = Phase::EVENT_READY;
    }
    return true;
}

bool apply_baton_pick(const BoardContext& ctx, GameState& s, uint8_t next_helper) noexcept {
    (void)ctx;
    if (s.phase != Phase::SUBSTEP || s.substep_kind != SubstepKind::BATON_PICK) return false;
    if (next_helper >= 4 || (s.acted_helpers_mask & (1u << next_helper)) != 0) return false;
    s.active_helper = next_helper;
    s.turn_in_round = static_cast<uint8_t>(__builtin_popcount(s.acted_helpers_mask) + 1);
    ++s.total_turns;
    s.actions_remaining = turn_start_ap(ctx.ruleset, s);
    s.mommy_free_errand_used = false;
    s.overtime_used = false;
    s.in_rush = false;
    s.rush_zone_mask = 0;
    s.rush_pushes = 0;
    s.substep_kind = SubstepKind::NONE;
    s.phase = Phase::TURN;
    return true;
}

bool apply_rush_choice(const BoardContext& ctx, GameState& s, bool push, EventTrace* trace_out) noexcept {
    if (s.phase != Phase::SUBSTEP || s.substep_kind != SubstepKind::RUSH_DECISION) return false;
    if (trace_out) {
        trace_out->reset();
        trace_out->valid = true;
    }
    if (!push) {
        s.in_rush = false;
        s.rush_zone_mask = 0;
        s.rush_pushes = 0;
        s.substep_kind = SubstepKind::NONE;
        s.phase = Phase::EVENT_RESOLVED;
        return true;
    }
    auto r = draw_and_resolve_one_event_inplace(ctx, s, 0, true, trace_out);
    if (trace_out) trace_out->reshuffled_discard = r.reshuffled;
    if (r.lost) {
        s.in_rush = false;
        s.rush_zone_mask = 0;
        s.rush_pushes = 0;
        s.substep_kind = SubstepKind::NONE;
        return true;
    }
    if (r.drawn_card < 0 || r.drawn_card == TIME_FLIES_EVENT_CARD) {
        s.in_rush = false;
        s.rush_zone_mask = 0;
        s.rush_pushes = 0;
        s.substep_kind = SubstepKind::NONE;
        s.phase = Phase::EVENT_RESOLVED;
        return true;
    }
    if (r.drawn_card < 10) {
        // Tool: safe, grants 2 bonus Actions!
        ++s.rush_pushes;
        s.actions_remaining = 2;
        s.substep_kind = SubstepKind::NONE;
        s.phase = Phase::TURN;
        return true;
    }
    uint8_t sidx = static_cast<uint8_t>(r.drawn_card - 10);
    uint8_t hit_mask = static_cast<uint8_t>(1u << SLOW_ZONE1_BY_IDX[sidx]);
    if (SLOW_KIND_BY_IDX[sidx] == SLOW_DOUBLE_TROUBLE) {
        hit_mask |= static_cast<uint8_t>(1u << SLOW_ZONE2_BY_IDX[sidx]);
    }
    if ((s.rush_zone_mask & hit_mask) != 0u) {
        // BUST! Duplicate Zone flips 1 Clock card and ends Rush immediately
        s.in_rush = false;
        s.rush_zone_mask = 0;
        s.rush_pushes = 0;
        s.substep_kind = SubstepKind::NONE;
        if (!trigger_clock_flip_inplace(ctx, s, LossCategory::RUSH_BUST, trace_out)) {
            s.phase = Phase::EVENT_RESOLVED;
        }
        return true;
    }
    // Safe new Zone: grants 2 bonus Actions (once-per-turn powers do NOT reset)
    s.rush_zone_mask |= hit_mask;
    ++s.rush_pushes;
    s.actions_remaining = 2;
    s.substep_kind = SubstepKind::NONE;
    s.phase = Phase::TURN;
    return true;
}

// ---------------------------------------------------------------------------
// Substeps & Atomic Tool Wrappers
// ---------------------------------------------------------------------------
bool begin_ice_coffee(const BoardContext& ctx, GameState& s, int8_t preferred_tool_idx) noexcept {
    (void)ctx;
    if (s.phase != Phase::TURN || s.actions_remaining == 0 || !has_any_cluttered(s.rooms_mask)) return false;
    int8_t tid = -1;
    for (uint8_t t : s.ready_tools) {
        if (TOOL_KIND_BY_IDX[t] == TOOL_ICE_COFFEE) {
            if (preferred_tool_idx < 0 || preferred_tool_idx == static_cast<int8_t>(t)) {
                tid = static_cast<int8_t>(t);
                break;
            }
        }
    }
    if (tid < 0) return false;
    s.phase = Phase::SUBSTEP;
    s.substep_kind = SubstepKind::ICE_COFFEE_PICK;
    s.substep_tool_idx = static_cast<uint8_t>(tid);
    s.substep_selected_slots.clear();
    return true;
}

bool toggle_ice_coffee_slot(const BoardContext& ctx, GameState& s, uint8_t slot) noexcept {
    (void)ctx;
    if (s.phase != Phase::SUBSTEP || s.substep_kind != SubstepKind::ICE_COFFEE_PICK || slot >= 9) return false;
    if (get_room_state(s.rooms_mask, slot) != ROOM_CLUTTERED) return false;
    if (s.substep_selected_slots.contains(slot)) {
        s.substep_selected_slots.erase_first(slot);
    } else if (s.substep_selected_slots.sz < 2) {
        s.substep_selected_slots.push_back(slot);
    } else {
        uint8_t second = s.substep_selected_slots[1];
        s.substep_selected_slots.clear();
        s.substep_selected_slots.push_back(second);
        s.substep_selected_slots.push_back(slot);
    }
    return true;
}

bool confirm_ice_coffee(const BoardContext& ctx, GameState& s) noexcept {
    if (s.phase != Phase::SUBSTEP || s.substep_kind != SubstepKind::ICE_COFFEE_PICK) return false;
    if (s.substep_selected_slots.empty() || !s.ready_tools.contains(s.substep_tool_idx)) return false;
    for (uint8_t sl : s.substep_selected_slots) {
        s.rooms_mask = set_room_state(s.rooms_mask, sl, ROOM_CLEAR);
    }
    s.ready_tools.erase_first(s.substep_tool_idx);
    --s.ready_tool_counts[TOOL_ICE_COFFEE];
    s.event_discard.push_back(s.substep_tool_idx);
    --s.actions_remaining;
    finalize_action_step_inplace(ctx, s);
    return true;
}

bool begin_snack_summons(const BoardContext& ctx, GameState& s, int8_t preferred_tool_idx) noexcept {
    (void)ctx;
    if (s.phase != Phase::TURN || s.actions_remaining == 0) return false;
    uint8_t active = s.active_helper;
    uint8_t slot = s.helper_pos[active];
    bool any_other = false;
    for (uint8_t h = 0; h < 4; ++h) {
        if (h != active && s.helper_pos[h] != slot) { any_other = true; break; }
    }
    if (!any_other) return false;
    int8_t tid = -1;
    for (uint8_t t : s.ready_tools) {
        if (TOOL_KIND_BY_IDX[t] == TOOL_SNACK_SUMMONS) {
            if (preferred_tool_idx < 0 || preferred_tool_idx == static_cast<int8_t>(t)) {
                tid = static_cast<int8_t>(t);
                break;
            }
        }
    }
    if (tid < 0) return false;
    s.phase = Phase::SUBSTEP;
    s.substep_kind = SubstepKind::SNACK_SUMMONS_PICK;
    s.substep_tool_idx = static_cast<uint8_t>(tid);
    s.substep_selected_slots.clear();
    return true;
}

bool pick_snack_helper(const BoardContext& ctx, GameState& s, uint8_t target_helper) noexcept {
    if (s.phase != Phase::SUBSTEP || s.substep_kind != SubstepKind::SNACK_SUMMONS_PICK || target_helper >= 4) return false;
    uint8_t active = s.active_helper;
    uint8_t slot = s.helper_pos[active];
    if (target_helper == active || s.helper_pos[target_helper] == slot) return false;
    if (!s.ready_tools.contains(s.substep_tool_idx)) return false;

    s.helper_pos[target_helper] = slot;
    s.ready_tools.erase_first(s.substep_tool_idx);
    --s.ready_tool_counts[TOOL_SNACK_SUMMONS];
    s.event_discard.push_back(s.substep_tool_idx);
    --s.actions_remaining;
    finalize_action_step_inplace(ctx, s);
    return true;
}

bool cancel_substep(GameState& s) noexcept {
    if (s.phase != Phase::SUBSTEP) return false;
    s.phase = Phase::TURN;
    s.substep_kind = SubstepKind::NONE;
    s.substep_selected_slots.clear();
    return true;
}

bool apply_ice_coffee(const BoardContext& ctx, GameState& s, const uint8_t* slots, uint8_t count, int8_t preferred_tool_idx) noexcept {
    if (count < 1 || count > 2) return false;
    uint8_t unique[2];
    uint8_t un = 0;
    for (uint8_t i = 0; i < count; ++i) {
        uint8_t sl = slots[i];
        if (sl >= 9 || get_room_state(s.rooms_mask, sl) != ROOM_CLUTTERED) return false;
        if (un == 0 || unique[0] != sl) unique[un++] = sl;
    }
    GameState tmp = s;
    if (!begin_ice_coffee(ctx, tmp, preferred_tool_idx)) return false;
    for (uint8_t i = 0; i < un; ++i) {
        if (!toggle_ice_coffee_slot(ctx, tmp, unique[i])) return false;
    }
    if (!confirm_ice_coffee(ctx, tmp)) return false;
    s = tmp;
    return true;
}

bool apply_snack_summons(const BoardContext& ctx, GameState& s, uint8_t target_helper, int8_t preferred_tool_idx) noexcept {
    GameState tmp = s;
    if (!begin_snack_summons(ctx, tmp, preferred_tool_idx)) return false;
    if (!pick_snack_helper(ctx, tmp, target_helper)) return false;
    s = tmp;
    return true;
}

bool apply_action_by_id(const BoardContext& ctx, GameState& s, std::string_view action_id) {
    std::vector<LegalActionEntry> legal;
    get_legal_actions(ctx, s, legal);
    for (const auto& a : legal) {
        if (a.action_id() == action_id) {
            switch (a.type) {
                case ActionType::TIDY_CLUTTERED:
                case ActionType::TIDY_BLOCKED:
                    return apply_tidy(ctx, s);
                case ActionType::TEAM_CHORE:
                    return apply_team_chore(ctx, s, a.chore_idx);
                case ActionType::PICK_UP_ERRAND:
                    return apply_pickup_errand(ctx, s, a.chore_idx);
                case ActionType::DELIVER_ERRAND:
                    return apply_deliver_errand(ctx, s, a.chore_idx);
                case ActionType::GIVE_ERRAND:
                    return apply_give_errand(ctx, s, a.chore_idx, a.target_helper);
                case ActionType::TAKE_ERRAND:
                    return apply_take_errand(ctx, s, a.chore_idx, a.target_helper);
                case ActionType::USE_ICE_COFFEE:
                    return begin_ice_coffee(ctx, s, static_cast<int8_t>(a.tool_idx));
                case ActionType::USE_SNACK_SUMMONS:
                    return begin_snack_summons(ctx, s, static_cast<int8_t>(a.tool_idx));
                case ActionType::USE_EARLY_PREP:
                    return apply_early_prep(ctx, s, static_cast<int8_t>(a.tool_idx));
            }
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Step 2: Event Flip & End-of-Round Resolution
// ---------------------------------------------------------------------------
bool resolve_event_flip(const BoardContext& ctx, GameState& s, EventTrace* trace_out) noexcept {
    if (s.phase != Phase::EVENT_READY) return false;
    if (trace_out) {
        trace_out->reset();
        trace_out->valid = true;
    }

    int draws_remaining = get_turn_event_draw_count(ctx, s);
    bool any_reshuffled = false;
    bool reshuffle_bonus_used = false;
    int8_t last_drawn = -1;

    while (draws_remaining > 0) {
        --draws_remaining;
        auto r1 = draw_and_resolve_one_event_inplace(ctx, s, 0, !reshuffle_bonus_used, trace_out);
        last_drawn = r1.drawn_card;
        if (r1.reshuffled) any_reshuffled = true;
        if (r1.lost) {
            if (trace_out) trace_out->reshuffled_discard = any_reshuffled;
            return true;
        }
        if (r1.trig_reshuffle_bonus) {
            reshuffle_bonus_used = true;
            ++draws_remaining;
        }
        if (r1.trig_overflow_extra) {
            auto r2 = draw_and_resolve_one_event_inplace(ctx, s, MAX_OVERFLOW_DEPTH, !reshuffle_bonus_used, trace_out);
            if (r2.reshuffled) any_reshuffled = true;
            if (r2.lost) {
                if (trace_out) trace_out->reshuffled_discard = any_reshuffled;
                return true;
            }
            if (r2.trig_reshuffle_bonus) {
                reshuffle_bonus_used = true;
                ++draws_remaining;
            }
        }
    }

    if (ctx.ruleset.double_or_nothing) {
        if (last_drawn < 0 || last_drawn == TIME_FLIES_EVENT_CARD) {
            s.in_rush = false;
            s.rush_zone_mask = 0;
            s.rush_pushes = 0;
            s.phase = Phase::EVENT_RESOLVED;
        } else {
            s.in_rush = true;
            s.rush_pushes = 0;
            s.rush_zone_mask = 0;
            if (last_drawn >= 10) {
                uint8_t sidx = static_cast<uint8_t>(last_drawn - 10);
                s.rush_zone_mask |= static_cast<uint8_t>(1u << SLOW_ZONE1_BY_IDX[sidx]);
                if (SLOW_KIND_BY_IDX[sidx] == SLOW_DOUBLE_TROUBLE) {
                    s.rush_zone_mask |= static_cast<uint8_t>(1u << SLOW_ZONE2_BY_IDX[sidx]);
                }
            }
            s.phase = Phase::SUBSTEP;
            s.substep_kind = SubstepKind::RUSH_DECISION;
        }
        if (trace_out) trace_out->reshuffled_discard = any_reshuffled;
        return true;
    }

    s.phase = Phase::EVENT_RESOLVED;
    if (trace_out) trace_out->reshuffled_discard = any_reshuffled;
    return true;
}

bool advance_after_event(const BoardContext& ctx, GameState& s, EventTrace* eor_event_trace_out) noexcept {
    if (s.phase != Phase::EVENT_RESOLVED) return false;
    if (eor_event_trace_out) eor_event_trace_out->reset();

    const RuleSet& rs = ctx.ruleset;

    if (rs.baton_pass) {
        s.acted_helpers_mask |= static_cast<uint8_t>(1u << s.active_helper);
        uint8_t rem = static_cast<uint8_t>(4 - __builtin_popcount(s.acted_helpers_mask & 0xFu));
        if (rem == 1) {
            uint8_t last_h = 0;
            for (uint8_t h = 0; h < 4; ++h) {
                if ((s.acted_helpers_mask & (1u << h)) == 0) { last_h = h; break; }
            }
            s.active_helper = last_h;
            s.turn_in_round = 4;
            ++s.total_turns;
            s.actions_remaining = turn_start_ap(rs, s);
            s.mommy_free_errand_used = false;
            s.overtime_used = false;
            s.in_rush = false;
            s.rush_zone_mask = 0;
            s.rush_pushes = 0;
            s.phase = Phase::TURN;
            return true;
        }
        if (rem > 1) {
            s.overtime_used = false;
            s.in_rush = false;
            s.rush_zone_mask = 0;
            s.rush_pushes = 0;
            s.phase = Phase::SUBSTEP;
            s.substep_kind = SubstepKind::BATON_PICK;
            return true;
        }
        // rem == 0: fall through to End-of-Round Clock flip!
    } else if (s.turn_in_round < 4) {
        s.active_helper = s.turn_in_round;
        ++s.turn_in_round;
        ++s.total_turns;
        s.actions_remaining = turn_start_ap(rs, s);
        s.mommy_free_errand_used = false;
        s.overtime_used = false;
        s.in_rush = false;
        s.rush_zone_mask = 0;
        s.rush_pushes = 0;
        s.phase = Phase::TURN;
        return true;
    }

    // End of Round (after final Helper's turn)
    // 1) Normal End-of-Round Clock flip (or Cousin Aviel shield)
    if (trigger_clock_flip_inplace(ctx, s, LossCategory::CLOCK_EOR, nullptr)) {
        return true;
    }

    // 2) End-of-Round Blocked Tax Threshold
    if (rs.end_of_round_blocked_tax_threshold >= 0 &&
        count_blocked_rooms(s.rooms_mask) >= static_cast<uint8_t>(rs.end_of_round_blocked_tax_threshold)) {
        if (trigger_clock_flip_inplace(ctx, s, LossCategory::BLOCKED_TAX, nullptr)) {
            return true;
        }
    }

    // 3) Priority Leftmost Mission Penalty
    if (rs.priority_leftmost_mission != PriorityLeftmostRule::NONE &&
        s.priority_chore_id >= 0 &&
        s.chore_row.contains(static_cast<uint8_t>(s.priority_chore_id))) {
        if (rs.priority_leftmost_mission == PriorityLeftmostRule::EOR_CLOCK_FLIP) {
            if (trigger_clock_flip_inplace(ctx, s, LossCategory::PRIORITY, nullptr)) {
                return true;
            }
        } else if (rs.priority_leftmost_mission == PriorityLeftmostRule::EOR_EXTRA_EVENT) {
            if (eor_event_trace_out) eor_event_trace_out->valid = true;
            auto r1 = draw_and_resolve_one_event_inplace(ctx, s, 0, false, eor_event_trace_out);
            bool any_reshuf = r1.reshuffled;
            if (r1.lost) {
                if (eor_event_trace_out) eor_event_trace_out->reshuffled_discard = any_reshuf;
                return true;
            }
            if (r1.trig_overflow_extra) {
                auto r2 = draw_and_resolve_one_event_inplace(ctx, s, MAX_OVERFLOW_DEPTH, false, eor_event_trace_out);
                any_reshuf = any_reshuf || r2.reshuffled;
                if (r2.lost) {
                    if (eor_event_trace_out) eor_event_trace_out->reshuffled_discard = any_reshuf;
                    return true;
                }
            }
            if (eor_event_trace_out) eor_event_trace_out->reshuffled_discard = any_reshuf;
        }
    }

    // Start next round
    ++s.round_num;
    s.overtime_used = false;
    s.in_rush = false;
    s.rush_zone_mask = 0;
    s.rush_pushes = 0;
    if (rs.priority_leftmost_mission != PriorityLeftmostRule::NONE) {
        s.priority_chore_id = s.chore_row.empty() ? -1 : static_cast<int8_t>(s.chore_row[0]);
    }
    if (rs.baton_pass) {
        s.acted_helpers_mask = 0;
        s.phase = Phase::SUBSTEP;
        s.substep_kind = SubstepKind::BATON_PICK;
        return true;
    }

    s.turn_in_round = 1;
    ++s.total_turns;
    s.active_helper = HELPER_ABBA;
    s.actions_remaining = turn_start_ap(rs, s);
    s.mommy_free_errand_used = false;
    s.phase = Phase::TURN;
    return true;
}

}  // namespace shabbat
