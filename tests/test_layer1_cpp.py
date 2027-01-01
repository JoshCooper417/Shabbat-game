"""Ring 1 Layer 1 tests: Wave 10 golden regression, strict JSON configs,
thread invariance, telemetry/trace invariants, C++ internal invariants/fuzzing,
and --text-play CLIs.

Pure Python 3.12 stdlib unittest suite (zero external dependencies).
"""

from __future__ import annotations

import json
import os
import re
import subprocess
import tempfile
import unittest
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
SHABBAT_LAB = REPO_ROOT / "sim_cpp" / "build" / "shabbat_lab"
SHABBAT_TEST = REPO_ROOT / "sim_cpp" / "build" / "shabbat_test"
GREMLIN_AZ = REPO_ROOT / "sim_cpp" / "build" / "shabbat_gremlin_az"
COOP_MODEL = REPO_ROOT / "sim" / "runs" / "wave10" / "maz2_gen4_coop.bin"
GREM_MODEL = REPO_ROOT / "sim" / "runs" / "wave10" / "gaz2_gen22_gremlin.bin"
GOLDEN_PATH = REPO_ROOT / "tests" / "fixtures" / "wave10_golden_20.json"

GREM_SUBSET_RE = re.compile(
    r"\[AB=(\d+)/(\d+)\s+NA=(\d+)/(\d+)\s+MO=(\d+)/(\d+)\s+ME=(\d+)/(\d+)\]"
)


def _run(args: list[str], stdin_text: str | None = None, timeout: int = 120) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        args,
        cwd=str(REPO_ROOT),
        input=stdin_text,
        capture_output=True,
        text=True,
        timeout=timeout,
    )


def _write_json(tmp_dir: str, name: str, payload: Any) -> str:
    p = Path(tmp_dir) / name
    p.write_text(json.dumps(payload), encoding="utf-8")
    return str(p)


def _validate_step_trace_tuple(tc: unittest.TestCase, tup: Any, label: str) -> None:
    tc.assertIsInstance(tup, list, f"{label}: trace must be list")
    tc.assertEqual(len(tup), 7, f"{label}: expected 7-tuple, got {tup}")
    q_best, q_2nd, q_top50, q_cas, n_legal, h_pi, n_cushion = tup
    for name, val in [("q_best", q_best), ("q_2nd", q_2nd), ("q_top50", q_top50)]:
        tc.assertIsInstance(val, (int, float), f"{label}: {name} not numeric")
        tc.assertGreaterEqual(val, 0.0, f"{label}: {name}={val} < 0")
        tc.assertLessEqual(val, 1.0, f"{label}: {name}={val} > 1")
    tc.assertGreaterEqual(q_best, q_2nd - 1e-6, f"{label}: q_best < q_2nd ({q_best} < {q_2nd})")
    tc.assertGreaterEqual(q_best, q_top50 - 1e-6, f"{label}: q_best < q_top50 ({q_best} < {q_top50})")
    tc.assertIsInstance(q_cas, (int, float), f"{label}: q_cas not numeric")
    tc.assertTrue(
        q_cas == -1.0 or (0.0 <= q_cas <= 1.0),
        f"{label}: q_cas={q_cas} must be -1.0 or in [0, 1]",
    )
    tc.assertIsInstance(n_legal, int, f"{label}: n_legal must be int")
    tc.assertGreaterEqual(n_legal, 1, f"{label}: n_legal < 1")
    tc.assertIsInstance(h_pi, (int, float), f"{label}: h_pi not numeric")
    tc.assertGreaterEqual(h_pi, 0.0, f"{label}: h_pi < 0")
    tc.assertIsInstance(n_cushion, int, f"{label}: n_cushion must be int")
    tc.assertGreaterEqual(n_cushion, 0, f"{label}: n_cushion < 0")
    if n_legal == 1:
        tc.assertEqual(h_pi, 0.0, f"{label}: single legal action must have h_pi == 0.0")
        tc.assertEqual(n_cushion, 0, f"{label}: single legal action must have n_cushion == 0")


class TestWave10GoldenRegression(unittest.TestCase):
    """Exact 20-seed regression check against untouched commit 767583f."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.assertTrue_ok = GOLDEN_PATH.is_file()
        if not cls.assertTrue_ok:
            raise FileNotFoundError(f"Missing golden snapshot: {GOLDEN_PATH}")
        cls.golden = json.loads(GOLDEN_PATH.read_text(encoding="utf-8"))

    def _check_coop(self, key: str, difficulty: str) -> None:
        exp = self.golden[key]
        with tempfile.TemporaryDirectory() as td:
            out = str(Path(td) / f"{key}.json")
            res = _run([
                str(SHABBAT_LAB), "eval",
                "--ruleset", "crunch3_only_final",
                "--difficulty", difficulty,
                "--policy", "master",
                "--model", str(COOP_MODEL),
                "--sims", str(exp["sims"]),
                "--expectimax", str(exp["expectimax"]),
                "--seed-start", str(exp["seed_start"]),
                "--seed-end", str(exp["seed_end"]),
                "--threads", "4",
                "--out", out,
            ])
            self.assertEqual(res.returncode, 0, f"{key} failed:\n{res.stderr}\n{res.stdout}")
            data = json.loads(Path(out).read_text(encoding="utf-8"))
        sc = data["scorecard"]
        self.assertEqual(sc["wins"], exp["wins"], f"{key} wins mismatch")
        self.assertEqual(sc["avg_rounds"], exp["avg_rounds"], f"{key} avg_rounds mismatch")
        actual_rows = [
            {
                "seed": r["seed"],
                "won": r["won"],
                "rounds_played": r["rounds_played"],
                "missions_done": r["missions_done"],
                "loss_category": r["loss_category"],
            }
            for r in data["rows"]
        ]
        self.assertEqual(actual_rows, exp["rows"], f"{key} per-seed rows mismatch")

    def test_coop_standard_golden_20(self) -> None:
        self._check_coop("coop_std", "STANDARD")

    def test_coop_hard_golden_20(self) -> None:
        self._check_coop("coop_hard", "HARD")

    def test_gremlin_10m_golden_20(self) -> None:
        exp = self.golden["gremlin_10m"]
        with tempfile.TemporaryDirectory() as td:
            out = str(Path(td) / "grem.json")
            res = _run([
                str(GREMLIN_AZ), "--eval",
                "--rhythm", "end3",
                "--grem-plays", "3",
                "--balagan", "5",
                "--clocks", "6",
                "--start-tools", "2",
                "--tool-on-tc", "1",
                "--box-aviel", "1",
                "--allow-lure", "0",
                "--missions", "10",
                "--model", str(GREM_MODEL),
                "--team-sims", str(exp["team_sims"]),
                "--grem-sims", str(exp["grem_sims"]),
                "--seeds", str(exp["seed_start"]), str(exp["count"]),
                "--threads", "4",
                "--out", out,
            ])
            self.assertEqual(res.returncode, 0, f"gremlin eval failed:\n{res.stderr}\n{res.stdout}")
            data = json.loads(Path(out).read_text(encoding="utf-8"))
        for k in [
            "team_wins",
            "gremlin_wins",
            "loss_shabbat_clock",
            "loss_total_balagan",
            "avg_rounds",
            "avg_missions_done",
            "avg_blocked_end",
        ]:
            self.assertEqual(data[k], exp[k], f"gremlin_10m {k} mismatch")

        m = GREM_SUBSET_RE.search(res.stdout)
        self.assertIsNotNone(m, f"Missing subset breakdown in stdout: {res.stdout!r}")
        assert m is not None
        actual_wins = [int(m.group(1)), int(m.group(3)), int(m.group(5)), int(m.group(7))]
        actual_cnts = [int(m.group(2)), int(m.group(4)), int(m.group(6)), int(m.group(8))]
        self.assertEqual(actual_wins, exp["subset_wins"], "gremlin_10m subset_wins mismatch")
        self.assertEqual(actual_cnts, exp["subset_counts"], "gremlin_10m subset_counts mismatch")


class TestStrictJsonConfigCoop(unittest.TestCase):
    """Fail-fast schema validation & lossless round-trip for Co-op RuleSet JSON."""

    def _assert_rejected_dump(self, payload: Any, desc: str) -> None:
        with tempfile.TemporaryDirectory() as td:
            if isinstance(payload, str):
                p = Path(td) / "bad.json"
                p.write_text(payload, encoding="utf-8")
                cfg_path = str(p)
            else:
                cfg_path = _write_json(td, "bad.json", payload)
            res = _run([str(SHABBAT_LAB), "dump-ruleset", "--ruleset-json", cfg_path])
            self.assertNotEqual(res.returncode, 0, f"Expected non-zero exit for {desc}, stdout={res.stdout!r}")
            self.assertNotIn("Unknown command", res.stderr, f"Unexpected Unknown command for {desc}: {res.stderr!r}")
            self.assertNotIn("Usage:", res.stderr, f"Unexpected Usage for {desc}: {res.stderr!r}")

    def test_rejects_unknown_and_cross_mode_keys(self) -> None:
        self._assert_rejected_dump({"clock_len": 6}, "cross-mode key clock_len")
        self._assert_rejected_dump({"bogus_key": 1}, "unknown key bogus_key")

    def test_rejects_invalid_enums(self) -> None:
        for field in [
            "difficulty",
            "refill_timing",
            "zone_overflow_rule",
            "clean_house_to_win",
            "reshuffle_penalty",
            "priority_leftmost_mission",
        ]:
            self._assert_rejected_dump({field: "INVALID_ENUM_VALUE"}, f"invalid enum for {field}")

    def test_rejects_float_as_int_and_type_mismatches(self) -> None:
        self._assert_rejected_dump({"total_chores": 14.5}, "float total_chores")
        self._assert_rejected_dump({"box_time_flies": "true"}, "string bool box_time_flies")
        self._assert_rejected_dump({"total_chores": "14"}, "string int total_chores")

    def test_rejects_out_of_bounds_values(self) -> None:
        cases = [
            {"total_chores": 3},
            {"total_chores": 19},
            {"clock_length": 1},
            {"clock_length": 11},
            {"clock_length": 6, "event_draw_on_clock_remaining": 9},
            {"end_of_round_blocked_tax_threshold": 0},
            {"end_of_round_blocked_tax_threshold": 10},
            {"chore_row_target": 0},
            {"total_chores": 10, "chore_row_target": 15},
            {"max_aviel_in_play": 4},
        ]
        for c in cases:
            self._assert_rejected_dump(c, f"out of bounds {c}")

    def test_rejects_card_conservation_violations(self) -> None:
        self._assert_rejected_dump(
            {"starting_toolbox_count": 6, "event_deck_tool_count": 6, "max_aviel_in_play": 3},
            "tools sum 12 > 10",
        )
        self._assert_rejected_dump(
            {"starting_toolbox_count": 4, "toolbox_cap": 2},
            "starting_toolbox_count > toolbox_cap",
        )

    def test_rejects_invalid_duplicate_overlapping_slots(self) -> None:
        self._assert_rejected_dump({"starting_clutter_slots": [1, 1]}, "duplicate clutter slots")
        self._assert_rejected_dump({"starting_clutter_slots": [9]}, "slot index 9 out of range")
        self._assert_rejected_dump(
            {"starting_clutter_slots": [4], "starting_blocked_slots": [4]},
            "overlapping clutter and blocked slot 4",
        )

    def test_rejects_trailing_garbage(self) -> None:
        self._assert_rejected_dump('{"total_chores": 14} trailing', "trailing garbage")

    def test_rejects_bad_json_in_eval_and_oracle(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            bad = _write_json(td, "bad.json", {"clock_len": 6})
            r_eval = _run([
                str(SHABBAT_LAB), "eval", "--ruleset-json", bad,
                "--policy", "casual", "--seed-start", "1001", "--seed-end", "1001",
            ])
            self.assertNotEqual(r_eval.returncode, 0, "eval must reject unknown key clock_len")
            r_or = _run([
                str(SHABBAT_LAB), "oracle", "--ruleset-json", bad,
                "--seed-start", "1001", "--seed-end", "1001", "--beam1", "50", "--beam2", "0",
            ])
            self.assertNotEqual(r_or.returncode, 0, "oracle must reject unknown key clock_len")

    def test_rejects_unknown_flags_and_oob_cli_overrides(self) -> None:
        cases = [
            (
                [str(SHABBAT_LAB), "eval", "--ruleset", "crunch3_only_final", "--policy", "casual",
                 "--seed-start", "1001", "--seed-end", "1001", "--bogus-flag", "1"],
                "lab eval unknown flag",
            ),
            (
                [str(SHABBAT_LAB), "eval", "--ruleset", "crunch3_only_final", "--policy", "casual",
                 "--seed-start", "1001", "--seed-end", "1001", "--missions", "99"],
                "lab eval oob missions",
            ),
            (
                [str(SHABBAT_LAB), "eval", "--ruleset", "crunch3_only_final", "--policy", "casual",
                 "--seed-start", "1001", "--seed-end", "1001", "--clocks", "262"],
                "lab eval wraparound clocks",
            ),
            (
                [str(SHABBAT_LAB), "oracle", "--ruleset", "crunch3_only_final",
                 "--seed-start", "1001", "--seed-end", "1001", "--beam1", "50", "--beam2", "0",
                 "--bogus-flag", "1"],
                "lab oracle unknown flag",
            ),
            (
                [str(SHABBAT_LAB), "oracle", "--ruleset", "crunch3_only_final",
                 "--seed-start", "1001", "--seed-end", "1001", "--beam1", "50", "--beam2", "0",
                 "--missions", "99"],
                "lab oracle oob missions",
            ),
            (
                [str(GREMLIN_AZ), "--eval", "--missions", "10", "--team-policy", "heur",
                 "--grem-policy", "heur", "--seeds", "1001", "1", "--bogus-flag", "1"],
                "grem eval unknown flag",
            ),
            (
                [str(GREMLIN_AZ), "--eval", "--missions", "99", "--team-policy", "heur",
                 "--grem-policy", "heur", "--seeds", "1001", "1"],
                "grem eval oob missions",
            ),
            (
                [str(GREMLIN_AZ), "--eval", "--missions", "10", "--clocks", "262",
                 "--team-policy", "heur", "--grem-policy", "heur", "--seeds", "1001", "1"],
                "grem eval wraparound clocks",
            ),
        ]
        for cmd, desc in cases:
            res = _run(cmd)
            self.assertGreater(res.returncode, 0, f"{desc}: expected 0 < rc < 128, got {res.returncode}")
            self.assertLess(res.returncode, 128, f"{desc}: expected 0 < rc < 128, got {res.returncode}")
            self.assertIn("ERROR:", res.stderr, f"{desc}: missing ERROR: in stderr={res.stderr!r}")


    def test_lossless_roundtrip_all_35_fields(self) -> None:
        custom = {
            "name": "roundtrip_custom",
            "difficulty": "HARD",
            "total_chores": 16,
            "chore_row_target": 5,
            "refill_timing": "END_OF_TURN",
            "clock_length": 7,
            "starting_clutter_slots": [0, 4, 8],
            "starting_blocked_slots": [2, 6],
            "setup_slowdown_flips": 2,
            "starting_toolbox_count": 3,
            "event_deck_tool_count": 5,
            "max_aviel_in_play": 2,
            "toolbox_cap": 4,
            "box_time_flies": True,
            "helpers_start_together_slot": 4,
            "zone_blocked_lockout": True,
            "max_blocked_meltdown": 5,
            "zone_overflow_rule": "NEXT_CLEAR_SCAN",
            "clean_house_to_win": "MAX_2_BLOCKED",
            "errand_carry_limit": 2,
            "event_draw_on_clock_remaining": 3,
            "extra_event_on_mekimi_turn": True,
            "end_of_round_blocked_tax_threshold": 4,
            "reshuffle_penalty": "BONUS_SLOWDOWN",
            "telegraphed_next_event": True,
            "priority_leftmost_mission": "EOR_EXTRA_EVENT",
            "blocked_stops_movement": True,
            "balagan_spillover": True,
            "one_more_thing": True,
            "baton_pass": True,
            "rush_hour_surge": True,
            "double_or_nothing": True,
            "final_sprint_boost": True,
            "buddy_tidy_free": True,
            "calm_cleanup": True,
        }
        self.assertEqual(len(custom), 35)
        with tempfile.TemporaryDirectory() as td:
            p1 = _write_json(td, "c1.json", custom)
            r1 = _run([str(SHABBAT_LAB), "dump-ruleset", "--ruleset-json", p1])
            self.assertEqual(r1.returncode, 0, f"dump-ruleset 1 failed: {r1.stderr}")
            dumped1 = json.loads(r1.stdout)
            p2 = _write_json(td, "c2.json", dumped1)
            r2 = _run([str(SHABBAT_LAB), "dump-ruleset", "--ruleset-json", p2])
            self.assertEqual(r2.returncode, 0, f"dump-ruleset 2 failed: {r2.stderr}")
            dumped2 = json.loads(r2.stdout)
        self.assertEqual(dumped1, custom)
        self.assertEqual(dumped2, dumped1)

    def test_eval_and_oracle_honor_ruleset_json(self) -> None:
        custom = {"name": "easy_probe", "total_chores": 6, "clock_length": 8}
        with tempfile.TemporaryDirectory() as td:
            cfg = _write_json(td, "easy.json", custom)
            out_e = str(Path(td) / "eval.json")
            r_eval = _run([
                str(SHABBAT_LAB), "eval", "--ruleset-json", cfg,
                "--policy", "casual", "--seed-start", "1001", "--seed-end", "1002",
                "--out", out_e,
            ])
            self.assertEqual(r_eval.returncode, 0, f"eval failed: {r_eval.stderr}")
            edata = json.loads(Path(out_e).read_text(encoding="utf-8"))
            self.assertIn("ruleset_config", edata)
            self.assertEqual(edata["ruleset_config"]["total_chores"], 6)
            self.assertEqual(edata["ruleset_config"]["clock_length"], 8)
            for row in edata["rows"]:
                self.assertEqual(row["missions_total"], 6)
                self.assertEqual(row["clock_length"], 8)

            out_o = str(Path(td) / "oracle.json")
            r_or = _run([
                str(SHABBAT_LAB), "oracle", "--ruleset-json", cfg,
                "--seed-start", "1001", "--seed-end", "1002",
                "--beam1", "200", "--beam2", "0", "--out", out_o,
            ])
            self.assertEqual(r_or.returncode, 0, f"oracle failed: {r_or.stderr}")
            odata = json.loads(Path(out_o).read_text(encoding="utf-8"))
            for row in odata["rows"]:
                self.assertEqual(row["total_missions"], 6)


class TestStrictJsonConfigGremlin(unittest.TestCase):
    """Fail-fast schema validation, widened balagan_limit [3,7], and round-trip for Gremlin."""

    def _assert_rejected_dump(self, payload: Any, desc: str) -> None:
        with tempfile.TemporaryDirectory() as td:
            cfg_path = _write_json(td, "bad.json", payload)
            res = _run([str(GREMLIN_AZ), "--dump-config", "--config-json", cfg_path])
            self.assertNotEqual(res.returncode, 0, f"Expected non-zero exit for {desc}, stdout={res.stdout!r}")
            self.assertNotIn("Unknown command", res.stderr, f"Unexpected Unknown command for {desc}: {res.stderr!r}")
            self.assertNotIn("Usage:", res.stderr, f"Unexpected Usage for {desc}: {res.stderr!r}")

    def test_rejects_unknown_and_cross_mode_keys(self) -> None:
        self._assert_rejected_dump({"clock_length": 6}, "cross-mode key clock_length")
        self._assert_rejected_dump({"bogus": 1}, "unknown key bogus")

    def test_rejects_invalid_rhythm_json_and_cli(self) -> None:
        self._assert_rejected_dump({"rhythm": "bogus"}, "invalid rhythm string in JSON")
        res = _run([
            str(GREMLIN_AZ), "--eval", "--rhythm", "bogus",
            "--missions", "10", "--team-policy", "heur", "--grem-policy", "heur",
            "--seeds", "1001", "1",
        ])
        self.assertNotEqual(res.returncode, 0, "CLI --rhythm bogus must fail-fast")

    def test_rejects_float_as_int_and_wrong_types(self) -> None:
        self._assert_rejected_dump({"clock_len": 5.5}, "float clock_len")
        self._assert_rejected_dump({"box_aviel": "yes"}, "string bool box_aviel")

    def test_rejects_out_of_bounds(self) -> None:
        for bad in [
            {"total_chores": 3},
            {"total_chores": 19},
            {"clock_len": 3},
            {"clock_len": 9},
            {"balagan_limit": 2},
            {"balagan_limit": 8},
            {"start_tools": 0},
            {"start_tools": 4},
            {"grem_plays": 1},
            {"grem_plays": 4},
        ]:
            self._assert_rejected_dump(bad, f"out of bounds {bad}")

    def test_rejects_non_canonical_rhythm_grem_plays_pairs(self) -> None:
        for rhythm, gp in [("end2", 3), ("end3", 2), ("raw", 2), ("inter2", 3)]:
            self._assert_rejected_dump(
                {"rhythm": rhythm, "grem_plays": gp},
                f"non-canonical ({rhythm}, {gp})",
            )

    def test_widened_balagan_limit_3_and_7_roundtrip(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            for bal in (3, 7):
                cfg = {"balagan_limit": bal}
                p = _write_json(td, f"bal_{bal}.json", cfg)
                r = _run([str(GREMLIN_AZ), "--dump-config", "--config-json", p])
                self.assertEqual(r.returncode, 0, f"balagan_limit={bal} failed: {r.stderr}")
                d = json.loads(r.stdout)
                self.assertEqual(d["balagan_limit"], bal, f"balagan_limit={bal} was clamped to {d['balagan_limit']}")

    def test_lossless_roundtrip_all_9_fields(self) -> None:
        custom = {
            "total_chores": 9,
            "rhythm": "end2",
            "balagan_limit": 6,
            "clock_len": 7,
            "start_tools": 3,
            "grem_plays": 2,
            "tool_on_team_chore": False,
            "box_aviel": False,
            "allow_lure": True,
        }
        self.assertEqual(len(custom), 9)
        with tempfile.TemporaryDirectory() as td:
            p1 = _write_json(td, "g1.json", custom)
            r1 = _run([str(GREMLIN_AZ), "--dump-config", "--config-json", p1])
            self.assertEqual(r1.returncode, 0, f"dump-config 1 failed: {r1.stderr}")
            d1 = json.loads(r1.stdout)
            p2 = _write_json(td, "g2.json", d1)
            r2 = _run([str(GREMLIN_AZ), "--dump-config", "--config-json", p2])
            self.assertEqual(r2.returncode, 0, f"dump-config 2 failed: {r2.stderr}")
            d2 = json.loads(r2.stdout)
        self.assertEqual(d1, custom)
        self.assertEqual(d2, d1)


class TestThreadInvarianceDeterminism(unittest.TestCase):
    """Same seeds at -j 1 and -j 4 must produce bit-identical outcomes and traces."""

    def test_coop_threads_1_vs_4_bit_identical(self) -> None:
        results = {}
        with tempfile.TemporaryDirectory() as td:
            for nt in (1, 4):
                out = str(Path(td) / f"coop_t{nt}.json")
                res = _run([
                    str(SHABBAT_LAB), "eval",
                    "--ruleset", "crunch3_only_final",
                    "--difficulty", "STANDARD",
                    "--policy", "master",
                    "--model", str(COOP_MODEL),
                    "--sims", "40",
                    "--expectimax", "0",
                    "--trace-metrics", "1",
                    "--seed-start", "1001",
                    "--seed-end", "1005",
                    "--threads", str(nt),
                    "--out", out,
                ])
                self.assertEqual(res.returncode, 0, f"coop -j {nt} failed: {res.stderr}")
                results[nt] = json.loads(Path(out).read_text(encoding="utf-8"))
        self.assertEqual(results[1]["seed_wins"], results[4]["seed_wins"])
        for r1, r4 in zip(results[1]["rows"], results[4]["rows"]):
            self.assertEqual(r1["v_r"], r4["v_r"], f"seed {r1['seed']} v_r mismatch")
            self.assertEqual(r1["step_traces"], r4["step_traces"], f"seed {r1['seed']} step_traces mismatch")

    def test_gremlin_threads_1_vs_4_bit_identical(self) -> None:
        results = {}
        with tempfile.TemporaryDirectory() as td:
            for nt in (1, 4):
                out = str(Path(td) / f"grem_t{nt}.json")
                res = _run([
                    str(GREMLIN_AZ), "--eval",
                    "--rhythm", "end3", "--grem-plays", "3", "--balagan", "5",
                    "--clocks", "6", "--start-tools", "2", "--tool-on-tc", "1",
                    "--box-aviel", "1", "--allow-lure", "0", "--missions", "10",
                    "--model", str(GREM_MODEL),
                    "--team-sims", "40", "--grem-sims", "40",
                    "--trace-metrics", "1",
                    "--seeds", "1001", "5",
                    "--threads", str(nt),
                    "--out", out,
                ])
                self.assertEqual(res.returncode, 0, f"grem -j {nt} failed: {res.stderr}")
                results[nt] = json.loads(Path(out).read_text(encoding="utf-8"))
        self.assertEqual(results[1]["seed_wins"], results[4]["seed_wins"])
        for r1, r4 in zip(results[1]["rows"], results[4]["rows"]):
            self.assertEqual(r1["v_r"], r4["v_r"], f"seed {r1['seed']} v_r mismatch")
            self.assertEqual(r1["v_r_grem"], r4["v_r_grem"], f"seed {r1['seed']} v_r_grem mismatch")
            self.assertEqual(r1["team_traces"], r4["team_traces"], f"seed {r1['seed']} team_traces mismatch")
            self.assertEqual(r1["grem_traces"], r4["grem_traces"], f"seed {r1['seed']} grem_traces mismatch")


class TestTelemetryAndTraceInvariants(unittest.TestCase):
    """Exact telemetry schemas, 0-indexed v_r[], step trace bounds, and --summary-only."""

    def test_coop_trace_metrics_standard_and_spare_tiebreak(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            out = str(Path(td) / "coop_tr.json")
            res = _run([
                str(SHABBAT_LAB), "eval",
                "--ruleset", "crunch3_only_final", "--difficulty", "STANDARD",
                "--policy", "master", "--model", str(COOP_MODEL),
                "--sims", "60", "--expectimax", "1",
                "--trace-metrics", "1", "--spare-tiebreak", "1",
                "--seed-start", "1001", "--seed-end", "1005",
                "--threads", "4", "--out", out,
            ])
            self.assertEqual(res.returncode, 0, f"coop trace eval failed: {res.stderr}")
            data = json.loads(Path(out).read_text(encoding="utf-8"))
            self.assertEqual(data["sims"], 60)
            self.assertIs(data["expectimax"], True)
            self.assertIs(data["spare_tiebreak"], True)
            self.assertIs(data["trace_metrics"], True)
            self.assertIn("int8", data)
            self.assertIsInstance(data["int8"], bool)
            self.assertIn("maz2_gen4_coop.bin", data["model_path"])
            self.assertEqual(
                data["model_sha256"],
                "87f57f30f3be3d08cdda7880d9141917a678f4733ff20d882317c6758ce8fc71",
            )
            self.assertEqual(len(data["seed_wins"]), 5)
            self.assertEqual(data["seed_wins"], [1 if r["won"] else 0 for r in data["rows"]])
            for r in data["rows"]:
                vr = r["v_r"]
                self.assertEqual(len(vr), r["rounds_played"], f"seed {r['seed']}: len(v_r) != rounds_played")
                for v in vr:
                    self.assertGreaterEqual(v, 0.0)
                    self.assertLessEqual(v, 1.0)
                self.assertIsInstance(r["n_forced_win_steps"], int)
                self.assertIsInstance(r["n_expectimax_steps"], int)
                self.assertIsInstance(r["n_cas_fpu_fallback"], int)
                self.assertGreaterEqual(r["n_cas_fpu_fallback"], 0)
                self.assertIsInstance(r["n_qcas_gt_qbest"], int)
                self.assertGreaterEqual(r["n_qcas_gt_qbest"], 0)
                for idx, tup in enumerate(r["step_traces"]):
                    _validate_step_trace_tuple(self, tup, f"coop s={r['seed']} step={idx}")

            # Oracle provenance fields
            out_o = str(Path(td) / "coop_or.json")
            res_o = _run([
                str(SHABBAT_LAB), "oracle",
                "--ruleset", "crunch3_only_final", "--difficulty", "STANDARD",
                "--seed-start", "1001", "--seed-end", "1002",
                "--beam1", "100", "--beam2", "0", "--threads", "2", "--out", out_o,
            ])
            self.assertEqual(res_o.returncode, 0, f"coop oracle failed: {res_o.stderr}")
            odata = json.loads(Path(out_o).read_text(encoding="utf-8"))
            self.assertIn("ruleset_config", odata)
            self.assertEqual(odata["ruleset_config"]["name"], "crunch3_only_final")
            self.assertEqual(odata["seed_start"], 1001)
            self.assertEqual(odata["seed_end"], 1002)

            # --summary-only 1
            out_s = str(Path(td) / "coop_sum.json")
            res_s = _run([
                str(SHABBAT_LAB), "eval",
                "--ruleset", "crunch3_only_final", "--difficulty", "STANDARD",
                "--policy", "master", "--model", str(COOP_MODEL),
                "--sims", "40", "--expectimax", "0",
                "--summary-only", "1",
                "--seed-start", "1001", "--seed-end", "1003",
                "--threads", "2", "--out", out_s,
            ])
            self.assertEqual(res_s.returncode, 0, f"coop summary-only failed: {res_s.stderr}")
            sdata = json.loads(Path(out_s).read_text(encoding="utf-8"))
            self.assertNotIn("rows", sdata)
            self.assertIn("scorecard", sdata)
            self.assertIn("seed_wins", sdata)
            self.assertIn("ruleset_config", sdata)

    def test_coop_trace_metrics_baton_pass_round_boundaries(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            cfg = _write_json(td, "baton.json", {"name": "baton_tr", "baton_pass": True, "total_chores": 10, "clock_length": 7})
            out = str(Path(td) / "baton_tr.json")
            res = _run([
                str(SHABBAT_LAB), "eval",
                "--ruleset-json", cfg,
                "--policy", "master", "--model", str(COOP_MODEL),
                "--sims", "40", "--expectimax", "0",
                "--trace-metrics", "1",
                "--seed-start", "1001", "--seed-end", "1003",
                "--threads", "3", "--out", out,
            ])
            self.assertEqual(res.returncode, 0, f"baton_pass trace eval failed: {res.stderr}")
            data = json.loads(Path(out).read_text(encoding="utf-8"))
            for r in data["rows"]:
                self.assertEqual(len(r["v_r"]), r["rounds_played"], f"baton_pass s={r['seed']} len(v_r) != rounds_played")
                for v in r["v_r"]:
                    self.assertGreaterEqual(v, 0.0)
                    self.assertLessEqual(v, 1.0)

    def test_gremlin_trace_metrics_policies_and_summary_only(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            out = str(Path(td) / "grem_tr.json")
            res = _run([
                str(GREMLIN_AZ), "--eval",
                "--rhythm", "end3", "--grem-plays", "3", "--balagan", "5",
                "--clocks", "6", "--start-tools", "2", "--tool-on-tc", "1",
                "--box-aviel", "1", "--allow-lure", "0", "--missions", "10",
                "--model", str(GREM_MODEL),
                "--team-sims", "40", "--grem-sims", "40",
                "--trace-metrics", "1",
                "--seeds", "1001", "8",
                "--threads", "4", "--out", out,
            ])
            self.assertEqual(res.returncode, 0, f"grem trace eval failed: {res.stderr}")
            data = json.loads(Path(out).read_text(encoding="utf-8"))
            self.assertIs(data["trace_metrics"], True)
            self.assertIn("gaz2_gen22_gremlin.bin", data["model_path"])
            self.assertEqual(
                data["model_sha256"],
                "1454c32da81b2deb417038355e1ad22f22538b897c07770f62d4f98d36ec5a18",
            )
            self.assertEqual(len(data["seed_wins"]), 8)
            self.assertEqual(data["subset_counts"], [2, 2, 2, 2])
            self.assertEqual(len(data["subset_wins"]), 4)
            self.assertEqual(len(data["subset_wrs"]), 4)

            he = data["helper_equity"]
            for k in [
                "abba_solo_cleanups_per_game",
                "abba_clutter_guards_per_game",
                "nael_learning_towers_per_game",
                "mommy_free_errands_per_game",
                "mommy_cluttered_errands_per_game",
                "mekimi_turbo_crawls_per_game",
            ]:
                self.assertIn(k, he, f"Missing helper_equity.{k}")

            tu = data["tool_usage"]
            for k in ["ice_coffee_per_game", "snack_summons_per_game", "aviel_per_game"]:
                self.assertIn(k, tu, f"Missing tool_usage.{k}")

            for r in data["rows"]:
                self.assertGreater(r["layout_score"], 0.0)
                self.assertEqual(len(r["v_r"]), r["rounds_played"], f"grem s={r['seed']} len(v_r) != rounds_played")
                self.assertIsInstance(r["n_team_cas_fpu"], int)
                self.assertGreaterEqual(r["n_team_cas_fpu"], 0)
                self.assertIsInstance(r["n_grem_cas_fpu"], int)
                self.assertGreaterEqual(r["n_grem_cas_fpu"], 0)
                self.assertIsInstance(r["n_qcas_gt_qbest"], int)
                self.assertGreaterEqual(r["n_qcas_gt_qbest"], 0)
                for v in r["v_r"]:
                    self.assertGreaterEqual(v, 0.0)
                    self.assertLessEqual(v, 1.0)
                for v in r["v_r_grem"]:
                    self.assertGreaterEqual(v, 0.0)
                    self.assertLessEqual(v, 1.0)
                if r["rounds_played"] >= 2:
                    self.assertGreaterEqual(len(r["v_r_grem"]), 1)
                for idx, tup in enumerate(r["team_traces"]):
                    _validate_step_trace_tuple(self, tup, f"grem team s={r['seed']} step={idx}")
                for idx, tup in enumerate(r["grem_traces"]):
                    _validate_step_trace_tuple(self, tup, f"grem grem s={r['seed']} step={idx}")

            # Policy modes: random, mixed, grem random
            for tp, gp in [("random", "heur"), ("mixed", "az"), ("heur", "random")]:
                pout = str(Path(td) / f"grem_{tp}_{gp}.json")
                rp = _run([
                    str(GREMLIN_AZ), "--eval",
                    "--missions", "10", "--model", str(GREM_MODEL),
                    "--team-policy", tp, "--grem-policy", gp,
                    "--team-sims", "20", "--grem-sims", "20",
                    "--seeds", "1001", "4", "--threads", "2", "--out", pout,
                ])
                self.assertEqual(rp.returncode, 0, f"grem policy {tp}/{gp} failed: {rp.stderr}")

            # --summary-only 1
            out_s = str(Path(td) / "grem_sum.json")
            rs = _run([
                str(GREMLIN_AZ), "--eval",
                "--missions", "10", "--model", str(GREM_MODEL),
                "--team-sims", "20", "--grem-sims", "20",
                "--summary-only", "1",
                "--seeds", "1001", "4", "--threads", "2", "--out", out_s,
            ])
            self.assertEqual(rs.returncode, 0, f"grem summary-only failed: {rs.stderr}")
            sdata = json.loads(Path(out_s).read_text(encoding="utf-8"))
            self.assertNotIn("rows", sdata)
            self.assertIn("seed_wins", sdata)
            self.assertIn("config_json", sdata)


class TestCppInternalInvariantsAndFuzzing(unittest.TestCase):
    """C++ internal unit tests and 50-config conservation + zero-cheating fuzzers."""

    def test_coop_phase1a_internal_tests(self) -> None:
        res = _run([str(SHABBAT_TEST), "--phase1a-tests"])
        self.assertEqual(res.returncode, 0, f"shabbat_test --phase1a-tests failed:\n{res.stderr}\n{res.stdout}")
        self.assertIn("[PASS]", res.stdout)

    def test_coop_fuzz_50_configs(self) -> None:
        res = _run([str(SHABBAT_TEST), "--fuzz-configs", "50"])
        self.assertEqual(res.returncode, 0, f"shabbat_test --fuzz-configs 50 failed:\n{res.stderr}\n{res.stdout}")
        self.assertIn("[PASS]", res.stdout)

    def test_gremlin_fuzz_50_configs(self) -> None:
        res = _run([str(GREMLIN_AZ), "--fuzz-configs", "50"])
        self.assertEqual(res.returncode, 0, f"gremlin_az --fuzz-configs 50 failed:\n{res.stderr}\n{res.stdout}")
        self.assertIn("[PASS]", res.stdout)


class TestTextPlayCLI(unittest.TestCase):
    """Lightweight observable-only --text-play CLIs for Ring 3 blind agent playtester."""

    def test_coop_text_play_session_and_stdin(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            cfg = _write_json(td, "rs.json", {"total_chores": 12, "clock_length": 6})
            sess = str(Path(td) / "coop.sess")

            r_init = _run([
                str(SHABBAT_LAB), "text-play",
                "--ruleset-json", cfg, "--seed", "1001", "--session", sess,
            ])
            self.assertEqual(r_init.returncode, 0, f"coop text-play init failed: {r_init.stderr}")
            self.assertLess(len(r_init.stdout), 2000, "coop text-play output exceeds ~300-token budget")
            self.assertIn("0:", r_init.stdout, "missing numbered legal moves starting at 0:")
            lower = r_init.stdout.lower()
            self.assertNotIn("chore_deck", lower)
            self.assertNotIn("event_deck", lower)

            r_bad = _run([
                str(SHABBAT_LAB), "text-play", "--session", sess, "--move", "999",
            ])
            self.assertNotEqual(r_bad.returncode, 0, "invalid move 999 must exit non-zero")

            r_ok = _run([
                str(SHABBAT_LAB), "text-play", "--session", sess, "--move", "0",
            ])
            self.assertEqual(r_ok.returncode, 0, f"valid move 0 failed: {r_ok.stderr}")

            # Stdin-piped interactive mode
            r_pipe = _run(
                [str(SHABBAT_LAB), "text-play", "--ruleset-json", cfg, "--seed", "1002"],
                stdin_text="0\nquit\n",
            )
            self.assertEqual(r_pipe.returncode, 0, f"coop text-play stdin failed: {r_pipe.stderr}")
            self.assertIn("0:", r_pipe.stdout)

    def test_gremlin_text_play_both_sides(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            cfg = _write_json(td, "gc.json", {"total_chores": 10, "rhythm": "end3", "grem_plays": 3})

            # Side: team (must NOT leak Gremlin hand cards)
            sess_t = str(Path(td) / "gt.sess")
            rt = _run([
                str(GREMLIN_AZ), "--text-play", "--config-json", cfg,
                "--seed", "1001", "--side", "team",
                "--model", str(GREM_MODEL), "--ai-sims", "20", "--session", sess_t,
            ])
            self.assertEqual(rt.returncode, 0, f"gremlin text-play team init failed: {rt.stderr}")
            self.assertLess(len(rt.stdout), 2000)
            self.assertIn("0:", rt.stdout)
            self.assertNotIn("Your Hand", rt.stdout, "Team view leaked Gremlin hand header")
            self.assertNotRegex(rt.stdout, r"card\s+[0-2]:", "Team view leaked Gremlin hand cards")

            rt_bad = _run([
                str(GREMLIN_AZ), "--text-play", "--session", sess_t,
                "--model", str(GREM_MODEL), "--ai-sims", "20", "--move", "999",
            ])
            self.assertNotEqual(rt_bad.returncode, 0, "gremlin text-play invalid move 999 must fail")

            rt_ok = _run([
                str(GREMLIN_AZ), "--text-play", "--session", sess_t,
                "--model", str(GREM_MODEL), "--ai-sims", "20", "--move", "0",
            ])
            self.assertEqual(rt_ok.returncode, 0, f"gremlin text-play team move 0 failed: {rt_ok.stderr}")

            # Side: gremlin (AI plays Team turns first, then prompts Gremlin with hand + 0:)
            sess_g = str(Path(td) / "gg.sess")
            rg = _run([
                str(GREMLIN_AZ), "--text-play", "--config-json", cfg,
                "--seed", "1001", "--side", "gremlin",
                "--model", str(GREM_MODEL), "--ai-sims", "20", "--session", sess_g,
            ])
            self.assertEqual(rg.returncode, 0, f"gremlin text-play gremlin init failed: {rg.stderr}")
            self.assertLess(len(rg.stdout), 2000)
            self.assertIn("0:", rg.stdout)
            self.assertIn("Your Hand", rg.stdout)
            self.assertIn("Chores:", rg.stdout)

            rg_ok = _run([
                str(GREMLIN_AZ), "--text-play", "--session", sess_g,
                "--model", str(GREM_MODEL), "--ai-sims", "20", "--move", "0",
            ])
            self.assertEqual(rg_ok.returncode, 0, f"gremlin text-play gremlin move 0 failed: {rg_ok.stderr}")

    def test_coop_text_play_human_freedom_and_event_log(self) -> None:
        def _pick(out: str, label: str) -> str:
            for ln in out.splitlines():
                if ln.strip().endswith(": " + label):
                    return ln.strip().split(":", 1)[0]
            raise AssertionError(f"Action {label!r} not found in:\n{out}")

        with tempfile.TemporaryDirectory() as td:
            # 1) AVIEL at AP:2 keeps AP:1 moves/tools legal; END_TURN prints event names;
            #    GAME_OVER renders final 3x3 board.
            cfg = _write_json(td, "rs_fix.json", {
                "total_chores": 4,
                "clock_length": 4,
                "starting_clutter_slots": [1, 3, 5, 7],
                "starting_toolbox_count": 6,
                "event_deck_tool_count": 2,
                "clean_house_to_win": "MAX_1_BLOCKED",
            })
            sess = str(Path(td) / "fix.sess")
            r0 = _run([str(SHABBAT_LAB), "text-play", "--ruleset-json", cfg, "--seed", "101", "--session", sess])
            self.assertEqual(r0.returncode, 0, r0.stderr)
            self.assertIn("Blk:0(<=1)", r0.stdout)

            # Play AVIEL at AP:2 -> AP:1 must still offer MOVE, IC_PICK, SNACK, AVIEL
            r_av = _run([str(SHABBAT_LAB), "text-play", "--session", sess, "--move", _pick(r0.stdout, "AVIEL")])
            self.assertEqual(r_av.returncode, 0, r_av.stderr)
            self.assertIn("AP:1", r_av.stdout)
            self.assertIn("MOVE(1)", r_av.stdout)
            self.assertIn("IC_PICK(7)", r_av.stdout)
            self.assertIn("SNACK(MOMMY)", r_av.stdout)

            # Pick IC_PICK(7) first -> lower slot IC_PICK(1) must still be legal!
            r_ic1 = _run([str(SHABBAT_LAB), "text-play", "--session", sess, "--move", _pick(r_av.stdout, "IC_PICK(7)")])
            self.assertEqual(r_ic1.returncode, 0, r_ic1.stderr)
            self.assertIn("IC_PICK(1)", r_ic1.stdout)
            r_ic2 = _run([str(SHABBAT_LAB), "text-play", "--session", sess, "--move", _pick(r_ic1.stdout, "IC_PICK(1)")])
            self.assertEqual(r_ic2.returncode, 0, r_ic2.stderr)
            self.assertIn("Last: IC_PICK(1)", r_ic2.stdout)
            self.assertIn("ev=1:[", r_ic2.stdout)
            lower_ev = r_ic2.stdout.lower()
            for tok in ("deck:", "nextevent:", "eventorder:", "hidden:", "deck_order", "hand_ids", "grem_hand"):
                self.assertNotIn(tok, lower_ev)

            # 2) Free GIVE/TAKE must NOT hide TIDY/UNBLOCK, SNACK, IC_PICK, or MOVE
            cfg_h = _write_json(td, "rs_ho.json", {
                "total_chores": 6,
                "clock_length": 6,
                "starting_clutter_slots": [1, 3, 4, 5, 7],
                "helpers_start_together_slot": 1,
                "starting_toolbox_count": 6,
                "event_deck_tool_count": 2,
            })
            sess_h = str(Path(td) / "ho.sess")
            rh0 = _run([str(SHABBAT_LAB), "text-play", "--ruleset-json", cfg_h, "--seed", "101", "--session", sess_h])
            self.assertEqual(rh0.returncode, 0, rh0.stderr)
            # Pick up an errand first (if available) or advance to Mommy/a turn with pickup
            cur_out = rh0.stdout
            checked_ho = False
            for _ in range(12):
                pu_label = next(
                    (ln.strip().split(": ", 1)[1] for ln in cur_out.splitlines() if ": PICKUP(" in ln),
                    None,
                )
                if pu_label and "AP:2" in cur_out:
                    r_pu = _run([str(SHABBAT_LAB), "text-play", "--session", sess_h, "--move", _pick(cur_out, pu_label)])
                    self.assertEqual(r_pu.returncode, 0, r_pu.stderr)
                    give_label = next(
                        (ln.strip().split(": ", 1)[1] for ln in r_pu.stdout.splitlines() if ": GIVE(" in ln),
                        None,
                    )
                    if give_label:
                        r_g = _run([str(SHABBAT_LAB), "text-play", "--session", sess_h, "--move", _pick(r_pu.stdout, give_label)])
                        self.assertEqual(r_g.returncode, 0, r_g.stderr)
                        self.assertIn("TIDY", r_g.stdout)
                        self.assertIn("IC_PICK(", r_g.stdout)
                        self.assertIn("AVIEL", r_g.stdout)
                        self.assertIn("MOVE(", r_g.stdout)
                        self.assertIn("TAKE(", r_g.stdout)
                        checked_ho = True
                        break
                    cur_out = r_pu.stdout
                    continue
                r_end = _run([str(SHABBAT_LAB), "text-play", "--session", sess_h, "--move", _pick(cur_out, "END_TURN")])
                self.assertEqual(r_end.returncode, 0, r_end.stderr)
                cur_out = r_end.stdout
            self.assertTrue(checked_ho, f"Did not reach GIVE handoff check; last output:\n{cur_out}")

            # 3) GAME_OVER renders final 3x3 board and Blk count
            cur_g = r_ic2.stdout
            for _ in range(40):
                if "GAME_OVER:" in cur_g:
                    break
                rg_step = _run([str(SHABBAT_LAB), "text-play", "--session", sess, "--move", _pick(cur_g, "END_TURN")])
                self.assertEqual(rg_step.returncode, 0, rg_step.stderr)
                cur_g = rg_step.stdout
            self.assertIn("GAME_OVER:", cur_g)
            self.assertIn("Blk:", cur_g)
            self.assertIn("[0]", cur_g)
            self.assertIn("[8]", cur_g)

    def test_gremlin_text_play_human_freedom_and_recap(self) -> None:
        def _pick(out: str, substr: str) -> str:
            for ln in out.splitlines():
                st = ln.strip()
                if ": " in st:
                    idx, rest = st.split(": ", 1)
                    if idx.isdigit() and substr in rest:
                        return idx
            raise AssertionError(f"Action containing {substr!r} not found in:\n{out}")

        with tempfile.TemporaryDirectory() as td:
            cfg = _write_json(td, "gc_tp.json", {
                "total_chores": 10, "rhythm": "end3", "grem_plays": 3, "start_tools": 3,
            })

            # 1) Team side: readable labels, public piles, zero leaks, < 2000 bytes, full Gremlin recap
            sess_t = str(Path(td) / "gt_full.sess")
            rt0 = _run([
                str(GREMLIN_AZ), "--text-play", "--config-json", cfg,
                "--seed", "1001", "--side", "team",
                "--model", str(GREM_MODEL), "--ai-sims", "10", "--session", sess_t,
            ])
            self.assertEqual(rt0.returncode, 0, rt0.stderr)
            self.assertLess(len(rt0.stdout), 2000)
            self.assertIn("Pile:M=", rt0.stdout)
            self.assertIn("TF=", rt0.stdout)
            self.assertIn("Chores:", rt0.stdout)
            self.assertNotIn("Your Hand", rt0.stdout)
            self.assertNotRegex(rt0.stdout, r"card\s+[0-2]:")
            self.assertNotRegex(rt0.stdout, r"\b(pickup|snack|give|take)\s+\d")
            self.assertIn("MOVE(s", rt0.stdout)
            self.assertIn("END_TURN", rt0.stdout)

            # Advance across Team's 3 turns to trigger Gremlin AI round and verify full Recap
            cur = rt0.stdout
            saw_recap = False
            for _ in range(8):
                r_nxt = _run([
                    str(GREMLIN_AZ), "--text-play", "--session", sess_t,
                    "--model", str(GREM_MODEL), "--ai-sims", "10",
                    "--move", _pick(cur, "END_TURN"),
                ])
                self.assertEqual(r_nxt.returncode, 0, r_nxt.stderr)
                self.assertLess(len(r_nxt.stdout), 2000)
                self.assertNotIn("Your Hand", r_nxt.stdout)
                self.assertNotRegex(r_nxt.stdout, r"card\s+[0-2]:")
                cur = r_nxt.stdout
                if "Recap:" in cur and cur.count("GREM [") >= 3:
                    saw_recap = True
                    break
            self.assertTrue(saw_recap, f"Expected full 3-play Gremlin Recap in Team view:\n{cur}")

            # 2) Gremlin side: readable hand/moves, full Team Recap, public piles, < 2000 bytes
            sess_g = str(Path(td) / "gg_full.sess")
            rg0 = _run([
                str(GREMLIN_AZ), "--text-play", "--config-json", cfg,
                "--seed", "1001", "--side", "gremlin",
                "--model", str(GREM_MODEL), "--ai-sims", "10", "--session", sess_g,
            ])
            self.assertEqual(rg0.returncode, 0, rg0.stderr)
            self.assertLess(len(rg0.stdout), 2000)
            self.assertIn("Recap:", rg0.stdout)
            self.assertIn("Pile:M=", rg0.stdout)
            self.assertIn("Your Hand", rg0.stdout)
            self.assertIn("PLAY card ", rg0.stdout)
            self.assertNotRegex(rg0.stdout, r"\bplay\s+[0-2]\s+\d")

            # Play Gremlin to GAME_OVER and check final board rendering
            cur_g = rg0.stdout
            for _ in range(30):
                if "GAME_OVER:" in cur_g:
                    break
                rg_step = _run([
                    str(GREMLIN_AZ), "--text-play", "--session", sess_g,
                    "--model", str(GREM_MODEL), "--ai-sims", "10", "--move", "0",
                ])
                self.assertEqual(rg_step.returncode, 0, rg_step.stderr)
                cur_g = rg_step.stdout
            self.assertIn("GAME_OVER:", cur_g)
            self.assertIn("Rooms:", cur_g)
            self.assertIn("Pos:", cur_g)
            self.assertIn("Loss=", cur_g)

            # 3) AP=0 Free Handoff window: keep turn open with GIVE/TAKE + END_TURN
            # Scan a few seeds to find a Team turn where active Helper can PICKUP an errand
            # (AP 2->1) and MOVE onto a teammate's room (AP 1->0) or SNACK a teammate in (AP 1->0).
            checked_ap0 = False
            for seed in range(1001, 1040):
                sess_ho = str(Path(td) / f"ho_{seed}.sess")
                r0 = _run([
                    str(GREMLIN_AZ), "--text-play", "--config-json", cfg,
                    "--seed", str(seed), "--side", "team",
                    "--model", str(GREM_MODEL), "--ai-sims", "10", "--session", sess_ho,
                ])
                if r0.returncode != 0 or "PICKUP(" not in r0.stdout or "AP=2/2" not in r0.stdout:
                    continue
                r1 = _run([
                    str(GREMLIN_AZ), "--text-play", "--session", sess_ho,
                    "--model", str(GREM_MODEL), "--ai-sims", "10",
                    "--move", _pick(r0.stdout, "PICKUP("),
                ])
                if r1.returncode != 0 or "AP=1/2" not in r1.stdout:
                    continue
                # Prefer SNACK(teammate) or MOVE into a teammate's slot
                snack_line = next((ln for ln in r1.stdout.splitlines() if ": SNACK(" in ln), None)
                move_to_mate = None
                if not snack_line:
                    # Parse Pos line to find teammates' slots
                    pos_line = next((ln for ln in r1.stdout.splitlines() if "| Pos:" in ln), "")
                    grem_name = next((p.split("=")[1] for p in r1.stdout.splitlines()[0:3] for p in p.split() if p.startswith("Grem=")), "")
                    mate_slots = []
                    if "| Pos:" in pos_line:
                        for tok in pos_line.split("| Pos:", 1)[1].split():
                            if "(G)" in tok or "@" not in tok:
                                continue
                            nm, sl = tok.split("@", 1)
                            if nm != grem_name and nm not in r1.stdout.split("Act=", 1)[1].split("@", 1)[0]:
                                mate_slots.append(sl)
                    for sl in mate_slots:
                        cand = next((ln for ln in r1.stdout.splitlines() if f": MOVE({sl} " in ln), None)
                        if cand:
                            move_to_mate = cand
                            break
                chosen_line = snack_line or move_to_mate
                if not chosen_line:
                    continue
                mid = chosen_line.strip().split(":", 1)[0]
                r2 = _run([
                    str(GREMLIN_AZ), "--text-play", "--session", sess_ho,
                    "--model", str(GREM_MODEL), "--ai-sims", "10", "--move", mid,
                ])
                self.assertEqual(r2.returncode, 0, r2.stderr)
                self.assertIn("AP=0/2", r2.stdout)
                self.assertIn("GIVE(", r2.stdout)
                self.assertIn("END_TURN", r2.stdout)
                self.assertIn("AP:0 free actions", r2.stdout)
                checked_ap0 = True
                break
            self.assertTrue(checked_ap0, "Could not exercise AP=0 free handoff window in seeds 1001..1039")


if __name__ == "__main__":
    unittest.main()
