"""Comprehensive unit tests for sim/cards.py, sim/rulesets.py, sim/engine.py, and sim/play_cli.py."""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

from sim.cards import (
    CHORE_DECK,
    CLOCK_DECK,
    DIFFICULTY_CONFIGS,
    EVENT_CARD_ID,
    EVENT_CARD_TYPE,
    EVT_DOUBLE_KITCHEN_DOWNSTAIRS,
    EVT_SLOW_DOWNSTAIRS,
    EVT_SLOW_KITCHEN,
    EVT_SLOW_TABLE,
    EVT_SLOW_UPSTAIRS,
    EVT_TIME_FLIES,
    EVT_TOOL_EARLY_PREP,
    EVT_TOOL_ICE_COFFEE,
    EVT_TOOL_SNACK_SUMMONS,
    HELPER_ABBA,
    HELPER_DEFS,
    HELPER_MEKIMI,
    HELPER_MOMMY,
    HELPER_NAEL,
    ROOM_BLOCKED,
    ROOM_CLEAR,
    ROOM_CLUTTERED,
    ROOM_DECK,
    SEAT_ORDER,
    SLOW_DOWN_DECK,
    TIME_FLIES_EVENT_CARD,
    TIME_FLIES_SLOW_IDX,
    TOOL_DECK,
    TOOL_EARLY_PREP,
    TOOL_ICE_COFFEE,
    TOOL_KIND_BY_IDX,
    TOOL_SNACK_SUMMONS,
    ZONE_DOWNSTAIRS,
    ZONE_KITCHEN,
    ZONE_TABLE,
    ZONE_UPSTAIRS,
)
from sim.engine import (
    FastState,
    GameState,
    apply_action,
    apply_advance_turn,
    apply_end_turn_actions,
    apply_event_flip,
    apply_ice_coffee,
    apply_move,
    apply_snack_summons,
    apply_substep_choice,
    assert_72_cards,
    clone_state,
    count_all_physical_cards,
    count_blocked_rooms,
    create_initial_game_state,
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
    fast_from_observable,
    fast_from_state,
    fast_legal_moves,
    get_action_evaluation,
    get_legal_moves,
    get_room_state,
    mulberry32,
    set_room_state,
    shuffle_with_rng,
    to_observable,
)
from sim.rulesets import (
    CoreHouseRules,
    DifficultySetup,
    RuleSet,
    RuleSetFamily,
    V3_OFFICIAL_BEGINNER,
    V3_OFFICIAL_HARD,
    V3_OFFICIAL_STANDARD,
    get_ruleset,
)

REPO_ROOT = Path(__file__).resolve().parent.parent.parent


class TestCardsAndRulesets(unittest.TestCase):
    def test_72_card_definitions_exact(self) -> None:
        self.assertEqual(len(HELPER_DEFS), 4)
        self.assertEqual(len(ROOM_DECK), 12)
        self.assertEqual(len(CHORE_DECK), 18)
        self.assertEqual(len(TOOL_DECK), 10)
        self.assertEqual(len(SLOW_DOWN_DECK), 18)
        self.assertEqual(len(CLOCK_DECK), 10)
        self.assertEqual(sum(1 for c in CHORE_DECK if c.type_id == "TEAM_CHORE"), 10)
        self.assertEqual(sum(1 for c in CHORE_DECK if c.type_id == "ERRAND"), 8)
        self.assertEqual(sum(1 for t in TOOL_DECK if t.kind == TOOL_ICE_COFFEE), 4)
        self.assertEqual(sum(1 for t in TOOL_DECK if t.kind == TOOL_SNACK_SUMMONS), 3)
        self.assertEqual(sum(1 for t in TOOL_DECK if t.kind == TOOL_EARLY_PREP), 3)
        self.assertTrue(CLOCK_DECK[-1].is_shabbat_begins)
        self.assertEqual(sum(1 for c in CLOCK_DECK if c.is_shabbat_begins), 1)

    def test_v3_official_matches_difficulty_configs(self) -> None:
        for diff, rs in (
            ("BEGINNER", V3_OFFICIAL_BEGINNER),
            ("STANDARD", V3_OFFICIAL_STANDARD),
            ("HARD", V3_OFFICIAL_HARD),
        ):
            cfg = DIFFICULTY_CONFIGS[diff]
            self.assertEqual(rs.total_chores, cfg.total_chores)
            self.assertEqual(rs.clock_length, cfg.clock_length)
            self.assertEqual(rs.chore_row_target, cfg.chore_row_target)
            self.assertEqual(rs.starting_clutter_slots, cfg.starting_clutter_slots)
            self.assertEqual(rs.box_time_flies, cfg.box_time_flies)
            self.assertEqual(rs.starting_toolbox_count, 2)
            self.assertEqual(rs.event_deck_tool_count, 4)
            self.assertEqual(rs.max_aviel_in_play, 3)
            self.assertEqual(get_ruleset("v3_official", diff), rs)

    def test_ruleset_roundtrip_and_family(self) -> None:
        core = CoreHouseRules(
            name="test_family",
            summary_bullets=("Rule A", "Rule B"),
            friction_tier="TIER_0_5",
            card_divergence_note="Zone lockout overlay",
            zone_blocked_lockout=True,
            telegraphed_next_event=True,
            priority_leftmost_mission="EOR_CLOCK_FLIP",
        )
        fam = RuleSetFamily(
            core=core,
            beginner=DifficultySetup(10, 7, (4,), box_time_flies=True),
            standard=DifficultySetup(13, 6, (1, 7), starting_blocked_slots=(4,)),
            hard=DifficultySetup(15, 6, (1, 7), starting_blocked_slots=(4,)),
        )
        rs_std = fam.for_difficulty("STANDARD")
        self.assertEqual(rs_std.tier_friction_score, 0.5)
        self.assertEqual(RuleSet.from_dict(rs_std.to_dict()), rs_std)
        self.assertEqual(fam.for_difficulty("BEGINNER").zone_blocked_lockout, True)
        self.assertEqual(fam.for_difficulty("BEGINNER").total_chores, 10)
        with self.assertRaises(ValueError):
            rs_std.with_overrides(max_aviel_in_play=1, starting_toolbox_count=4, event_deck_tool_count=5)


class TestOfficialV3Mechanics(unittest.TestCase):
    def test_setup_invariants_and_missing_zone_swap(self) -> None:
        for diff in ("BEGINNER", "STANDARD", "HARD"):
            for seed in range(1, 15):
                s = create_initial_game_state(difficulty=diff, seed=seed, track_log=True)
                assert_72_cards(s)
                self.assertEqual(len(set(s.room_zones)), 4)
                self.assertEqual(s.phase, "TURN")
                self.assertEqual(s.active_helper, HELPER_ABBA)
                self.assertEqual(s.actions_remaining, 2)
                self.assertEqual(len(s.ready_tools), 2)
                self.assertEqual(len(s.boxed_tools), 4)
                self.assertEqual(sum(1 for c in s.event_deck if c < 10), 4)
        # Seed 61 triggers missing-zone bottom-right swap in setup.ts
        s61 = create_initial_game_state(difficulty="STANDARD", seed=61)
        assert_72_cards(s61)
        self.assertEqual(len(set(s61.room_zones)), 4)

    def test_movement_and_mekimi_turbo_crawl(self) -> None:
        base = create_initial_game_state("STANDARD", seed=42)
        mask = set_room_state(0, 1, ROOM_BLOCKED)
        s = clone_state(base, rooms_mask=mask, helper_pos=(0, 1, 1, 1), active_helper=HELPER_ABBA)
        moves = get_legal_moves(s)
        self.assertEqual([m.target_slot for m in moves], [3, 1])  # Exact TS ortho order: down, right
        crowded = apply_move(s, 1)
        self.assertEqual(crowded.helper_pos[HELPER_ABBA], 1)
        self.assertEqual(crowded.actions_remaining, 1)

        ms = clone_state(s, active_helper=HELPER_MEKIMI)
        mm = get_legal_moves(ms)
        self.assertEqual(len(mm), 8)
        self.assertEqual(next(m for m in mm if m.target_slot == 0).kind, "WALK")
        self.assertEqual(next(m for m in mm if m.target_slot == 8).kind, "TURBO_CRAWL")

    def test_abba_solo_cleanup_and_clutter_guard_with_double_trouble(self) -> None:
        base = create_initial_game_state("STANDARD", seed=7)
        # Solo Cleanup
        s_blk = clone_state(
            base,
            rooms_mask=set_room_state(0, 0, ROOM_BLOCKED),
            helper_pos=(0, 2, 8, 6),
            active_helper=HELPER_ABBA,
        )
        self.assertTrue(any(a.id == "TIDY_BLOCKED" for a in get_action_evaluation(s_blk).legal))
        s_clr = apply_action(s_blk, "TIDY_BLOCKED")
        self.assertEqual(get_room_state(s_clr.rooms_mask, 0), ROOM_CLEAR)

        # Nael alone cannot unblock
        s_nael = clone_state(s_blk, helper_pos=(2, 0, 8, 6), active_helper=HELPER_NAEL)
        self.assertFalse(any(a.id == "TIDY_BLOCKED" for a in get_action_evaluation(s_nael).legal))

        # Double Trouble (Kitchen + Downstairs) with Abba guarding Cluttered Kitchen
        k_slot = base.layout.zone_slots[ZONE_KITCHEN][0]
        d_slot = base.layout.zone_slots[ZONE_DOWNSTAIRS][0]
        mask = set_room_state(0, k_slot, ROOM_CLUTTERED)
        # Put SLOW_60 (idx 15 -> event card 25) on top of event_deck
        dt_card = 10 + 15
        other_ev = tuple(c for c in base.event_deck if c != dt_card)
        s_dt = clone_state(
            base,
            rooms_mask=mask,
            helper_pos=(k_slot, 2, 8, 6),
            phase="EVENT_READY",
            event_deck=(dt_card,) + other_ev,
        )
        after = apply_event_flip(s_dt)
        self.assertEqual(get_room_state(after.rooms_mask, k_slot), ROOM_CLUTTERED)  # Guarded!
        self.assertEqual(get_room_state(after.rooms_mask, d_slot), ROOM_CLUTTERED)  # 2nd zone resolved!
        assert after.last_event is not None
        self.assertEqual([n.kind for n in after.last_event.notes], ["BARRIER", "CLUTTERED"])
        assert_72_cards(after)

    def test_nael_learning_tower_and_mommy_errand_express(self) -> None:
        base = create_initial_game_state("STANDARD", seed=13)
        z0 = base.room_zones[0]
        team_cid = next(c.idx for c in CHORE_DECK if c.type_id == "TEAM_CHORE" and c.zone == z0)
        # Move team_cid into chore_row while conserving 72 cards
        all_other_row = [c for c in base.chore_row if c != team_cid]
        all_deck = [c for c in base.chore_deck if c != team_cid]
        all_boxed = [c for c in base.boxed_chores if c != team_cid]
        if team_cid in base.chore_row:
            new_row = (team_cid,) + tuple(all_other_row)
            new_deck = tuple(all_deck)
            new_boxed = tuple(all_boxed)
        elif team_cid in base.chore_deck:
            displaced = all_other_row.pop()
            new_row = (team_cid,) + tuple(all_other_row)
            new_deck = tuple(all_deck) + (displaced,)
            new_boxed = tuple(all_boxed)
        else:
            displaced = all_other_row.pop()
            new_row = (team_cid,) + tuple(all_other_row)
            new_deck = tuple(all_deck)
            new_boxed = tuple(all_boxed) + (displaced,)

        s = clone_state(
            base,
            rooms_mask=set_room_state(0, 0, ROOM_CLUTTERED),
            chore_row=new_row,
            chore_deck=new_deck,
            boxed_chores=new_boxed,
            helper_pos=(8, 0, 0, 6),  # Nael & Mommy share Cluttered slot 0
            active_helper=HELPER_MOMMY,
        )
        assert_72_cards(s)
        ev = get_action_evaluation(s)
        self.assertTrue(any(a.id == f"TEAM_{CHORE_DECK[team_cid].id}" for a in ev.legal))
        s2 = apply_action(s, f"TEAM_{CHORE_DECK[team_cid].id}")
        self.assertIn(team_cid, s2.done_chores)
        assert_72_cards(s2)

        # Mommy 0-AP Free Deliver stays in TURN then advances after using it
        err_cid = 10  # CHORE_17: KITCHEN -> TABLE
        t_slot = base.layout.zone_slots[ZONE_TABLE][0]
        # Construct conserved state with Mommy carrying err_cid at 0 AP
        other_chores = [c for c in range(18) if c != err_cid]
        s_mom = clone_state(
            base,
            rooms_mask=set_room_state(0, t_slot, ROOM_CLUTTERED),
            chore_row=tuple(other_chores[:4]),
            chore_deck=tuple(other_chores[4:12]),
            done_chores=(),
            boxed_chores=tuple(other_chores[12:]),
            helper_pos=(0, 2, t_slot, 6),
            carried_errands=((), (), (err_cid,), ()),
            active_helper=HELPER_MOMMY,
            actions_remaining=0,
            mommy_free_errand_used=False,
            phase="TURN",
        )
        assert_72_cards(s_mom)
        ev_m = get_action_evaluation(s_mom)
        self.assertTrue(any(a.id == "DELIVER_CHORE_17" and a.is_free for a in ev_m.legal))
        after_m = apply_action(s_mom, "DELIVER_CHORE_17")
        self.assertEqual(after_m.phase, "EVENT_READY")
        self.assertTrue(after_m.mommy_free_errand_used)
        self.assertIn(err_cid, after_m.done_chores)
        assert_72_cards(after_m)

    def test_tools_substeps_handoff_time_flies_and_reshuffle(self) -> None:
        base = create_initial_game_state("STANDARD", seed=30)
        # Ice Coffee 2 rooms via atomic wrapper -> Event Discard
        ic_tid = 0  # TOOL_35
        ss_tid = 4  # TOOL_39
        av_tid = 7  # TOOL_42
        other_tools = [t for t in range(10) if t not in (ic_tid, ss_tid, av_tid)]
        mask = set_room_state(set_room_state(0, 1, ROOM_CLUTTERED), 7, ROOM_CLUTTERED)
        s = clone_state(
            base,
            rooms_mask=mask,
            ready_tools=(ic_tid, ss_tid, av_tid),
            boxed_tools=tuple(other_tools[:3]),
            clock_shields=(),
            event_deck=tuple(other_tools[3:]) + tuple(10 + i for i in range(18)),
            event_discard=(),
            boxed_slow_downs=(),
            actions_remaining=2,
        )
        assert_72_cards(s)
        s1 = apply_ice_coffee(s, (1, 7))
        self.assertEqual(get_room_state(s1.rooms_mask, 1), ROOM_CLEAR)
        self.assertEqual(get_room_state(s1.rooms_mask, 7), ROOM_CLEAR)
        self.assertIn(ic_tid, s1.event_discard)
        self.assertEqual(s1.actions_remaining, 1)
        assert_72_cards(s1)

        # Snack Summons pulls Mekimi into Abba's slot
        s2 = apply_snack_summons(s1, HELPER_MEKIMI)
        self.assertEqual(s2.helper_pos[HELPER_MEKIMI], s2.helper_pos[HELPER_ABBA])
        self.assertIn(ss_tid, s2.event_discard)
        self.assertEqual(s2.phase, "EVENT_READY")
        assert_72_cards(s2)

        # Reshuffle exact PRNG check when event_deck empty
        s_empty = clone_state(
            s2,
            event_deck=(),
            event_discard=s2.event_deck + s2.event_discard,
            phase="EVENT_READY",
        )
        assert_72_cards(s_empty)
        expected_rng = mulberry32(s_empty.seed + s_empty.total_turns * 7919 + s_empty.round_num * 131)
        expected_deck = shuffle_with_rng(s_empty.event_discard, expected_rng)
        s_reshuf = apply_event_flip(s_empty)
        assert s_reshuf.last_event is not None
        self.assertTrue(s_reshuf.last_event.reshuffled_discard)
        self.assertEqual(s_reshuf.last_event.drawn_card, expected_deck[0])
        self.assertEqual(s_reshuf.reshuffle_count, 1)
        assert_72_cards(s_reshuf)

        # Time Flies blocked by Aviel shield vs unshielded Shabbat Begins loss
        s_tf = clone_state(
            s,
            ready_tools=(ic_tid, ss_tid),
            clock_shields=(av_tid,),
            event_deck=(TIME_FLIES_EVENT_CARD,) + tuple(c for c in s.event_deck if c != TIME_FLIES_EVENT_CARD),
            phase="EVENT_READY",
        )
        assert_72_cards(s_tf)
        after_tf_shield = apply_event_flip(s_tf)
        self.assertEqual(after_tf_shield.clock_flipped_count, 0)
        self.assertEqual(len(after_tf_shield.clock_shields), 0)
        self.assertIn(av_tid, after_tf_shield.boxed_tools)
        self.assertIn(TIME_FLIES_SLOW_IDX, after_tf_shield.boxed_slow_downs)
        assert_72_cards(after_tf_shield)

        # Unshielded Time Flies on last Clock card -> instant LOST, Kitchen skipped
        s_tf_loss = clone_state(
            s,
            rooms_mask=0,
            clock_flipped_count=len(s.clock_row) - 1,
            clock_shields=(),
            event_deck=(TIME_FLIES_EVENT_CARD,) + tuple(c for c in s.event_deck if c != TIME_FLIES_EVENT_CARD),
            phase="EVENT_READY",
        )
        after_loss = apply_event_flip(s_tf_loss)
        self.assertEqual(after_loss.phase, "LOST")
        self.assertEqual(after_loss.rooms_mask, 0)  # Kitchen hit skipped!
        assert_72_cards(after_loss)

    def test_json_roundtrip_state_serialization(self) -> None:
        s = create_initial_game_state("STANDARD", seed=77, track_log=True)
        s = apply_move(s, 1)
        s = apply_action(s, "TIDY_CLUTTERED")
        s = apply_event_flip(s)
        raw = json.dumps(s.to_dict())
        restored = GameState.from_dict(json.loads(raw))
        self.assertEqual(restored.rooms_mask, s.rooms_mask)
        self.assertEqual(restored.helper_pos, s.helper_pos)
        self.assertEqual(restored.event_deck, s.event_deck)
        self.assertEqual(restored.event_discard, s.event_discard)
        self.assertEqual(restored.phase, s.phase)
        assert_72_cards(restored)


class TestHouseRuleTogglesAndConservation(unittest.TestCase):
    def test_zone_blocked_lockout(self) -> None:
        rs = V3_OFFICIAL_STANDARD.with_overrides(zone_blocked_lockout=True)
        base = create_initial_game_state("STANDARD", seed=10, ruleset=rs)
        k_slots = base.layout.zone_slots[ZONE_KITCHEN]
        self.assertGreaterEqual(len(k_slots), 2)
        s0, s1 = k_slots[0], k_slots[1]
        # s0 Clear, s1 Blocked -> Kitchen Zone locked out even in Clear s0!
        mask = set_room_state(0, s1, ROOM_BLOCKED)
        team_k = 0  # CHORE_18 (Kitchen Team Chore)
        other = [c for c in range(18) if c != team_k]
        st = clone_state(
            base,
            rooms_mask=mask,
            chore_row=(team_k,) + tuple(other[:3]),
            chore_deck=tuple(other[3:12]),
            boxed_chores=tuple(other[12:]),
            helper_pos=(s0, s0, 8, 6),
            active_helper=HELPER_ABBA,
        )
        self.assertFalse(any(a.id == "TEAM_CHORE_18" for a in get_action_evaluation(st).legal))
        # Unblock s1 -> Kitchen unlocked!
        st_open = clone_state(st, rooms_mask=0)
        self.assertTrue(any(a.id == "TEAM_CHORE_18" for a in get_action_evaluation(st_open).legal))

    def test_max_blocked_meltdown(self) -> None:
        rs = V3_OFFICIAL_STANDARD.with_overrides(max_blocked_meltdown=2)
        base = create_initial_game_state("STANDARD", seed=10, ruleset=rs)
        k_slot = base.layout.zone_slots[ZONE_KITCHEN][0]
        d_slot = base.layout.zone_slots[ZONE_DOWNSTAIRS][0]
        mask = set_room_state(set_room_state(0, d_slot, ROOM_BLOCKED), k_slot, ROOM_CLUTTERED)
        k_slow = 10 + 0  # SLOW_45 (Kitchen)
        other_ev = tuple(c for c in base.event_deck if c != k_slow)
        st = clone_state(
            base,
            rooms_mask=mask,
            helper_pos=((k_slot + 1) % 9, 2, 8, 6),
            event_deck=(k_slow,) + other_ev,
            phase="EVENT_READY",
        )
        after = apply_event_flip(st)
        self.assertEqual(after.phase, "LOST")
        self.assertIn("Meltdown", after.loss_reason or "")
        assert_72_cards(after)

    def test_zone_overflow_rules_all_modes(self) -> None:
        # 1. CLOCK_FLIP overflow
        rs_cf = V3_OFFICIAL_STANDARD.with_overrides(zone_overflow_rule="CLOCK_FLIP")
        base = create_initial_game_state("STANDARD", seed=10, ruleset=rs_cf)
        mask = 0
        for s in base.layout.zone_slots[ZONE_KITCHEN]:
            mask = set_room_state(mask, s, ROOM_BLOCKED)
        k_slow = 10 + 0
        other_ev = tuple(c for c in base.event_deck if c != k_slow)
        st = clone_state(base, rooms_mask=mask, event_deck=(k_slow,) + other_ev, phase="EVENT_READY")
        after = apply_event_flip(st)
        self.assertEqual(after.clock_flipped_count, 1)
        assert_72_cards(after)

        # 2. NEXT_CLEAR_SCAN overflow
        rs_nc = V3_OFFICIAL_STANDARD.with_overrides(zone_overflow_rule="NEXT_CLEAR_SCAN")
        base_nc = create_initial_game_state("STANDARD", seed=10, ruleset=rs_nc)
        st_nc = clone_state(base_nc, rooms_mask=mask, event_deck=(k_slow,) + other_ev, phase="EVENT_READY")
        first_non_k = next(s for s in range(9) if s not in base_nc.layout.zone_slots[ZONE_KITCHEN])
        after_nc = apply_event_flip(st_nc)
        self.assertEqual(get_room_state(after_nc.rooms_mask, first_non_k), ROOM_CLUTTERED)
        assert_72_cards(after_nc)

        # 3. EXTRA_EVENT overflow (capped at 1 chained overflow!)
        rs_ex = V3_OFFICIAL_STANDARD.with_overrides(zone_overflow_rule="EXTRA_EVENT")
        base_ex = create_initial_game_state("STANDARD", seed=10, ruleset=rs_ex)
        k_slow2 = 10 + 1  # SLOW_46 (Kitchen)
        k_slow3 = 10 + 2  # SLOW_47 (Kitchen)
        rest = tuple(c for c in base_ex.event_deck if c not in (k_slow, k_slow2, k_slow3))
        st_ex = clone_state(
            base_ex,
            rooms_mask=mask,
            event_deck=(k_slow, k_slow2, k_slow3) + rest,
            phase="EVENT_READY",
        )
        after_ex = apply_event_flip(st_ex)
        assert after_ex.last_event is not None
        # Should draw k_slow -> overflow -> k_slow2 -> CAP REACHED (k_slow3 NOT drawn!)
        self.assertEqual(after_ex.last_event.drawn_cards, (k_slow, k_slow2))
        self.assertEqual(after_ex.event_deck[0], k_slow3)
        assert_72_cards(after_ex)

        # 4. EXTRA_EVENT all 9 rooms Blocked -> instant LOST
        all_blk = 0
        for s in range(9):
            all_blk = set_room_state(all_blk, s, ROOM_BLOCKED)
        st_all9 = clone_state(st_ex, rooms_mask=all_blk)
        after_all9 = apply_event_flip(st_all9)
        self.assertEqual(after_all9.phase, "LOST")
        assert_72_cards(after_all9)

    def test_clean_house_to_win_and_carry_limit_and_blocked_stops_movement(self) -> None:
        rs = V3_OFFICIAL_STANDARD.with_overrides(
            clean_house_to_win="NO_BLOCKED",
            errand_carry_limit=1,
            blocked_stops_movement=True,
        )
        base = create_initial_game_state("STANDARD", seed=5, ruleset=rs)
        # Blocked stops movement out of Blocked room, still allows entering Blocked room
        st_blk = clone_state(
            base,
            rooms_mask=set_room_state(0, 1, ROOM_BLOCKED),
            helper_pos=(0, 1, 8, 6),
            active_helper=HELPER_ABBA,
        )
        self.assertIn(1, [m.target_slot for m in get_legal_moves(st_blk)])
        st_trapped = clone_state(st_blk, active_helper=HELPER_NAEL)
        self.assertEqual(get_legal_moves(st_trapped), [])

        # Carry limit = 1 blocks 2nd Pick Up and Give to loaded teammate
        k_slot = base.layout.zone_slots[ZONE_KITCHEN][0]
        err1, err2 = 10, 11  # Both Kitchen -> Table
        other = [c for c in range(18) if c not in (err1, err2)]
        st_carry = clone_state(
            base,
            rooms_mask=0,
            chore_row=(err2,) + tuple(other[:3]),
            chore_deck=tuple(other[3:12]),
            boxed_chores=tuple(other[12:]),
            helper_pos=(k_slot, k_slot, 8, 6),
            carried_errands=((err1,), (other[0],), (), ()),
            # Fix chore_row so other[0] isn't duplicated
        )
        st_carry = clone_state(
            base,
            rooms_mask=0,
            chore_row=(err2,) + tuple(other[1:4]),
            chore_deck=tuple(other[4:12]),
            boxed_chores=tuple(other[12:]),
            helper_pos=(k_slot, k_slot, 8, 6),
            carried_errands=((err1,), (other[0],), (), ()),
            active_helper=HELPER_ABBA,
        )
        assert_72_cards(st_carry)
        legal_ids = [a.id for a in get_action_evaluation(st_carry).legal]
        self.assertNotIn("PICKUP_CHORE_22", legal_ids)
        self.assertNotIn("GIVE_CHORE_17_TO_NAEL", legal_ids)

        # Clean-house win gate: finishing final Mission while 1 room is Blocked does NOT win until Unblocked!
        t_slot = base.layout.zone_slots[ZONE_TABLE][0]
        blk_slot = (t_slot + 1) % 9
        st_clean = clone_state(
            base,
            rooms_mask=set_room_state(0, blk_slot, ROOM_BLOCKED),
            chore_row=(),
            chore_deck=(),
            done_chores=tuple(c for c in range(18) if c != err1)[:12],
            boxed_chores=tuple(c for c in range(18) if c != err1)[12:],
            helper_pos=(t_slot, 2, 8, 6),
            carried_errands=((err1,), (), (), ()),
            active_helper=HELPER_ABBA,
            actions_remaining=2,
        )
        assert_72_cards(st_clean)
        after_del = apply_action(st_clean, "DELIVER_CHORE_17")
        self.assertEqual(after_del.phase, "TURN")  # Still 1 Blocked room!
        st_unblk = clone_state(after_del, helper_pos=(blk_slot, 2, 8, 6), actions_remaining=1)
        won = apply_action(st_unblk, "TIDY_BLOCKED")
        self.assertEqual(won.phase, "WON")
        assert_72_cards(won)

    def test_crunch_mekimi_extra_blocked_tax_reshuffle_and_priority(self) -> None:
        # 1. Friday Crunch (<=2 Clock remaining) -> 2 Events drawn
        rs_cr = V3_OFFICIAL_STANDARD.with_overrides(event_draw_on_clock_remaining=2)
        s = create_initial_game_state("STANDARD", seed=12, ruleset=rs_cr)
        s = clone_state(s, clock_flipped_count=len(s.clock_row) - 2, phase="EVENT_READY")
        ev_top2 = s.event_deck[:2]
        after = apply_event_flip(s)
        assert after.last_event is not None
        self.assertEqual(after.last_event.drawn_cards, ev_top2)
        assert_72_cards(after)

        # 2. Extra event on Mekimi turn
        rs_mk = V3_OFFICIAL_STANDARD.with_overrides(extra_event_on_mekimi_turn=True)
        sm = create_initial_game_state("STANDARD", seed=12, ruleset=rs_mk)
        sm = clone_state(sm, active_helper=HELPER_MEKIMI, turn_in_round=4, phase="EVENT_READY")
        after_m = apply_event_flip(sm)
        assert after_m.last_event is not None
        self.assertEqual(len(after_m.last_event.drawn_cards), 2)
        assert_72_cards(after_m)

        # 3. End-of-round Blocked Tax + Priority Leftmost Mission (EOR_CLOCK_FLIP)
        rs_eor = V3_OFFICIAL_STANDARD.with_overrides(
            end_of_round_blocked_tax_threshold=2,
            priority_leftmost_mission="EOR_CLOCK_FLIP",
        )
        se = create_initial_game_state("STANDARD", seed=15, ruleset=rs_eor)
        self.assertEqual(se.priority_chore_id, se.chore_row[0])
        mask = set_room_state(set_room_state(0, 0, ROOM_BLOCKED), 1, ROOM_BLOCKED)
        se = clone_state(se, rooms_mask=mask, turn_in_round=4, active_helper=HELPER_MEKIMI, phase="EVENT_RESOLVED")
        # EOR should flip 1 normal + 1 Blocked Tax + 1 Priority ignored = 3 Clock flips!
        after_eor = apply_advance_turn(se)
        self.assertEqual(after_eor.clock_flipped_count, 3)
        self.assertEqual(after_eor.round_num, 2)
        self.assertEqual(after_eor.priority_chore_id, after_eor.chore_row[0])
        assert_72_cards(after_eor)

        # If priority_chore_id was cleared (handled during round), only 1 normal + 1 Blocked Tax = 2 flips!
        se_handled = clone_state(se, priority_chore_id=None)
        after_h = apply_advance_turn(se_handled)
        self.assertEqual(after_h.clock_flipped_count, 2)
        assert_72_cards(after_h)

        # 4. Priority EOR_EXTRA_EVENT
        rs_pev = V3_OFFICIAL_STANDARD.with_overrides(priority_leftmost_mission="EOR_EXTRA_EVENT")
        sp = create_initial_game_state("STANDARD", seed=15, ruleset=rs_pev)
        sp = clone_state(sp, turn_in_round=4, active_helper=HELPER_MEKIMI, phase="EVENT_RESOLVED")
        deck_before = len(sp.event_deck)
        after_p = apply_advance_turn(sp)
        self.assertEqual(len(after_p.event_deck), deck_before - 1)
        assert_72_cards(after_p)

        # 5. Reshuffle penalties (CLOCK_FLIP & BONUS_SLOWDOWN) + Toolbox Cap
        rs_rc = V3_OFFICIAL_STANDARD.with_overrides(reshuffle_penalty="CLOCK_FLIP", toolbox_cap=2)
        src = create_initial_game_state("STANDARD", seed=19, ruleset=rs_rc)
        src = clone_state(src, event_deck=(), event_discard=src.event_deck, phase="EVENT_READY")
        after_rc = apply_event_flip(src)
        self.assertGreaterEqual(after_rc.clock_flipped_count, 1)
        self.assertLessEqual(len(after_rc.ready_tools), 2)
        assert_72_cards(after_rc)

        rs_rb = V3_OFFICIAL_STANDARD.with_overrides(reshuffle_penalty="BONUS_SLOWDOWN")
        srb = create_initial_game_state("STANDARD", seed=19, ruleset=rs_rb)
        srb = clone_state(srb, event_deck=(), event_discard=srb.event_deck, phase="EVENT_READY")
        after_rb = apply_event_flip(srb)
        assert after_rb.last_event is not None
        self.assertEqual(len(after_rb.last_event.drawn_cards), 2)
        assert_72_cards(after_rb)

    def test_setup_toggles_and_72_card_conservation_sweep(self) -> None:
        configs = [
            V3_OFFICIAL_STANDARD.with_overrides(
                starting_blocked_slots=(4,),
                setup_slowdown_flips=2,
                max_aviel_in_play=1,
                toolbox_cap=2,
                helpers_start_together_slot=4,
                refill_timing="END_OF_TURN",
                telegraphed_next_event=True,
                zone_blocked_lockout=True,
                zone_overflow_rule="CLOCK_FLIP",
            ),
            V3_OFFICIAL_HARD.with_overrides(
                max_blocked_meltdown=4,
                zone_overflow_rule="EXTRA_EVENT",
                clean_house_to_win="MAX_1_BLOCKED",
                errand_carry_limit=1,
                event_draw_on_clock_remaining=2,
                extra_event_on_mekimi_turn=True,
                end_of_round_blocked_tax_threshold=3,
                reshuffle_penalty="BONUS_SLOWDOWN",
                priority_leftmost_mission="EOR_EXTRA_EVENT",
            ),
            V3_OFFICIAL_BEGINNER.with_overrides(
                zone_overflow_rule="NEXT_CLEAR_SCAN",
                clean_house_to_win="NO_BLOCKED",
                blocked_stops_movement=True,
                starting_toolbox_count=1,
                event_deck_tool_count=3,
                max_aviel_in_play=2,
                reshuffle_penalty="CLOCK_FLIP",
                priority_leftmost_mission="EOR_CLOCK_FLIP",
            ),
        ]
        for rs in configs:
            for seed in range(1, 8):
                s = create_initial_game_state(rs.difficulty, seed=seed, ruleset=rs)
                assert_72_cards(s)
                steps = 0
                while s.phase not in ("WON", "LOST") and steps < 500:
                    assert_72_cards(s)
                    steps += 1
                    if s.phase == "TURN":
                        ev = get_action_evaluation(s)
                        moves = get_legal_moves(s)
                        pref = next((a for a in ev.legal if not a.is_free or a.category == "ERRAND"), None)
                        if pref is not None:
                            s = apply_action(s, pref.id)
                        elif moves:
                            s = apply_move(s, moves[(steps + seed) % len(moves)].target_slot)
                        else:
                            s = apply_end_turn_actions(s)
                    elif s.phase == "SUBSTEP" and s.pending_substep is not None:
                        if s.pending_substep.kind == "ICE_COFFEE_PICK":
                            s = apply_substep_choice(
                                s, {"type": "TOGGLE_ICE_COFFEE_SLOT", "slotIndex": s.pending_substep.eligible_slots[0]}
                            )
                            s = apply_substep_choice(s, {"type": "CONFIRM_ICE_COFFEE"})
                        else:
                            s = apply_substep_choice(
                                s,
                                {
                                    "type": "PICK_SNACK_HELPER",
                                    "helperId": SEAT_ORDER[s.pending_substep.eligible_helpers[0]],
                                },
                            )
                    elif s.phase == "EVENT_READY":
                        s = apply_event_flip(s)
                    elif s.phase == "EVENT_RESOLVED":
                        s = apply_advance_turn(s)
                assert_72_cards(s)
                self.assertIn(s.phase, ("WON", "LOST"))


class TestObservableStateZeroLeak(unittest.TestCase):
    def test_zero_leak_before_reshuffle_hidden_tools_and_chores(self) -> None:
        s = create_initial_game_state("STANDARD", seed=42)
        obs_orig = to_observable(s)

        # Permute hidden chore_deck & boxed_chores arbitrarily
        hidden_chores = list(s.chore_deck) + list(s.boxed_chores)
        hidden_chores.reverse()
        n_cd = len(s.chore_deck)

        # Swap ALL hidden tools in event_deck with hidden tools in boxed_tools & reverse event_deck order!
        ev_tools = [c for c in s.event_deck if c < 10]
        ev_slows = [c for c in s.event_deck if c >= 10]
        new_ev_tools = list(s.boxed_tools)
        new_boxed_tools = tuple(ev_tools)
        new_event_deck = tuple(reversed(ev_slows)) + tuple(reversed(new_ev_tools))

        s_perm = clone_state(
            s,
            chore_deck=tuple(hidden_chores[:n_cd]),
            boxed_chores=tuple(hidden_chores[n_cd:]),
            event_deck=new_event_deck,
            boxed_tools=new_boxed_tools,
        )
        assert_72_cards(s_perm)
        obs_perm = to_observable(s_perm)

        # MUST BE 100% BIT-FOR-BIT IDENTICAL!
        self.assertEqual(obs_orig, obs_perm)
        self.assertEqual(obs_orig.unknown_tool_count_in_deck, 4)
        self.assertEqual(obs_orig.known_tools_in_deck, (0, 0, 0))
        self.assertIsNone(obs_orig.top_event_card)
        self.assertAlmostEqual(sum(obs_orig.next_event_type_probs()), 1.0, places=9)

    def test_telegraphed_next_event_and_post_reshuffle_visibility(self) -> None:
        rs = V3_OFFICIAL_STANDARD.with_overrides(telegraphed_next_event=True, max_aviel_in_play=2)
        s = create_initial_game_state("STANDARD", seed=99, ruleset=rs)
        # Ensure top card is a Tool for testing telegraphed Tool revelation
        tool_pos = next(i for i, c in enumerate(s.event_deck) if c < 10)
        reordered = (s.event_deck[tool_pos],) + s.event_deck[:tool_pos] + s.event_deck[tool_pos + 1 :]
        s_top_tool = clone_state(
            s,
            event_deck=reordered,
            ever_revealed_tool_mask=s.ever_revealed_tool_mask | (1 << reordered[0]),
        )
        obs = to_observable(s_top_tool)
        self.assertEqual(obs.top_event_card, reordered[0])
        self.assertEqual(obs.initial_tool_pool, (4, 3, 2))
        self.assertEqual(obs.unknown_tool_count_in_deck, 3)
        self.assertEqual(sum(obs.known_tools_in_deck), 1)
        self.assertIn(reordered[0], obs.ever_revealed_tool_ids)
        probs = obs.next_event_type_probs()
        self.assertEqual(probs[EVENT_CARD_TYPE[reordered[0]]], 1.0)

        # Swapping remaining hidden tools in event_deck[1:] with unrevealed boxed_tools leaves obs identical!
        # (Exclude the pre-boxed Aviel card 9 which isn't in active pool)
        rem_ev_tools = [c for c in s_top_tool.event_deck[1:] if c < 10]
        rem_ev_slows = [c for c in s_top_tool.event_deck[1:] if c >= 10]
        active_boxed = [t for t in s_top_tool.boxed_tools if t != 9]
        if len(active_boxed) >= 1 and len(rem_ev_tools) >= 1:
            swapped_ev_tools = [active_boxed[0]] + rem_ev_tools[1:]
            swapped_boxed = [rem_ev_tools[0]] + active_boxed[1:] + [9]
            s_swap = clone_state(
                s_top_tool,
                event_deck=(reordered[0],) + tuple(reversed(rem_ev_slows)) + tuple(swapped_ev_tools),
                boxed_tools=tuple(swapped_boxed),
            )
            assert_72_cards(s_swap)
            self.assertEqual(to_observable(s_swap), obs)

        # After first reshuffle: unknown_tool_count_in_deck == 0 and exact known_tools_in_deck exposed!
        s_after_reshuf = clone_state(
            s,
            event_deck=(),
            event_discard=s.event_deck,
            phase="EVENT_READY",
        )
        s_after_reshuf = apply_event_flip(s_after_reshuf)
        obs_post = to_observable(s_after_reshuf)
        self.assertEqual(obs_post.reshuffle_count, 1)
        self.assertEqual(obs_post.unknown_tool_count_in_deck, 0)
        expected_ic = sum(1 for c in s_after_reshuf.event_deck if c < 10 and TOOL_KIND_BY_IDX[c] == TOOL_ICE_COFFEE)
        expected_ss = sum(1 for c in s_after_reshuf.event_deck if c < 10 and TOOL_KIND_BY_IDX[c] == TOOL_SNACK_SUMMONS)
        expected_av = sum(1 for c in s_after_reshuf.event_deck if c < 10 and TOOL_KIND_BY_IDX[c] == TOOL_EARLY_PREP)
        self.assertEqual(obs_post.known_tools_in_deck, (expected_ic, expected_ss, expected_av))
        self.assertEqual(
            sum(obs_post.remaining_slowdown_counts) + sum(obs_post.known_tools_in_deck),
            obs_post.event_deck_count,
        )


class TestFastStateSpeedAndCorrectness(unittest.TestCase):
    def test_fast_state_transitions_and_pending_refills_conservation(self) -> None:
        rs = V3_OFFICIAL_STANDARD.with_overrides(
            zone_overflow_rule="CLOCK_FLIP",
            end_of_round_blocked_tax_threshold=3,
            priority_leftmost_mission="EOR_CLOCK_FLIP",
        )
        s = create_initial_game_state("STANDARD", seed=25, ruleset=rs)
        fs = fast_from_state(s)
        total_m = rs.total_chores

        # Move
        mv_slots = fast_legal_moves(fs)
        self.assertTrue(len(mv_slots) >= 2)
        fs1 = fast_apply_move(fs, mv_slots[0])
        self.assertEqual(fs1.helper_pos[HELPER_ABBA], mv_slots[0])
        self.assertEqual(fs1.actions_remaining, 1)

        # Team chore updates pending_refills without losing Mission count
        cid = fs.chore_row[0]
        fs_tc = fast_apply_team_chore(fs, cid)
        self.assertEqual(fs_tc.pending_refills, 1)
        self.assertEqual(fs_tc.chore_deck_count, fs.chore_deck_count - 1)
        self.assertIsNone(fs_tc.priority_chore_id)  # Cleared pushed-forward priority!
        total_now = (
            len(fs_tc.chore_row)
            + fs_tc.chore_deck_count
            + fs_tc.pending_refills
            + sum(len(c) for c in fs_tc.carried_errands)
            + fs_tc.done_mask.bit_count()
        )
        self.assertEqual(total_now, total_m)

        # Event type transition + EOR advance
        fs_ev = fast_apply_event_type(fast_apply_end_turn(fs1), EVT_SLOW_KITCHEN)
        self.assertEqual(fs_ev.phase, "EVENT_RESOLVED")
        fs_next = fast_apply_advance_turn(fs_ev)
        self.assertEqual(fs_next.active_helper, HELPER_NAEL)
        self.assertEqual(fs_next.turn_in_round, 2)

        # FastState benchmark (<2 us target per hypothetical transition)
        n_iters = 50_000
        t0 = time.perf_counter()
        cur = fs
        for _ in range(n_iters):
            cur = fast_apply_event_type(fs, EVT_SLOW_KITCHEN)
        elapsed_us = (time.perf_counter() - t0) * 1e6 / n_iters
        # Allow generous headroom for shared CI load while ensuring fast <5 us (typically ~0.4-1.0 us)
        self.assertLess(elapsed_us, 5.0, f"FastState transition too slow: {elapsed_us:.2f} us")


class TestPlayCliEndToEnd(unittest.TestCase):
    def _run_cli(self, *args: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [sys.executable, str(REPO_ROOT / "sim" / "play_cli.py"), *args],
            cwd=str(REPO_ROOT),
            capture_output=True,
            text=True,
            check=False,
        )

    def test_cli_compound_turns_pause_on_refill_and_full_game_debrief(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            sess = str(Path(tmpdir) / "session.json")
            debrief_out = str(Path(tmpdir) / "transcript.json")

            # 1. Start new game
            r_new = self._run_cli("new", "--session", sess, "--ruleset", "v3_official", "--difficulty", "BEGINNER", "--seed", "1")
            self.assertEqual(r_new.returncode, 0, r_new.stderr)
            self.assertIn("PREPARING FOR SHABBAT", r_new.stdout)
            self.assertIn("Legal Actions:", r_new.stdout)
            # Ensure hidden deck internals are NEVER printed
            self.assertNotIn("boxed_tools", r_new.stdout)
            self.assertNotIn("chore_deck", r_new.stdout)

            # 2. Status --json returns strict ObservableState
            r_st = self._run_cli("status", "--session", sess, "--json")
            self.assertEqual(r_st.returncode, 0, r_st.stderr)
            st_json = json.loads(r_st.stdout)
            self.assertNotIn("boxed_tools", st_json)
            self.assertNotIn("event_deck", st_json)
            self.assertNotIn("chore_deck", st_json)
            self.assertEqual(st_json["active_helper"], "ABBA")

            # 3. Compound turn with trailing `end` after 2 moves (auto-advances and gracefully ignores trailing end!)
            r_act = self._run_cli("act", "--session", sess, "--seq", "move 1; move 0; end")
            self.assertEqual(r_act.returncode, 0, r_act.stderr)
            self.assertIn("Ignored trailing 'end'", r_act.stdout)
            self.assertIn("Active: Nael", r_act.stdout)

            # 4. Numbered index execution + invalid command returns rc=1
            r_bad = self._run_cli("act", "--session", sess, "--seq", "0; bogus_command")
            self.assertEqual(r_bad.returncode, 1)
            self.assertIn("ERROR on step 'bogus_command'", r_bad.stdout)

            # 5. Test mid-sequence IMMEDIATE refill pause: construct a session where Abba can pick up an Errand on AP 1
            with open(sess, "r", encoding="utf-8") as f:
                raw_sess = json.load(f)
            g = GameState.from_dict(raw_sess["state"])
            k_slot = g.layout.zone_slots[ZONE_KITCHEN][0]
            err_k = 10  # CHORE_17 (Kitchen -> Table)
            others = [c for c in range(18) if c != err_k]
            g_ref = clone_state(
                g,
                rooms_mask=0,
                chore_row=(err_k,) + tuple(others[:3]),
                chore_deck=tuple(others[3:9]),
                done_chores=(),
                boxed_chores=tuple(others[9:]),
                helper_pos=(k_slot, 2, 8, 6),
                carried_errands=((), (), (), ()),
                active_helper=HELPER_ABBA,
                actions_remaining=2,
                phase="TURN",
            )
            raw_sess["state"] = g_ref.to_dict()
            with open(sess, "w", encoding="utf-8") as f:
                json.dump(raw_sess, f)

            r_pause = self._run_cli("act", "--session", sess, "--seq", "pickup CHORE_17; end")
            self.assertEqual(r_pause.returncode, 0, r_pause.stderr)
            self.assertIn("PAUSED mid-sequence: IMMEDIATE refill revealed", r_pause.stdout)
            # Abba should still have 1 AP left (end was paused/skipped!)
            self.assertIn("Actions: 1/2", r_pause.stdout)

            # 6. Play through to game end (end turns quickly until Shabbat Begins -> LOST)
            for _ in range(40):
                r_cur = self._run_cli("status", "--session", sess, "--json")
                cur_j = json.loads(r_cur.stdout)
                if cur_j["phase"] in ("WON", "LOST"):
                    break
                r_end = self._run_cli("act", "--session", sess, "--seq", "end")
                self.assertEqual(r_end.returncode, 0, r_end.stderr)

            r_fin = self._run_cli("status", "--session", sess, "--json")
            fin_j = json.loads(r_fin.stdout)
            self.assertIn(fin_j["phase"], ("WON", "LOST"))

            # 7. Save debrief JSON
            deb = json.dumps({"fun_rating": 4, "tension_rating": 4, "best_moment": "Clutch Aviel shield"})
            r_deb = self._run_cli("save-debrief", "--session", sess, "--out", debrief_out, "--debrief-json", deb)
            self.assertEqual(r_deb.returncode, 0, r_deb.stderr)
            with open(debrief_out, "r", encoding="utf-8") as f:
                saved = json.load(f)
            self.assertEqual(saved["outcome"]["phase"], fin_j["phase"])
            self.assertGreater(len(saved["command_trace"]), 5)
            self.assertEqual(saved["debrief"]["fun_rating"], 4)


if __name__ == "__main__":
    unittest.main()
