#include "determinizer.hpp"

#include <algorithm>

namespace shabbat {

namespace {

GameState sample_determinization_impl(
    const ObservableState& obs,
    int8_t forced_top_type,
    FastRng& rng) noexcept {
    const BoardContext& ctx = *obs.ctx;
    const RuleSet& rs = ctx.ruleset;

    GameState s{};
    // Fresh non-leaking RNG seed strictly from search RNG
    uint32_t fresh_seed = rng.next_u32();
    s.seed = (fresh_seed == 0) ? 1u : fresh_seed;
    s.total_turns = obs.total_turns;
    s.round_num = obs.round_num;
    s.turn_in_round = obs.turn_in_round;
    s.active_helper = obs.active_helper;
    s.actions_remaining = obs.actions_remaining;
    s.mommy_free_errand_used = obs.mommy_free_errand_used;
    s.phase = obs.phase;
    s.loss_category = obs.loss_category;

    s.rooms_mask = obs.rooms_mask;
    s.done_mask = obs.done_mask;
    s.ever_revealed_tool_mask = obs.ever_revealed_tool_mask;
    for (int h = 0; h < 4; ++h) {
        s.helper_pos[h] = obs.helper_pos[h];
        s.carried_errands[h] = obs.carried_errands[h];
    }
    for (int k = 0; k < 3; ++k) s.ready_tool_counts[k] = obs.ready_tool_counts[k];
    s.clock_flipped_count = obs.clock_flipped_count;
    s.reshuffle_count = obs.reshuffle_count;
    s.priority_chore_id = obs.priority_chore_id;
    s.substep_kind = obs.substep_kind;
    s.substep_tool_idx = obs.substep_tool_idx;
    s.substep_selected_slots = obs.substep_selected_slots;
    s.overtime_used = obs.overtime_used;
    s.acted_helpers_mask = obs.acted_helpers_mask;
    s.in_rush = obs.in_rush;
    s.rush_zone_mask = obs.rush_zone_mask;
    s.rush_pushes = obs.rush_pushes;
    s.surge_layer_sz[0] = obs.surge_layer_sz[0];
    s.surge_layer_sz[1] = obs.surge_layer_sz[1];

    // 1. Rooms (9 on board + 3 boxed)
    uint16_t board_mask = 0;
    for (int i = 0; i < 9; ++i) board_mask |= static_cast<uint16_t>(1u << ctx.room_ids[i]);
    for (uint8_t r = 0; r < 12; ++r) {
        if ((board_mask & (1u << r)) == 0) s.boxed_rooms.push_back(r);
    }

    // 2. Chores (exact visible + uniform split of unseen into chore_deck / boxed_chores)
    s.chore_row = obs.chore_row;
    s.done_chores = obs.done_chores;
    uint8_t unseen_chores[18];
    uint8_t n_unseen_chores = 0;
    for (uint8_t c = 0; c < 18; ++c) {
        if ((obs.seen_mission_mask & (1u << c)) == 0) {
            unseen_chores[n_unseen_chores++] = c;
        }
    }
    rng.shuffle(unseen_chores, n_unseen_chores);
    for (uint8_t i = 0; i < obs.chore_deck_count && i < n_unseen_chores; ++i) {
        s.chore_deck.push_back(unseen_chores[i]);
    }
    for (uint8_t i = obs.chore_deck_count; i < n_unseen_chores; ++i) {
        s.boxed_chores.push_back(unseen_chores[i]);
    }

    // 3. Clock
    uint8_t afternoon_n = static_cast<uint8_t>(obs.clock_length - 1);
    for (uint8_t i = 0; i < afternoon_n; ++i) s.clock_row.push_back(i);
    s.clock_row.push_back(SHABBAT_BEGINS_CLOCK_IDX);
    for (uint8_t i = afternoon_n; i < 9; ++i) s.boxed_clock_cards.push_back(i);

    // 4. Slow-Downs in event_deck & boxed_slow_downs
    s.event_discard = obs.event_discard;
    uint32_t discard_slow_mask = 0;
    for (uint8_t ec : obs.event_discard) {
        if (ec >= 10) discard_slow_mask |= 1u << (ec - 10);
    }
    uint32_t boxed_slow_mask = 0;
    if (!obs.time_flies_in_deck && ((discard_slow_mask & (1u << TIME_FLIES_SLOW_IDX)) == 0)) {
        s.boxed_slow_downs.push_back(TIME_FLIES_SLOW_IDX);
        boxed_slow_mask |= 1u << TIME_FLIES_SLOW_IDX;
    }
    uint8_t deck_slows[18];
    uint8_t n_deck_slows = 0;
    for (uint8_t i = 0; i < 18; ++i) {
        if (((discard_slow_mask | boxed_slow_mask) & (1u << i)) == 0) {
            deck_slows[n_deck_slows++] = static_cast<uint8_t>(10 + i);
        }
    }

    // 5. Tools across ready_tools, clock_shields, event_discard, surge layers, event_deck, boxed_tools
    s.ready_tools = obs.ready_tools;
    uint16_t used_tools = 0;
    for (uint8_t t : obs.ready_tools) used_tools |= static_cast<uint16_t>(1u << t);
    for (uint8_t ec : obs.event_discard) {
        if (ec < 10) used_tools |= static_cast<uint16_t>(1u << ec);
    }
    uint16_t layer_tools_union = static_cast<uint16_t>(obs.surge_layer_tool_masks[0] | obs.surge_layer_tool_masks[1]);
    used_tools |= layer_tools_union;

    int8_t top_card = obs.top_event_card;
    if (top_card >= 0 && top_card < 10 && obs.surge_layer_sz[0] == 0) {
        used_tools |= static_cast<uint16_t>(1u << top_card);
    }

    // Reconstruct placed clock_shields from revealed Aviel IDs not in ready/discard/layers/top_card
    uint8_t shield_cands[3];
    uint8_t n_sc = 0;
    for (uint8_t tid = 7; tid < 10; ++tid) {
        if (((used_tools & (1u << tid)) == 0) && ((obs.ever_revealed_tool_mask & (1u << tid)) != 0)) {
            shield_cands[n_sc++] = tid;
        }
    }
    for (uint8_t tid = 7; tid < 10 && n_sc < obs.clock_shields_count; ++tid) {
        if ((used_tools & (1u << tid)) == 0) {
            bool dup = false;
            for (uint8_t j = 0; j < n_sc; ++j) if (shield_cands[j] == tid) dup = true;
            if (!dup) shield_cands[n_sc++] = tid;
        }
    }
    for (uint8_t i = 0; i < obs.clock_shields_count && i < n_sc; ++i) {
        s.clock_shields.push_back(shield_cands[i]);
        used_tools |= static_cast<uint16_t>(1u << shield_cands[i]);
    }

    // Pre-boxed Aviels excluded by max_aviel_in_play
    uint16_t pre_boxed_mask = 0;
    for (uint8_t tid = static_cast<uint8_t>(7 + rs.max_aviel_in_play); tid < 10; ++tid) {
        if ((used_tools & (1u << tid)) == 0) {
            pre_boxed_mask |= static_cast<uint16_t>(1u << tid);
            used_tools |= static_cast<uint16_t>(1u << tid);
        }
    }

    // Separate Surge-layer Slow-Downs from base-deck Slow-Downs
    uint8_t layer_buf[2][28];
    uint8_t layer_len[2] = {0, 0};
    bool slow_assigned[18]{};
    if (obs.surge_layer_sz[0] > 0) {
        for (int li = 0; li < 2; ++li) {
            if (obs.surge_layer_sz[li] == 0) continue;
            for (uint8_t tid = 0; tid < 10; ++tid) {
                if (obs.surge_layer_tool_masks[li] & (1u << tid)) {
                    layer_buf[li][layer_len[li]++] = tid;
                }
            }
            for (int et = 3; et < NUM_EVENT_TYPES; ++et) {
                uint8_t need_c = obs.surge_layer_type_counts[li][et];
                if (need_c == 0) continue;
                uint8_t match_s[18];
                uint8_t nm = 0;
                for (uint8_t i = 0; i < n_deck_slows; ++i) {
                    uint8_t c = deck_slows[i];
                    if (!slow_assigned[c - 10] && event_card_type(c) == static_cast<uint8_t>(et)) {
                        match_s[nm++] = c;
                    }
                }
                rng.shuffle(match_s, nm);
                for (uint8_t k = 0; k < need_c && k < nm; ++k) {
                    layer_buf[li][layer_len[li]++] = match_s[k];
                    slow_assigned[match_s[k] - 10] = true;
                }
            }
            rng.shuffle(layer_buf[li], layer_len[li]);
        }
    }

    uint8_t deck_tools[10];
    uint8_t n_deck_tools = 0;
    int8_t pinned_top = (obs.surge_layer_sz[0] == 0) ? top_card : -1;

    if (obs.reshuffle_count >= 1) {
        uint8_t need[3] = {
            obs.known_tools_in_deck[0],
            obs.known_tools_in_deck[1],
            obs.known_tools_in_deck[2],
        };
        for (uint8_t tid = 0; tid < 10; ++tid) {
            if (layer_tools_union & (1u << tid)) {
                uint8_t tk = TOOL_KIND_BY_IDX[tid];
                if (need[tk] > 0) --need[tk];
            }
        }
        if (pinned_top >= 0 && pinned_top < 10) {
            uint8_t tk = TOOL_KIND_BY_IDX[pinned_top];
            if (need[tk] > 0) --need[tk];
        }
        uint8_t avail[3][4];
        uint8_t navail[3] = {0, 0, 0};
        for (uint8_t tid = 0; tid < 10; ++tid) {
            if (((used_tools & (1u << tid)) == 0) &&
                ((obs.ever_revealed_tool_mask & (1u << tid)) != 0)) {
                uint8_t tk = TOOL_KIND_BY_IDX[tid];
                avail[tk][navail[tk]++] = tid;
            }
        }
        for (int k = 0; k < 3; ++k) {
            rng.shuffle(avail[k], navail[k]);
            for (uint8_t i = 0; i < need[k] && i < navail[k]; ++i) {
                uint8_t tid = avail[k][i];
                deck_tools[n_deck_tools++] = tid;
                used_tools |= static_cast<uint16_t>(1u << tid);
            }
        }
    } else {
        uint8_t unrev[10];
        uint8_t n_unrev = 0;
        for (uint8_t tid = 0; tid < 10; ++tid) {
            if (((used_tools & (1u << tid)) == 0) &&
                ((obs.ever_revealed_tool_mask & (1u << tid)) == 0)) {
                unrev[n_unrev++] = tid;
            }
        }
        uint8_t n_unk = obs.unknown_tool_count_in_deck;

        if (obs.surge_layer_sz[0] == 0 && pinned_top < 0 && forced_top_type >= 0 && forced_top_type < 3 && n_unk > 0) {
            uint8_t matching[4];
            uint8_t n_match = 0;
            for (uint8_t i = 0; i < n_unrev; ++i) {
                if (TOOL_KIND_BY_IDX[unrev[i]] == static_cast<uint8_t>(forced_top_type)) {
                    matching[n_match++] = unrev[i];
                }
            }
            if (n_match > 0) {
                uint8_t chosen = matching[rng.next_below(n_match)];
                pinned_top = static_cast<int8_t>(chosen);
                used_tools |= static_cast<uint16_t>(1u << chosen);
                for (uint8_t i = 0; i < n_unrev; ++i) {
                    if (unrev[i] == chosen) {
                        unrev[i] = unrev[--n_unrev];
                        break;
                    }
                }
                --n_unk;
            }
        }

        rng.shuffle(unrev, n_unrev);
        for (uint8_t i = 0; i < n_unk && i < n_unrev; ++i) {
            uint8_t tid = unrev[i];
            deck_tools[n_deck_tools++] = tid;
            used_tools |= static_cast<uint16_t>(1u << tid);
        }
    }

    // Boxed tools = pre-boxed Aviels + all remaining unused tools
    for (uint8_t tid = 0; tid < 10; ++tid) {
        if ((pre_boxed_mask & (1u << tid)) != 0) s.boxed_tools.push_back(tid);
    }
    for (uint8_t tid = 0; tid < 10; ++tid) {
        if ((used_tools & (1u << tid)) == 0) s.boxed_tools.push_back(tid);
    }

    // Assemble event_deck
    uint8_t rest[28];
    uint8_t n_rest = 0;
    for (uint8_t i = 0; i < n_deck_slows; ++i) {
        if (slow_assigned[deck_slows[i] - 10]) continue;
        if (pinned_top >= 0 && deck_slows[i] == static_cast<uint8_t>(pinned_top)) continue;
        rest[n_rest++] = deck_slows[i];
    }
    for (uint8_t i = 0; i < n_deck_tools; ++i) {
        if (pinned_top >= 0 && deck_tools[i] == static_cast<uint8_t>(pinned_top)) continue;
        rest[n_rest++] = deck_tools[i];
    }

    if (obs.surge_layer_sz[0] > 0) {
        // Respect forced_top_type within Layer 0!
        if (forced_top_type >= 0 && layer_len[0] > 0) {
            uint8_t match_idx[28];
            uint8_t nm = 0;
            for (uint8_t i = 0; i < layer_len[0]; ++i) {
                if (event_card_type(layer_buf[0][i]) == static_cast<uint8_t>(forced_top_type)) {
                    match_idx[nm++] = i;
                }
            }
            if (nm > 0) {
                uint8_t pick = match_idx[rng.next_below(nm)];
                std::swap(layer_buf[0][0], layer_buf[0][pick]);
            }
        }
        rng.shuffle(rest, n_rest);
        for (uint8_t i = 0; i < layer_len[0]; ++i) s.event_deck.push_back(layer_buf[0][i]);
        for (uint8_t i = 0; i < layer_len[1]; ++i) s.event_deck.push_back(layer_buf[1][i]);
        for (uint8_t i = 0; i < n_rest; ++i) s.event_deck.push_back(rest[i]);
    } else if (pinned_top >= 0) {
        rng.shuffle(rest, n_rest);
        s.event_deck.push_back(static_cast<uint8_t>(pinned_top));
        for (uint8_t i = 0; i < n_rest; ++i) s.event_deck.push_back(rest[i]);
    } else {
        rng.shuffle(rest, n_rest);
        if (forced_top_type >= 0 && n_rest > 0) {
            uint8_t match_idx[28];
            uint8_t nm = 0;
            for (uint8_t i = 0; i < n_rest; ++i) {
                if (event_card_type(rest[i]) == static_cast<uint8_t>(forced_top_type)) {
                    match_idx[nm++] = i;
                }
            }
            if (nm > 0) {
                uint8_t pick = match_idx[rng.next_below(nm)];
                std::swap(rest[0], rest[pick]);
            }
        }
        for (uint8_t i = 0; i < n_rest; ++i) s.event_deck.push_back(rest[i]);
    }

    return s;
}

}  // namespace

GameState sample_determinization(const ObservableState& obs, FastRng& rng) noexcept {
    return sample_determinization_impl(obs, -1, rng);
}

GameState sample_determinization_given_top_event(
    const ObservableState& obs,
    uint8_t forced_event_type,
    FastRng& rng) noexcept {
    return sample_determinization_impl(obs, static_cast<int8_t>(forced_event_type), rng);
}

}  // namespace shabbat
