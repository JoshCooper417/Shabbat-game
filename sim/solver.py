"""General engine-driven cooperative planners for Preparing for Shabbat.

Every planner consumes strictly leak-free `ObservableState` (ZERO hidden deck
or boxed-card peeking) and plans directly through `FastState` / `sim/engine.py`,
automatically adapting to any House Rule in `RuleSet` with zero one-off hacks.

Policies:
- RandomLegalPolicy: seeded uniform random legal play
- CasualPolicy: simple 1-step local greedy family heuristic
- MixedFamilyPolicy: Abba & Mommy via SmartCoopPlanner; Nael & Mekimi via CasualPolicy
- SmartCoopPlanner: deduplicated 2-action turn expansion + 2-stage exact analytical
  Event/EOR lookahead + logistic joint 4-Helper value function V(s) = sigma((B-H)/tau)
- DeepISMCTSPlanner: non-peeking Bayesian determinization + diverse root pool +
  CRN Sequential Halving ((12,4)->(4,8)->(2,16), 28 rollouts for finalists) +
  Depth-1 SO-ISMCTS UCB1 with Stage-1 1-Event lookahead ObservableState rollouts
"""

from __future__ import annotations

import itertools
import math
import random
from dataclasses import dataclass
from typing import Any, Protocol

from sim.cards import (
    CHORE_DECK,
    CHORE_END_ZONE,
    CHORE_IS_ERRAND,
    CHORE_START_ZONE,
    CLOCK_DECK,
    EVENT_CARD_TYPE,
    EVT_DOUBLE_KITCHEN_DOWNSTAIRS,
    EVT_DOUBLE_TABLE_UPSTAIRS,
    EVT_SLOW_DOWNSTAIRS,
    EVT_SLOW_KITCHEN,
    EVT_SLOW_TABLE,
    EVT_SLOW_UPSTAIRS,
    EVT_TIME_FLIES,
    EVT_TOOL_EARLY_PREP,
    EVT_TOOL_ICE_COFFEE,
    EVT_TOOL_SNACK_SUMMONS,
    HELPER_ABBA,
    HELPER_MEKIMI,
    HELPER_MOMMY,
    HELPER_NAEL,
    HELPER_NAMES,
    MANHATTAN_DIST,
    ORTHO_NEIGHBORS,
    ROOM_BLOCKED,
    ROOM_CLEAR,
    ROOM_CLUTTERED,
    ROOM_DECK,
    SEAT_ORDER,
    SHABBAT_BEGINS_CLOCK_IDX,
    SLOW_DOWN_DECK,
    TIME_FLIES_EVENT_CARD,
    TIME_FLIES_SLOW_IDX,
    TOOL_DECK,
    TOOL_EARLY_PREP,
    TOOL_ICE_COFFEE,
    TOOL_KIND_BY_IDX,
    TOOL_SNACK_SUMMONS,
    ZONE_SHORT_NAMES,
)
from sim.engine import (
    BLOCKED_BITS_MASK,
    CLUTTERED_BITS_MASK,
    BoardLayout,
    FastState,
    GameState,
    ObservableState,
    apply_action,
    apply_advance_turn,
    apply_end_turn_actions,
    apply_event_flip,
    apply_ice_coffee,
    apply_move,
    apply_snack_summons,
    fast_apply_advance_turn,
    fast_apply_deliver_errand,
    fast_apply_early_prep,
    fast_apply_end_turn,
    fast_apply_event_type,
    fast_apply_handoff,
    fast_apply_ice_coffee,
    fast_apply_move,
    fast_apply_pickup_errand,
    fast_apply_snack_summons,
    fast_apply_team_chore,
    fast_apply_tidy,
    fast_apply_zone_hit_mask,
    fast_from_observable,
    fast_get_turn_event_draw_count,
    fast_legal_moves,
    get_room_state,
    to_observable,
)

# ---------------------------------------------------------------------------
# Compact Canonical PlanStep Representation
# ---------------------------------------------------------------------------

PlanStep = tuple[Any, ...]

# Category bitmasks for diverse root candidate selection (DeepISMCTSPlanner)
CAT_MISSION = 1 << 0
CAT_TIDY = 1 << 1
CAT_PURE_MOVE = 1 << 2
CAT_HOLD_TOOLS = 1 << 3
CAT_USE_COFFEE = 1 << 4
CAT_USE_SNACK = 1 << 5
CAT_USE_AVIEL = 1 << 6


# ---------------------------------------------------------------------------
# Precomputed O(1) Distance & 1-Handoff RELAY_DIST Table (2,916 ints!)
#   RELAY_DIST[h1_is_mekimi][h2_is_mekimi][pos1][pos2][dest_slot]
#   = min_{m in 0..8} (dist(h1, pos1, m) + dist(h2, pos2, m) + dist(h2, m, dest_slot))
# ---------------------------------------------------------------------------


def _build_helper_dist() -> tuple[tuple[tuple[int, ...], ...], ...]:
    normal = MANHATTAN_DIST
    mekimi = tuple(tuple(0 if a == b else 1 for b in range(9)) for a in range(9))
    return (normal, normal, normal, mekimi)


HELPER_DIST: tuple[tuple[tuple[int, ...], ...], ...] = _build_helper_dist()
_MEKIMI_MOVES: tuple[tuple[int, ...], ...] = tuple(
    tuple(t for t in range(9) if t != s) for s in range(9)
)


def _build_relay_dist() -> tuple[int, ...]:
    """Flat 2,916-int table indexed by (((h1_mek*2 + h2_mek)*9 + p1)*9 + p2)*9 + dest."""
    d_modes = (
        MANHATTAN_DIST,
        tuple(tuple(0 if a == b else 1 for b in range(9)) for a in range(9)),
    )
    out = [0] * (2 * 2 * 9 * 9 * 9)
    idx = 0
    for m1 in range(2):
        d1 = d_modes[m1]
        for m2 in range(2):
            d2 = d_modes[m2]
            for p1 in range(9):
                d1p1 = d1[p1]
                for p2 in range(9):
                    d2p2 = d2[p2]
                    for dest in range(9):
                        best = 99
                        for meet in range(9):
                            c = d1p1[meet] + d2p2[meet] + d2[meet][dest]
                            if c < best:
                                best = c
                        out[idx] = best
                        idx += 1
    return tuple(out)


RELAY_DIST: tuple[int, ...] = _build_relay_dist()
assert len(RELAY_DIST) == 2916

# Precomputed chore zone masks & types for fast Bayesian unseen Mission pricing
_CHORE_ZONE_BITS: tuple[int, int, int, int] = tuple(
    sum((1 << c.idx) for c in CHORE_DECK if c.zone == z or c.end_zone == z)
    for z in range(4)
)
_ALL_CHORES_MASK = (1 << 18) - 1
_TEAM_CHORES_MASK = sum(1 << c.idx for c in CHORE_DECK if not CHORE_IS_ERRAND[c.idx])
_ERRAND_CHORES_MASK = sum(1 << c.idx for c in CHORE_DECK if CHORE_IS_ERRAND[c.idx])
_ZONE_TEAM_MASKS: tuple[int, int, int, int] = tuple(
    sum(1 << c.idx for c in CHORE_DECK if not CHORE_IS_ERRAND[c.idx] and c.zone == z)
    for z in range(4)
)
_ZONE_ERRAND_START_MASKS: tuple[int, int, int, int] = tuple(
    sum(1 << c.idx for c in CHORE_DECK if CHORE_IS_ERRAND[c.idx] and c.zone == z)
    for z in range(4)
)


# ---------------------------------------------------------------------------
# Executing PlanSteps on Real GameState & Formatting
# ---------------------------------------------------------------------------


def apply_plan_step(state: GameState, step: PlanStep) -> GameState:
    """Execute one canonical PlanStep on real GameState (strictly through engine reducers)."""
    kind = step[0]
    if kind == "MOVE":
        return apply_move(state, step[1])
    if kind == "TIDY":
        slot = state.helper_pos[state.active_helper]
        rst = get_room_state(state.rooms_mask, slot)
        aid = "TIDY_CLUTTERED" if rst == ROOM_CLUTTERED else "TIDY_BLOCKED"
        return apply_action(state, aid)
    if kind == "TEAM":
        return apply_action(state, f"TEAM_{CHORE_DECK[step[1]].id}")
    if kind == "PICKUP":
        return apply_action(state, f"PICKUP_{CHORE_DECK[step[1]].id}")
    if kind == "DELIVER":
        return apply_action(state, f"DELIVER_{CHORE_DECK[step[1]].id}")
    if kind == "GIVE":
        return apply_action(state, f"GIVE_{CHORE_DECK[step[1]].id}_TO_{SEAT_ORDER[step[2]]}")
    if kind == "TAKE":
        return apply_action(state, f"TAKE_{CHORE_DECK[step[1]].id}_FROM_{SEAT_ORDER[step[2]]}")
    if kind == "COFFEE":
        return apply_ice_coffee(state, step[1])
    if kind == "SNACK":
        return apply_snack_summons(state, step[1])
    if kind == "AVIEL":
        for tid in state.ready_tools:
            if TOOL_KIND_BY_IDX[tid] == TOOL_EARLY_PREP:
                return apply_action(state, f"USE_{TOOL_DECK[tid].id}")
        return state
    if kind == "END":
        return apply_end_turn_actions(state)
    raise ValueError(f"Unknown PlanStep kind: {step}")


def format_plan_step(obs: ObservableState, step: PlanStep) -> str:
    """Concise human-readable description of a PlanStep."""
    kind = step[0]
    if kind == "MOVE":
        s = step[1]
        rname = ROOM_DECK[obs.layout.room_ids[s]].name
        return f"Move->[{s}] {rname}"
    if kind == "TIDY":
        s = obs.helper_pos[obs.active_helper]
        rst = get_room_state(obs.rooms_mask, s)
        verb = "Unblock" if rst == ROOM_BLOCKED else "Tidy"
        return f"{verb} [{s}] {ROOM_DECK[obs.layout.room_ids[s]].name}"
    if kind == "TEAM":
        c = CHORE_DECK[step[1]]
        return f"Team {c.id} ({c.title})"
    if kind == "PICKUP":
        c = CHORE_DECK[step[1]]
        return f"PickUp {c.id} ({ZONE_SHORT_NAMES[c.zone]}->{ZONE_SHORT_NAMES[c.end_zone]})"  # type: ignore[index]
    if kind == "DELIVER":
        c = CHORE_DECK[step[1]]
        return f"Deliver {c.id} ({c.title})"
    if kind == "GIVE":
        return f"Give {CHORE_DECK[step[1]].id}->{HELPER_NAMES[step[2]]}"
    if kind == "TAKE":
        return f"Take {CHORE_DECK[step[1]].id}<-{HELPER_NAMES[step[2]]}"
    if kind == "COFFEE":
        sl = ",".join(f"[{s}]{ROOM_DECK[obs.layout.room_ids[s]].name}" for s in step[1])
        return f"IceCoffee({sl})"
    if kind == "SNACK":
        return f"SnackSummons({HELPER_NAMES[step[1]]})"
    if kind == "AVIEL":
        return "CousinAviel(+1 Shield)"
    if kind == "END":
        return "EndTurn"
    return str(step)


def format_plan(obs: ObservableState, steps: tuple[PlanStep, ...]) -> str:
    cur_slot = obs.helper_pos[obs.active_helper]
    parts: list[str] = []
    for st in steps:
        if st[0] == "MOVE":
            cur_slot = st[1]
            parts.append(format_plan_step(obs, st))
        elif st[0] == "TIDY":
            rst = get_room_state(obs.rooms_mask, cur_slot)
            verb = "Unblock" if rst == ROOM_BLOCKED else "Tidy"
            parts.append(f"{verb} [{cur_slot}] {ROOM_DECK[obs.layout.room_ids[cur_slot]].name}")
        else:
            parts.append(format_plan_step(obs, st))
    return " -> ".join(parts)


# ---------------------------------------------------------------------------
# Step A: Deduplicated Full-Turn Expansion on FastState
# ---------------------------------------------------------------------------


@dataclass(slots=True)
class TurnCandidate:
    end_fs: FastState
    steps: tuple[PlanStep, ...]
    early_reveal_bonus: float
    category_mask: int
    ap_wasted: int = 0
    stage1_val: float = 0.0
    stage2_val: float = 0.0


def _early_reveal_value(
    fs_after: FastState,
    seen_mission_mask: int,
    room_zone: int,
    has_mate_here: bool,
    room_st: int,
) -> float:
    """O(1) Bayesian option value of triggering an IMMEDIATE refill with actions/free left."""
    rs = fs_after.ruleset
    if rs.refill_timing != "IMMEDIATE":
        return 0.0
    ap_left = fs_after.actions_remaining
    mommy_free = fs_after.active_helper == HELPER_MOMMY and not fs_after.mommy_free_errand_used
    if ap_left <= 0 and not mommy_free:
        return 0.0

    unseen_mask = _ALL_CHORES_MASK & ~seen_mission_mask
    n_unseen = unseen_mask.bit_count()
    if n_unseen == 0:
        return 0.0

    # Count unseen missions immediately actionable right here in room_zone
    actionable = 0
    zone_locked = rs.zone_blocked_lockout and bool(
        fs_after.rooms_mask & fs_after.layout.zone_blocked_masks[room_zone]
    )
    if not zone_locked:
        if ap_left > 0 and has_mate_here:
            can_tc = (room_st == 0) or (
                room_st == 1 and fs_after.helper_pos[HELPER_NAEL] == fs_after.helper_pos[fs_after.active_helper]
            )
            if can_tc:
                actionable += (unseen_mask & _ZONE_TEAM_MASKS[room_zone]).bit_count()
        can_err = (room_st == 0) or (room_st == 1 and fs_after.active_helper == HELPER_MOMMY)
        clim = rs.errand_carry_limit
        if can_err and (clim is None or len(fs_after.carried_errands[fs_after.active_helper]) < clim):
            actionable += (unseen_mask & _ZONE_ERRAND_START_MASKS[room_zone]).bit_count()

    p_hit = actionable / n_unseen
    eff_ap = ap_left + (0.45 if mommy_free else 0.0)
    # Meaningful tie-breaker & genuine option value in AP units (~0.18 to 0.75 AP)
    return (0.18 + 0.65 * p_hit) * eff_ap


def _canonical_board_key(fs: FastState) -> tuple[Any, ...]:
    ce = fs.carried_errands
    ce_canon = (
        tuple(sorted(ce[0])) if len(ce[0]) > 1 else ce[0],
        tuple(sorted(ce[1])) if len(ce[1]) > 1 else ce[1],
        tuple(sorted(ce[2])) if len(ce[2]) > 1 else ce[2],
        tuple(sorted(ce[3])) if len(ce[3]) > 1 else ce[3],
    )
    return (
        fs.rooms_mask,
        fs.helper_pos,
        ce_canon,
        fs.chore_row,
        fs.chore_deck_count,
        fs.pending_refills,
        fs.done_mask,
        fs.clock_remaining,
        fs.clock_shields_count,
        fs.ready_tools,
        fs.actions_remaining,
        fs.mommy_free_errand_used,
        fs.priority_chore_id,
        fs.phase,
    )


def expand_turn_candidates(obs: ObservableState, *, rollout_mode: bool = False) -> list[TurnCandidate]:
    """Expand all deduplicated end-of-turn states from `obs` on `FastState`.

    - Short-circuits immediately on `WON`.
    - Kills GIVE<->TAKE loops & deduplicates via O(1) board_key, breaking ties
      in favor of higher `early_reveal_bonus` (Phase 0 guard b!).
    - Enforces Ice Coffee 2-room dominance & canonical tool ordering to avoid
      duplicate `Tool -> X` vs `X -> Tool` search work.
    """
    root = fast_from_observable(obs)
    if root.phase != "TURN":
        return []

    rs = root.ruleset
    layout = root.layout
    active = root.active_helper
    seen_mask = obs.seen_mission_mask
    carry_limit = rs.errand_carry_limit
    zone_lockout = rs.zone_blocked_lockout
    z_bmasks = layout.zone_blocked_masks
    z_slots = layout.zone_slots
    room_zones = layout.room_zones
    dist_act = HELPER_DIST[active]

    end_map: dict[tuple[Any, ...], TurnCandidate] = {}
    visited_turn: dict[tuple[Any, ...], float] = {}

    # Observable telegraphed target zones (strictly from face-up top_event_type if enabled)
    tele_zones = 0
    top_ev = obs.top_event_type
    if top_ev is not None:
        if 3 <= top_ev <= 6:
            tele_zones = 1 << (top_ev - 3)
        elif top_ev == 7:
            tele_zones = 3
        elif top_ev == 8:
            tele_zones = 12
        elif top_ev == 9:
            tele_zones = 1

    # Active mission zones on root (for prioritizing Ice Coffee pairs) & Team Chore zones (for END guard)
    root_vis_zones = 0
    root_tc_zones = 0
    for c in root.chore_row:
        sz = CHORE_START_ZONE[c]
        root_vis_zones |= 1 << sz
        if CHORE_IS_ERRAND[c]:
            root_vis_zones |= 1 << CHORE_END_ZONE[c]
        else:
            root_tc_zones |= 1 << sz
    for he in root.carried_errands:
        for c in he:
            root_vis_zones |= 1 << CHORE_END_ZONE[c]

    rc0 = sum(1 << c for c in root.carried_errands[0])
    rc1 = sum(1 << c for c in root.carried_errands[1])
    rc2 = sum(1 << c for c in root.carried_errands[2])
    rc3 = sum(1 << c for c in root.carried_errands[3])
    stack: list[tuple[FastState, tuple[PlanStep, ...], float, int, int, int, int, int, int, int]] = [
        (root, (), 0.0, CAT_HOLD_TOOLS | CAT_PURE_MOVE, 0, -1, rc0, rc1, rc2, rc3)
    ]

    while stack:
        fs, steps, rev_bonus, cat_mask, handed_mask, last_ho, c0m, c1m, c2m, c3m = stack.pop()

        if fs.phase == "WON":
            return [TurnCandidate(fs, steps, rev_bonus, cat_mask, ap_wasted=0)]

        c_pack = c0m | (c1m << 18) | (c2m << 36) | (c3m << 54)
        mask = fs.rooms_mask
        hp = fs.helper_pos
        rt_t = fs.ready_tools
        pr_id = fs.priority_chore_id
        ek_meta = (
            mask
            | (fs.done_mask << 18)
            | ((hp[0] | (hp[1] << 4) | (hp[2] << 8) | (hp[3] << 12)) << 36)
            | (fs.clock_shields_count << 52)
            | ((rt_t[0] | (rt_t[1] << 3) | (rt_t[2] << 6)) << 56)
            | (((pr_id + 1) if pr_id is not None else 0) << 65)
        )
        if fs.phase == "EVENT_READY":
            ek = (ek_meta, c_pack)
            prev = end_map.get(ek)
            if (
                prev is None
                or rev_bonus > prev.early_reveal_bonus + 1e-9
                or (
                    rev_bonus >= prev.early_reveal_bonus - 1e-9
                    and (prev.ap_wasted > 0 or len(steps) < len(prev.steps))
                )
            ):
                end_map[ek] = TurnCandidate(fs, steps, rev_bonus, cat_mask, ap_wasted=0)
            continue

        # Phase == "TURN"
        ap = fs.actions_remaining
        tk = (ek_meta | (ap << 70) | ((1 if fs.mommy_free_errand_used else 0) << 73), c_pack)
        prev_rev = visited_turn.get(tk)
        if prev_rev is not None and rev_bonus <= prev_rev + 1e-9:
            continue
        visited_turn[tk] = rev_bonus

        slot = hp[active]
        rst = (mask >> (slot << 1)) & 3
        rz = room_zones[slot]
        has_mate = (
            (hp[0] == slot and active != 0)
            or (hp[1] == slot and active != 1)
            or (hp[2] == slot and active != 2)
            or (hp[3] == slot and active != 3)
        )
        has_ap = ap > 0
        mommy_free = active == HELPER_MOMMY and not fs.mommy_free_errand_used
        z_locked = zone_lockout and bool(mask & z_bmasks[rz])

        # Consider ending turn actions early only when genuinely useful:
        # 0 AP left, root hold, Abba Clutter Guard, trapped in Blocked, 1-step staging into Blocked/mate, or TC zone.
        trapped_in_blocked = rs.blocked_stops_movement and rst == 2
        if (
            ap == 0
            or steps == ()
            or (active == HELPER_ABBA and rst == 1)
            or trapped_in_blocked
            or (ap == 1 and rst == 2)
            or bool(root_tc_zones & (1 << rz))
            or (not rollout_mode and active == HELPER_MEKIMI and ap == 1 and has_mate)
        ):
            ek = (ek_meta, c_pack)
            prev_end = end_map.get(ek)
            if (
                prev_end is None
                or rev_bonus > prev_end.early_reveal_bonus + 1e-9
                or (
                    rev_bonus >= prev_end.early_reveal_bonus - 1e-9
                    and (ap < prev_end.ap_wasted or (ap == prev_end.ap_wasted and len(steps) + 1 < len(prev_end.steps)))
                )
            ):
                end_map[ek] = TurnCandidate(
                    fast_apply_end_turn(fs),
                    steps + (("END",),),
                    rev_bonus,
                    cat_mask,
                    ap_wasted=ap,
                )

        # 1. Free Handoffs (0 AP) — canonical GIVE before TAKE, zone-grouped under unlimited carry!
        if has_mate:
            ac = fs.carried_errands[active]
            active_at_cap = carry_limit is not None and len(ac) >= carry_limit
            cm = (c0m, c1m, c2m, c3m)
            has_deliver_cap = has_ap or mommy_free
            can_del_here = has_deliver_cap and not z_locked and (rst == 0 or (rst == 1 and active == HELPER_MOMMY))
            mom_in_room = hp[HELPER_MOMMY] == slot and active != HELPER_MOMMY
            mek_in_room = hp[HELPER_MEKIMI] == slot and active != HELPER_MEKIMI
            for mate in (0, 1, 2, 3):
                if mate == active or hp[mate] != slot:
                    continue
                mc = fs.carried_errands[mate]
                if ac and (carry_limit is None or len(mc) < carry_limit):
                    if rollout_mode and carry_limit is None:
                        if last_ho < 15 and active != HELPER_MOMMY and (
                            mate == HELPER_MOMMY or (ap == 0 and (mate == HELPER_MEKIMI or not mom_in_room))
                        ):
                            giveable = [
                                cid
                                for cid in ac
                                if not (handed_mask & (1 << cid))
                                and not (can_del_here and CHORE_END_ZONE[cid] == rz)
                                and (mate == HELPER_MOMMY or mate == HELPER_MEKIMI or CHORE_END_ZONE[cid] == rz)
                            ]
                            if giveable:
                                nf = fs
                                nsteps = steps
                                nhm = handed_mask
                                nc = list(cm)
                                for cid in giveable:
                                    nf = fast_apply_handoff(nf, cid, active, mate)
                                    nsteps = nsteps + (("GIVE", cid, mate),)
                                    bit = 1 << cid
                                    nhm |= bit
                                    nc[active] ^= bit
                                    nc[mate] |= bit
                                stack.append(
                                    (nf, nsteps, rev_bonus, cat_mask & ~CAT_PURE_MOVE, nhm, 15, nc[0], nc[1], nc[2], nc[3])
                                )
                    elif carry_limit is None:
                        is_non_spec_mate = mate != HELPER_MOMMY and mate != HELPER_MEKIMI
                        if active != HELPER_MOMMY:
                            mate_give_ok = (not is_non_spec_mate) or (ap == 0)
                        else:
                            mate_give_ok = ap == 0 and not mommy_free
                        if mate_give_ok:
                            non_spec_any_ez = (not mom_in_room) and (not mek_in_room) and (((mate - active) & 3) == 1)
                            # Group giveable errands by destination zone (at most 4 zones, zero same-zone 2^k blowup!)
                            if len(ac) == 1:
                                cid = ac[0]
                                bit = 1 << cid
                                if not (handed_mask & bit):
                                    ez = CHORE_END_ZONE[cid]
                                    ho_id = (mate << 2) | ez
                                    if ho_id > last_ho and not (can_del_here and ez == rz):
                                        if active == HELPER_MOMMY:
                                            ez_ok = ez == rz or mate == HELPER_MEKIMI
                                        elif is_non_spec_mate:
                                            ez_ok = ez == rz or non_spec_any_ez
                                        else:
                                            ez_ok = True
                                        if ez_ok:
                                            nf = fast_apply_handoff(fs, cid, active, mate)
                                            nc = list(cm)
                                            nc[active] ^= bit
                                            nc[mate] |= bit
                                            stack.append(
                                                (
                                                    nf,
                                                    steps + (("GIVE", cid, mate),),
                                                    rev_bonus,
                                                    cat_mask & ~CAT_PURE_MOVE,
                                                    handed_mask | bit,
                                                    ho_id,
                                                    nc[0],
                                                    nc[1],
                                                    nc[2],
                                                    nc[3],
                                                )
                                            )
                            else:
                                g_by_ez: list[list[int]] = [[], [], [], []]
                                for cid in ac:
                                    if handed_mask & (1 << cid):
                                        continue
                                    ez = CHORE_END_ZONE[cid]
                                    if can_del_here and ez == rz:
                                        continue
                                    if active == HELPER_MOMMY:
                                        if ez != rz and mate != HELPER_MEKIMI:
                                            continue
                                    elif is_non_spec_mate:
                                        if ez != rz and not non_spec_any_ez:
                                            continue
                                    g_by_ez[ez].append(cid)
                                for ez in range(4):
                                    grp = g_by_ez[ez]
                                    if not grp:
                                        continue
                                    ho_id = (mate << 2) | ez
                                    if ho_id <= last_ho:
                                        continue
                                    nf = fs
                                    nsteps = steps
                                    nhm = handed_mask
                                    nc = list(cm)
                                    for cid in grp:
                                        nf = fast_apply_handoff(nf, cid, active, mate)
                                        nsteps = nsteps + (("GIVE", cid, mate),)
                                        bit = 1 << cid
                                        nhm |= bit
                                        nc[active] ^= bit
                                        nc[mate] |= bit
                                    stack.append(
                                        (
                                            nf,
                                            nsteps,
                                            rev_bonus,
                                            cat_mask & ~CAT_PURE_MOVE,
                                            nhm,
                                            ho_id,
                                            nc[0],
                                            nc[1],
                                            nc[2],
                                            nc[3],
                                        )
                                    )
                    else:
                        seen_g_ez = 0
                        for cid in ac:
                            if cid <= last_ho:
                                continue
                            bit = 1 << cid
                            if handed_mask & bit:
                                continue
                            ez = CHORE_END_ZONE[cid]
                            if seen_g_ez & (1 << ez):
                                continue
                            if can_del_here and ez == rz:
                                continue
                            if active != HELPER_MOMMY:
                                allow_give = (
                                    mate == HELPER_MOMMY
                                    or mate == HELPER_MEKIMI
                                    or active_at_cap
                                    or ap == 0
                                )
                            else:
                                allow_give = active_at_cap or (
                                    ap == 0 and not mommy_free and (ez == rz or mate == HELPER_MEKIMI)
                                )
                            if allow_give:
                                seen_g_ez |= 1 << ez
                                nf = fast_apply_handoff(fs, cid, active, mate)
                                nc = list(cm)
                                nc[active] ^= bit
                                nc[mate] |= bit
                                stack.append(
                                    (
                                        nf,
                                        steps + (("GIVE", cid, mate),),
                                        rev_bonus,
                                        cat_mask & ~CAT_PURE_MOVE,
                                        handed_mask | bit,
                                        cid,
                                        nc[0],
                                        nc[1],
                                        nc[2],
                                        nc[3],
                                    )
                                )
                if mc and (carry_limit is None or len(ac) < carry_limit):
                    dh_act = dist_act[slot]
                    if rollout_mode and carry_limit is None:
                        if last_ho < 31:
                            if active == HELPER_MOMMY:
                                take_list = [cid for cid in mc if not (handed_mask & (1 << cid))]
                            else:
                                take_list = []
                                for cid in mc:
                                    if handed_mask & (1 << cid):
                                        continue
                                    ez = CHORE_END_ZONE[cid]
                                    min_d_ez = 9
                                    for s_ez in z_slots[ez]:
                                        ds = dh_act[s_ez]
                                        if ds < min_d_ez:
                                            min_d_ez = ds
                                    if (min_d_ez < ap) or (min_d_ez == 0 and has_deliver_cap) or (
                                        active == HELPER_MEKIMI and mate != HELPER_MOMMY and ap >= 1
                                    ):
                                        take_list.append(cid)
                            if take_list:
                                nf = fs
                                nsteps = steps
                                nhm = handed_mask
                                nc = list(cm)
                                for cid in take_list:
                                    nf = fast_apply_handoff(nf, cid, mate, active)
                                    nsteps = nsteps + (("TAKE", cid, mate),)
                                    bit = 1 << cid
                                    nhm |= bit
                                    nc[mate] ^= bit
                                    nc[active] |= bit
                                stack.append(
                                    (nf, nsteps, rev_bonus, cat_mask & ~CAT_PURE_MOVE, nhm, 31, nc[0], nc[1], nc[2], nc[3])
                                )
                    elif carry_limit is None:
                        if len(mc) == 1:
                            cid = mc[0]
                            bit = 1 << cid
                            if not (handed_mask & bit):
                                ez = CHORE_END_ZONE[cid]
                                ho_id = 16 + ((mate << 2) | ez)
                                if ho_id > last_ho:
                                    min_d_ez = 9
                                    for s_ez in z_slots[ez]:
                                        ds = dh_act[s_ez]
                                        if ds < min_d_ez:
                                            min_d_ez = ds
                                    can_deliver_now = (min_d_ez < ap) or (min_d_ez == 0 and has_deliver_cap)
                                    if mate == HELPER_MOMMY:
                                        allow_take = can_deliver_now or (active == HELPER_MEKIMI and ap >= 1)
                                    else:
                                        allow_take = (
                                            active == HELPER_MOMMY
                                            or can_deliver_now
                                            or (ap >= 1 and (active == HELPER_MEKIMI or min_d_ez <= ap))
                                        )
                                    if allow_take:
                                        nf = fast_apply_handoff(fs, cid, mate, active)
                                        nc = list(cm)
                                        nc[mate] ^= bit
                                        nc[active] |= bit
                                        stack.append(
                                            (
                                                nf,
                                                steps + (("TAKE", cid, mate),),
                                                rev_bonus,
                                                cat_mask & ~CAT_PURE_MOVE,
                                                handed_mask | bit,
                                                ho_id,
                                                nc[0],
                                                nc[1],
                                                nc[2],
                                                nc[3],
                                            )
                                        )
                        else:
                            t_by_ez: list[list[int]] = [[], [], [], []]
                            for cid in mc:
                                if not (handed_mask & (1 << cid)):
                                    t_by_ez[CHORE_END_ZONE[cid]].append(cid)
                            for ez in range(4):
                                grp = t_by_ez[ez]
                                if not grp:
                                    continue
                                ho_id = 16 + ((mate << 2) | ez)
                                if ho_id <= last_ho:
                                    continue
                                min_d_ez = 9
                                for s_ez in z_slots[ez]:
                                    ds = dh_act[s_ez]
                                    if ds < min_d_ez:
                                        min_d_ez = ds
                                can_deliver_now = (min_d_ez < ap) or (min_d_ez == 0 and has_deliver_cap)
                                if mate == HELPER_MOMMY:
                                    allow_take = (
                                        can_deliver_now
                                        or (active == HELPER_MEKIMI and ap >= 1)
                                        or (ap == 1 and min_d_ez == 1)
                                    )
                                else:
                                    allow_take = (
                                        active == HELPER_MOMMY
                                        or can_deliver_now
                                        or (ap >= 1 and (active == HELPER_MEKIMI or min_d_ez <= ap))
                                    )
                                if not allow_take:
                                    continue
                                # If taking from Mommy in Clear destination room with 1 AP, only take 1 to deliver now
                                if (
                                    mate == HELPER_MOMMY
                                    and ez == rz
                                    and rst == 0
                                    and ap == 1
                                    and not z_locked
                                    and len(grp) > 1
                                ):
                                    take_list = grp[:1]
                                else:
                                    take_list = grp
                                nf = fs
                                nsteps = steps
                                nhm = handed_mask
                                nc = list(cm)
                                for cid in take_list:
                                    nf = fast_apply_handoff(nf, cid, mate, active)
                                    nsteps = nsteps + (("TAKE", cid, mate),)
                                    bit = 1 << cid
                                    nhm |= bit
                                    nc[mate] ^= bit
                                    nc[active] |= bit
                                next_ho = 32 if mate == HELPER_MOMMY else ho_id
                                stack.append(
                                    (
                                        nf,
                                        nsteps,
                                        rev_bonus,
                                        cat_mask & ~CAT_PURE_MOVE,
                                        nhm,
                                        next_ho,
                                        nc[0],
                                        nc[1],
                                        nc[2],
                                        nc[3],
                                    )
                                )
                    else:
                        seen_t_ez = 0
                        for cid in mc:
                            ho_id = 18 + cid
                            if ho_id <= last_ho:
                                continue
                            bit = 1 << cid
                            if handed_mask & bit:
                                continue
                            ez = CHORE_END_ZONE[cid]
                            if seen_t_ez & (1 << ez):
                                continue
                            min_d_ez = 9
                            for s_ez in z_slots[ez]:
                                ds = dh_act[s_ez]
                                if ds < min_d_ez:
                                    min_d_ez = ds
                            can_deliver_now = (min_d_ez < ap) or (min_d_ez == 0 and has_deliver_cap)
                            if mate == HELPER_MOMMY:
                                allow_take = can_deliver_now or (active == HELPER_MEKIMI and ap >= 1)
                            else:
                                allow_take = (
                                    active == HELPER_MOMMY
                                    or can_deliver_now
                                    or (ap >= 1 and (active == HELPER_MEKIMI or min_d_ez <= ap))
                                )
                            if allow_take:
                                seen_t_ez |= 1 << ez
                                nf = fast_apply_handoff(fs, cid, mate, active)
                                nc = list(cm)
                                nc[mate] ^= bit
                                nc[active] |= bit
                                stack.append(
                                    (
                                        nf,
                                        steps + (("TAKE", cid, mate),),
                                        rev_bonus,
                                        cat_mask & ~CAT_PURE_MOVE,
                                        handed_mask | bit,
                                        ho_id,
                                        nc[0],
                                        nc[1],
                                        nc[2],
                                        nc[3],
                                    )
                                )

        # 2. Errands: Deliver & Pick Up (1 AP, or FREE for Mommy)
        if (has_ap or mommy_free) and not z_locked:
            can_err = (rst == 0) or (rst == 1 and active == HELPER_MOMMY)
            if can_err:
                for cid in fs.carried_errands[active]:
                    if CHORE_END_ZONE[cid] == rz:
                        nf = fast_apply_deliver_errand(fs, cid)
                        if nf.phase == "WON":
                            return [
                                TurnCandidate(
                                    nf,
                                    steps + (("DELIVER", cid),),
                                    rev_bonus,
                                    (cat_mask | CAT_MISSION) & ~CAT_PURE_MOVE,
                                )
                            ]
                        bit = 1 << cid
                        nc0, nc1, nc2, nc3 = c0m, c1m, c2m, c3m
                        if active == 0:
                            nc0 ^= bit
                        elif active == 1:
                            nc1 ^= bit
                        elif active == 2:
                            nc2 ^= bit
                        else:
                            nc3 ^= bit
                        stack.append(
                            (
                                nf,
                                steps + (("DELIVER", cid),),
                                rev_bonus,
                                (cat_mask | CAT_MISSION) & ~CAT_PURE_MOVE,
                                handed_mask,
                                -1,
                                nc0,
                                nc1,
                                nc2,
                                nc3,
                            )
                        )
                if carry_limit is None or len(fs.carried_errands[active]) < carry_limit:
                    for cid in fs.chore_row:
                        if CHORE_IS_ERRAND[cid] and CHORE_START_ZONE[cid] == rz:
                            nf = fast_apply_pickup_errand(fs, cid)
                            rb = rev_bonus
                            if fs.chore_deck_count > 0 and (
                                nf.actions_remaining > 0 or (active == HELPER_MOMMY and not nf.mommy_free_errand_used)
                            ):
                                rb += _early_reveal_value(nf, seen_mask, rz, has_mate, rst)
                            bit = 1 << cid
                            nc0, nc1, nc2, nc3 = c0m, c1m, c2m, c3m
                            if active == 0:
                                nc0 |= bit
                            elif active == 1:
                                nc1 |= bit
                            elif active == 2:
                                nc2 |= bit
                            else:
                                nc3 |= bit
                            stack.append(
                                (
                                    nf,
                                    steps + (("PICKUP", cid),),
                                    rb,
                                    (cat_mask | CAT_MISSION) & ~CAT_PURE_MOVE,
                                    handed_mask,
                                    -1,
                                    nc0,
                                    nc1,
                                    nc2,
                                    nc3,
                                )
                            )

        if not has_ap:
            continue

        # 3. Team Chores (1 AP)
        if has_mate and not z_locked:
            nael_here = hp[HELPER_NAEL] == slot
            if rst == 0 or (rst == 1 and nael_here):
                for cid in fs.chore_row:
                    if not CHORE_IS_ERRAND[cid] and CHORE_START_ZONE[cid] == rz:
                        nf = fast_apply_team_chore(fs, cid)
                        if nf.phase == "WON":
                            return [
                                TurnCandidate(
                                    nf,
                                    steps + (("TEAM", cid),),
                                    rev_bonus,
                                    (cat_mask | CAT_MISSION) & ~CAT_PURE_MOVE,
                                )
                            ]
                        rb = rev_bonus
                        if fs.chore_deck_count > 0 and (
                            nf.actions_remaining > 0 or (active == HELPER_MOMMY and not nf.mommy_free_errand_used)
                        ):
                            rb += _early_reveal_value(nf, seen_mask, rz, has_mate, rst)
                        stack.append(
                            (
                                nf,
                                steps + (("TEAM", cid),),
                                rb,
                                (cat_mask | CAT_MISSION) & ~CAT_PURE_MOVE,
                                handed_mask,
                                -1,
                                c0m,
                                c1m,
                                c2m,
                                c3m,
                            )
                        )

        # 4. Tidy / Unblock (1 AP)
        if rst == 1 or (rst == 2 and (has_mate or active == HELPER_ABBA)):
            nf = fast_apply_tidy(fs)
            if nf.phase == "WON":
                return [
                    TurnCandidate(
                        nf,
                        steps + (("TIDY",),),
                        rev_bonus,
                        (cat_mask | CAT_TIDY) & ~CAT_PURE_MOVE,
                    )
                ]
            stack.append(
                (
                    nf,
                    steps + (("TIDY",),),
                    rev_bonus,
                    (cat_mask | CAT_TIDY) & ~CAT_PURE_MOVE,
                    handed_mask,
                    -1,
                    c0m,
                    c1m,
                    c2m,
                    c3m,
                )
            )

        # 5. Moves (1 AP) — prune strictly dominated pure move-move sequences; allow useful SNACK -> MOVE!
        prev_was_pure_move = len(steps) == 1 and steps[0][0] == "MOVE"
        move_ok = not (active == HELPER_MEKIMI and prev_was_pure_move)
        mom_take_dest_mask = 0
        if move_ok and steps:
            last_st = steps[-1]
            if last_st[0] == "SNACK":
                sh = last_st[1]
                # Allow SNACK(h) -> MOVE when h benefits from being placed at slot (delivery, rescue, Abba guard/unblock, TC zone)
                move_ok = (
                    (sh == HELPER_ABBA and rst >= 1)
                    or rs.blocked_stops_movement
                    or bool(root_tc_zones & (1 << rz))
                    or any(CHORE_END_ZONE[c] == rz for c in fs.carried_errands[sh])
                )
            elif last_st[0] == "TAKE" and last_st[2] == HELPER_MOMMY and active == HELPER_MEKIMI:
                # After Mekimi takes from Mommy, only crawl to a destination-zone room or teammate's room!
                ez_t = CHORE_END_ZONE[last_st[1]]
                for s_ez in z_slots[ez_t]:
                    mom_take_dest_mask |= 1 << s_ez
                for h_m in range(4):
                    if h_m != active and h_m != HELPER_MOMMY:
                        mom_take_dest_mask |= 1 << hp[h_m]
        if move_ok and not trapped_in_blocked:
            root_slot = root.helper_pos[active]
            legal_targets = _MEKIMI_MOVES[slot] if active == HELPER_MEKIMI else ORTHO_NEIGHBORS[slot]
            for target_slot in legal_targets:
                if prev_was_pure_move and target_slot == root_slot:
                    continue
                if mom_take_dest_mask and not (mom_take_dest_mask & (1 << target_slot)):
                    continue
                nf = fast_apply_move(fs, target_slot)
                stack.append(
                    (nf, steps + (("MOVE", target_slot),), rev_bonus, cat_mask, 0, -1, c0m, c1m, c2m, c3m)
                )

        # 6. Household Tools (1 AP — canonicalized, max 1 Coffee/Snack per turn to kill cross-product!)
        ic, ss, av = fs.ready_tools
        used_util_tool = bool(cat_mask & (CAT_USE_COFFEE | CAT_USE_SNACK))
        if ic > 0 and not used_util_tool and (mask & CLUTTERED_BITS_MASK):
            cluttered = [s for s in range(9) if ((mask >> (s << 1)) & 3) == 1]
            if ap == 1 or rst == 1 or trapped_in_blocked:
                if len(cluttered) == 1:
                    slot_choices: tuple[tuple[int, ...], ...] = ((cluttered[0],),)
                elif rollout_mode:
                    if len(cluttered) > 2:
                        cluttered.sort(
                            key=lambda s: (
                                0 if (tele_zones & (1 << room_zones[s])) else 1,
                                0 if (root_vis_zones & (1 << room_zones[s])) else 1,
                                s,
                            )
                        )
                    slot_choices = ((cluttered[0], cluttered[1]),)
                else:
                    if len(cluttered) > 3:
                        cluttered.sort(
                            key=lambda s: (
                                0 if (tele_zones & (1 << room_zones[s])) else 1,
                                0 if (root_vis_zones & (1 << room_zones[s])) else 1,
                                s,
                            )
                        )
                        cluttered = cluttered[:3]
                    slot_choices = tuple(itertools.combinations(cluttered, 2))
                for pair in slot_choices:
                    nf = fast_apply_ice_coffee(fs, pair)
                    stack.append(
                        (
                            nf,
                            steps + (("COFFEE", pair),),
                            rev_bonus,
                            (cat_mask | CAT_USE_COFFEE) & ~(CAT_HOLD_TOOLS | CAT_PURE_MOVE),
                            handed_mask,
                            -1,
                            c0m,
                            c1m,
                            c2m,
                            c3m,
                        )
                    )

        if ss > 0 and not used_util_tool:
            if rollout_mode:
                if rst == 2 or bool(root_tc_zones & (1 << rz)) or trapped_in_blocked:
                    # Try non-Clutter-Guarding teammate first (Nael/Mekimi/Mommy before Abba)
                    picked_s = 0
                    for h in (HELPER_NAEL, HELPER_MEKIMI, HELPER_MOMMY, HELPER_ABBA):
                        if h != active and hp[h] != slot:
                            if h == HELPER_ABBA and ((mask >> (hp[0] << 1)) & 3) == 1 and picked_s > 0:
                                continue
                            nf = fast_apply_snack_summons(fs, h)
                            stack.append(
                                (
                                    nf,
                                    steps + (("SNACK", h),),
                                    rev_bonus,
                                    (cat_mask | CAT_USE_SNACK) & ~(CAT_HOLD_TOOLS | CAT_PURE_MOVE),
                                    0,
                                    -1,
                                    c0m,
                                    c1m,
                                    c2m,
                                    c3m,
                                )
                            )
                            picked_s += 1
                            if picked_s >= 2:
                                break
            else:
                snack_base = ap == 1 or rst == 2 or bool(root_tc_zones & (1 << rz))
                cm_s = (c0m, c1m, c2m, c3m)
                ac_m = cm_s[active]
                bsm = rs.blocked_stops_movement
                for h in range(4):
                    if h != active and hp[h] != slot:
                        handoff_ok = (cm_s[h] != 0) or (
                            ac_m != 0 and active != HELPER_MOMMY and (h == HELPER_MOMMY or h == HELPER_MEKIMI)
                        )
                        if (
                            snack_base
                            or handoff_ok
                            or (h == HELPER_ABBA and rst >= 1)
                            or (bsm and ((mask >> (hp[h] << 1)) & 3) == 2)
                        ):
                            nf = fast_apply_snack_summons(fs, h)
                            stack.append(
                                (
                                    nf,
                                    steps + (("SNACK", h),),
                                    rev_bonus,
                                    (cat_mask | CAT_USE_SNACK) & ~(CAT_HOLD_TOOLS | CAT_PURE_MOVE),
                                    0,
                                    -1,
                                    c0m,
                                    c1m,
                                    c2m,
                                    c3m,
                                )
                            )

        if av > 0 and fs.clock_shields_count < fs.clock_remaining:
            if ap == 1 or trapped_in_blocked or (not rollout_mode and av >= 2):
                nf = fast_apply_early_prep(fs)
                stack.append(
                    (
                        nf,
                        steps + (("AVIEL",),),
                        rev_bonus,
                        (cat_mask | CAT_USE_AVIEL) & ~(CAT_HOLD_TOOLS | CAT_PURE_MOVE),
                        handed_mask,
                        -1,
                        c0m,
                        c1m,
                        c2m,
                        c3m,
                    )
                )
            else:
                if steps == ():
                    # Zero-recursion (AVIEL, END) leaf so Helpers holding root position can play Aviel!
                    nf_av = fast_apply_end_turn(fast_apply_early_prep(fs))
                    rt_av = nf_av.ready_tools
                    ek_av = (
                        (ek_meta & ~((0xF << 52) | (0x1FF << 56)))
                        | (nf_av.clock_shields_count << 52)
                        | ((rt_av[0] | (rt_av[1] << 3) | (rt_av[2] << 6)) << 56),
                        c_pack,
                    )
                    prev_av = end_map.get(ek_av)
                    av_wasted = ap - 1 if ap > 0 else 0
                    if (
                        prev_av is None
                        or rev_bonus > prev_av.early_reveal_bonus + 1e-9
                        or (
                            rev_bonus >= prev_av.early_reveal_bonus - 1e-9
                            and av_wasted < prev_av.ap_wasted
                        )
                    ):
                        end_map[ek_av] = TurnCandidate(
                            nf_av,
                            steps + (("AVIEL",), ("END",)),
                            rev_bonus,
                            (cat_mask | CAT_USE_AVIEL) & ~(CAT_HOLD_TOOLS | CAT_PURE_MOVE),
                            ap_wasted=av_wasted,
                        )
                # Canonical double-tool (AVIEL -> COFFEE) at AP=2 (av==1) without duplicating MOVE->AVIEL!
                if (
                    ap == 2
                    and ic > 0
                    and not used_util_tool
                    and not (cat_mask & CAT_USE_AVIEL)
                    and (mask & CLUTTERED_BITS_MASK)
                ):
                    clut_ac = [s for s in range(9) if ((mask >> (s << 1)) & 3) == 1]
                    if len(clut_ac) == 1:
                        ac_choices: tuple[tuple[int, ...], ...] = ((clut_ac[0],),)
                    elif rollout_mode:
                        if len(clut_ac) > 2:
                            clut_ac.sort(
                                key=lambda s: (
                                    0 if (tele_zones & (1 << room_zones[s])) else 1,
                                    0 if (root_vis_zones & (1 << room_zones[s])) else 1,
                                    s,
                                )
                            )
                        ac_choices = ((clut_ac[0], clut_ac[1]),)
                    else:
                        if len(clut_ac) > 3:
                            clut_ac.sort(
                                key=lambda s: (
                                    0 if (tele_zones & (1 << room_zones[s])) else 1,
                                    0 if (root_vis_zones & (1 << room_zones[s])) else 1,
                                    s,
                                )
                            )
                            clut_ac = clut_ac[:3]
                        ac_choices = tuple(itertools.combinations(clut_ac, 2))
                    nf_av0 = fast_apply_early_prep(fs)
                    ac_cat = (cat_mask | CAT_USE_AVIEL | CAT_USE_COFFEE) & ~(CAT_HOLD_TOOLS | CAT_PURE_MOVE)
                    for pair in ac_choices:
                        nf_ac = fast_apply_ice_coffee(nf_av0, pair)
                        stack.append(
                            (
                                nf_ac,
                                steps + (("AVIEL",), ("COFFEE", pair)),
                                rev_bonus,
                                ac_cat,
                                handed_mask,
                                -1,
                                c0m,
                                c1m,
                                c2m,
                                c3m,
                            )
                        )

    return list(end_map.values())


# ---------------------------------------------------------------------------
# Step C: General Logistic Win-Probability Value Function V(s) & Joint H*(s)
# ---------------------------------------------------------------------------

_TAU = 4.5  # Logistic temperature in effective Action Points
_EXP = math.exp


def _sigmoid(x: float) -> float:
    if x >= 20.0:
        return 1.0
    if x <= -20.0:
        return 0.0
    return 1.0 / (1.0 + _EXP(-x))


def _crunch_event_metrics(
    clock_remaining: int,
    clock_shields_count: int,
    rem_turns_this_round: int,
    full_rounds_after: int,
    crunch_clk: int | None,
    extra_mek: bool,
) -> tuple[bool, int, int, int, float]:
    """O(1) general Friday Crunch & Mekimi-double event-rate metrics.

    Returns `(in_crunch_now, ev_before_eor, normal_turns_until_crunch, total_rem_event_draws, crunch_mult)`.
    """
    if crunch_clk is None:
        ev_eor = rem_turns_this_round + (1 if (extra_mek and rem_turns_this_round > 0) else 0)
        tot_draws = (
            rem_turns_this_round
            + (full_rounds_after << 2)
            + ((full_rounds_after + (1 if rem_turns_this_round > 0 else 0)) if extra_mek else 0)
        )
        return False, ev_eor, 999, tot_draws, (1.15 if extra_mek else 1.0)

    in_crunch_now = clock_remaining <= crunch_clk
    if in_crunch_now:
        ev_eor = rem_turns_this_round << 1
        tot_draws = ev_eor + (full_rounds_after << 3)
        return True, ev_eor, 0, tot_draws, 1.75

    ev_eor = rem_turns_this_round + (1 if (extra_mek and rem_turns_this_round > 0) else 0)
    crunch_rounds_future = full_rounds_after if full_rounds_after < crunch_clk else crunch_clk
    normal_rounds_future = full_rounds_after - crunch_rounds_future
    normal_turns_until_crunch = rem_turns_this_round + (normal_rounds_future << 2)
    tot_draws = (
        ev_eor
        + (normal_rounds_future << 2)
        + (crunch_rounds_future << 3)
        + (normal_rounds_future if extra_mek else 0)
    )
    if clock_remaining == crunch_clk + 1 and clock_shields_count == 0:
        # Imminent Crunch next round: pre-Crunch board defense matters!
        crunch_mult = 1.35 if rem_turns_this_round > 2 else 1.50
    else:
        crunch_mult = 1.05
    return False, ev_eor, normal_turns_until_crunch, tot_draws, crunch_mult


def _compute_zone_rem_slows(
    obs: ObservableState,
    event_deck_count: int,
    rem_turns: int,
) -> tuple[int, int, int, int]:
    """Exact remaining Slow-Down hits per zone (K, D, T, U), incl. Double Troubles & Time Flies.

    Strictly observable: uses `obs.remaining_slowdown_counts` (and `obs.event_discard` when
    the deck is empty or near-empty and will reshuffle within remaining game event draws).
    """
    rs = obs.ruleset
    crunch_clk = rs.event_draw_on_clock_remaining
    in_crunch = crunch_clk is not None and obs.clock_remaining <= crunch_clk
    rem_draws = (rem_turns << 1) if in_crunch else rem_turns
    if event_deck_count > 0:
        sd = obs.remaining_slowdown_counts
        rk = sd[0] + sd[4] + sd[6]
        rd = sd[1] + sd[4]
        rt = sd[2] + sd[5]
        ru = sd[3] + sd[5]
        lookahead_thresh = 8 if in_crunch else 5
        if event_deck_count >= lookahead_thresh or rem_draws <= event_deck_count or not obs.event_discard:
            return (rk, rd, rt, ru)
        # Near-empty deck with >=2 post-reshuffle draws ahead: include expected reshuffled hits
        cap_draws = 10 if in_crunch else 6
        extra_draws = min(rem_draws, cap_draws) - event_deck_count
        if extra_draws < 2:
            return (rk, rd, rt, ru)
        dk = dd = dt = du = 0
        for c in obs.event_discard:
            if c >= 10:
                et = EVENT_CARD_TYPE[c]
                if et == 3:
                    dk += 1
                elif et == 4:
                    dd += 1
                elif et == 5:
                    dt += 1
                elif et == 6:
                    du += 1
                elif et == 7:
                    dk += 1
                    dd += 1
                elif et == 8:
                    dt += 1
                    du += 1
                elif et == 9:
                    dk += 1
        nd = len(obs.event_discard)
        if dk:
            rk += min(dk, max(1, (extra_draws * dk + nd // 2) // nd))
        if dd:
            rd += min(dd, max(1, (extra_draws * dd + nd // 2) // nd))
        if dt:
            rt += min(dt, max(1, (extra_draws * dt + nd // 2) // nd))
        if du:
            ru += min(du, max(1, (extra_draws * du + nd // 2) // nd))
        return (rk, rd, rt, ru)

    # Empty Event Deck -> next draw reshuffles `obs.event_discard`
    rk = rd = rt = ru = 0
    for c in obs.event_discard:
        if c >= 10:
            et = EVENT_CARD_TYPE[c]
            if et == 3:
                rk += 1
            elif et == 4:
                rd += 1
            elif et == 5:
                rt += 1
            elif et == 6:
                ru += 1
            elif et == 7:
                rk += 1
                rd += 1
            elif et == 8:
                rt += 1
                ru += 1
            elif et == 9:
                rk += 1
    return (rk, rd, rt, ru)


def _decrement_zone_rem_slows(
    rem_slows: tuple[int, int, int, int],
    event_type: int,
) -> tuple[int, int, int, int]:
    """Decrement remaining zone Slow-Down hits after simulating hypothetical `event_type`."""
    rk, rd, rt, ru = rem_slows
    if event_type == 3:
        return (rk - 1 if rk > 0 else 0, rd, rt, ru)
    if event_type == 4:
        return (rk, rd - 1 if rd > 0 else 0, rt, ru)
    if event_type == 5:
        return (rk, rd, rt - 1 if rt > 0 else 0, ru)
    if event_type == 6:
        return (rk, rd, rt, ru - 1 if ru > 0 else 0)
    if event_type == 7:
        return (rk - 1 if rk > 0 else 0, rd - 1 if rd > 0 else 0, rt, ru)
    if event_type == 8:
        return (rk, rd, rt - 1 if rt > 0 else 0, ru - 1 if ru > 0 else 0)
    if event_type == 9:
        return (rk - 1 if rk > 0 else 0, rd, rt, ru)
    return rem_slows


def _unblock_plan_cost(
    blocked_slots: list[int] | tuple[int, ...],
    hp: tuple[int, int, int, int],
    act_h: int = 0,
    single_round_only: bool = False,
    has_snack: bool = False,
) -> float:
    """Total AP cost + smooth pair-approach gradient to unblock `blocked_slots` from real `hp`.

    Models real cooperative unblocking physics:
    - `single_round_only=True` (final round with 0 Aviels, or EOR Blocked-Tax horizon):
      respects exact remaining per-helper AP (`h >= act_h` has 2 AP; `h < act_h` is stationary only).
    - Multi-round mode: accounts for turn-order lag (so distant Abba needing 2 rounds does not mask
      an immediate same-round pair-unblock) and tracks all 4 Helpers' virtual positions/loads across
      multiple Blocked rooms.
    """
    n = len(blocked_slots)
    if n == 0:
        return 0.0
    p0, p1, p2, p3 = hp
    d_tbl = MANHATTAN_DIST

    if single_round_only:
        u_pos = [p0, p1, p2, p3]
        u_ap = [2 if h >= act_h else 0 for h in range(4)]
        snack_left = 1 if has_snack else 0
        rem = list(blocked_slots)
        total = 0.0
        while rem:
            best_cost = 999.0
            best_slot = rem[0]
            best_mode = 0  # 0=infeasible, 1=abba_solo, 2=pair, 3=snack_pair
            best_hu = -1
            best_hp = -1
            best_du = 0
            best_dp = 0
            for s in rem:
                ds0 = d_tbl[u_pos[0]][s]
                ds1 = d_tbl[u_pos[1]][s]
                ds2 = d_tbl[u_pos[2]][s]
                ds3 = 0 if u_pos[3] == s else 1
                ds = (ds0, ds1, ds2, ds3)
                if u_ap[0] >= ds0 + 1:
                    c = ds0 + 1.0
                    if c < best_cost:
                        best_cost, best_slot, best_mode, best_hu, best_du = c, s, 1, 0, ds0
                for hu in range(act_h, 4):
                    du = ds[hu]
                    if u_ap[hu] < du + 1:
                        continue
                    for hp_i in range(4):
                        if hp_i == hu:
                            continue
                        dp = ds[hp_i]
                        if dp == 0:
                            c = du + 1.0 + 0.05 * hu
                            if c < best_cost:
                                best_cost, best_slot, best_mode, best_hu, best_hp, best_du, best_dp = (
                                    c, s, 2, hu, hp_i, du, 0
                                )
                        elif act_h <= hp_i < hu and u_ap[hp_i] >= dp:
                            c = du + dp + 1.0 + 0.05 * hu
                            if c < best_cost:
                                best_cost, best_slot, best_mode, best_hu, best_hp, best_du, best_dp = (
                                    c, s, 2, hu, hp_i, du, dp
                                )
                        elif snack_left > 0 and du == 0 and u_ap[hu] >= 2:
                            c = 2.6 + 0.05 * hu
                            if c < best_cost:
                                best_cost, best_slot, best_mode, best_hu, best_hp, best_du, best_dp = (
                                    c, s, 3, hu, hp_i, 0, 0
                                )
            if best_mode == 0:
                for s in rem:
                    d0 = d_tbl[u_pos[0]][s]
                    d1 = d_tbl[u_pos[1]][s]
                    d2 = d_tbl[u_pos[2]][s]
                    d3 = 0 if u_pos[3] == s else 1
                    d_min = d0 if d0 < d1 else d1
                    if d2 < d_min:
                        d_min = d2
                    if d3 < d_min:
                        d_min = d3
                    total += 16.0 + 0.40 * d_min + 0.02 * (d0 + d1 + d2 + d3)
                break
            rem.remove(best_slot)
            total += best_cost
            if best_mode == 1:
                u_ap[0] -= best_du + 1
                u_pos[0] = best_slot
            elif best_mode == 2:
                u_ap[best_hu] -= best_du + 1
                u_pos[best_hu] = best_slot
                if best_dp > 0:
                    u_ap[best_hp] -= best_dp
                    u_pos[best_hp] = best_slot
            else:
                u_ap[best_hu] -= 2
                u_pos[best_hu] = best_slot
                u_pos[best_hp] = best_slot
                snack_left -= 1
        return total

    l0 = 0.22 * ((0 - act_h) & 3)
    l1 = 0.22 * ((1 - act_h) & 3)
    l2 = 0.22 * ((2 - act_h) & 3)
    l3 = 0.22 * ((3 - act_h) & 3)
    lags = (l0, l1, l2, l3)

    if n == 1:
        s = blocked_slots[0]
        dd0 = d_tbl[p0][s]
        dd1 = d_tbl[p1][s]
        dd2 = d_tbl[p2][s]
        dd3 = 0 if p3 == s else 1
        dd = (dd0, dd1, dd2, dd3)
        abba_solo = dd0 + 1.0 + l0 + (0.55 if dd0 == 2 else (0.95 if dd0 >= 3 else 0.0))
        pair_any = 99.0
        pair_no_abba = 99.0
        for a, b in ((0, 1), (0, 2), (0, 3), (1, 2), (1, 3), (2, 3)):
            da = dd[a]
            db = dd[b]
            if da == 0 and db == 0:
                c = 1.0 + (lags[a] if lags[a] < lags[b] else lags[b])
            elif da == 0:
                c = db + 1.0 + lags[b] + (0.40 if db >= 2 else 0.0)
            elif db == 0:
                c = da + 1.0 + lags[a] + (0.40 if da >= 2 else 0.0)
            else:
                c = da + db + 1.0 + (lags[a] if lags[a] > lags[b] else lags[b])
            if c < pair_any:
                pair_any = c
            if a >= 1 and c < pair_no_abba:
                pair_no_abba = c
        core = abba_solo if abba_solo <= pair_any else pair_any
        return 0.85 * core + 0.15 * pair_no_abba + 0.02 * (dd0 + dd1 + dd2 + dd3)

    u_pos = [p0, p1, p2, p3]
    u_load = [0.0, 0.0, 0.0, 0.0]
    rem = list(blocked_slots)
    total = 0.0
    while rem:
        best_core = 999.0
        best_pna = 999.0
        best_s = rem[0]
        best_pa = 0
        best_pb = -1  # -1 = Abba solo
        best_raw = 0.0
        for s in rem:
            dd0 = d_tbl[u_pos[0]][s]
            dd1 = d_tbl[u_pos[1]][s]
            dd2 = d_tbl[u_pos[2]][s]
            dd3 = 0 if u_pos[3] == s else 1
            dd = (dd0, dd1, dd2, dd3)
            abba_raw = dd0 + 1.0
            abba_solo = abba_raw + l0 + (0.55 if dd0 == 2 else (0.95 if dd0 >= 3 else 0.0)) + 0.55 * u_load[0]
            p_any = 999.0
            p_na = 999.0
            pa_best = 1
            pb_best = 2
            p_raw_best = 99.0
            for a, b in ((0, 1), (0, 2), (0, 3), (1, 2), (1, 3), (2, 3)):
                da = dd[a]
                db = dd[b]
                if da == 0 and db == 0:
                    if lags[a] < lags[b]:
                        c = 1.0 + lags[a] + 0.55 * u_load[a]
                    else:
                        c = 1.0 + lags[b] + 0.55 * u_load[b]
                    raw_c = 1.0
                elif da == 0:
                    c = db + 1.0 + lags[b] + (0.40 if db >= 2 else 0.0) + 0.55 * u_load[b]
                    raw_c = db + 1.0
                elif db == 0:
                    c = da + 1.0 + lags[a] + (0.40 if da >= 2 else 0.0) + 0.55 * u_load[a]
                    raw_c = da + 1.0
                else:
                    lp = lags[a] if lags[a] > lags[b] else lags[b]
                    ml = u_load[a] if u_load[a] > u_load[b] else u_load[b]
                    c = da + db + 1.0 + lp + 0.55 * ml
                    raw_c = da + db + 1.0
                if c < p_any:
                    p_any = c
                    pa_best, pb_best = a, b
                    p_raw_best = raw_c
                if a >= 1 and c < p_na:
                    p_na = c
            if abba_solo <= p_any:
                if abba_solo < best_core:
                    best_core, best_pna, best_s, best_pa, best_pb, best_raw = abba_solo, p_na, s, 0, -1, abba_raw
            else:
                if p_any < best_core:
                    best_core, best_pna, best_s, best_pa, best_pb, best_raw = p_any, p_na, s, pa_best, pb_best, p_raw_best
        rem.remove(best_s)
        r_sum = d_tbl[p0][best_s] + d_tbl[p1][best_s] + d_tbl[p2][best_s] + (0 if p3 == best_s else 1)
        total += 0.85 * best_core + 0.15 * best_pna + 0.02 * r_sum
        if best_pb < 0:
            u_pos[0] = best_s
            u_load[0] += best_raw
        else:
            u_pos[best_pa] = best_s
            u_pos[best_pb] = best_s
            half = 0.5 * best_raw
            u_load[best_pa] += half
            u_load[best_pb] += half
    return total


def _zone_drag_single(
    n_clear_z: int,
    n_clut_z: int,
    n_blk_z: int,
    abba_guards_z: bool,
    z_needed: bool,
    z_rem: int,
    z_lock: bool,
    ov_not_none: bool,
    global_blk_rule: bool,
    crunch_mult: float,
    n_unseen_needed: int,
    telegraphed: bool = False,
    clut_horizon: float = 1.0,
    clean_no_blk: bool = False,
) -> float:
    """Dead-zone, forecast-aware & remaining-Slow-Down-aware board vulnerability drag for one Zone."""
    if n_blk_z == 0 and n_clut_z == 0:
        return 0.0
    if not z_needed and not global_blk_rule:
        return 0.0

    z_mult = crunch_mult * (1.15 if z_needed else 0.65)
    non_blk_z = n_clear_z + n_clut_z
    hits_to_close = (n_clear_z << 1) + n_clut_z
    drag = 0.0

    if n_blk_z:
        if non_blk_z == 0:
            if z_needed:
                if z_lock and not ov_not_none:
                    # Full unblock AP + turn-lag already paid by _unblock_plan_cost; keep residual friction only
                    drag += 0.85 * z_mult
                elif clean_no_blk:
                    drag += (2.4 if ov_not_none else 0.85) * z_mult
                else:
                    drag += ((3.1 if ov_not_none else 1.85) + (0.9 if z_lock else 0.0)) * z_mult
            elif ov_not_none and z_rem > 0:
                ov_w = 1.0 if z_rem >= 2 else 0.60
                drag += (2.4 if clean_no_blk else 3.1) * ov_w * z_mult
        elif z_lock:
            # Residual lockout friction only (unblock AP + turn-lag already paid by _unblock_plan_cost!)
            drag += (0.50 if non_blk_z == 1 else 0.40) * n_blk_z * z_mult
        elif clean_no_blk:
            # Unblock AP already paid by clean_house_to_win; only charge residual overflow proximity
            if ov_not_none and z_rem > 0 and non_blk_z == 1:
                rem_w = 1.0 if z_rem >= hits_to_close else (0.35 + 0.45 * (z_rem / hits_to_close))
                drag += 0.85 * n_blk_z * rem_w * z_mult
        elif not global_blk_rule:
            # No global Blocked rule: if 0 slows remain OR Clear fallback exists with <=1 slow left,
            # the Zone is mathematically unblockable — zero panic drag on redundant Blocked rooms!
            if z_rem >= 2 or (z_rem == 1 and n_clear_z == 0):
                rem_w = 1.0 if z_rem >= hits_to_close else (0.35 + 0.45 * (z_rem / hits_to_close))
                drag += (1.20 if non_blk_z == 1 else 0.35) * n_blk_z * rem_w * z_mult
        else:
            if z_rem > 0 and (ov_not_none or z_needed):
                rem_w = 1.0 if z_rem >= hits_to_close else (0.35 + 0.45 * (z_rem / hits_to_close))
                drag += (1.20 if non_blk_z == 1 else 0.35) * n_blk_z * rem_w * z_mult

    if n_clut_z and clut_horizon > 0.0:
        unguarded_z = n_clut_z - (1 if abba_guards_z else 0)
        # Under telegraphed Forecast, next event is already simulated exactly (no blind ambush!),
        # so unthreatened background Clutter needs less panicked proactive tidying.
        c_scale = clut_horizon * (0.40 if telegraphed else 1.0)
        if z_rem == 0:
            if n_clear_z == 0 and z_needed and n_unseen_needed > 0:
                drag += 0.15 * z_mult * c_scale
        elif clean_no_blk and not z_lock:
            # Strong Clutter Guard incentive (tiny drag when Abba guards vs high unguarded Clutter risk)
            clut_w = 0.85 if z_rem == 1 else 1.0
            base_c = 1.05 if non_blk_z == 1 else (0.72 if n_clear_z == 0 else 0.48)
            drag += (base_c * unguarded_z + (0.08 if abba_guards_z else 0.0)) * clut_w * z_mult * c_scale
        elif z_lock or global_blk_rule:
            clut_w = 0.85 if z_rem == 1 else 1.0
            base_c = 1.15 if non_blk_z == 1 else (0.75 if (z_lock or n_clear_z == 0) else 0.45)
            drag += (base_c * unguarded_z + (0.12 if abba_guards_z else 0.0)) * clut_w * z_mult * c_scale
        elif n_clear_z >= 1 and z_rem <= 1:
            drag += 0.08 * unguarded_z * z_mult * c_scale
        else:
            clut_w = 1.0 if z_rem >= hits_to_close else (0.45 + 0.45 * (z_rem / hits_to_close))
            if non_blk_z == 1:
                drag += (1.15 * unguarded_z + (0.15 if abba_guards_z else 0.0)) * clut_w * z_mult * c_scale
            elif n_clear_z == 0:
                drag += (0.65 * unguarded_z + (0.12 if abba_guards_z else 0.0)) * clut_w * z_mult * c_scale
            else:
                drag += (0.25 * unguarded_z + (0.05 if abba_guards_z else 0.0)) * clut_w * z_mult * c_scale

    return drag


_RS_FLAGS_CACHE: dict[int, tuple[Any, tuple[bool, bool, bool, bool, bool, bool, bool, int | None, int | None, bool, bool, int | None, bool]]] = {}
_UNSEEN_AVG_CACHE: dict[int, float] = {}


def _get_rs_flags(
    rs: Any,
) -> tuple[bool, bool, bool, bool, bool, bool, bool, int | None, int | None, bool, bool, int | None, bool]:
    """Return cached constant per-RuleSet flags tuple via O(1) id(rs) lookup."""
    rid = id(rs)
    entry = _RS_FLAGS_CACHE.get(rid)
    if entry is not None and entry[0] is rs:
        return entry[1]
    z_lock = rs.zone_blocked_lockout
    clean_no_blk = rs.clean_house_to_win == "NO_BLOCKED"
    ov_not_none = rs.zone_overflow_rule != "NONE"
    tele = rs.telegraphed_next_event
    global_blk_rule = (
        rs.max_blocked_meltdown is not None
        or rs.clean_house_to_win != "NONE"
        or rs.end_of_round_blocked_tax_threshold is not None
        or ov_not_none
    )
    bsm = rs.blocked_stops_movement
    prio_not_none = rs.priority_leftmost_mission != "NONE"
    has_any_gate = z_lock or global_blk_rule or bsm or prio_not_none
    blk_prepaid = z_lock or clean_no_blk
    flags = (
        z_lock,
        clean_no_blk,
        ov_not_none,
        tele,
        global_blk_rule,
        has_any_gate,
        blk_prepaid,
        rs.errand_carry_limit,
        rs.toolbox_cap,
        bsm,
        prio_not_none,
        rs.event_draw_on_clock_remaining,
        rs.extra_event_on_mekimi_turn,
    )
    if len(_RS_FLAGS_CACHE) > 256:
        _RS_FLAGS_CACHE.clear()
    _RS_FLAGS_CACHE[rid] = (rs, flags)
    return flags


def _evaluate_budget(
    fs: FastState,
    early_reveal_bonus: float,
) -> tuple[float, int, int]:
    """O(1) effective Action Budget B(s). Returns (budget, rem_turns, act_h)."""
    rs = fs.ruleset
    if fs.phase == "TURN":
        rem_turns_this_round = 5 - fs.turn_in_round
        mommy_this_round = 1 if fs.turn_in_round <= 3 else 0
        act_h = fs.active_helper
    else:
        if fs.turn_in_round < 4:
            rem_turns_this_round = 4 - fs.turn_in_round
            mommy_this_round = 1 if fs.turn_in_round < 3 else 0
            act_h = (fs.active_helper + 1) & 3
        else:
            rem_turns_this_round = 0
            mommy_this_round = 0
            act_h = 0

    full_rounds_after = (fs.clock_remaining - 1) + fs.clock_shields_count
    if full_rounds_after < 0:
        full_rounds_after = 0
    rem_turns = rem_turns_this_round + 4 * full_rounds_after
    mommy_turns = mommy_this_round + full_rounds_after

    budget = 2.0 * rem_turns + 0.75 * mommy_turns + early_reveal_bonus

    ic, ss, av = fs.ready_tools
    if (ic or ss or av) and rem_turns > 0:
        util_scale = 1.0 if rem_turns >= 4 else (rem_turns * 0.25)
        tcap = rs.toolbox_cap
        cap_drag = 0.45 if (tcap is not None and (ic + ss + av) >= tcap) else 0.0
        if ic > 0:
            budget += ((1.75 - cap_drag) + (ic - 1) * 1.15) * util_scale
        if ss > 0:
            budget += ((1.55 - cap_drag) + (ss - 1) * 1.05) * util_scale
        if av > 0:
            budget += (7.35 - cap_drag) + (av - 1) * 7.65
    return budget, rem_turns, act_h


def _evaluate_stage1_core(
    fs: FastState,
    obs_time_flies_in_deck: bool,
    early_reveal_bonus: float,
    zone_eval_cache: dict[tuple[Any, ...], tuple[Any, ...]] | None,
    zone_rem_slows: tuple[int, int, int, int],
    row_cache: dict[tuple[int, ...], tuple[int, int, tuple[tuple[int, float], ...], int]] | None = None,
) -> tuple[float, float, int, int]:
    """Ultra-fast O(4-zone) Stage-1 B(s), H(s) core returning (budget, H, active_mission_zones, blocked_n)."""
    rs = fs.ruleset
    (
        z_lock,
        clean_no_blk,
        ov_not_none,
        tele,
        global_blk_rule,
        has_any_gate,
        blk_prepaid,
        carry_lim,
        tcap,
        bsm,
        prio_not_none,
        crunch_clk,
        extra_mek,
    ) = _get_rs_flags(rs)

    tir = fs.turn_in_round
    if fs.phase == "TURN":
        rem_turns_this_round = 5 - tir
        mommy_this_round = 1 if tir <= 3 else 0
        act_h = fs.active_helper
    elif tir < 4:
        rem_turns_this_round = 4 - tir
        mommy_this_round = 1 if tir < 3 else 0
        act_h = (fs.active_helper + 1) & 3
    else:
        rem_turns_this_round = 0
        mommy_this_round = 0
        act_h = 0

    full_rounds_after = (fs.clock_remaining - 1) + fs.clock_shields_count
    if full_rounds_after < 0:
        full_rounds_after = 0
    rem_turns = rem_turns_this_round + (full_rounds_after << 2)
    budget = 2.0 * rem_turns + 0.75 * (mommy_this_round + full_rounds_after) + early_reveal_bonus

    ic, ss, av = fs.ready_tools
    if (ic or ss or av) and rem_turns > 0:
        util_scale = 1.0 if rem_turns >= 4 else (rem_turns * 0.25)
        cap_drag = 0.45 if (tcap is not None and (ic + ss + av) >= tcap) else 0.0
        if ic > 0:
            budget += ((1.75 - cap_drag) + (ic - 1) * 1.15) * util_scale
        if ss > 0:
            budget += ((1.55 - cap_drag) + (ss - 1) * 1.05) * util_scale
        if av > 0:
            budget += (7.35 - cap_drag) + (av - 1) * 7.65

    layout = fs.layout
    mask = fs.rooms_mask
    hp = fs.helper_pos
    c0, c1, c2, c3 = fs.carried_errands

    if rem_turns >= 4:
        clut_horizon = 1.0
        final_round_no_av = False
        zk: tuple[Any, ...] = (mask, hp)
    else:
        clut_horizon = 0.0 if rem_turns <= 1 else (0.35 if rem_turns == 2 else 0.70)
        final_round_no_av = full_rounds_after == 0 and av == 0 and rem_turns_this_round > 0
        zk = (mask, hp, rem_turns, 1 if final_round_no_av else 0)
    has_snack = ss > 0
    cached_z = zone_eval_cache.get(zk) if zone_eval_cache is not None else None
    if cached_z is not None:
        (
            tc_best,
            err_best,
            h_err_best,
            dn1_sum,
            dn0_t,
            dd_t,
            all_blk_z_mask,
            all_blk_u_t,
            blocked_n,
            cluttered_n,
        ) = cached_z
    else:
        p0, p1, p2_h, p3 = hp
        z_slots = layout.zone_slots
        d_n0 = MANHATTAN_DIST[p0]
        d_n1 = MANHATTAN_DIST[p1]
        d_n2 = MANHATTAN_DIST[p2_h]

        dk: tuple[Any, ...] = (-1, mask, p0) if rem_turns >= 4 else (-1, mask, p0, rem_turns)
        cached_drag = zone_eval_cache.get(dk) if zone_eval_cache is not None else None
        need_drag = cached_drag is None
        if cached_drag is not None:
            dn1_sum, dn0_t, dd_t, blocked_n, cluttered_n = cached_drag
        else:
            blocked_n = (mask & BLOCKED_BITS_MASK).bit_count()
            cluttered_n = (mask & CLUTTERED_BITS_MASK).bit_count()
            dn1_sum = 0.0
            dn0_l = [0.0, 0.0, 0.0, 0.0]
            dd_l = [0.0, 0.0, 0.0, 0.0]

        tc_l = [99.0, 99.0, 99.0, 99.0]
        err_l = [99.0, 99.0, 99.0, 99.0]
        h0_l = [99.0, 99.0, 99.0, 99.0]
        h1_l = [99.0, 99.0, 99.0, 99.0]
        h2_l = [99.0, 99.0, 99.0, 99.0]
        h3_l = [99.0, 99.0, 99.0, 99.0]
        all_blk_z_mask = 0
        all_blk_u_l = [0.0, 0.0, 0.0, 0.0]

        for z in range(4):
            best_tc_z = 99.0
            b0 = 99.0
            b1 = 99.0
            b2 = 99.0
            b3 = 99.0
            n_clear_z = 0
            n_clut_z = 0
            n_blk_z = 0
            abba_guards_z = False
            for s in z_slots[z]:
                st = (mask >> (s << 1)) & 3
                dd0 = d_n0[s]
                dd1 = d_n1[s]
                dd2 = d_n2[s]
                dd3 = 0 if p3 == s else 1
                if dd0 <= dd1:
                    a, b = dd0, dd1
                else:
                    a, b = dd1, dd0
                if dd2 < a:
                    b = a
                    a = dd2
                elif dd2 < b:
                    b = dd2
                if dd3 < a:
                    b = a
                    a = dd3
                elif dd3 < b:
                    b = dd3

                if st == 0:
                    n_clear_z += 1
                    tc_c = a + b
                    prep_n = 0.0
                    prep_m = 0.0
                elif st == 1:
                    n_clut_z += 1
                    if p0 == s:
                        abba_guards_z = True
                    tc_nael = dd1 + (dd0 if dd0 <= dd2 and dd0 <= dd3 else (dd2 if dd2 <= dd3 else dd3))
                    tc_norm = a + b + 1.0
                    tc_c = tc_nael if tc_nael < tc_norm else tc_norm
                    prep_n = 1.0
                    prep_m = 0.0
                else:
                    n_blk_z += 1
                    if blk_prepaid:
                        # Mandatory unblock is already priced by _unblock_plan_cost — don't double-charge!
                        tc_c = a + b
                        prep_n = 0.0
                        prep_m = 0.0
                    else:
                        tc_c = a + b + 1.0
                        prep_n = 2.2
                        prep_m = 2.2

                if tc_c < best_tc_z:
                    best_tc_z = tc_c
                c0_v = dd0 + prep_n
                c1_v = dd1 + prep_n
                c2_v = dd2 + prep_m
                c3_v = dd3 + prep_n
                if c0_v < b0:
                    b0 = c0_v
                if c1_v < b1:
                    b1 = c1_v
                if c2_v < b2:
                    b2 = c2_v
                if c3_v < b3:
                    b3 = c3_v

            tc_l[z] = best_tc_z
            h0_l[z] = b0
            h1_l[z] = b1
            h2_l[z] = b2
            h3_l[z] = b3
            m01 = b0 if b0 < b1 else b1
            m23 = b2 if b2 < b3 else b3
            err_l[z] = m01 if m01 < m23 else m23

            if not blk_prepaid and n_clear_z == 0 and n_clut_z == 0 and n_blk_z > 0:
                all_blk_z_mask |= 1 << z
                best_u = 99.0
                for s in z_slots[z]:
                    u_s = _unblock_plan_cost((s,), hp, act_h, final_round_no_av, has_snack)
                    if u_s < best_u:
                        best_u = u_s
                all_blk_u_l[z] = best_u

            if need_drag and (n_blk_z or n_clut_z):
                zr = zone_rem_slows[z]
                d1 = _zone_drag_single(
                    n_clear_z, n_clut_z, n_blk_z, abba_guards_z,
                    True, zr, z_lock, ov_not_none, global_blk_rule, 1.0, 1,
                    tele, clut_horizon, clean_no_blk,
                )
                dn1_sum += d1
                if zr == 0 and n_clear_z == 0 and n_clut_z > 0:
                    dn0_l[z] = _zone_drag_single(
                        n_clear_z, n_clut_z, n_blk_z, abba_guards_z,
                        True, zr, z_lock, ov_not_none, global_blk_rule, 1.0, 0,
                        tele, clut_horizon, clean_no_blk,
                    )
                else:
                    dn0_l[z] = d1
                if global_blk_rule:
                    dd_l[z] = _zone_drag_single(
                        n_clear_z, n_clut_z, n_blk_z, abba_guards_z,
                        False, zr, z_lock, ov_not_none, global_blk_rule, 1.0, 0,
                        tele, clut_horizon, clean_no_blk,
                    )

        tc_best = (tc_l[0], tc_l[1], tc_l[2], tc_l[3])
        err_best = (err_l[0], err_l[1], err_l[2], err_l[3])
        h_err_best = (
            (h0_l[0], h0_l[1], h0_l[2], h0_l[3]),
            (h1_l[0], h1_l[1], h1_l[2], h1_l[3]),
            (h2_l[0], h2_l[1], h2_l[2], h2_l[3]),
            (h3_l[0], h3_l[1], h3_l[2], h3_l[3]),
        )
        if need_drag:
            dn0_t = (dn0_l[0], dn0_l[1], dn0_l[2], dn0_l[3])
            dd_t = (dd_l[0], dd_l[1], dd_l[2], dd_l[3])
            if zone_eval_cache is not None:
                zone_eval_cache[dk] = (dn1_sum, dn0_t, dd_t, blocked_n, cluttered_n)
        all_blk_u_t = (all_blk_u_l[0], all_blk_u_l[1], all_blk_u_l[2], all_blk_u_l[3])
        if zone_eval_cache is not None:
            zone_eval_cache[zk] = (
                tc_best,
                err_best,
                h_err_best,
                dn1_sum,
                dn0_t,
                dd_t,
                all_blk_z_mask,
                all_blk_u_t,
                blocked_n,
                cluttered_n,
            )

    mom_best = h_err_best[2]
    ce_ez = CHORE_END_ZONE
    ce_sz = CHORE_START_ZONE
    ce_is_e = CHORE_IS_ERRAND

    h_vis = 0.0
    total_carried = 0
    active_mission_zones = 0
    mom_free_left = 1

    if c2 or c3 or c0 or c1:
        carry_lim = rs.errand_carry_limit
        mom_seq_pen = 0.30 if (carry_lim is not None and len(c2) >= carry_lim) else 0.0
        p2 = hp[2]
        mom_lag = 0.15 * ((2 - act_h) & 3)
        if c2:
            total_carried += len(c2)
            for cid in c2:
                ez = ce_ez[cid]
                active_mission_zones |= 1 << ez
                if mom_free_left:
                    h_vis += mom_best[ez] + 0.25 + mom_lag
                    mom_free_left = 0
                else:
                    h_vis += mom_best[ez] + 0.95 + mom_lag
        if c3:
            total_carried += len(c3)
            hb_3 = h_err_best[3]
            lag_3 = 0.15 * ((3 - act_h) & 3)
            d_meet = 0 if hp[3] == p2 else 1
            for cid in c3:
                ez = ce_ez[cid]
                active_mission_zones |= 1 << ez
                hbv = hb_3[ez]
                c_d = hbv + 1.0 + lag_3
                if hbv > 0.0:
                    c_m = d_meet + mom_best[ez] + (0.45 if mom_free_left else 1.15) + mom_lag + mom_seq_pen
                    if c_m < c_d:
                        h_vis += c_m
                        mom_free_left = 0
                        continue
                h_vis += c_d
        if c0:
            total_carried += len(c0)
            hb_0 = h_err_best[0]
            lag_0 = 0.15 * ((0 - act_h) & 3)
            d_meet = MANHATTAN_DIST[hp[0]][p2]
            for cid in c0:
                ez = ce_ez[cid]
                active_mission_zones |= 1 << ez
                hbv = hb_0[ez]
                c_d = hbv + 1.0 + lag_0
                if hbv > 0.0:
                    c_m = d_meet + mom_best[ez] + (0.45 if mom_free_left else 1.15) + mom_lag + mom_seq_pen
                    if c_m < c_d:
                        h_vis += c_m
                        mom_free_left = 0
                        continue
                h_vis += c_d
        if c1:
            total_carried += len(c1)
            hb_1 = h_err_best[1]
            lag_1 = 0.15 * ((1 - act_h) & 3)
            d_meet = MANHATTAN_DIST[hp[1]][p2]
            for cid in c1:
                ez = ce_ez[cid]
                active_mission_zones |= 1 << ez
                hbv = hb_1[ez]
                c_d = hbv + 1.0 + lag_1
                if hbv > 0.0:
                    c_m = d_meet + mom_best[ez] + (0.45 if mom_free_left else 1.15) + mom_lag + mom_seq_pen
                    if c_m < c_d:
                        h_vis += c_m
                        mom_free_left = 0
                        continue
                h_vis += c_d
        if final_round_no_av:
            str_pen = 5.0 if rem_turns_this_round <= 1 else 1.5
            if c0 and act_h > 0:
                h_vis += str_pen * len(c0)
            if c1 and act_h > 1:
                h_vis += str_pen * len(c1)
            if c2 and act_h > 2:
                h_vis += str_pen * len(c2)

    cr = fs.chore_row
    if cr:
        rc = row_cache.get(cr) if row_cache is not None else None
        if rc is None:
            tc_zm = 0
            tc_cnt = 0
            row_act = 0
            err_l_r: list[tuple[int, float]] = []
            for cid in cr:
                if ce_is_e[cid]:
                    sz = ce_sz[cid]
                    ez = ce_ez[cid]
                    row_act |= (1 << sz) | (1 << ez)
                    err_l_r.append((sz, 1.5 if sz != ez else 0.0))
                else:
                    z = ce_sz[cid]
                    zb = 1 << z
                    row_act |= zb
                    tc_zm |= zb
                    tc_cnt += 1
            rc = (tc_zm, tc_cnt, tuple(err_l_r), row_act)
            if row_cache is not None:
                row_cache[cr] = rc
        tc_zm, tc_cnt, err_info, row_act = rc
        active_mission_zones |= row_act
        if tc_cnt:
            h_vis += tc_cnt
            if tc_zm & 1:
                h_vis += tc_best[0]
            if tc_zm & 2:
                h_vis += tc_best[1]
            if tc_zm & 4:
                h_vis += tc_best[2]
            if tc_zm & 8:
                h_vis += tc_best[3]
        for sz, extra_z in err_info:
            c_mom = mom_best[sz] + (1.25 if mom_free_left else 1.85) + extra_z
            c_any = err_best[sz] + 2.0 + extra_z
            if c_mom < c_any:
                h_vis += c_mom
                mom_free_left = 0
            else:
                h_vis += c_any

    if not blk_prepaid and (all_blk_z_mask & active_mission_zones):
        ab_act = all_blk_z_mask & active_mission_zones
        if ab_act & 1:
            h_vis += all_blk_u_t[0]
        if ab_act & 2:
            h_vis += all_blk_u_t[1]
        if ab_act & 4:
            h_vis += all_blk_u_t[2]
        if ab_act & 8:
            h_vis += all_blk_u_t[3]

    n_unseen = fs.chore_deck_count + fs.pending_refills
    h_unseen = n_unseen * 2.85 - 0.25 * fs.done_mask.bit_count() - 0.14 * total_carried

    eff_shields = (
        fs.clock_shields_count - 1
        if (tir == 4 and fs.phase != "TURN" and fs.clock_shields_count > 0)
        else fs.clock_shields_count
    )

    # Zero-overhead fast path when no house-rule gates or multi-event rules are active (e.g. v3_official)
    if not has_any_gate and crunch_clk is None and not extra_mek:
        h_drag = 0.0
        if cluttered_n or blocked_n:
            if n_unseen > 0:
                h_drag = dn1_sum
            else:
                h_drag = (
                    (dn0_t[0] if (active_mission_zones & 1) else dd_t[0])
                    + (dn0_t[1] if (active_mission_zones & 2) else dd_t[1])
                    + (dn0_t[2] if (active_mission_zones & 4) else dd_t[2])
                    + (dn0_t[3] if (active_mission_zones & 8) else dd_t[3])
                )
        tf_extra = (
            1.75 * (1.0 if rem_turns >= fs.event_deck_count else rem_turns / fs.event_deck_count)
            if (obs_time_flies_in_deck and eff_shields == 0 and fs.event_deck_count > 0)
            else 0.0
        )
        return budget, h_vis + h_unseen + h_drag + tf_extra, active_mission_zones, blocked_n

    in_crunch_now, ev_before_eor, norm_turns_to_crunch, rem_event_draws, crunch_mult = _crunch_event_metrics(
        fs.clock_remaining,
        fs.clock_shields_count,
        rem_turns_this_round,
        full_rounds_after,
        crunch_clk,
        extra_mek,
    )

    h_drag = 0.0
    if cluttered_n or blocked_n:
        if n_unseen > 0:
            h_drag = dn1_sum * crunch_mult
        else:
            h_drag = (
                (dn0_t[0] if (active_mission_zones & 1) else dd_t[0])
                + (dn0_t[1] if (active_mission_zones & 2) else dd_t[1])
                + (dn0_t[2] if (active_mission_zones & 4) else dd_t[2])
                + (dn0_t[3] if (active_mission_zones & 8) else dd_t[3])
            ) * crunch_mult

    next_tir = tir if fs.phase == "TURN" else (tir + 1 if tir < 4 else 1)

    # Rule-derived helper-distance unblock costs & Crunch/Tax gates (aligned with Stage-2!)
    h_gates = 0.0
    if crunch_clk is not None:
        m_left_cr = len(cr) + n_unseen + total_carried
        if m_left_cr > 0:
            est_turns = 1.40 * m_left_cr
            if est_turns > rem_turns:
                est_turns = float(rem_turns)
            exp_crunch_t = est_turns - norm_turns_to_crunch
            if exp_crunch_t > 0.0:
                h_gates += exp_crunch_t * (0.55 if rs.end_of_round_blocked_tax_threshold is not None else 0.35)

    if rs.max_blocked_meltdown is not None and rs.max_blocked_meltdown - blocked_n <= 0:
        return (0.0, 999.0, active_mission_zones, blocked_n)

    eor_thresh = rs.end_of_round_blocked_tax_threshold
    tax_fatal = (fs.clock_remaining + fs.clock_shields_count) <= 2

    gk: tuple[Any, ...] | None = None
    cached_g: tuple[Any, ...] | None = None
    if zone_eval_cache is not None:
        m_bkt = 0
        if clean_no_blk and blocked_n > 0:
            m_l = len(cr) + n_unseen + total_carried
            m_bkt = 0 if m_l <= 3 else (1 if m_l <= 6 else 2)
        gk = (
            -2,
            mask,
            hp,
            active_mission_zones if z_lock else 0,
            1 if (n_unseen > 0 and z_lock) else 0,
            fs.clock_remaining if (eor_thresh is not None or crunch_clk is not None) else 0,
            fs.clock_shields_count if (eor_thresh is not None or crunch_clk is not None) else 0,
            1 if has_snack else 0,
            rem_turns_this_round,
            1 if final_round_no_av else 0,
            m_bkt,
        )
        cached_g = zone_eval_cache.get(gk)

    if cached_g is not None:
        h_gates += cached_g[0]
    else:
        g_add = 0.0
        if blocked_n > 0 and (
            z_lock
            or rs.clean_house_to_win != "NONE"
            or rs.max_blocked_meltdown is not None
            or eor_thresh is not None
        ):
            all_blk_slots = [s for s in range(9) if ((mask >> (s << 1)) & 3) == 2]
            locked_active: list[int] = []
            locked_inactive: list[int] = []
            if z_lock:
                rzs = layout.room_zones
                for s in all_blk_slots:
                    if active_mission_zones & (1 << rzs[s]):
                        locked_active.append(s)
                    else:
                        locked_inactive.append(s)
                if locked_active:
                    g_add += _unblock_plan_cost(locked_active, hp, act_h, final_round_no_av, has_snack)
                if locked_inactive and n_unseen > 0:
                    g_add += 0.35 * _unblock_plan_cost(locked_inactive, hp, act_h, False, has_snack)

            if clean_no_blk:
                extra_ch = locked_inactive if z_lock else all_blk_slots
                if extra_ch:
                    m_left = len(cr) + n_unseen + total_carried
                    if final_round_no_av or m_left <= 3 or full_rounds_after <= 1:
                        ch_w = 1.05
                    elif m_left <= 6:
                        ch_w = 0.95
                    else:
                        ch_w = 0.85
                    if z_lock and n_unseen > 0:
                        ch_w *= 0.75
                    g_add += _unblock_plan_cost(extra_ch, hp, act_h, final_round_no_av, has_snack) * ch_w
                elif z_lock:
                    g_add += 0.15 * len(locked_active)
            elif rs.clean_house_to_win == "MAX_1_BLOCKED" and blocked_n > 1:
                ranked_b = sorted(
                    all_blk_slots,
                    key=lambda s: _unblock_plan_cost((s,), hp, act_h, final_round_no_av, has_snack),
                )
                need_b = ranked_b[: blocked_n - 1]
                if z_lock:
                    la_set = set(locked_active)
                    need_b = [s for s in need_b if s not in la_set]
                if need_b:
                    g_add += _unblock_plan_cost(need_b, hp, act_h, final_round_no_av, has_snack) * 1.05

            if rs.max_blocked_meltdown is not None:
                slack_md = rs.max_blocked_meltdown - blocked_n
                if slack_md == 1:
                    unguarded_clut = cluttered_n - (1 if ((mask >> (hp[0] << 1)) & 3) == 1 else 0)
                    best_b = min(all_blk_slots, key=lambda s: _unblock_plan_cost((s,), hp, act_h))
                    g_add += (3.8 + 1.6 * unguarded_clut) * crunch_mult + 0.60 * _unblock_plan_cost((best_b,), hp, act_h)
                elif slack_md == 2:
                    unguarded_clut = cluttered_n - (1 if ((mask >> (hp[0] << 1)) & 3) == 1 else 0)
                    best_b = min(all_blk_slots, key=lambda s: _unblock_plan_cost((s,), hp, act_h))
                    g_add += (1.3 + 0.50 * unguarded_clut) * crunch_mult + 0.25 * _unblock_plan_cost((best_b,), hp, act_h)

            if eor_thresh is not None and rem_turns_this_round > 0:
                tax_pen = (
                    22.0
                    if tax_fatal
                    else (
                        11.25
                        if (crunch_clk is not None and fs.clock_remaining + fs.clock_shields_count == crunch_clk + 1)
                        else 8.75
                    )
                )
                unguarded_clut = cluttered_n - (1 if ((mask >> (hp[0] << 1)) & 3) == 1 else 0)
                urg = 0.45 + 0.18 * (next_tir - 1)
                crunch_tax_m = 1.65 if in_crunch_now else 1.0
                tax_scale = 1.45 if tax_fatal else 1.0
                if blocked_n >= eor_thresh:
                    need_tax = blocked_n - eor_thresh + 1
                    ranked_b = sorted(
                        all_blk_slots,
                        key=lambda s: _unblock_plan_cost((s,), hp, act_h, True, has_snack),
                    )
                    u_tax = _unblock_plan_cost(ranked_b[:need_tax], hp, act_h, True, has_snack)
                    eff_pen = u_tax + 1.0
                    if eff_pen < tax_pen:
                        g_add += eff_pen
                        if blocked_n == eor_thresh and unguarded_clut > 0 and in_crunch_now:
                            g_add += min(tax_pen - eff_pen, 0.55 * unguarded_clut * urg * crunch_tax_m)
                    else:
                        g_add += tax_pen
                elif blocked_n == eor_thresh - 1:
                    if unguarded_clut > 0:
                        g_add += (1.30 + 0.55 * unguarded_clut) * urg * crunch_tax_m * tax_scale
                    elif in_crunch_now:
                        g_add += 0.95 * urg * crunch_tax_m * tax_scale
                    else:
                        g_add += 1.30 * urg
                    if in_crunch_now:
                        min_ub = min(_unblock_plan_cost((s,), hp, act_h, True, has_snack) for s in all_blk_slots)
                        g_add += 0.22 * (min_ub if min_ub < 9.0 else 9.0)
                elif blocked_n == eor_thresh - 2 and in_crunch_now and unguarded_clut >= 2:
                    g_add += 0.40 * (unguarded_clut - 1) * urg * tax_scale
        else:
            if rs.max_blocked_meltdown is not None:
                slack_md = rs.max_blocked_meltdown - blocked_n
                if slack_md == 1:
                    unguarded_clut = cluttered_n - (1 if ((mask >> (hp[0] << 1)) & 3) == 1 else 0)
                    g_add += (3.8 + 1.6 * unguarded_clut) * crunch_mult
                elif slack_md == 2:
                    unguarded_clut = cluttered_n - (1 if ((mask >> (hp[0] << 1)) & 3) == 1 else 0)
                    g_add += (1.3 + 0.50 * unguarded_clut) * crunch_mult
            if eor_thresh is not None and rem_turns_this_round > 0:
                unguarded_clut = cluttered_n - (1 if ((mask >> (hp[0] << 1)) & 3) == 1 else 0)
                urg = 0.45 + 0.18 * (next_tir - 1)
                crunch_tax_m = 1.65 if in_crunch_now else 1.0
                tax_scale = 1.45 if tax_fatal else 1.0
                if blocked_n == eor_thresh - 1:
                    g_add += (1.30 + 0.55 * unguarded_clut) * urg * crunch_tax_m * tax_scale
                elif blocked_n == eor_thresh - 2 and in_crunch_now and unguarded_clut >= 2:
                    g_add += 0.40 * (unguarded_clut - 1) * urg * tax_scale

        if rs.blocked_stops_movement:
            for h in range(4):
                if ((mask >> (hp[h] << 1)) & 3) == 2:
                    g_add += 1.0 if h == 0 else 1.8

        h_gates += g_add
        if gk is not None and zone_eval_cache is not None:
            zone_eval_cache[gk] = (g_add,)

    if (
        rs.priority_leftmost_mission != "NONE"
        and fs.priority_chore_id is not None
        and fs.priority_chore_id in fs.chore_row
    ):
        base_pen = 4.2 if rs.priority_leftmost_mission == "EOR_CLOCK_FLIP" else 2.6
        h_gates += base_pen * (0.35 + 0.25 * (next_tir - 1))

    tf_extra = (
        1.75 * (1.0 if rem_event_draws >= fs.event_deck_count else rem_event_draws / fs.event_deck_count)
        if (obs_time_flies_in_deck and eff_shields == 0 and fs.event_deck_count > 0)
        else 0.0
    )

    return budget, h_vis + h_unseen + h_drag + tf_extra + h_gates, active_mission_zones, blocked_n


def _evaluate_stage1_fast(
    fs: FastState,
    obs_time_flies_in_deck: bool,
    early_reveal_bonus: float,
    zone_eval_cache: dict[tuple[int, tuple[int, int, int, int]], tuple[Any, ...]] | None = None,
    zone_rem_slows: tuple[int, int, int, int] | None = None,
) -> tuple[float, float]:
    """Ultra-fast O(4-zone) Stage-1 B(s), H(s) approximation with per-turn (mask, pos) caching!"""
    rem_s = zone_rem_slows if zone_rem_slows is not None else (4, 4, 4, 4)
    b, h, _, _ = _evaluate_stage1_core(fs, obs_time_flies_in_deck, early_reveal_bonus, zone_eval_cache, rem_s)
    return b, h


def evaluate_state_budget_and_work(
    fs: FastState,
    obs_seen_mask: int,
    obs_time_flies_in_deck: bool,
    *,
    early_reveal_bonus: float = 0.0,
    joint_detail: bool = True,
    zone_rem_slows: tuple[int, int, int, int] | None = None,
) -> tuple[float, float]:
    """Compute effective Action Budget B(s) and Joint Work H(s) on a post-advance state."""
    if not joint_detail:
        return _evaluate_stage1_fast(
            fs, obs_time_flies_in_deck, early_reveal_bonus, None, zone_rem_slows
        )

    budget, rem_turns, act_h = _evaluate_budget(fs, early_reveal_bonus)
    h_board = _evaluate_joint_work_only(fs, obs_seen_mask, act_h, zone_rem_slows)
    if obs_time_flies_in_deck and fs.clock_shields_count == 0 and fs.event_deck_count > 0:
        h_board += 1.75 * (1.0 if rem_turns >= fs.event_deck_count else (rem_turns / fs.event_deck_count))
    return budget, h_board


def _evaluate_joint_work_only(
    fs: FastState,
    obs_seen_mask: int,
    act_h: int,
    zone_rem_slows: tuple[int, int, int, int] | None = None,
    meta_out: list[Any] | None = None,
    mask_override: int = -1,
) -> float:
    """Full joint 4-Helper work estimator H*(s) (excluding TF clock drag so TF hits K cache!)."""
    rs = fs.ruleset
    (
        z_lock,
        clean_no_blk,
        ov_not_none,
        tele,
        global_blk_rule,
        has_any_gate,
        blk_prepaid,
        carry_lim,
        _tcap,
        bsm,
        prio_not_none,
        crunch_clk,
        extra_mek,
    ) = _get_rs_flags(rs)

    layout = fs.layout
    mask = fs.rooms_mask if mask_override < 0 else mask_override
    hp = fs.helper_pos
    ce = fs.carried_errands
    z_slots = layout.zone_slots
    h_dist = HELPER_DIST
    r_dist = RELAY_DIST
    ce_ez = CHORE_END_ZONE
    ce_sz = CHORE_START_ZONE
    ce_is_e = CHORE_IS_ERRAND

    tir = fs.turn_in_round
    if fs.phase == "TURN":
        rem_turns_this_round = 5 - tir
    elif tir < 4:
        rem_turns_this_round = 4 - tir
    else:
        rem_turns_this_round = 0
    full_rounds_after = (fs.clock_remaining - 1) + fs.clock_shields_count
    if full_rounds_after < 0:
        full_rounds_after = 0
    rem_turns = rem_turns_this_round + (full_rounds_after << 2)
    clut_horizon = 1.0 if rem_turns >= 4 else (0.0 if rem_turns <= 1 else (0.35 if rem_turns == 2 else 0.70))

    vpos = [hp[0], hp[1], hp[2], hp[3]]
    loads = [0.0, 0.0, 0.0, 0.0]
    lags = (
        0.35 * ((0 - act_h) & 3),
        0.35 * ((1 - act_h) & 3),
        0.35 * ((2 - act_h) & 3),
        0.35 * ((3 - act_h) & 3),
    )
    rsts = (
        mask & 3,
        (mask >> 2) & 3,
        (mask >> 4) & 3,
        (mask >> 6) & 3,
        (mask >> 8) & 3,
        (mask >> 10) & 3,
        (mask >> 12) & 3,
        (mask >> 14) & 3,
        (mask >> 16) & 3,
    )
    # Effective room states for mission pricing: lazy copy on first mutation (zero alloc on v3_official!).
    if blk_prepaid and (mask & BLOCKED_BITS_MASK):
        eff_rst: Any = [0 if r == 2 else r for r in rsts]
    else:
        eff_rst = rsts

    h_vis = 0.0
    active_mission_zones = 0

    # A) Carried Errands — price Mommy (h=2) FIRST, then Mekimi (h=3), then Abba (h=0), Nael (h=1)
    #    so hypothetical relays never overwrite vpos[2]/vpos[3] before their own errands are priced!
    #    Honest 1 Free Errand/turn budget on Mommy (1st gets 0.25 AP; additional errands pay 0.95 AP).
    mom_free_left = 1
    mom_vpos_own = hp[2]
    total_carried = 0
    if ce[2] or ce[3] or ce[0] or ce[1]:
        fr_no_av_a = full_rounds_after == 0 and fs.ready_tools[2] == 0
        mom_seq_pen = 0.30 if (carry_lim is not None and len(ce[2]) >= carry_lim) else 0.0
        mek_seq_pen = 0.30 if (carry_lim is not None and len(ce[3]) >= carry_lim) else 0.0
        for h in (2, 3, 0, 1):
            h_err = ce[h]
            if not h_err:
                continue
            n_he = len(h_err)
            total_carried += n_he
            h_is_mek = 1 if h == 3 else 0
            dh = h_dist[h]
            if n_he == 1:
                h_err_ord: tuple[int, ...] | list[int] = h_err
            elif n_he == 2:
                dh_cur = dh[vpos[h]]
                c_a, c_b = h_err[0], h_err[1]
                da = 9
                for s in z_slots[ce_ez[c_a]]:
                    d_s = dh_cur[s]
                    if d_s < da:
                        da = d_s
                db = 9
                for s in z_slots[ce_ez[c_b]]:
                    d_s = dh_cur[s]
                    if d_s < db:
                        db = d_s
                h_err_ord = (c_b, c_a) if db < da else h_err
            else:
                dh_cur = dh[vpos[h]]
                h_err_ord = sorted(
                    h_err,
                    key=lambda cid: min(dh_cur[s] for s in z_slots[ce_ez[cid]]),
                )
            h_stranded = fr_no_av_a and (rem_turns_this_round == 0 or h < act_h)
            for cid in h_err_ord:
                ez = ce_ez[cid]
                active_mission_zones |= 1 << ez
                slots = z_slots[ez]
                best_obj = 999.0
                best_raw = 999.0
                best_dest = slots[0]
                best_runner = h
                best_split = False
                best_used_mf = False
                p_h = vpos[h]
                lh_base = loads[h] + lags[h]
                dh_p = dh[p_h]

                if h_stranded:
                    # Helper h has 0 turns left in the final round (0 Aviels): a still-acting
                    # helper r >= act_h must travel to hp[h], take the errand, and deliver it!
                    if rem_turns_this_round > 0:
                        for r in range(act_h, 4):
                            dr = h_dist[r]
                            d_to_h = dr[vpos[r]][p_h]
                            dr_from_h = dr[p_h]
                            is_mom_r = r == 2
                            del_r = (0.25 if mom_free_left > 0 else 0.95) if is_mom_r else 1.0
                            lr_b = loads[r] + lags[r]
                            for s in slots:
                                st = eff_rst[s]
                                prep_r = 0.0 if (st == 0 or (st == 1 and is_mom_r)) else (1.0 if st == 1 else 2.2)
                                c_r = d_to_h + dr_from_h[s] + prep_r + del_r
                                # Infeasible if cumulative work on runner r exceeds r's remaining AP in the final round
                                r_ap_lim = 2.0 + (0.30 if (is_mom_r and mom_free_left > 0) else 0.05)
                                if loads[r] + c_r > r_ap_lim:
                                    c_r += 6.0
                                obj_r = c_r + 0.20 * (lr_b + c_r)
                                if obj_r < best_obj:
                                    best_obj = obj_r
                                    best_raw = c_r
                                    best_dest = s
                                    best_runner = r
                                    best_split = False
                                    best_used_mf = is_mom_r and mom_free_left > 0
                    if best_raw >= 998.0:
                        best_raw = 14.0
                else:
                    # Check whether carrier can deliver immediately in a Clear room right now
                    can_dir_clear_now = False
                    for s in slots:
                        if dh_p[s] == 0 and eff_rst[s] == 0:
                            can_dir_clear_now = True
                            break

                    if h == 2:
                        del_ap = 0.25 if mom_free_left > 0 else 0.95
                        used_mf = mom_free_left > 0
                        for s in slots:
                            st = eff_rst[s]
                            prep_h = 0.0 if st <= 1 else 2.2
                            c_dir = dh_p[s] + prep_h + del_ap
                            obj_dir = c_dir + 0.20 * (lh_base + c_dir)
                            if obj_dir < best_obj:
                                best_obj = obj_dir
                                best_raw = c_dir
                                best_dest = s
                                best_runner = 2
                                best_split = False
                                best_used_mf = used_mf
                    else:
                        l2_b = loads[2] + lags[2]
                        l3_b = loads[3] + lags[3]
                        rel_ap = (0.45 if mom_free_left > 0 else 1.15) + mom_seq_pen
                        rel_mf = mom_free_left > 0
                        base_rm = ((((h_is_mek << 1) * 9 + p_h) * 9 + mom_vpos_own) * 9)
                        base_rk = (((9 + p_h) * 9 + vpos[3]) * 9)
                        for s in slots:
                            st = eff_rst[s]
                            prep_h = 0.0 if st == 0 else (1.0 if st == 1 else 2.2)
                            c_dir = dh_p[s] + prep_h + 1.0
                            obj_dir = c_dir + 0.20 * (lh_base + c_dir)
                            if obj_dir < best_obj:
                                best_obj = obj_dir
                                best_raw = c_dir
                                best_dest = s
                                best_runner = h
                                best_split = False
                                best_used_mf = False

                            if not can_dir_clear_now:
                                prep_2 = 0.0 if st <= 1 else 2.2
                                c_rel = r_dist[base_rm + s] + prep_2 + rel_ap
                                half_r = 0.5 * c_rel
                                b1 = lh_base + half_r
                                b2 = l2_b + half_r
                                obj_rel = c_rel + 0.20 * (b1 if b1 > b2 else b2)
                                if obj_rel < best_obj:
                                    best_obj = obj_rel
                                    best_raw = c_rel
                                    best_dest = s
                                    best_runner = 2
                                    best_split = True
                                    best_used_mf = rel_mf
                                if h != 3:
                                    c_rel = r_dist[base_rk + s] + prep_h + 1.20 + mek_seq_pen
                                    half_r = 0.5 * c_rel
                                    b1 = lh_base + half_r
                                    b2 = l3_b + half_r
                                    obj_rel = c_rel + 0.20 * (b1 if b1 > b2 else b2)
                                    if obj_rel < best_obj:
                                        best_obj = obj_rel
                                        best_raw = c_rel
                                        best_dest = s
                                        best_runner = 3
                                        best_split = True
                                        best_used_mf = False

                h_vis += best_raw
                # Once an errand pays prep to tidy/unblock best_dest, mark it clear for subsequent missions!
                if eff_rst[best_dest] == 2 or (eff_rst[best_dest] == 1 and best_runner != 2):
                    if eff_rst is rsts:
                        eff_rst = list(rsts)
                    eff_rst[best_dest] = 0
                if best_used_mf:
                    mom_free_left -= 1
                if best_split:
                    half_r = 0.5 * best_raw
                    loads[h] += half_r
                    loads[best_runner] += half_r
                else:
                    loads[best_runner] += best_raw
                    vpos[best_runner] = best_dest
                    if best_runner == 2:
                        mom_vpos_own = best_dest

    # B) Face-up Mission Row: group Team Chores by Zone, separate Errands
    tc0 = tc1 = tc2 = tc3 = 0
    tc_z_mask = 0
    row_errands: list[int] = []
    for cid in fs.chore_row:
        if ce_is_e[cid]:
            row_errands.append(cid)
            active_mission_zones |= (1 << ce_sz[cid]) | (1 << ce_ez[cid])
        else:
            z = ce_sz[cid]
            if z == 0:
                tc0 += 1
            elif z == 1:
                tc1 += 1
            elif z == 2:
                tc2 += 1
            else:
                tc3 += 1
            zb = 1 << z
            tc_z_mask |= zb
            active_mission_zones |= zb

    # Price Team Chore zones by amortized setup cost per chore (staged/multi-chore zones first;
    # prevents arbitrary z=0..3 order from kidnapping Helpers already staged at a 1-AP Team Chore!)
    if tc_z_mask:
        tc_counts = (tc0, tc1, tc2, tc3)
        if not (tc_z_mask & (tc_z_mask - 1)):
            rem_tc_zones: tuple[int, ...] | list[int] = (
                (0,) if tc0 else ((1,) if tc1 else ((2,) if tc2 else (3,)))
            )
        else:
            rem_tc_zones = [z for z in range(4) if tc_counts[z] > 0]
            d0_i = h_dist[0][vpos[0]]
            d1_i = h_dist[1][vpos[1]]
            d2_i = h_dist[2][vpos[2]]
            d3_i = h_dist[3][vpos[3]]
            if len(rem_tc_zones) == 2:
                za, zb_i = rem_tc_zones[0], rem_tc_zones[1]
                ms_a = 99
                for s in z_slots[za]:
                    a = d0_i[s]
                    b = d1_i[s]
                    if b < a:
                        a, b = b, a
                    d2s = d2_i[s]
                    if d2s < a:
                        b, a = a, d2s
                    elif d2s < b:
                        b = d2s
                    d3s = d3_i[s]
                    if d3s < a:
                        b, a = a, d3s
                    elif d3s < b:
                        b = d3s
                    if a + b < ms_a:
                        ms_a = a + b
                ms_b = 99
                for s in z_slots[zb_i]:
                    a = d0_i[s]
                    b = d1_i[s]
                    if b < a:
                        a, b = b, a
                    d2s = d2_i[s]
                    if d2s < a:
                        b, a = a, d2s
                    elif d2s < b:
                        b = d2s
                    d3s = d3_i[s]
                    if d3s < a:
                        b, a = a, d3s
                    elif d3s < b:
                        b = d3s
                    if a + b < ms_b:
                        ms_b = a + b
                ca, cb = tc_counts[za], tc_counts[zb_i]
                if (ms_b / cb) - 0.01 * cb < (ms_a / ca) - 0.01 * ca:
                    rem_tc_zones = (zb_i, za)
            else:
                z_keys = [0.0, 0.0, 0.0, 0.0]
                for z in rem_tc_zones:
                    min_setup = 99
                    for s in z_slots[z]:
                        a = d0_i[s]
                        b = d1_i[s]
                        if b < a:
                            a, b = b, a
                        d2s = d2_i[s]
                        if d2s < a:
                            b, a = a, d2s
                        elif d2s < b:
                            b = d2s
                        d3s = d3_i[s]
                        if d3s < a:
                            b, a = a, d3s
                        elif d3s < b:
                            b = d3s
                        if a + b < min_setup:
                            min_setup = a + b
                    cnt_z = tc_counts[z]
                    z_keys[z] = (min_setup / cnt_z) - 0.01 * cnt_z
                rem_tc_zones.sort(key=z_keys.__getitem__)

        for z in rem_tc_zones:
            cnt = tc_counts[z]
            slots = z_slots[z]
            best_obj = 999.0
            best_raw = 999.0
            best_s = slots[0]
            best_p1 = 0
            best_p2 = 1
            d0_row = h_dist[0][vpos[0]]
            d1_row = h_dist[1][vpos[1]]
            d2_row = h_dist[2][vpos[2]]
            d3_row = h_dist[3][vpos[3]]
            l0 = loads[0] + lags[0]
            l1 = loads[1] + lags[1]
            l2 = loads[2] + lags[2]
            l3 = loads[3] + lags[3]
            ml01 = 0.20 * (l0 if l0 > l1 else l1)
            ml02 = 0.20 * (l0 if l0 > l2 else l2)
            ml03 = 0.20 * (l0 if l0 > l3 else l3)
            ml12 = 0.20 * (l1 if l1 > l2 else l2)
            ml13 = 0.20 * (l1 if l1 > l3 else l3)
            ml23 = 0.20 * (l2 if l2 > l3 else l3)

            for s in slots:
                st = eff_rst[s]
                p_n = 0.0 if st <= 1 else 1.0
                p_o = 0.0 if st == 0 else 1.0
                d0 = d0_row[s]
                d1 = d1_row[s]
                d2 = d2_row[s]
                d3 = d3_row[s]
                # Unrolled 6 helper pairs (exact equivalence: c + 0.20*(max(la,lb) + 0.5*c) = 1.1*c + 0.20*max(la,lb))
                c = d0 + d1 + p_n + cnt
                obj = 1.1 * c + ml01
                if obj < best_obj:
                    best_obj, best_raw, best_s, best_p1, best_p2 = obj, c, s, 0, 1
                c = d0 + d2 + p_o + cnt
                obj = 1.1 * c + ml02
                if obj < best_obj:
                    best_obj, best_raw, best_s, best_p1, best_p2 = obj, c, s, 0, 2
                c = d0 + d3 + p_o + cnt
                obj = 1.1 * c + ml03
                if obj < best_obj:
                    best_obj, best_raw, best_s, best_p1, best_p2 = obj, c, s, 0, 3
                c = d1 + d2 + p_n + cnt
                obj = 1.1 * c + ml12
                if obj < best_obj:
                    best_obj, best_raw, best_s, best_p1, best_p2 = obj, c, s, 1, 2
                c = d1 + d3 + p_n + cnt
                obj = 1.1 * c + ml13
                if obj < best_obj:
                    best_obj, best_raw, best_s, best_p1, best_p2 = obj, c, s, 1, 3
                c = d2 + d3 + p_o + cnt
                obj = 1.1 * c + ml23
                if obj < best_obj:
                    best_obj, best_raw, best_s, best_p1, best_p2 = obj, c, s, 2, 3

            h_vis += best_raw
            if eff_rst[best_s] == 2 or (eff_rst[best_s] == 1 and best_p1 != 1 and best_p2 != 1):
                if eff_rst is rsts:
                    eff_rst = list(rsts)
                eff_rst[best_s] = 0
            half = 0.5 * best_raw
            loads[best_p1] += half
            loads[best_p2] += half
            vpos[best_p1] = best_s
            vpos[best_p2] = best_s

    # C) Price face-up Errands (fast solo + Mommy 1-handoff relay, respecting mom_free_left!)
    if row_errands:
        mom_rel_seq = 0.25 if (carry_lim is not None and len(ce[2]) >= carry_lim) else 0.0
        for cid in row_errands:
            sz = ce_sz[cid]
            ez = ce_ez[cid]
            s_slots = z_slots[sz]
            e_slots = z_slots[ez]
            best_obj = 999.0
            best_raw = 999.0
            best_h = 2
            best_s1_pick = s_slots[0]
            best_end_slot = e_slots[0]
            best_relay_h = -1
            best_used_mf = False

            lm2 = loads[2] + lags[2]
            vp2 = vpos[2]
            rel_ap = (1.50 if mom_free_left > 0 else 2.05) + mom_rel_seq
            rel_mf = mom_free_left > 0
            for h in range(4):
                dh = h_dist[h]
                is_mom = h == 2
                cap_pen = 0.15 if (carry_lim is not None and len(ce[h]) >= carry_lim) else 0.0
                dh_v = dh[vpos[h]]
                best_s1 = s_slots[0]
                best_s1_c = 999.0
                for s1 in s_slots:
                    st1 = eff_rst[s1]
                    p1 = 0.0 if (st1 == 0 or (st1 == 1 and is_mom)) else (1.0 if st1 == 1 else 2.2)
                    cs1 = dh_v[s1] + p1
                    if cs1 < best_s1_c:
                        best_s1_c = cs1
                        best_s1 = s1

                dh_s1 = dh[best_s1]
                best_s2 = e_slots[0]
                best_s2_c = 999.0
                for s2 in e_slots:
                    st2 = eff_rst[s2]
                    p2 = 0.0 if (st2 == 0 or (st2 == 1 and is_mom)) else (1.0 if st2 == 1 else 2.2)
                    cs2 = dh_s1[s2] + p2
                    if cs2 < best_s2_c:
                        best_s2_c = cs2
                        best_s2 = s2

                if is_mom:
                    if mom_free_left > 0:
                        act_ap = 1.25
                        used_mf = True
                    else:
                        act_ap = 1.85
                        used_mf = False
                else:
                    act_ap = 2.0
                    used_mf = False
                c_solo = best_s1_c + best_s2_c + act_ap + cap_pen
                lh_b = loads[h] + lags[h]
                obj_solo = 1.20 * c_solo + 0.20 * lh_b
                if obj_solo < best_obj:
                    best_obj = obj_solo
                    best_raw = c_solo
                    best_h = h
                    best_s1_pick = best_s1
                    best_end_slot = best_s2
                    best_relay_h = -1
                    best_used_mf = used_mf

                if not is_mom and best_s2_c >= 1.5:
                    h_mek = 1 if h == 3 else 0
                    base_r = (((h_mek << 1) * 9 + best_s1) * 9 + vp2) * 9
                    ml_hm = 0.20 * (lh_b if lh_b > lm2 else lm2)
                    c_rel_base = best_s1_c + rel_ap + cap_pen
                    for s2 in e_slots:
                        st2 = eff_rst[s2]
                        p2_m = 0.0 if st2 <= 1 else 2.2
                        c_rel = c_rel_base + r_dist[base_r + s2] + p2_m
                        obj_rel = 1.10 * c_rel + ml_hm
                        if obj_rel < best_obj:
                            best_obj = obj_rel
                            best_raw = c_rel
                            best_h = 2
                            best_s1_pick = best_s1
                            best_end_slot = s2
                            best_relay_h = h
                            best_used_mf = rel_mf

            h_vis += best_raw
            if eff_rst[best_s1_pick] == 2 or (eff_rst[best_s1_pick] == 1 and best_h != 2 and best_relay_h != 2):
                if eff_rst is rsts:
                    eff_rst = list(rsts)
                eff_rst[best_s1_pick] = 0
            if eff_rst[best_end_slot] == 2 or (eff_rst[best_end_slot] == 1 and best_h != 2):
                if eff_rst is rsts:
                    eff_rst = list(rsts)
                eff_rst[best_end_slot] = 0
            if best_used_mf:
                mom_free_left -= 1
            if best_relay_h >= 0:
                half_r = 0.5 * best_raw
                loads[best_relay_h] += half_r
                loads[2] += half_r
            else:
                loads[best_h] += best_raw
                vpos[best_h] = best_end_slot

    # D) Blocked-stops-movement escape cost (on real hp)
    if bsm:
        for h in range(4):
            if rsts[hp[h]] == 2:
                h_vis += 1.0 if h == 0 else 1.8

    # E) Makespan bottleneck term (0.35 * max(L_h + turn_lag_h))
    m0 = loads[0] + lags[0]
    m1 = loads[1] + lags[1]
    m2 = loads[2] + lags[2]
    m3 = loads[3] + lags[3]
    max_load = m0 if m0 > m1 else m1
    if m2 > max_load:
        max_load = m2
    if m3 > max_load:
        max_load = m3
    h_vis += 0.35 * max_load

    # ---- 3. Bayesian Unseen Missions H_unseen + Progress Credit ----
    n_unseen_needed = fs.chore_deck_count + fs.pending_refills
    h_unseen = 0.0
    if n_unseen_needed > 0:
        avg_cost = _UNSEEN_AVG_CACHE.get(obs_seen_mask)
        if avg_cost is None:
            unseen_pool = _ALL_CHORES_MASK & ~obs_seen_mask
            u_tot = unseen_pool.bit_count()
            if u_tot > 0:
                u_tc = (unseen_pool & _TEAM_CHORES_MASK).bit_count()
                avg_cost = (u_tc * 2.40 + (u_tot - u_tc) * 3.35) / u_tot
            else:
                avg_cost = 2.85
            if len(_UNSEEN_AVG_CACHE) > 2048:
                _UNSEEN_AVG_CACHE.clear()
            _UNSEEN_AVG_CACHE[obs_seen_mask] = avg_cost
        h_unseen = n_unseen_needed * avg_cost

    h_unseen -= 0.25 * fs.done_mask.bit_count() + 0.14 * total_carried

    # ---- 4. Board Health & True Zone-Vulnerability Drag H_event_drag ----
    blocked_n = (mask & BLOCKED_BITS_MASK).bit_count()
    cluttered_n = (mask & CLUTTERED_BITS_MASK).bit_count()

    if global_blk_rule and rs.max_blocked_meltdown is not None and rs.max_blocked_meltdown - blocked_n <= 0:
        return 999.0

    if crunch_clk is None and not extra_mek and not (z_lock or global_blk_rule or prio_not_none):
        crunch_mult = 1.0
        in_crunch_now = False
        ev_before_eor = rem_turns_this_round
        norm_turns_to_crunch = 999
    else:
        in_crunch_now, ev_before_eor, norm_turns_to_crunch, _, crunch_mult = _crunch_event_metrics(
            fs.clock_remaining,
            fs.clock_shields_count,
            rem_turns_this_round,
            full_rounds_after,
            crunch_clk,
            extra_mek,
        )

    abba_slot = hp[0]
    rem_s = zone_rem_slows if zone_rem_slows is not None else (4, 4, 4, 4)
    final_round_no_av = full_rounds_after == 0 and fs.ready_tools[2] == 0 and rem_turns_this_round > 0
    has_snack = fs.ready_tools[1] > 0

    h_drag = 0.0
    if cluttered_n or blocked_n:
        if meta_out is not None:
            zd = [0.0, 0.0, 0.0, 0.0]
            for z in range(4):
                n_clear_z = 0
                n_clut_z = 0
                n_blk_z = 0
                abba_guards_z = False
                for s in z_slots[z]:
                    st = rsts[s]
                    if st == 0:
                        n_clear_z += 1
                    elif st == 1:
                        n_clut_z += 1
                        if abba_slot == s:
                            abba_guards_z = True
                    else:
                        n_blk_z += 1
                if n_blk_z or n_clut_z:
                    z_act = bool(active_mission_zones & (1 << z))
                    if not blk_prepaid and n_clear_z == 0 and n_clut_z == 0 and z_act:
                        best_u = 99.0
                        for s in z_slots[z]:
                            u_s = _unblock_plan_cost((s,), hp, act_h, final_round_no_av, has_snack)
                            if u_s < best_u:
                                best_u = u_s
                        h_vis += best_u
                    dz = _zone_drag_single(
                        n_clear_z,
                        n_clut_z,
                        n_blk_z,
                        abba_guards_z,
                        z_act or (n_unseen_needed > 0),
                        rem_s[z],
                        z_lock,
                        ov_not_none,
                        global_blk_rule,
                        crunch_mult,
                        n_unseen_needed,
                        tele,
                        clut_horizon,
                        clean_no_blk,
                    )
                    zd[z] = dz
                    h_drag += dz
            meta_out.extend((active_mission_zones, zd[0], zd[1], zd[2], zd[3], n_unseen_needed, crunch_mult))
        else:
            for z in range(4):
                n_clear_z = 0
                n_clut_z = 0
                n_blk_z = 0
                abba_guards_z = False
                for s in z_slots[z]:
                    st = rsts[s]
                    if st == 0:
                        n_clear_z += 1
                    elif st == 1:
                        n_clut_z += 1
                        if abba_slot == s:
                            abba_guards_z = True
                    else:
                        n_blk_z += 1
                if n_blk_z or n_clut_z:
                    z_act = bool(active_mission_zones & (1 << z))
                    if not blk_prepaid and n_clear_z == 0 and n_clut_z == 0 and z_act:
                        best_u = 99.0
                        for s in z_slots[z]:
                            u_s = _unblock_plan_cost((s,), hp, act_h, final_round_no_av, has_snack)
                            if u_s < best_u:
                                best_u = u_s
                        h_vis += best_u
                    h_drag += _zone_drag_single(
                        n_clear_z,
                        n_clut_z,
                        n_blk_z,
                        abba_guards_z,
                        z_act or (n_unseen_needed > 0),
                        rem_s[z],
                        z_lock,
                        ov_not_none,
                        global_blk_rule,
                        crunch_mult,
                        n_unseen_needed,
                        tele,
                        clut_horizon,
                        clean_no_blk,
                    )
    elif meta_out is not None:
        meta_out.extend((active_mission_zones, 0.0, 0.0, 0.0, 0.0, n_unseen_needed, crunch_mult))

    # Fast return when no house-rule gates or Crunch are active (e.g. v3_official)
    if not (z_lock or global_blk_rule or prio_not_none) and crunch_clk is None:
        return h_vis + h_unseen + h_drag

    next_tir = tir if fs.phase == "TURN" else (tir + 1 if tir < 4 else 1)

    # ---- 5. Rule-Derived Horizon Gates & Real-hp Unblock Costs H_rule_gates ----
    h_gates = 0.0
    if crunch_clk is not None:
        m_left_cr = len(fs.chore_row) + n_unseen_needed + total_carried
        if m_left_cr > 0:
            est_turns = 1.40 * m_left_cr
            if est_turns > rem_turns:
                est_turns = float(rem_turns)
            exp_crunch_t = est_turns - norm_turns_to_crunch
            if exp_crunch_t > 0.0:
                h_gates += exp_crunch_t * (0.55 if rs.end_of_round_blocked_tax_threshold is not None else 0.35)

    eor_thresh = rs.end_of_round_blocked_tax_threshold
    tax_fatal = (fs.clock_remaining + fs.clock_shields_count) <= 2

    if blocked_n > 0 and (
        z_lock
        or rs.clean_house_to_win != "NONE"
        or rs.max_blocked_meltdown is not None
        or eor_thresh is not None
    ):
        all_blk_slots = [s for s in range(9) if rsts[s] == 2]
        locked_active: list[int] = []
        locked_inactive: list[int] = []
        if z_lock:
            rzs = layout.room_zones
            for s in all_blk_slots:
                if active_mission_zones & (1 << rzs[s]):
                    locked_active.append(s)
                else:
                    locked_inactive.append(s)
            if locked_active:
                h_vis += _unblock_plan_cost(locked_active, hp, act_h, final_round_no_av, has_snack)
            if locked_inactive and n_unseen_needed > 0:
                h_vis += 0.35 * _unblock_plan_cost(locked_inactive, hp, act_h, False, has_snack)

        if clean_no_blk:
            extra_ch = locked_inactive if z_lock else all_blk_slots
            if extra_ch:
                m_left = len(fs.chore_row) + n_unseen_needed + total_carried
                if final_round_no_av or m_left <= 3 or full_rounds_after <= 1:
                    ch_w = 1.05
                elif m_left <= 6:
                    ch_w = 0.95
                else:
                    ch_w = 0.85
                if z_lock and n_unseen_needed > 0:
                    ch_w *= 0.75
                h_gates += _unblock_plan_cost(extra_ch, hp, act_h, final_round_no_av, has_snack) * ch_w
            elif z_lock:
                h_gates += 0.15 * len(locked_active)
        elif rs.clean_house_to_win == "MAX_1_BLOCKED" and blocked_n > 1:
            ranked_b = sorted(
                all_blk_slots,
                key=lambda s: _unblock_plan_cost((s,), hp, act_h, final_round_no_av, has_snack),
            )
            need_b = ranked_b[: blocked_n - 1]
            if z_lock:
                la_set = set(locked_active)
                need_b = [s for s in need_b if s not in la_set]
            if need_b:
                h_gates += _unblock_plan_cost(need_b, hp, act_h, final_round_no_av, has_snack) * 1.05

        if rs.max_blocked_meltdown is not None:
            slack_md = rs.max_blocked_meltdown - blocked_n
            if slack_md == 1:
                unguarded_clut = cluttered_n - (1 if rsts[abba_slot] == 1 else 0)
                best_b = min(all_blk_slots, key=lambda s: _unblock_plan_cost((s,), hp, act_h))
                h_gates += (3.8 + 1.6 * unguarded_clut) * crunch_mult + 0.60 * _unblock_plan_cost((best_b,), hp, act_h)
            elif slack_md == 2:
                unguarded_clut = cluttered_n - (1 if rsts[abba_slot] == 1 else 0)
                best_b = min(all_blk_slots, key=lambda s: _unblock_plan_cost((s,), hp, act_h))
                h_gates += (1.3 + 0.50 * unguarded_clut) * crunch_mult + 0.25 * _unblock_plan_cost((best_b,), hp, act_h)

        if eor_thresh is not None and rem_turns_this_round > 0:
            tax_pen = (
                22.0
                if tax_fatal
                else (
                    11.25
                    if (crunch_clk is not None and fs.clock_remaining + fs.clock_shields_count == crunch_clk + 1)
                    else 8.75
                )
            )
            unguarded_clut = cluttered_n - (1 if rsts[abba_slot] == 1 else 0)
            urg = 0.45 + 0.18 * (next_tir - 1)
            crunch_tax_m = 1.65 if in_crunch_now else 1.0
            tax_scale = 1.45 if tax_fatal else 1.0
            if blocked_n >= eor_thresh:
                need_tax = blocked_n - eor_thresh + 1
                ranked_b = sorted(
                    all_blk_slots,
                    key=lambda s: _unblock_plan_cost((s,), hp, act_h, True, has_snack),
                )
                u_tax = _unblock_plan_cost(ranked_b[:need_tax], hp, act_h, True, has_snack)
                eff_pen = u_tax + 1.0
                if eff_pen < tax_pen:
                    h_gates += eff_pen
                    if blocked_n == eor_thresh and unguarded_clut > 0 and in_crunch_now:
                        h_gates += min(tax_pen - eff_pen, 0.55 * unguarded_clut * urg * crunch_tax_m)
                else:
                    h_gates += tax_pen
            elif blocked_n == eor_thresh - 1:
                if unguarded_clut > 0:
                    h_gates += (1.30 + 0.55 * unguarded_clut) * urg * crunch_tax_m * tax_scale
                elif in_crunch_now:
                    h_gates += 0.95 * urg * crunch_tax_m * tax_scale
                else:
                    h_gates += 1.30 * urg
                if in_crunch_now:
                    min_ub = min(_unblock_plan_cost((s,), hp, act_h, True, has_snack) for s in all_blk_slots)
                    h_gates += 0.22 * (min_ub if min_ub < 9.0 else 9.0)
            elif blocked_n == eor_thresh - 2 and in_crunch_now and unguarded_clut >= 2:
                h_gates += 0.40 * (unguarded_clut - 1) * urg * tax_scale
    else:
        if rs.max_blocked_meltdown is not None:
            slack_md = rs.max_blocked_meltdown - blocked_n
            if slack_md == 1:
                unguarded_clut = cluttered_n - (1 if rsts[abba_slot] == 1 else 0)
                h_gates += (3.8 + 1.6 * unguarded_clut) * crunch_mult
            elif slack_md == 2:
                unguarded_clut = cluttered_n - (1 if rsts[abba_slot] == 1 else 0)
                h_gates += (1.3 + 0.50 * unguarded_clut) * crunch_mult
        if eor_thresh is not None and rem_turns_this_round > 0:
            unguarded_clut = cluttered_n - (1 if rsts[abba_slot] == 1 else 0)
            urg = 0.45 + 0.18 * (next_tir - 1)
            crunch_tax_m = 1.65 if in_crunch_now else 1.0
            tax_scale = 1.45 if tax_fatal else 1.0
            if blocked_n == eor_thresh - 1:
                h_gates += (1.30 + 0.55 * unguarded_clut) * urg * crunch_tax_m * tax_scale
            elif blocked_n == eor_thresh - 2 and in_crunch_now and unguarded_clut >= 2:
                h_gates += 0.40 * (unguarded_clut - 1) * urg * tax_scale

    if (
        rs.priority_leftmost_mission != "NONE"
        and fs.priority_chore_id is not None
        and fs.priority_chore_id in fs.chore_row
    ):
        base_pen = 4.2 if rs.priority_leftmost_mission == "EOR_CLOCK_FLIP" else 2.6
        urgency = 0.35 + 0.25 * (next_tir - 1)
        h_gates += base_pen * urgency

    return h_vis + h_unseen + h_drag + h_gates


def evaluate_state_value(
    fs: FastState,
    obs_seen_mask: int,
    obs_time_flies_in_deck: bool,
    *,
    early_reveal_bonus: float = 0.0,
    joint_detail: bool = True,
    zone_rem_slows: tuple[int, int, int, int] | None = None,
) -> float:
    """Logistic win probability V(s) in [0, 1], with WON = 1.0 and LOST = 0.0."""
    if fs.phase == "WON":
        return 1.0
    if fs.phase == "LOST":
        return 0.0
    b, h = evaluate_state_budget_and_work(
        fs,
        obs_seen_mask,
        obs_time_flies_in_deck,
        early_reveal_bonus=early_reveal_bonus,
        joint_detail=joint_detail,
        zone_rem_slows=zone_rem_slows,
    )
    return _sigmoid((b - h) / _TAU)


# ---------------------------------------------------------------------------
# Step B: Exact Bayesian Event Distribution & 2-Stage Analytical Lookahead
# ---------------------------------------------------------------------------


def _compute_discard_probs(
    obs_event_discard: tuple[int, ...],
    extra_ic: int,
    extra_ss: int,
    extra_event_type: int | None = None,
) -> tuple[float, ...]:
    counts = [0] * 10
    total = len(obs_event_discard) + extra_ic + extra_ss
    for c in obs_event_discard:
        counts[EVENT_CARD_TYPE[c]] += 1
    counts[EVT_TOOL_ICE_COFFEE] += extra_ic
    counts[EVT_TOOL_SNACK_SUMMONS] += extra_ss
    if extra_event_type is not None:
        counts[extra_event_type] += 1
        total += 1
    if total == 0:
        return (0.0,) * 10
    inv = 1.0 / total
    return tuple(c * inv for c in counts)


def _conditioned_second_draw_probs(
    obs: ObservableState,
    first_event_type: int,
) -> tuple[float, ...]:
    """Exact without-replacement probability distribution of Draw #2 given Draw #1 = first_event_type."""
    n2 = obs.event_deck_count - 1
    if n2 <= 0:
        return (0.0,) * 10
    inv = 1.0 / n2
    probs = [0.0] * 10

    sd = list(obs.remaining_slowdown_counts)
    k_ic, k_ss, k_av = obs.known_tools_in_deck
    unk = obs.unknown_tool_count_in_deck
    u_ic, u_ss, u_av = obs.unseen_tool_pool_counts()

    if first_event_type >= 3:
        idx = first_event_type - 3
        if sd[idx] > 0:
            sd[idx] -= 1
    else:
        if first_event_type == 0:
            if k_ic > 0:
                k_ic -= 1
            elif unk > 0:
                unk -= 1
                if u_ic > 0:
                    u_ic -= 1
        elif first_event_type == 1:
            if k_ss > 0:
                k_ss -= 1
            elif unk > 0:
                unk -= 1
                if u_ss > 0:
                    u_ss -= 1
        else:
            if k_av > 0:
                k_av -= 1
            elif unk > 0:
                unk -= 1
                if u_av > 0:
                    u_av -= 1

    for i, cnt in enumerate(sd):
        if cnt:
            probs[3 + i] = cnt * inv
    probs[0] += k_ic * inv
    probs[1] += k_ss * inv
    probs[2] += k_av * inv

    if unk > 0:
        u_tot = u_ic + u_ss + u_av
        if u_tot > 0:
            scale = (unk * inv) / u_tot
            probs[0] += u_ic * scale
            probs[1] += u_ss * scale
            probs[2] += u_av * scale

    return tuple(probs)


def _eval_after_event_and_eor(
    fs_after_ev: FastState,
    obs_seen_mask: int,
    obs_tf_in_deck: bool,
    fallback_probs: tuple[float, ...],
    early_reveal_bonus: float,
    joint_detail: bool,
    h_cache: dict[tuple[Any, ...], float] | None = None,
    zone_rem_slows: tuple[int, int, int, int] | None = None,
) -> float:
    """Resolve pending overflow events + advance_after_event (incl. Turn-4 EOR) and score V(s)."""
    if fs_after_ev.phase == "LOST":
        return 0.0
    if fs_after_ev.phase == "WON":
        return 1.0

    if fs_after_ev.pending_overflow_events > 0:
        ev_sum = 0.0
        for e_ov, p_ov in enumerate(fallback_probs):
            if p_ov <= 0.0:
                continue
            fs_ov = fast_apply_event_type(fs_after_ev, e_ov, None, 1)
            fs_ov.pending_overflow_events = 0
            fs_adv = fast_apply_advance_turn(fs_ov)
            rem_ov = _decrement_zone_rem_slows(zone_rem_slows, e_ov) if zone_rem_slows is not None else None
            ev_sum += p_ov * evaluate_state_value(
                fs_adv,
                obs_seen_mask,
                obs_tf_in_deck and e_ov != EVT_TIME_FLIES,
                early_reveal_bonus=early_reveal_bonus,
                joint_detail=joint_detail,
                zone_rem_slows=rem_ov,
            )
        return ev_sum

    # On Turns 1..3, advance_after_event never modifies board/clock/chores — skip cloning!
    if fs_after_ev.turn_in_round == 4:
        fs_adv = fast_apply_advance_turn(fs_after_ev)
        if fs_adv.phase == "LOST":
            return 0.0
        if fs_adv.pending_overflow_events > 0:
            ev_sum = 0.0
            for e_eor, p_eor in enumerate(fallback_probs):
                if p_eor <= 0.0:
                    continue
                fs_e = fast_apply_event_type(fs_adv, e_eor, None, 1)
                fs_e.phase = "TURN" if fs_e.phase != "LOST" else "LOST"
                fs_e.pending_overflow_events = 0
                rem_eor = _decrement_zone_rem_slows(zone_rem_slows, e_eor) if zone_rem_slows is not None else None
                ev_sum += p_eor * evaluate_state_value(
                    fs_e,
                    obs_seen_mask,
                    obs_tf_in_deck and e_eor != EVT_TIME_FLIES,
                    early_reveal_bonus=early_reveal_bonus,
                    joint_detail=joint_detail,
                    zone_rem_slows=rem_eor,
                )
            return ev_sum
    else:
        fs_adv = fs_after_ev

    if h_cache is not None and joint_detail:
        budget, rem_turns, act_h = _evaluate_budget(fs_adv, early_reveal_bonus)
        rt_bkt = 4 if rem_turns >= 4 else rem_turns
        rs_adv = fs_adv.ruleset
        clk_key = (
            (fs_adv.clock_remaining, fs_adv.clock_shields_count)
            if (rs_adv.event_draw_on_clock_remaining is not None or rs_adv.end_of_round_blocked_tax_threshold is not None)
            else 0
        )
        hk = (
            fs_adv.rooms_mask,
            clk_key,
            fs_adv.priority_chore_id if fs_adv.priority_chore_id is not None else -1,
            rt_bkt,
            1 if (fs_adv.clock_remaining - 1 + fs_adv.clock_shields_count <= 0 and fs_adv.ready_tools[2] == 0) else 0,
            zone_rem_slows,
        )
        h_val = h_cache.get(hk)
        if h_val is None:
            h_val = _evaluate_joint_work_only(fs_adv, obs_seen_mask, act_h, zone_rem_slows)
            h_cache[hk] = h_val
        crunch_c = rs_adv.event_draw_on_clock_remaining
        tf_draws = (rem_turns << 1) if (crunch_c is not None and fs_adv.clock_remaining <= crunch_c) else rem_turns
        tf_drag = (
            1.75 * (1.0 if tf_draws >= fs_adv.event_deck_count else (tf_draws / fs_adv.event_deck_count))
            if (obs_tf_in_deck and fs_adv.clock_shields_count == 0 and fs_adv.event_deck_count > 0)
            else 0.0
        )
        return _sigmoid((budget - h_val - tf_drag) / _TAU)

    return evaluate_state_value(
        fs_adv,
        obs_seen_mask,
        obs_tf_in_deck,
        early_reveal_bonus=early_reveal_bonus,
        joint_detail=joint_detail,
        zone_rem_slows=zone_rem_slows,
    )


def _stage1_eval_candidate(
    cand: TurnCandidate,
    obs: ObservableState,
    base_probs: tuple[float, ...],
    base_disc_ic: int,
    base_disc_ss: int,
    zone_hit_cache: dict[tuple[int, int], tuple[int, int, int, int]],
    zone_eval_cache: dict[tuple[Any, ...], tuple[Any, ...]],
    base_rem_slows: tuple[int, int, int, int],
    base_probs_nz: bool = True,
    row_cache: dict[tuple[int, ...], tuple[int, int, tuple[tuple[int, float], ...], int]] | None = None,
) -> float:
    """Ultra-fast Stage-1 analytical 1-Event + Turn-4 EOR screen using per-turn cached zone evals!"""
    fs = cand.end_fs
    if fs.phase == "WON":
        return 1.0
    if fs.phase == "LOST":
        return 0.0

    rs = fs.ruleset
    (
        z_lockout,
        _clean_no_blk,
        _ov_not_none,
        _tele,
        global_blk_rule,
        _has_any_gate,
        _blk_prepaid,
        _carry_lim,
        tcap,
        _bsm,
        prio_not_none,
        crunch_clk,
        _extra_mek,
    ) = _get_rs_flags(rs)
    is_eor = fs.turn_in_round == 4
    draws = fast_get_turn_event_draw_count(fs)

    # Under telegraphed_next_event (Friday Forecast), Draw #1 is 100% known & observable:
    # apply that single deterministic event directly in Stage 1!
    top_ev = obs.top_event_type
    rem_slows_eff = base_rem_slows
    tf_in_eff = obs.time_flies_in_deck
    forced_probs: tuple[float, ...] | None = None
    if top_ev is not None and fs.event_deck_count > 0:
        fs_ev = fast_apply_event_type(fs, top_ev)
        if fs_ev.phase == "LOST":
            return 0.0
        rem_after = _decrement_zone_rem_slows(base_rem_slows, top_ev)
        tf_after = obs.time_flies_in_deck and top_ev != EVT_TIME_FLIES
        if draws == 1:
            if is_eor:
                fs_ev = fast_apply_advance_turn(fs_ev)
                if fs_ev.phase == "LOST":
                    return 0.0
            ev_b, ev_h, _, _ = _evaluate_stage1_core(
                fs_ev,
                tf_after,
                cand.early_reveal_bonus,
                zone_eval_cache,
                rem_after,
                row_cache,
            )
            if fs_ev.pending_overflow_events > 0:
                ev_h += 2.2
            return _sigmoid((ev_b - ev_h) / _TAU)
        # Telegraphed + 2-Event turn: Draw #1 already applied deterministically -> 1 analytical draw left!
        fs = fs_ev
        draws = 1
        rem_slows_eff = rem_after
        tf_in_eff = tf_after
        if fs.event_deck_count == 0:
            extra_ic_t = fs.discarded_reusable_tools[0] - base_disc_ic
            extra_ss_t = fs.discarded_reusable_tools[1] - base_disc_ss
            disc_e1 = top_ev if (3 <= top_ev <= 8) else None
            forced_probs = _compute_discard_probs(obs.event_discard, extra_ic_t, extra_ss_t, disc_e1)
        else:
            forced_probs = _conditioned_second_draw_probs(obs, top_ev)

    eor_tax = rs.end_of_round_blocked_tax_threshold if global_blk_rule else None
    if is_eor:
        if eor_tax is None and not prio_not_none and crunch_clk is None:
            if fs.clock_shields_count == 0 and fs.clock_remaining <= 1:
                return 0.0
            base_adv = fs
        else:
            base_adv = fast_apply_advance_turn(fs)
            if base_adv.phase == "LOST":
                return 0.0
    else:
        base_adv = fs

    reshuf_clock_hit = (
        fs.event_deck_count == 0
        and fs.event_discard_count > 0
        and rs.reshuffle_penalty == "CLOCK_FLIP"
    )
    if reshuf_clock_hit and fs.clock_shields_count == 0 and fs.clock_remaining <= 1:
        return 0.0

    base_b, base_h, act_z, blocked_n = _evaluate_stage1_core(
        base_adv,
        tf_in_eff,
        cand.early_reveal_bonus,
        zone_eval_cache,
        rem_slows_eff,
        row_cache,
    )
    if reshuf_clock_hit:
        base_b -= 8.75
    if is_eor and base_adv.pending_overflow_events > 0:
        base_h += 2.2

    if forced_probs is not None:
        probs = forced_probs
        probs_nz = sum(probs) > 0.0
    elif fs.event_deck_count == 0:
        extra_ic = fs.discarded_reusable_tools[0] - base_disc_ic
        extra_ss = fs.discarded_reusable_tools[1] - base_disc_ss
        probs = _compute_discard_probs(obs.event_discard, extra_ic, extra_ss)
        probs_nz = sum(probs) > 0.0
    else:
        probs = base_probs
        probs_nz = base_probs_nz

    base_slack = base_b - base_h
    inv_tau = 1.0 / _TAU
    if not probs_nz:
        return _sigmoid(base_slack * inv_tau)

    mask = fs.rooms_mask
    abba_slot = fs.helper_pos[0]
    zhk = (mask, abba_slot)
    outcomes = zone_hit_cache.get(zhk)
    if outcomes is None:
        z_slots = fs.layout.zone_slots
        _, o0 = fast_apply_zone_hit_mask(mask, abba_slot, z_slots[0])
        _, o1 = fast_apply_zone_hit_mask(mask, abba_slot, z_slots[1])
        _, o2 = fast_apply_zone_hit_mask(mask, abba_slot, z_slots[2])
        _, o3 = fast_apply_zone_hit_mask(mask, abba_slot, z_slots[3])
        outcomes = (o0, o1, o2, o3)
        zone_hit_cache[zhk] = outcomes

    n_unseen = fs.chore_deck_count + fs.pending_refills
    p_tf = probs[9]
    one_flip_dead = (fs.clock_shields_count == 0 and fs.clock_remaining <= 1) or (
        is_eor
        and (
            (fs.clock_shields_count + fs.clock_remaining <= 2)
            if base_adv is fs
            else (base_adv.clock_shields_count == 0 and base_adv.clock_remaining <= 1)
        )
    )
    tf_dead = p_tf > 0.0 and one_flip_dead

    ic, ss, av = fs.ready_tools
    t_full = tcap is not None and (ic + ss + av) >= tcap
    if fs.clock_remaining <= 1 and fs.clock_shields_count == 0:
        rt_s1 = 0 if is_eor else (4 - fs.turn_in_round)
        if rt_s1 == 0:
            d_t0 = d_t1 = d_t2 = 0.0
        else:
            util_s1 = rt_s1 * 0.25
            d_t0 = 0.0 if t_full else ((1.75 if ic == 0 else 1.15) * util_s1)
            d_t1 = 0.0 if t_full else ((1.55 if ss == 0 else 1.05) * util_s1)
            d_t2 = 0.0 if t_full else (7.35 if av == 0 else 7.65)
    else:
        d_t0 = 0.0 if t_full else (1.75 if ic == 0 else 1.15)
        d_t1 = 0.0 if t_full else (1.55 if ss == 0 else 1.05)
        d_t2 = 0.0 if t_full else (7.35 if av == 0 else 7.65)

    # Zero-list fast path when no global Blocked/overflow/lockout rules and 1 draw (e.g. v3_official)
    if draws == 1 and not global_blk_rule and not z_lockout:
        o0, o1, o2, o3 = outcomes
        has_u = n_unseen > 0
        if o0 == 1:
            zd0 = -1.25 if (act_z & 1) else (-0.75 if has_u else 0.0)
        elif o0 == 2:
            zd0 = -2.4 if (act_z & 1) else (-1.8 if has_u else 0.0)
        else:
            zd0 = 0.0
        if o1 == 1:
            zd1 = -1.25 if (act_z & 2) else (-0.75 if has_u else 0.0)
        elif o1 == 2:
            zd1 = -2.4 if (act_z & 2) else (-1.8 if has_u else 0.0)
        else:
            zd1 = 0.0
        if o2 == 1:
            zd2 = -1.25 if (act_z & 4) else (-0.75 if has_u else 0.0)
        elif o2 == 2:
            zd2 = -2.4 if (act_z & 4) else (-1.8 if has_u else 0.0)
        else:
            zd2 = 0.0
        if o3 == 1:
            zd3 = -1.25 if (act_z & 8) else (-0.75 if has_u else 0.0)
        elif o3 == 2:
            zd3 = -2.4 if (act_z & 8) else (-1.8 if has_u else 0.0)
        else:
            zd3 = 0.0

        if not tf_dead:
            x = (
                base_slack
                + probs[0] * d_t0
                + probs[1] * d_t1
                + probs[2] * d_t2
                + probs[3] * zd0
                + probs[4] * zd1
                + probs[5] * zd2
                + probs[6] * zd3
                + probs[7] * (zd0 + zd1)
                + probs[8] * (zd2 + zd3)
                + p_tf * (-8.75 + zd0)
            ) * inv_tau
            if x >= 20.0:
                return 1.0
            if x <= -20.0:
                return 0.0
            return 1.0 / (1.0 + _EXP(-x))

        base_v = _sigmoid(base_slack * inv_tau)
        total_v = 0.0
        if probs[0] > 0.0:
            total_v += probs[0] * (base_v if d_t0 == 0.0 else _sigmoid((base_slack + d_t0) * inv_tau))
        if probs[1] > 0.0:
            total_v += probs[1] * (base_v if d_t1 == 0.0 else _sigmoid((base_slack + d_t1) * inv_tau))
        if probs[2] > 0.0:
            total_v += probs[2] * (base_v if d_t2 == 0.0 else _sigmoid((base_slack + d_t2) * inv_tau))
        if probs[3] > 0.0:
            total_v += probs[3] * (base_v if zd0 == 0.0 else _sigmoid((base_slack + zd0) * inv_tau))
        if probs[4] > 0.0:
            total_v += probs[4] * (base_v if zd1 == 0.0 else _sigmoid((base_slack + zd1) * inv_tau))
        if probs[5] > 0.0:
            total_v += probs[5] * (base_v if zd2 == 0.0 else _sigmoid((base_slack + zd2) * inv_tau))
        if probs[6] > 0.0:
            total_v += probs[6] * (base_v if zd3 == 0.0 else _sigmoid((base_slack + zd3) * inv_tau))
        if probs[7] > 0.0:
            total_v += probs[7] * _sigmoid((base_slack + zd0 + zd1) * inv_tau)
        if probs[8] > 0.0:
            total_v += probs[8] * _sigmoid((base_slack + zd2 + zd3) * inv_tau)
        return total_v

    md_lim = rs.max_blocked_meltdown
    ov_rule = rs.zone_overflow_rule
    clean_win = rs.clean_house_to_win != "NONE"

    # Analytical 2-Event lookahead for Friday Crunch / Mekimi Double-Event!
    if draws == 2:
        o0, o1, o2, o3 = outcomes
        q0 = probs[3] + probs[7] + probs[9]
        q1 = probs[4] + probs[7]
        q2 = probs[5] + probs[8]
        q3 = probs[6] + probs[8]
        q_zones = (q0, q1, q2, q3)
        edc_eff = fs.event_deck_count if fs.event_deck_count > 1 else max(2, len(obs.event_discard))
        inv_edc = 1.0 / edc_eff

        # Exact single-draw probability of creating >=1 Blocked room (from existing Cluttered rooms)
        p_1draw_blk = (
            (probs[3] if o0 == 2 else 0.0)
            + (probs[4] if o1 == 2 else 0.0)
            + (probs[5] if o2 == 2 else 0.0)
            + (probs[6] if o3 == 2 else 0.0)
            + (probs[7] if (o0 == 2 or o1 == 2) else 0.0)
            + (probs[8] if (o2 == 2 or o3 == 2) else 0.0)
            + (probs[9] if o0 == 2 else 0.0)
        )
        p_blk_clut = 1.0 - (1.0 - p_1draw_blk) * (1.0 - p_1draw_blk)

        # Probability of 2 hits to the SAME Clear zone flipping Clear -> Cluttered -> Blocked in 1 turn!
        p_blk_clear2 = 0.0
        for z in range(4):
            if outcomes[z] == 1:
                qz = q_zones[z]
                q2_rem = qz - inv_edc
                if q2_rem > 0.0:
                    p_blk_clear2 += qz * q2_rem
        if p_blk_clear2 > 0.95:
            p_blk_clear2 = 0.95
        p_ge1_blk = 1.0 - (1.0 - p_blk_clut) * (1.0 - p_blk_clear2)
        if p_ge1_blk > 0.98:
            p_ge1_blk = 0.98

        # Probability of >=2 new Blocked rooms in 2 draws (DT on 2 Cluttered zones, or 2 Cluttered hits)
        p_dt2 = (probs[7] if (o0 == 2 and o1 == 2) else 0.0) + (probs[8] if (o2 == 2 and o3 == 2) else 0.0)
        p_2clut = p_1draw_blk * max(0.0, p_1draw_blk - inv_edc)
        p_ge2_blk = 1.0 - (1.0 - min(1.0, 2.0 * p_dt2)) * (1.0 - p_2clut)
        if p_ge2_blk > 0.96:
            p_ge2_blk = 0.96

        surv = 1.0
        extra_drag = 0.0
        p_tf_2 = min(1.0, 2.0 * p_tf)
        if tf_dead:
            surv *= max(0.0, 1.0 - p_tf_2)

        if md_lim is not None:
            if blocked_n + 1 >= md_lim:
                surv *= max(0.0, 1.0 - p_ge1_blk)
            elif blocked_n + 2 >= md_lim:
                surv *= max(0.0, 1.0 - p_ge2_blk)

        if eor_tax is not None:
            if is_eor and blocked_n < eor_tax:
                tax_fatal_2 = base_adv.clock_shields_count == 0 and base_adv.clock_remaining <= 1
                if blocked_n == eor_tax - 1:
                    if tax_fatal_2:
                        surv *= max(0.0, 1.0 - p_ge1_blk)
                    else:
                        extra_drag -= 8.75 * p_ge1_blk
                elif blocked_n == eor_tax - 2:
                    if tax_fatal_2:
                        surv *= max(0.0, 1.0 - p_ge2_blk)
                    else:
                        extra_drag -= 8.75 * p_ge2_blk
            elif not is_eor:
                urg_2 = 0.45 + 0.18 * fs.turn_in_round
                if blocked_n == eor_tax - 1:
                    extra_drag -= 4.5 * urg_2 * p_ge1_blk
                elif blocked_n == eor_tax - 2:
                    extra_drag -= 3.8 * urg_2 * p_ge2_blk

        # Overflow lethality / drag across 2 draws
        if ov_rule == "CLOCK_FLIP":
            p_ov = (
                (probs[3] if o0 == 0 else 0.0)
                + (probs[4] if o1 == 0 else 0.0)
                + (probs[5] if o2 == 0 else 0.0)
                + (probs[6] if o3 == 0 else 0.0)
                + (probs[7] if (o0 == 0 or o1 == 0) else 0.0)
                + (probs[8] if (o2 == 0 or o3 == 0) else 0.0)
                + (probs[9] if o0 == 0 else 0.0)
            )
            p_ov_2 = 1.0 - (1.0 - p_ov) * (1.0 - p_ov)
            if one_flip_dead:
                surv *= max(0.0, 1.0 - p_ov_2)
            else:
                extra_drag -= 8.75 * p_ov_2

        # Per-zone non-tax base mess delta (scaled x1.85 across 2 draws + Clear->Blocked 2-hit drag)
        zd2 = [0.0, 0.0, 0.0, 0.0]
        for z in range(4):
            outcome = outcomes[z]
            if outcome == 3:
                continue
            z_active = bool(act_z & (1 << z))
            z_dead = (not z_active) and (n_unseen == 0) and (not global_blk_rule)
            if outcome == 1:
                if not z_dead:
                    zd2[z] = -1.25 if z_active else -0.75
            elif outcome == 2:
                if not z_dead:
                    zd2[z] = -3.2 if ((z_lockout and z_active) or clean_win) else (-2.4 if z_active else -1.8)
            else:
                if ov_rule == "NEXT_CLEAR_SCAN":
                    zd2[z] = -2.0
                elif ov_rule == "EXTRA_EVENT":
                    zd2[z] = -2.4

        exp_1 = (
            probs[0] * d_t0
            + probs[1] * d_t1
            + probs[2] * d_t2
            + probs[3] * zd2[0]
            + probs[4] * zd2[1]
            + probs[5] * zd2[2]
            + probs[6] * zd2[3]
            + probs[7] * (zd2[0] + zd2[1])
            + probs[8] * (zd2[2] + zd2[3])
            + (0.0 if tf_dead else p_tf * (-8.75 + zd2[0]))
        )
        extra_drag -= 2.2 * p_blk_clear2
        return surv * _sigmoid((base_slack + 1.85 * exp_1 + extra_drag) * inv_tau)

    z_delta = [0.0, 0.0, 0.0, 0.0]
    z_fatal = [False, False, False, False]
    z_add_blk = [0, 0, 0, 0]
    any_fatal = tf_dead

    for z in range(4):
        outcome = outcomes[z]
        if outcome == 3:
            continue
        z_active = bool(act_z & (1 << z))
        z_dead = (not z_active) and (n_unseen == 0) and (not global_blk_rule)
        if outcome == 1:
            if not z_dead:
                z_delta[z] = -1.25 if z_active else -0.75
        elif outcome == 2:
            z_add_blk[z] = 1
            if md_lim is not None and blocked_n + 1 >= md_lim:
                z_fatal[z] = True
                any_fatal = True
            elif not z_dead:
                if (z_lockout and z_active) or clean_win:
                    pen = -3.2
                elif z_active:
                    pen = -2.4
                else:
                    pen = -1.8
                if eor_tax is not None:
                    if is_eor and blocked_n + 1 == eor_tax:
                        if base_adv.clock_shields_count == 0 and base_adv.clock_remaining <= 1:
                            z_fatal[z] = True
                            any_fatal = True
                        else:
                            pen -= 8.75
                    elif not is_eor and blocked_n + 1 >= eor_tax:
                        pen -= 4.2 * (0.45 + 0.18 * fs.turn_in_round)
                z_delta[z] = pen
        else:
            if ov_rule == "CLOCK_FLIP":
                if one_flip_dead:
                    z_fatal[z] = True
                    any_fatal = True
                else:
                    z_delta[z] = -8.75
            elif ov_rule == "NEXT_CLEAR_SCAN":
                z_delta[z] = -2.0
            elif ov_rule == "EXTRA_EVENT":
                if (mask & BLOCKED_BITS_MASK) == BLOCKED_BITS_MASK:
                    z_fatal[z] = True
                    any_fatal = True
                else:
                    z_delta[z] = -2.4

    dt_md = md_lim is not None and (
        blocked_n + z_add_blk[0] + z_add_blk[1] >= md_lim
        or blocked_n + z_add_blk[2] + z_add_blk[3] >= md_lim
    )
    if dt_md:
        any_fatal = True

    if not any_fatal:
        exp_delta = (
            probs[0] * d_t0
            + probs[1] * d_t1
            + probs[2] * d_t2
            + probs[3] * z_delta[0]
            + probs[4] * z_delta[1]
            + probs[5] * z_delta[2]
            + probs[6] * z_delta[3]
            + probs[7] * (z_delta[0] + z_delta[1])
            + probs[8] * (z_delta[2] + z_delta[3])
            + p_tf * (-8.75 + z_delta[0])
        )
        return _sigmoid((base_slack + exp_delta) * inv_tau)

    base_v = _sigmoid(base_slack * inv_tau)
    total_v = 0.0
    for t_idx, d in ((0, d_t0), (1, d_t1), (2, d_t2)):
        p = probs[t_idx]
        if p > 0.0:
            total_v += p * (base_v if d == 0.0 else _sigmoid((base_slack + d) * inv_tau))
    for z in range(4):
        p = probs[3 + z]
        if p > 0.0 and not z_fatal[z]:
            d = z_delta[z]
            total_v += p * (base_v if d == 0.0 else _sigmoid((base_slack + d) * inv_tau))
    for dt_idx, z1, z2 in ((7, 0, 1), (8, 2, 3)):
        p = probs[dt_idx]
        if p > 0.0 and not (z_fatal[z1] or z_fatal[z2]):
            if md_lim is not None and blocked_n + z_add_blk[z1] + z_add_blk[z2] >= md_lim:
                continue
            total_v += p * _sigmoid((base_slack + z_delta[z1] + z_delta[z2]) * inv_tau)
    if p_tf > 0.0 and not tf_dead and not z_fatal[0]:
        total_v += p_tf * _sigmoid((base_slack - 8.75 + z_delta[0]) * inv_tau)
    return total_v


def _stage2_eval_candidate(
    cand: TurnCandidate,
    obs: ObservableState,
    base_probs: tuple[float, ...],
    base_disc_ic: int,
    base_disc_ss: int,
    base_rem_slows: tuple[int, int, int, int],
    s2_h_cache: dict[tuple[Any, ...], Any] | None = None,
) -> float:
    """Exact Stage-2 joint h* + exact without-replacement 1- or 2-Event tree + Turn-4 EOR."""
    fs = cand.end_fs
    if fs.phase == "WON":
        return 1.0
    if fs.phase == "LOST":
        return 0.0

    rs = fs.ruleset
    seen_mask = obs.seen_mission_mask
    tf_in_deck = obs.time_flies_in_deck
    rb = cand.early_reveal_bonus
    draws = fast_get_turn_event_draw_count(fs)

    extra_ic = fs.discarded_reusable_tools[0] - base_disc_ic
    extra_ss = fs.discarded_reusable_tools[1] - base_disc_ss

    if fs.event_deck_count == 0:
        p1 = _compute_discard_probs(obs.event_discard, extra_ic, extra_ss)
    else:
        p1 = base_probs

    if sum(p1) <= 0.0:
        return _eval_after_event_and_eor(
            fs, seen_mask, False, p1, rb, joint_detail=True, zone_rem_slows=base_rem_slows
        )

    h_cache: dict[tuple[Any, ...], float] = {}

    if draws == 1:
        disjoint_dt_ok = (
            rs.max_blocked_meltdown is None
            and rs.end_of_round_blocked_tax_threshold is None
            and rs.zone_overflow_rule == "NONE"
            and rs.clean_house_to_win == "NONE"
        )
        fast_zone_ok = (
            fs.event_deck_count > 0
            and disjoint_dt_ok
            and not rs.zone_blocked_lockout
            and not rs.blocked_stops_movement
            and rs.event_draw_on_clock_remaining is None
            and rs.priority_leftmost_mission == "NONE"
        )
        if fast_zone_ok:
            if fs.turn_in_round == 4:
                base_adv = fast_apply_advance_turn(fs)
                if base_adv.phase == "LOST":
                    return 0.0
            else:
                base_adv = fs

            base_b_t, rt_t, act_h_t = _evaluate_budget(base_adv, rb)
            rt_bkt = 4 if rt_t >= 4 else rt_t
            clut_h_t = 1.0 if rt_t >= 4 else (0.0 if rt_t <= 1 else (0.35 if rt_t == 2 else 0.70))
            mask = base_adv.rooms_mask
            hp_b = base_adv.helper_pos
            ce_b = base_adv.carried_errands
            dm_b = base_adv.done_mask
            if s2_h_cache is not None:
                bk = (0, mask, hp_b, ce_b, dm_b, rt_bkt)
                cached_b = s2_h_cache.get(bk)
                if cached_b is not None:
                    base_h_val, act_z, base_drags, n_uns, c_mult = cached_b
                else:
                    meta_out: list[Any] = []
                    base_h_val = _evaluate_joint_work_only(base_adv, seen_mask, act_h_t, base_rem_slows, meta_out)
                    act_z, bd0, bd1, bd2, bd3, n_uns, c_mult = meta_out
                    base_drags = (bd0, bd1, bd2, bd3)
                    s2_h_cache[bk] = (base_h_val, act_z, base_drags, n_uns, c_mult)
            else:
                meta_out = []
                base_h_val = _evaluate_joint_work_only(base_adv, seen_mask, act_h_t, base_rem_slows, meta_out)
                act_z, bd0, bd1, bd2, bd3, n_uns, c_mult = meta_out
                base_drags = (bd0, bd1, bd2, bd3)

            edc_after = fs.event_deck_count - 1
            tf_d0 = (
                1.75 * (1.0 if rt_t >= edc_after else (rt_t / edc_after))
                if (tf_in_deck and base_adv.clock_shields_count == 0 and edc_after > 0)
                else 0.0
            )
            inv_tau = 1.0 / _TAU
            total_v = 0.0

            # 1) Tools 0..2 (zero clones!)
            if p1[0] > 0.0 or p1[1] > 0.0 or p1[2] > 0.0:
                ic, ss, av = base_adv.ready_tools
                tcap = rs.toolbox_cap
                t_full = (tcap is not None and (ic + ss + av) >= tcap) or rt_t == 0
                util_s = 1.0 if rt_t >= 4 else (rt_t * 0.25)
                if p1[0] > 0.0:
                    dt = 0.0 if t_full else ((1.75 if ic == 0 else 1.15) * util_s)
                    total_v += p1[0] * _sigmoid((base_b_t + dt - base_h_val - tf_d0) * inv_tau)
                if p1[1] > 0.0:
                    dt = 0.0 if t_full else ((1.55 if ss == 0 else 1.05) * util_s)
                    total_v += p1[1] * _sigmoid((base_b_t + dt - base_h_val - tf_d0) * inv_tau)
                if p1[2] > 0.0:
                    dt = 0.0 if t_full else (7.35 if av == 0 else 7.65)
                    total_v += p1[2] * _sigmoid((base_b_t + dt - base_h_val - tf_d0) * inv_tau)

            # 2) Single-zone Slow-Downs 3..6 (exact zero-clone drag-delta when non-active / barrier / overflow-NONE!)
            abba_slot = hp_b[0]
            z_slots = base_adv.layout.zone_slots
            tf_alive = p1[9] > 0.0 and not (base_adv.clock_shields_count == 0 and base_adv.clock_remaining <= 1)
            need_z = (
                p1[3] > 0.0 or p1[7] > 0.0 or tf_alive,
                p1[4] > 0.0 or p1[7] > 0.0,
                p1[5] > 0.0 or p1[8] > 0.0,
                p1[6] > 0.0 or p1[8] > 0.0,
            )
            zone_h_vals: list[float] = [0.0, 0.0, 0.0, 0.0]
            for z in range(4):
                if not need_z[z]:
                    continue
                zs = z_slots[z]
                new_mask, outcome = fast_apply_zone_hit_mask(mask, abba_slot, zs)
                use_drag_delta = outcome == 3 or outcome == 0 or not (act_z & (1 << z))
                if not use_drag_delta and outcome == 1:
                    hit_s = ((new_mask ^ mask).bit_length() - 1) >> 1
                    if hp_b[0] != hit_s and hp_b[1] != hit_s and hp_b[2] != hit_s and hp_b[3] != hit_s:
                        # Check if at least one Clear room remains in Zone z
                        for s_c in zs:
                            if ((new_mask >> (s_c << 1)) & 3) == 0:
                                use_drag_delta = True
                                break
                if use_drag_delta:
                    nc = nl = nb = 0
                    ag = False
                    for s in zs:
                        st = (new_mask >> (s << 1)) & 3
                        if st == 0:
                            nc += 1
                        elif st == 1:
                            nl += 1
                            if abba_slot == s:
                                ag = True
                        else:
                            nb += 1
                    zr = base_rem_slows[z] - 1 if base_rem_slows[z] > 0 else 0
                    new_dz = _zone_drag_single(
                        nc,
                        nl,
                        nb,
                        ag,
                        bool(act_z & (1 << z)) or (n_uns > 0),
                        zr,
                        False,
                        False,
                        False,
                        c_mult,
                        n_uns,
                        rs.telegraphed_next_event,
                        clut_h_t,
                    )
                    hz = base_h_val - base_drags[z] + new_dz
                else:
                    if s2_h_cache is not None:
                        zk_s2 = (z + 1, new_mask, hp_b, ce_b, dm_b, rt_bkt)
                        hz_c = s2_h_cache.get(zk_s2)
                        if hz_c is not None:
                            hz = hz_c
                        else:
                            hz = _evaluate_joint_work_only(
                                base_adv,
                                seen_mask,
                                act_h_t,
                                _decrement_zone_rem_slows(base_rem_slows, 3 + z),
                                None,
                                new_mask,
                            )
                            s2_h_cache[zk_s2] = hz
                    else:
                        hz = _evaluate_joint_work_only(
                            base_adv,
                            seen_mask,
                            act_h_t,
                            _decrement_zone_rem_slows(base_rem_slows, 3 + z),
                            None,
                            new_mask,
                        )
                zone_h_vals[z] = hz
                pr = p1[3 + z]
                if pr > 0.0:
                    total_v += pr * _sigmoid((base_b_t - hz - tf_d0) * inv_tau)

            # 3) Double Troubles 7..8 (exact disjoint additive decomposition, zero clones!)
            if p1[7] > 0.0:
                h_dt = zone_h_vals[0] + zone_h_vals[1] - base_h_val
                total_v += p1[7] * _sigmoid((base_b_t - h_dt - tf_d0) * inv_tau)
            if p1[8] > 0.0:
                h_dt = zone_h_vals[2] + zone_h_vals[3] - base_h_val
                total_v += p1[8] * _sigmoid((base_b_t - h_dt - tf_d0) * inv_tau)

            # 4) Time Flies 9 (Kitchen hit + 1 Clock flip, tf_after=False, zero clones!)
            if tf_alive:
                total_v += p1[9] * _sigmoid((base_b_t - 8.75 - zone_h_vals[0]) * inv_tau)

            return total_v

        total_v = 0.0
        base_h_val_s: float | None = None
        zone_h_vals_s: list[float | None] = [None, None, None, None]

        # Zero-clone fast path for Tools 0..2 when deck won't trigger reshuffle penalty!
        fast_tool_ok = fs.event_deck_count > 0 and fs.turn_in_round < 4
        if fast_tool_ok and (p1[0] > 0.0 or p1[1] > 0.0 or p1[2] > 0.0):
            base_b_t, rt_t, act_h_t = _evaluate_budget(fs, rb)
            hk0 = (
                fs.rooms_mask,
                fs.clock_remaining if rs.event_draw_on_clock_remaining is not None else 0,
                fs.priority_chore_id if fs.priority_chore_id is not None else -1,
                base_rem_slows,
            )
            base_h_val_s = _evaluate_joint_work_only(fs, seen_mask, act_h_t, base_rem_slows)
            h_cache[hk0] = base_h_val_s
            edc_after = fs.event_deck_count - 1
            tf_d0 = (
                1.75 * (1.0 if rt_t >= edc_after else (rt_t / edc_after))
                if (tf_in_deck and fs.clock_shields_count == 0 and edc_after > 0)
                else 0.0
            )
            ic, ss, av = fs.ready_tools
            tcap = rs.toolbox_cap
            t_full = (tcap is not None and (ic + ss + av) >= tcap) or rt_t == 0
            util_s = 1.0 if rt_t >= 4 else (rt_t * 0.25)
            t_deltas = (
                0.0 if t_full else ((1.75 if ic == 0 else 1.15) * util_s),
                0.0 if t_full else ((1.55 if ss == 0 else 1.05) * util_s),
                0.0 if t_full else (7.35 if av == 0 else 7.65),
            )
            for e1 in (0, 1, 2):
                pr = p1[e1]
                if pr > 0.0:
                    total_v += pr * _sigmoid((base_b_t + t_deltas[e1] - base_h_val_s - tf_d0) / _TAU)
            ev_seq = (3, 4, 5, 6, 9, 7, 8)
        else:
            ev_seq = (0, 1, 2, 3, 4, 5, 6, 9, 7, 8)

        for e1 in ev_seq:
            prob1 = p1[e1]
            if prob1 <= 0.0:
                continue
            if disjoint_dt_ok and (e1 == 7 or e1 == 8):
                z1, z2 = (0, 1) if e1 == 7 else (2, 3)
                if base_h_val_s is not None and zone_h_vals_s[z1] is not None and zone_h_vals_s[z2] is not None:
                    after_ev = fast_apply_event_type(fs, e1)
                    if after_ev.phase == "LOST":
                        continue
                    fs_adv = fast_apply_advance_turn(after_ev) if after_ev.turn_in_round == 4 else after_ev
                    if fs_adv.phase == "LOST":
                        continue
                    if fs_adv.pending_overflow_events == 0:
                        b_dt, rt_dt, _ = _evaluate_budget(fs_adv, rb)
                        h_dt = zone_h_vals_s[z1] + zone_h_vals_s[z2] - base_h_val_s  # type: ignore[operator]
                        tf_d = (
                            1.75 * (1.0 if rt_dt >= fs_adv.event_deck_count else (rt_dt / fs_adv.event_deck_count))
                            if (tf_in_deck and fs_adv.clock_shields_count == 0 and fs_adv.event_deck_count > 0)
                            else 0.0
                        )
                        total_v += prob1 * _sigmoid((b_dt - h_dt - tf_d) / _TAU)
                        continue

            after_ev = fast_apply_event_type(fs, e1)
            if after_ev.phase == "LOST":
                continue
            tf_after = tf_in_deck and e1 != EVT_TIME_FLIES
            rem_after = _decrement_zone_rem_slows(base_rem_slows, e1)
            v = _eval_after_event_and_eor(
                after_ev,
                seen_mask,
                tf_after,
                p1,
                rb,
                joint_detail=True,
                h_cache=h_cache,
                zone_rem_slows=rem_after,
            )
            total_v += prob1 * v
            if disjoint_dt_ok and e1 <= 6:
                hk = (
                    after_ev.rooms_mask,
                    0,
                    after_ev.priority_chore_id if after_ev.priority_chore_id is not None else -1,
                    rem_after,
                )
                hv = h_cache.get(hk)
                if e1 <= 2 and base_h_val_s is None and hv is not None:
                    base_h_val_s = hv
                elif 3 <= e1 <= 6 and hv is not None:
                    zone_h_vals_s[e1 - 3] = hv
        return total_v

    # 2-Event Turn (without replacement + commuting pair merging when safe!)
    ordered_required = (
        rs.zone_overflow_rule in ("NEXT_CLEAR_SCAN", "EXTRA_EVENT")
        or fs.event_deck_count <= 1
        or rs.toolbox_cap is not None
    )

    if not ordered_required:
        p2_table: list[tuple[float, ...] | None] = [None] * 10
        for e1 in range(10):
            if p1[e1] > 0.0:
                p2_table[e1] = _conditioned_second_draw_probs(obs, e1)

        pair_weights: dict[tuple[int, int], float] = {}
        for e1 in range(10):
            pr1 = p1[e1]
            if pr1 <= 0.0:
                continue
            p2 = p2_table[e1]
            assert p2 is not None
            for e2 in range(10):
                pr2 = p2[e2]
                if pr2 <= 0.0:
                    continue
                key = (e1, e2) if e1 <= e2 else (e2, e1)
                pair_weights[key] = pair_weights.get(key, 0.0) + pr1 * pr2

        total_v = 0.0
        for (e1, e2), weight in pair_weights.items():
            fs1 = fast_apply_event_type(fs, e1)
            if fs1.phase == "LOST":
                continue
            fs2 = fast_apply_event_type(fs1, e2)
            if fs2.phase == "LOST":
                continue
            tf_after = tf_in_deck and e1 != EVT_TIME_FLIES and e2 != EVT_TIME_FLIES
            rem_after = _decrement_zone_rem_slows(_decrement_zone_rem_slows(base_rem_slows, e1), e2)
            v = _eval_after_event_and_eor(
                fs2,
                seen_mask,
                tf_after,
                p1,
                rb,
                joint_detail=True,
                h_cache=h_cache,
                zone_rem_slows=rem_after,
            )
            total_v += weight * v
        return total_v

    # Ordered 2-Event tree (handles NEXT_CLEAR_SCAN, EXTRA_EVENT, and deck_count <= 1 reshuffle!)
    total_v = 0.0
    for e1, pr1 in enumerate(p1):
        if pr1 <= 0.0:
            continue
        fs1 = fast_apply_event_type(fs, e1)
        if fs1.phase == "LOST":
            continue
        rem1 = _decrement_zone_rem_slows(base_rem_slows, e1)
        if fs1.event_deck_count == 0:
            disc_e1 = e1 if (3 <= e1 <= 8) else None
            p2 = _compute_discard_probs(obs.event_discard, extra_ic, extra_ss, disc_e1)
        elif fs.event_deck_count == 0:
            p2 = p1
        else:
            p2 = _conditioned_second_draw_probs(obs, e1)

        if sum(p2) <= 0.0:
            total_v += pr1 * _eval_after_event_and_eor(
                fs1,
                seen_mask,
                False,
                p1,
                rb,
                joint_detail=True,
                h_cache=h_cache,
                zone_rem_slows=rem1,
            )
            continue

        for e2, pr2 in enumerate(p2):
            if pr2 <= 0.0:
                continue
            fs2 = fast_apply_event_type(fs1, e2)
            rem2 = _decrement_zone_rem_slows(rem1, e2)
            v = _eval_after_event_and_eor(
                fs2,
                seen_mask,
                tf_in_deck and e1 != EVT_TIME_FLIES and e2 != EVT_TIME_FLIES,
                p2,
                rb,
                joint_detail=True,
                h_cache=h_cache,
                zone_rem_slows=rem2,
            )
            total_v += (pr1 * pr2) * v

    return total_v


# ---------------------------------------------------------------------------
# Policy Interface & Implementations
# ---------------------------------------------------------------------------


class Policy(Protocol):
    name: str

    def choose_turn_plan(self, obs: ObservableState) -> tuple[PlanStep, ...]:
        ...


@dataclass(slots=True)
class ScoredPlan:
    steps: tuple[PlanStep, ...]
    win_prob: float
    runner_up_steps: tuple[PlanStep, ...] | None
    runner_up_win_prob: float | None
    num_candidates: int


def _stage1_eval_simple_batch(
    cands: list[TurnCandidate],
    obs: ObservableState,
    base_probs: tuple[float, ...],
    zone_hit_cache: dict[tuple[int, int], tuple[int, int, int, int]],
    zone_eval_cache: dict[tuple[Any, ...], tuple[Any, ...]],
    base_rem_slows: tuple[int, int, int, int],
    row_cache: dict[tuple[int, ...], tuple[int, int, tuple[tuple[int, float], ...], int]],
    carry_lim: int | None,
    tcap: int | None,
) -> None:
    """Bit-for-bit identical batched Stage-1 screen for zero-gate hidden-event rules (e.g. v3_official)."""
    tir = obs.turn_in_round
    is_eor = tir == 4
    if tir < 4:
        rem_turns_this_round = 4 - tir
        mommy_this_round = 1 if tir < 3 else 0
        act_h = (obs.active_helper + 1) & 3
    else:
        rem_turns_this_round = 0
        mommy_this_round = 0
        act_h = 0

    clk_r = obs.clock_remaining
    obs_tf = obs.time_flies_in_deck
    edc = obs.event_deck_count
    p0, p1, p2, p3, p4, p5, p6, p7, p8, p9 = base_probs
    inv_tau = 1.0 / _TAU
    exp_fn = _EXP
    z_slots = obs.layout.zone_slots
    ce_ez = CHORE_END_ZONE
    ce_sz = CHORE_START_ZONE
    ce_is_e = CHORE_IS_ERRAND
    m_dist = MANHATTAN_DIST

    mom_lag = 0.15 * ((2 - act_h) & 3)
    lag_3 = 0.15 * ((3 - act_h) & 3)
    lag_0 = 0.15 * ((0 - act_h) & 3)
    lag_1 = 0.15 * ((1 - act_h) & 3)

    budget_cache: dict[tuple[tuple[int, int, int], int], tuple[bool, float, int, int, float, bool, float, float, float]] = {}

    for cand in cands:
        fs = cand.end_fs
        ph = fs.phase
        if ph == "WON":
            cand.stage1_val = 1.0
            continue
        if ph == "LOST":
            cand.stage1_val = 0.0
            continue

        rt_tools = fs.ready_tools
        sh = fs.clock_shields_count
        bk = (rt_tools, sh)
        b_ent = budget_cache.get(bk)
        if b_ent is None:
            if is_eor and sh == 0 and clk_r <= 1:
                b_ent = (True, 0.0, 0, 0, 0.0, True, 0.0, 0.0, 0.0)
            else:
                full_r = (clk_r - 1) + sh
                if full_r < 0:
                    full_r = 0
                rem_t = rem_turns_this_round + (full_r << 2)
                b_val = 2.0 * rem_t + 0.75 * (mommy_this_round + full_r)
                ic, ss, av = rt_tools
                if (ic or ss or av) and rem_t > 0:
                    us = 1.0 if rem_t >= 4 else (rem_t * 0.25)
                    cd = 0.45 if (tcap is not None and (ic + ss + av) >= tcap) else 0.0
                    if ic > 0:
                        b_val += ((1.75 - cd) + (ic - 1) * 1.15) * us
                    if ss > 0:
                        b_val += ((1.55 - cd) + (ss - 1) * 1.05) * us
                    if av > 0:
                        b_val += (7.35 - cd) + (av - 1) * 7.65
                eff_sh = sh - 1 if (is_eor and sh > 0) else sh
                tf_ex = (
                    1.75 * (1.0 if rem_t >= edc else (rem_t / edc))
                    if (obs_tf and eff_sh == 0 and edc > 0)
                    else 0.0
                )
                one_flip_dead = (sh == 0 and clk_r <= 1) or (is_eor and (sh + clk_r <= 2))
                tf_dead = p9 > 0.0 and one_flip_dead
                t_full = tcap is not None and (ic + ss + av) >= tcap
                if clk_r <= 1 and sh == 0:
                    rt_s1 = 0 if is_eor else (4 - tir)
                    if rt_s1 == 0:
                        d_t0 = d_t1 = d_t2 = 0.0
                    else:
                        u_s1 = rt_s1 * 0.25
                        d_t0 = 0.0 if t_full else ((1.75 if ic == 0 else 1.15) * u_s1)
                        d_t1 = 0.0 if t_full else ((1.55 if ss == 0 else 1.05) * u_s1)
                        d_t2 = 0.0 if t_full else (7.35 if av == 0 else 7.65)
                else:
                    d_t0 = 0.0 if t_full else (1.75 if ic == 0 else 1.15)
                    d_t1 = 0.0 if t_full else (1.55 if ss == 0 else 1.05)
                    d_t2 = 0.0 if t_full else (7.35 if av == 0 else 7.65)
                fr_no_av = 1 if (full_r == 0 and av == 0 and rem_turns_this_round > 0) else 0
                b_ent = (False, b_val, rem_t, fr_no_av, tf_ex, tf_dead, d_t0, d_t1, d_t2)
            budget_cache[bk] = b_ent

        eor_dead, b_val, rem_t, fr_no_av, tf_ex, tf_dead, d_t0, d_t1, d_t2 = b_ent
        if eor_dead:
            cand.stage1_val = 0.0
            continue

        mask = fs.rooms_mask
        hp = fs.helper_pos
        zk: tuple[Any, ...] = (mask, hp) if rem_t >= 4 else (mask, hp, rem_t, fr_no_av)
        cached_z = zone_eval_cache.get(zk)
        if cached_z is None:
            base_b, base_h, act_z, _ = _evaluate_stage1_core(
                fs, obs_tf, cand.early_reveal_bonus, zone_eval_cache, base_rem_slows, row_cache
            )
            base_slack = base_b - base_h
            n_unseen = fs.chore_deck_count + fs.pending_refills
        else:
            (
                tc_best,
                err_best,
                h_err_best,
                dn1_sum,
                dn0_t,
                dd_t,
                all_blk_z_mask,
                all_blk_u_t,
                blocked_n,
                cluttered_n,
            ) = cached_z
            mom_best = h_err_best[2]
            c0, c1, c2, c3 = fs.carried_errands
            h_vis = 0.0
            total_carried = 0
            act_z = 0
            mom_free_left = 1
            if c2 or c3 or c0 or c1:
                mom_seq_pen = 0.30 if (carry_lim is not None and len(c2) >= carry_lim) else 0.0
                p2_slot = hp[2]
                if c2:
                    total_carried += len(c2)
                    for cid in c2:
                        ez = ce_ez[cid]
                        act_z |= 1 << ez
                        if mom_free_left:
                            h_vis += mom_best[ez] + 0.25 + mom_lag
                            mom_free_left = 0
                        else:
                            h_vis += mom_best[ez] + 0.95 + mom_lag
                if c3:
                    total_carried += len(c3)
                    hb_3 = h_err_best[3]
                    d_meet = 0 if hp[3] == p2_slot else 1
                    for cid in c3:
                        ez = ce_ez[cid]
                        act_z |= 1 << ez
                        hbv = hb_3[ez]
                        c_d = hbv + 1.0 + lag_3
                        if hbv > 0.0:
                            c_m = d_meet + mom_best[ez] + (0.45 if mom_free_left else 1.15) + mom_lag + mom_seq_pen
                            if c_m < c_d:
                                h_vis += c_m
                                mom_free_left = 0
                                continue
                        h_vis += c_d
                if c0:
                    total_carried += len(c0)
                    hb_0 = h_err_best[0]
                    d_meet = m_dist[hp[0]][p2_slot]
                    for cid in c0:
                        ez = ce_ez[cid]
                        act_z |= 1 << ez
                        hbv = hb_0[ez]
                        c_d = hbv + 1.0 + lag_0
                        if hbv > 0.0:
                            c_m = d_meet + mom_best[ez] + (0.45 if mom_free_left else 1.15) + mom_lag + mom_seq_pen
                            if c_m < c_d:
                                h_vis += c_m
                                mom_free_left = 0
                                continue
                        h_vis += c_d
                if c1:
                    total_carried += len(c1)
                    hb_1 = h_err_best[1]
                    d_meet = m_dist[hp[1]][p2_slot]
                    for cid in c1:
                        ez = ce_ez[cid]
                        act_z |= 1 << ez
                        hbv = hb_1[ez]
                        c_d = hbv + 1.0 + lag_1
                        if hbv > 0.0:
                            c_m = d_meet + mom_best[ez] + (0.45 if mom_free_left else 1.15) + mom_lag + mom_seq_pen
                            if c_m < c_d:
                                h_vis += c_m
                                mom_free_left = 0
                                continue
                        h_vis += c_d

            cr = fs.chore_row
            if cr:
                rc = row_cache.get(cr)
                if rc is None:
                    tc_zm = 0
                    tc_cnt = 0
                    row_act = 0
                    err_l_r: list[tuple[int, float]] = []
                    for cid in cr:
                        if ce_is_e[cid]:
                            sz = ce_sz[cid]
                            ez = ce_ez[cid]
                            row_act |= (1 << sz) | (1 << ez)
                            err_l_r.append((sz, 1.5 if sz != ez else 0.0))
                        else:
                            z = ce_sz[cid]
                            zb = 1 << z
                            row_act |= zb
                            tc_zm |= zb
                            tc_cnt += 1
                    rc = (tc_zm, tc_cnt, tuple(err_l_r), row_act)
                    row_cache[cr] = rc
                tc_zm, tc_cnt, err_info, row_act = rc
                act_z |= row_act
                if tc_cnt:
                    h_vis += tc_cnt
                    if tc_zm & 1:
                        h_vis += tc_best[0]
                    if tc_zm & 2:
                        h_vis += tc_best[1]
                    if tc_zm & 4:
                        h_vis += tc_best[2]
                    if tc_zm & 8:
                        h_vis += tc_best[3]
                for sz, extra_z in err_info:
                    c_mom = mom_best[sz] + (1.25 if mom_free_left else 1.85) + extra_z
                    c_any = err_best[sz] + 2.0 + extra_z
                    if c_mom < c_any:
                        h_vis += c_mom
                        mom_free_left = 0
                    else:
                        h_vis += c_any

            if all_blk_z_mask & act_z:
                ab_act = all_blk_z_mask & act_z
                if ab_act & 1:
                    h_vis += all_blk_u_t[0]
                if ab_act & 2:
                    h_vis += all_blk_u_t[1]
                if ab_act & 4:
                    h_vis += all_blk_u_t[2]
                if ab_act & 8:
                    h_vis += all_blk_u_t[3]

            n_unseen = fs.chore_deck_count + fs.pending_refills
            h_unseen = n_unseen * 2.85 - 0.25 * fs.done_mask.bit_count() - 0.14 * total_carried
            h_drag = 0.0
            if cluttered_n or blocked_n:
                if n_unseen > 0:
                    h_drag = dn1_sum
                else:
                    h_drag = (
                        (dn0_t[0] if (act_z & 1) else dd_t[0])
                        + (dn0_t[1] if (act_z & 2) else dd_t[1])
                        + (dn0_t[2] if (act_z & 4) else dd_t[2])
                        + (dn0_t[3] if (act_z & 8) else dd_t[3])
                    )
            base_slack = (b_val + cand.early_reveal_bonus) - (h_vis + h_unseen + h_drag + tf_ex)

        abba_slot = hp[0]
        zhk = (mask, abba_slot)
        outcomes = zone_hit_cache.get(zhk)
        if outcomes is None:
            _, o0 = fast_apply_zone_hit_mask(mask, abba_slot, z_slots[0])
            _, o1 = fast_apply_zone_hit_mask(mask, abba_slot, z_slots[1])
            _, o2 = fast_apply_zone_hit_mask(mask, abba_slot, z_slots[2])
            _, o3 = fast_apply_zone_hit_mask(mask, abba_slot, z_slots[3])
            outcomes = (o0, o1, o2, o3)
            zone_hit_cache[zhk] = outcomes
        o0, o1, o2, o3 = outcomes
        has_u = n_unseen > 0
        if o0 == 1:
            zd0 = -1.25 if (act_z & 1) else (-0.75 if has_u else 0.0)
        elif o0 == 2:
            zd0 = -2.4 if (act_z & 1) else (-1.8 if has_u else 0.0)
        else:
            zd0 = 0.0
        if o1 == 1:
            zd1 = -1.25 if (act_z & 2) else (-0.75 if has_u else 0.0)
        elif o1 == 2:
            zd1 = -2.4 if (act_z & 2) else (-1.8 if has_u else 0.0)
        else:
            zd1 = 0.0
        if o2 == 1:
            zd2 = -1.25 if (act_z & 4) else (-0.75 if has_u else 0.0)
        elif o2 == 2:
            zd2 = -2.4 if (act_z & 4) else (-1.8 if has_u else 0.0)
        else:
            zd2 = 0.0
        if o3 == 1:
            zd3 = -1.25 if (act_z & 8) else (-0.75 if has_u else 0.0)
        elif o3 == 2:
            zd3 = -2.4 if (act_z & 8) else (-1.8 if has_u else 0.0)
        else:
            zd3 = 0.0

        if not tf_dead:
            x = (
                base_slack
                + p0 * d_t0
                + p1 * d_t1
                + p2 * d_t2
                + p3 * zd0
                + p4 * zd1
                + p5 * zd2
                + p6 * zd3
                + p7 * (zd0 + zd1)
                + p8 * (zd2 + zd3)
                + p9 * (-8.75 + zd0)
            ) * inv_tau
            if x >= 20.0:
                cand.stage1_val = 1.0
            elif x <= -20.0:
                cand.stage1_val = 0.0
            else:
                cand.stage1_val = 1.0 / (1.0 + exp_fn(-x))
        else:
            base_v = _sigmoid(base_slack * inv_tau)
            total_v = 0.0
            if p0 > 0.0:
                total_v += p0 * (base_v if d_t0 == 0.0 else _sigmoid((base_slack + d_t0) * inv_tau))
            if p1 > 0.0:
                total_v += p1 * (base_v if d_t1 == 0.0 else _sigmoid((base_slack + d_t1) * inv_tau))
            if p2 > 0.0:
                total_v += p2 * (base_v if d_t2 == 0.0 else _sigmoid((base_slack + d_t2) * inv_tau))
            if p3 > 0.0:
                total_v += p3 * (base_v if zd0 == 0.0 else _sigmoid((base_slack + zd0) * inv_tau))
            if p4 > 0.0:
                total_v += p4 * (base_v if zd1 == 0.0 else _sigmoid((base_slack + zd1) * inv_tau))
            if p5 > 0.0:
                total_v += p5 * (base_v if zd2 == 0.0 else _sigmoid((base_slack + zd2) * inv_tau))
            if p6 > 0.0:
                total_v += p6 * (base_v if zd3 == 0.0 else _sigmoid((base_slack + zd3) * inv_tau))
            if p7 > 0.0:
                total_v += p7 * _sigmoid((base_slack + zd0 + zd1) * inv_tau)
            if p8 > 0.0:
                total_v += p8 * _sigmoid((base_slack + zd2 + zd3) * inv_tau)
            cand.stage1_val = total_v


class SmartCoopPlanner:
    """General engine-driven cooperative planner consuming strictly ObservableState."""

    def __init__(
        self,
        *,
        top_k: int = 6,
        use_stage2: bool = True,
        rollout_fast: bool = False,
        rollout_mode: bool = False,
        name: str = "SmartCoopPlanner",
    ) -> None:
        self.top_k = top_k
        self.use_stage2 = use_stage2
        self.rollout_fast = rollout_fast
        self.rollout_mode = rollout_mode
        self.name = name

    def rank_candidates(self, obs: ObservableState) -> list[TurnCandidate]:
        cands = expand_turn_candidates(obs, rollout_mode=self.rollout_mode)
        if not cands:
            return []
        if len(cands) == 1:
            cands[0].stage1_val = 1.0 if cands[0].end_fs.phase == "WON" else 0.5
            cands[0].stage2_val = cands[0].stage1_val
            return cands

        zone_eval_cache: dict[tuple[Any, ...], tuple[Any, ...]] = {}
        rem_turns_est = (4 - obs.turn_in_round) + 4 * max(0, (obs.clock_remaining - 1) + obs.clock_shields_count)
        base_rem_slows = _compute_zone_rem_slows(obs, obs.event_deck_count, rem_turns_est)

        if self.rollout_fast:
            tf_in = obs.time_flies_in_deck
            inv_tau = 1.0 / _TAU
            for c in cands:
                fs = c.end_fs
                if fs.phase == "WON":
                    c.stage1_val = 1.0
                elif fs.phase == "LOST":
                    c.stage1_val = 0.0
                else:
                    b, h = _evaluate_stage1_fast(
                        fs, tf_in, c.early_reveal_bonus, zone_eval_cache, base_rem_slows
                    )
                    slack = b - h
                    if tf_in and fs.clock_remaining <= 1 and fs.clock_shields_count == 0:
                        slack -= 8.0
                    c.stage1_val = _sigmoid(slack * inv_tau)
                c.stage2_val = c.stage1_val
            cands.sort(key=lambda c: (c.stage1_val, c.early_reveal_bonus, -c.ap_wasted, -len(c.steps)), reverse=True)
            return cands

        base_probs = obs.next_event_type_probs()
        base_probs_nz = sum(base_probs) > 0.0
        if obs.event_deck_count <= 1:
            base_disc_ic = sum(1 for c in obs.event_discard if c < 10 and TOOL_KIND_BY_IDX[c] == TOOL_ICE_COFFEE)
            base_disc_ss = sum(1 for c in obs.event_discard if c < 10 and TOOL_KIND_BY_IDX[c] == TOOL_SNACK_SUMMONS)
        else:
            base_disc_ic = 0
            base_disc_ss = 0
        zone_hit_cache: dict[tuple[int, int], tuple[int, int, int, int]] = {}
        row_cache: dict[tuple[int, ...], tuple[int, int, tuple[tuple[int, float], ...], int]] = {}

        # Stage 1: Fast screen on all unique end states
        rs = obs.ruleset
        (
            _zl,
            _cnb,
            _ov,
            _tele,
            _gbr,
            has_any_gate,
            _bp,
            carry_lim_f,
            tcap_f,
            _bsm,
            _pnn,
            crunch_clk_f,
            extra_mek_f,
        ) = _get_rs_flags(rs)
        if (
            not has_any_gate
            and obs.top_event_type is None
            and obs.event_deck_count > 0
            and base_probs_nz
            and crunch_clk_f is None
            and not extra_mek_f
        ):
            _stage1_eval_simple_batch(
                cands,
                obs,
                base_probs,
                zone_hit_cache,
                zone_eval_cache,
                base_rem_slows,
                row_cache,
                carry_lim_f,
                tcap_f,
            )
        else:
            for c in cands:
                c.stage1_val = _stage1_eval_candidate(
                    c,
                    obs,
                    base_probs,
                    base_disc_ic,
                    base_disc_ss,
                    zone_hit_cache,
                    zone_eval_cache,
                    base_rem_slows,
                    base_probs_nz,
                    row_cache,
                )
        cands.sort(key=lambda c: (c.stage1_val, c.early_reveal_bonus, -c.ap_wasted, -len(c.steps)), reverse=True)

        if not self.use_stage2:
            for c in cands:
                c.stage2_val = c.stage1_val
            return cands

        # Stage 2: Exact joint h* + exact 1- or 2-Event tree on Top K (always >=3; skip >2.4 AP Stage-1 blowouts).
        # Under hidden-event global Blocked-room rules (clean-house, EOR tax, meltdown), Stage 1's analytical
        # screen cannot evaluate exact post-event multi-helper unblock plans, so inspect up to 10 candidates
        # while keeping top_k=6 fast-path speed on v3_official and telegraphed Forecast rules.
        rs = obs.ruleset
        eff_top_k = self.top_k
        hidden_global_blk = (
            obs.top_event_type is None
            and (
                rs.clean_house_to_win != "NONE"
                or rs.end_of_round_blocked_tax_threshold is not None
                or rs.max_blocked_meltdown is not None
            )
        )
        multi_ev_or_blk = hidden_global_blk or crunch_clk_f is not None or extra_mek_f
        if eff_top_k >= 6 and multi_ev_or_blk:
            eff_top_k = max(eff_top_k, 10)
        k = min(eff_top_k, len(cands))
        s1_best = cands[0].stage1_val
        s1_best_rem = 1.0 - s1_best
        s2_ratio = 2.45 if multi_ev_or_blk else (1.704604 if has_any_gate else 1.559623)
        s2_cut = 0
        for idx in range(k):
            if idx >= 3:
                v_i = cands[idx].stage1_val
                if s1_best * (1.0 - v_i) > s2_ratio * v_i * s1_best_rem:
                    break
            s2_cut = idx + 1

        if multi_ev_or_blk and s2_cut < len(cands):
            top_indices: list[int] = list(range(s2_cut))
            top_idx_set: set[int] = set(top_indices)
            present_cats = 0
            for idx in top_indices:
                present_cats |= cands[idx].category_mask
            for cat_bit in (
                CAT_USE_AVIEL,
                CAT_USE_COFFEE,
                CAT_USE_SNACK,
                CAT_TIDY,
                CAT_MISSION,
                CAT_HOLD_TOOLS,
            ):
                if present_cats & cat_bit:
                    continue
                for idx in range(s2_cut, len(cands)):
                    c_i = cands[idx]
                    if (c_i.category_mask & cat_bit) and c_i.stage1_val > 0.01:
                        top_indices.append(idx)
                        top_idx_set.add(idx)
                        present_cats |= c_i.category_mask
                        break
            top = [cands[idx] for idx in top_indices]
            rest = [cands[idx] for idx in range(len(cands)) if idx not in top_idx_set]
        else:
            top = cands[:s2_cut]
            rest = cands[s2_cut:]

        s2_h_cache: dict[tuple[Any, ...], Any] = {}
        for c in top:
            c.stage2_val = _stage2_eval_candidate(
                c, obs, base_probs, base_disc_ic, base_disc_ss, base_rem_slows, s2_h_cache
            )
        top.sort(key=lambda c: (c.stage2_val, c.early_reveal_bonus, -c.ap_wasted, -len(c.steps)), reverse=True)
        for c in rest:
            c.stage2_val = c.stage1_val
        return top + rest

    def choose_scored_plan(self, obs: ObservableState) -> ScoredPlan:
        ranked = self.rank_candidates(obs)
        if not ranked:
            return ScoredPlan((("END",),), 0.0, None, None, 0)
        best = ranked[0]
        runner = ranked[1] if len(ranked) > 1 else None
        return ScoredPlan(
            steps=best.steps,
            win_prob=best.stage2_val if self.use_stage2 else best.stage1_val,
            runner_up_steps=runner.steps if runner is not None else None,
            runner_up_win_prob=(
                (runner.stage2_val if self.use_stage2 else runner.stage1_val)
                if runner is not None
                else None
            ),
            num_candidates=len(ranked),
        )

    def choose_turn_plan(self, obs: ObservableState) -> tuple[PlanStep, ...]:
        return self.choose_scored_plan(obs).steps


class RandomLegalPolicy:
    """Uniform random legal move/action policy consuming strictly ObservableState."""

    def __init__(self, seed: int = 0, name: str = "RandomLegalPolicy") -> None:
        self._rng = random.Random(seed)
        self.name = name

    def _legal_single_steps(self, fs: FastState) -> list[PlanStep]:
        if fs.phase != "TURN":
            return []
        steps: list[PlanStep] = []
        active = fs.active_helper
        slot = fs.helper_pos[active]
        mask = fs.rooms_mask
        rst = (mask >> (slot << 1)) & 3
        rz = fs.layout.room_zones[slot]
        rs = fs.ruleset
        z_locked = rs.zone_blocked_lockout and bool(mask & fs.layout.zone_blocked_masks[rz])
        mates = [h for h in range(4) if h != active and fs.helper_pos[h] == slot]
        has_mate = len(mates) > 0
        has_ap = fs.actions_remaining > 0
        mommy_free = active == HELPER_MOMMY and not fs.mommy_free_errand_used
        clim = rs.errand_carry_limit

        if has_ap:
            for s in fast_legal_moves(fs):
                steps.append(("MOVE", s))
            if rst == 1 or (rst == 2 and (has_mate or active == HELPER_ABBA)):
                steps.append(("TIDY",))
            if has_mate and not z_locked and (rst == 0 or (rst == 1 and fs.helper_pos[HELPER_NAEL] == slot)):
                for cid in fs.chore_row:
                    if not CHORE_IS_ERRAND[cid] and CHORE_START_ZONE[cid] == rz:
                        steps.append(("TEAM", cid))
            ic, ss, av = fs.ready_tools
            if ic > 0 and (mask & CLUTTERED_BITS_MASK):
                clut = [s for s in range(9) if ((mask >> (s << 1)) & 3) == 1]
                if len(clut) == 1:
                    steps.append(("COFFEE", (clut[0],)))
                else:
                    steps.append(("COFFEE", tuple(self._rng.sample(clut, 2))))
            if ss > 0:
                for h in range(4):
                    if h != active and fs.helper_pos[h] != slot:
                        steps.append(("SNACK", h))
            if av > 0 and fs.clock_shields_count < fs.clock_remaining:
                steps.append(("AVIEL",))

        if (has_ap or mommy_free) and not z_locked and (rst == 0 or (rst == 1 and active == HELPER_MOMMY)):
            for cid in fs.carried_errands[active]:
                if CHORE_END_ZONE[cid] == rz:
                    steps.append(("DELIVER", cid))
            if clim is None or len(fs.carried_errands[active]) < clim:
                for cid in fs.chore_row:
                    if CHORE_IS_ERRAND[cid] and CHORE_START_ZONE[cid] == rz:
                        steps.append(("PICKUP", cid))

        if not steps:
            steps.append(("END",))
        return steps

    def choose_turn_plan(self, obs: ObservableState) -> tuple[PlanStep, ...]:
        fs = fast_from_observable(obs)
        choices = self._legal_single_steps(fs)
        return (self._rng.choice(choices),)


class CasualPolicy:
    """Simple 1-step local greedy family heuristic (models intuitive casual / kid play)."""

    def __init__(self, name: str = "CasualPolicy") -> None:
        self.name = name

    def choose_turn_plan(self, obs: ObservableState) -> tuple[PlanStep, ...]:
        fs = fast_from_observable(obs)
        if fs.phase != "TURN":
            return (("END",),)

        active = fs.active_helper
        slot = fs.helper_pos[active]
        mask = fs.rooms_mask
        rst = (mask >> (slot << 1)) & 3
        rz = fs.layout.room_zones[slot]
        rs = fs.ruleset
        z_locked = rs.zone_blocked_lockout and bool(mask & fs.layout.zone_blocked_masks[rz])
        mates = [h for h in range(4) if h != active and fs.helper_pos[h] == slot]
        has_mate = len(mates) > 0
        has_ap = fs.actions_remaining > 0
        mommy_free = active == HELPER_MOMMY and not fs.mommy_free_errand_used
        clim = rs.errand_carry_limit

        # 1. Deliver carried Errand if already in target zone!
        if (has_ap or mommy_free) and not z_locked and (rst == 0 or (rst == 1 and active == HELPER_MOMMY)):
            for cid in fs.carried_errands[active]:
                if CHORE_END_ZONE[cid] == rz:
                    return (("DELIVER", cid),)

        prio_cid = (
            fs.priority_chore_id
            if (rs.priority_leftmost_mission != "NONE" and fs.priority_chore_id is not None)
            else None
        )

        # 2. Finish Team Chore right here! (Prefer pushed-forward Priority Mission if active)
        if has_ap and has_mate and not z_locked:
            if rst == 0 or (rst == 1 and fs.helper_pos[HELPER_NAEL] == slot):
                if prio_cid is not None and prio_cid in fs.chore_row and not CHORE_IS_ERRAND[prio_cid] and CHORE_START_ZONE[prio_cid] == rz:
                    return (("TEAM", prio_cid),)
                for cid in fs.chore_row:
                    if not CHORE_IS_ERRAND[cid] and CHORE_START_ZONE[cid] == rz:
                        return (("TEAM", cid),)

        # 3. Pick Up Errand right here! (Prefer pushed-forward Priority Mission if active)
        if (has_ap or mommy_free) and not z_locked and (rst == 0 or (rst == 1 and active == HELPER_MOMMY)):
            if clim is None or len(fs.carried_errands[active]) < clim:
                if prio_cid is not None and prio_cid in fs.chore_row and CHORE_IS_ERRAND[prio_cid] and CHORE_START_ZONE[prio_cid] == rz:
                    return (("PICKUP", prio_cid),)
                for cid in fs.chore_row:
                    if CHORE_IS_ERRAND[cid] and CHORE_START_ZONE[cid] == rz:
                        return (("PICKUP", cid),)

        if not has_ap:
            return (("END",),)

        # 4. Play Cousin Aviel eagerly if available in Toolbox (casual kids love playing tools!)
        ic, ss, av = fs.ready_tools
        if av > 0 and fs.clock_shields_count < fs.clock_remaining:
            return (("AVIEL",),)

        # 5. Unblock current Blocked room if legal
        if rst == 2 and (has_mate or active == HELPER_ABBA):
            return (("TIDY",),)

        # 5b. Under active Blocked-room House Rules, summon a teammate if standing alone in a Blocked room with Snack
        has_blk_rule = (
            rs.zone_blocked_lockout
            or rs.clean_house_to_win != "NONE"
            or rs.end_of_round_blocked_tax_threshold is not None
            or rs.max_blocked_meltdown is not None
        )
        if has_blk_rule and rst == 2 and not has_mate and active != HELPER_ABBA and ss > 0:
            for h_call in (HELPER_ABBA, HELPER_MOMMY, HELPER_MEKIMI, HELPER_NAEL):
                if h_call != active and fs.helper_pos[h_call] != slot:
                    return (("SNACK", h_call),)

        # 6. Use Ice Coffee if >=2 rooms cluttered
        clut_slots = [s for s in range(9) if ((mask >> (s << 1)) & 3) == 1]
        if ic > 0 and len(clut_slots) >= 2:
            return (("COFFEE", (clut_slots[0], clut_slots[1])),)

        # 7. Tidy current Cluttered room if there's a mission for this zone
        if rst == 1:
            zone_needed = any(
                CHORE_START_ZONE[c] == rz for c in fs.chore_row
            ) or any(CHORE_END_ZONE[c] == rz for c in fs.carried_errands[active])
            if zone_needed:
                return (("TIDY",),)

        # 8. Move greedily toward nearest local target (strictly unchanged on v3_official; local House-Rule awareness otherwise)
        targets: list[int] = []
        blocked_slots = [s for s in range(9) if ((mask >> (s << 1)) & 3) == 2] if has_blk_rule else []
        mate_blk = (
            [s for s in blocked_slots if any(fs.helper_pos[h] == s for h in range(4) if h != active)]
            if blocked_slots
            else []
        )

        # 8a. Clean-House win gate / Meltdown / Balagan Tax / Zone Lockout local response
        dh = HELPER_DIST[active]
        if blocked_slots:
            n_blk = len(blocked_slots)
            missions_done = (
                fs.chore_deck_count == 0
                and not fs.chore_row
                and all(not c for c in fs.carried_errands)
            )
            clean_lim = 0 if rs.clean_house_to_win == "NO_BLOCKED" else (1 if rs.clean_house_to_win == "MAX_1_BLOCKED" else 99)
            tax_urgent = (
                rs.end_of_round_blocked_tax_threshold is not None
                and n_blk >= rs.end_of_round_blocked_tax_threshold
            )
            md_urgent = rs.max_blocked_meltdown is not None and n_blk >= rs.max_blocked_meltdown - 1
            # Mate-occupied Blocked rooms that active helper can actually reach & pair-unblock THIS turn!
            unblock_now = [s for s in mate_blk if dh[slot][s] < fs.actions_remaining]

            if missions_done and n_blk > clean_lim:
                targets = unblock_now if unblock_now else (mate_blk if mate_blk else blocked_slots)
            elif (tax_urgent or md_urgent or (rs.clean_house_to_win != "NONE" and n_blk > clean_lim)) and unblock_now:
                targets = unblock_now
            elif rs.zone_blocked_lockout:
                act_z = 0
                for cid in fs.chore_row:
                    act_z |= 1 << CHORE_START_ZONE[cid]
                for cid in fs.carried_errands[active]:
                    act_z |= 1 << CHORE_END_ZONE[cid]
                locked_unblk_now = [s for s in unblock_now if act_z & (1 << fs.layout.room_zones[s])]
                locked_mate_blk = [s for s in mate_blk if act_z & (1 << fs.layout.room_zones[s])]
                if locked_unblk_now:
                    targets = locked_unblk_now
                elif locked_mate_blk and not fs.carried_errands[active]:
                    targets = locked_mate_blk
                elif z_locked and (act_z & (1 << rz)):
                    targets = [s for s in fs.layout.zone_slots[rz] if ((mask >> (s << 1)) & 3) == 2]
            elif (tax_urgent or md_urgent) and mate_blk and not fs.carried_errands[active]:
                targets = mate_blk

        if not targets:
            for cid in fs.carried_errands[active]:
                targets.extend(fs.layout.zone_slots[CHORE_END_ZONE[cid]])
        if not targets and active == HELPER_ABBA:
            targets = [s for s in range(9) if ((mask >> (s << 1)) & 3) == 2]
        if not targets and prio_cid is not None and prio_cid in fs.chore_row and fs.turn_in_round >= 2:
            targets = list(fs.layout.zone_slots[CHORE_START_ZONE[prio_cid]])
        if not targets:
            for cid in fs.chore_row:
                targets.extend(fs.layout.zone_slots[CHORE_START_ZONE[cid]])
        if not targets and blocked_slots and rs.clean_house_to_win != "NONE":
            targets = mate_blk if mate_blk else blocked_slots

        legal_moves = fast_legal_moves(fs)
        if legal_moves and targets:
            best_mv = min(
                legal_moves,
                key=lambda mv: (
                    min(dh[mv][t] for t in targets),
                    ((mask >> (mv << 1)) & 3),
                    mv,
                ),
            )
            return (("MOVE", best_mv),)

        # 9. Fallback: tidy current room if cluttered, else random first move, else end
        if rst == 1:
            return (("TIDY",),)
        if legal_moves:
            return (("MOVE", legal_moves[0]),)
        return (("END",),)


class MixedFamilyPolicy:
    """Real Cooper Family table: Abba & Mommy via SmartCoopPlanner, Nael & Mekimi via CasualPolicy."""

    def __init__(
        self,
        smart: SmartCoopPlanner | None = None,
        casual: CasualPolicy | None = None,
        name: str = "MixedFamilyPolicy",
    ) -> None:
        self.smart = smart if smart is not None else SmartCoopPlanner()
        self.casual = casual if casual is not None else CasualPolicy()
        self.name = name

    def choose_turn_plan(self, obs: ObservableState) -> tuple[PlanStep, ...]:
        if obs.active_helper in (HELPER_ABBA, HELPER_MOMMY):
            return self.smart.choose_turn_plan(obs)
        return self.casual.choose_turn_plan(obs)


# ---------------------------------------------------------------------------
# Non-Peeking Bayesian Determinization & DeepISMCTSPlanner
# ---------------------------------------------------------------------------


def sample_determinization(obs: ObservableState, rng: random.Random) -> GameState:
    """Sample a 100% valid 72-card GameState consistent with strictly ObservableState.

    NEVER peeks hidden decks — uses exact Bayesian pools:
    - Chores: uniform over `CHORE_DECK \\ obs.seen_mission_ids`
    - Tools (pre-reshuffle): exact `initial_tool_pool = (4, 3, max_aviel_in_play)` minus `ever_revealed_tool_ids`
    - Slow-Downs: exact `obs.remaining_slowdown_counts`
    - Telegraphed top card: pinned at `event_deck[0]` if `obs.top_event_card is not None`
    """
    rs = obs.ruleset
    layout = obs.layout

    # 1. Rooms (9 on board + 3 boxed)
    board_set = set(layout.room_ids)
    boxed_rooms = tuple(r for r in range(12) if r not in board_set)

    # 2. Chores (exact visible + uniform split of unseen into chore_deck / boxed_chores)
    unseen_chores = [c for c in range(18) if not (obs.seen_mission_mask & (1 << c))]
    rng.shuffle(unseen_chores)
    chore_deck = tuple(unseen_chores[: obs.chore_deck_count])
    boxed_chores = tuple(unseen_chores[obs.chore_deck_count :])

    # 3. Clock (exact clock_length + flipped_count)
    afternoon_n = obs.clock_length - 1
    clock_row = tuple(range(afternoon_n)) + (SHABBAT_BEGINS_CLOCK_IDX,)
    boxed_clock = tuple(range(afternoon_n, 9))

    # 4. Slow-Down cards in event_deck & boxed_slow_downs
    discard_slow_set = {c - 10 for c in obs.event_discard if c >= 10}
    boxed_slows: list[int] = []
    if not obs.time_flies_in_deck and TIME_FLIES_SLOW_IDX not in discard_slow_set:
        boxed_slows.append(TIME_FLIES_SLOW_IDX)
    # Remaining slow-down physical card ints (10..27) currently in event_deck
    deck_slow_cards = [
        10 + i
        for i in range(18)
        if i not in discard_slow_set and i not in boxed_slows
    ]

    # 5. Tools across ready_tools, clock_shields, event_discard, event_deck, boxed_tools
    used_tool_ids: set[int] = set(obs.ready_tools) | {c for c in obs.event_discard if c < 10}
    # Reconstruct placed clock_shields from revealed Aviel IDs not already in ready_tools/discard
    aviel_candidates = [
        tid for tid in (7, 8, 9)
        if tid not in used_tool_ids and (obs.ever_revealed_tool_mask & (1 << tid))
    ]
    # Fallback if fewer revealed Aviels than clock_shields_count (shouldn't happen in normal games)
    for tid in (7, 8, 9):
        if len(aviel_candidates) < obs.clock_shields_count and tid not in used_tool_ids and tid not in aviel_candidates:
            aviel_candidates.append(tid)
    clock_shields = tuple(aviel_candidates[: obs.clock_shields_count])
    used_tool_ids.update(clock_shields)

    # Pre-boxed Aviels excluded by max_aviel_in_play
    pre_boxed_aviels = [tid for tid in range(7 + rs.max_aviel_in_play, 10) if tid not in used_tool_ids]
    used_tool_ids.update(pre_boxed_aviels)

    # Remaining tools in active pool
    top_card = obs.top_event_card
    if top_card is not None and top_card < 10:
        used_tool_ids.add(top_card)

    if obs.reshuffle_count >= 1:
        # Exact tool kinds in event_deck are publicly known!
        k_ic, k_ss, k_av = obs.known_tools_in_deck
        if top_card is not None and top_card < 10:
            tk = TOOL_KIND_BY_IDX[top_card]
            if tk == TOOL_ICE_COFFEE:
                k_ic -= 1
            elif tk == TOOL_SNACK_SUMMONS:
                k_ss -= 1
            else:
                k_av -= 1
        avail_by_kind: dict[int, list[int]] = {0: [], 1: [], 2: []}
        for tid in range(10):
            if tid not in used_tool_ids:
                avail_by_kind[TOOL_KIND_BY_IDX[tid]].append(tid)
        for lst in avail_by_kind.values():
            rng.shuffle(lst)
        deck_tool_cards = (
            avail_by_kind[0][:k_ic] + avail_by_kind[1][:k_ss] + avail_by_kind[2][:k_av]
        )
        used_tool_ids.update(deck_tool_cards)
        boxed_tools = tuple(pre_boxed_aviels + [tid for tid in range(10) if tid not in used_tool_ids])
    else:
        # Pre-reshuffle: unknown tools in event_deck come uniformly from unrevealed active pool!
        unrevealed_pool = [
            tid
            for tid in range(10)
            if tid not in used_tool_ids and not (obs.ever_revealed_tool_mask & (1 << tid))
        ]
        rng.shuffle(unrevealed_pool)
        n_unk = obs.unknown_tool_count_in_deck
        deck_tool_cards = unrevealed_pool[:n_unk]
        used_tool_ids.update(deck_tool_cards)
        boxed_tools = tuple(pre_boxed_aviels + [tid for tid in range(10) if tid not in used_tool_ids])

    # Assemble event_deck (pinning top_event_card if telegraphed!)
    if top_card is not None:
        if top_card >= 10:
            deck_slow_cards = [c for c in deck_slow_cards if c != top_card]
        rest_deck = deck_slow_cards + deck_tool_cards
        rng.shuffle(rest_deck)
        event_deck = (top_card,) + tuple(rest_deck)
    else:
        full_deck = deck_slow_cards + deck_tool_cards
        rng.shuffle(full_deck)
        event_deck = tuple(full_deck)

    return GameState(
        seed=rng.randrange(1, 2**31 - 1),
        difficulty=obs.difficulty,
        layout=layout,
        round_num=obs.round_num,
        turn_in_round=obs.turn_in_round,
        total_turns=obs.total_turns,
        active_helper=obs.active_helper,
        actions_remaining=obs.actions_remaining,
        mommy_free_errand_used=obs.mommy_free_errand_used,
        phase=obs.phase,
        rooms_mask=obs.rooms_mask,
        boxed_rooms=boxed_rooms,
        helper_pos=obs.helper_pos,
        carried_errands=obs.carried_errands,
        chore_row=obs.chore_row,
        chore_deck=chore_deck,
        done_chores=obs.done_chores,
        done_mask=obs.done_mask,
        boxed_chores=boxed_chores,
        clock_row=clock_row,
        clock_flipped_count=obs.clock_flipped_count,
        boxed_clock_cards=boxed_clock,
        clock_shields=clock_shields,
        ready_tools=obs.ready_tools,
        ready_tool_counts=obs.ready_tool_counts,
        boxed_tools=boxed_tools,
        event_deck=event_deck,
        event_discard=obs.event_discard,
        boxed_slow_downs=tuple(boxed_slows),
        priority_chore_id=obs.priority_chore_id,
        reshuffle_count=obs.reshuffle_count,
        ever_revealed_tool_mask=obs.ever_revealed_tool_mask,
        pending_substep=None,
        last_event=None,
        last_action_note=None,
        loss_reason=None,
        track_log=False,
    )


def _execute_plan_receding_horizon(
    state: GameState,
    plan: tuple[PlanStep, ...],
) -> tuple[GameState, bool]:
    """Execute `plan` on `state`, stopping early if an IMMEDIATE refill reveals a card while TURN continues.

    Returns (new_state, hit_mid_turn_refill).
    """
    cur = state
    for idx, step in enumerate(plan):
        if cur.phase != "TURN":
            break
        prev_deck_len = len(cur.chore_deck)
        cur = apply_plan_step(cur, step)
        if cur.phase in ("WON", "LOST", "EVENT_READY"):
            break
        # Receding-horizon guard: if a refill occurred and more steps remain, stop & re-plan!
        if len(cur.chore_deck) < prev_deck_len and idx + 1 < len(plan):
            return cur, True
    return cur, False


# ---------------------------------------------------------------------------
# Exact Observable-Only Multi-Turn Forced-Win Endgame Solver
# ---------------------------------------------------------------------------


def _fast_has_one_turn_win(root_fs: FastState) -> bool:
    """Exact O(1)-pruned check: can the active Helper in `root_fs` win THIS turn?

    Strictly consumes `FastState` (derived solely from `ObservableState`, zero peeking).
    """
    if root_fs.phase == "WON":
        return True
    if root_fs.phase != "TURN":
        return False
    if root_fs.chore_deck_count > 0 or root_fs.pending_refills > 0:
        return False

    rs = root_fs.ruleset
    active = root_fs.active_helper
    ap0 = root_fs.actions_remaining
    mommy_free0 = active == HELPER_MOMMY and not root_fs.mommy_free_errand_used
    m_left0 = (
        len(root_fs.chore_row)
        + len(root_fs.carried_errands[0])
        + len(root_fs.carried_errands[1])
        + len(root_fs.carried_errands[2])
        + len(root_fs.carried_errands[3])
    )
    blocked0 = (root_fs.rooms_mask & BLOCKED_BITS_MASK).bit_count()
    clean_need0 = (
        blocked0
        if rs.clean_house_to_win == "NO_BLOCKED"
        else (max(0, blocked0 - 1) if rs.clean_house_to_win == "MAX_1_BLOCKED" else 0)
    )
    max_finish_acts = ap0 + (1 if mommy_free0 else 0)
    if m_left0 + clean_need0 > max_finish_acts:
        return False

    layout = root_fs.layout
    room_zones = layout.room_zones
    z_bmasks = layout.zone_blocked_masks
    zone_lockout = rs.zone_blocked_lockout
    carry_limit = rs.errand_carry_limit
    bsm = rs.blocked_stops_movement

    visited: set[tuple[Any, ...]] = set()
    stack: list[FastState] = [root_fs]
    while stack:
        fs = stack.pop()
        if fs.phase == "WON":
            return True
        if fs.phase != "TURN":
            continue
        vk = (
            fs.rooms_mask,
            fs.helper_pos,
            fs.carried_errands,
            fs.chore_row,
            fs.actions_remaining,
            fs.mommy_free_errand_used,
            fs.ready_tools,
        )
        if vk in visited:
            continue
        visited.add(vk)

        ap = fs.actions_remaining
        mommy_free = active == HELPER_MOMMY and not fs.mommy_free_errand_used
        # Re-check lower bound along branch
        ce = fs.carried_errands
        m_left = len(fs.chore_row) + len(ce[0]) + len(ce[1]) + len(ce[2]) + len(ce[3])
        blocked_n = (fs.rooms_mask & BLOCKED_BITS_MASK).bit_count()
        clean_need = (
            blocked_n
            if rs.clean_house_to_win == "NO_BLOCKED"
            else (max(0, blocked_n - 1) if rs.clean_house_to_win == "MAX_1_BLOCKED" else 0)
        )
        if m_left + clean_need > ap + (1 if mommy_free else 0):
            continue

        hp = fs.helper_pos
        slot = hp[active]
        mask = fs.rooms_mask
        rst = (mask >> (slot << 1)) & 3
        rz = room_zones[slot]
        has_mate = (
            (hp[0] == slot and active != 0)
            or (hp[1] == slot and active != 1)
            or (hp[2] == slot and active != 2)
            or (hp[3] == slot and active != 3)
        )
        z_locked = zone_lockout and bool(mask & z_bmasks[rz])

        # 1) Deliver / Pick Up Errand
        if (ap > 0 or mommy_free) and not z_locked and (rst == 0 or (rst == 1 and active == HELPER_MOMMY)):
            for cid in ce[active]:
                if CHORE_END_ZONE[cid] == rz:
                    nf = fast_apply_deliver_errand(fs, cid)
                    if nf.phase == "WON":
                        return True
                    stack.append(nf)
            if carry_limit is None or len(ce[active]) < carry_limit:
                for cid in fs.chore_row:
                    if CHORE_IS_ERRAND[cid] and CHORE_START_ZONE[cid] == rz:
                        stack.append(fast_apply_pickup_errand(fs, cid))

        # 2) Free Handoff (take any carried errand from teammate here to deliver!)
        if has_mate:
            ac = ce[active]
            for mate in (0, 1, 2, 3):
                if mate != active and hp[mate] == slot:
                    mc = ce[mate]
                    if mc and (carry_limit is None or len(ac) < carry_limit):
                        for cid in mc:
                            stack.append(fast_apply_handoff(fs, cid, mate, active))

        if ap <= 0:
            continue

        # 3) Team Chore
        if has_mate and not z_locked and (rst == 0 or (rst == 1 and hp[HELPER_NAEL] == slot)):
            for cid in fs.chore_row:
                if not CHORE_IS_ERRAND[cid] and CHORE_START_ZONE[cid] == rz:
                    nf = fast_apply_team_chore(fs, cid)
                    if nf.phase == "WON":
                        return True
                    stack.append(nf)

        # 4) Tidy / Unblock
        if rst == 1 or (rst == 2 and (has_mate or active == HELPER_ABBA)):
            nf = fast_apply_tidy(fs)
            if nf.phase == "WON":
                return True
            stack.append(nf)

        # 5) Move (only if >=1 action or mommy_free remains afterward to actually finish!)
        if (ap >= 2 or mommy_free) and not (bsm and rst == 2):
            targets = _MEKIMI_MOVES[slot] if active == HELPER_MEKIMI else ORTHO_NEIGHBORS[slot]
            for t_slot in targets:
                stack.append(fast_apply_move(fs, t_slot))

        # 6) Ice Coffee / Snack Summons (only if >=1 action or mommy_free remains afterward)
        ic, ss, _ = fs.ready_tools
        if ic > 0 and (ap >= 2 or mommy_free) and (mask & CLUTTERED_BITS_MASK):
            clut = [s for s in range(9) if ((mask >> (s << 1)) & 3) == 1]
            if len(clut) == 1:
                stack.append(fast_apply_ice_coffee(fs, (clut[0],)))
            else:
                for pair in itertools.combinations(clut[:4], 2):
                    stack.append(fast_apply_ice_coffee(fs, pair))
        if ss > 0 and (ap >= 2 or mommy_free):
            for h in range(4):
                if h != active and hp[h] != slot:
                    stack.append(fast_apply_snack_summons(fs, h))

    return False


def _fast_expand_endgame_turns(root_fs: FastState, max_states: int = 12) -> list[FastState]:
    """Fast `FastState`-only single-turn expansion for depth 2..3 of cooperative endgame witness search."""
    if root_fs.phase != "TURN":
        return []
    rs = root_fs.ruleset
    layout = root_fs.layout
    active = root_fs.active_helper
    room_zones = layout.room_zones
    z_bmasks = layout.zone_blocked_masks
    zone_lockout = rs.zone_blocked_lockout
    carry_limit = rs.errand_carry_limit
    bsm = rs.blocked_stops_movement

    # Target slots of interest (mission zones + teammates + blocked/cluttered rooms)
    need_zones = 0
    for cid in root_fs.chore_row:
        need_zones |= 1 << CHORE_START_ZONE[cid]
        if CHORE_IS_ERRAND[cid]:
            need_zones |= 1 << CHORE_END_ZONE[cid]
    for he in root_fs.carried_errands:
        for cid in he:
            need_zones |= 1 << CHORE_END_ZONE[cid]

    visited: set[tuple[Any, ...]] = set()
    end_states: dict[tuple[Any, ...], tuple[float, FastState]] = {}
    stack: list[tuple[FastState, int]] = [(root_fs, 0)]  # (fs, handed_mask)

    while stack:
        fs, handed_mask = stack.pop()
        if fs.phase == "WON":
            return [fs]
        ek = (
            fs.rooms_mask,
            fs.helper_pos,
            fs.carried_errands,
            fs.chore_row,
            fs.ready_tools,
            fs.clock_shields_count,
        )
        if fs.phase == "EVENT_READY":
            if ek not in end_states:
                # Prioritize fewer missions remaining, fewer blocked rooms, and staging in active mission zones
                ce = fs.carried_errands
                m_rem = len(fs.chore_row) + len(ce[0]) + len(ce[1]) + len(ce[2]) + len(ce[3])
                blk_n = (fs.rooms_mask & BLOCKED_BITS_MASK).bit_count()
                in_need = 0.5 if (need_zones & (1 << room_zones[fs.helper_pos[active]])) else 0.0
                score = -10.0 * m_rem - 2.5 * blk_n - 0.5 * len(fs.chore_row) + in_need
                end_states[ek] = (score, fs)
            continue

        ap = fs.actions_remaining
        tk = (ek, ap, fs.mommy_free_errand_used)
        if tk in visited:
            continue
        visited.add(tk)

        hp = fs.helper_pos
        slot = hp[active]
        mask = fs.rooms_mask
        rst = (mask >> (slot << 1)) & 3
        rz = room_zones[slot]
        has_mate = (
            (hp[0] == slot and active != 0)
            or (hp[1] == slot and active != 1)
            or (hp[2] == slot and active != 2)
            or (hp[3] == slot and active != 3)
        )
        mommy_free = active == HELPER_MOMMY and not fs.mommy_free_errand_used
        z_locked = zone_lockout and bool(mask & z_bmasks[rz])

        if ap == 0 or (ap == 1 and (rst == 2 or has_mate or bool(need_zones & (1 << rz)))):
            if ek not in end_states:
                ce = fs.carried_errands
                m_rem = len(fs.chore_row) + len(ce[0]) + len(ce[1]) + len(ce[2]) + len(ce[3])
                blk_n = (mask & BLOCKED_BITS_MASK).bit_count()
                in_need = 0.5 if (need_zones & (1 << rz)) else 0.0
                end_states[ek] = (-10.0 * m_rem - 2.5 * blk_n - 0.5 * len(fs.chore_row) + in_need - 0.1 * ap, fast_apply_end_turn(fs))

        # Free handoffs (relay carried errands)
        if has_mate:
            ac = fs.carried_errands[active]
            for mate in (0, 1, 2, 3):
                if mate == active or hp[mate] != slot:
                    continue
                mc = fs.carried_errands[mate]
                if ac and (carry_limit is None or len(mc) < carry_limit):
                    for cid in ac:
                        bit = 1 << cid
                        if not (handed_mask & bit):
                            stack.append((fast_apply_handoff(fs, cid, active, mate), handed_mask | bit))
                if mc and (carry_limit is None or len(ac) < carry_limit):
                    for cid in mc:
                        bit = 1 << cid
                        if not (handed_mask & bit):
                            stack.append((fast_apply_handoff(fs, cid, mate, active), handed_mask | bit))

        # Deliver / Pick Up Errand
        if (ap > 0 or mommy_free) and not z_locked and (rst == 0 or (rst == 1 and active == HELPER_MOMMY)):
            for cid in fs.carried_errands[active]:
                if CHORE_END_ZONE[cid] == rz:
                    nf = fast_apply_deliver_errand(fs, cid)
                    if nf.phase == "WON":
                        return [nf]
                    stack.append((nf, handed_mask))
            if carry_limit is None or len(fs.carried_errands[active]) < carry_limit:
                for cid in fs.chore_row:
                    if CHORE_IS_ERRAND[cid] and CHORE_START_ZONE[cid] == rz:
                        stack.append((fast_apply_pickup_errand(fs, cid), handed_mask))

        if ap <= 0:
            continue

        # Team Chore
        if has_mate and not z_locked and (rst == 0 or (rst == 1 and hp[HELPER_NAEL] == slot)):
            for cid in fs.chore_row:
                if not CHORE_IS_ERRAND[cid] and CHORE_START_ZONE[cid] == rz:
                    nf = fast_apply_team_chore(fs, cid)
                    if nf.phase == "WON":
                        return [nf]
                    stack.append((nf, handed_mask))

        # Tidy / Unblock
        if rst == 1 or (rst == 2 and (has_mate or active == HELPER_ABBA)):
            nf = fast_apply_tidy(fs)
            if nf.phase == "WON":
                return [nf]
            stack.append((nf, handed_mask))

        # Move
        if not (bsm and rst == 2):
            targets = _MEKIMI_MOVES[slot] if active == HELPER_MEKIMI else ORTHO_NEIGHBORS[slot]
            for t_slot in targets:
                stack.append((fast_apply_move(fs, t_slot), 0))

        # Tools (Snack Summons & Ice Coffee for endgame finishes)
        ic, ss, _ = fs.ready_tools
        if ss > 0:
            for h in range(4):
                if h != active and hp[h] != slot:
                    stack.append((fast_apply_snack_summons(fs, h), 0))
        if ic > 0 and (mask & CLUTTERED_BITS_MASK):
            clut = [s for s in range(9) if ((mask >> (s << 1)) & 3) == 1]
            if len(clut) == 1:
                stack.append((fast_apply_ice_coffee(fs, (clut[0],)), handed_mask))
            else:
                stack.append((fast_apply_ice_coffee(fs, (clut[0], clut[1])), handed_mask))

    ranked_end = sorted(end_states.values(), key=lambda x: x[0], reverse=True)
    return [fs for _, fs in ranked_end[:max_states]]


def _find_observable_endgame_plans(
    obs: ObservableState,
    ranked: list[TurnCandidate],
) -> tuple[tuple[PlanStep, ...] | None, list[TurnCandidate]]:
    """Exact ObservableState-only 2-turn forced-win & 3–4 turn cooperative endgame witness finder.

    Returns `(exact_forced_win_steps_or_None, witness_candidates)`:
    - If a 1-turn win OR a mathematically 100%-event-proof 2-turn forced win exists (across EVERY
      positive-probability observable Event outcome!), returns `(winning_steps, [])` immediately.
    - Otherwise, returns `(None, witness_candidates)` listing high-probability 2-turn wins and
      exact 3–4 turn cooperative win-witness root candidates so `_select_diverse_pool` never drops them.
    """
    if not ranked:
        return None, []
    if ranked[0].end_fs.phase == "WON":
        return ranked[0].steps, []
    if obs.chore_deck_count > 0:
        return None, []

    m_left = len(obs.chore_row) + sum(len(c) for c in obs.carried_errands)
    if m_left > 3:
        return None, []

    rem_game_turns = (5 - obs.turn_in_round) + 4 * max(0, (obs.clock_remaining - 1) + obs.clock_shields_count)
    if rem_game_turns <= 1:
        return None, []

    base_probs = obs.next_event_type_probs()
    if obs.event_deck_count <= 1:
        base_disc_ic = sum(1 for c in obs.event_discard if c < 10 and TOOL_KIND_BY_IDX[c] == TOOL_ICE_COFFEE)
        base_disc_ss = sum(1 for c in obs.event_discard if c < 10 and TOOL_KIND_BY_IDX[c] == TOOL_SNACK_SUMMONS)
    else:
        base_disc_ic = 0
        base_disc_ss = 0

    win1_memo: dict[tuple[Any, ...], bool] = {}

    def _can_win1(fs_n: FastState) -> bool:
        if fs_n.phase == "WON":
            return True
        if fs_n.phase != "TURN":
            return False
        k = (
            fs_n.active_helper,
            fs_n.rooms_mask,
            fs_n.helper_pos,
            fs_n.carried_errands,
            fs_n.chore_row,
            fs_n.ready_tools,
        )
        res = win1_memo.get(k)
        if res is None:
            res = _fast_has_one_turn_win(fs_n)
            win1_memo[k] = res
        return res

    # Phase A: Exact observable 2-turn forced-win verification across all positive-prob events!
    scored_w2: list[tuple[float, TurnCandidate]] = []
    scan_limit = min(len(ranked), 48)
    for c in ranked[:scan_limit]:
        fs_e = c.end_fs
        if fs_e.phase == "LOST":
            continue
        # Fast optimistic filter (zero negative events)
        fs_opt = fast_apply_advance_turn(fs_e)
        if fs_opt.phase == "LOST" or not _can_win1(fs_opt):
            continue

        draws = fast_get_turn_event_draw_count(fs_e)
        extra_ic = fs_e.discarded_reusable_tools[0] - base_disc_ic
        extra_ss = fs_e.discarded_reusable_tools[1] - base_disc_ss
        if fs_e.event_deck_count == 0:
            p1 = _compute_discard_probs(obs.event_discard, extra_ic, extra_ss)
        else:
            p1 = base_probs

        if sum(p1) <= 0.0:
            return c.steps, []

        p_win2 = 0.0
        if draws == 1:
            for e1, pr1 in enumerate(p1):
                if pr1 <= 0.0:
                    continue
                fs1 = fast_apply_event_type(fs_e, e1)
                if fs1.phase == "LOST":
                    continue
                if fs1.pending_overflow_events > 0:
                    # Conservative check: require winning even on worst-case overflow
                    ov_ok = True
                    for e_ov, p_ov in enumerate(p1):
                        if p_ov <= 0.0:
                            continue
                        fs_ov = fast_apply_event_type(fs1, e_ov, None, 1)
                        fs_ov.pending_overflow_events = 0
                        if not _can_win1(fast_apply_advance_turn(fs_ov)):
                            ov_ok = False
                            break
                    if ov_ok:
                        p_win2 += pr1
                else:
                    fs_adv = fast_apply_advance_turn(fs1)
                    if fs_adv.pending_overflow_events == 0 and _can_win1(fs_adv):
                        p_win2 += pr1
        else:
            # Exact 2-Event verification!
            for e1, pr1 in enumerate(p1):
                if pr1 <= 0.0:
                    continue
                fs1 = fast_apply_event_type(fs_e, e1)
                if fs1.phase == "LOST":
                    continue
                if fs1.event_deck_count == 0:
                    disc_e1 = e1 if (3 <= e1 <= 8) else None
                    p2 = _compute_discard_probs(obs.event_discard, extra_ic, extra_ss, disc_e1)
                elif fs_e.event_deck_count == 0:
                    p2 = p1
                else:
                    p2 = _conditioned_second_draw_probs(obs, e1)
                if sum(p2) <= 0.0:
                    fs_adv = fast_apply_advance_turn(fs1)
                    if fs_adv.pending_overflow_events == 0 and _can_win1(fs_adv):
                        p_win2 += pr1
                    continue
                for e2, pr2 in enumerate(p2):
                    if pr2 <= 0.0:
                        continue
                    fs2 = fast_apply_event_type(fs1, e2)
                    if fs2.phase == "LOST" or fs2.pending_overflow_events > 0:
                        continue
                    fs_adv = fast_apply_advance_turn(fs2)
                    if fs_adv.pending_overflow_events == 0 and _can_win1(fs_adv):
                        p_win2 += pr1 * pr2

        if p_win2 >= 0.999999:
            return c.steps, []
        if p_win2 >= 0.45:
            scored_w2.append((p_win2, c))

    scored_w2.sort(key=lambda x: (x[0], x[1].stage2_val), reverse=True)
    witnesses: list[TurnCandidate] = [c for _, c in scored_w2[:4]]
    witness_steps: set[tuple[PlanStep, ...]] = {c.steps for c in witnesses}

    # Phase B: Budgeted 3–4 turn cooperative win-witness discovery (strictly observable!)
    max_d = min(4, rem_game_turns)
    if max_d >= 3:
        budget = [420]
        dfs_memo: dict[tuple[Any, ...], bool] = {}

        def _can_win_in_k(fs_cur: FastState, turns_left: int) -> bool:
            if fs_cur.phase == "WON":
                return True
            if fs_cur.phase != "TURN" or turns_left <= 0:
                return False
            if turns_left == 1:
                return _can_win1(fs_cur)
            if budget[0] <= 0:
                return False
            mk = (
                turns_left,
                fs_cur.active_helper,
                fs_cur.rooms_mask,
                fs_cur.helper_pos,
                fs_cur.carried_errands,
                fs_cur.chore_row,
                fs_cur.ready_tools,
            )
            cached = dfs_memo.get(mk)
            if cached is not None:
                return cached
            budget[0] -= 1
            branch_lim = 10 if turns_left == 2 else 6
            children = _fast_expand_endgame_turns(fs_cur, max_states=branch_lim)
            for ch in children:
                if ch.phase == "WON":
                    dfs_memo[mk] = True
                    return True
                nxt = fast_apply_advance_turn(ch)
                if nxt.phase != "LOST" and _can_win_in_k(nxt, turns_left - 1):
                    dfs_memo[mk] = True
                    return True
            dfs_memo[mk] = False
            return False

        top_ev = obs.top_event_type
        for c in ranked[:24]:
            if c.steps in witness_steps or budget[0] <= 0:
                continue
            fs_after = c.end_fs
            if top_ev is not None and fs_after.event_deck_count > 0:
                fs_after = fast_apply_event_type(fs_after, top_ev)
                if fs_after.phase == "LOST":
                    continue
            fs_next = fast_apply_advance_turn(fs_after)
            if fs_next.phase == "LOST":
                continue
            if _can_win_in_k(fs_next, max_d - 1):
                witnesses.append(c)
                witness_steps.add(c.steps)
                if len(witnesses) >= 6:
                    break

    return None, witnesses


class _ISMCTSTreeNode:
    """Compact __slots__ Cowling SO-ISMCTS availability-weighted PUCT node."""

    __slots__ = ("visits", "edge_avail", "edge_n", "edge_w")

    def __init__(self) -> None:
        self.visits: int = 0
        self.edge_avail: dict[tuple[PlanStep, ...], int] = {}
        self.edge_n: dict[tuple[PlanStep, ...], int] = {}
        self.edge_w: dict[tuple[PlanStep, ...], float] = {}


def _obs_policy_cache_key(obs: ObservableState) -> tuple[Any, ...]:
    """Strictly observable cache key (ZERO hidden deck info!) for rollout policy & tree ranking."""
    return (
        obs.round_num,
        obs.turn_in_round,
        obs.active_helper,
        obs.actions_remaining,
        obs.mommy_free_errand_used,
        obs.rooms_mask,
        obs.helper_pos,
        obs.carried_errands,
        obs.chore_row,
        obs.chore_deck_count,
        obs.clock_remaining,
        obs.clock_shields_count,
        obs.ready_tool_counts,
        obs.event_deck_count,
        obs.remaining_slowdown_counts,
        obs.unknown_tool_count_in_deck,
        obs.known_tools_in_deck,
        obs.top_event_type,
        obs.priority_chore_id,
        obs.reshuffle_count,
    )


def _obs_coarse_bucket(obs: ObservableState) -> tuple[int, int, int, int | None]:
    """Coarse strictly-observable situation bucket for SO-ISMCTS tree nodes (zero hidden leakage!).

    Separates distinct strategic regimes (Blocked room count, Fatal/Crunch/Normal clock regime,
    Cousin Aviel availability, and telegraphed Forecast card) while aggregating common event
    branches so multi-ply Depth 1–4 PUCT nodes accumulate rich visit statistics.
    """
    blk_bkt = (obs.rooms_mask & BLOCKED_BITS_MASK).bit_count()
    if blk_bkt > 4:
        blk_bkt = 4
    crunch_c = obs.ruleset.event_draw_on_clock_remaining
    if obs.clock_remaining + obs.clock_shields_count <= 2:
        clk_bkt = 0
    elif crunch_c is not None and obs.clock_remaining <= crunch_c:
        clk_bkt = 1
    else:
        clk_bkt = 2
    av_ready = 1 if obs.ready_tool_counts[2] > 0 else 0
    return (blk_bkt, clk_bkt, av_ready, obs.top_event_type)


class DeepISMCTSPlanner:
    """Master Non-Peeking Multi-Ply SO-ISMCTS + Exact Observable Endgame Planner.

    Strictly consumes `ObservableState` (ZERO hidden deck or boxed-card peeking):
    1. Exact Observable-Only Endgame Solver: detects 1-turn wins & mathematically 100% event-proof
       2-turn forced wins immediately, plus 3–4 turn cooperative win-witness root candidates.
    2. Never-Prune Diverse Root Pool: Stage-2 top moves + Endgame Witnesses + category champions
       (Mission, Unblock, Tidy, Pure Move, Abba Clutter Guard, Blocked-Room Staging, Relay, Tools).
    3. True Multi-Ply Full-Round SO-ISMCTS PUCT Tree (`max_tree_depth=4`, spanning a full 4-Helper
       round through End-of-Round Clock & Balagan Sunset Tax) using Cowling availability-weighted
       PUCT over coarse public situation buckets + progressive widening + paired CRN racing.
    4. Adaptive TD-Leaf / Exact-Terminal Rollouts: 100% full non-pruned `rollout_mode=False` rollouts
       that run all the way to exact terminal WON/LOST whenever <=3 rounds remain (covering all
       Friday Crunch, late Blocked Tax, and Endgames) and 3-round (10–12 turn) lookahead + continuous
       joint V(s) leaf bootstrap early to eliminate binary 0/N collapse on Hard mode.
    """

    def __init__(
        self,
        *,
        seed: int = 12345,
        max_candidates: int = 16,
        halving_schedule: tuple[tuple[int, int], ...] = ((10, 8), (5, 12), (2, 20)),
        depth1_branch: int = 5,
        max_tree_depth: int = 4,
        max_rollout_turns: int = 8,
        use_endgame_solver: bool = True,
        name: str = "DeepISMCTSPlanner",
    ) -> None:
        self._rng = random.Random(seed)
        self.max_candidates = max_candidates
        self.halving_schedule = halving_schedule
        self.depth1_branch = depth1_branch
        self.max_tree_depth = max_tree_depth
        self.max_rollout_turns = max_rollout_turns
        self.use_endgame_solver = use_endgame_solver
        self.name = name
        self._root_ranker = SmartCoopPlanner(top_k=10, use_stage2=True)
        self._tree_policy = SmartCoopPlanner(use_stage2=False, rollout_fast=False, rollout_mode=False)
        self._rollout_policy = self._tree_policy

    def _select_diverse_pool(
        self,
        obs: ObservableState,
        ranked: list[TurnCandidate],
        endgame_witnesses: list[TurnCandidate],
    ) -> list[TurnCandidate]:
        if len(ranked) <= 1:
            return ranked

        selected: list[TurnCandidate] = []
        seen_steps: set[tuple[PlanStep, ...]] = set()

        def _add(c: TurnCandidate) -> None:
            if c.steps not in seen_steps and len(selected) < self.max_candidates:
                seen_steps.add(c.steps)
                selected.append(c)

        # 1. Exact 2–4 turn endgame win witnesses first (never dropped!)
        for c in endgame_witnesses:
            _add(c)

        # 2. Top 8 overall by upgraded Stage-2 value
        for c in ranked[:8]:
            _add(c)

        # 3. Critical defensive / multi-turn staging champions (Abba Clutter Guard, Unblock, Blocked Staging, Relay)
        active = obs.active_helper
        root_mask = obs.rooms_mask
        root_blk = (root_mask & BLOCKED_BITS_MASK).bit_count()
        root_clut = (root_mask & CLUTTERED_BITS_MASK).bit_count()
        rs = obs.ruleset
        has_blk_threat = (
            rs.zone_blocked_lockout
            or rs.end_of_round_blocked_tax_threshold is not None
            or rs.clean_house_to_win != "NONE"
            or rs.max_blocked_meltdown is not None
            or rs.zone_overflow_rule != "NONE"
        )

        # 3a. Best Unblock candidate (strictly reduces Blocked room count)
        if root_blk > 0:
            for c in ranked:
                if (c.end_fs.rooms_mask & BLOCKED_BITS_MASK).bit_count() < root_blk:
                    _add(c)
                    break

        # 3b. Best Abba Clutter Guard candidate (ends with Abba standing on a Cluttered room)
        if active == HELPER_ABBA and root_clut > 0:
            for c in ranked:
                a_slot = c.end_fs.helper_pos[0]
                if ((c.end_fs.rooms_mask >> (a_slot << 1)) & 3) == 1:
                    _add(c)
                    break

        # 3c. Best Blocked-Room Staging candidate (ends standing on a Blocked room for teammate pair-unblock)
        if root_blk > 0 and has_blk_threat:
            for c in ranked:
                h_slot = c.end_fs.helper_pos[active]
                if ((c.end_fs.rooms_mask >> (h_slot << 1)) & 3) == 2:
                    _add(c)
                    break

        # 3d. Best Handoff / Relay candidate (uses GIVE or TAKE)
        if any(obs.carried_errands):
            for c in ranked:
                if any(st[0] in ("GIVE", "TAKE") for st in c.steps):
                    _add(c)
                    break

        # 4. Strategic category champions
        for cat_bit in (
            CAT_MISSION,
            CAT_TIDY,
            CAT_PURE_MOVE,
            CAT_HOLD_TOOLS,
            CAT_USE_COFFEE,
            CAT_USE_SNACK,
            CAT_USE_AVIEL,
        ):
            for c in ranked:
                if c.category_mask & cat_bit:
                    _add(c)
                    break

        # 5. Backfill remaining slots up to max_candidates from ranked order
        for c in ranked[8:]:
            if len(selected) >= self.max_candidates:
                break
            _add(c)

        return selected

    def _terminal_score(self, state: GameState) -> float:
        if state.phase == "WON":
            spare_rounds = (state.clock_remaining - 1) + len(state.clock_shields)
            return 1.0 + 0.004 * spare_rounds
        missions_done = state.done_mask.bit_count()
        missions_total = max(1, state.ruleset.total_chores)
        progress = missions_done / missions_total
        # Reward surviving into later rounds & avoiding sudden-death wipes (Blocked Tax / Meltdown / Time Flies)
        # while staying strictly <= 0.30 so every real WIN (>= 1.0) decisively dominates losses!
        lr = state.loss_reason or ""
        sudden_death = (
            "Blocked Tax" in lr
            or "Meltdown" in lr
            or "Time Flies" in lr
            or "Overflow" in lr
            or "Priority" in lr
        )
        surv_bonus = 0.0 if sudden_death else 0.06
        round_bonus = 0.015 * min(4, max(0, state.round_num - 4))
        return 0.18 * progress + surv_bonus + round_bonus

    def _cached_rollout_plan(
        self,
        obs: ObservableState,
        policy_cache: dict[tuple[Any, ...], tuple[PlanStep, ...]],
    ) -> tuple[PlanStep, ...]:
        pk = _obs_policy_cache_key(obs)
        plan = policy_cache.get(pk)
        if plan is None:
            plan = self._rollout_policy.choose_turn_plan(obs)
            if len(policy_cache) < 20000:
                policy_cache[pk] = plan
        return plan

    def _cached_tree_candidates(
        self,
        obs: ObservableState,
        depth: int,
        rank_cache: dict[tuple[Any, ...], tuple[list[TurnCandidate], list[float]]],
    ) -> tuple[list[TurnCandidate], list[float]]:
        rk = (depth, _obs_policy_cache_key(obs))
        entry = rank_cache.get(rk)
        if entry is not None:
            return entry

        ranked = self._tree_policy.rank_candidates(obs)
        if not ranked:
            entry = ([], [])
            if len(rank_cache) < 12000:
                rank_cache[rk] = entry
            return entry

        if ranked[0].end_fs.phase == "WON" or len(ranked) == 1:
            entry = ([ranked[0]], [1.0])
            if len(rank_cache) < 12000:
                rank_cache[rk] = entry
            return entry

        # Depth-adaptive branch width & competitive margin (never drops strong multi-turn setups!)
        if depth == 1:
            max_b = self.depth1_branch
            margin = 0.14
        elif depth == 2:
            max_b = max(2, self.depth1_branch - 1)
            margin = 0.11
        elif depth == 3:
            max_b = max(2, self.depth1_branch - 2)
            margin = 0.08
        else:
            max_b = 2
            margin = 0.06

        top_v = ranked[0].stage1_val
        chosen_cands: list[TurnCandidate] = [ranked[0]]
        seen_s: set[tuple[PlanStep, ...]] = {ranked[0].steps}
        for c in ranked[1:]:
            if len(chosen_cands) >= max_b:
                break
            if c.stage1_val >= top_v - margin and c.steps not in seen_s:
                chosen_cands.append(c)
                seen_s.add(c.steps)

        # On Depth 1–2, also protect a distinct strategic alternative (Unblock/Tidy/Aviel/Snack) within 0.22
        if depth <= 2 and len(chosen_cands) < max_b:
            present_cats = 0
            for c in chosen_cands:
                present_cats |= c.category_mask
            for cat_bit in (CAT_USE_AVIEL, CAT_TIDY, CAT_USE_SNACK, CAT_USE_COFFEE, CAT_MISSION):
                if len(chosen_cands) >= max_b:
                    break
                if present_cats & cat_bit:
                    continue
                for c in ranked[1:]:
                    if (
                        (c.category_mask & cat_bit)
                        and c.stage1_val >= top_v - 0.22
                        and c.steps not in seen_s
                    ):
                        chosen_cands.append(c)
                        seen_s.add(c.steps)
                        present_cats |= c.category_mask
                        break

        # Softmax prior P(a) from Stage-1 win probabilities
        inv_temp = 1.0 / 0.08
        weights = [math.exp(max(-20.0, (c.stage1_val - top_v) * inv_temp)) for c in chosen_cands]
        w_sum = sum(weights)
        priors = [w / w_sum for w in weights] if w_sum > 0.0 else [1.0 / len(chosen_cands)] * len(chosen_cands)

        entry = (chosen_cands, priors)
        if len(rank_cache) < 12000:
            rank_cache[rk] = entry
        return entry

    def _advance_turn_with_plan(
        self,
        state: GameState,
        steps: tuple[PlanStep, ...],
        policy_cache: dict[tuple[Any, ...], tuple[PlanStep, ...]],
    ) -> GameState:
        """Execute `steps` with receding-horizon mid-turn refill guard, then flip Event & advance turn."""
        cur, hit_refill = _execute_plan_receding_horizon(state, steps)
        if hit_refill and cur.phase == "TURN":
            guard = 0
            while cur.phase == "TURN" and guard < 6:
                guard += 1
                plan = self._cached_rollout_plan(to_observable(cur), policy_cache)
                cur, _ = _execute_plan_receding_horizon(cur, plan)
                if cur.phase == "TURN" and cur.actions_remaining == 0:
                    cur = apply_end_turn_actions(cur)
        if cur.phase == "TURN":
            cur = apply_end_turn_actions(cur)
        if cur.phase == "EVENT_READY":
            cur = apply_event_flip(cur)
        if cur.phase == "EVENT_RESOLVED":
            cur = apply_advance_turn(cur)
        return cur

    def _rollout_to_terminal(
        self,
        state: GameState,
        eff_max_turns: int,
        det_memo: dict[tuple[Any, ...], float] | None,
        policy_cache: dict[tuple[Any, ...], tuple[PlanStep, ...]],
    ) -> float:
        cur = state
        guard = 0
        turns_played = 0
        is_full_terminal = eff_max_turns >= 36
        visited_keys: list[tuple[Any, ...]] = []
        while cur.phase not in ("WON", "LOST") and guard < 220:
            guard += 1
            if cur.phase == "TURN":
                if cur.actions_remaining == 2 and not cur.mommy_free_errand_used:
                    if turns_played >= eff_max_turns:
                        obs_leaf = to_observable(cur)
                        fs_leaf = fast_from_observable(obs_leaf)
                        rem_t = (5 - obs_leaf.turn_in_round) + 4 * max(
                            0, (obs_leaf.clock_remaining - 1) + obs_leaf.clock_shields_count
                        )
                        z_rem = _compute_zone_rem_slows(obs_leaf, obs_leaf.event_deck_count, rem_t)
                        score = evaluate_state_value(
                            fs_leaf,
                            obs_leaf.seen_mission_mask,
                            obs_leaf.time_flies_in_deck,
                            joint_detail=True,
                            zone_rem_slows=z_rem,
                        )
                        if det_memo is not None:
                            for vk in visited_keys:
                                det_memo[vk] = score
                        return score
                    if det_memo is not None:
                        mk = (
                            0 if is_full_terminal else (eff_max_turns - turns_played),
                            cur.round_num,
                            cur.turn_in_round,
                            cur.rooms_mask,
                            cur.helper_pos,
                            cur.carried_errands,
                            cur.chore_row,
                            cur.chore_deck,
                            cur.done_mask,
                            cur.clock_flipped_count,
                            len(cur.clock_shields),
                            cur.ready_tool_counts,
                            cur.event_deck,
                            cur.event_discard,
                            cur.reshuffle_count,
                            cur.priority_chore_id,
                        )
                        cached = det_memo.get(mk)
                        if cached is not None:
                            for vk in visited_keys:
                                det_memo[vk] = cached
                            return cached
                        visited_keys.append(mk)
                    turns_played += 1
                plan = self._cached_rollout_plan(to_observable(cur), policy_cache)
                cur, _ = _execute_plan_receding_horizon(cur, plan)
                if cur.phase == "TURN" and cur.actions_remaining == 0:
                    cur = apply_end_turn_actions(cur)
            elif cur.phase == "EVENT_READY":
                cur = apply_event_flip(cur)
            elif cur.phase == "EVENT_RESOLVED":
                cur = apply_advance_turn(cur)
        score = self._terminal_score(cur)
        if det_memo is not None:
            for vk in visited_keys:
                det_memo[vk] = score
        return score

    def _search_tree_depth(
        self,
        state: GameState,
        depth: int,
        max_depth: int,
        eff_max_turns: int,
        hist_key: tuple[Any, ...],
        tree_nodes: dict[tuple[Any, ...], _ISMCTSTreeNode],
        rank_cache: dict[tuple[Any, ...], tuple[list[TurnCandidate], list[float]]],
        policy_cache: dict[tuple[Any, ...], tuple[PlanStep, ...]],
        det_memo: dict[tuple[Any, ...], float],
    ) -> float:
        """Recursive multi-ply Cowling SO-ISMCTS availability-weighted PUCT search."""
        if state.phase in ("WON", "LOST"):
            return self._terminal_score(state)
        if depth > max_depth or state.phase != "TURN":
            return self._rollout_to_terminal(state, eff_max_turns, det_memo, policy_cache)

        obs_d = to_observable(state)
        cands_d, priors_d = self._cached_tree_candidates(obs_d, depth, rank_cache)
        if not cands_d:
            return self._rollout_to_terminal(state, eff_max_turns, det_memo, policy_cache)

        if len(cands_d) == 1 or cands_d[0].end_fs.phase == "WON":
            chosen = cands_d[0]
            nxt = self._advance_turn_with_plan(state, chosen.steps, policy_cache)
            return self._search_tree_depth(
                nxt,
                depth + 1,
                max_depth,
                eff_max_turns,
                hist_key + (chosen.steps,),
                tree_nodes,
                rank_cache,
                policy_cache,
                det_memo,
            )

        node_key = (hist_key, _obs_coarse_bucket(obs_d))
        node = tree_nodes.get(node_key)
        if node is None:
            node = _ISMCTSTreeNode()
            tree_nodes[node_key] = node

        # Progressive widening over availability-filtered legal moves in obs_d
        k_open = 2 + int(node.visits ** 0.60)
        if k_open > len(cands_d):
            k_open = len(cands_d)

        e_avail = node.edge_avail
        e_n = node.edge_n
        e_w = node.edge_w
        best_puct = -1e9
        chosen = cands_d[0]
        for i in range(k_open):
            c = cands_d[i]
            st_steps = c.steps
            avail = e_avail.get(st_steps, 0) + 1
            e_avail[st_steps] = avail
            sn = e_n.get(st_steps, 0)
            q_val = (e_w[st_steps] / sn) if sn > 0 else c.stage1_val
            puct = q_val + 0.45 * priors_d[i] * math.sqrt(avail) / (1.0 + sn)
            if puct > best_puct:
                best_puct = puct
                chosen = c

        nxt = self._advance_turn_with_plan(state, chosen.steps, policy_cache)
        val = self._search_tree_depth(
            nxt,
            depth + 1,
            max_depth,
            eff_max_turns,
            hist_key + (chosen.steps,),
            tree_nodes,
            rank_cache,
            policy_cache,
            det_memo,
        )

        cs = chosen.steps
        node.visits += 1
        e_n[cs] = e_n.get(cs, 0) + 1
        e_w[cs] = e_w.get(cs, 0.0) + val
        return val

    def _eval_candidate_on_det(
        self,
        cand: TurnCandidate,
        det: GameState,
        active_tree_depth: int,
        eff_max_turns: int,
        tree_nodes: dict[tuple[Any, ...], _ISMCTSTreeNode],
        rank_cache: dict[tuple[Any, ...], tuple[list[TurnCandidate], list[float]]],
        policy_cache: dict[tuple[Any, ...], tuple[PlanStep, ...]],
        det_memo: dict[tuple[Any, ...], float],
    ) -> float:
        nxt = self._advance_turn_with_plan(det, cand.steps, policy_cache)
        if nxt.phase in ("WON", "LOST"):
            return self._terminal_score(nxt)
        if active_tree_depth <= 0:
            return self._rollout_to_terminal(nxt, eff_max_turns, det_memo, policy_cache)
        return self._search_tree_depth(
            nxt,
            1,
            active_tree_depth,
            eff_max_turns,
            (cand.steps,),
            tree_nodes,
            rank_cache,
            policy_cache,
            det_memo,
        )

    def choose_turn_plan(self, obs: ObservableState) -> tuple[PlanStep, ...]:
        ranked = self._root_ranker.rank_candidates(obs)
        if not ranked:
            return (("END",),)
        if len(ranked) == 1 or ranked[0].end_fs.phase == "WON":
            return ranked[0].steps

        # 1. Exact Observable-Only Endgame Solver (100% forced wins & 3–4 turn win witnesses!)
        witnesses: list[TurnCandidate] = []
        if self.use_endgame_solver:
            forced_win, witnesses = _find_observable_endgame_plans(obs, ranked)
            if forced_win is not None:
                return forced_win

        pool = self._select_diverse_pool(obs, ranked, witnesses)
        if not pool:
            return (("END",),)
        if len(pool) == 1:
            return pool[0].steps

        # Adaptive rollout horizon: exact terminal WON/LOST whenever <=3 rounds remain (covers all
        # Friday Crunch, late Blocked Tax, and Endgames!), and 3-round TD-Leaf bootstrap early to
        # prevent binary 0/N rollout collapse on Hard mode while seeing 10-12 full turns ahead!
        rounds_left_est = obs.clock_remaining + obs.clock_shields_count
        eff_max_turns = 40 if rounds_left_est <= 3 else self.max_rollout_turns

        survivors = list(pool)
        totals: dict[tuple[PlanStep, ...], float] = {c.steps: 0.0 for c in survivors}
        counts: dict[tuple[PlanStep, ...], int] = {c.steps: 0 for c in survivors}
        tree_nodes: dict[tuple[Any, ...], _ISMCTSTreeNode] = {}
        rank_cache: dict[tuple[Any, ...], tuple[list[TurnCandidate], list[float]]] = {}
        policy_cache: dict[tuple[Any, ...], tuple[PlanStep, ...]] = {}

        n_rounds = len(self.halving_schedule)
        last_round_idx = n_rounds - 1
        max_td = self.max_tree_depth

        for r_idx, (keep_n, dets_per_round) in enumerate(self.halving_schedule):
            if len(survivors) <= 1:
                break
            if len(survivors) > keep_n:
                survivors = survivors[:keep_n]

            # Progressive deepening across CRN rounds:
            # Round 0: depth 2; Round 1: depth min(3, max_td); Round 2+: full max_td (4-ply full round!)
            if max_td <= 0:
                active_td = 0
            elif r_idx == 0:
                active_td = min(2, max_td) if n_rounds >= 3 else 0
            elif r_idx == 1:
                active_td = min(3, max_td) if n_rounds >= 3 else min(2, max_td)
            else:
                active_td = max_td

            dets = [sample_determinization(obs, self._rng) for _ in range(dets_per_round)]
            if r_idx == last_round_idx and len(survivors) == 2:
                # Paired CRN finals with exact winner-guaranteed early stop (zero approximation!)
                c0, c1 = survivors[0], survivors[1]
                s0, s1 = c0.steps, c1.steps
                for d_i, det in enumerate(dets):
                    det_memo: dict[tuple[Any, ...], float] = {}
                    totals[s0] += self._eval_candidate_on_det(
                        c0, det, active_td, eff_max_turns, tree_nodes, rank_cache, policy_cache, det_memo
                    )
                    counts[s0] += 1
                    totals[s1] += self._eval_candidate_on_det(
                        c1, det, active_td, eff_max_turns, tree_nodes, rank_cache, policy_cache, det_memo
                    )
                    counts[s1] += 1
                    rem = dets_per_round - 1 - d_i
                    if rem > 0 and abs(totals[s0] - totals[s1]) > 1.06 * rem:
                        break
            else:
                for det in dets:
                    det_memo = {}
                    for c in survivors:
                        val = self._eval_candidate_on_det(
                            c, det, active_td, eff_max_turns, tree_nodes, rank_cache, policy_cache, det_memo
                        )
                        totals[c.steps] += val
                        counts[c.steps] += 1

            survivors.sort(
                key=lambda c: (
                    totals[c.steps] / max(1, counts[c.steps]),
                    c.stage2_val,
                    c.early_reveal_bonus,
                ),
                reverse=True,
            )

        return survivors[0].steps


# ---------------------------------------------------------------------------
# Full-Game Simulation Driver with Rich Helper & Tool Telemetry
# ---------------------------------------------------------------------------


@dataclass(slots=True)
class GameTelemetry:
    seed: int
    difficulty: str
    ruleset_name: str
    policy_name: str
    won: bool
    phase: str
    rounds_played: int
    total_turns: int
    missions_done: int
    missions_total: int
    missions_left: int
    clock_remaining: int
    clock_length: int
    clock_shields_left: int
    loss_reason: str | None
    loss_category: str  # "NONE" | "CLOCK_EOR" | "TIME_FLIES" | "MELTDOWN" | "OVERFLOW" | "BLOCKED_TAX" | "PRIORITY" | "OTHER"
    abba_solo_cleanups: int
    abba_clutter_guards: int
    nael_learning_towers: int
    mommy_free_errands: int
    mommy_cluttered_errands: int
    mekimi_turbo_crawls: int
    ice_coffee_uses: int
    snack_summons_uses: int
    aviel_uses: int
    reshuffles: int


def _classify_loss_reason(loss_reason: str | None) -> str:
    if not loss_reason:
        return "NONE"
    lr = loss_reason.lower()
    if "meltdown" in lr or "total balagan" in lr:
        return "MELTDOWN"
    if "what time" in lr or "time flies" in lr:
        return "TIME_FLIES"
    if "overflow" in lr:
        return "OVERFLOW"
    if "blocked tax" in lr:
        return "BLOCKED_TAX"
    if "priority" in lr:
        return "PRIORITY"
    if "reshuffle" in lr:
        return "RESHUFFLE"
    if "end of round" in lr or "shabbat begins" in lr:
        return "CLOCK_EOR"
    return "OTHER"


def simulate_game(
    state: GameState,
    policy: Policy,
    *,
    max_steps: int = 400,
) -> tuple[GameState, GameTelemetry]:
    """Run one complete game to WON/LOST, passing ONLY ObservableState to `policy`."""
    cur = state
    abba_solo = 0
    abba_guard = 0
    nael_lt = 0
    mommy_free = 0
    mommy_clut = 0
    mekimi_tc = 0
    ic_uses = 0
    ss_uses = 0
    av_uses = 0

    guard = 0
    while cur.phase not in ("WON", "LOST") and guard < max_steps:
        guard += 1
        if cur.phase == "TURN":
            obs = to_observable(cur)
            plan = policy.choose_turn_plan(obs)
            if not plan:
                plan = (("END",),)
            progressed = False
            for idx, step in enumerate(plan):
                if cur.phase != "TURN":
                    break
                prev = cur
                prev_deck_len = len(cur.chore_deck)
                active = cur.active_helper
                slot = cur.helper_pos[active]
                rst = get_room_state(cur.rooms_mask, slot)

                # Telemetry tracking BEFORE applying step
                kind = step[0]
                if kind == "TIDY" and rst == ROOM_BLOCKED and active == HELPER_ABBA:
                    mates = sum(1 for h in range(4) if h != HELPER_ABBA and cur.helper_pos[h] == slot)
                    if mates == 0:
                        abba_solo += 1
                elif kind == "TEAM" and rst == ROOM_CLUTTERED and cur.helper_pos[HELPER_NAEL] == slot:
                    nael_lt += 1
                elif kind in ("PICKUP", "DELIVER") and active == HELPER_MOMMY:
                    if not cur.mommy_free_errand_used:
                        mommy_free += 1
                    if rst == ROOM_CLUTTERED:
                        mommy_clut += 1
                elif kind == "MOVE" and active == HELPER_MEKIMI:
                    if step[1] not in ORTHO_NEIGHBORS[slot]:
                        mekimi_tc += 1
                elif kind == "COFFEE":
                    ic_uses += 1
                elif kind == "SNACK":
                    ss_uses += 1
                elif kind == "AVIEL":
                    av_uses += 1

                cur = apply_plan_step(cur, step)
                if cur is not prev:
                    progressed = True

                if cur.phase in ("WON", "LOST", "EVENT_READY"):
                    break
                # Receding-horizon re-plan on mid-turn IMMEDIATE refill!
                if len(cur.chore_deck) < prev_deck_len and idx + 1 < len(plan):
                    break

            if not progressed and cur.phase == "TURN":
                cur = apply_end_turn_actions(cur)

        elif cur.phase == "EVENT_READY":
            cur = apply_event_flip(cur)
            if cur.last_event is not None:
                for n in cur.last_event.notes:
                    if n.kind == "BARRIER":
                        abba_guard += 1
        elif cur.phase == "EVENT_RESOLVED":
            cur = apply_advance_turn(cur)

    missions_left = (
        len(cur.chore_row)
        + len(cur.chore_deck)
        + sum(len(c) for c in cur.carried_errands)
    )
    tel = GameTelemetry(
        seed=cur.seed,
        difficulty=cur.difficulty,
        ruleset_name=cur.ruleset.name,
        policy_name=policy.name,
        won=(cur.phase == "WON"),
        phase=cur.phase,
        rounds_played=cur.round_num,
        total_turns=cur.total_turns,
        missions_done=len(cur.done_chores),
        missions_total=cur.ruleset.total_chores,
        missions_left=missions_left,
        clock_remaining=cur.clock_remaining,
        clock_length=len(cur.clock_row),
        clock_shields_left=len(cur.clock_shields),
        loss_reason=cur.loss_reason,
        loss_category=_classify_loss_reason(cur.loss_reason),
        abba_solo_cleanups=abba_solo,
        abba_clutter_guards=abba_guard,
        nael_learning_towers=nael_lt,
        mommy_free_errands=mommy_free,
        mommy_cluttered_errands=mommy_clut,
        mekimi_turbo_crawls=mekimi_tc,
        ice_coffee_uses=ic_uses,
        snack_summons_uses=ss_uses,
        aviel_uses=av_uses,
        reshuffles=cur.reshuffle_count,
    )
    return cur, tel
