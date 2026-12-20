"""Proof-of-Intelligence Gate: 10 Crafted IQ Puzzles + Hidden-Deck Zero-Cheating Test.

Tests that `SmartCoopPlanner` solves all 10 strategic puzzles cleanly through its
general engine-driven search & value model (zero hardcoded one-off hacks) and
that BOTH `SmartCoopPlanner` and `DeepISMCTSPlanner` never leak hidden deck info.
"""

from __future__ import annotations

import random
import unittest

from sim.cards import (
    CHORE_DECK,
    EVT_SLOW_KITCHEN,
    HELPER_ABBA,
    HELPER_MEKIMI,
    HELPER_MOMMY,
    HELPER_NAEL,
    MANHATTAN_DIST,
    ROOM_BLOCKED,
    ROOM_CLEAR,
    ROOM_CLUTTERED,
    TIME_FLIES_EVENT_CARD,
    TOOL_KIND_BY_IDX,
    ZONE_DOWNSTAIRS,
    ZONE_KITCHEN,
    ZONE_TABLE,
    ZONE_UPSTAIRS,
)
from sim.engine import (
    GameState,
    apply_action,
    apply_advance_turn,
    apply_end_turn_actions,
    apply_event_flip,
    apply_move,
    assert_72_cards,
    clone_state,
    create_initial_game_state,
    set_room_state,
    to_observable,
)
from sim.rulesets import V3_OFFICIAL_STANDARD
from sim.solver import (
    CasualPolicy,
    DeepISMCTSPlanner,
    MixedFamilyPolicy,
    RandomLegalPolicy,
    SmartCoopPlanner,
    sample_determinization,
)


def _make_controlled_board(
    room_ids: tuple[int, ...],
    *,
    seed: int = 1,
    ruleset=None,
) -> GameState:
    """Create a 72-card-conserved base state with exact chosen 9 rooms on slots 0..8."""
    rs = ruleset if ruleset is not None else V3_OFFICIAL_STANDARD
    base = create_initial_game_state(rs.difficulty, seed=seed, ruleset=rs)
    boxed_rooms = tuple(r for r in range(12) if r not in room_ids)
    return clone_state(base, room_ids=room_ids, boxed_rooms=boxed_rooms, rooms_mask=0)


def _place_chores(
    state: GameState,
    *,
    chore_row: tuple[int, ...],
    chore_deck: tuple[int, ...] = (),
    carried_errands: tuple[tuple[int, ...], tuple[int, ...], tuple[int, ...], tuple[int, ...]] = ((), (), (), ()),
    done_chores: tuple[int, ...] = (),
) -> GameState:
    used = set(chore_row) | set(chore_deck) | set(done_chores)
    for h_err in carried_errands:
        used.update(h_err)
    boxed = tuple(c for c in range(18) if c not in used)
    s = clone_state(
        state,
        chore_row=chore_row,
        chore_deck=chore_deck,
        carried_errands=carried_errands,
        done_chores=done_chores,
        boxed_chores=boxed,
    )
    assert_72_cards(s)
    return s


def _place_tools_and_events(
    state: GameState,
    *,
    ready_tools: tuple[int, ...] = (),
    clock_shields: tuple[int, ...] = (),
    event_deck: tuple[int, ...],
    event_discard: tuple[int, ...] = (),
    boxed_slow_downs: tuple[int, ...] = (),
) -> GameState:
    used_tools = set(ready_tools) | set(clock_shields) | {c for c in event_deck if c < 10} | {c for c in event_discard if c < 10}
    boxed_tools = tuple(t for t in range(10) if t not in used_tools)
    ev_rev = 0
    for tid in ready_tools:
        ev_rev |= 1 << tid
    for tid in clock_shields:
        ev_rev |= 1 << tid
    for c in event_discard:
        if c < 10:
            ev_rev |= 1 << c
    if state.ruleset.telegraphed_next_event and event_deck and event_deck[0] < 10:
        ev_rev |= 1 << event_deck[0]
    s = clone_state(
        state,
        ready_tools=ready_tools,
        clock_shields=clock_shields,
        boxed_tools=boxed_tools,
        event_deck=event_deck,
        event_discard=event_discard,
        boxed_slow_downs=boxed_slow_downs,
        ever_revealed_tool_mask=ev_rev,
    )
    assert_72_cards(s)
    return s


class TestIQPuzzles(unittest.TestCase):
    def setUp(self) -> None:
        self.planner = SmartCoopPlanner()
        # Clean canonical 9-room layout:
        #   0: ROOM_08 (DOWNSTAIRS) | 1: ROOM_05 (KITCHEN)   | 2: ROOM_06 (KITCHEN)
        #   3: ROOM_09 (DOWNSTAIRS) | 4: ROOM_11 (TABLE)     | 5: ROOM_14 (UPSTAIRS)
        #   6: ROOM_10 (DOWNSTAIRS) | 7: ROOM_12 (TABLE)     | 8: ROOM_13 (TABLE)
        self.layout_rooms = (3, 0, 1, 4, 6, 9, 5, 7, 8)

    def test_iq_1_team_chore_rendezvous_setup(self) -> None:
        """IQ Puzzle 1: Abba walks toward Nael in Kitchen (2 steps: 0 -> 1 -> 2) to set up Team Chore."""
        base = _make_controlled_board(self.layout_rooms)
        # Only 1 mission left: CHORE_18 (Kitchen Team Chore). Nael sits in Kitchen slot 2; Abba starts at slot 0.
        s = _place_chores(base, chore_row=(0,), done_chores=tuple(range(1, 13)))
        s = _place_tools_and_events(
            s,
            ready_tools=(),
            event_deck=tuple(10 + i for i in range(18)),
        )
        s = clone_state(
            s,
            helper_pos=(0, 2, 8, 6),  # Abba at 0, Nael at 2 (Kitchen)
            active_helper=HELPER_ABBA,
            actions_remaining=2,
            phase="TURN",
        )
        assert_72_cards(s)
        plan = self.planner.choose_turn_plan(to_observable(s))
        # Abba should walk 0 -> 1 -> 2 to rendezvous with Nael in slot 2!
        moves = [st[1] for st in plan if st[0] == "MOVE"]
        self.assertEqual(moves, [1, 2], f"Expected rendezvous moves [1, 2], got plan={plan}")

    def test_iq_2_nael_abba_cluttered_skip_tidy_synergy(self) -> None:
        """IQ Puzzle 2: Sharing Cluttered Kitchen with Nael, Abba skips Tidy and finishes BOTH Team Chores."""
        base = _make_controlled_board(self.layout_rooms)
        # Slot 1 is Kitchen and CLUTTERED. Both Abba & Nael are in slot 1.
        # Two Kitchen Team Chores (CHORE_18=0, CHORE_27=1) in chore_row, plus 1 distant Upstairs chore so not instant win on #1.
        mask = set_room_state(0, 1, ROOM_CLUTTERED)
        s = _place_chores(base, chore_row=(0, 1, 8), done_chores=tuple(range(2, 8)))
        s = _place_tools_and_events(s, ready_tools=(), event_deck=tuple(10 + i for i in range(18)))
        s = clone_state(
            s,
            rooms_mask=mask,
            helper_pos=(1, 1, 8, 6),  # Abba & Nael share Cluttered Kitchen slot 1
            active_helper=HELPER_ABBA,
            actions_remaining=2,
            phase="TURN",
        )
        assert_72_cards(s)
        plan = self.planner.choose_turn_plan(to_observable(s))
        team_done = {st[1] for st in plan if st[0] == "TEAM"}
        self.assertEqual(team_done, {0, 1}, f"Expected skipping Tidy to finish BOTH Team Chores {{0,1}}, got {plan}")
        self.assertNotIn(("TIDY",), plan)

    def test_iq_3_mekimi_to_mommy_free_errand_relay(self) -> None:
        """IQ Puzzle 3: Mekimi crawls to Mommy in Cluttered Table and hands off Errand for Mommy's FREE delivery."""
        base = _make_controlled_board(self.layout_rooms)
        # All Table rooms (slots 4, 7, 8) are CLUTTERED! Mommy is standing in Cluttered Table slot 8.
        # Mekimi is at slot 0 with 1 AP left carrying CHORE_17 (10: KITCHEN -> TABLE).
        # No chore in row at slot 0; 1 chore left total (carried CHORE_17) + 1 far Upstairs chore.
        mask = 0
        for t_slot in (4, 7, 8):
            mask = set_room_state(mask, t_slot, ROOM_CLUTTERED)
        s = _place_chores(
            base,
            chore_row=(8,),  # Upstairs Team Chore
            carried_errands=((), (), (), (10,)),  # Mekimi carries CHORE_17 (-> TABLE)
            done_chores=tuple(range(0, 8)),
        )
        s = _place_tools_and_events(s, ready_tools=(), event_deck=tuple(10 + i for i in range(18)))
        s = clone_state(
            s,
            rooms_mask=mask,
            helper_pos=(0, 2, 8, 0),  # Mommy at Cluttered Table slot 8; Mekimi at slot 0
            active_helper=HELPER_MEKIMI,
            turn_in_round=4,
            actions_remaining=1,
            phase="TURN",
        )
        assert_72_cards(s)
        plan = self.planner.choose_turn_plan(to_observable(s))
        self.assertIn(("MOVE", 8), plan, f"Expected Mekimi to Turbo Crawl to Mommy at slot 8, got {plan}")
        self.assertIn(("GIVE", 10, HELPER_MOMMY), plan, f"Expected Mekimi to hand off CHORE_17 to Mommy, got {plan}")

    def test_iq_4_tool_discipline_hold_coffee_and_play_aviel_before_time_flies(self) -> None:
        """IQ Puzzle 4: (a) Hold Ice Coffee on 1 non-urgent room; (b) Play Aviel before Time Flies w/ 1 Clock left."""
        # 4a: Only 1 Cluttered room (Upstairs slot 5) with NO Upstairs Mission visible; Ice Coffee in Toolbox.
        base = _make_controlled_board(self.layout_rooms)
        mask = set_room_state(0, 5, ROOM_CLUTTERED)
        s_hold = _place_chores(
            base,
            chore_row=(0, 3, 5, 10),  # Kitchen, Downstairs, Table, Kitchen->Table (NO Upstairs!)
            chore_deck=(1, 2, 4, 6, 7),
        )
        s_hold = _place_tools_and_events(
            s_hold,
            ready_tools=(0,),  # 1 Ice Coffee (TOOL_35)
            event_deck=tuple(10 + i for i in range(17)),  # No Time Flies urgency
            boxed_slow_downs=(17,),
        )
        s_hold = clone_state(
            s_hold,
            rooms_mask=mask,
            helper_pos=(1, 1, 4, 6),  # Abba & Nael share Clear Kitchen slot 1!
            active_helper=HELPER_ABBA,
            actions_remaining=2,
            phase="TURN",
        )
        assert_72_cards(s_hold)
        plan_hold = self.planner.choose_turn_plan(to_observable(s_hold))
        self.assertFalse(
            any(st[0] == "COFFEE" for st in plan_hold),
            f"Expected planner to HOLD Ice Coffee on 1 non-urgent room, got {plan_hold}",
        )

        # 4b: 1 Clock card left (Shabbat Begins! next), 0 shields, Time Flies in small 4-card Event Deck!
        # Cousin Aviel is in Toolbox; cannot win this turn (3 missions left). MUST play Aviel!
        s_av = _place_chores(
            base,
            chore_row=(0, 3, 8),
            done_chores=tuple(c for c in range(18) if c not in (0, 3, 8))[:10],
        )
        s_av = _place_tools_and_events(
            s_av,
            ready_tools=(7,),  # Cousin Aviel (TOOL_42)
            clock_shields=(),
            event_deck=(TIME_FLIES_EVENT_CARD, 10, 13, 17),  # 25% instant-death Time Flies!
            event_discard=tuple(10 + i for i in range(18) if (10 + i) not in (TIME_FLIES_EVENT_CARD, 10, 13, 17)),
        )
        s_av = clone_state(
            s_av,
            rooms_mask=0,
            clock_flipped_count=len(s_av.clock_row) - 1,  # ONLY Shabbat Begins! unflipped!
            helper_pos=(1, 1, 8, 6),
            active_helper=HELPER_ABBA,
            actions_remaining=2,
            phase="TURN",
        )
        assert_72_cards(s_av)
        plan_av = self.planner.choose_turn_plan(to_observable(s_av))
        self.assertIn(
            ("AVIEL",),
            plan_av,
            f"Expected planner to play Cousin Aviel before Time Flies w/ 1 Clock left, got {plan_av}",
        )

    def test_iq_5_action_ordering_finish_team_chore_first_to_peek_refill(self) -> None:
        """IQ Puzzle 5: Finish Team Chore FIRST (with IMMEDIATE refill) before Action 2 Deliver (CasualPolicy fails!)."""
        base = _make_controlled_board(self.layout_rooms)
        # Abba & Nael share Clear Kitchen slot 1. Abba carries CHORE_24 (idx 15: Table -> Kitchen,
        # immediately deliverable here!), AND Kitchen Team Chore CHORE_18 (idx 0) is in chore_row
        # with 6 unseen missions in chore_deck.
        # Both (TEAM 0 -> DELIVER 15) and (DELIVER 15 -> TEAM 0) reach the exact same end board,
        # but TEAM FIRST triggers an IMMEDIATE refill while 1 AP remains (CasualPolicy does DELIVER first!).
        s = _place_chores(
            base,
            chore_row=(0, 5, 8, 17),  # 1 Kitchen TC + Table/Upstairs far away
            chore_deck=(1, 2, 10, 11, 3, 4),
            carried_errands=((15,), (), (), ()),  # Abba carries Table->Kitchen Errand CHORE_24
        )
        s = _place_tools_and_events(s, ready_tools=(), event_deck=tuple(10 + i for i in range(18)))
        s = clone_state(
            s,
            rooms_mask=0,
            helper_pos=(1, 1, 8, 6),  # Abba & Nael in Clear Kitchen slot 1
            active_helper=HELPER_ABBA,
            actions_remaining=2,
            phase="TURN",
        )
        assert_72_cards(s)
        obs = to_observable(s)
        casual_plan = CasualPolicy().choose_turn_plan(obs)
        self.assertNotEqual(
            casual_plan[0],
            ("TEAM", 0),
            f"IQ 5 should be non-trivial for CasualPolicy (expected DELIVER first, got {casual_plan})",
        )
        plan = self.planner.choose_turn_plan(obs)
        self.assertEqual(
            plan[0],
            ("TEAM", 0),
            f"Expected TEAM CHORE_18 FIRST to trigger IMMEDIATE refill before Action 2 Deliver, got {plan}",
        )

    def test_iq_6_abba_clutter_guard_defense(self) -> None:
        """IQ Puzzle 6: Starting in Clear Kitchen adj to Cluttered Kitchen w/ 100% Kitchen Slow-Downs, Abba moves strictly for Clutter Guard (CasualPolicy fails!)."""
        # Layout with Clear Kitchen at slot 3 and Cluttered Kitchen at slot 0 (orthogonal neighbors 0 <-> 3),
        # plus Clear Kitchen at slot 1 so CasualPolicy moves toward Clear slot 1 / stays in Clear Kitchen,
        # while SmartCoopPlanner moves into Cluttered Kitchen slot 0 strictly to trigger Clutter Guard!
        rooms_k = (0, 3, 4, 1, 6, 9, 5, 7, 8)  # 0:Kitchen, 3:Kitchen (adj 0<->3!)
        base = _make_controlled_board(rooms_k)
        mask = set_room_state(0, 0, ROOM_CLUTTERED)
        s = _place_chores(
            base,
            chore_row=(0, 1, 5, 8),  # Kitchen Team Chores (0, 1), Table TC (5), Upstairs TC (8) — no solo pickups!
            chore_deck=(2, 3, 4, 6, 7),
        )
        k_slows = (10, 11, 12)  # 100% Kitchen Slow-Downs in event_deck!
        other_slows = tuple(10 + i for i in range(3, 18))
        s = _place_tools_and_events(
            s,
            ready_tools=(),
            event_deck=k_slows,
            event_discard=other_slows,
        )
        s = clone_state(
            s,
            rooms_mask=mask,
            helper_pos=(3, 5, 8, 6),  # Abba in Clear Kitchen slot 3, adjacent to Cluttered Kitchen slot 0!
            active_helper=HELPER_ABBA,
            actions_remaining=1,
            phase="TURN",
        )
        assert_72_cards(s)
        obs = to_observable(s)
        # Verify non-triviality: CasualPolicy does NOT step into Cluttered slot 0!
        casual_plan = CasualPolicy().choose_turn_plan(obs)
        self.assertNotEqual(casual_plan[0], ("MOVE", 0), "IQ 6 should be non-trivial for CasualPolicy")
        # SmartCoopPlanner MUST step into Cluttered Kitchen slot 0 for Clutter Guard!
        plan = self.planner.choose_turn_plan(obs)
        self.assertEqual(
            plan[0],
            ("MOVE", 0),
            f"Expected Abba to move into Cluttered Kitchen slot 0 for Clutter Guard, got {plan}",
        )

    def test_iq_7_no_hoard_immediate_delivery(self) -> None:
        """IQ Puzzle 7 (No-Hoard Delivery): Mekimi in Clear Table with 1 AP delivers Table Errand immediately instead of crawling to dump to Mommy."""
        base = _make_controlled_board(self.layout_rooms)
        # Pattern from Hard s7 R2 T4: Mekimi at Clear Table slot 8 (AP=1) carries CHORE_22 (11: K->T)
        # and CHORE_19 (14: T->D); Mommy at Clear Kitchen slot 1 carries CHORE_17 (10: K->T).
        # Must deliver CHORE_22 immediately instead of hoarding onto Mommy!
        s = _place_chores(
            base,
            chore_row=(0, 3, 5, 8),
            chore_deck=(1, 2, 4, 6, 7),
            carried_errands=((), (), (10,), (11, 14)),
        )
        s = _place_tools_and_events(s, ready_tools=(), event_deck=tuple(10 + i for i in range(18)))
        s = clone_state(
            s,
            rooms_mask=0,
            helper_pos=(0, 2, 1, 8),  # Mommy at Kitchen slot 1, Mekimi at Clear Table slot 8
            active_helper=HELPER_MEKIMI,
            turn_in_round=4,
            actions_remaining=1,
            phase="TURN",
        )
        assert_72_cards(s)
        plan = self.planner.choose_turn_plan(to_observable(s))
        self.assertIn(
            ("DELIVER", 11),
            plan,
            f"Expected Mekimi in Clear Table to deliver CHORE_22 immediately (no Mommy hoarding), got {plan}",
        )

    def test_iq_8_zone_lockout_unblock_approach(self) -> None:
        """IQ Puzzle 8 (Zone Lockout Unblock Approach): Under zone_blocked_lockout=True, Helper actively approaches the Blocked room instead of EndTurn or moving to the locked Clear room (CasualPolicy fails!)."""
        rs = V3_OFFICIAL_STANDARD.with_overrides(zone_blocked_lockout=True)
        # Layout: Kitchen at slot 2 (CLEAR) and slot 6 (BLOCKED)!
        # 0:D, 1:D, 2:K(CLEAR), 3:D, 4:T, 5:U, 6:K(BLOCKED), 7:T, 8:T
        rooms_lock = (3, 4, 0, 5, 6, 9, 1, 7, 8)
        base = _make_controlled_board(rooms_lock, ruleset=rs)
        mask = set_room_state(0, 6, ROOM_BLOCKED)
        # Only Kitchen missions remain (0, 1); Kitchen is LOCKED by Blocked slot 6!
        s = _place_chores(
            base,
            chore_row=(0, 1),
            chore_deck=(),
            done_chores=tuple(c for c in range(18) if c not in (0, 1))[:11],
        )
        s = _place_tools_and_events(s, ready_tools=(), event_deck=tuple(10 + i for i in range(18)))
        s = clone_state(
            s,
            rooms_mask=mask,
            helper_pos=(2, 5, 2, 8),  # Abba & Mommy far away at slot 2 (dist 4 from Blocked slot 6); Nael at slot 5 (dist 3, adj to locked Clear slot 2)
            active_helper=HELPER_NAEL,
            turn_in_round=2,
            actions_remaining=2,
            phase="TURN",
        )
        assert_72_cards(s)
        obs = to_observable(s)

        # Verify non-triviality: CasualPolicy walks 5 -> 2 (into locked Clear Kitchen, dist to slot 6 increases 3 -> 4!)
        casual_plan = CasualPolicy().choose_turn_plan(obs)
        self.assertEqual(
            casual_plan[0],
            ("MOVE", 2),
            f"Expected CasualPolicy to walk naively to locked Clear slot 2, got {casual_plan}",
        )

        # SmartCoopPlanner MUST NOT stall with EndTurn and MUST strictly approach Blocked slot 6!
        plan = self.planner.choose_turn_plan(obs)
        self.assertNotEqual(plan[0], ("END",), f"Planner stalled with EndTurn under zone_blocked_lockout: {plan}")
        moves = [st[1] for st in plan if st[0] == "MOVE"]
        self.assertTrue(moves, f"Expected Nael to move toward Blocked slot 6, got {plan}")
        final_slot = moves[-1]
        self.assertLess(
            MANHATTAN_DIST[final_slot][6],
            MANHATTAN_DIST[5][6],
            f"Expected Nael to end strictly closer to Blocked slot 6 (start dist 3), ended at slot {final_slot} via {plan}",
        )

    def test_iq_9_mekimi_to_abba_forced_win_relay(self) -> None:
        """IQ Puzzle 9 (Mekimi->Abba Forced Win Relay): Exact STD s24 R5 T4 pattern — Mekimi takes final Errand from Mommy and relays to Abba in Clear Table for R6 T1 win (CasualPolicy fails!)."""
        # Layout matching STD s24:
        # 0:T(BLKD), 1:D(CLUT), 2:T(CLEAR @Abba), 3:U(BLKD), 4:U(CLUT),
        # 5:K(CLUT @Mommy), 6:T(CLUT), 7:D(BLKD @Nael), 8:K(CLEAR @Mekimi)
        rooms_24 = (6, 5, 7, 11, 9, 1, 8, 4, 0)
        base = _make_controlled_board(rooms_24)
        mask = 0
        for s_blk in (0, 3, 7):
            mask = set_room_state(mask, s_blk, ROOM_BLOCKED)
        for s_clut in (1, 4, 5, 6):
            mask = set_room_state(mask, s_clut, ROOM_CLUTTERED)
        # Only 1 Mission left: CHORE_23 (idx 12: Downstairs -> Table) carried by Mommy at slot 5!
        s = _place_chores(
            base,
            chore_row=(),
            chore_deck=(),
            carried_errands=((), (), (12,), ()),
            done_chores=tuple(c for c in range(18) if c != 12)[:12],
        )
        # 2 Clock cards left (R6 = FINAL ROUND!), 0 shields, Time Flies in tiny 3-card Event Deck!
        ev_deck = (TIME_FLIES_EVENT_CARD, 14, 15)
        ev_disc = tuple(10 + i for i in range(18) if (10 + i) not in ev_deck)
        s = _place_tools_and_events(
            s,
            ready_tools=(0,),  # 1 Ice Coffee
            clock_shields=(),
            event_deck=ev_deck,
            event_discard=ev_disc,
        )
        s = clone_state(
            s,
            rooms_mask=mask,
            clock_flipped_count=len(s.clock_row) - 2,
            helper_pos=(2, 7, 5, 8),  # Abba@2(Clear Table), Nael@7, Mommy@5(has CHORE_23), Mekimi@8
            active_helper=HELPER_MEKIMI,
            turn_in_round=4,
            actions_remaining=2,
            phase="TURN",
        )
        assert_72_cards(s)
        obs = to_observable(s)

        # Verify non-triviality: CasualPolicy does NOT perform the Mekimi->Abba relay!
        casual_plan = CasualPolicy().choose_turn_plan(obs)
        self.assertNotIn(("TAKE", 12, HELPER_MOMMY), casual_plan, "IQ 9 should be non-trivial for CasualPolicy")

        # SmartCoopPlanner MUST execute Move->[5] -> Take 12<-Mommy -> Move->[2] -> Give 12->Abba!
        plan = self.planner.choose_turn_plan(obs)
        self.assertIn(("TAKE", 12, HELPER_MOMMY), plan, f"Expected Mekimi to take CHORE_23 from Mommy, got {plan}")
        self.assertIn(("GIVE", 12, HELPER_ABBA), plan, f"Expected Mekimi to relay CHORE_23 to Abba at Clear Table, got {plan}")

    def test_iq_10_all_blocked_errand_zone_unblock_approach(self) -> None:
        """IQ Puzzle 10 (All-Blocked Errand Zone on v3_official): When all rooms in an Errand's destination zone are Blocked under v3_official (z_lock=False), Abba actively walks to unblock instead of stalling with EndTurn (BEGINNER s878 / STD s59 regression)."""
        # Layout with ONLY 1 Downstairs room (slot 0: ROOM_08) and all other zones Clear:
        # 0:D(BLKD), 1:K, 2:K, 3:T, 4:T, 5:T, 6:U, 7:U, 8:U
        rooms_1d = (3, 0, 1, 6, 7, 8, 9, 10, 11)
        base = _make_controlled_board(rooms_1d)
        mask = set_room_state(0, 0, ROOM_BLOCKED)
        # Only 1 mission left: CHORE_26 (idx 16: Upstairs -> Downstairs) carried by Mekimi at Blocked slot 0!
        s = _place_chores(
            base,
            chore_row=(),
            chore_deck=(),
            carried_errands=((), (), (), (16,)),
            done_chores=tuple(range(12)),
        )
        s = _place_tools_and_events(s, ready_tools=(), event_deck=tuple(10 + i for i in range(18)))
        s = clone_state(
            s,
            rooms_mask=mask,
            clock_flipped_count=len(s.clock_row) - 2,  # 2 Clock cards left (R5 crunch)
            helper_pos=(2, 8, 7, 0),  # Abba at slot 2 (dist 2 from Blocked slot 0); Mekimi@0 carrying final Errand
            active_helper=HELPER_ABBA,
            turn_in_round=1,
            actions_remaining=2,
            phase="TURN",
        )
        assert_72_cards(s)
        obs = to_observable(s)

        plan = self.planner.choose_turn_plan(obs)
        self.assertNotEqual(plan[0], ("END",), f"Abba stalled with EndTurn on all-Blocked errand zone: {plan}")
        moves = [st[1] for st in plan if st[0] == "MOVE"]
        self.assertEqual(
            moves,
            [1, 0],
            f"Expected Abba to walk [1, 0] to unblock Blocked Downstairs slot 0, got {plan}",
        )

    def test_trapped_helper_plays_tools_at_ap2_under_blocked_stops_movement(self) -> None:
        """Regression test (#17): Helper trapped alone in Blocked room at AP=2 under blocked_stops_movement=True MUST still play Aviel / Ice Coffee."""
        rs = V3_OFFICIAL_STANDARD.with_overrides(blocked_stops_movement=True)
        base = _make_controlled_board(self.layout_rooms, ruleset=rs)
        # Nael trapped alone in Blocked slot 2 with AP=2, 1 Clock left, Time Flies in deck, 1 Aviel in Toolbox!
        mask = set_room_state(set_room_state(0, 2, ROOM_BLOCKED), 5, ROOM_CLUTTERED)
        s = _place_chores(
            base,
            chore_row=(0, 3, 8),
            done_chores=tuple(c for c in range(18) if c not in (0, 3, 8))[:10],
        )
        s = _place_tools_and_events(
            s,
            ready_tools=(7,),  # 1 Cousin Aviel (TOOL_42)
            clock_shields=(),
            event_deck=(TIME_FLIES_EVENT_CARD, 10, 13, 17),
            event_discard=tuple(10 + i for i in range(18) if (10 + i) not in (TIME_FLIES_EVENT_CARD, 10, 13, 17)),
        )
        s = clone_state(
            s,
            rooms_mask=mask,
            clock_flipped_count=len(s.clock_row) - 1,  # 1 Clock card left!
            helper_pos=(0, 2, 8, 6),  # Nael alone in Blocked slot 2
            active_helper=HELPER_NAEL,
            turn_in_round=2,
            actions_remaining=2,
            phase="TURN",
        )
        assert_72_cards(s)
        plan = self.planner.choose_turn_plan(to_observable(s))
        self.assertIn(
            ("AVIEL",),
            plan,
            f"Trapped Nael at AP=2 MUST play Cousin Aviel instead of returning only END, got {plan}",
        )

        # Also check Ice Coffee when trapped with 2 Cluttered rooms and 1 Ice Coffee at AP=2!
        mask2 = set_room_state(set_room_state(set_room_state(0, 2, ROOM_BLOCKED), 1, ROOM_CLUTTERED), 5, ROOM_CLUTTERED)
        s_ic = _place_tools_and_events(
            s,
            ready_tools=(0,),  # 1 Ice Coffee
            clock_shields=(),
            event_deck=tuple(10 + i for i in range(18)),
        )
        s_ic = clone_state(s_ic, rooms_mask=mask2, clock_flipped_count=1)
        assert_72_cards(s_ic)
        from sim.solver import expand_turn_candidates
        cands = expand_turn_candidates(to_observable(s_ic))
        self.assertTrue(
            any(any(st[0] == "COFFEE" for st in c.steps) for c in cands),
            "Trapped Helper at AP=2 MUST have legal Ice Coffee candidate in expand_turn_candidates!",
        )

    def test_iq_11_final_round_pair_unblock_staging_under_clean_house(self) -> None:
        """IQ Puzzle 11 (Final-Round Pair-Unblock Staging): Under clean_house_to_win='NO_BLOCKED' with 0 Aviels and 1 Blocked room left on Turn 3 of the final round, Mommy MUST step into the Blocked room and EndTurn to stage Mekimi's Turn-4 winning pair-unblock."""
        rs = V3_OFFICIAL_STANDARD.with_overrides(
            clean_house_to_win="NO_BLOCKED",
            zone_overflow_rule="NEXT_CLEAR_SCAN",
            errand_carry_limit=1,
        )
        base = _make_controlled_board(self.layout_rooms, ruleset=rs)
        # Slot 3 (Downstairs) is the sole Blocked room; slot 1 (Kitchen) is Cluttered distraction
        mask = set_room_state(set_room_state(0, 3, ROOM_BLOCKED), 1, ROOM_CLUTTERED)
        # All 13 missions already done — only unblocking slot 3 remains to win!
        s = _place_chores(
            base,
            chore_row=(),
            chore_deck=(),
            done_chores=tuple(range(13)),
        )
        # No Time Flies / no Tools left in deck; 0 ready tools; final Clock card!
        safe_events = tuple(10 + i for i in range(18) if 10 + i != TIME_FLIES_EVENT_CARD)
        s = _place_tools_and_events(
            s,
            ready_tools=(),
            clock_shields=(),
            event_deck=safe_events,
            event_discard=(TIME_FLIES_EVENT_CARD,),
        )
        s = clone_state(
            s,
            rooms_mask=mask,
            clock_flipped_count=len(s.clock_row) - 1,  # Final round!
            helper_pos=(0, 1, 4, 8),  # Abba@0, Nael@1 (already acted); Mommy@4 (adj to 3 & 1); Mekimi@8 (T4)
            active_helper=HELPER_MOMMY,
            turn_in_round=3,
            actions_remaining=2,
            phase="TURN",
        )
        assert_72_cards(s)
        plan = self.planner.choose_turn_plan(to_observable(s))
        self.assertIn(
            ("MOVE", 3),
            plan,
            f"Mommy MUST step into Blocked slot 3 to stage Mekimi's T4 pair-unblock, got {plan}",
        )
        # Verify Mommy ends her turn standing in slot 3 (does not walk back out!)
        final_pos = 4
        for st in plan:
            if st[0] == "MOVE":
                final_pos = st[1]
        self.assertEqual(
            final_pos,
            3,
            f"Mommy MUST remain in Blocked slot 3 at end of turn so Mekimi can pair-unblock, got {plan}",
        )

    def test_iq_12_eor_blocked_tax_emergency_unblock_with_snack(self) -> None:
        """IQ Puzzle 12 (EOR Blocked-Tax Emergency Unblock): Under end_of_round_blocked_tax_threshold=3 with 3 Blocked rooms on Turn 2 and Snack Summons ready, Nael standing in a Blocked room MUST Snack+Unblock to drop below threshold instead of eating a Clock flip."""
        rs = V3_OFFICIAL_STANDARD.with_overrides(end_of_round_blocked_tax_threshold=3)
        base = _make_controlled_board(self.layout_rooms, ruleset=rs)
        mask = set_room_state(
            set_room_state(set_room_state(0, 2, ROOM_BLOCKED), 3, ROOM_BLOCKED),
            6,
            ROOM_BLOCKED,
        )
        # 5 missions remaining (cannot win this round — MUST avoid EOR Blocked Tax clock flip!)
        s = _place_chores(
            base,
            chore_row=(0, 5, 8),
            chore_deck=(1, 2),
            done_chores=tuple(c for c in range(18) if c not in (0, 5, 8, 1, 2))[:8],
        )
        # Ready tool idx 4 = TOOL_39 (Snack Summons)
        safe_events = tuple(10 + i for i in range(18) if 10 + i != TIME_FLIES_EVENT_CARD)
        s = _place_tools_and_events(
            s,
            ready_tools=(4,),
            clock_shields=(),
            event_deck=safe_events,
            event_discard=(TIME_FLIES_EVENT_CARD,),
        )
        s = clone_state(
            s,
            rooms_mask=mask,
            clock_flipped_count=len(s.clock_row) - 2,
            helper_pos=(8, 3, 0, 7),  # Nael alone in Blocked slot 3; Abba@8, Mommy@0, Mekimi@7
            active_helper=HELPER_NAEL,
            turn_in_round=2,
            actions_remaining=2,
            phase="TURN",
        )
        assert_72_cards(s)
        plan = self.planner.choose_turn_plan(to_observable(s))
        self.assertTrue(
            any(st[0] == "SNACK" for st in plan) and ("TIDY",) in plan,
            f"Nael MUST play SnackSummons + Unblock [3] to drop Blocked rooms from 3->2 before EOR Tax, got {plan}",
        )

    def test_iq_13_zone_lockout_multi_zone_tc_no_stall(self) -> None:
        """IQ Puzzle 13 (Forecast Zone-Lockout Multi-Zone TC Ordering): Under zone_blocked_lockout=True with Nael+Mekimi already staged for a Downstairs TC and Kitchen locked by Blocked slot 0, Abba MUST walk to slot 0 and unblock Kitchen instead of stalling."""
        rs = V3_OFFICIAL_STANDARD.with_overrides(
            zone_blocked_lockout=True,
            telegraphed_next_event=True,
        )
        base = _make_controlled_board(self.layout_rooms, ruleset=rs)
        mask = set_room_state(0, 0, ROOM_BLOCKED)  # Kitchen slot 0 Blocked -> locks Kitchen!
        # Row has Kitchen TC (0) and Downstairs TC (5 = CHORE_28) + Upstairs TC (8 = CHORE_30)
        s = _place_chores(
            base,
            chore_row=(0, 5, 8),
            chore_deck=(1, 2, 3),
            done_chores=tuple(c for c in range(18) if c not in (0, 5, 8, 1, 2, 3))[:7],
        )
        # Next face-up event is a Table Slow-Down (harmless to Kitchen/Downstairs)
        table_slow_first = (18,) + tuple(10 + i for i in range(18) if 10 + i != 18)
        s = _place_tools_and_events(s, ready_tools=(), clock_shields=(), event_deck=table_slow_first)
        s = clone_state(
            s,
            rooms_mask=mask,
            clock_flipped_count=len(s.clock_row) - 3,
            helper_pos=(1, 4, 8, 4),  # Abba@1 adj to Blocked [0]; Nael+Mekimi staged at Clear Downstairs [4]
            active_helper=HELPER_ABBA,
            turn_in_round=1,
            actions_remaining=2,
            phase="TURN",
        )
        assert_72_cards(s)
        plan = self.planner.choose_turn_plan(to_observable(s))
        self.assertEqual(
            plan[:2],
            (("MOVE", 0), ("TIDY",)),
            f"Abba MUST walk to Blocked Kitchen slot 0 and unblock immediately, got {plan}",
        )

    def test_iq_14_friday_crunch_2event_aviel_survival(self) -> None:
        """IQ Puzzle 14 (Friday Crunch 2-Event Aviel Survival): On Turn 4 under Crunch (<=2) + Blocked Tax (>=3) with 2 Clock left, 0 Shields, 2 Blocked rooms, and BOTH Ice Coffee & Cousin Aviel ready, Mekimi MUST play Cousin Aviel (not Ice Coffee alone) to survive 2-Event Clear->Blocked Blocked-Tax death."""
        rs = V3_OFFICIAL_STANDARD.with_overrides(
            event_draw_on_clock_remaining=2,
            end_of_round_blocked_tax_threshold=3,
        )
        base = _make_controlled_board(self.layout_rooms, ruleset=rs)
        # 2 Blocked rooms (slots 0, 3) + 2 Cluttered rooms (slots 1, 5); 2 missions left (cannot win this turn)
        mask = 0
        for sb in (0, 3):
            mask = set_room_state(mask, sb, ROOM_BLOCKED)
        for sc in (1, 5):
            mask = set_room_state(mask, sc, ROOM_CLUTTERED)
        s = _place_chores(
            base,
            chore_row=(0, 8),  # Kitchen TC + Upstairs TC
            chore_deck=(),
            done_chores=tuple(c for c in range(18) if c not in (0, 8))[:11],
        )
        # No Time Flies left; remaining Event Deck is 100% Slow-Downs (so 2 draws have real 2-hit Clear->Blocked risk!)
        safe_slows = tuple(10 + i for i in range(18) if 10 + i != TIME_FLIES_EVENT_CARD)
        s = _place_tools_and_events(
            s,
            ready_tools=(0, 1, 7),  # 2 Ice Coffees + 1 Cousin Aviel!
            clock_shields=(),
            event_deck=safe_slows,
            event_discard=(TIME_FLIES_EVENT_CARD,),
        )
        s = clone_state(
            s,
            rooms_mask=mask,
            clock_flipped_count=len(s.clock_row) - 2,  # 2 Clock cards left -> Friday Crunch ACTIVE!
            helper_pos=(2, 8, 7, 8),  # Mekimi at Clear Table [8] with 2 AP
            active_helper=HELPER_MEKIMI,
            turn_in_round=4,
            actions_remaining=2,
            phase="TURN",
        )
        assert_72_cards(s)
        obs = to_observable(s)

        smart_plan = self.planner.choose_turn_plan(obs)
        self.assertIn(
            ("AVIEL",),
            smart_plan,
            f"SmartCoopPlanner MUST play Cousin Aviel on Turn-4 Friday Crunch w/ 2 Blocked rooms, got {smart_plan}",
        )

        ismcts_plan = DeepISMCTSPlanner(
            seed=1414,
            halving_schedule=((6, 3), (2, 4)),
        ).choose_turn_plan(obs)
        self.assertIn(
            ("AVIEL",),
            ismcts_plan,
            f"DeepISMCTSPlanner MUST play Cousin Aviel on Turn-4 Friday Crunch w/ 2 Blocked rooms, got {ismcts_plan}",
        )

    def test_iq_15_observable_exact_2turn_and_3turn_forced_win_endgame(self) -> None:
        """IQ Puzzle 15 (Observable-Only Forced-Win Endgame Solver): Detects mathematically 100% event-proof 2-turn forced win AND 3-turn cooperative win witness strictly from ObservableState."""
        from sim.solver import _find_observable_endgame_plans

        base = _make_controlled_board(self.layout_rooms)
        # 15a: 2-turn 100% event-proof forced win!
        # Only 1 mission left: CHORE_17 (idx 10: Kitchen -> Table), carried by Mommy at Clear Downstairs [0]!
        # Event deck contains ONLY Downstairs & Upstairs Slow-Downs (cannot clutter/block Table [4,7,8] or kill clock!).
        # Turn 3 (Mommy, AP=1): Move to [3] (dist 2 from Mekimi? No — let Mommy at [0] hand off to Mekimi at [0] OR
        # Mommy walks [0]->[1] (Kitchen) while Mekimi is at [1] and gives CHORE_17 to Mekimi so Mekimi crawls to Clear Table [4] and delivers on Turn 4 under 100% of events!)
        s_2t = _place_chores(
            base,
            chore_row=(),
            chore_deck=(),
            carried_errands=((), (), (10,), ()),  # Mommy carries Kitchen->Table
            done_chores=tuple(c for c in range(18) if c != 10)[:12],
        )
        # Event deck has ONLY Downstairs slowdowns (13, 14, 15, 16) -> 0% chance to block Table [4,7,8] or flip Clock!
        s_2t = _place_tools_and_events(
            s_2t,
            ready_tools=(),
            event_deck=(13, 14, 15, 16),
            event_discard=tuple(10 + i for i in range(18) if (10 + i) not in (13, 14, 15, 16)),
        )
        s_2t = clone_state(
            s_2t,
            rooms_mask=0,
            clock_flipped_count=len(s_2t.clock_row) - 1,  # Final round!
            helper_pos=(6, 5, 0, 1),  # Mommy@0 (adj to Mekimi@1), Mekimi@1 (can Turbo Crawl to Table [4] + Deliver!)
            active_helper=HELPER_MOMMY,
            turn_in_round=3,
            actions_remaining=1,  # Mommy has only 1 AP (cannot reach Table [4] herself — MUST walk [1] + GIVE to Mekimi!)
            mommy_free_errand_used=True,
            phase="TURN",
        )
        assert_72_cards(s_2t)
        obs_2t = to_observable(s_2t)
        ranked_2t = self.planner.rank_candidates(obs_2t)
        forced_steps, _ = _find_observable_endgame_plans(obs_2t, ranked_2t)
        self.assertIsNotNone(forced_steps, "Expected exact 100% event-proof 2-turn forced win to be detected!")
        assert forced_steps is not None
        self.assertIn(("MOVE", 1), forced_steps)
        self.assertIn(("GIVE", 10, HELPER_MEKIMI), forced_steps)

        # DeepISMCTSPlanner must return the exact forced win immediately!
        plan_2t = DeepISMCTSPlanner(seed=1515, halving_schedule=((4, 1), (2, 1))).choose_turn_plan(obs_2t)
        self.assertIn(("GIVE", 10, HELPER_MEKIMI), plan_2t)

        # 15b: 3-turn cooperative endgame witness (Turn 2 Nael -> Turn 3 Mommy -> Turn 4 Mekimi)
        # 2 missions left: Kitchen TC (0) + Upstairs TC (8). Turn 2 Nael at [0], Abba at [2](Kitchen), Mommy at [4], Mekimi at [8].
        s_3t = _place_chores(
            base,
            chore_row=(0, 8),
            chore_deck=(),
            done_chores=tuple(c for c in range(18) if c not in (0, 8))[:11],
        )
        s_3t = _place_tools_and_events(s_3t, ready_tools=(), event_deck=tuple(10 + i for i in range(18)))
        s_3t = clone_state(
            s_3t,
            rooms_mask=0,
            clock_flipped_count=len(s_3t.clock_row) - 1,
            helper_pos=(2, 1, 4, 8),  # Abba@2(K), Nael@1 (1 step to 2 + TC!), Mommy@4 (1 step to Upstairs [5]!), Mekimi@8
            active_helper=HELPER_NAEL,
            turn_in_round=2,
            actions_remaining=2,
            phase="TURN",
        )
        assert_72_cards(s_3t)
        obs_3t = to_observable(s_3t)
        ranked_3t = self.planner.rank_candidates(obs_3t)
        _, witnesses_3t = _find_observable_endgame_plans(obs_3t, ranked_3t)
        self.assertTrue(
            len(witnesses_3t) >= 1,
            "Expected 3-turn cooperative endgame witness to be discovered from ObservableState!",
        )


class TestZeroCheatingAndDeterminization(unittest.TestCase):
    def test_hidden_deck_permutation_zero_cheating_across_10_snapshots(self) -> None:
        """Permuting hidden eventDeck, boxedTools, and choreDeck MUST produce identical SmartCoopPlanner AND DeepISMCTSPlanner decisions."""
        planner = SmartCoopPlanner()
        casual = CasualPolicy()
        rng = random.Random(2026)

        snapshots: list[GameState] = []
        # Collect 10 diverse mid-game TURN snapshots (Beg/Std/Hard, pre-reshuffle, telegraphed)
        configs = [
            ("BEGINNER", 1, None),
            ("STANDARD", 2, None),
            ("STANDARD", 3, None),
            ("STANDARD", 4, None),
            ("HARD", 5, None),
            ("HARD", 6, None),
            ("STANDARD", 7, V3_OFFICIAL_STANDARD.with_overrides(telegraphed_next_event=True)),
            ("STANDARD", 8, V3_OFFICIAL_STANDARD.with_overrides(zone_blocked_lockout=True, zone_overflow_rule="CLOCK_FLIP")),
            ("STANDARD", 9, V3_OFFICIAL_STANDARD.with_overrides(max_blocked_meltdown=3, priority_leftmost_mission="EOR_CLOCK_FLIP")),
            ("STANDARD", 10, V3_OFFICIAL_STANDARD.with_overrides(max_aviel_in_play=2, event_draw_on_clock_remaining=3)),
        ]
        for idx, (diff, seed, rs) in enumerate(configs):
            st = create_initial_game_state(diff, seed=seed, ruleset=rs)
            # Advance 2..7 half-turns to get authentic mid-game snapshots
            target_turns = 2 + (idx % 6)
            while st.phase not in ("WON", "LOST") and st.total_turns < target_turns:
                if st.phase == "TURN":
                    step = casual.choose_turn_plan(to_observable(st))[0]
                    from sim.solver import apply_plan_step
                    st = apply_plan_step(st, step)
                elif st.phase == "EVENT_READY":
                    st = apply_event_flip(st)
                elif st.phase == "EVENT_RESOLVED":
                    st = apply_advance_turn(st)
            if st.phase == "TURN":
                snapshots.append(st)

        self.assertEqual(len(snapshots), 10)

        for snap_i, st in enumerate(snapshots):
            obs_base = to_observable(st)
            plan_base = planner.choose_turn_plan(obs_base)
            ismcts_base = DeepISMCTSPlanner(
                seed=500 + snap_i,
                halving_schedule=((4, 1), (2, 2)),
            ).choose_turn_plan(obs_base)

            for perm_i in range(5):
                # 1. Permute hidden chore_deck U boxed_chores
                hidden_c = list(st.chore_deck) + list(st.boxed_chores)
                rng.shuffle(hidden_c)
                n_cd = len(st.chore_deck)

                # 2. Permute hidden event_deck (pinning index 0 if telegraphed) + swap unrevealed tools w/ boxed_tools!
                tele = st.ruleset.telegraphed_next_event and len(st.event_deck) > 0
                pinned = (st.event_deck[0],) if tele else ()
                rest_ev = list(st.event_deck[1:] if tele else st.event_deck)

                if st.reshuffle_count == 0:
                    ev_slows = [c for c in rest_ev if c >= 10]
                    ev_tools = [c for c in rest_ev if c < 10]
                    # Only swap unrevealed active-pool boxed tools (not spent shields or pre-boxed Aviels!)
                    pre_boxed_aviels = set(range(7 + st.ruleset.max_aviel_in_play, 10))
                    swappable_boxed = [
                        t
                        for t in st.boxed_tools
                        if t not in pre_boxed_aviels and not (st.ever_revealed_tool_mask & (1 << t))
                    ]
                    fixed_boxed = [t for t in st.boxed_tools if t not in swappable_boxed]
                    tool_pool = ev_tools + swappable_boxed
                    rng.shuffle(tool_pool)
                    new_ev_tools = tool_pool[: len(ev_tools)]
                    new_boxed_tools = tuple(tool_pool[len(ev_tools) :] + fixed_boxed)
                    new_rest_ev = ev_slows + new_ev_tools
                    rng.shuffle(new_rest_ev)
                    new_event_deck = pinned + tuple(new_rest_ev)
                else:
                    rng.shuffle(rest_ev)
                    new_event_deck = pinned + tuple(rest_ev)
                    new_boxed_tools = st.boxed_tools

                st_perm = clone_state(
                    st,
                    chore_deck=tuple(hidden_c[:n_cd]),
                    boxed_chores=tuple(hidden_c[n_cd:]),
                    event_deck=new_event_deck,
                    boxed_tools=new_boxed_tools,
                )
                assert_72_cards(st_perm)
                obs_perm = to_observable(st_perm)
                self.assertEqual(
                    obs_base,
                    obs_perm,
                    f"ObservableState leaked hidden cards on snapshot {snap_i} perm {perm_i}!",
                )
                plan_perm = planner.choose_turn_plan(obs_perm)
                self.assertEqual(
                    plan_base,
                    plan_perm,
                    f"SmartCoopPlanner diverged under hidden permutation on snapshot {snap_i} perm {perm_i}!",
                )
                if perm_i < 2:
                    ismcts_perm = DeepISMCTSPlanner(
                        seed=500 + snap_i,
                        halving_schedule=((4, 1), (2, 2)),
                    ).choose_turn_plan(obs_perm)
                    self.assertEqual(
                        ismcts_base,
                        ismcts_perm,
                        f"DeepISMCTSPlanner diverged under hidden permutation on snapshot {snap_i} perm {perm_i}!",
                    )

    def test_master_ismcts_zero_cheating_crunch_and_endgame(self) -> None:
        """Multi-ply DeepISMCTSPlanner (max_tree_depth=4 + Endgame Solver) is 100% invariant to hidden deck permutations on Crunch+Tax and Forecast+Lockout states."""
        from sim.rulesets import get_ruleset
        from sim.solver import apply_plan_step

        rng = random.Random(2027)
        casual = CasualPolicy()
        for idx, rs_name in enumerate(("crunch_balagan_tax_printed", "forecast_zone_lockout_v2")):
            rs = get_ruleset(rs_name, "STANDARD")
            st = create_initial_game_state("STANDARD", seed=11 + idx, ruleset=rs)
            while st.phase not in ("WON", "LOST") and st.total_turns < 5:
                if st.phase == "TURN":
                    st = apply_plan_step(st, casual.choose_turn_plan(to_observable(st))[0])
                elif st.phase == "EVENT_READY":
                    st = apply_event_flip(st)
                elif st.phase == "EVENT_RESOLVED":
                    st = apply_advance_turn(st)
            if st.phase != "TURN":
                continue
            obs_base = to_observable(st)
            plan_base = DeepISMCTSPlanner(
                seed=888 + idx,
                halving_schedule=((4, 2), (2, 3)),
                max_tree_depth=4,
            ).choose_turn_plan(obs_base)

            for perm_i in range(3):
                hidden_c = list(st.chore_deck) + list(st.boxed_chores)
                rng.shuffle(hidden_c)
                n_cd = len(st.chore_deck)
                tele = st.ruleset.telegraphed_next_event and len(st.event_deck) > 0
                pinned = (st.event_deck[0],) if tele else ()
                rest_ev = list(st.event_deck[1:] if tele else st.event_deck)
                rng.shuffle(rest_ev)
                st_perm = clone_state(
                    st,
                    chore_deck=tuple(hidden_c[:n_cd]),
                    boxed_chores=tuple(hidden_c[n_cd:]),
                    event_deck=pinned + tuple(rest_ev),
                )
                assert_72_cards(st_perm)
                obs_perm = to_observable(st_perm)
                self.assertEqual(obs_base, obs_perm)
                plan_perm = DeepISMCTSPlanner(
                    seed=888 + idx,
                    halving_schedule=((4, 2), (2, 3)),
                    max_tree_depth=4,
                ).choose_turn_plan(obs_perm)
                self.assertEqual(
                    plan_base,
                    plan_perm,
                    f"Master DeepISMCTS diverged on {rs_name} perm {perm_i}!",
                )

    def test_sample_determinization_conserves_72_cards_and_observable_state(self) -> None:
        rng = random.Random(777)
        for rs in (
            V3_OFFICIAL_STANDARD,
            V3_OFFICIAL_STANDARD.with_overrides(telegraphed_next_event=True, max_aviel_in_play=2),
        ):
            st = create_initial_game_state("STANDARD", seed=33, ruleset=rs)
            obs = to_observable(st)
            for _ in range(10):
                det = sample_determinization(obs, rng)
                assert_72_cards(det)
                obs_det = to_observable(det)
                self.assertEqual(obs_det.rooms_mask, obs.rooms_mask)
                self.assertEqual(obs_det.chore_row, obs.chore_row)
                self.assertEqual(obs_det.chore_deck_count, obs.chore_deck_count)
                self.assertEqual(obs_det.event_deck_count, obs.event_deck_count)
                self.assertEqual(obs_det.unknown_tool_count_in_deck, obs.unknown_tool_count_in_deck)
                self.assertEqual(obs_det.remaining_slowdown_counts, obs.remaining_slowdown_counts)
                self.assertEqual(obs_det.top_event_card, obs.top_event_card)

    def test_deep_ismcts_planner_smoke(self) -> None:
        st = create_initial_game_state("STANDARD", seed=42)
        obs = to_observable(st)
        ismcts = DeepISMCTSPlanner(seed=42, halving_schedule=((8, 1), (3, 2)))
        plan = ismcts.choose_turn_plan(obs)
        self.assertTrue(len(plan) >= 1)


if __name__ == "__main__":
    unittest.main()
