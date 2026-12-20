"""Bit-for-bit TS <-> Python parity, 72-card conservation, zero-leak ObservableState, and play_cli E2E tests."""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

from sim.cards import (
    CHORE_DECK,
    CLOCK_DECK,
    EVENT_CARD_CATEGORY,
    EVENT_CARD_ID,
    ROOM_DECK,
    ROOM_STATE_NAMES,
    SEAT_ORDER,
    SLOW_DOWN_DECK,
    TOOL_DECK,
    TOOL_KIND_BY_IDX,
    ZONE_IDS,
)
from sim.engine import (
    GameState,
    ObservableState,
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
    create_initial_game_state,
    fast_from_state,
    fast_legal_moves,
    get_action_evaluation,
    get_legal_moves,
    get_room_state,
    to_observable,
)
from sim.rulesets import V3_OFFICIAL_BEGINNER, V3_OFFICIAL_HARD, V3_OFFICIAL_STANDARD

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
GOLDEN_PATH = Path(__file__).resolve().parent / "ts_parity_golden.json"
PLAY_CLI_PATH = REPO_ROOT / "sim" / "play_cli.py"


def load_golden() -> dict[str, Any]:
    with open(GOLDEN_PATH, "r", encoding="utf-8") as f:
        return json.load(f)


def py_state_to_ts_snapshot(state: GameState) -> dict[str, Any]:
    """Project Python GameState into the exact JSON schema exported by src/engine/parity.export.test.ts."""
    c = count_all_physical_cards(state)
    last_ev: dict[str, Any] | None = None
    if state.last_event is not None:
        dc = state.last_event.drawn_card
        last_ev = {
            "drawnCard": (
                {"category": EVENT_CARD_CATEGORY[dc], "cardId": EVENT_CARD_ID[dc]}
                if dc is not None
                else None
            ),
            "reshuffledDiscard": state.last_event.reshuffled_discard,
            "noteKinds": [n.kind for n in state.last_event.notes],
            "highlightedSlots": list(state.last_event.highlighted_slots),
        }

    return {
        "seed": state.seed,
        "difficulty": state.difficulty,
        "round": state.round_num,
        "turnInRound": state.turn_in_round,
        "totalTurns": state.total_turns,
        "activeHelperId": SEAT_ORDER[state.active_helper],
        "actionsRemaining": state.actions_remaining,
        "mommyFreeErrandUsed": state.mommy_free_errand_used,
        "phase": state.phase,
        "rooms": [
            {
                "slotIndex": slot,
                "cardId": ROOM_DECK[state.layout.room_ids[slot]].id,
                "zone": ZONE_IDS[state.layout.room_zones[slot]],
                "state": ROOM_STATE_NAMES[get_room_state(state.rooms_mask, slot)],
            }
            for slot in range(9)
        ],
        "boxedRooms": [ROOM_DECK[rid].id for rid in state.boxed_rooms],
        "helpers": {
            SEAT_ORDER[h]: {
                "slotIndex": state.helper_pos[h],
                "carriedErrands": [CHORE_DECK[cid].id for cid in state.carried_errands[h]],
            }
            for h in range(4)
        },
        "choreRow": [CHORE_DECK[cid].id for cid in state.chore_row],
        "choreDeck": [CHORE_DECK[cid].id for cid in state.chore_deck],
        "doneChores": [CHORE_DECK[cid].id for cid in state.done_chores],
        "boxedChores": [CHORE_DECK[cid].id for cid in state.boxed_chores],
        "clockRow": [
            {
                "id": CLOCK_DECK[cid].id,
                "isShabbatBegins": CLOCK_DECK[cid].is_shabbat_begins,
                "flipped": idx < state.clock_flipped_count,
            }
            for idx, cid in enumerate(state.clock_row)
        ],
        "clockRowLength": len(state.clock_row),
        "boxedClockCards": [CLOCK_DECK[cid].id for cid in state.boxed_clock_cards],
        "clockShields": [TOOL_DECK[tid].id for tid in state.clock_shields],
        "boxedTools": [TOOL_DECK[tid].id for tid in state.boxed_tools],
        "readyTools": [TOOL_DECK[tid].id for tid in state.ready_tools],
        "eventDeck": [
            {"category": EVENT_CARD_CATEGORY[ec], "cardId": EVENT_CARD_ID[ec]}
            for ec in state.event_deck
        ],
        "eventDiscard": [
            {"category": EVENT_CARD_CATEGORY[ec], "cardId": EVENT_CARD_ID[ec]}
            for ec in state.event_discard
        ],
        "boxedSlowDowns": [SLOW_DOWN_DECK[sid].id for sid in state.boxed_slow_downs],
        "lastEvent": last_ev,
        "cardCounts": {
            "rooms": c["rooms"],
            "helpers": c["helpers"],
            "chores": c["chores"],
            "clock": c["clock"],
            "tools": c["tools"],
            "slowDowns": c["slow_downs"],
            "total": c["total"],
        },
    }


def py_legal_moves_snapshot(state: GameState) -> list[dict[str, Any]]:
    if state.phase != "TURN":
        return []
    return [{"targetSlot": m.target_slot, "kind": m.kind} for m in get_legal_moves(state)]


def py_legal_action_ids_snapshot(state: GameState) -> list[str]:
    if state.phase != "TURN":
        return []
    return [a.id for a in get_action_evaluation(state).legal]


def execute_golden_command(state: GameState, cmd: dict[str, Any]) -> GameState:
    kind = cmd["kind"]
    if kind == "MOVE":
        return apply_move(state, int(cmd["targetSlot"]))
    if kind == "ACTION":
        return apply_action(state, cmd["actionId"])
    if kind == "USE_ICE_COFFEE":
        # Verify BOTH atomic wrapper and TS-style substep path produce bit-for-bit identical GameState
        slots = [int(s) for s in cmd["slots"]]
        atomic = apply_ice_coffee(state, slots, tool_id=cmd["toolId"])
        sub = apply_action(state, cmd["actionId"])
        assert sub.phase == "SUBSTEP" and sub.pending_substep is not None
        for sl in slots:
            sub = apply_substep_choice(sub, {"type": "TOGGLE_ICE_COFFEE_SLOT", "slotIndex": sl})
        via_sub = apply_substep_choice(sub, {"type": "CONFIRM_ICE_COFFEE"})
        assert py_state_to_ts_snapshot(atomic) == py_state_to_ts_snapshot(via_sub)
        return atomic
    if kind == "USE_SNACK_SUMMONS":
        target = cmd["targetHelperId"]
        atomic = apply_snack_summons(state, target, tool_id=cmd["toolId"])
        sub = apply_action(state, cmd["actionId"])
        assert sub.phase == "SUBSTEP" and sub.pending_substep is not None
        via_sub = apply_substep_choice(sub, {"type": "PICK_SNACK_HELPER", "helperId": target})
        assert py_state_to_ts_snapshot(atomic) == py_state_to_ts_snapshot(via_sub)
        return atomic
    if kind == "END_TURN_ACTIONS":
        return apply_end_turn_actions(state)
    if kind == "EVENT_FLIP":
        return apply_event_flip(state)
    if kind == "ADVANCE_TURN":
        return apply_advance_turn(state)
    raise ValueError(f"Unknown golden command kind: {kind}")


class TestTSPythonSetupParity(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.golden = load_golden()

    def test_golden_fixture_structure(self) -> None:
        self.assertEqual(self.golden["schema_version"], 1)
        self.assertEqual(len(self.golden["setups"]), 10)
        self.assertGreaterEqual(len(self.golden.get("extra_setups", [])), 1)
        self.assertGreaterEqual(len(self.golden["golden_trace"]["steps"]), 12)
        self.assertEqual(len(self.golden["edge_branches"]), 3)

    def test_all_10_required_seeded_setups_bit_for_bit(self) -> None:
        expected_specs = [
            ("BEGINNER", 1),
            ("BEGINNER", 2),
            ("BEGINNER", 3),
            ("STANDARD", 10),
            ("STANDARD", 11),
            ("STANDARD", 12),
            ("STANDARD", 13),
            ("HARD", 20),
            ("HARD", 21),
            ("HARD", 22),
        ]
        actual_specs = [(s["difficulty"], s["seed"]) for s in self.golden["setups"]]
        self.assertEqual(actual_specs, expected_specs)

        for entry in self.golden["setups"]:
            diff = entry["difficulty"]
            seed = entry["seed"]
            with self.subTest(difficulty=diff, seed=seed):
                py_state = create_initial_game_state(difficulty=diff, seed=seed)
                assert_72_cards(py_state)
                self.assertEqual(py_state_to_ts_snapshot(py_state), entry["state"])

    def test_extra_setup_missing_zone_swap_bit_for_bit(self) -> None:
        for entry in self.golden.get("extra_setups", []):
            diff = entry["difficulty"]
            seed = entry["seed"]
            with self.subTest(difficulty=diff, seed=seed, note=entry.get("note")):
                py_state = create_initial_game_state(difficulty=diff, seed=seed)
                assert_72_cards(py_state)
                self.assertEqual(py_state_to_ts_snapshot(py_state), entry["state"])


class TestTSPythonTraceParity(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.golden = load_golden()

    def _assert_fast_state_consistency(self, state: GameState, step_label: str) -> None:
        fs = fast_from_state(state)
        self.assertEqual(fs.rooms_mask, state.rooms_mask, step_label)
        self.assertEqual(fs.helper_pos, state.helper_pos, step_label)
        self.assertEqual(fs.carried_errands, state.carried_errands, step_label)
        self.assertEqual(fs.chore_row, state.chore_row, step_label)
        self.assertEqual(fs.chore_deck_count, len(state.chore_deck), step_label)
        self.assertEqual(fs.done_mask, state.done_mask, step_label)
        self.assertEqual(fs.clock_remaining, state.clock_remaining, step_label)
        self.assertEqual(fs.clock_shields_count, len(state.clock_shields), step_label)
        self.assertEqual(fs.ready_tools, state.ready_tool_counts, step_label)
        self.assertEqual(fs.phase, state.phase, step_label)
        if state.phase == "TURN":
            expected_move_slots = tuple(m.target_slot for m in get_legal_moves(state))
            self.assertEqual(fast_legal_moves(fs), expected_move_slots, step_label)

    def _replay_trace(
        self,
        trace: dict[str, Any],
        start_state: GameState,
    ) -> tuple[GameState, list[GameState]]:
        """Replay a golden trace step-by-step and return (final_state, states_before_each_step)."""
        state = start_state
        assert_72_cards(state)
        self.assertEqual(
            py_state_to_ts_snapshot(state),
            trace["initial_state"],
            f"Initial state mismatch in {trace['name']}",
        )

        states_before: list[GameState] = []
        for step_obj in trace["steps"]:
            step_idx = step_obj["step"]
            tag = step_obj["tag"]
            label = f"{trace['name']} step={step_idx} ({tag})"

            states_before.append(state)
            assert_72_cards(state)
            self.assertEqual(py_state_to_ts_snapshot(state), step_obj["pre_state"], f"pre_state {label}")
            self.assertEqual(py_legal_moves_snapshot(state), step_obj["legal_moves"], f"legal_moves {label}")
            self.assertEqual(
                py_legal_action_ids_snapshot(state),
                step_obj["legal_action_ids"],
                f"legal_action_ids {label}",
            )
            self._assert_fast_state_consistency(state, label)

            next_state = execute_golden_command(state, step_obj["command"])
            assert_72_cards(next_state)
            self.assertEqual(
                py_state_to_ts_snapshot(next_state),
                step_obj["post_state"],
                f"post_state {label}",
            )
            state = next_state

        self.assertEqual(state.phase, trace["final_phase"], f"final_phase mismatch in {trace['name']}")
        return state, states_before

    def test_main_golden_trace_and_all_edge_branches_bit_for_bit(self) -> None:
        main_trace = self.golden["golden_trace"]
        main_init = create_initial_game_state(
            difficulty=main_trace["difficulty"],
            seed=main_trace["seed"],
        )
        final_main, main_states_before = self._replay_trace(main_trace, main_init)
        self.assertEqual(final_main.phase, "WON")
        self.assertEqual(len(final_main.done_chores), 13)
        self.assertEqual(final_main.reshuffle_count, 1)

        # Replay all 3 edge branches (forked cleanly from main trace states OR fresh seed)
        branches_by_name: dict[str, dict[str, Any]] = {}
        for branch in self.golden["edge_branches"]:
            bname = branch["name"]
            branches_by_name[bname] = branch
            if branch.get("fork_from_trace") == main_trace["name"]:
                fork_step = int(branch["fork_from_step"])
                start_state = main_states_before[fork_step]
            else:
                start_state = create_initial_game_state(
                    difficulty=branch["difficulty"],
                    seed=branch["seed"],
                )
            with self.subTest(branch=bname):
                self._replay_trace(branch, start_state)

        self.assertEqual(branches_by_name["branch_time_flies_unshielded"]["final_phase"], "TURN")
        self.assertEqual(branches_by_name["branch_lost_end_of_round"]["final_phase"], "LOST")
        self.assertEqual(branches_by_name["branch_lost_time_flies"]["final_phase"], "LOST")

        # Confirm full checklist of required mechanics was verified
        all_mechanics: set[str] = set(main_trace["mechanics_covered"])
        for branch in self.golden["edge_branches"]:
            all_mechanics.update(branch["mechanics_covered"])
        required = {
            "WALK",
            "MEKIMI_TURBO_CRAWL",
            "TIDY_CLUTTERED",
            "UNBLOCK_BLOCKED_ABBA_SOLO",
            "UNBLOCK_BLOCKED_2_HELPER",
            "TEAM_CHORE_CLEAR",
            "TEAM_CHORE_NAEL_CLUTTERED",
            "PICK_UP_ERRAND_NORMAL",
            "DELIVER_ERRAND_NORMAL",
            "MOMMY_FREE_ERRAND_CLUTTERED",
            "MOMMY_0AP_FREE_ERRAND",
            "FREE_HANDOFF_GIVE",
            "FREE_HANDOFF_TAKE",
            "ICE_COFFEE_2_ROOMS",
            "STRATEGIC_SNACK_SUMMONS",
            "COUSIN_AVIEL_PLAY",
            "COUSIN_AVIEL_BLOCKS_EOR_CLOCK",
            "SINGLE_ZONE_SLOW_DOWN",
            "DOUBLE_TROUBLE",
            "ABBA_CLUTTER_GUARD",
            "TIME_FLIES_SHIELDED",
            "TIME_FLIES_UNSHIELDED",
            "EVENT_DISCARD_RESHUFFLE",
            "END_OF_ROUND_CLOCK_FLIP",
            "WON_TERMINAL",
            "LOST_END_OF_ROUND",
            "LOST_TIME_FLIES",
        }
        missing = required - all_mechanics
        self.assertEqual(missing, set(), f"Missing required mechanics: {missing}")


class TestConservationAndLeakFreeObservable(unittest.TestCase):
    def test_observable_state_has_no_hidden_deck_attributes(self) -> None:
        s = create_initial_game_state("STANDARD", seed=10)
        obs = to_observable(s)
        forbidden_attrs = (
            "boxed_tools",
            "boxed_chores",
            "boxed_rooms",
            "boxed_clock_cards",
            "chore_deck",
            "event_deck",
            "boxed_slow_downs",
        )
        for attr in forbidden_attrs:
            self.assertFalse(hasattr(obs, attr), f"ObservableState must not expose {attr}")

    def test_zero_leak_across_entire_golden_trace_pre_and_post_reshuffle(self) -> None:
        golden = load_golden()
        trace = golden["golden_trace"]
        state = create_initial_game_state(trace["difficulty"], trace["seed"])

        saw_pre_reshuffle = False
        saw_post_reshuffle = False

        for step_obj in trace["steps"]:
            obs = to_observable(state)
            self.assertIsNone(obs.top_event_card)
            self.assertEqual(obs.event_deck_count, len(state.event_deck))
            self.assertEqual(obs.chore_deck_count, len(state.chore_deck))

            # Probability distribution sanity (unless both deck and discard empty)
            if obs.event_deck_count > 0 or len(obs.event_discard) > 0:
                probs = obs.next_event_type_probs()
                self.assertEqual(len(probs), 10)
                self.assertTrue(all(p >= 0.0 for p in probs))
                self.assertAlmostEqual(sum(probs), 1.0, places=9)

            if state.reshuffle_count == 0:
                saw_pre_reshuffle = True
                self.assertEqual(obs.known_tools_in_deck, (0, 0, 0))
                self.assertEqual(
                    sum(obs.remaining_slowdown_counts) + obs.unknown_tool_count_in_deck,
                    obs.event_deck_count,
                )

                # Adversarial swap: swap hidden tools in event_deck with unrevealed boxed_tools,
                # reverse hidden event_deck, and swap/reverse chore_deck & boxed_chores!
                ev_tools = [c for c in state.event_deck if c < 10]
                ev_slows = [c for c in state.event_deck if c >= 10]
                unrevealed_boxed_tools = [
                    t for t in state.boxed_tools if not (state.ever_revealed_tool_mask & (1 << t))
                ]
                revealed_boxed_tools = [
                    t for t in state.boxed_tools if (state.ever_revealed_tool_mask & (1 << t))
                ]
                swap_n = min(len(ev_tools), len(unrevealed_boxed_tools))
                new_ev_tools = unrevealed_boxed_tools[:swap_n] + ev_tools[swap_n:]
                new_boxed_tools = tuple(
                    ev_tools[:swap_n] + unrevealed_boxed_tools[swap_n:] + revealed_boxed_tools
                )
                new_event_deck = tuple(reversed(ev_slows)) + tuple(reversed(new_ev_tools))

                hidden_chores = list(state.chore_deck) + list(state.boxed_chores)
                hidden_chores.reverse()
                n_cd = len(state.chore_deck)

                s_adv = clone_state(
                    state,
                    event_deck=new_event_deck,
                    boxed_tools=new_boxed_tools,
                    chore_deck=tuple(hidden_chores[:n_cd]),
                    boxed_chores=tuple(hidden_chores[n_cd:]),
                )
                assert_72_cards(s_adv)
                obs_adv = to_observable(s_adv)
                self.assertEqual(obs, obs_adv, f"Pre-reshuffle leak at step {step_obj['step']}!")
                self.assertEqual(obs.next_event_type_probs(), obs_adv.next_event_type_probs())
            else:
                saw_post_reshuffle = True
                self.assertEqual(obs.unknown_tool_count_in_deck, 0)
                self.assertEqual(
                    sum(obs.remaining_slowdown_counts) + sum(obs.known_tools_in_deck),
                    obs.event_deck_count,
                )
                # Post-reshuffle: order of event_deck and chore_deck/boxed_chores must still not leak!
                hidden_chores = list(state.chore_deck) + list(state.boxed_chores)
                hidden_chores.reverse()
                n_cd = len(state.chore_deck)
                s_adv = clone_state(
                    state,
                    event_deck=tuple(reversed(state.event_deck)),
                    chore_deck=tuple(hidden_chores[:n_cd]),
                    boxed_chores=tuple(hidden_chores[n_cd:]),
                )
                assert_72_cards(s_adv)
                self.assertEqual(obs, to_observable(s_adv), f"Post-reshuffle leak at step {step_obj['step']}!")

            state = execute_golden_command(state, step_obj["command"])

        self.assertTrue(saw_pre_reshuffle)
        self.assertTrue(saw_post_reshuffle)

    def test_zero_leak_with_telegraphed_next_event_and_aviel_cap(self) -> None:
        for max_av in (1, 2, 3):
            rs = V3_OFFICIAL_STANDARD.with_overrides(
                telegraphed_next_event=True,
                max_aviel_in_play=max_av,
            )
            for seed in (1, 7, 19):
                s = create_initial_game_state("STANDARD", seed=seed, ruleset=rs)
                obs = to_observable(s)
                self.assertEqual(obs.initial_tool_pool, (4, 3, max_av))
                self.assertEqual(obs.top_event_card, s.event_deck[0])

                # Keep top card fixed, swap hidden tools in event_deck[1:] with unrevealed eligible boxed tools
                top = s.event_deck[0]
                tail_tools = [c for c in s.event_deck[1:] if c < 10]
                tail_slows = [c for c in s.event_deck[1:] if c >= 10]
                pre_boxed_aviels = set(range(7 + max_av, 10))
                eligible_boxed = [
                    t
                    for t in s.boxed_tools
                    if t not in pre_boxed_aviels and not (s.ever_revealed_tool_mask & (1 << t))
                ]
                fixed_boxed = [t for t in s.boxed_tools if t not in eligible_boxed]
                k = min(len(tail_tools), len(eligible_boxed))
                new_tail_tools = eligible_boxed[:k] + tail_tools[k:]
                new_boxed = tuple(tail_tools[:k] + eligible_boxed[k:] + fixed_boxed)

                hidden_chores = list(s.chore_deck) + list(s.boxed_chores)
                hidden_chores.reverse()
                s_perm = clone_state(
                    s,
                    event_deck=(top,) + tuple(reversed(tail_slows)) + tuple(reversed(new_tail_tools)),
                    boxed_tools=new_boxed,
                    chore_deck=tuple(hidden_chores[: len(s.chore_deck)]),
                    boxed_chores=tuple(hidden_chores[len(s.chore_deck) :]),
                )
                assert_72_cards(s_perm)
                self.assertEqual(obs, to_observable(s_perm))

    def test_72_card_conservation_30_full_v3_games(self) -> None:
        for diff in ("BEGINNER", "STANDARD", "HARD"):
            for seed in range(1, 11):
                s = create_initial_game_state(diff, seed=seed * 31)
                steps = 0
                while s.phase not in ("WON", "LOST") and steps < 600:
                    assert_72_cards(s)
                    steps += 1
                    if s.phase == "TURN":
                        ev = get_action_evaluation(s)
                        moves = get_legal_moves(s)
                        pref = next(
                            (a for a in ev.legal if not a.is_free or a.category == "ERRAND"),
                            None,
                        )
                        if pref is not None:
                            s = apply_action(s, pref.id)
                        elif moves:
                            s = apply_move(s, moves[(steps + seed) % len(moves)].target_slot)
                        else:
                            s = apply_end_turn_actions(s)
                    elif s.phase == "SUBSTEP" and s.pending_substep is not None:
                        if s.pending_substep.kind == "ICE_COFFEE_PICK":
                            s = apply_substep_choice(
                                s,
                                {
                                    "type": "TOGGLE_ICE_COFFEE_SLOT",
                                    "slotIndex": s.pending_substep.eligible_slots[0],
                                },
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


class TestPlayCliEndToEnd(unittest.TestCase):
    def _run_cli(self, *args: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [sys.executable, str(PLAY_CLI_PATH), *args],
            cwd=str(REPO_ROOT),
            capture_output=True,
            text=True,
            check=False,
        )

    def test_cli_compound_turns_pause_on_refill_zero_leak_and_save_debrief(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            session_path = str(Path(tmpdir) / "session_s3.json")
            debrief_out = str(Path(tmpdir) / "transcript_s3.json")

            # 1. Start STANDARD seed 3 session
            r_new = self._run_cli("new", "--session", session_path, "--difficulty", "STANDARD", "--seed", "3")
            self.assertEqual(r_new.returncode, 0, r_new.stderr)
            self.assertIn("PREPARING FOR SHABBAT", r_new.stdout)
            self.assertIn("Abba", r_new.stdout)
            self.assertIn("Legal Actions:", r_new.stdout)
            # Ensure hidden top event card TOOL_42 is NOT leaked when telegraphed_next_event=False
            self.assertNotIn("TOOL_42", r_new.stdout)
            self.assertNotIn("CHORE_19", r_new.stdout)  # Top of chore_deck must not leak!

            # 2. Check status --json contains strictly ObservableState (zero hidden fields)
            r_stat = self._run_cli("status", "--session", session_path, "--json")
            self.assertEqual(r_stat.returncode, 0, r_stat.stderr)
            stat_json = json.loads(r_stat.stdout)
            for forbidden in ("boxed_tools", "boxed_chores", "chore_deck", "event_deck", "boxed_rooms"):
                self.assertNotIn(forbidden, stat_json)
            self.assertEqual(stat_json["unknown_tool_count_in_deck"], 4)
            self.assertEqual(stat_json["known_tools_in_deck"], [0, 0, 0])
            self.assertIsNone(stat_json["top_event_card"])
            self.assertEqual(stat_json["chore_deck_count"], 9)

            # 3. Turn 1 (Abba): compound turn `move 1; end` -> auto-flips TOOL_42 and advances to Nael!
            r_t1 = self._run_cli("act", "--session", session_path, "--seq", "move 1; end")
            self.assertEqual(r_t1.returncode, 0, r_t1.stderr)
            self.assertIn("TOOL_42", r_t1.stdout)  # Revealed on Event flip!
            self.assertIn("Active: Nael", r_t1.stdout)

            # 4. Turn 2 (Nael): `pickup CHORE_24; move 5; end` MUST PAUSE mid-sequence because
            #    pickup CHORE_24 triggers IMMEDIATE refill (CHORE_19) with 1 AP still remaining!
            r_t2a = self._run_cli("act", "--session", session_path, "--seq", "pickup CHORE_24; move 5; end")
            self.assertEqual(r_t2a.returncode, 0, r_t2a.stderr)
            self.assertIn("PAUSED mid-sequence", r_t2a.stdout)
            self.assertIn("CHORE_19", r_t2a.stdout)
            self.assertIn("Active: Nael", r_t2a.stdout)
            self.assertIn("Actions: 1/2", r_t2a.stdout)

            # 5. Finish Nael's turn with trailing `end` after 2nd AP auto-advances -> trailing `end` gracefully ignored!
            r_t2b = self._run_cli("act", "--session", session_path, "--seq", "move 5; end")
            self.assertEqual(r_t2b.returncode, 0, r_t2b.stderr)
            self.assertIn("Ignored trailing 'end'", r_t2b.stdout)
            self.assertIn("SLOW_61", r_t2b.stdout)
            self.assertIn("Active: Mommy", r_t2b.stdout)

            # 6. Invalid command returns exit code 1 and does not corrupt session
            r_bad = self._run_cli("act", "--session", session_path, "--seq", "move 0")
            self.assertEqual(r_bad.returncode, 1)
            self.assertIn("ERROR", r_bad.stdout)

            # 7. Numeric index command works (index 0 on Mommy's turn)
            r_idx = self._run_cli("act", "--session", session_path, "--seq", "0")
            self.assertEqual(r_idx.returncode, 0, r_idx.stderr)

            # 8. Play through to terminal LOST by passing remaining turns
            for _ in range(30):
                st = json.loads(self._run_cli("status", "--session", session_path, "--json").stdout)
                if st["phase"] in ("WON", "LOST"):
                    break
                r_end = self._run_cli("act", "--session", session_path, "--seq", "end")
                self.assertEqual(r_end.returncode, 0, r_end.stderr)

            final_st = json.loads(self._run_cli("status", "--session", session_path, "--json").stdout)
            self.assertEqual(final_st["phase"], "LOST")

            # 9. save-debrief writes clean replayable JSON artifact
            debrief = {
                "fun_rating": 4,
                "tension_rating": 4,
                "clarity_rating": 5,
                "notes": "Parity E2E smoke test",
            }
            r_deb = self._run_cli(
                "save-debrief",
                "--session",
                session_path,
                "--out",
                debrief_out,
                "--debrief-json",
                json.dumps(debrief),
            )
            self.assertEqual(r_deb.returncode, 0, r_deb.stderr)
            saved = json.loads(Path(debrief_out).read_text(encoding="utf-8"))
            self.assertEqual(saved["schema_version"], 1)
            self.assertEqual(saved["seed"], 3)
            self.assertEqual(saved["outcome"]["phase"], "LOST")
            self.assertEqual(saved["debrief"], debrief)
            self.assertGreater(len(saved["command_trace"]), 10)
            self.assertGreater(len(saved["history"]), 10)

    def test_cli_house_rules_telegraphed_forecast_and_priority_mission(self) -> None:
        rs = V3_OFFICIAL_STANDARD.with_overrides(
            name="forecast_priority_test",
            telegraphed_next_event=True,
            priority_leftmost_mission="EOR_CLOCK_FLIP",
        )
        with tempfile.TemporaryDirectory() as tmpdir:
            session_path = str(Path(tmpdir) / "session_hr.json")
            r_new = self._run_cli(
                "new",
                "--session",
                session_path,
                "--difficulty",
                "STANDARD",
                "--seed",
                "3",
                "--ruleset-json",
                json.dumps(rs.to_dict()),
            )
            self.assertEqual(r_new.returncode, 0, r_new.stderr)
            self.assertIn("FRIDAY FORECAST", r_new.stdout)
            self.assertIn("TOOL_42", r_new.stdout)  # Top card legally face-up under Friday Forecast!
            self.assertIn("[PRIORITY!]", r_new.stdout)
            self.assertIn("House Rules:", r_new.stdout)


if __name__ == "__main__":
    unittest.main()
