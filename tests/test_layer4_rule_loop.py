"""Ring 1 Layer 4 tests (Phase 4): Tier 2 Stateless Rule Loop Harness &
Ring 3 Blind Playtester Orchestrator (scripts/rule_loop.py).

Pure Python 3.12 stdlib unittest suite (zero external dependencies).
"""

from __future__ import annotations

import json
import math
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
SCRIPTS_DIR = REPO_ROOT / "scripts"
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

RULE_LOOP_CLI = SCRIPTS_DIR / "rule_loop.py"
OMBUDSMAN_CLI = REPO_ROOT / "ombudsman" / "verify.py"


def _import_rule_loop():
    import rule_loop  # type: ignore[import-not-found]
    return rule_loop


def _make_valid_scorecard(
    cid: str,
    mode: str = "coop_std",
    *,
    passed: bool = True,
    w_master: float = 0.88,
    tcheb: float = 0.14,
    pillars: list[float] | None = None,
    flags: list[str] | None = None,
) -> dict[str, Any]:
    if mode == "1v3_gremlin":
        return {
            "id": cid,
            "mode": mode,
            "n_seeds": 200,
            "net_health": {
                "ece_t": 0.05,
                "ece_g": 0.05,
                "brier_t": 0.13,
                "brier_g": 0.13,
                "brier": 0.13,
                "bss": 0.22,
                "auc": 0.85,
                "auc_late": 0.94,
                "llss_oof": 0.20,
                "platt_a": 1.0,
                "platt_applied": False,
            },
            "gates": {"passed": passed, "failed": [] if passed else ["b_1v3"]},
            "skill": {
                "w_child": 0.20,
                "w_child_sym": 0.48,
                "w_mix": 0.42,
                "w_master": round(w_master, 4),
                "r_fam": 0.84,
                "d_team": 0.26,
                "d_grem": 0.24,
                "asym_agency": 0.92,
            },
            "fairness": {"r2_setup": 0.03, "sigma_0": 0.05, "ambush": 0.03},
            "agency": {
                "dilemma_t": 0.40,
                "dilemma_g": 0.42,
                "triv": 0.14,
                "lookahead_q": 0.06,
                "b_eff": 2.6,
                "cushion": 0.45,
            },
            "drama": {
                "susp": 0.62,
                "surp": 0.14,
                "comeback": 0.16,
                "zombie": 0.08,
                "zombie_loss": 0.04,
                "lead_chg": 1.6,
            },
            "pacing": {"nail": 0.60, "mu_r": 6.2, "cv_r": 0.14, "wipe": 0.01},
            "variety": {
                "spot_h": 0.92,
                "dead_helper": 0.06,
                "subset_gap": 0.06,
                "loss_h": 0.85,
                "tool_h": 0.92,
                "dead_tools": 0,
            },
            "pillars": pillars or [0.90, 0.88, 0.92, 0.94, 0.90],
            "pareto_rank": 1 if passed else None,
            "tchebycheff_loss": round(tcheb, 6),
            "flags": list(flags or []),
        }
    return {
        "id": cid,
        "mode": mode,
        "n_seeds": 200,
        "net_health": {
            "ece": 0.05,
            "brier": 0.10,
            "bss": 0.24,
            "auc": 0.88,
            "auc_late": 0.96,
            "llss_oof": 0.24,
            "platt_a": 1.0,
            "platt_applied": False,
        },
        "gates": {"passed": passed, "failed": [] if passed else ["w_master"]},
        "skill": {
            "w_rand": 0.0,
            "w_child": 0.10,
            "w_mix": 0.66,
            "w_master": round(w_master, 4),
            "w_oracle": 0.99,
            "r_fam": 0.75,
        },
        "fairness": {"unwin": 0.01, "luck_tax": 0.11, "r2_setup": 0.02, "sigma_0": 0.06},
        "agency": {
            "dilemma_t": 0.38,
            "triv": 0.20,
            "lookahead_q": 0.05,
            "b_eff": 2.3,
            "cushion": 0.50,
        },
        "drama": {"susp": 0.54, "surp": 0.11, "comeback": 0.12, "zombie": 0.09, "zombie_loss": 0.03},
        "pacing": {"nail": 0.65, "mu_r": 6.0, "cv_r": 0.11, "wipe": 0.0},
        "variety": {"spot_h": 0.92, "dead_helper": 0.06, "loss_h": None, "tool_h": 0.95, "dead_tools": 0},
        "pillars": pillars or [0.90, 0.88, 0.94, 0.92, 0.95],
        "pareto_rank": 1 if passed else None,
        "tchebycheff_loss": round(tcheb, 6),
        "flags": list(flags or []),
    }


def _run_cli(*args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, str(RULE_LOOP_CLI), *args],
        cwd=str(REPO_ROOT),
        capture_output=True,
        text=True,
        check=False,
    )


class TestRuleLoopLayer4(unittest.TestCase):
    """Phase 4 Ring 1 Layer 4 stress & guardrail tests for scripts/rule_loop.py."""

    def test_01_prompt_packet_budget_under_4000_tokens_with_large_ledger(self) -> None:
        rl = _import_rule_loop()
        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            ledger_p = tmp / "ledger.jsonl"
            hist_p = tmp / "proposal_history.jsonl"

            # 60 diverse ledger rows (20 passers, 40 failed/near-feasible)
            lines = []
            for i in range(60):
                passed = i < 20
                p_vals = [
                    round(0.75 + 0.01 * (i % 20), 4),
                    round(0.95 - 0.008 * (i % 20), 4),
                    0.91,
                    0.89,
                    0.93,
                ]
                row = _make_valid_scorecard(
                    f"cand_{i:02d}",
                    "coop_std",
                    passed=passed,
                    w_master=0.88 if passed else 0.72,
                    tcheb=0.10 + 0.005 * i,
                    pillars=p_vals,
                )
                lines.append(json.dumps(row, separators=(",", ":")))
            ledger_p.write_text("\n".join(lines) + "\n", encoding="utf-8")

            # 30 rejected historical proposals
            h_lines = [
                json.dumps({
                    "id": f"rej_{j:02d}",
                    "mode": "coop_std",
                    "track": "A",
                    "status": "REJECTED",
                    "hypothesis": f"Try noisy variation #{j}",
                    "reasons": [f"fiddliness_exceeded ({j % 5 + 5} > 4)"],
                })
                for j in range(30)
            ]
            hist_p.write_text("\n".join(h_lines) + "\n", encoding="utf-8")

            proc = _run_cli(
                "build-prompt",
                "--mode", "coop_std",
                "--ledger", str(ledger_p),
                "--history", str(hist_p),
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr)
            prompt = proc.stdout
            toks = rl.estimate_text_tokens(prompt)
            self.assertLess(toks, 4000, f"Prompt exceeded 4,000 tokens: {toks}")
            self.assertLess(math.ceil(len(prompt) / 3.2), 4000)

            # Must include Design Brief, skill ladder (no w_adult), and champion/Pareto
            self.assertIn("72", prompt)
            self.assertIn("Child", prompt)
            self.assertIn("Master", prompt)
            self.assertNotIn("w_adult", prompt)
            self.assertIn("cand_00", prompt)

            # Zero raw per-seed rows or per-step traces or vault seeds
            for forbidden in ('"rows"', '"step_traces"', '"team_traces"', '"grem_traces"', '"v_r"', '"v_r_grem"', "9001"):
                self.assertNotIn(forbidden, prompt, f"Forbidden token leaked into prompt: {forbidden}")

    def test_02_prompt_packet_ignores_corrupted_raw_rows_in_ledger(self) -> None:
        rl = _import_rule_loop()
        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            ledger_p = tmp / "ledger.jsonl"
            good = _make_valid_scorecard("good_coop", "coop_std", passed=True)
            bad = dict(good, id="corrupted_raw", rows=[{"seed": 1, "won": True}], v_r=[0.5, 0.7])
            ledger_p.write_text(
                json.dumps(good) + "\n" + json.dumps(bad) + "\n{broken json\n",
                encoding="utf-8",
            )
            prompt = rl.build_prompt_packet("coop_std", ledger_p)
            self.assertIn("good_coop", prompt)
            self.assertNotIn("corrupted_raw", prompt)
            self.assertNotIn('"rows"', prompt)
            self.assertNotIn('"v_r"', prompt)
            self.assertLess(rl.estimate_text_tokens(prompt), 4000)

    def test_03_validate_batch_rejects_malformed_json_and_missing_fields(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            bad_json = tmp / "bad.json"
            bad_json.write_text("{not valid json", encoding="utf-8")
            p1 = _run_cli("validate-batch", "--mode", "coop_std", "--proposals", str(bad_json))
            self.assertNotEqual(p1.returncode, 0)
            self.assertIn("ERROR:", p1.stderr)
            self.assertNotIn("Traceback", p1.stderr + p1.stdout)

            missing_p = tmp / "missing.json"
            missing_p.write_text(json.dumps([
                {"track": "A", "hypothesis": "Missing id", "space": {"total_chores": [14, 15]}},
                {"id": "bad_track", "track": "C", "hypothesis": "Invalid track", "space": {"total_chores": [14]}},
                {"id": "no_hyp", "track": "A", "hypothesis": "", "space": {"total_chores": [14]}},
                {"id": "empty_space", "track": "A", "hypothesis": "Empty space", "space": {}},
            ]), encoding="utf-8")
            p2 = _run_cli("validate-batch", "--mode", "coop_std", "--proposals", str(missing_p), "--strict")
            self.assertEqual(p2.returncode, 1)
            self.assertNotIn("Traceback", p2.stderr + p2.stdout)
            rep = json.loads(p2.stdout)
            self.assertEqual(rep["summary"]["accepted_a"], 0)
            self.assertEqual(rep["summary"]["rejected"], 4)

    def test_04_validate_batch_rejects_cross_mode_and_unknown_keys(self) -> None:
        rl = _import_rule_loop()
        coop_batch = [
            {
                "id": "coop_cross_space",
                "track": "A",
                "hypothesis": "Cross-mode key in space",
                "patch": {},
                "space": {"clock_len": [5, 6]},
            },
            {
                "id": "coop_cross_patch",
                "track": "A",
                "hypothesis": "Cross-mode key in patch",
                "patch": {"balagan_limit": 5},
                "space": {"total_chores": [14, 15]},
            },
            {
                "id": "coop_unknown",
                "track": "A",
                "hypothesis": "Bogus key",
                "patch": {},
                "space": {"nonexistent_knob": [1, 2]},
            },
        ]
        rep_c = rl.validate_proposal_batch("coop_std", coop_batch)
        self.assertEqual(rep_c["summary"]["accepted_a"], 0)
        self.assertEqual(rep_c["summary"]["rejected"], 3)

        grem_batch = [
            {
                "id": "grem_cross_space",
                "track": "A",
                "hypothesis": "Co-op key in Gremlin",
                "patch": {},
                "space": {"clock_length": [5, 6]},
            },
            {
                "id": "grem_cross_patch",
                "track": "A",
                "hypothesis": "Co-op patch in Gremlin",
                "patch": {"box_time_flies": True},
                "space": {"total_chores": [9, 10]},
            },
        ]
        rep_g = rl.validate_proposal_batch("1v3_gremlin", grem_batch)
        self.assertEqual(rep_g["summary"]["accepted_a"], 0)
        self.assertEqual(rep_g["summary"]["rejected"], 2)

    def test_05_validate_batch_rejects_illegal_inventory_and_gremlin_noncanonical(self) -> None:
        rl = _import_rule_loop()
        coop_bad = [
            {
                "id": "inv_overflow",
                "track": "A",
                "hypothesis": "Too many tools for 72-card box",
                "patch": {"starting_toolbox_count": 6, "event_deck_tool_count": 6, "max_aviel_in_play": 3},
                "space": {"total_chores": [15]},
            },
            {
                "id": "slot_overlap",
                "track": "A",
                "hypothesis": "Clutter and blocked overlap on slot 4",
                "patch": {"starting_clutter_slots": [4], "starting_blocked_slots": [4]},
                "space": {"total_chores": [15]},
            },
        ]
        rep_c = rl.validate_proposal_batch("coop_std", coop_bad)
        self.assertEqual(rep_c["summary"]["accepted_a"], 0)
        self.assertEqual(rep_c["summary"]["rejected"], 2)

        grem_bad = [
            {
                "id": "grem_noncanon_end2_3",
                "track": "A",
                "hypothesis": "Non-canonical end2 with grem_plays=3",
                "patch": {"rhythm": "end2", "grem_plays": 3},
                "space": {"total_chores": [10]},
            },
            {
                "id": "grem_noncanon_end3_2",
                "track": "A",
                "hypothesis": "Non-canonical end3 with grem_plays=2",
                "patch": {},
                "space": {"rhythm": ["end3"], "grem_plays": [2]},
            },
            {
                "id": "grem_canon_ok",
                "track": "A",
                "hypothesis": "Valid canonical end3/3 sweep",
                "patch": {"rhythm": "end3", "grem_plays": 3},
                "space": {"total_chores": [9, 10, 11]},
            },
        ]
        rep_g = rl.validate_proposal_batch("1v3_gremlin", grem_bad)
        self.assertEqual(rep_g["summary"]["accepted_a"], 1)
        self.assertEqual(rep_g["summary"]["rejected"], 2)
        self.assertEqual(rep_g["accepted_track_a"][0]["id"], "grem_canon_ok")

    def test_06_validate_batch_rejects_collisions_reprint_and_fiddliness(self) -> None:
        rl = _import_rule_loop()
        batch = [
            {
                "id": "w5_pair_collision",
                "track": "A",
                "hypothesis": "Two Wave 5 flags together",
                "patch": {"one_more_thing": True, "baton_pass": True},
                "space": {"total_chores": [15]},
            },
            {
                "id": "w5_tracka_collision",
                "track": "A",
                "hypothesis": "Wave 5 flag overwriting live Track A slot",
                "patch": {"one_more_thing": True, "zone_blocked_lockout": True},
                "space": {"total_chores": [15]},
            },
            {
                "id": "reprint_conflict",
                "track": "A",
                "hypothesis": "Blocked stops movement conflicts with printed card text",
                "patch": {"blocked_stops_movement": True},
                "space": {"total_chores": [14, 15]},
            },
            {
                "id": "too_fiddly",
                "track": "A",
                "hypothesis": "Excessive rulebook complexity",
                "patch": {
                    "telegraphed_next_event": True,
                    "extra_event_on_mekimi_turn": True,
                    "balagan_spillover": True,
                },
                "space": {"total_chores": [14, 15]},
            },
        ]
        rep_strict = rl.validate_proposal_batch("coop_std", batch, allow_reprint=False, max_fiddliness=4)
        self.assertEqual(rep_strict["summary"]["accepted_a"], 0)
        self.assertEqual(rep_strict["summary"]["rejected"], 4)

        # With allow_reprint=True, reprint_conflict passes (fiddliness is low) while collisions & too_fiddly stay rejected
        rep_reprint = rl.validate_proposal_batch("coop_std", batch, allow_reprint=True, max_fiddliness=4)
        self.assertEqual(rep_reprint["summary"]["accepted_a"], 1)
        self.assertEqual(rep_reprint["accepted_track_a"][0]["id"], "reprint_conflict")

    def test_07_validate_batch_rejects_duplicates_intra_batch_and_history(self) -> None:
        rl = _import_rule_loop()
        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            ledger_p = tmp / "ledger.jsonl"
            hist_p = tmp / "proposal_history.jsonl"

            ledger_p.write_text(json.dumps(_make_valid_scorecard("already_in_ledger")) + "\n", encoding="utf-8")
            p1_canon = rl.canonical_track_a_signature(
                "coop_std",
                {"box_time_flies": True},
                {"total_chores": [14, 15]},
            )
            hist_p.write_text(
                json.dumps({
                    "id": "old_hist_prop",
                    "mode": "coop_std",
                    "track": "A",
                    "status": "EVALUATED",
                    "canonical_hash": p1_canon,
                }) + "\n",
                encoding="utf-8",
            )

            batch = [
                {
                    "id": "already_in_ledger",
                    "track": "A",
                    "hypothesis": "Reuses ledger ID",
                    "patch": {},
                    "space": {"total_chores": [13, 14]},
                },
                {
                    "id": "new_id_same_config_as_history",
                    "track": "A",
                    "hypothesis": "Different ID, identical canonical Track A space",
                    "patch": {"box_time_flies": True},
                    "space": {"total_chores": [15, 14]},
                },
                {
                    "id": "fresh_unique",
                    "track": "A",
                    "hypothesis": "Genuine new sweep",
                    "patch": {},
                    "space": {"total_chores": [14, 15], "clock_length": [6]},
                },
                {
                    "id": "fresh_unique",
                    "track": "A",
                    "hypothesis": "Intra-batch duplicate ID",
                    "patch": {},
                    "space": {"total_chores": [12, 13]},
                },
                {
                    "id": "fresh_unique_clone",
                    "track": "A",
                    "hypothesis": "Intra-batch duplicate canonical config",
                    "patch": {"clock_length": 6},
                    "space": {"total_chores": [15, 14]},
                },
            ]
            rep = rl.validate_proposal_batch("coop_std", batch, ledger_path=ledger_p, history_path=hist_p)
            self.assertEqual(rep["summary"]["accepted_a"], 1)
            self.assertEqual(rep["accepted_track_a"][0]["id"], "fresh_unique")
            self.assertEqual(rep["summary"]["rejected"], 4)

    def test_08_validate_batch_routes_track_b_to_needs_cpp_patch(self) -> None:
        rl = _import_rule_loop()
        batch = [
            {
                "id": "tb_missing_spec",
                "track": "B",
                "hypothesis": "Missing required Track B fields",
                "flag_name": "new_mechanic_x",
            },
            {
                "id": "tb_existing_key",
                "track": "B",
                "hypothesis": "Collides with existing baseline flag",
                "flag_name": "box_time_flies",
                "rule_spec": "Try reusing an existing key",
                "required_features": ["time_flies_flag"],
            },
            {
                "id": "tb_valid_guest",
                "track": "B",
                "hypothesis": "Add optional Shabbat Guest helper buff for comeback drama",
                "flag_name": "shabbat_guest_bonus",
                "rule_spec": "Once per game when clock <= 2, grant +1 AP to any helper in Kitchen.",
                "required_features": ["guest_bonus_available"],
                "space": {"total_chores": [15, 16]},
            },
        ]
        rep = rl.validate_proposal_batch("coop_std", batch)
        self.assertEqual(rep["summary"]["accepted_a"], 0)
        self.assertEqual(rep["summary"]["track_b"], 1)
        self.assertEqual(rep["summary"]["rejected"], 2)
        tb = rep["track_b_pending"][0]
        self.assertEqual(tb["id"], "tb_valid_guest")
        self.assertEqual(tb["status"], "NEEDS_CPP_PATCH")

    def test_09_run_batch_mock_end_to_end_and_ledger_hygiene(self) -> None:
        import scorecard  # type: ignore[import-not-found]

        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            out_dir = tmp / "batch_out"
            ledger_p = tmp / "ledger.jsonl"
            hist_p = tmp / "proposal_history.jsonl"
            props_p = tmp / "proposals.json"

            props = {
                "proposals": [
                    {
                        "id": "coop_sweep_01",
                        "track": "A",
                        "hypothesis": "Tune chores around 14-16 with box_time_flies options",
                        "patch": {},
                        "space": {"total_chores": [14, 15, 16], "box_time_flies": [False, True]},
                    },
                    {
                        "id": "coop_illegal_cross",
                        "track": "A",
                        "hypothesis": "Should be rejected before evaluator",
                        "patch": {},
                        "space": {"clock_len": [5, 6]},
                    },
                    {
                        "id": "coop_sweep_01_dup",
                        "track": "A",
                        "hypothesis": "Canonical duplicate should be rejected before evaluator",
                        "patch": {},
                        "space": {"total_chores": [16, 15, 14], "box_time_flies": [True, False]},
                    },
                    {
                        "id": "tb_guest_01",
                        "track": "B",
                        "hypothesis": "Track B handoff should never invoke tier1_opt",
                        "flag_name": "shabbat_guest_bonus",
                        "rule_spec": "Grant 1 free tidy when clock == 2.",
                        "required_features": ["guest_bonus_unused"],
                    },
                ]
            }
            props_p.write_text(json.dumps(props, indent=2), encoding="utf-8")

            proc = _run_cli(
                "run-batch",
                "--mode", "coop_std",
                "--backend", "mock",
                "--proposals", str(props_p),
                "--out-dir", str(out_dir),
                "--ledger", str(ledger_p),
                "--history", str(hist_p),
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr + proc.stdout)
            summary = json.loads(proc.stdout)
            self.assertEqual(summary["evaluated_track_a"], 1)
            self.assertEqual(summary["track_b_handoffs"], 1)
            self.assertEqual(summary["rejected"], 2)

            # Verify Track B handoff file written & rejected proposals did NOT create run dirs
            self.assertTrue((out_dir / "track_b" / "tb_guest_01_spec.json").is_file())
            self.assertTrue((out_dir / "runs" / "coop_sweep_01" / "diff_checklist.md").is_file())
            self.assertFalse((out_dir / "runs" / "coop_illegal_cross").exists())
            self.assertFalse((out_dir / "runs" / "coop_sweep_01_dup").exists())

            # Verify ledger hygiene (< 400 tokens, passes validate_scorecard_row, no raw rows)
            l_lines = [ln for ln in ledger_p.read_text(encoding="utf-8").splitlines() if ln.strip()]
            self.assertGreaterEqual(len(l_lines), 1)
            for ln in l_lines:
                row = json.loads(ln)
                scorecard.validate_scorecard_row(row)
                self.assertLess(scorecard.estimate_tokens(row), 400)
                self.assertNotIn("rows", row)
                self.assertNotIn("v_r", row)
                self.assertNotIn("w_adult", row["skill"])

            # Verify stage_logs.json passes Ombudsman Probe 3 disjoint-seed audit
            stage_logs = out_dir / "stage_logs.json"
            self.assertTrue(stage_logs.is_file())
            audit_dir = REPO_ROOT / "sim" / "runs" / "wave10_audit"
            audit_ids = {p.name for p in audit_dir.iterdir() if p.is_dir()}
            w10_lines = [
                ln.strip()
                for ln in (REPO_ROOT / "ledger.jsonl").read_text(encoding="utf-8").splitlines()
                if ln.strip() and str(json.loads(ln).get("id", "")) in audit_ids
            ]
            self.assertGreaterEqual(len(w10_lines), 3)
            w10_ledger = tmp / "wave10_ledger.jsonl"
            w10_ledger.write_text("\n".join(w10_lines) + "\n", encoding="utf-8")
            omb = subprocess.run(
                [
                    sys.executable, str(OMBUDSMAN_CLI), "--probes", "probe3",
                    "--audit-dir", str(audit_dir), "--ledger", str(w10_ledger),
                    "--stage-logs", str(stage_logs),
                ],
                cwd=str(REPO_ROOT),
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(omb.returncode, 0, msg=omb.stdout + omb.stderr)
            self.assertIn("[PASS] probe3 :: stage_logs_disjoint", omb.stdout)

            # Re-running the exact same batch must reject coop_sweep_01 as duplicate (0 evals!)
            proc2 = _run_cli(
                "run-batch",
                "--mode", "coop_std",
                "--backend", "mock",
                "--proposals", str(props_p),
                "--out-dir", str(out_dir),
                "--ledger", str(ledger_p),
                "--history", str(hist_p),
            )
            self.assertEqual(proc2.returncode, 0, msg=proc2.stderr)
            summary2 = json.loads(proc2.stdout)
            self.assertEqual(summary2["evaluated_track_a"], 0)
            self.assertEqual(summary2["rejected"], 4)

    def test_10_playtest_prep_creates_blind_brief_and_sealed_reference(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            prep_dir = Path(td) / "ring3_prep"
            proc = _run_cli(
                "playtest-prep",
                "--out-dir", str(prep_dir),
                "--backend", "mock",
                "--coop-seeds", "7001,7004",
                "--grem-seeds", "7001,7004",
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr + proc.stdout)
            brief_p = prep_dir / "blind_brief.md"
            ref_p = prep_dir / "reference_maz2" / "coop_master_ref.json"
            manifest_p = prep_dir / "manifest.json"
            self.assertTrue(brief_p.is_file())
            self.assertTrue(ref_p.is_file())
            self.assertTrue(manifest_p.is_file())

            brief = brief_p.read_text(encoding="utf-8")
            # Must contain plain-English instructions & text-play commands
            self.assertIn("text-play", brief)
            self.assertIn("7001", brief)
            self.assertIn("7004", brief)
            self.assertIn("rulebook_vs_engine_mismatches", brief)
            self.assertIn("friction_flags", brief)

            # Strictly blind: ZERO source code, neural net probs, or sealed ref mentions
            for leak in ("sim_cpp/src", "reference_maz2", "OFF_W_TRUNK", "v_r", "brier", "ece_t", "9001"):
                self.assertNotIn(leak, brief, f"Blind brief leaked internal marker: {leak}")

            ref = json.loads(ref_p.read_text(encoding="utf-8"))
            self.assertEqual(len(ref["rows"]), 4)
            self.assertEqual([r["seed"] for r in ref["rows"]], [7001, 7002, 7003, 7004])

            manifest = json.loads(manifest_p.read_text(encoding="utf-8"))
            self.assertEqual(len(manifest["coop_games"]), 4)
            self.assertEqual(len(manifest["gremlin_games"]), 4)
            sides = [g["side"] for g in manifest["gremlin_games"]]
            self.assertEqual(sides.count("team"), 2)
            self.assertEqual(sides.count("gremlin"), 2)

    def test_11_playtest_compare_detects_largest_ai_divergences(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            prep_dir = tmp / "prep"
            _run_cli(
                "playtest-prep",
                "--out-dir", str(prep_dir),
                "--backend", "mock",
                "--coop-seeds", "7001,7004",
                "--grem-seeds", "7001,7004",
            )
            # Overwrite sealed MAZ2 ref with deterministic known outcomes
            ref_obj = {
                "mode": "coop_std",
                "rows": [
                    {"seed": 7001, "won": True, "rounds": 6, "done_chores": 15, "v_r": [0.85, 0.88, 0.90, 0.92, 0.94, 0.96]},
                    {"seed": 7002, "won": True, "rounds": 5, "done_chores": 15, "v_r": [0.92, 0.94, 0.95, 0.97, 0.98]},
                    {"seed": 7003, "won": False, "rounds": 6, "done_chores": 13, "v_r": [0.55, 0.40, 0.35, 0.25, 0.15, 0.08]},
                    {"seed": 7004, "won": True, "rounds": 6, "done_chores": 15, "v_r": [0.75, 0.78, 0.80, 0.85, 0.88, 0.91]},
                ],
            }
            (prep_dir / "reference_maz2" / "coop_master_ref.json").write_text(json.dumps(ref_obj), encoding="utf-8")

            transcripts_p = tmp / "blind_transcripts.json"
            transcripts_p.write_text(json.dumps({
                "coop_games": [
                    {"seed": 7001, "outcome": "WON", "rounds": 6, "done_chores": 15, "moves_taken": 38, "notes": "Smooth win"},
                    {"seed": 7002, "outcome": "LOST", "rounds": 6, "done_chores": 11, "moves_taken": 42, "notes": "Got stuck on clutter"},
                    {"seed": 7003, "outcome": "LOST", "rounds": 6, "done_chores": 12, "moves_taken": 41, "notes": "Tough deck"},
                    {"seed": 7004, "outcome": "WON", "rounds": 6, "done_chores": 15, "moves_taken": 39, "notes": "Close finish"},
                ],
                "gremlin_games": [
                    {"seed": 7001, "side": "team", "outcome": "TEAM_WIN", "rounds": 5, "moves_taken": 30},
                    {"seed": 7002, "side": "team", "outcome": "GREMLIN_WIN", "rounds": 6, "moves_taken": 34},
                    {"seed": 7003, "side": "gremlin", "outcome": "GREMLIN_WIN", "rounds": 4, "moves_taken": 12},
                    {"seed": 7004, "side": "gremlin", "outcome": "TEAM_WIN", "rounds": 6, "moves_taken": 18},
                ],
            }), encoding="utf-8")

            cmp_out = tmp / "compare.json"
            proc = _run_cli(
                "playtest-compare",
                "--prep-dir", str(prep_dir),
                "--transcripts", str(transcripts_p),
                "--out", str(cmp_out),
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr + proc.stdout)
            cmp_data = json.loads(cmp_out.read_text(encoding="utf-8"))
            self.assertEqual(cmp_data["coop_paired_count"], 4)
            self.assertEqual(cmp_data["gremlin_count"], 4)
            self.assertGreaterEqual(len(cmp_data["top_divergences"]), 1)
            # Seed 7002 (MAZ2 won easily at v_r[0]=0.92, blind agent lost) must rank #1 divergence
            self.assertEqual(cmp_data["top_divergences"][0]["seed"], 7002)

    def test_12_playtest_validate_enforces_sections_alternation_and_blindness(self) -> None:
        valid_report = {
            "candidate_id": "wave10_finalist_dryrun",
            "coop_games": [
                {"seed": 7001, "outcome": "WON", "rounds": 6, "moves_taken": 40},
                {"seed": 7002, "outcome": "WON", "rounds": 6, "moves_taken": 39},
                {"seed": 7003, "outcome": "LOST", "rounds": 6, "moves_taken": 42},
                {"seed": 7004, "outcome": "WON", "rounds": 5, "moves_taken": 34},
            ],
            "gremlin_games": [
                {"seed": 7001, "side": "team", "outcome": "TEAM_WIN", "rounds": 5, "moves_taken": 28},
                {"seed": 7002, "side": "team", "outcome": "GREMLIN_WIN", "rounds": 6, "moves_taken": 31},
                {"seed": 7003, "side": "gremlin", "outcome": "GREMLIN_WIN", "rounds": 5, "moves_taken": 15},
                {"seed": 7004, "side": "gremlin", "outcome": "TEAM_WIN", "rounds": 6, "moves_taken": 18},
            ],
            "rulebook_vs_engine_mismatches": ["None observed across all 8 games; Friday Crunch doubled events at clock <= 3 as written."],
            "claim_vs_reality": ["Co-op Standard felt tense in rounds 5-6, matching advertised nail-biter pacing."],
            "biggest_ai_disagreements": ["Seed 7003: blind play prioritized tidying early instead of delivering Errands with Mommy."],
            "friction_flags": ["Gremlin text prompt lists 27 card-slot indices without grouping by card name first."],
        }

        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            ok_p = tmp / "ok.json"
            ok_p.write_text(json.dumps(valid_report), encoding="utf-8")
            p_ok = _run_cli("playtest-validate", "--report", str(ok_p))
            self.assertEqual(p_ok.returncode, 0, msg=p_ok.stderr + p_ok.stdout)

            # 1. Missing required section
            bad1 = dict(valid_report)
            bad1.pop("friction_flags")
            p1_path = tmp / "bad1.json"
            p1_path.write_text(json.dumps(bad1), encoding="utf-8")
            p1 = _run_cli("playtest-validate", "--report", str(p1_path))
            self.assertNotEqual(p1.returncode, 0)
            self.assertIn("ERROR:", p1.stderr)
            self.assertNotIn("Traceback", p1.stderr)

            # 2. Empty section list
            bad2 = dict(valid_report, biggest_ai_disagreements=[])
            p2_path = tmp / "bad2.json"
            p2_path.write_text(json.dumps(bad2), encoding="utf-8")
            p2 = _run_cli("playtest-validate", "--report", str(p2_path))
            self.assertNotEqual(p2.returncode, 0)

            # 3. Gremlin games not alternating (all team)
            bad3 = dict(valid_report, gremlin_games=[dict(g, side="team") for g in valid_report["gremlin_games"]])
            p3_path = tmp / "bad3.json"
            p3_path.write_text(json.dumps(bad3), encoding="utf-8")
            p3 = _run_cli("playtest-validate", "--report", str(p3_path))
            self.assertNotEqual(p3.returncode, 0)

            # 4. Blindness violation (source path leaked)
            bad4 = dict(valid_report, friction_flags=["Checked sim_cpp/src/engine.cpp line 42 and saw a bug."])
            p4_path = tmp / "bad4.json"
            p4_path.write_text(json.dumps(bad4), encoding="utf-8")
            p4 = _run_cli("playtest-validate", "--report", str(p4_path))
            self.assertNotEqual(p4.returncode, 0)

            # 5. Sealed vault seed used in playtest
            bad5 = dict(valid_report, coop_games=[dict(valid_report["coop_games"][0], seed=9005)] + valid_report["coop_games"][1:])
            p5_path = tmp / "bad5.json"
            p5_path.write_text(json.dumps(bad5), encoding="utf-8")
            p5 = _run_cli("playtest-validate", "--report", str(p5_path))
            self.assertNotEqual(p5.returncode, 0)

    def test_13_simplicity_layer_filter_and_require_simple_guard(self) -> None:
        batch = {
            "proposals": [
                # Accepted Track A (clean 1-sentence, 1 house rule, fid <= 2.0)
                {
                    "id": "ok_clean",
                    "track": "A",
                    "teach_sentence": "To win, finish all the chores with no blocked rooms left.",
                    "hypothesis": "Zero blocked rooms win condition stays simple.",
                    "patch": {"clean_house_to_win": "NO_BLOCKED"},
                    "space": {"total_chores": [13, 14]},
                },
                {
                    "id": "ok_telegraph",
                    "track": "A",
                    "teach_sentence": "Keep the next Slow-Down card face up so everyone can see it.",
                    "hypothesis": "Telegraphing aids planning.",
                    "patch": {"telegraphed_next_event": True},
                    "space": {"total_chores": [15, 16]},
                },
                {
                    "id": "ok_baton",
                    "track": "A",
                    "teach_sentence": "After each turn, pick any resting Helper to go next.",
                    "hypothesis": "Dynamic turn order improves agency.",
                    "patch": {"baton_pass": True},
                    "space": {"total_chores": [15, 16]},
                },
                {
                    "id": "ok_onemore",
                    "track": "A",
                    "teach_sentence": "Take one extra action if you draw one extra Slow-Down card.",
                    "hypothesis": "Simple push-your-luck overtime.",
                    "patch": {"one_more_thing": True},
                    "space": {"total_chores": [15, 16]},
                },
                # Accepted Track B (clean, <= 35 words, <= 2 features)
                {
                    "id": "ok_tb",
                    "track": "B",
                    "teach_sentence": "Once per game, swap two chores in the row for free.",
                    "hypothesis": "One-shot row swap adds simple family teamwork.",
                    "flag_name": "family_swap_once",
                    "rule_spec": "Once per game, the active player may swap the position of two chore cards in the row.",
                    "required_features": ["swap_used"],
                },
                # Rejected cases
                {
                    "id": "bad_missing_teach",
                    "track": "A",
                    "hypothesis": "No teach sentence.",
                    "patch": {"telegraphed_next_event": True},
                    "space": {"total_chores": [15]},
                },
                {
                    "id": "bad_long_teach",
                    "track": "A",
                    "teach_sentence": " ".join(["word"] * 25) + ".",
                    "hypothesis": "Too long.",
                    "patch": {"telegraphed_next_event": True},
                    "space": {"total_chores": [15]},
                },
                {
                    "id": "bad_two_sents",
                    "track": "A",
                    "teach_sentence": "First do one thing. Then do another thing.",
                    "hypothesis": "Two sentences.",
                    "patch": {"telegraphed_next_event": True},
                    "space": {"total_chores": [15]},
                },
                {
                    "id": "bad_jargon",
                    "track": "A",
                    "teach_sentence": "When the threshold triggers a substep, check your card.",
                    "hypothesis": "Jargon words.",
                    "patch": {"telegraphed_next_event": True},
                    "space": {"total_chores": [15]},
                },
                {
                    "id": "bad_exception",
                    "track": "A",
                    "teach_sentence": "Flip a clock card unless someone has a tool.",
                    "hypothesis": "Exception clause.",
                    "patch": {"telegraphed_next_event": True},
                    "space": {"total_chores": [15]},
                },
                {
                    "id": "bad_hcl_prio",
                    "track": "A",
                    "teach_sentence": "Do the leftmost chore before the round ends.",
                    "hypothesis": "High cognitive load flag.",
                    "patch": {"priority_leftmost_mission": "EOR_EXTRA_EVENT"},
                    "space": {"total_chores": [14]},
                },
                {
                    "id": "bad_hcl_double",
                    "track": "A",
                    "teach_sentence": "You can push your luck after a Slow-Down card.",
                    "hypothesis": "High cognitive load flag.",
                    "patch": {"double_or_nothing": True},
                    "space": {"total_chores": [15]},
                },
                {
                    "id": "bad_stacked_hr",
                    "track": "A",
                    "teach_sentence": "Peek at the next card and keep rooms clear to win.",
                    "hypothesis": "Two stacked house rules.",
                    "patch": {"telegraphed_next_event": True, "clean_house_to_win": "NO_BLOCKED"},
                    "space": {"total_chores": [14]},
                },
                {
                    "id": "bad_tb_feats",
                    "track": "B",
                    "teach_sentence": "Track three tokens across the house.",
                    "hypothesis": "Too much hidden state.",
                    "flag_name": "three_token_rule",
                    "rule_spec": "Keep track of three separate tokens on the board each round.",
                    "required_features": ["tok_a", "tok_b", "tok_c"],
                },
                {
                    "id": "bad_tb_long",
                    "track": "B",
                    "teach_sentence": "Remember a long new rule every round.",
                    "hypothesis": "Rule spec too wordy.",
                    "flag_name": "wordy_rule",
                    "rule_spec": " ".join(["rule"] * 40),
                    "required_features": ["f1"],
                },
            ]
        }

        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            bp = tmp / "batch.json"
            bp.write_text(json.dumps(batch), encoding="utf-8")
            filt_out = tmp / "filtered.json"

            p_sf = _run_cli("simplicity-filter", "--mode", "coop_std", "--proposals", str(bp), "--out", str(filt_out), "--strict")
            self.assertEqual(p_sf.returncode, 1, msg=p_sf.stdout + p_sf.stderr)
            self.assertNotIn("Traceback", p_sf.stderr)
            rep_sf = json.loads(p_sf.stdout)
            self.assertEqual(rep_sf["summary"], {"passed": 5, "rejected": 10})
            self.assertEqual({x["id"] for x in rep_sf["passed"]}, {"ok_clean", "ok_telegraph", "ok_baton", "ok_onemore", "ok_tb"})
            self.assertEqual(len(json.loads(filt_out.read_text(encoding="utf-8"))["proposals"]), 5)

            p_vb = _run_cli("validate-batch", "--mode", "coop_std", "--proposals", str(bp), "--require-simple", "--strict")
            self.assertEqual(p_vb.returncode, 1, msg=p_vb.stdout + p_vb.stderr)
            rep_vb = json.loads(p_vb.stdout)
            self.assertEqual(rep_vb["summary"]["accepted_a"], 4)
            self.assertEqual(rep_vb["summary"]["track_b"], 1)
            self.assertEqual(rep_vb["summary"]["rejected"], 10)
            self.assertTrue(all("teach_sentence" in x for x in rep_vb["accepted_track_a"]))
            self.assertTrue(all("teach_sentence" in x for x in rep_vb["track_b_pending"]))

            # Filtered subset passes strictly with rc=0
            p_ok = _run_cli("validate-batch", "--mode", "coop_std", "--proposals", str(filt_out), "--require-simple", "--strict")
            self.assertEqual(p_ok.returncode, 0, msg=p_ok.stdout + p_ok.stderr)


if __name__ == "__main__":
    unittest.main()
