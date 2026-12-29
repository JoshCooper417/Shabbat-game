#include "expectimax.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "engine.hpp"

namespace shabbat {

namespace {

// ---------------------------------------------------------------------------
// 1. Ultra-Fast Exact 1-Turn Forced-Win Detector (Observable-Only)
// ---------------------------------------------------------------------------
bool dfs_one_turn_win(
    const BoardContext& ctx,
    const GameState& s,
    const TurnCanonState& canon,
    int depth,
    uint8_t& out_first_action,
    bool is_root) noexcept {
    if (s.phase == Phase::WON) return true;
    if ((s.phase != Phase::TURN && s.phase != Phase::SUBSTEP) || depth > 10) return false;

    // Admissible remaining-this-turn action bound
    uint8_t tc = 0, unp_err = 0, car_err = 0;
    for (uint8_t cid : s.chore_row) {
        if (CHORE_IS_ERRAND[cid]) ++unp_err;
        else ++tc;
    }
    for (int h = 0; h < 4; ++h) car_err = static_cast<uint8_t>(car_err + s.carried_errands[h].sz);
    uint8_t clean_need = 0;
    if (ctx.ruleset.clean_house_to_win != CleanHouseWin::NONE) {
        uint8_t blk = count_blocked_rooms(s.rooms_mask);
        uint8_t lim = (ctx.ruleset.clean_house_to_win == CleanHouseWin::NO_BLOCKED) ? 0
                    : (ctx.ruleset.clean_house_to_win == CleanHouseWin::MAX_1_BLOCKED ? 1 : 2);
        if (blk > lim) clean_need = static_cast<uint8_t>(blk - lim);
    }
    uint8_t paid_ap = s.actions_remaining;
    uint8_t free_ap = (s.active_helper == HELPER_MOMMY && !s.mommy_free_errand_used) ? 1 : 0;
    if (tc + clean_need > paid_ap) return false;
    if (tc + 2 * unp_err + car_err + clean_need > paid_ap + free_ap) return false;

    SmallVec<uint8_t, 32> acts;
    get_canonical_actions_from_state(ctx, s, canon, acts);
    // Prefer an immediate 1-step walk-off win before recursing into longer sequences
    for (uint8_t act : acts) {
        if (act == ACT_END_TURN || act == ACT_AVIEL) continue;
        GameState ns = s;
        TurnCanonState nc = canon;
        if (apply_canonical_action(ctx, ns, nc, act) && ns.phase == Phase::WON) {
            if (is_root) out_first_action = act;
            return true;
        }
    }
    for (uint8_t act : acts) {
        if (act == ACT_END_TURN || act == ACT_AVIEL) continue;  // Cannot help win THIS turn!
        GameState ns = s;
        TurnCanonState nc = canon;
        if (!apply_canonical_action(ctx, ns, nc, act)) continue;
        if (dfs_one_turn_win(ctx, ns, nc, depth + 1, out_first_action, false)) {
            if (is_root) out_first_action = act;
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// 2. Exact Observable Belief State for Multi-Turn Endgame Expectimax
// ---------------------------------------------------------------------------
struct ExState {
    uint32_t rooms_mask = 0;
    uint8_t helper_pos[4]{};
    uint8_t carried_ez[4][4]{};      // [helper][end_zone]
    uint8_t row_tc[4]{};             // Team Chores in chore_row per zone
    uint8_t row_err[4][4]{};         // Errands in chore_row per (start_z, end_z)
    int8_t prio_kind = -1;           // -1=none, 0=TC(prio_z1), 1=ERR(prio_z1->prio_z2)
    uint8_t prio_z1 = 0;
    uint8_t prio_z2 = 0;

    uint8_t turn_in_round = 1;
    uint8_t active_helper = 0;
    uint8_t actions_remaining = 2;
    bool mommy_free_used = false;
    Phase phase = Phase::TURN;
    SubstepKind substep_kind = SubstepKind::NONE;
    int8_t ic_first_slot = -1;

    uint8_t clock_remaining = 1;
    uint8_t clock_shields = 0;
    uint8_t ready_tools[3]{};

    // Exact Bayesian Event Deck & Discard Belief
    uint8_t event_deck_count = 0;
    uint8_t rem_sd[7]{};             // Slow-Down counts in deck (EVT 3..9)
    uint8_t known_t[3]{};            // Known Tool counts in deck (0..2)
    uint8_t unk_t = 0;               // Unknown Tool count in deck (pre-reshuffle)
    uint8_t unseen_pool[3]{};        // Remaining unrevealed Tool pool (deck+box)
    uint8_t disc_sd[7]{};            // Slow-Down counts in event_discard (EVT 3..9)
    uint8_t disc_t[3]{};             // Tool counts in event_discard (0..2)
    uint8_t reshuffle_count = 0;
    int8_t top_event_type = -1;      // -1 or 0..9 when telegraphed_next_event

    TurnCanonState canon{};
};

inline BeliefKey hash_ex_state(const ExState& st) noexcept {
    const uint8_t* data = reinterpret_cast<const uint8_t*>(&st);
    size_t len = sizeof(ExState);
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
        h2 ^= tail * 0x94D049BB133111EBULL;
    }
    h1 ^= h2 >> 33;
    h1 *= 0xFF51AFD7ED558CCDULL;
    h1 ^= h1 >> 33;
    h2 ^= h1 >> 33;
    h2 *= 0xC4CEB9FE1A85EC53ULL;
    h2 ^= h2 >> 33;
    return {h1, h2};
}

ExState make_ex_state(const ObservableState& obs, const TurnCanonState& canon) noexcept {
    ExState st{};
    st.prio_kind = -1;
    st.ic_first_slot = -1;
    st.top_event_type = obs.top_event_type;
    st.canon = canon;

    st.rooms_mask = obs.rooms_mask;
    for (int h = 0; h < 4; ++h) {
        st.helper_pos[h] = obs.helper_pos[h];
        for (uint8_t cid : obs.carried_errands[h]) {
            ++st.carried_ez[h][CHORE_END_ZONE[cid]];
        }
    }
    for (uint8_t cid : obs.chore_row) {
        if (CHORE_IS_ERRAND[cid]) ++st.row_err[CHORE_START_ZONE[cid]][CHORE_END_ZONE[cid]];
        else ++st.row_tc[CHORE_START_ZONE[cid]];
    }
    if (obs.priority_chore_id >= 0 && obs.chore_row.contains(static_cast<uint8_t>(obs.priority_chore_id))) {
        uint8_t pc = static_cast<uint8_t>(obs.priority_chore_id);
        st.prio_kind = CHORE_IS_ERRAND[pc] ? 1 : 0;
        st.prio_z1 = CHORE_START_ZONE[pc];
        st.prio_z2 = CHORE_IS_ERRAND[pc] ? static_cast<uint8_t>(CHORE_END_ZONE[pc]) : 0;
    }

    st.turn_in_round = obs.turn_in_round;
    st.active_helper = obs.active_helper;
    st.actions_remaining = obs.actions_remaining;
    st.mommy_free_used = obs.mommy_free_errand_used;
    st.phase = obs.phase;
    st.substep_kind = obs.substep_kind;
    if (obs.phase == Phase::SUBSTEP && obs.substep_kind == SubstepKind::ICE_COFFEE_PICK &&
        obs.substep_selected_slots.sz > 0) {
        st.ic_first_slot = static_cast<int8_t>(obs.substep_selected_slots[0]);
    }
    st.clock_remaining = obs.clock_remaining;
    st.clock_shields = obs.clock_shields_count;
    for (int k = 0; k < 3; ++k) st.ready_tools[k] = obs.ready_tool_counts[k];

    st.event_deck_count = obs.event_deck_count;
    for (int i = 0; i < 7; ++i) st.rem_sd[i] = obs.remaining_slowdown_counts[i];
    for (int k = 0; k < 3; ++k) st.known_t[k] = obs.known_tools_in_deck[k];
    st.unk_t = obs.unknown_tool_count_in_deck;
    auto up = obs.unseen_tool_pool_counts();
    for (int k = 0; k < 3; ++k) st.unseen_pool[k] = up[k];
    for (uint8_t ec : obs.event_discard) {
        if (ec < 10) ++st.disc_t[TOOL_KIND_BY_IDX[ec]];
        else ++st.disc_sd[event_card_type(ec) - 3];
    }
    st.reshuffle_count = obs.reshuffle_count;
    return st;
}

inline uint8_t ex_total_carried_h(const ExState& st, uint8_t h) noexcept {
    return static_cast<uint8_t>(st.carried_ez[h][0] + st.carried_ez[h][1] + st.carried_ez[h][2] + st.carried_ez[h][3]);
}

inline bool ex_all_chores_done(const ExState& st) noexcept {
    for (int z = 0; z < 4; ++z) {
        if (st.row_tc[z] > 0) return false;
        for (int z2 = 0; z2 < 4; ++z2) {
            if (st.row_err[z][z2] > 0) return false;
            if (st.carried_ez[z][z2] > 0) return false;
        }
    }
    return true;
}

inline bool ex_is_won(const BoardContext& ctx, const ExState& st) noexcept {
    if (!ex_all_chores_done(st)) return false;
    if (ctx.ruleset.clean_house_to_win == CleanHouseWin::NONE) return true;
    uint8_t blk = count_blocked_rooms(st.rooms_mask);
    if (ctx.ruleset.clean_house_to_win == CleanHouseWin::NO_BLOCKED) return blk == 0;
    return (ctx.ruleset.clean_house_to_win == CleanHouseWin::MAX_1_BLOCKED) ? (blk <= 1) : (blk <= 2);
}

inline bool ex_has_free_action(const BoardContext& ctx, const ExState& st) noexcept {
    uint8_t active = st.active_helper;
    uint8_t slot = st.helper_pos[active];
    int8_t clim = ctx.ruleset.errand_carry_limit;
    uint8_t ac_cnt = ex_total_carried_h(st, active);

    for (uint8_t h = 0; h < 4; ++h) {
        if (h != active && st.helper_pos[h] == slot) {
            uint8_t mc_cnt = ex_total_carried_h(st, h);
            if (ac_cnt > 0 && (clim < 0 || mc_cnt < static_cast<uint8_t>(clim))) return true;
            if (mc_cnt > 0 && (clim < 0 || ac_cnt < static_cast<uint8_t>(clim))) return true;
        }
    }
    if (active == HELPER_MOMMY && !st.mommy_free_used) {
        if (get_room_state(st.rooms_mask, slot) != ROOM_BLOCKED) {
            uint8_t rz = ctx.room_zones[slot];
            bool z_locked = ctx.ruleset.zone_blocked_lockout && ((st.rooms_mask & ctx.zone_blocked_masks[rz]) != 0u);
            if (!z_locked) {
                if (clim < 0 || ac_cnt < static_cast<uint8_t>(clim)) {
                    for (int ez = 0; ez < 4; ++ez) if (st.row_err[rz][ez] > 0) return true;
                }
                if (st.carried_ez[active][rz] > 0) return true;
            }
        }
    }
    return false;
}

inline void ex_finalize_step(const BoardContext& ctx, ExState& st) noexcept {
    if (ex_is_won(ctx, st)) {
        st.phase = Phase::WON;
        st.substep_kind = SubstepKind::NONE;
        st.ic_first_slot = -1;
        return;
    }
    st.phase = Phase::TURN;
    st.substep_kind = SubstepKind::NONE;
    st.ic_first_slot = -1;
    if (st.actions_remaining > 0) return;
    if (ex_has_free_action(ctx, st)) return;
    st.phase = Phase::EVENT_READY;
}

// Enumerate exact same 64 Lossless Canonical Atomic actions on ExState
uint8_t ex_get_actions(const BoardContext& ctx, const ExState& st, SmallVec<uint8_t, 32>& out) noexcept {
    out.clear();
    uint64_t mask = 0;
    auto push = [&](uint8_t a) noexcept {
        uint64_t b = 1ULL << a;
        if ((mask & b) == 0) { mask |= b; out.push_back(a); }
    };

    if (st.phase == Phase::SUBSTEP) {
        if (st.substep_kind == SubstepKind::ICE_COFFEE_PICK && st.ic_first_slot >= 0) {
            push(ACT_IC_CONFIRM);
            for (uint8_t s2 = static_cast<uint8_t>(st.ic_first_slot + 1); s2 < 9; ++s2) {
                if (get_room_state(st.rooms_mask, s2) == ROOM_CLUTTERED) {
                    push(static_cast<uint8_t>(ACT_IC_PICK_BASE + s2));
                }
            }
        }
        return out.sz;
    }
    if (st.phase != Phase::TURN) return 0;

    const RuleSet& rs = ctx.ruleset;
    const TurnCanonState& canon = st.canon;
    uint8_t active = st.active_helper;
    uint8_t slot = st.helper_pos[active];
    uint8_t rst = get_room_state(st.rooms_mask, slot);
    uint8_t rz = ctx.room_zones[slot];
    bool has_ap = st.actions_remaining > 0;
    bool mommy_free = (active == HELPER_MOMMY && !st.mommy_free_used);
    int8_t clim = rs.errand_carry_limit;
    bool unlimited = (clim < 0);
    bool z_locked = rs.zone_blocked_lockout && ((st.rooms_mask & ctx.zone_blocked_masks[rz]) != 0u);
    bool has_mate = false;
    for (uint8_t h = 0; h < 4; ++h) if (h != active && st.helper_pos[h] == slot) { has_mate = true; break; }
    bool can_errand = (rst == ROOM_CLEAR) || (rst == ROOM_CLUTTERED && active == HELPER_MOMMY);
    bool can_team = (rst == ROOM_CLEAR) || has_nael_cluttered_boost(st.rooms_mask, st.helper_pos, slot);
    bool room_stay_ok = !canon.aviel_locked && !(unlimited && canon.did_handoff_here);

    // Prioritize winning/mission actions first for better Star1 cutoffs!
    // 1. Deliver
    bool deliver_ok = (!canon.aviel_locked) ? (has_ap || mommy_free) : mommy_free;
    if (deliver_ok && can_errand && !z_locked && st.carried_ez[active][rz] > 0) {
        push(ACT_DELIVER);
    }
    // 2. Team Chore
    if (has_ap && room_stay_ok && has_mate && can_team && !z_locked && st.row_tc[rz] > 0) {
        push(ACT_TEAM_CHORE);
    }
    // 3. Pick Up
    uint8_t ac_cnt = ex_total_carried_h(st, active);
    bool pickup_ok = !canon.aviel_locked && (!unlimited || !canon.did_handoff_here);
    if ((has_ap || mommy_free) && pickup_ok && can_errand && !z_locked && (unlimited || ac_cnt < static_cast<uint8_t>(clim))) {
        for (uint8_t ez = 0; ez < 4; ++ez) {
            if (st.row_err[rz][ez] > 0) push(static_cast<uint8_t>(ACT_PICKUP_BASE + ez));
        }
    }
    // 4. Tidy
    if (has_ap && room_stay_ok) {
        if (rst == ROOM_CLUTTERED || (rst == ROOM_BLOCKED && (has_mate || active == HELPER_ABBA))) {
            push(ACT_TIDY);
        }
    }
    // 5. Moves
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
    // 6. Tools
    if (has_ap) {
        if (room_stay_ok && st.ready_tools[TOOL_SNACK_SUMMONS] > 0) {
            for (uint8_t h = 0; h < 4; ++h) {
                if (h != active && st.helper_pos[h] != slot) push(static_cast<uint8_t>(ACT_SNACK_BASE + h));
            }
        }
        if (room_stay_ok && st.ready_tools[TOOL_ICE_COFFEE] > 0 && has_any_cluttered(st.rooms_mask)) {
            for (uint8_t sl = 0; sl < 9; ++sl) {
                if (get_room_state(st.rooms_mask, sl) == ROOM_CLUTTERED) push(static_cast<uint8_t>(ACT_IC_PICK_BASE + sl));
            }
        }
        if (!canon.did_handoff_here && st.ready_tools[TOOL_EARLY_PREP] > 0 && st.clock_shields < st.clock_remaining) {
            push(ACT_AVIEL);
        }
    }
    // 7. Free Handoffs
    if (has_mate) {
        if (unlimited) {
            for (uint8_t mate = 0; mate < 4; ++mate) {
                if (mate == active || st.helper_pos[mate] != slot) continue;
                for (uint8_t ez = 0; ez < 4; ++ez) {
                    if (st.carried_ez[mate][ez] > 0) {
                        int8_t code = static_cast<int8_t>((mate << 2) | ez);
                        if (code >= canon.last_handoff_code) push(make_take_action(mate, ez));
                    }
                }
            }
            for (uint8_t mate = 0; mate < 4; ++mate) {
                if (mate == active || st.helper_pos[mate] != slot) continue;
                for (uint8_t ez = 0; ez < 4; ++ez) {
                    if (st.carried_ez[active][ez] > 0) {
                        int8_t code = static_cast<int8_t>(16 | (mate << 2) | ez);
                        if (code >= canon.last_handoff_code) push(make_give_action(mate, ez));
                    }
                }
            }
        } else if (canon.limited_handoffs_here < 4) {
            for (uint8_t mate = 0; mate < 4; ++mate) {
                if (mate == active || st.helper_pos[mate] != slot) continue;
                uint8_t mc_cnt = ex_total_carried_h(st, mate);
                if (mc_cnt < static_cast<uint8_t>(clim)) {
                    for (uint8_t ez = 0; ez < 4; ++ez) {
                        uint16_t bit = static_cast<uint16_t>(1u << ((mate << 2) | ez));
                        if (st.carried_ez[active][ez] > 0 && ((canon.taken_from_mate_mask & bit) == 0)) {
                            push(make_give_action(mate, ez));
                        }
                    }
                }
                if (ac_cnt < static_cast<uint8_t>(clim)) {
                    for (uint8_t ez = 0; ez < 4; ++ez) {
                        uint16_t bit = static_cast<uint16_t>(1u << ((mate << 2) | ez));
                        if (st.carried_ez[mate][ez] > 0 && ((canon.given_to_mate_mask & bit) == 0)) {
                            push(make_take_action(mate, ez));
                        }
                    }
                }
            }
        }
    }
    push(ACT_END_TURN);
    return out.sz;
}

void ex_apply_action(const BoardContext& ctx, ExState& st, uint8_t act) noexcept {
    uint8_t active = st.active_helper;
    uint8_t slot = st.helper_pos[active];
    uint8_t rz = ctx.room_zones[slot];

    if (act < 9) {
        st.canon.prev_pure_move_slot = static_cast<int8_t>(slot);
        st.canon.reset_room_handoffs();
        st.helper_pos[active] = act;
        --st.actions_remaining;
        ex_finalize_step(ctx, st);
        return;
    }
    if (act >= ACT_IC_PICK_BASE && act < ACT_IC_PICK_BASE + 9) {
        uint8_t sl = static_cast<uint8_t>(act - ACT_IC_PICK_BASE);
        if (st.phase == Phase::SUBSTEP) {
            st.rooms_mask = set_room_state(st.rooms_mask, static_cast<uint8_t>(st.ic_first_slot), ROOM_CLEAR);
            st.rooms_mask = set_room_state(st.rooms_mask, sl, ROOM_CLEAR);
            --st.ready_tools[TOOL_ICE_COFFEE];
            ++st.disc_t[TOOL_ICE_COFFEE];
            --st.actions_remaining;
            st.canon.prev_pure_move_slot = -1;
            ex_finalize_step(ctx, st);
            return;
        }
        bool has_higher = false;
        for (uint8_t s2 = static_cast<uint8_t>(sl + 1); s2 < 9; ++s2) {
            if (get_room_state(st.rooms_mask, s2) == ROOM_CLUTTERED) { has_higher = true; break; }
        }
        if (!has_higher) {
            st.rooms_mask = set_room_state(st.rooms_mask, sl, ROOM_CLEAR);
            --st.ready_tools[TOOL_ICE_COFFEE];
            ++st.disc_t[TOOL_ICE_COFFEE];
            --st.actions_remaining;
            st.canon.prev_pure_move_slot = -1;
            ex_finalize_step(ctx, st);
            return;
        }
        st.phase = Phase::SUBSTEP;
        st.substep_kind = SubstepKind::ICE_COFFEE_PICK;
        st.ic_first_slot = static_cast<int8_t>(sl);
        return;
    }
    if (act == ACT_IC_CONFIRM) {
        st.rooms_mask = set_room_state(st.rooms_mask, static_cast<uint8_t>(st.ic_first_slot), ROOM_CLEAR);
        --st.ready_tools[TOOL_ICE_COFFEE];
        ++st.disc_t[TOOL_ICE_COFFEE];
        --st.actions_remaining;
        st.canon.prev_pure_move_slot = -1;
        ex_finalize_step(ctx, st);
        return;
    }
    if (act == ACT_TIDY) {
        st.rooms_mask = set_room_state(st.rooms_mask, slot, ROOM_CLEAR);
        --st.actions_remaining;
        st.canon.prev_pure_move_slot = -1;
        ex_finalize_step(ctx, st);
        return;
    }
    if (act == ACT_TEAM_CHORE) {
        --st.row_tc[rz];
        if (st.prio_kind == 0 && st.prio_z1 == rz) st.prio_kind = -1;
        --st.actions_remaining;
        st.canon.prev_pure_move_slot = -1;
        ex_finalize_step(ctx, st);
        return;
    }
    if (act >= ACT_PICKUP_BASE && act < ACT_PICKUP_BASE + 4) {
        uint8_t ez = static_cast<uint8_t>(act - ACT_PICKUP_BASE);
        --st.row_err[rz][ez];
        if (st.prio_kind == 1 && st.prio_z1 == rz && st.prio_z2 == ez) st.prio_kind = -1;
        ++st.carried_ez[active][ez];
        if (active == HELPER_MOMMY && !st.mommy_free_used) st.mommy_free_used = true;
        else --st.actions_remaining;
        st.canon.prev_pure_move_slot = -1;
        if (ctx.ruleset.errand_carry_limit >= 0) st.canon.reset_room_handoffs();
        ex_finalize_step(ctx, st);
        return;
    }
    if (act == ACT_DELIVER) {
        --st.carried_ez[active][rz];
        if (active == HELPER_MOMMY && !st.mommy_free_used) st.mommy_free_used = true;
        else --st.actions_remaining;
        st.canon.prev_pure_move_slot = -1;
        if (ctx.ruleset.errand_carry_limit >= 0) st.canon.reset_room_handoffs();
        ex_finalize_step(ctx, st);
        return;
    }
    if (act >= ACT_SNACK_BASE && act < ACT_SNACK_BASE + 4) {
        uint8_t mate = static_cast<uint8_t>(act - ACT_SNACK_BASE);
        st.helper_pos[mate] = slot;
        --st.ready_tools[TOOL_SNACK_SUMMONS];
        ++st.disc_t[TOOL_SNACK_SUMMONS];
        --st.actions_remaining;
        st.canon.prev_pure_move_slot = -1;
        st.canon.reset_room_handoffs();
        ex_finalize_step(ctx, st);
        return;
    }
    if (act == ACT_AVIEL) {
        --st.ready_tools[TOOL_EARLY_PREP];
        ++st.clock_shields;
        --st.actions_remaining;
        st.canon.prev_pure_move_slot = -1;
        st.canon.aviel_locked = true;
        ex_finalize_step(ctx, st);
        return;
    }
    if (act == ACT_END_TURN) {
        st.actions_remaining = 0;
        st.phase = Phase::EVENT_READY;
        return;
    }
    if (act >= ACT_GIVE_BASE && act < ACT_GIVE_BASE + 16) {
        uint8_t code16 = static_cast<uint8_t>(act - ACT_GIVE_BASE);
        uint8_t mate = code16 >> 2;
        uint8_t ez = code16 & 3;
        --st.carried_ez[active][ez];
        ++st.carried_ez[mate][ez];
        st.canon.prev_pure_move_slot = -1;
        st.canon.did_handoff_here = true;
        if (ctx.ruleset.errand_carry_limit < 0) st.canon.last_handoff_code = static_cast<int8_t>(16 | code16);
        else {
            st.canon.given_to_mate_mask |= static_cast<uint16_t>(1u << code16);
            ++st.canon.limited_handoffs_here;
        }
        ex_finalize_step(ctx, st);
        return;
    }
    if (act >= ACT_TAKE_BASE && act < ACT_TAKE_BASE + 16) {
        uint8_t code16 = static_cast<uint8_t>(act - ACT_TAKE_BASE);
        uint8_t mate = code16 >> 2;
        uint8_t ez = code16 & 3;
        --st.carried_ez[mate][ez];
        ++st.carried_ez[active][ez];
        st.canon.prev_pure_move_slot = -1;
        st.canon.did_handoff_here = true;
        if (ctx.ruleset.errand_carry_limit < 0) st.canon.last_handoff_code = static_cast<int8_t>(code16);
        else {
            st.canon.taken_from_mate_mask |= static_cast<uint16_t>(1u << code16);
            ++st.canon.limited_handoffs_here;
        }
        ex_finalize_step(ctx, st);
        return;
    }
}

inline bool ex_clock_flip(ExState& st) noexcept {
    if (st.clock_shields > 0) {
        --st.clock_shields;
        return false;
    }
    if (st.clock_remaining > 0) {
        --st.clock_remaining;
        if (st.clock_remaining == 0) {
            st.phase = Phase::LOST;
            return true;
        }
    }
    return false;
}

inline bool ex_apply_zone_hit(const BoardContext& ctx, ExState& st, uint8_t zone, bool& trig_ov_extra, uint8_t ov_depth) noexcept {
    const RuleSet& rs = ctx.ruleset;
    int8_t target = pick_cluttered_first_in_zone(ctx, st.rooms_mask, zone);
    if (target >= 0) {
        uint8_t sl = static_cast<uint8_t>(target);
        uint8_t cur = get_room_state(st.rooms_mask, sl);
        if (cur == ROOM_CLEAR) {
            st.rooms_mask = set_room_state(st.rooms_mask, sl, ROOM_CLUTTERED);
            return false;
        }
        if (st.helper_pos[HELPER_ABBA] == sl) return false;
        st.rooms_mask = set_room_state(st.rooms_mask, sl, ROOM_BLOCKED);
        if (rs.max_blocked_meltdown >= 0 && count_blocked_rooms(st.rooms_mask) >= static_cast<uint8_t>(rs.max_blocked_meltdown)) {
            st.phase = Phase::LOST;
            return true;
        }
        return false;
    }
    if (rs.zone_overflow_rule == ZoneOverflowRule::NONE) return false;
    if (rs.zone_overflow_rule == ZoneOverflowRule::CLOCK_FLIP) return ex_clock_flip(st);
    if (rs.zone_overflow_rule == ZoneOverflowRule::NEXT_CLEAR_SCAN) {
        int8_t fb = pick_cluttered_first_all_board(st.rooms_mask);
        if (fb < 0) return false;
        uint8_t fsl = static_cast<uint8_t>(fb);
        uint8_t cur = get_room_state(st.rooms_mask, fsl);
        if (cur == ROOM_CLEAR) {
            st.rooms_mask = set_room_state(st.rooms_mask, fsl, ROOM_CLUTTERED);
            return false;
        }
        if (st.helper_pos[HELPER_ABBA] == fsl) return false;
        st.rooms_mask = set_room_state(st.rooms_mask, fsl, ROOM_BLOCKED);
        if (rs.max_blocked_meltdown >= 0 && count_blocked_rooms(st.rooms_mask) >= static_cast<uint8_t>(rs.max_blocked_meltdown)) {
            st.phase = Phase::LOST;
            return true;
        }
        return false;
    }
    if (rs.zone_overflow_rule == ZoneOverflowRule::EXTRA_EVENT) {
        if (all_rooms_blocked(st.rooms_mask)) {
            st.phase = Phase::LOST;
            return true;
        }
        if (ov_depth < 1) trig_ov_extra = true;
    }
    return false;
}

// Strictly admissible upper-bound check: returns false ONLY if winning is 100% mathematically impossible.
bool ex_admissible_can_win(const BoardContext& ctx, const ExState& st) noexcept {
    if (st.phase == Phase::WON) return true;
    if (st.phase == Phase::LOST) return false;

    uint8_t tc = 0, unp_err = 0, car_err = 0;
    for (int z = 0; z < 4; ++z) {
        tc = static_cast<uint8_t>(tc + st.row_tc[z]);
        for (int z2 = 0; z2 < 4; ++z2) {
            unp_err = static_cast<uint8_t>(unp_err + st.row_err[z][z2]);
            car_err = static_cast<uint8_t>(car_err + st.carried_ez[z][z2]);
        }
    }
    uint8_t clean_need = 0;
    if (ctx.ruleset.clean_house_to_win != CleanHouseWin::NONE) {
        uint8_t blk = count_blocked_rooms(st.rooms_mask);
        uint8_t lim = (ctx.ruleset.clean_house_to_win == CleanHouseWin::NO_BLOCKED) ? 0
                    : (ctx.ruleset.clean_house_to_win == CleanHouseWin::MAX_1_BLOCKED ? 1 : 2);
        if (blk > lim) clean_need = static_cast<uint8_t>(blk - lim);
    }

    int eff_rounds = static_cast<int>(st.clock_remaining) + static_cast<int>(st.clock_shields);
    int ready_av = st.ready_tools[TOOL_EARLY_PREP];
    int drawable_av = st.known_t[TOOL_EARLY_PREP] + st.disc_t[TOOL_EARLY_PREP] +
                      std::min<int>(st.unk_t, st.unseen_pool[TOOL_EARLY_PREP]);

    // CRITICAL: An Aviel drawn during Turn 4 (Mekimi's Event flip) happens AFTER actions
    // and CANNOT shield Turn 4's EOR Clock flip!
    int max_extra_rounds = ready_av;
    if (eff_rounds + ready_av >= 2 || st.turn_in_round < 4) {
        max_extra_rounds += drawable_av;
    }
    int max_rounds_left = eff_rounds + max_extra_rounds;
    int turns_remaining_this_round = 5 - static_cast<int>(st.turn_in_round);  // includes current turn
    int total_turns_left = turns_remaining_this_round + (max_rounds_left - 1) * 4;

    int cur_ap = (st.phase == Phase::TURN || st.phase == Phase::SUBSTEP) ? static_cast<int>(st.actions_remaining) : 0;
    int max_paid_ap = cur_ap + std::max(0, total_turns_left - 1) * 2;
    int max_mommy_free = 0;
    if (st.active_helper == HELPER_MOMMY && !st.mommy_free_used &&
        (st.phase == Phase::TURN || st.phase == Phase::SUBSTEP)) {
        ++max_mommy_free;
    }
    if (st.turn_in_round < 3) ++max_mommy_free;  // Mommy still to act this round
    max_mommy_free += (max_rounds_left - 1);

    int paid_only_need = tc + clean_need;
    int total_need = tc + 2 * unp_err + car_err + clean_need;
    if (paid_only_need > max_paid_ap) return false;
    if (total_need > max_paid_ap + max_mommy_free) return false;
    return true;
}

struct TTEntry {
    double lb = 0.0;
    double ub = 1.0;
};

struct ExpectimaxSolver {
    const BoardContext& ctx;
    uint32_t max_nodes;
    uint32_t nodes = 0;
    bool aborted = false;
    std::unordered_map<BeliefKey, TTEntry, BeliefKeyHash> tt;

    ExpectimaxSolver(const BoardContext& c, uint32_t cap) : ctx(c), max_nodes(cap) {
        tt.reserve(32768);
    }

    struct ChanceOutcome {
        double prob;
        ExState state;
    };

    // Enumerate exact single-draw transitions from `st` (handling reshuffle if deck empty).
    void expand_one_draw(
        const ExState& base,
        uint8_t ov_depth,
        bool allow_reshuf_bonus,
        std::vector<ChanceOutcome>& out_next,
        std::vector<std::pair<double, ExState>>& out_with_ov_extra,
        std::vector<std::pair<double, ExState>>& out_with_reshuf_bonus) noexcept {
        ExState s0 = base;
        bool reshuf_bonus = false;
        if (s0.event_deck_count == 0) {
            uint8_t disc_total = 0;
            for (int i = 0; i < 7; ++i) disc_total = static_cast<uint8_t>(disc_total + s0.disc_sd[i]);
            for (int k = 0; k < 3; ++k) disc_total = static_cast<uint8_t>(disc_total + s0.disc_t[k]);
            if (disc_total == 0) {
                out_next.push_back({1.0, s0});
                return;
            }
            for (int i = 0; i < 7; ++i) { s0.rem_sd[i] = s0.disc_sd[i]; s0.disc_sd[i] = 0; }
            for (int k = 0; k < 3; ++k) { s0.known_t[k] = s0.disc_t[k]; s0.disc_t[k] = 0; }
            s0.unk_t = 0;
            s0.event_deck_count = disc_total;
            ++s0.reshuffle_count;
            s0.top_event_type = -1;
            if (ctx.ruleset.reshuffle_penalty == ReshufflePenalty::CLOCK_FLIP) {
                if (ex_clock_flip(s0)) {
                    out_next.push_back({1.0, s0});
                    return;
                }
            } else if (ctx.ruleset.reshuffle_penalty == ReshufflePenalty::BONUS_SLOWDOWN && allow_reshuf_bonus) {
                reshuf_bonus = true;
            }
        }

        // Helper to apply a drawn event type `et` with probability `p` onto a modified deck copy `ns`
        auto resolve_drawn = [&](double p, ExState ns, uint8_t et) {
            bool trig_ov = false;
            bool lost = false;
            if (et < 3) {
                uint8_t tot_ready = static_cast<uint8_t>(ns.ready_tools[0] + ns.ready_tools[1] + ns.ready_tools[2]);
                if (ctx.ruleset.toolbox_cap >= 0 && tot_ready >= static_cast<uint8_t>(ctx.ruleset.toolbox_cap)) {
                    ++ns.disc_t[et];
                } else {
                    ++ns.ready_tools[et];
                }
            } else if (et <= 6) {
                ++ns.disc_sd[et - 3];
                lost = ex_apply_zone_hit(ctx, ns, static_cast<uint8_t>(et - 3), trig_ov, ov_depth);
            } else if (et == EVT_DOUBLE_KITCHEN_DOWNSTAIRS) {
                ++ns.disc_sd[et - 3];
                lost = ex_apply_zone_hit(ctx, ns, ZONE_KITCHEN, trig_ov, ov_depth);
                if (!lost) lost = ex_apply_zone_hit(ctx, ns, ZONE_DOWNSTAIRS, trig_ov, ov_depth);
            } else if (et == EVT_DOUBLE_TABLE_UPSTAIRS) {
                ++ns.disc_sd[et - 3];
                lost = ex_apply_zone_hit(ctx, ns, ZONE_TABLE, trig_ov, ov_depth);
                if (!lost) lost = ex_apply_zone_hit(ctx, ns, ZONE_UPSTAIRS, trig_ov, ov_depth);
            } else {
                // EVT_TIME_FLIES (boxed, NOT added to disc_sd!)
                lost = ex_clock_flip(ns);
                if (!lost) lost = ex_apply_zone_hit(ctx, ns, ZONE_KITCHEN, trig_ov, ov_depth);
            }

            if (lost) {
                out_next.push_back({p, ns});
            } else if (trig_ov) {
                out_with_ov_extra.push_back({p, ns});
            } else if (reshuf_bonus) {
                out_with_reshuf_bonus.push_back({p, ns});
            } else {
                out_next.push_back({p, ns});
            }
        };

        // Case 1: Telegraphed top_event_type is already known!
        if (s0.top_event_type >= 0) {
            uint8_t et = static_cast<uint8_t>(s0.top_event_type);
            ExState ns = s0;
            --ns.event_deck_count;
            ns.top_event_type = -1;
            if (et < 3) {
                if (ns.known_t[et] > 0) --ns.known_t[et];
            } else {
                if (ns.rem_sd[et - 3] > 0) --ns.rem_sd[et - 3];
            }
            resolve_drawn(1.0, ns, et);
            return;
        }

        // Case 2: Standard uniform draw from event_deck
        double inv_n = 1.0 / static_cast<double>(s0.event_deck_count);
        for (uint8_t i = 0; i < 7; ++i) {
            if (s0.rem_sd[i] > 0) {
                ExState ns = s0;
                --ns.event_deck_count;
                --ns.rem_sd[i];
                resolve_drawn(static_cast<double>(s0.rem_sd[i]) * inv_n, ns, static_cast<uint8_t>(3 + i));
            }
        }
        for (uint8_t k = 0; k < 3; ++k) {
            if (s0.known_t[k] > 0) {
                ExState ns = s0;
                --ns.event_deck_count;
                --ns.known_t[k];
                resolve_drawn(static_cast<double>(s0.known_t[k]) * inv_n, ns, k);
            }
        }
        if (s0.unk_t > 0) {
            int u_tot = s0.unseen_pool[0] + s0.unseen_pool[1] + s0.unseen_pool[2];
            if (u_tot > 0) {
                double base_p = (static_cast<double>(s0.unk_t) * inv_n) / static_cast<double>(u_tot);
                for (uint8_t k = 0; k < 3; ++k) {
                    if (s0.unseen_pool[k] > 0) {
                        ExState ns = s0;
                        --ns.event_deck_count;
                        --ns.unk_t;
                        --ns.unseen_pool[k];
                        resolve_drawn(base_p * static_cast<double>(s0.unseen_pool[k]), ns, k);
                    }
                }
            }
        }
    }

    // Merge identical post-event ExStates into a deduplicated probability distribution
    void expand_event_phase_and_advance(const ExState& st, std::vector<ChanceOutcome>& merged_out) {
        const RuleSet& rs = ctx.ruleset;
        bool crunch = (rs.event_draw_on_clock_remaining >= 0) &&
                      (st.clock_remaining <= static_cast<uint8_t>(rs.event_draw_on_clock_remaining));
        bool mek_extra = rs.extra_event_on_mekimi_turn && (st.active_helper == HELPER_MEKIMI);
        int init_draws = (crunch || mek_extra) ? 2 : 1;

        struct WorkItem {
            double prob;
            ExState st;
            int draws_left;
            bool reshuf_bonus_used;
        };
        std::vector<WorkItem> cur_layer;
        cur_layer.push_back({1.0, st, init_draws, false});

        std::vector<ChanceOutcome> post_events;
        while (!cur_layer.empty()) {
            WorkItem w = cur_layer.back();
            cur_layer.pop_back();
            if (w.st.phase == Phase::LOST || w.draws_left <= 0) {
                post_events.push_back({w.prob, w.st});
                continue;
            }
            std::vector<ChanceOutcome> next1;
            std::vector<std::pair<double, ExState>> ov1;
            std::vector<std::pair<double, ExState>> rb1;
            expand_one_draw(w.st, 0, !w.reshuf_bonus_used, next1, ov1, rb1);

            for (auto& o : next1) {
                cur_layer.push_back({w.prob * o.prob, o.state, w.draws_left - 1, w.reshuf_bonus_used});
            }
            for (auto& o : rb1) {
                cur_layer.push_back({w.prob * o.first, o.second, w.draws_left, true});
            }
            for (auto& o : ov1) {
                // Immediate overflow extra draw at ov_depth=1
                std::vector<ChanceOutcome> next2;
                std::vector<std::pair<double, ExState>> ov2;
                std::vector<std::pair<double, ExState>> rb2;
                expand_one_draw(o.second, 1, !w.reshuf_bonus_used, next2, ov2, rb2);
                for (auto& o2 : next2) {
                    cur_layer.push_back({w.prob * o.first * o2.prob, o2.state, w.draws_left - 1, w.reshuf_bonus_used});
                }
                for (auto& o2 : rb2) {
                    cur_layer.push_back({w.prob * o.first * o2.first, o2.second, w.draws_left, true});
                }
            }
        }

        // Advance turn & resolve End-of-Round (including Friday Forecast reveal when event_deck_count > 0!)
        std::unordered_map<BeliefKey, size_t, BeliefKeyHash> merge_idx;
        merged_out.clear();

        auto emit = [&](double p, const ExState& ns) {
            if (p <= 0.0) return;
            BeliefKey k = hash_ex_state(ns);
            auto it = merge_idx.find(k);
            if (it == merge_idx.end()) {
                merge_idx.emplace(k, merged_out.size());
                merged_out.push_back({p, ns});
            } else {
                merged_out[it->second].prob += p;
            }
        };

        auto emit_with_forecast = [&](double p, ExState ns) {
            if (ns.phase == Phase::LOST) {
                emit(p, ns);
                return;
            }
            // Start of next Helper's turn: reset TurnCanonState
            ns.canon.reset_for_new_turn();
            if (rs.telegraphed_next_event && ns.event_deck_count > 0 && ns.top_event_type < 0) {
                double inv_n = 1.0 / static_cast<double>(ns.event_deck_count);
                for (uint8_t i = 0; i < 7; ++i) {
                    if (ns.rem_sd[i] > 0) {
                        ExState fs = ns;
                        fs.top_event_type = static_cast<int8_t>(3 + i);
                        emit(p * static_cast<double>(ns.rem_sd[i]) * inv_n, fs);
                    }
                }
                for (uint8_t k = 0; k < 3; ++k) {
                    if (ns.known_t[k] > 0) {
                        ExState fs = ns;
                        fs.top_event_type = static_cast<int8_t>(k);
                        emit(p * static_cast<double>(ns.known_t[k]) * inv_n, fs);
                    }
                }
                if (ns.unk_t > 0) {
                    int u_tot = ns.unseen_pool[0] + ns.unseen_pool[1] + ns.unseen_pool[2];
                    if (u_tot > 0) {
                        double bp = (static_cast<double>(ns.unk_t) * inv_n) / static_cast<double>(u_tot);
                        for (uint8_t k = 0; k < 3; ++k) {
                            if (ns.unseen_pool[k] > 0) {
                                ExState fs = ns;
                                --fs.unk_t;
                                --fs.unseen_pool[k];
                                ++fs.known_t[k];
                                fs.top_event_type = static_cast<int8_t>(k);
                                emit(p * bp * static_cast<double>(ns.unseen_pool[k]), fs);
                            }
                        }
                    }
                }
                return;
            }
            emit(p, ns);
        };

        for (auto& pe : post_events) {
            ExState ns = pe.state;
            if (ns.phase == Phase::LOST) {
                emit(pe.prob, ns);
                continue;
            }
            if (ns.turn_in_round < 4) {
                ns.active_helper = ns.turn_in_round;
                ++ns.turn_in_round;
                ns.actions_remaining = 2;
                ns.mommy_free_used = false;
                ns.phase = Phase::TURN;
                emit_with_forecast(pe.prob, ns);
                continue;
            }
            // End of Round (after Mekimi)
            if (ex_clock_flip(ns)) { emit(pe.prob, ns); continue; }
            if (rs.end_of_round_blocked_tax_threshold >= 0 &&
                count_blocked_rooms(ns.rooms_mask) >= static_cast<uint8_t>(rs.end_of_round_blocked_tax_threshold)) {
                if (ex_clock_flip(ns)) { emit(pe.prob, ns); continue; }
            }
            if (rs.priority_leftmost_mission == PriorityLeftmostRule::EOR_CLOCK_FLIP && ns.prio_kind >= 0) {
                if (ex_clock_flip(ns)) { emit(pe.prob, ns); continue; }
            }
            // Note: EOR_EXTRA_EVENT rarely used; if active and prio_kind >= 0, expand 1 draw
            if (rs.priority_leftmost_mission == PriorityLeftmostRule::EOR_EXTRA_EVENT && ns.prio_kind >= 0) {
                std::vector<ChanceOutcome> eor1;
                std::vector<std::pair<double, ExState>> eov1, erb1;
                expand_one_draw(ns, 0, false, eor1, eov1, erb1);
                for (auto& eo : eor1) {
                    if (eo.state.phase != Phase::LOST) {
                        eo.state.turn_in_round = 1;
                        eo.state.active_helper = HELPER_ABBA;
                        eo.state.actions_remaining = 2;
                        eo.state.mommy_free_used = false;
                        eo.state.phase = Phase::TURN;
                    }
                    emit_with_forecast(pe.prob * eo.prob, eo.state);
                }
                for (auto& eo : eov1) {
                    std::vector<ChanceOutcome> eor2;
                    std::vector<std::pair<double, ExState>> eov2, erb2;
                    expand_one_draw(eo.second, 1, false, eor2, eov2, erb2);
                    for (auto& eo2 : eor2) {
                        if (eo2.state.phase != Phase::LOST) {
                            eo2.state.turn_in_round = 1;
                            eo2.state.active_helper = HELPER_ABBA;
                            eo2.state.actions_remaining = 2;
                            eo2.state.mommy_free_used = false;
                            eo2.state.phase = Phase::TURN;
                        }
                        emit_with_forecast(pe.prob * eo.first * eo2.prob, eo2.state);
                    }
                }
                continue;
            }

            ns.turn_in_round = 1;
            ns.active_helper = HELPER_ABBA;
            ns.actions_remaining = 2;
            ns.mommy_free_used = false;
            ns.phase = Phase::TURN;
            emit_with_forecast(pe.prob, ns);
        }

        // Sort descending by probability for fastest Star1 cutoffs!
        std::sort(merged_out.begin(), merged_out.end(), [](const ChanceOutcome& a, const ChanceOutcome& b) {
            return a.prob > b.prob;
        });
    }

    double search(const ExState& st, double alpha, uint8_t* best_act_out = nullptr) {
        if (st.phase == Phase::WON) return 1.0;
        if (st.phase == Phase::LOST) return 0.0;
        if (!ex_admissible_can_win(ctx, st)) return 0.0;

        if (++nodes > max_nodes) {
            aborted = true;
            return 0.0;
        }

        BeliefKey key = hash_ex_state(st);
        if (!best_act_out) {
            auto it = tt.find(key);
            if (it != tt.end()) {
                if (it->second.ub <= alpha + 1e-12) return it->second.ub;
                if (it->second.lb >= 1.0 - 1e-12) return 1.0;
                if (it->second.ub - it->second.lb <= 1e-12) return it->second.lb;
            }
        }

        if (st.phase == Phase::EVENT_READY) {
            std::vector<ChanceOutcome> outcomes;
            expand_event_phase_and_advance(st, outcomes);

            double sum_v = 0.0;
            double rem_p = 1.0;
            bool cut = false;
            for (const auto& o : outcomes) {
                if (sum_v + rem_p <= alpha + 1e-12) {
                    cut = true;
                    break;
                }
                double child_alpha = (alpha - sum_v - (rem_p - o.prob)) / o.prob;
                if (child_alpha < 0.0) child_alpha = 0.0;
                double v = search(o.state, child_alpha);
                if (aborted) return 0.0;
                sum_v += o.prob * v;
                rem_p -= o.prob;
            }
            if (!best_act_out) {
                auto& entry = tt[key];
                if (cut) {
                    entry.ub = std::min(entry.ub, sum_v + rem_p);
                } else {
                    entry.lb = std::max(entry.lb, sum_v);
                    entry.ub = std::min(entry.ub, sum_v);
                }
            }
            return cut ? (sum_v + rem_p) : sum_v;
        }

        // MAX Decision Node (TURN or SUBSTEP)
        SmallVec<uint8_t, 32> acts;
        ex_get_actions(ctx, st, acts);
        double best_v = -1.0;
        uint8_t best_a = acts.empty() ? ACT_END_TURN : acts[0];
        double cur_alpha = alpha;

        for (uint8_t act : acts) {
            ExState ns = st;
            ex_apply_action(ctx, ns, act);
            double v = search(ns, cur_alpha);
            if (aborted) return 0.0;
            if (v > best_v) {
                best_v = v;
                best_a = act;
                if (v > cur_alpha) cur_alpha = v;
                if (best_v >= 1.0 - 1e-12) break;  // Guaranteed 100% win!
            }
        }

        if (best_act_out) *best_act_out = best_a;
        if (!best_act_out) {
            auto& entry = tt[key];
            if (best_v > alpha) {
                entry.lb = std::max(entry.lb, best_v);
                entry.ub = std::min(entry.ub, best_v);
            } else {
                entry.ub = std::min(entry.ub, best_v);
            }
        }
        return best_v < 0.0 ? 0.0 : best_v;
    }
};

}  // namespace

ForcedWinResult find_one_turn_forced_win(
    const ObservableState& obs,
    const TurnCanonState& canon) noexcept {
    if (obs.phase == Phase::WON) return {true, ACT_END_TURN};
    if (obs.chore_deck_count > 0) return {false, ACT_END_TURN};
    if (obs.phase != Phase::TURN && obs.phase != Phase::SUBSTEP) return {false, ACT_END_TURN};
    if (obs.phase == Phase::SUBSTEP && obs.substep_kind != SubstepKind::ICE_COFFEE_PICK) {
        return {false, ACT_END_TURN};
    }

    // Construct an observable-only GameState (empty hidden decks — never reads event_deck/chore_deck!)
    GameState s{};
    s.round_num = obs.round_num;
    s.turn_in_round = obs.turn_in_round;
    s.total_turns = obs.total_turns;
    s.active_helper = obs.active_helper;
    s.actions_remaining = obs.actions_remaining;
    s.mommy_free_errand_used = obs.mommy_free_errand_used;
    s.phase = obs.phase;
    s.rooms_mask = obs.rooms_mask;
    s.done_mask = obs.done_mask;
    s.clock_flipped_count = obs.clock_flipped_count;
    for (uint8_t i = 0; i < obs.clock_length; ++i) {
        s.clock_row.push_back(i + 1 == obs.clock_length ? SHABBAT_BEGINS_CLOCK_IDX : i);
    }
    for (uint8_t i = 0; i < obs.clock_shields_count; ++i) s.clock_shields.push_back(static_cast<uint8_t>(7 + i));
    for (int h = 0; h < 4; ++h) {
        s.helper_pos[h] = obs.helper_pos[h];
        s.carried_errands[h] = obs.carried_errands[h];
    }
    s.chore_row = obs.chore_row;
    s.done_chores = obs.done_chores;
    s.ready_tools = obs.ready_tools;
    for (int k = 0; k < 3; ++k) s.ready_tool_counts[k] = obs.ready_tool_counts[k];
    s.priority_chore_id = obs.priority_chore_id;
    s.substep_kind = obs.substep_kind;
    s.substep_tool_idx = obs.substep_tool_idx;
    s.substep_selected_slots = obs.substep_selected_slots;

    uint8_t first_act = ACT_END_TURN;
    bool ok = dfs_one_turn_win(*obs.ctx, s, canon, 0, first_act, true);
    return {ok, first_act};
}

bool is_endgame_expectimax_eligible(const ObservableState& obs) noexcept {
    if (obs.phase != Phase::TURN && obs.phase != Phase::SUBSTEP) return false;
    if (obs.phase == Phase::SUBSTEP && obs.substep_kind != SubstepKind::ICE_COFFEE_PICK) return false;
    const RuleSet& rs = obs.ctx->ruleset;
    if (rs.balagan_spillover || rs.one_more_thing || rs.baton_pass ||
        rs.rush_hour_surge || rs.double_or_nothing ||
        rs.final_sprint_boost || rs.buddy_tidy_free || rs.calm_cleanup) {
        return false;
    }
    if (obs.chore_deck_count > 0) return false;
    uint8_t eff_rounds = static_cast<uint8_t>(obs.clock_remaining + obs.clock_shields_count);
    uint8_t carried = static_cast<uint8_t>(
        obs.carried_errands[0].sz + obs.carried_errands[1].sz +
        obs.carried_errands[2].sz + obs.carried_errands[3].sz);
    uint8_t m_left = static_cast<uint8_t>(obs.chore_row.sz + carried);
    if (eff_rounds <= 1 && m_left <= 5) return true;
    if (eff_rounds == 2 && obs.turn_in_round == 4 && m_left <= 3) return true;
    return false;
}

ExpectimaxResult solve_endgame_expectimax(
    const ObservableState& obs,
    const TurnCanonState& canon,
    uint32_t max_nodes) {
    ExpectimaxResult res{};
    if (!is_endgame_expectimax_eligible(obs)) return res;

    // Fast path: deterministic 1-turn forced win!
    ForcedWinResult fw = find_one_turn_forced_win(obs, canon);
    if (fw.found) {
        res.solved = true;
        res.best_action = fw.first_action;
        res.win_prob = 1.0;
        res.nodes_visited = 1;
        return res;
    }

    ExState root = make_ex_state(obs, canon);
    ExpectimaxSolver solver(*obs.ctx, max_nodes);
    uint8_t best_a = ACT_END_TURN;
    double val = solver.search(root, -1e-9, &best_a);
    res.nodes_visited = solver.nodes;
    if (!solver.aborted) {
        res.solved = true;
        res.best_action = best_a;
        res.win_prob = val;
    }
    return res;
}

}  // namespace shabbat
