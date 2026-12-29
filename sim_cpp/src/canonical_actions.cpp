#include "canonical_actions.hpp"

#include <string>

namespace shabbat {

namespace {

// Fast 128-bit SplitMix/WyHash-style mixing over byte buffer
inline BeliefKey hash_bytes_128(const uint8_t* data, size_t len) noexcept {
    uint64_t h1 = 0x243F6A8885A308D3ULL ^ (len * 0x9E3779B97F4A7C15ULL);
    uint64_t h2 = 0x13198A2E03707344ULL ^ (len * 0xBF58476D1CE4E5B9ULL);
    size_t i = 0;
    while (i + 8 <= len) {
        uint64_t w;
        std::memcpy(&w, data + i, 8);
        h1 ^= w;
        h1 *= 0xBF58476D1CE4E5B9ULL;
        h1 ^= h1 >> 31;
        h2 ^= (w * 0x94D049BB133111EBULL);
        h2 = (h2 << 27) | (h2 >> 37);
        h2 += h1;
        i += 8;
    }
    if (i < len) {
        uint64_t tail = 0;
        std::memcpy(&tail, data + i, len - i);
        h1 ^= tail;
        h1 *= 0xBF58476D1CE4E5B9ULL;
        h1 ^= h1 >> 31;
        h2 ^= tail * 0x94D049BB133111EBULL;
        h2 ^= h2 >> 29;
    }
    // Final avalanche
    h1 ^= h2 >> 33;
    h1 *= 0xFF51AFD7ED558CCDULL;
    h1 ^= h1 >> 33;
    h2 ^= h1 >> 33;
    h2 *= 0xC4CEB9FE1A85EC53ULL;
    h2 ^= h2 >> 33;
    return {h1, h2};
}

template <typename StateLike>
uint8_t gen_canonical_impl(
    const BoardContext& ctx,
    const StateLike& s,
    uint8_t clock_rem,
    uint8_t shields_cnt,
    const TurnCanonState& canon,
    SmallVec<uint8_t, 32>& out,
    uint64_t* mask_out) noexcept {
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
            for (uint8_t s2 = static_cast<uint8_t>(s1 + 1); s2 < 9; ++s2) {
                if (get_room_state(s.rooms_mask, s2) == ROOM_CLUTTERED) {
                    push(static_cast<uint8_t>(ACT_IC_PICK_BASE + s2));
                }
            }
        } else if (s.substep_kind == SubstepKind::OVERTIME_DECISION) {
            push(ACT_IC_CONFIRM);  // Take +1 overtime Action (flip 2 Events)
            push(ACT_END_TURN);    // Stop normally (flip 1 Event)
        } else if (s.substep_kind == SubstepKind::BATON_PICK) {
            for (uint8_t h = 0; h < 4; ++h) {
                if ((s.acted_helpers_mask & (1u << h)) == 0) {
                    push(static_cast<uint8_t>(ACT_SNACK_BASE + h));
                }
            }
        } else if (s.substep_kind == SubstepKind::RUSH_DECISION) {
            if (s.rush_pushes < 8) push(ACT_IC_CONFIRM);  // PUSH Rush
            push(ACT_END_TURN);                           // STOP Rush
        }
        if (mask_out) *mask_out = mask;
        return out.sz;
    }

    if (s.phase != Phase::TURN) {
        if (mask_out) *mask_out = 0;
        return 0;
    }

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

    // Non-Aviel room-staying actions blocked if aviel_locked OR (unlimited_carry && did_handoff_here)
    bool room_stay_allowed = !canon.aviel_locked && !(unlimited_carry && canon.did_handoff_here);

    // 1. Moves (allowed unless aviel_locked; forbid immediate empty backtrack A->B->A)
    if (has_ap && !canon.aviel_locked && !(rs.blocked_stops_movement && rst == ROOM_BLOCKED)) {
        if (active == HELPER_MEKIMI) {
            for (uint8_t dst = 0; dst < 9; ++dst) {
                if (dst == slot || static_cast<int8_t>(dst) == canon.prev_pure_move_slot) continue;
                push(static_cast<uint8_t>(ACT_MOVE_BASE + dst));
            }
        } else {
            const auto& nbrs = ORTHO_NEIGHBORS[slot];
            for (uint8_t i = 0; i < nbrs.count; ++i) {
                uint8_t dst = nbrs.slots[i];
                if (static_cast<int8_t>(dst) == canon.prev_pure_move_slot) continue;
                push(static_cast<uint8_t>(ACT_MOVE_BASE + dst));
            }
        }
    }

    // 2. Tidy Room
    bool tidy_free = rs.buddy_tidy_free && has_mate;
    if ((has_ap || tidy_free) && room_stay_allowed) {
        if (rst == ROOM_CLUTTERED || (rst == ROOM_BLOCKED && (has_mate || active == HELPER_ABBA))) {
            push(ACT_TIDY);
        }
    }

    // 3. Team Chore (1 canonical action for current zone)
    if (has_ap && room_stay_allowed && has_mate && can_team && !z_locked) {
        for (uint8_t cid : s.chore_row) {
            if (!CHORE_IS_ERRAND[cid] && CHORE_START_ZONE[cid] == rz) {
                push(ACT_TEAM_CHORE);
                break;
            }
        }
    }

    // 4. Pick Up Errand (grouped by end_zone 0..3; under carry_limit, allowed after GIVE!)
    const auto& ac = s.carried_errands[active];
    bool pickup_allowed = !canon.aviel_locked && (!unlimited_carry || !canon.did_handoff_here);
    if ((has_ap || mommy_free) && pickup_allowed && can_errand && !z_locked) {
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

    // 5. Deliver Errand (1 canonical action for current zone; under aviel_locked ONLY if FREE!)
    bool deliver_allowed = (!canon.aviel_locked) ? (has_ap || mommy_free) : mommy_free;
    if (deliver_allowed && can_errand && !z_locked) {
        for (uint8_t cid : ac) {
            if (CHORE_END_ZONE[cid] == static_cast<int8_t>(rz)) {
                push(ACT_DELIVER);
                break;
            }
        }
    }

    // 6. Tools: Ice Coffee, Snack Summons, Cousin Aviel
    if (has_ap) {
        if (room_stay_allowed && s.ready_tool_counts[TOOL_ICE_COFFEE] > 0 && has_any_cluttered(s.rooms_mask)) {
            for (uint8_t sl = 0; sl < 9; ++sl) {
                if (get_room_state(s.rooms_mask, sl) == ROOM_CLUTTERED) {
                    push(static_cast<uint8_t>(ACT_IC_PICK_BASE + sl));
                }
            }
        }
        if (room_stay_allowed && s.ready_tool_counts[TOOL_SNACK_SUMMONS] > 0) {
            for (uint8_t h = 0; h < 4; ++h) {
                if (h != active && s.helper_pos[h] != slot) {
                    push(static_cast<uint8_t>(ACT_SNACK_BASE + h));
                }
            }
        }
        // Cousin Aviel: allowed even under aviel_locked (for double Aviel), forbidden after handoffs
        if (!canon.did_handoff_here && s.ready_tool_counts[TOOL_EARLY_PREP] > 0 && shields_cnt < clock_rem) {
            push(ACT_AVIEL);
        }
    }

    // 7. Free Handoffs (0 AP, always allowed including under aviel_locked!)
    if (has_mate) {
        if (unlimited_carry) {
            // Canonical monotonic ordering: TAKE (codes 0..15) before GIVE (codes 16..31)
            for (uint8_t mate = 0; mate < 4; ++mate) {
                if (mate == active || s.helper_pos[mate] != slot) continue;
                uint8_t ez_mask = 0;
                for (uint8_t cid : s.carried_errands[mate]) {
                    ez_mask |= static_cast<uint8_t>(1u << CHORE_END_ZONE[cid]);
                }
                for (uint8_t ez = 0; ez < 4; ++ez) {
                    if (ez_mask & (1u << ez)) {
                        int8_t code = static_cast<int8_t>((mate << 2) | ez);
                        if (code >= canon.last_handoff_code) {
                            push(make_take_action(mate, ez));
                        }
                    }
                }
            }
            uint8_t ac_ez_mask = 0;
            for (uint8_t cid : ac) ac_ez_mask |= static_cast<uint8_t>(1u << CHORE_END_ZONE[cid]);
            if (ac_ez_mask != 0) {
                for (uint8_t mate = 0; mate < 4; ++mate) {
                    if (mate == active || s.helper_pos[mate] != slot) continue;
                    for (uint8_t ez = 0; ez < 4; ++ez) {
                        if (ac_ez_mask & (1u << ez)) {
                            int8_t code = static_cast<int8_t>(16 | (mate << 2) | ez);
                            if (code >= canon.last_handoff_code) {
                                push(make_give_action(mate, ez));
                            }
                        }
                    }
                }
            }
        } else if (canon.limited_handoffs_here < 4) {
            // Limited carry_limit: allow BOTH GIVE and TAKE in any order (supports 3-way swaps!),
            // only blocking immediate give<->take reversal of the same (mate, end_z).
            uint8_t ac_ez_mask = 0;
            for (uint8_t cid : ac) ac_ez_mask |= static_cast<uint8_t>(1u << CHORE_END_ZONE[cid]);
            for (uint8_t mate = 0; mate < 4; ++mate) {
                if (mate == active || s.helper_pos[mate] != slot) continue;
                const auto& mc = s.carried_errands[mate];
                if (ac_ez_mask != 0 && mc.sz < static_cast<uint8_t>(clim)) {
                    for (uint8_t ez = 0; ez < 4; ++ez) {
                        uint16_t bit = static_cast<uint16_t>(1u << ((mate << 2) | ez));
                        if ((ac_ez_mask & (1u << ez)) && ((canon.taken_from_mate_mask & bit) == 0)) {
                            push(make_give_action(mate, ez));
                        }
                    }
                }
                if (ac.sz < static_cast<uint8_t>(clim) && !mc.empty()) {
                    uint8_t mc_ez = 0;
                    for (uint8_t cid : mc) mc_ez |= static_cast<uint8_t>(1u << CHORE_END_ZONE[cid]);
                    for (uint8_t ez = 0; ez < 4; ++ez) {
                        uint16_t bit = static_cast<uint16_t>(1u << ((mate << 2) | ez));
                        if ((mc_ez & (1u << ez)) && ((canon.given_to_mate_mask & bit) == 0)) {
                            push(make_take_action(mate, ez));
                        }
                    }
                }
            }
        }
    }

    // 8. End Turn Actions (always legal in Phase::TURN)
    push(ACT_END_TURN);

    if (mask_out) *mask_out = mask;
    return out.sz;
}

struct PackedBelief {
    uint32_t rooms_mask;
    uint8_t helper_pos[4];
    uint8_t carried_ez[4][4];
    uint8_t chore_row_func[NUM_FUNC_MISSION_TYPES];
    uint8_t unseen_mission_func[NUM_FUNC_MISSION_TYPES];
    uint8_t chore_deck_count;
    uint8_t done_count;
    uint8_t clock_remaining;
    uint8_t clock_shields_count;
    uint8_t ready_tool_counts[3];
    uint8_t discarded_tool_counts[3];
    uint8_t event_deck_count;
    uint8_t remaining_slowdown_counts[7];
    uint8_t known_tools_in_deck[3];
    uint8_t unknown_tool_count_in_deck;
    uint8_t unseen_tool_pool[3];
    uint8_t reshuffle_count;
    int8_t top_event_type;
    int8_t priority_chore_func;
    uint8_t active_helper;
    uint8_t actions_remaining;
    uint8_t mommy_free_errand_used;
    uint8_t phase;
    uint8_t substep_kind;
    int8_t ic_first_slot;
    int8_t prev_pure_move_slot;
    uint8_t did_handoff_here;
    int8_t last_handoff_code;
    uint16_t given_to_mate_mask;
    uint16_t taken_from_mate_mask;
    uint8_t limited_handoffs_here;
    uint8_t aviel_locked;
    // Wave 5 Track A fields
    uint8_t overtime_used;
    uint8_t acted_helpers_mask;
    uint8_t in_rush;
    uint8_t rush_zone_mask;
    uint8_t surge_layer_sz[2];
    uint8_t surge_layer_type_counts[2][NUM_EVENT_TYPES];
};

inline void fill_common_belief(
    PackedBelief& pb,
    uint32_t rooms_mask,
    const uint8_t helper_pos[4],
    const SmallVec<uint8_t, 8> carried[4],
    const SmallVec<uint8_t, 18>& chore_row,
    uint32_t seen_mission_mask,
    uint8_t chore_deck_count,
    uint8_t done_count,
    uint8_t clock_remaining,
    uint8_t clock_shields_count,
    const uint8_t ready_tool_counts[3],
    const uint8_t discarded_tool_counts[3],
    uint8_t event_deck_count,
    const uint8_t rem_sd[7],
    const uint8_t known_tools[3],
    uint8_t unk_tools,
    const std::array<uint8_t, 3>& unseen_tools,
    uint8_t reshuffle_count,
    int8_t top_event_type,
    int8_t priority_chore_id,
    uint8_t active_helper,
    uint8_t actions_remaining,
    bool mommy_free_errand_used,
    Phase phase,
    SubstepKind substep_kind,
    const SmallVec<uint8_t, 2>& substep_slots,
    bool overtime_used,
    uint8_t acted_helpers_mask,
    bool in_rush,
    uint8_t rush_zone_mask,
    const uint8_t surge_sz[2],
    const uint8_t surge_tc[2][NUM_EVENT_TYPES],
    const TurnCanonState& canon) noexcept {
    std::memset(&pb, 0, sizeof(pb));
    pb.rooms_mask = rooms_mask;
    for (int h = 0; h < 4; ++h) {
        pb.helper_pos[h] = helper_pos[h];
        for (uint8_t cid : carried[h]) {
            ++pb.carried_ez[h][CHORE_END_ZONE[cid]];
        }
    }
    for (uint8_t cid : chore_row) {
        ++pb.chore_row_func[CHORE_FUNC_TYPE[cid]];
    }
    for (uint8_t cid = 0; cid < 18; ++cid) {
        if ((seen_mission_mask & (1u << cid)) == 0) {
            ++pb.unseen_mission_func[CHORE_FUNC_TYPE[cid]];
        }
    }
    pb.chore_deck_count = chore_deck_count;
    pb.done_count = done_count;
    pb.clock_remaining = clock_remaining;
    pb.clock_shields_count = clock_shields_count;
    for (int k = 0; k < 3; ++k) {
        pb.ready_tool_counts[k] = ready_tool_counts[k];
        pb.discarded_tool_counts[k] = discarded_tool_counts[k];
        pb.known_tools_in_deck[k] = known_tools[k];
        pb.unseen_tool_pool[k] = unseen_tools[k];
    }
    pb.event_deck_count = event_deck_count;
    for (int i = 0; i < 7; ++i) pb.remaining_slowdown_counts[i] = rem_sd[i];
    pb.unknown_tool_count_in_deck = unk_tools;
    pb.reshuffle_count = reshuffle_count;
    pb.top_event_type = top_event_type;
    pb.priority_chore_func = (priority_chore_id >= 0 && chore_row.contains(static_cast<uint8_t>(priority_chore_id)))
        ? static_cast<int8_t>(CHORE_FUNC_TYPE[priority_chore_id])
        : -1;
    pb.active_helper = active_helper;
    pb.actions_remaining = actions_remaining;
    pb.mommy_free_errand_used = mommy_free_errand_used ? 1 : 0;
    pb.phase = static_cast<uint8_t>(phase);
    pb.substep_kind = static_cast<uint8_t>(substep_kind);
    pb.ic_first_slot = (substep_kind == SubstepKind::ICE_COFFEE_PICK && substep_slots.sz > 0)
        ? static_cast<int8_t>(substep_slots[0])
        : -1;
    pb.prev_pure_move_slot = canon.prev_pure_move_slot;
    pb.did_handoff_here = canon.did_handoff_here ? 1 : 0;
    pb.last_handoff_code = canon.last_handoff_code;
    pb.given_to_mate_mask = canon.given_to_mate_mask;
    pb.taken_from_mate_mask = canon.taken_from_mate_mask;
    pb.limited_handoffs_here = canon.limited_handoffs_here;
    pb.aviel_locked = canon.aviel_locked ? 1 : 0;
    pb.overtime_used = overtime_used ? 1 : 0;
    pb.acted_helpers_mask = acted_helpers_mask;
    pb.in_rush = in_rush ? 1 : 0;
    pb.rush_zone_mask = rush_zone_mask;
    pb.surge_layer_sz[0] = surge_sz[0];
    pb.surge_layer_sz[1] = surge_sz[1];
    std::memcpy(pb.surge_layer_type_counts, surge_tc, sizeof(pb.surge_layer_type_counts));
}

}  // namespace

uint8_t get_canonical_actions(
    const ObservableState& obs,
    const TurnCanonState& canon,
    SmallVec<uint8_t, 32>& out,
    uint64_t* mask_out) noexcept {
    return gen_canonical_impl(*obs.ctx, obs, obs.clock_remaining, obs.clock_shields_count, canon, out, mask_out);
}

uint8_t get_canonical_actions_from_state(
    const BoardContext& ctx,
    const GameState& state,
    const TurnCanonState& canon,
    SmallVec<uint8_t, 32>& out,
    uint64_t* mask_out) noexcept {
    return gen_canonical_impl(ctx, state, state.clock_remaining(), state.clock_shields.sz, canon, out, mask_out);
}

bool apply_canonical_action(
    const BoardContext& ctx,
    GameState& s,
    TurnCanonState& canon,
    uint8_t act) noexcept {
    if (act < 9) {
        // ACT_MOVE(slot)
        uint8_t old_slot = s.helper_pos[s.active_helper];
        if (!apply_move(ctx, s, act)) return false;
        canon.prev_pure_move_slot = static_cast<int8_t>(old_slot);
        canon.reset_room_handoffs();
        return true;
    }

    if (act >= ACT_IC_PICK_BASE && act < ACT_IC_PICK_BASE + 9) {
        uint8_t sl = static_cast<uint8_t>(act - ACT_IC_PICK_BASE);
        if (s.phase == Phase::SUBSTEP && s.substep_kind == SubstepKind::ICE_COFFEE_PICK) {
            if (!toggle_ice_coffee_slot(ctx, s, sl)) return false;
            if (!confirm_ice_coffee(ctx, s)) return false;
            canon.prev_pure_move_slot = -1;
            return true;
        }
        // Check if any eligible IC target slot > sl exists; if not, execute 1-room IC immediately!
        bool has_higher = false;
        for (uint8_t s2 = static_cast<uint8_t>(sl + 1); s2 < 9; ++s2) {
            if (get_room_state(s.rooms_mask, s2) == ROOM_CLUTTERED) { has_higher = true; break; }
        }
        if (!has_higher) {
            if (!apply_ice_coffee(ctx, s, &sl, 1)) return false;
            canon.prev_pure_move_slot = -1;
            return true;
        }
        if (!begin_ice_coffee(ctx, s)) return false;
        if (!toggle_ice_coffee_slot(ctx, s, sl)) return false;
        return true;
    }

    if (act == ACT_IC_CONFIRM) {
        if (s.phase == Phase::SUBSTEP && s.substep_kind == SubstepKind::OVERTIME_DECISION) {
            if (!apply_overtime_choice(ctx, s, true)) return false;
            canon.prev_pure_move_slot = -1;
            canon.reset_room_handoffs();
            return true;
        }
        if (s.phase == Phase::SUBSTEP && s.substep_kind == SubstepKind::RUSH_DECISION) {
            if (!apply_rush_choice(ctx, s, true, nullptr)) return false;
            canon.reset_for_new_turn();
            return true;
        }
        if (!confirm_ice_coffee(ctx, s)) return false;
        canon.prev_pure_move_slot = -1;
        return true;
    }

    if (act == ACT_TIDY) {
        if (!apply_tidy(ctx, s)) return false;
        canon.prev_pure_move_slot = -1;
        return true;
    }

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
        if (chosen < 0) return false;
        if (!apply_team_chore(ctx, s, static_cast<uint8_t>(chosen))) return false;
        canon.prev_pure_move_slot = -1;
        return true;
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
        if (chosen < 0) return false;
        if (!apply_pickup_errand(ctx, s, static_cast<uint8_t>(chosen))) return false;
        canon.prev_pure_move_slot = -1;
        if (ctx.ruleset.errand_carry_limit >= 0) canon.reset_room_handoffs();
        return true;
    }

    if (act == ACT_DELIVER) {
        uint8_t rz = ctx.room_zones[s.helper_pos[s.active_helper]];
        int8_t chosen = -1;
        for (uint8_t cid : s.carried_errands[s.active_helper]) {
            if (CHORE_END_ZONE[cid] == static_cast<int8_t>(rz)) {
                chosen = static_cast<int8_t>(cid);
                break;
            }
        }
        if (chosen < 0) return false;
        if (!apply_deliver_errand(ctx, s, static_cast<uint8_t>(chosen))) return false;
        canon.prev_pure_move_slot = -1;
        if (ctx.ruleset.errand_carry_limit >= 0) canon.reset_room_handoffs();
        return true;
    }

    if (act >= ACT_SNACK_BASE && act < ACT_SNACK_BASE + 4) {
        uint8_t mate = static_cast<uint8_t>(act - ACT_SNACK_BASE);
        if (s.phase == Phase::SUBSTEP && s.substep_kind == SubstepKind::BATON_PICK) {
            if (!apply_baton_pick(ctx, s, mate)) return false;
            canon.reset_for_new_turn();
            return true;
        }
        if (!apply_snack_summons(ctx, s, mate)) return false;
        canon.prev_pure_move_slot = -1;
        canon.reset_room_handoffs();
        return true;
    }

    if (act == ACT_AVIEL) {
        if (!apply_early_prep(ctx, s)) return false;
        canon.prev_pure_move_slot = -1;
        canon.aviel_locked = true;
        return true;
    }

    if (act == ACT_END_TURN) {
        if (s.phase == Phase::SUBSTEP && s.substep_kind == SubstepKind::OVERTIME_DECISION) {
            return apply_overtime_choice(ctx, s, false);
        }
        if (s.phase == Phase::SUBSTEP && s.substep_kind == SubstepKind::RUSH_DECISION) {
            if (!apply_rush_choice(ctx, s, false, nullptr)) return false;
            canon.reset_for_new_turn();
            return true;
        }
        return apply_end_turn_actions(ctx, s);
    }

    if (act >= ACT_GIVE_BASE && act < ACT_GIVE_BASE + 16) {
        uint8_t code16 = static_cast<uint8_t>(act - ACT_GIVE_BASE);
        uint8_t mate = static_cast<uint8_t>(code16 >> 2);
        uint8_t ez = static_cast<uint8_t>(code16 & 3);
        int8_t chosen = -1;
        for (uint8_t cid : s.carried_errands[s.active_helper]) {
            if (CHORE_END_ZONE[cid] == static_cast<int8_t>(ez)) {
                chosen = static_cast<int8_t>(cid);
                break;
            }
        }
        if (chosen < 0) return false;
        if (!apply_give_errand(ctx, s, static_cast<uint8_t>(chosen), mate)) return false;
        canon.prev_pure_move_slot = -1;
        canon.did_handoff_here = true;
        if (ctx.ruleset.errand_carry_limit < 0) {
            canon.last_handoff_code = static_cast<int8_t>(16 | code16);
        } else {
            canon.given_to_mate_mask |= static_cast<uint16_t>(1u << code16);
            ++canon.limited_handoffs_here;
        }
        return true;
    }

    if (act >= ACT_TAKE_BASE && act < ACT_TAKE_BASE + 16) {
        uint8_t code16 = static_cast<uint8_t>(act - ACT_TAKE_BASE);
        uint8_t mate = static_cast<uint8_t>(code16 >> 2);
        uint8_t ez = static_cast<uint8_t>(code16 & 3);
        int8_t chosen = -1;
        for (uint8_t cid : s.carried_errands[mate]) {
            if (CHORE_END_ZONE[cid] == static_cast<int8_t>(ez)) {
                chosen = static_cast<int8_t>(cid);
                break;
            }
        }
        if (chosen < 0) return false;
        if (!apply_take_errand(ctx, s, static_cast<uint8_t>(chosen), mate)) return false;
        canon.prev_pure_move_slot = -1;
        canon.did_handoff_here = true;
        if (ctx.ruleset.errand_carry_limit < 0) {
            canon.last_handoff_code = static_cast<int8_t>(code16);
        } else {
            canon.taken_from_mate_mask |= static_cast<uint16_t>(1u << code16);
            ++canon.limited_handoffs_here;
        }
        return true;
    }

    return false;
}

BeliefKey compute_belief_key(const ObservableState& obs, const TurnCanonState& canon) noexcept {
    PackedBelief pb;
    auto unseen_t = obs.unseen_tool_pool_counts();
    fill_common_belief(
        pb,
        obs.rooms_mask,
        obs.helper_pos,
        obs.carried_errands,
        obs.chore_row,
        obs.seen_mission_mask,
        obs.chore_deck_count,
        obs.done_chores.sz,
        obs.clock_remaining,
        obs.clock_shields_count,
        obs.ready_tool_counts,
        obs.discarded_tool_counts,
        obs.event_deck_count,
        obs.remaining_slowdown_counts,
        obs.known_tools_in_deck,
        obs.unknown_tool_count_in_deck,
        unseen_t,
        obs.reshuffle_count,
        obs.top_event_type,
        obs.priority_chore_id,
        obs.active_helper,
        obs.actions_remaining,
        obs.mommy_free_errand_used,
        obs.phase,
        obs.substep_kind,
        obs.substep_selected_slots,
        obs.overtime_used,
        obs.acted_helpers_mask,
        obs.in_rush,
        obs.rush_zone_mask,
        obs.surge_layer_sz,
        obs.surge_layer_type_counts,
        canon);
    return hash_bytes_128(reinterpret_cast<const uint8_t*>(&pb), sizeof(pb));
}

BeliefKey compute_belief_key_from_state(const BoardContext& ctx, const GameState& s, const TurnCanonState& canon) noexcept {
    uint32_t seen_mask = s.done_mask;
    for (uint8_t c : s.chore_row) seen_mask |= 1u << c;
    for (int h = 0; h < 4; ++h) {
        for (uint8_t c : s.carried_errands[h]) seen_mask |= 1u << c;
    }

    uint8_t disc_t[3] = {0, 0, 0};
    for (uint8_t ec : s.event_discard) {
        if (ec < 10) ++disc_t[TOOL_KIND_BY_IDX[ec]];
    }

    int8_t top_card = (ctx.ruleset.telegraphed_next_event && s.event_deck.sz > 0)
        ? static_cast<int8_t>(s.event_deck[0])
        : -1;
    int8_t top_type = (top_card >= 0) ? static_cast<int8_t>(event_card_type(static_cast<uint8_t>(top_card))) : -1;

    uint8_t sl_sz[2] = {
        s.surge_layer_sz[0] < s.event_deck.sz ? s.surge_layer_sz[0] : s.event_deck.sz,
        0,
    };
    uint8_t rem_after_0 = static_cast<uint8_t>(s.event_deck.sz - sl_sz[0]);
    sl_sz[1] = s.surge_layer_sz[1] < rem_after_0 ? s.surge_layer_sz[1] : rem_after_0;
    uint8_t sl_tc[2][NUM_EVENT_TYPES]{};
    uint8_t layer_tools_cnt = 0;

    uint8_t rem_sd[7] = {0, 0, 0, 0, 0, 0, 0};
    uint8_t known_t[3] = {0, 0, 0};
    uint8_t tools_in_deck = 0;
    for (uint8_t idx = 0; idx < s.event_deck.sz; ++idx) {
        uint8_t c = s.event_deck[idx];
        uint8_t et = event_card_type(c);
        int li = (idx < sl_sz[0]) ? 0 : ((idx < static_cast<uint8_t>(sl_sz[0] + sl_sz[1])) ? 1 : -1);
        if (li >= 0) {
            ++sl_tc[li][et];
            if (c < 10) ++layer_tools_cnt;
        }
        if (c >= 10) {
            ++rem_sd[et - 3];
        } else {
            ++tools_in_deck;
            if (s.reshuffle_count >= 1 || li >= 0) ++known_t[TOOL_KIND_BY_IDX[c]];
        }
    }
    uint8_t unk_t = 0;
    if (s.reshuffle_count == 0) {
        uint8_t extra_top = 0;
        if (top_card >= 0 && top_card < 10 && sl_sz[0] == 0) {
            ++known_t[TOOL_KIND_BY_IDX[top_card]];
            extra_top = 1;
        }
        uint8_t known_tot = static_cast<uint8_t>(layer_tools_cnt + extra_top);
        unk_t = (tools_in_deck > known_tot) ? static_cast<uint8_t>(tools_in_deck - known_tot) : 0;
    }

    uint16_t rev_mask = s.ever_revealed_tool_mask;
    if (top_card >= 0 && top_card < 10) rev_mask |= static_cast<uint16_t>(1u << top_card);
    int u0 = 4, u1 = 3, u2 = ctx.ruleset.max_aviel_in_play;
    for (uint8_t tid = 0; tid < 10; ++tid) {
        if (rev_mask & (1u << tid)) {
            uint8_t k = TOOL_KIND_BY_IDX[tid];
            if (k == 0) --u0;
            else if (k == 1) --u1;
            else --u2;
        }
    }
    std::array<uint8_t, 3> unseen_t = {
        static_cast<uint8_t>(u0 > 0 ? u0 : 0),
        static_cast<uint8_t>(u1 > 0 ? u1 : 0),
        static_cast<uint8_t>(u2 > 0 ? u2 : 0),
    };

    PackedBelief pb;
    fill_common_belief(
        pb,
        s.rooms_mask,
        s.helper_pos,
        s.carried_errands,
        s.chore_row,
        seen_mask,
        s.chore_deck.sz,
        s.done_chores.sz,
        s.clock_remaining(),
        s.clock_shields.sz,
        s.ready_tool_counts,
        disc_t,
        s.event_deck.sz,
        rem_sd,
        known_t,
        unk_t,
        unseen_t,
        s.reshuffle_count,
        top_type,
        s.priority_chore_id,
        s.active_helper,
        s.actions_remaining,
        s.mommy_free_errand_used,
        s.phase,
        s.substep_kind,
        s.substep_selected_slots,
        s.overtime_used,
        s.acted_helpers_mask,
        s.in_rush,
        s.rush_zone_mask,
        sl_sz,
        sl_tc,
        canon);
    return hash_bytes_128(reinterpret_cast<const uint8_t*>(&pb), sizeof(pb));
}

std::string canonical_action_name(uint8_t act) {
    if (act < 9) return "MOVE(" + std::to_string(act) + ")";
    if (act < 18) return "IC_PICK(" + std::to_string(act - 9) + ")";
    if (act == ACT_IC_CONFIRM) return "IC_CONFIRM";
    if (act == ACT_TIDY) return "TIDY";
    if (act == ACT_TEAM_CHORE) return "TEAM_CHORE";
    if (act >= ACT_PICKUP_BASE && act < ACT_PICKUP_BASE + 4) {
        return std::string("PICKUP(->") + ZONE_IDS[act - ACT_PICKUP_BASE] + ")";
    }
    if (act == ACT_DELIVER) return "DELIVER";
    if (act >= ACT_SNACK_BASE && act < ACT_SNACK_BASE + 4) {
        return std::string("SNACK(") + SEAT_ORDER[act - ACT_SNACK_BASE] + ")";
    }
    if (act == ACT_AVIEL) return "AVIEL";
    if (act == ACT_END_TURN) return "END_TURN";
    if (act >= ACT_GIVE_BASE && act < ACT_GIVE_BASE + 16) {
        uint8_t c = act - ACT_GIVE_BASE;
        return std::string("GIVE(") + SEAT_ORDER[c >> 2] + "," + ZONE_IDS[c & 3] + ")";
    }
    if (act >= ACT_TAKE_BASE && act < ACT_TAKE_BASE + 16) {
        uint8_t c = act - ACT_TAKE_BASE;
        return std::string("TAKE(") + SEAT_ORDER[c >> 2] + "," + ZONE_IDS[c & 3] + ")";
    }
    return "UNKNOWN";
}

}  // namespace shabbat
