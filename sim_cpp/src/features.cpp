#include "features.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace shabbat {

void extract_observable_features(
    const ObservableState& obs,
    const TurnCanonState& canon,
    uint64_t legal_mask,
    ObsFeatures& out) noexcept {
    out = ObsFeatures{};

    const BoardContext& ctx = *obs.ctx;
    const RuleSet& rs = ctx.ruleset;
    uint32_t rmask = obs.rooms_mask;
    uint8_t active = obs.active_helper;
    uint8_t aslot = obs.helper_pos[active];
    for (uint8_t sl = 0; sl < 9; ++sl) out.room_zones[sl] = ctx.room_zones[sl];
    out.active_slot = aslot;

    auto ev_probs = obs.next_event_type_probs();

    // Per-zone slowdown probability (exact Bayesian prob of hitting zone on 1 draw)
    float zone_sd_prob[4] = {
        static_cast<float>(ev_probs[EVT_SLOW_KITCHEN] + ev_probs[EVT_DOUBLE_KITCHEN_DOWNSTAIRS] + ev_probs[EVT_TIME_FLIES]),
        static_cast<float>(ev_probs[EVT_SLOW_DOWNSTAIRS] + ev_probs[EVT_DOUBLE_KITCHEN_DOWNSTAIRS]),
        static_cast<float>(ev_probs[EVT_SLOW_TABLE] + ev_probs[EVT_DOUBLE_TABLE_UPSTAIRS]),
        static_cast<float>(ev_probs[EVT_SLOW_UPSTAIRS] + ev_probs[EVT_DOUBLE_TABLE_UPSTAIRS]),
    };

    // Per-zone Cluttered-First target slot, counts, and mission demands
    int8_t first_clut_in_z[4] = {-1, -1, -1, -1};
    int8_t first_clear_in_z[4] = {-1, -1, -1, -1};
    int8_t next_hit_in_z[4] = {-1, -1, -1, -1};
    uint8_t z_clear[4] = {0, 0, 0, 0};
    uint8_t z_clut[4] = {0, 0, 0, 0};
    uint8_t z_blk[4] = {0, 0, 0, 0};
    bool z_locked[4] = {false, false, false, false};

    for (uint8_t z = 0; z < 4; ++z) {
        for (uint8_t i = 0; i < ctx.zone_slot_counts[z]; ++i) {
            uint8_t sl = ctx.zone_slots[z][i];
            uint8_t st = get_room_state(rmask, sl);
            if (st == ROOM_CLEAR) {
                ++z_clear[z];
                if (first_clear_in_z[z] < 0) first_clear_in_z[z] = static_cast<int8_t>(sl);
            } else if (st == ROOM_CLUTTERED) {
                ++z_clut[z];
                if (first_clut_in_z[z] < 0) first_clut_in_z[z] = static_cast<int8_t>(sl);
            } else {
                ++z_blk[z];
            }
        }
        next_hit_in_z[z] = (first_clut_in_z[z] >= 0) ? first_clut_in_z[z] : first_clear_in_z[z];
        z_locked[z] = rs.zone_blocked_lockout && (z_blk[z] > 0);
    }

    uint8_t tc_in_z[4] = {0, 0, 0, 0};
    uint8_t pu_in_z[4] = {0, 0, 0, 0};
    uint8_t active_del_in_z[4] = {0, 0, 0, 0};
    uint8_t any_del_in_z[4] = {0, 0, 0, 0};
    uint8_t carried_ez[4][4]{};
    uint8_t total_carried = 0;

    for (uint8_t cid : obs.chore_row) {
        if (CHORE_IS_ERRAND[cid]) ++pu_in_z[CHORE_START_ZONE[cid]];
        else ++tc_in_z[CHORE_START_ZONE[cid]];
    }
    for (uint8_t h = 0; h < 4; ++h) {
        for (uint8_t cid : obs.carried_errands[h]) {
            uint8_t ez = static_cast<uint8_t>(CHORE_END_ZONE[cid]);
            ++carried_ez[h][ez];
            ++any_del_in_z[ez];
            if (h == active) ++active_del_in_z[ez];
            ++total_carried;
        }
    }

    int8_t ic_s1 = (obs.phase == Phase::SUBSTEP && obs.substep_kind == SubstepKind::ICE_COFFEE_PICK &&
                    obs.substep_selected_slots.sz > 0)
        ? static_cast<int8_t>(obs.substep_selected_slots[0])
        : -1;

    // -----------------------------------------------------------------------
    // 1. Per-Slot Equivariant Features: slot_x[9][32]
    // -----------------------------------------------------------------------
    for (uint8_t sl = 0; sl < 9; ++sl) {
        float* f = out.slot_x[sl];
        uint8_t st = get_room_state(rmask, sl);
        uint8_t z = ctx.room_zones[sl];
        int k = 0;

        // Room state one-hot (3)
        f[k++] = (st == ROOM_CLEAR) ? 1.0f : 0.0f;
        f[k++] = (st == ROOM_CLUTTERED) ? 1.0f : 0.0f;
        f[k++] = (st == ROOM_BLOCKED) ? 1.0f : 0.0f;

        // Zone one-hot (4)
        f[k++] = (z == 0) ? 1.0f : 0.0f;
        f[k++] = (z == 1) ? 1.0f : 0.0f;
        f[k++] = (z == 2) ? 1.0f : 0.0f;
        f[k++] = (z == 3) ? 1.0f : 0.0f;

        // Board topology (3)
        f[k++] = (sl == 4) ? 1.0f : 0.0f;
        f[k++] = (sl == 0 || sl == 2 || sl == 6 || sl == 8) ? 1.0f : 0.0f;
        f[k++] = static_cast<float>(ORTHO_NEIGHBORS[sl].count) * 0.25f;

        // Helpers standing here (6)
        uint8_t hcnt = 0;
        for (uint8_t h = 0; h < 4; ++h) {
            bool here = (obs.helper_pos[h] == sl);
            f[k++] = here ? 1.0f : 0.0f;
            if (here) ++hcnt;
        }
        f[k++] = static_cast<float>(hcnt) * 0.25f;
        f[k++] = (aslot == sl) ? 1.0f : 0.0f;

        // Relative to active helper (3)
        uint8_t d_act = helper_dist(active, aslot, sl);
        f[k++] = static_cast<float>(d_act) * 0.25f;
        f[k++] = ((legal_mask & (1ULL << (ACT_MOVE_BASE + sl))) != 0) ? 1.0f : 0.0f;
        f[k++] = ((ORTHO_NEIGHBOR_MASKS[aslot] & (1u << sl)) != 0) ? 1.0f : 0.0f;

        // Cluttered-First next-hit semantics (6)
        bool is_fc = (first_clut_in_z[z] == static_cast<int8_t>(sl));
        bool is_fcl = (first_clear_in_z[z] == static_cast<int8_t>(sl));
        bool is_nh = (next_hit_in_z[z] == static_cast<int8_t>(sl));
        bool abba_guard = is_nh && (st == ROOM_CLUTTERED) && (obs.helper_pos[HELPER_ABBA] == sl);
        bool will_block = is_nh && (st == ROOM_CLUTTERED) && (obs.helper_pos[HELPER_ABBA] != sl);
        f[k++] = is_fc ? 1.0f : 0.0f;
        f[k++] = is_fcl ? 1.0f : 0.0f;
        f[k++] = is_nh ? 1.0f : 0.0f;
        f[k++] = abba_guard ? 1.0f : 0.0f;
        f[k++] = will_block ? 1.0f : 0.0f;
        f[k++] = zone_sd_prob[z];

        // Mission relevance at this slot's zone (5)
        f[k++] = static_cast<float>(tc_in_z[z]) * 0.333333f;
        f[k++] = static_cast<float>(pu_in_z[z]) * 0.333333f;
        f[k++] = static_cast<float>(active_del_in_z[z]) * 0.333333f;
        f[k++] = static_cast<float>(any_del_in_z[z]) * 0.25f;
        f[k++] = z_locked[z] ? 1.0f : 0.0f;

        // Ice Coffee substep context (2) -> total = 32!
        f[k++] = (ic_s1 == static_cast<int8_t>(sl)) ? 1.0f : 0.0f;
        f[k++] = ((legal_mask & (1ULL << (ACT_IC_PICK_BASE + sl))) != 0) ? 1.0f : 0.0f;
    }

    // -----------------------------------------------------------------------
    // 2. Global Observable Features: glob_x[96]
    // -----------------------------------------------------------------------
    float* g = out.glob_x;
    int gi = 0;

    // Active helper & turn context (10)
    for (uint8_t h = 0; h < 4; ++h) g[gi++] = (active == h) ? 1.0f : 0.0f;
    g[gi++] = static_cast<float>(obs.turn_in_round) * 0.25f;
    g[gi++] = static_cast<float>(5 - obs.turn_in_round) * 0.25f;
    g[gi++] = static_cast<float>(obs.actions_remaining) * 0.5f;
    g[gi++] = (active == HELPER_MOMMY && !obs.mommy_free_errand_used) ? 1.0f : 0.0f;
    g[gi++] = (obs.phase == Phase::SUBSTEP) ? 1.0f : 0.0f;
    g[gi++] = canon.aviel_locked ? 1.0f : 0.0f;

    // Clock & Friday Crunch (SEPARATE clock_remaining & clock_shields!) (8)
    uint8_t m_left = static_cast<uint8_t>(obs.chore_row.sz + obs.chore_deck_count + total_carried);
    uint8_t eff_clock = static_cast<uint8_t>(obs.clock_remaining + obs.clock_shields_count);
    bool in_crunch = (rs.event_draw_on_clock_remaining >= 0) &&
                     (obs.clock_remaining <= static_cast<uint8_t>(rs.event_draw_on_clock_remaining)) &&
                     !(rs.calm_cleanup && m_left == 0);
    int clock_to_crunch = (rs.event_draw_on_clock_remaining >= 0)
        ? std::max(0, static_cast<int>(obs.clock_remaining) - static_cast<int>(rs.event_draw_on_clock_remaining))
        : 6;
    bool mekimi_extra = rs.extra_event_on_mekimi_turn && (active == HELPER_MEKIMI);
    float expected_ev = (in_crunch || mekimi_extra) ? 2.0f : 1.0f;
    if (rs.one_more_thing && obs.overtime_used) expected_ev += 1.0f;

    g[gi++] = static_cast<float>(obs.clock_remaining) * 0.1f;
    g[gi++] = static_cast<float>(obs.clock_shields_count) * 0.333333f;
    g[gi++] = static_cast<float>(eff_clock) * 0.1f;
    g[gi++] = (obs.clock_remaining <= 1) ? 1.0f : 0.0f;
    g[gi++] = (obs.clock_remaining <= 2) ? 1.0f : 0.0f;
    g[gi++] = in_crunch ? 1.0f : 0.0f;
    g[gi++] = std::min(1.0f, static_cast<float>(clock_to_crunch) / 6.0f);
    g[gi++] = expected_ev * 0.5f;

    // Absolute Mission Progress (no curriculum/Hard covariate shift!) (6)
    float pace = static_cast<float>(m_left) / static_cast<float>(std::max<uint8_t>(1, eff_clock));
    g[gi++] = static_cast<float>(m_left) / 18.0f;
    g[gi++] = static_cast<float>(obs.chore_deck_count) / 14.0f;
    g[gi++] = static_cast<float>(obs.chore_row.sz) * 0.25f;
    g[gi++] = static_cast<float>(total_carried) * 0.125f;
    g[gi++] = std::min(1.0f, pace * 0.2f);
    g[gi++] = (obs.chore_deck_count == 0) ? 1.0f : 0.0f;

    // Board Health & Rule Pressure (8)
    uint8_t blk_cnt = count_blocked_rooms(rmask);
    uint8_t clut_cnt = count_cluttered_rooms(rmask);
    float blk_vs_tax = (rs.end_of_round_blocked_tax_threshold >= 0)
        ? std::clamp(static_cast<float>(static_cast<int>(blk_cnt) - static_cast<int>(rs.end_of_round_blocked_tax_threshold)) * 0.25f, -1.0f, 1.0f)
        : 0.0f;
    g[gi++] = static_cast<float>(blk_cnt) / 9.0f;
    g[gi++] = static_cast<float>(clut_cnt) / 9.0f;
    g[gi++] = (blk_cnt >= 2) ? 1.0f : 0.0f;
    g[gi++] = (blk_cnt >= 3) ? 1.0f : 0.0f;
    g[gi++] = blk_vs_tax;
    g[gi++] = (rs.end_of_round_blocked_tax_threshold >= 0) ? 1.0f : 0.0f;
    g[gi++] = rs.zone_blocked_lockout ? 1.0f : 0.0f;
    g[gi++] = (rs.clean_house_to_win != CleanHouseWin::NONE) ? 1.0f : 0.0f;

    // Tools: Ready + Discarded (6)
    g[gi++] = static_cast<float>(obs.ready_tool_counts[0]) * 0.25f;
    g[gi++] = static_cast<float>(obs.ready_tool_counts[1]) * 0.333333f;
    g[gi++] = static_cast<float>(obs.ready_tool_counts[2]) * 0.333333f;
    g[gi++] = static_cast<float>(obs.discarded_tool_counts[0]) * 0.25f;
    g[gi++] = static_cast<float>(obs.discarded_tool_counts[1]) * 0.333333f;
    g[gi++] = static_cast<float>(obs.discarded_tool_counts[2]) * 0.333333f;

    // Bayesian Event Deck (16)
    float p_tf = static_cast<float>(ev_probs[EVT_TIME_FLIES]);
    float p_tf_turn = (expected_ev > 1.5f && obs.event_deck_count > 1 && obs.top_event_type < 0)
        ? std::min(1.0f, p_tf * 2.0f)
        : p_tf;
    g[gi++] = static_cast<float>(obs.event_deck_count) / 22.0f;
    g[gi++] = (obs.reshuffle_count > 0) ? 1.0f : 0.0f;
    g[gi++] = (obs.event_deck_count <= 2) ? 1.0f : 0.0f;
    g[gi++] = obs.time_flies_in_deck ? 1.0f : 0.0f;
    g[gi++] = p_tf_turn;
    g[gi++] = (obs.top_event_type >= 0) ? 1.0f : 0.0f;
    for (int et = 0; et < NUM_EVENT_TYPES; ++et) {
        g[gi++] = static_cast<float>(ev_probs[et]);
    }

    // Per-Zone Geometry & Rendezvous Summary (4 * 6 = 24)
    for (uint8_t z = 0; z < 4; ++z) {
        g[gi++] = static_cast<float>(z_clear[z]) * 0.333333f;
        g[gi++] = static_cast<float>(z_clut[z]) * 0.333333f;
        g[gi++] = static_cast<float>(z_blk[z]) * 0.333333f;
        g[gi++] = z_locked[z] ? 1.0f : 0.0f;

        // Min distance of active helper to any usable (non-Blocked, or Clear) room in zone
        int min_1 = 5;
        int min_2 = 8;
        for (uint8_t i = 0; i < ctx.zone_slot_counts[z]; ++i) {
            uint8_t sl = ctx.zone_slots[z][i];
            uint8_t st = get_room_state(rmask, sl);
            if (st == ROOM_BLOCKED) continue;
            int da = helper_dist(active, aslot, sl);
            int tidy_pen = (st == ROOM_CLUTTERED && active != HELPER_MOMMY) ? 1 : 0;
            if (da + tidy_pen < min_1) min_1 = da + tidy_pen;

            // Min 2-helper rendezvous distance to slot `sl` (respects Nael Cluttered boost!)
            int d_all[4];
            for (uint8_t h = 0; h < 4; ++h) d_all[h] = helper_dist(h, obs.helper_pos[h], sl);
            for (uint8_t h1 = 0; h1 < 4; ++h1) {
                for (uint8_t h2 = h1 + 1; h2 < 4; ++h2) {
                    int pen = (st == ROOM_CLUTTERED && h1 != HELPER_NAEL && h2 != HELPER_NAEL) ? 1 : 0;
                    int sum = d_all[h1] + d_all[h2] + pen;
                    if (sum < min_2) min_2 = sum;
                }
            }
        }
        g[gi++] = static_cast<float>(std::min(min_1, 5)) * 0.2f;
        g[gi++] = static_cast<float>(std::min(min_2, 8)) * 0.125f;
    }

    // Per-Helper Carried Destination Counts (4 * 4 = 16)
    for (uint8_t h = 0; h < 4; ++h) {
        for (uint8_t ez = 0; ez < 4; ++ez) {
            g[gi++] = static_cast<float>(carried_ez[h][ez]) * 0.333333f;
        }
    }

    // Final 2 global features -> 96
    bool prio_in_row = (obs.priority_chore_id >= 0 && obs.chore_row.contains(static_cast<uint8_t>(obs.priority_chore_id)));
    g[gi++] = prio_in_row ? 1.0f : 0.0f;
    g[gi++] = (obs.chore_deck_count == 0 && m_left <= 3) ? 1.0f : 0.0f;

    // Wave 5 observable overlays (written ONLY into unused rule-flag slots when corresponding
    // Wave 5 flag is active; zero collision with Tools/Events, leaves Wave 4 bit-for-bit identical!)
    if (rs.one_more_thing) {
        g[29] = obs.overtime_used ? 1.0f : 0.0f;
        g[30] = (obs.phase == Phase::SUBSTEP && obs.substep_kind == SubstepKind::OVERTIME_DECISION) ? 1.0f : 0.0f;
    } else if (rs.baton_pass) {
        for (uint8_t h = 0; h < 4; ++h) g[57 + h * 6] = (obs.acted_helpers_mask & (1u << h)) ? 1.0f : 0.0f;
        g[94] = (obs.phase == Phase::SUBSTEP && obs.substep_kind == SubstepKind::BATON_PICK) ? 1.0f : 0.0f;
    } else if (rs.rush_hour_surge) {
        g[29] = (obs.clock_flipped_count < 2) ? 1.0f : 0.0f;
        g[30] = (obs.clock_flipped_count < 4) ? 1.0f : 0.0f;
        g[31] = static_cast<float>(obs.surge_layer_sz[0]) / 22.0f;
        g[94] = (obs.clock_flipped_count == 1 || obs.clock_flipped_count == 3) ? 1.0f : 0.0f;
    } else if (rs.double_or_nothing) {
        for (uint8_t z = 0; z < 4; ++z) g[57 + z * 6] = (obs.rush_zone_mask & (1u << z)) ? 1.0f : 0.0f;
        g[29] = obs.in_rush ? 1.0f : 0.0f;
        g[94] = (obs.phase == Phase::SUBSTEP && obs.substep_kind == SubstepKind::RUSH_DECISION) ? 1.0f : 0.0f;
    }

    // Active-room direct observable context (16) -> exact total = 112!
    uint8_t ast = get_room_state(rmask, aslot);
    uint8_t az = ctx.room_zones[aslot];
    g[gi++] = (ast == ROOM_CLEAR) ? 1.0f : 0.0f;
    g[gi++] = (ast == ROOM_CLUTTERED) ? 1.0f : 0.0f;
    g[gi++] = (ast == ROOM_BLOCKED) ? 1.0f : 0.0f;
    for (uint8_t z = 0; z < 4; ++z) {
        g[gi++] = (az == z) ? 1.0f : 0.0f;
    }
    for (uint8_t h = 0; h < 4; ++h) {
        g[gi++] = (h != active && obs.helper_pos[h] == aslot) ? 1.0f : 0.0f;
    }
    g[gi++] = (tc_in_z[az] > 0) ? 1.0f : 0.0f;
    uint8_t errand_ez_here = 0;
    for (uint8_t cid : obs.chore_row) {
        if (CHORE_IS_ERRAND[cid] && CHORE_START_ZONE[cid] == az) {
            errand_ez_here |= static_cast<uint8_t>(1u << CHORE_END_ZONE[cid]);
        }
    }
    for (uint8_t ez = 0; ez < 4; ++ez) {
        g[gi++] = (errand_ez_here & (1u << ez)) ? 1.0f : 0.0f;
    }

    // -----------------------------------------------------------------------
    // 3. Exact Zero-Cheating Card-Counting & Relay/Tempo Features (32) -> 144!
    // -----------------------------------------------------------------------
    // 112..118: exact remaining slowdown counts in current Event Deck cycle
    for (int i = 0; i < 4; ++i) {
        g[gi++] = static_cast<float>(obs.remaining_slowdown_counts[i]) * 0.25f;
    }
    for (int i = 4; i < 7; ++i) {
        g[gi++] = static_cast<float>(obs.remaining_slowdown_counts[i]);
    }
    // 119..121: known tools in Event Deck
    g[gi++] = static_cast<float>(obs.known_tools_in_deck[0]) * 0.25f;
    g[gi++] = static_cast<float>(obs.known_tools_in_deck[1]) * 0.333333f;
    g[gi++] = static_cast<float>(obs.known_tools_in_deck[2]) * 0.333333f;
    // 122: unknown tool count in Event Deck
    g[gi++] = static_cast<float>(obs.unknown_tool_count_in_deck) * 0.25f;
    // 123..125: unseen tool pool counts (from ever_revealed_tool_mask only!)
    auto unseen_tp = obs.unseen_tool_pool_counts();
    g[gi++] = static_cast<float>(unseen_tp[0]) * 0.25f;
    g[gi++] = static_cast<float>(unseen_tp[1]) * 0.333333f;
    g[gi++] = static_cast<float>(unseen_tp[2]) * 0.333333f;
    // 126..127: discard pile size & tool ratio for next reshuffle
    g[gi++] = static_cast<float>(obs.event_discard.sz) / 22.0f;
    int disc_tools = obs.discarded_tool_counts[0] + obs.discarded_tool_counts[1] + obs.discarded_tool_counts[2];
    g[gi++] = (obs.event_discard.sz > 0)
        ? (static_cast<float>(disc_tools) / static_cast<float>(obs.event_discard.sz))
        : 0.0f;

    // 128..135: exact expected unseen Mission Deck zone demand (zero-cheating: uses seen_mission_mask only!)
    uint8_t unseen_tc[4]{}, unseen_err[4]{};
    int total_unseen_m = 0;
    for (uint8_t c = 0; c < 18; ++c) {
        if (obs.seen_mission_mask & (1u << c)) continue;
        ++total_unseen_m;
        if (CHORE_IS_ERRAND[c]) ++unseen_err[CHORE_START_ZONE[c]];
        else ++unseen_tc[CHORE_START_ZONE[c]];
    }
    float m_scale = (total_unseen_m > 0)
        ? (static_cast<float>(obs.chore_deck_count) / static_cast<float>(total_unseen_m)) * 0.25f
        : 0.0f;
    for (uint8_t z = 0; z < 4; ++z) g[gi++] = static_cast<float>(unseen_tc[z]) * m_scale;
    for (uint8_t z = 0; z < 4; ++z) g[gi++] = static_cast<float>(unseen_err[z]) * m_scale;

    // 136..143: explicit multi-helper tempo & relay features (8)
    int per_h = (rs.final_sprint_boost && obs.clock_remaining <= 1) ? 3 : 2;
    int actions_left_round = static_cast<int>(obs.actions_remaining) + static_cast<int>(4 - obs.turn_in_round) * per_h;
    g[gi++] = static_cast<float>(actions_left_round) * 0.125f;
    g[gi++] = (obs.turn_in_round <= 3) ? 1.0f : 0.0f;  // Mommy turn still ahead (or now)
    g[gi++] = (obs.turn_in_round <= 4) ? 1.0f : 0.0f;  // Mekimi turn still ahead (or now)
    g[gi++] = (get_room_state(rmask, obs.helper_pos[HELPER_ABBA]) == ROOM_CLUTTERED) ? 1.0f : 0.0f;

    // 140: can active helper deliver a carried errand this turn?
    bool can_del_now = false;
    int eff_ap = static_cast<int>(obs.actions_remaining) + ((active == HELPER_MOMMY && !obs.mommy_free_errand_used) ? 1 : 0);
    for (uint8_t cid : obs.carried_errands[active]) {
        uint8_t ez = static_cast<uint8_t>(CHORE_END_ZONE[cid]);
        for (uint8_t i = 0; i < ctx.zone_slot_counts[ez]; ++i) {
            uint8_t sl = ctx.zone_slots[ez][i];
            uint8_t st = get_room_state(rmask, sl);
            if (st == ROOM_BLOCKED) continue;
            int cost = helper_dist(active, aslot, sl) + ((st == ROOM_CLUTTERED && active != HELPER_MOMMY) ? 1 : 0) + 1;
            if (cost <= eff_ap) { can_del_now = true; break; }
        }
        if (can_del_now) break;
    }
    g[gi++] = can_del_now ? 1.0f : 0.0f;

    // 141: best 2-helper handoff relay distance across all carried errands
    int best_relay = 6;
    for (uint8_t h = 0; h < 4; ++h) {
        if (obs.carried_errands[h].empty()) continue;
        for (uint8_t cid : obs.carried_errands[h]) {
            uint8_t ez = static_cast<uint8_t>(CHORE_END_ZONE[cid]);
            for (uint8_t m = 0; m < 4; ++m) {
                if (m == h) continue;
                int meet = std::min(
                    helper_dist(h, obs.helper_pos[h], obs.helper_pos[m]),
                    helper_dist(m, obs.helper_pos[m], obs.helper_pos[h]));
                int best_dest = 5;
                for (uint8_t i = 0; i < ctx.zone_slot_counts[ez]; ++i) {
                    uint8_t sl = ctx.zone_slots[ez][i];
                    if (get_room_state(rmask, sl) == ROOM_BLOCKED) continue;
                    int d = helper_dist(m, obs.helper_pos[m], sl);
                    if (d < best_dest) best_dest = d;
                }
                int tot = meet + best_dest;
                if (tot < best_relay) best_relay = tot;
            }
        }
    }
    g[gi++] = static_cast<float>(std::min(best_relay, 6)) / 6.0f;

    // 142..143: explicit target mission count & clock length (for multi-preset curriculum)
    g[gi++] = static_cast<float>(rs.total_chores) / 18.0f;
    g[gi++] = static_cast<float>(rs.clock_length) / 7.0f;

    if constexpr (MAZ2_SPARE_GLOB >= 2) {
        g[GLOB_BASE_DIM + 0] = rs.final_sprint_boost ? 1.0f : 0.0f;
        g[GLOB_BASE_DIM + 1] = rs.buddy_tidy_free ? 1.0f : 0.0f;
    }
    if constexpr (MAZ2_SPARE_GLOB >= 4) {
        g[GLOB_BASE_DIM + 2] = (rs.clean_house_to_win == CleanHouseWin::MAX_2_BLOCKED) ? 1.0f : 0.0f;
        g[GLOB_BASE_DIM + 3] = rs.calm_cleanup ? 1.0f : 0.0f;
    }
}

float gen0_universal_progress_eval(const ObservableState& obs) noexcept {
    if (obs.phase == Phase::WON) return 1.0f;
    if (obs.phase == Phase::LOST) return 0.0f;
    const BoardContext& ctx = *obs.ctx;
    const RuleSet& rs = ctx.ruleset;
    uint8_t carried = static_cast<uint8_t>(
        obs.carried_errands[0].sz + obs.carried_errands[1].sz +
        obs.carried_errands[2].sz + obs.carried_errands[3].sz);
    float total = static_cast<float>(std::max<uint8_t>(1, rs.total_chores));
    float done_frac = (static_cast<float>(obs.done_chores.sz) + 0.35f * static_cast<float>(carried)) / total;
    float blk_pen = 0.03f * static_cast<float>(count_blocked_rooms(obs.rooms_mask));
    float clut_pen = 0.008f * static_cast<float>(count_cluttered_rooms(obs.rooms_mask));
    float clock_bonus = 0.04f * static_cast<float>(obs.clock_remaining + obs.clock_shields_count) / 10.0f;
    float tool_bonus = 0.010f * static_cast<float>(
        obs.ready_tool_counts[0] + obs.ready_tool_counts[1] + obs.ready_tool_counts[2]);

    // Universal distance tie-breaker toward active missions (strictly Gen-0 bootstrap only!)
    uint8_t row_start_mask = 0;
    for (uint8_t cid : obs.chore_row) {
        row_start_mask |= static_cast<uint8_t>(1u << CHORE_START_ZONE[cid]);
    }
    int sum_d = 0;
    for (uint8_t h = 0; h < 4; ++h) {
        uint8_t target_mask = 0;
        for (uint8_t cid : obs.carried_errands[h]) {
            target_mask |= static_cast<uint8_t>(1u << CHORE_END_ZONE[cid]);
        }
        if (target_mask == 0) target_mask = row_start_mask;
        if (target_mask == 0) continue;
        int best_d = 4;
        for (uint8_t sl = 0; sl < 9; ++sl) {
            if (get_room_state(obs.rooms_mask, sl) == ROOM_BLOCKED) continue;
            if ((target_mask & (1u << ctx.room_zones[sl])) == 0) continue;
            int d = helper_dist(h, obs.helper_pos[h], sl);
            if (d < best_d) best_d = d;
        }
        sum_d += best_d;
    }
    float dist_bonus = 0.015f * (16.0f - static_cast<float>(sum_d)) / 16.0f;

    float v = 0.10f + 0.80f * done_frac - blk_pen - clut_pen + clock_bonus + tool_bonus + dist_bonus;
    return std::clamp(v, 0.02f, 0.95f);
}

}  // namespace shabbat
