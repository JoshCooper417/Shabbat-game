#include "baseline_policies.hpp"

#include <iomanip>
#include <sstream>

namespace shabbat {

std::string GameTelemetry::to_json() const {
    std::ostringstream oss;
    oss << "{"
        << "\"seed\":" << seed
        << ",\"difficulty\":" << json_escape(difficulty_name(difficulty))
        << ",\"ruleset_name\":" << json_escape(ruleset_name)
        << ",\"policy_name\":" << json_escape(policy_name)
        << ",\"won\":" << (won ? "true" : "false")
        << ",\"phase\":" << json_escape(phase_name(phase))
        << ",\"rounds_played\":" << static_cast<int>(rounds_played)
        << ",\"total_turns\":" << static_cast<int>(total_turns)
        << ",\"missions_done\":" << static_cast<int>(missions_done)
        << ",\"missions_total\":" << static_cast<int>(missions_total)
        << ",\"missions_left\":" << static_cast<int>(missions_left)
        << ",\"clock_remaining\":" << static_cast<int>(clock_remaining)
        << ",\"clock_length\":" << static_cast<int>(clock_length)
        << ",\"clock_shields_left\":" << static_cast<int>(clock_shields_left)
        << ",\"loss_category\":" << json_escape(loss_category_name(loss_category))
        << ",\"abba_solo_cleanups\":" << abba_solo_cleanups
        << ",\"abba_clutter_guards\":" << abba_clutter_guards
        << ",\"nael_learning_towers\":" << nael_learning_towers
        << ",\"mommy_free_errands\":" << mommy_free_errands
        << ",\"mommy_cluttered_errands\":" << mommy_cluttered_errands
        << ",\"mekimi_turbo_crawls\":" << mekimi_turbo_crawls
        << ",\"ice_coffee_uses\":" << ice_coffee_uses
        << ",\"snack_summons_uses\":" << snack_summons_uses
        << ",\"aviel_uses\":" << aviel_uses
        << ",\"reshuffles\":" << reshuffles
        << ",\"layout_score\":" << layout_score;
    if (has_trace) {
        oss << std::setprecision(6) << ",\"v_r\":[";
        for (size_t i = 0; i < v_r.size(); ++i) {
            if (i > 0) oss << ",";
            oss << v_r[i];
        }
        oss << "],\"n_forced_win_steps\":" << n_forced_win_steps
            << ",\"n_expectimax_steps\":" << n_expectimax_steps
            << ",\"n_cas_fpu_fallback\":" << n_cas_fpu_fallback
            << ",\"n_qcas_gt_qbest\":" << n_qcas_gt_qbest
            << ",\"step_traces\":[";
        for (size_t i = 0; i < step_traces.size(); ++i) {
            const auto& t = step_traces[i];
            if (i > 0) oss << ",";
            oss << "[" << t.q_best << "," << t.q_2nd << "," << t.q_top50 << ","
                << t.q_cas << "," << static_cast<int>(t.n_legal) << ","
                << t.h_pi << "," << static_cast<int>(t.n_cushion) << "]";
        }
        oss << "]";
    }
    oss << "}";
    return oss.str();
}

double compute_layout_toughness_score(const BoardContext& ctx, const GameState& init) noexcept {
    double spread = 0.0;
    for (uint8_t z = 0; z < 4; ++z) {
        uint8_t ns = ctx.zone_slot_counts[z];
        if (ns >= 2) {
            int d_sum = 0;
            for (uint8_t i = 0; i < ns; ++i) {
                for (uint8_t j = i + 1; j < ns; ++j) {
                    d_sum += manhattan_dist(ctx.zone_slots[z][i], ctx.zone_slots[z][j]);
                }
            }
            spread += static_cast<double>(d_sum) / (static_cast<double>(ns * (ns - 1)) * 0.5);
        }
    }
    int corner_dist = 0;
    for (uint8_t h = 0; h < 4; ++h) {
        uint8_t z = h;
        int best = 99;
        for (uint8_t i = 0; i < ctx.zone_slot_counts[z]; ++i) {
            int d = manhattan_dist(init.helper_pos[h], ctx.zone_slots[z][i]);
            if (d < best) best = d;
        }
        corner_dist += best;
    }
    return spread + 0.25 * static_cast<double>(corner_dist);
}

// Exact C++ port of sim/solver.py CasualPolicy.choose_turn_plan
PlanStep choose_casual_step(const ObservableState& obs) noexcept {
    if (obs.phase != Phase::TURN) return {PlanStepKind::END, 0, 0, 0};

    const BoardContext& ctx = *obs.ctx;
    const RuleSet& rs = ctx.ruleset;
    uint8_t active = obs.active_helper;
    uint8_t slot = obs.helper_pos[active];
    uint32_t mask = obs.rooms_mask;
    uint8_t rst = get_room_state(mask, slot);
    uint8_t rz = ctx.room_zones[slot];
    bool z_locked = rs.zone_blocked_lockout && ((mask & ctx.zone_blocked_masks[rz]) != 0u);
    bool has_mate = false;
    for (uint8_t h = 0; h < 4; ++h) {
        if (h != active && obs.helper_pos[h] == slot) { has_mate = true; break; }
    }
    bool has_ap = obs.actions_remaining > 0;
    bool mommy_free = (active == HELPER_MOMMY) && !obs.mommy_free_errand_used;
    int8_t clim = rs.errand_carry_limit;

    // 1. Deliver carried Errand if already in target zone
    if ((has_ap || mommy_free) && !z_locked && (rst == ROOM_CLEAR || (rst == ROOM_CLUTTERED && active == HELPER_MOMMY))) {
        for (uint8_t cid : obs.carried_errands[active]) {
            if (CHORE_END_ZONE[cid] == static_cast<int8_t>(rz)) {
                return {PlanStepKind::DELIVER, cid, 0, 0};
            }
        }
    }

    int8_t prio_cid = (rs.priority_leftmost_mission != PriorityLeftmostRule::NONE && obs.priority_chore_id >= 0)
        ? obs.priority_chore_id
        : -1;

    // 2. Finish Team Chore right here
    if (has_ap && has_mate && !z_locked) {
        if (rst == ROOM_CLEAR || (rst == ROOM_CLUTTERED && obs.helper_pos[HELPER_NAEL] == slot)) {
            if (prio_cid >= 0 && obs.chore_row.contains(static_cast<uint8_t>(prio_cid)) &&
                !CHORE_IS_ERRAND[prio_cid] && CHORE_START_ZONE[prio_cid] == rz) {
                return {PlanStepKind::TEAM, static_cast<uint8_t>(prio_cid), 0, 0};
            }
            for (uint8_t cid : obs.chore_row) {
                if (!CHORE_IS_ERRAND[cid] && CHORE_START_ZONE[cid] == rz) {
                    return {PlanStepKind::TEAM, cid, 0, 0};
                }
            }
        }
    }

    // 3. Pick Up Errand right here
    if ((has_ap || mommy_free) && !z_locked && (rst == ROOM_CLEAR || (rst == ROOM_CLUTTERED && active == HELPER_MOMMY))) {
        if (clim < 0 || obs.carried_errands[active].sz < static_cast<uint8_t>(clim)) {
            if (prio_cid >= 0 && obs.chore_row.contains(static_cast<uint8_t>(prio_cid)) &&
                CHORE_IS_ERRAND[prio_cid] && CHORE_START_ZONE[prio_cid] == rz) {
                return {PlanStepKind::PICKUP, static_cast<uint8_t>(prio_cid), 0, 0};
            }
            for (uint8_t cid : obs.chore_row) {
                if (CHORE_IS_ERRAND[cid] && CHORE_START_ZONE[cid] == rz) {
                    return {PlanStepKind::PICKUP, cid, 0, 0};
                }
            }
        }
    }

    if (rs.buddy_tidy_free && has_mate && rst != ROOM_CLEAR) {
        if (rst == ROOM_CLUTTERED || rst == ROOM_BLOCKED) {
            return {PlanStepKind::TIDY, 0, 0, 0};
        }
    }

    if (!has_ap) return {PlanStepKind::END, 0, 0, 0};

    // 4. Play Cousin Aviel eagerly
    uint8_t ic = obs.ready_tool_counts[0];
    uint8_t ss = obs.ready_tool_counts[1];
    uint8_t av = obs.ready_tool_counts[2];
    if (av > 0 && obs.clock_shields_count < obs.clock_remaining) {
        return {PlanStepKind::AVIEL, 0, 0, 0};
    }

    // 5. Unblock current Blocked room if legal
    if (rst == ROOM_BLOCKED && (has_mate || active == HELPER_ABBA)) {
        return {PlanStepKind::TIDY, 0, 0, 0};
    }

    // 5b. Under active Blocked-room House Rules, summon a teammate if standing alone in Blocked with Snack
    bool has_blk_rule = rs.zone_blocked_lockout ||
                        rs.clean_house_to_win != CleanHouseWin::NONE ||
                        rs.end_of_round_blocked_tax_threshold >= 0 ||
                        rs.max_blocked_meltdown >= 0;
    if (has_blk_rule && rst == ROOM_BLOCKED && !has_mate && active != HELPER_ABBA && ss > 0) {
        constexpr uint8_t order[4] = {HELPER_ABBA, HELPER_MOMMY, HELPER_MEKIMI, HELPER_NAEL};
        for (uint8_t h_call : order) {
            if (h_call != active && obs.helper_pos[h_call] != slot) {
                return {PlanStepKind::SNACK, h_call, 0, 0};
            }
        }
    }

    // 6. Use Ice Coffee if >= 2 Cluttered rooms exist
    SmallVec<uint8_t, 9> ic_targets;
    for (uint8_t s = 0; s < 9; ++s) {
        if (get_room_state(mask, s) == ROOM_CLUTTERED) ic_targets.push_back(s);
    }
    if (ic > 0 && ic_targets.sz >= 2) {
        return {PlanStepKind::COFFEE, ic_targets[0], ic_targets[1], 2};
    }

    // 7. Tidy current Cluttered room if there's a mission for this zone
    if (rst == ROOM_CLUTTERED) {
        bool zone_needed = false;
        for (uint8_t c : obs.chore_row) if (CHORE_START_ZONE[c] == rz) zone_needed = true;
        for (uint8_t c : obs.carried_errands[active]) if (CHORE_END_ZONE[c] == static_cast<int8_t>(rz)) zone_needed = true;
        if (zone_needed) return {PlanStepKind::TIDY, 0, 0, 0};
    }

    // 8. Move greedily toward nearest local target
    SmallVec<uint8_t, 36> targets;
    SmallVec<uint8_t, 9> blocked_slots;
    SmallVec<uint8_t, 9> mate_blk;
    if (has_blk_rule) {
        for (uint8_t s = 0; s < 9; ++s) {
            if (get_room_state(mask, s) == ROOM_BLOCKED) {
                blocked_slots.push_back(s);
                for (uint8_t h = 0; h < 4; ++h) {
                    if (h != active && obs.helper_pos[h] == s) {
                        mate_blk.push_back(s);
                        break;
                    }
                }
            }
        }
    }

    if (!blocked_slots.empty()) {
        uint8_t n_blk = blocked_slots.sz;
        bool missions_done = (obs.chore_deck_count == 0) && obs.chore_row.empty() &&
                             obs.carried_errands[0].empty() && obs.carried_errands[1].empty() &&
                             obs.carried_errands[2].empty() && obs.carried_errands[3].empty();
        uint8_t clean_lim = (rs.clean_house_to_win == CleanHouseWin::NO_BLOCKED) ? 0
                          : (rs.clean_house_to_win == CleanHouseWin::MAX_1_BLOCKED ? 1
                          : (rs.clean_house_to_win == CleanHouseWin::MAX_2_BLOCKED ? 2 : 99));
        bool tax_urgent = (rs.end_of_round_blocked_tax_threshold >= 0) &&
                          (n_blk >= static_cast<uint8_t>(rs.end_of_round_blocked_tax_threshold));
        bool md_urgent = (rs.max_blocked_meltdown >= 0) &&
                         (n_blk + 1 >= static_cast<uint8_t>(rs.max_blocked_meltdown));

        SmallVec<uint8_t, 9> unblock_now;
        for (uint8_t s : mate_blk) {
            if (helper_dist(active, slot, s) < obs.actions_remaining) unblock_now.push_back(s);
        }

        if (missions_done && n_blk > clean_lim) {
            const auto& src = !unblock_now.empty() ? unblock_now : (!mate_blk.empty() ? mate_blk : blocked_slots);
            for (uint8_t s : src) targets.push_back(s);
        } else if ((tax_urgent || md_urgent || (rs.clean_house_to_win != CleanHouseWin::NONE && n_blk > clean_lim)) &&
                   !unblock_now.empty()) {
            for (uint8_t s : unblock_now) targets.push_back(s);
        } else if (rs.zone_blocked_lockout) {
            uint8_t act_z = 0;
            for (uint8_t c : obs.chore_row) act_z |= static_cast<uint8_t>(1u << CHORE_START_ZONE[c]);
            for (uint8_t c : obs.carried_errands[active]) act_z |= static_cast<uint8_t>(1u << CHORE_END_ZONE[c]);
            SmallVec<uint8_t, 9> locked_unblk_now;
            SmallVec<uint8_t, 9> locked_mate_blk;
            for (uint8_t s : unblock_now) if (act_z & (1u << ctx.room_zones[s])) locked_unblk_now.push_back(s);
            for (uint8_t s : mate_blk) if (act_z & (1u << ctx.room_zones[s])) locked_mate_blk.push_back(s);
            if (!locked_unblk_now.empty()) {
                for (uint8_t s : locked_unblk_now) targets.push_back(s);
            } else if (!locked_mate_blk.empty() && obs.carried_errands[active].empty()) {
                for (uint8_t s : locked_mate_blk) targets.push_back(s);
            } else if (z_locked && (act_z & (1u << rz))) {
                for (uint8_t i = 0; i < ctx.zone_slot_counts[rz]; ++i) {
                    uint8_t s = ctx.zone_slots[rz][i];
                    if (get_room_state(mask, s) == ROOM_BLOCKED) targets.push_back(s);
                }
            }
        } else if ((tax_urgent || md_urgent) && !mate_blk.empty() && obs.carried_errands[active].empty()) {
            for (uint8_t s : mate_blk) targets.push_back(s);
        }
    }

    if (targets.empty()) {
        for (uint8_t c : obs.carried_errands[active]) {
            uint8_t ez = static_cast<uint8_t>(CHORE_END_ZONE[c]);
            for (uint8_t i = 0; i < ctx.zone_slot_counts[ez]; ++i) targets.push_back(ctx.zone_slots[ez][i]);
        }
    }
    if (targets.empty() && active == HELPER_ABBA) {
        for (uint8_t s = 0; s < 9; ++s) {
            if (get_room_state(mask, s) == ROOM_BLOCKED) targets.push_back(s);
        }
    }
    if (targets.empty() && prio_cid >= 0 && obs.chore_row.contains(static_cast<uint8_t>(prio_cid)) && obs.turn_in_round >= 2) {
        uint8_t sz = CHORE_START_ZONE[prio_cid];
        for (uint8_t i = 0; i < ctx.zone_slot_counts[sz]; ++i) targets.push_back(ctx.zone_slots[sz][i]);
    }
    if (targets.empty()) {
        for (uint8_t c : obs.chore_row) {
            uint8_t sz = CHORE_START_ZONE[c];
            for (uint8_t i = 0; i < ctx.zone_slot_counts[sz]; ++i) targets.push_back(ctx.zone_slots[sz][i]);
        }
    }
    if (targets.empty() && !blocked_slots.empty() && rs.clean_house_to_win != CleanHouseWin::NONE) {
        const auto& src = !mate_blk.empty() ? mate_blk : blocked_slots;
        for (uint8_t s : src) targets.push_back(s);
    }

    // Legal moves
    SmallVec<uint8_t, 8> legal_moves;
    if (!(rs.blocked_stops_movement && rst == ROOM_BLOCKED)) {
        if (active == HELPER_MEKIMI) {
            for (uint8_t s = 0; s < 9; ++s) if (s != slot) legal_moves.push_back(s);
        } else {
            const auto& nbrs = ORTHO_NEIGHBORS[slot];
            for (uint8_t i = 0; i < nbrs.count; ++i) legal_moves.push_back(nbrs.slots[i]);
        }
    }

    if (!legal_moves.empty() && !targets.empty()) {
        uint8_t best_mv = legal_moves[0];
        int best_d = 99;
        uint8_t best_st = 99;
        for (uint8_t mv : legal_moves) {
            int md = 99;
            for (uint8_t t : targets) {
                int d = helper_dist(active, mv, t);
                if (d < md) md = d;
            }
            uint8_t mst = get_room_state(mask, mv);
            if (md < best_d || (md == best_d && (mst < best_st || (mst == best_st && mv < best_mv)))) {
                best_d = md;
                best_st = mst;
                best_mv = mv;
            }
        }
        return {PlanStepKind::MOVE, best_mv, 0, 0};
    }

    // 9. Fallback
    if (rst == ROOM_CLUTTERED) return {PlanStepKind::TIDY, 0, 0, 0};
    if (!legal_moves.empty()) return {PlanStepKind::MOVE, legal_moves[0], 0, 0};
    return {PlanStepKind::END, 0, 0, 0};
}

PlanStep choose_random_step(const ObservableState& obs, FastRng& rng) noexcept {
    if (obs.phase != Phase::TURN) return {PlanStepKind::END, 0, 0, 0};
    const BoardContext& ctx = *obs.ctx;
    const RuleSet& rs = ctx.ruleset;
    uint8_t active = obs.active_helper;
    uint8_t slot = obs.helper_pos[active];
    uint32_t mask = obs.rooms_mask;
    uint8_t rst = get_room_state(mask, slot);
    uint8_t rz = ctx.room_zones[slot];
    bool z_locked = rs.zone_blocked_lockout && ((mask & ctx.zone_blocked_masks[rz]) != 0u);
    bool has_mate = false;
    for (uint8_t h = 0; h < 4; ++h) {
        if (h != active && obs.helper_pos[h] == slot) { has_mate = true; break; }
    }
    bool has_ap = obs.actions_remaining > 0;
    bool mommy_free = (active == HELPER_MOMMY) && !obs.mommy_free_errand_used;
    int8_t clim = rs.errand_carry_limit;

    SmallVec<PlanStep, 48> steps;
    if (has_ap) {
        if (!(rs.blocked_stops_movement && rst == ROOM_BLOCKED)) {
            if (active == HELPER_MEKIMI) {
                for (uint8_t s = 0; s < 9; ++s) if (s != slot) steps.push_back({PlanStepKind::MOVE, s, 0, 0});
            } else {
                const auto& nbrs = ORTHO_NEIGHBORS[slot];
                for (uint8_t i = 0; i < nbrs.count; ++i) steps.push_back({PlanStepKind::MOVE, nbrs.slots[i], 0, 0});
            }
        }
        if (rst == ROOM_CLUTTERED || (rst == ROOM_BLOCKED && (has_mate || active == HELPER_ABBA))) {
            steps.push_back({PlanStepKind::TIDY, 0, 0, 0});
        }
        if (has_mate && !z_locked && (rst == ROOM_CLEAR || (rst == ROOM_CLUTTERED && obs.helper_pos[HELPER_NAEL] == slot))) {
            for (uint8_t cid : obs.chore_row) {
                if (!CHORE_IS_ERRAND[cid] && CHORE_START_ZONE[cid] == rz) {
                    steps.push_back({PlanStepKind::TEAM, cid, 0, 0});
                }
            }
        }
        if (obs.ready_tool_counts[0] > 0 && has_any_cluttered(mask)) {
            uint8_t clut[9];
            uint8_t nc = 0;
            for (uint8_t s = 0; s < 9; ++s) if (get_room_state(mask, s) == ROOM_CLUTTERED) clut[nc++] = s;
            if (nc == 1) {
                steps.push_back({PlanStepKind::COFFEE, clut[0], 0, 1});
            } else {
                uint8_t i1 = static_cast<uint8_t>(rng.next_below(nc));
                uint8_t i2 = static_cast<uint8_t>(rng.next_below(nc - 1));
                if (i2 >= i1) ++i2;
                steps.push_back({PlanStepKind::COFFEE, clut[i1], clut[i2], 2});
            }
        }
        if (obs.ready_tool_counts[1] > 0) {
            for (uint8_t h = 0; h < 4; ++h) {
                if (h != active && obs.helper_pos[h] != slot) steps.push_back({PlanStepKind::SNACK, h, 0, 0});
            }
        }
        if (obs.ready_tool_counts[2] > 0 && obs.clock_shields_count < obs.clock_remaining) {
            steps.push_back({PlanStepKind::AVIEL, 0, 0, 0});
        }
    } else if (rs.buddy_tidy_free && has_mate && rst != ROOM_CLEAR) {
        if (rst == ROOM_CLUTTERED || rst == ROOM_BLOCKED) {
            steps.push_back({PlanStepKind::TIDY, 0, 0, 0});
        }
    }
    if ((has_ap || mommy_free) && !z_locked && (rst == ROOM_CLEAR || (rst == ROOM_CLUTTERED && active == HELPER_MOMMY))) {
        for (uint8_t cid : obs.carried_errands[active]) {
            if (CHORE_END_ZONE[cid] == static_cast<int8_t>(rz)) steps.push_back({PlanStepKind::DELIVER, cid, 0, 0});
        }
        if (clim < 0 || obs.carried_errands[active].sz < static_cast<uint8_t>(clim)) {
            for (uint8_t cid : obs.chore_row) {
                if (CHORE_IS_ERRAND[cid] && CHORE_START_ZONE[cid] == rz) steps.push_back({PlanStepKind::PICKUP, cid, 0, 0});
            }
        }
    }
    if (steps.empty()) return {PlanStepKind::END, 0, 0, 0};
    return steps[static_cast<uint8_t>(rng.next_below(steps.sz))];
}

bool apply_plan_step_with_telemetry(
    const BoardContext& ctx,
    GameState& s,
    const PlanStep& step,
    GameTelemetry& tel) noexcept {
    uint8_t active = s.active_helper;
    uint8_t slot = s.helper_pos[active];
    uint8_t rst = get_room_state(s.rooms_mask, slot);

    switch (step.kind) {
        case PlanStepKind::MOVE: {
            bool is_tc = (active == HELPER_MEKIMI) && ((ORTHO_NEIGHBOR_MASKS[slot] & (1u << step.arg1)) == 0u);
            if (apply_move(ctx, s, step.arg1)) {
                if (is_tc) ++tel.mekimi_turbo_crawls;
                return true;
            }
            return false;
        }
        case PlanStepKind::TIDY: {
            bool solo = false;
            if (rst == ROOM_BLOCKED && active == HELPER_ABBA) {
                solo = true;
                for (uint8_t h = 0; h < 4; ++h) {
                    if (h != HELPER_ABBA && s.helper_pos[h] == slot) { solo = false; break; }
                }
            }
            if (apply_tidy(ctx, s)) {
                if (solo) ++tel.abba_solo_cleanups;
                return true;
            }
            return false;
        }
        case PlanStepKind::TEAM: {
            bool lt = (rst == ROOM_CLUTTERED && s.helper_pos[HELPER_NAEL] == slot);
            if (apply_team_chore(ctx, s, step.arg1)) {
                if (lt) ++tel.nael_learning_towers;
                return true;
            }
            return false;
        }
        case PlanStepKind::PICKUP: {
            bool mf = (active == HELPER_MOMMY && !s.mommy_free_errand_used);
            bool mc = (active == HELPER_MOMMY && rst == ROOM_CLUTTERED);
            if (apply_pickup_errand(ctx, s, step.arg1)) {
                if (mf) ++tel.mommy_free_errands;
                if (mc) ++tel.mommy_cluttered_errands;
                return true;
            }
            return false;
        }
        case PlanStepKind::DELIVER: {
            bool mf = (active == HELPER_MOMMY && !s.mommy_free_errand_used);
            bool mc = (active == HELPER_MOMMY && rst == ROOM_CLUTTERED);
            if (apply_deliver_errand(ctx, s, step.arg1)) {
                if (mf) ++tel.mommy_free_errands;
                if (mc) ++tel.mommy_cluttered_errands;
                return true;
            }
            return false;
        }
        case PlanStepKind::GIVE:
            return apply_give_errand(ctx, s, step.arg1, step.arg2);
        case PlanStepKind::TAKE:
            return apply_take_errand(ctx, s, step.arg1, step.arg2);
        case PlanStepKind::COFFEE: {
            uint8_t slots[2] = {step.arg1, step.arg2};
            if (apply_ice_coffee(ctx, s, slots, step.count)) {
                ++tel.ice_coffee_uses;
                return true;
            }
            return false;
        }
        case PlanStepKind::SNACK:
            if (apply_snack_summons(ctx, s, step.arg1)) {
                ++tel.snack_summons_uses;
                return true;
            }
            return false;
        case PlanStepKind::AVIEL:
            if (apply_early_prep(ctx, s)) {
                ++tel.aviel_uses;
                return true;
            }
            return false;
        case PlanStepKind::END:
            return apply_end_turn_actions(ctx, s);
    }
    return false;
}

GameTelemetry simulate_game_with_policy(
    const RuleSet& rs,
    uint32_t seed,
    const std::string& policy_name,
    const std::function<PlanStep(const ObservableState&)>& step_fn,
    int max_steps) {
    BoardContext ctx;
    GameState cur;
    create_initial_game_state(rs, seed, ctx, cur);

    GameTelemetry tel{};
    tel.seed = seed;
    tel.difficulty = rs.difficulty;
    tel.ruleset_name = rs.name;
    tel.policy_name = policy_name;
    tel.layout_score = compute_layout_toughness_score(ctx, cur);

    EventTrace tr;
    int guard = 0;
    while (cur.phase != Phase::WON && cur.phase != Phase::LOST && guard < max_steps) {
        ++guard;
        if (cur.phase == Phase::TURN) {
            ObservableState obs = to_observable(ctx, cur);
            PlanStep step = step_fn(obs);
            if (!apply_plan_step_with_telemetry(ctx, cur, step, tel)) {
                if (cur.phase == Phase::TURN) apply_end_turn_actions(ctx, cur);
            }
        } else if (cur.phase == Phase::SUBSTEP) {
            if (cur.substep_kind == SubstepKind::OVERTIME_DECISION) {
                apply_overtime_choice(ctx, cur, false);
            } else if (cur.substep_kind == SubstepKind::BATON_PICK) {
                uint8_t nh = 0;
                for (uint8_t h = 0; h < 4; ++h) {
                    if ((cur.acted_helpers_mask & (1u << h)) == 0) { nh = h; break; }
                }
                apply_baton_pick(ctx, cur, nh);
            } else if (cur.substep_kind == SubstepKind::RUSH_DECISION) {
                apply_rush_choice(ctx, cur, false, nullptr);
            } else {
                cancel_substep(cur);
            }
        } else if (cur.phase == Phase::EVENT_READY) {
            resolve_event_flip(ctx, cur, &tr);
            for (NoteKind nk : tr.note_kinds) {
                if (nk == NoteKind::BARRIER) ++tel.abba_clutter_guards;
            }
        } else if (cur.phase == Phase::EVENT_RESOLVED) {
            advance_after_event(ctx, cur, nullptr);
        } else {
            break;
        }
    }

    uint8_t m_left = static_cast<uint8_t>(
        cur.chore_row.sz + cur.chore_deck.sz +
        cur.carried_errands[0].sz + cur.carried_errands[1].sz +
        cur.carried_errands[2].sz + cur.carried_errands[3].sz);
    tel.won = (cur.phase == Phase::WON);
    tel.phase = cur.phase;
    tel.rounds_played = cur.round_num;
    tel.total_turns = cur.total_turns;
    tel.missions_done = cur.done_chores.sz;
    tel.missions_total = rs.total_chores;
    tel.missions_left = m_left;
    tel.clock_remaining = cur.clock_remaining();
    tel.clock_length = cur.clock_row.sz;
    tel.clock_shields_left = cur.clock_shields.sz;
    tel.loss_category = cur.loss_category;
    tel.reshuffles = cur.reshuffle_count;
    return tel;
}

}  // namespace shabbat
