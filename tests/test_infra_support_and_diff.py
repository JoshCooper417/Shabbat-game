"""Ring 1 Infra tests: scripts/support_gate.py and scripts/ruleset_diff_checklist.py.

Pure Python 3.12 stdlib unittest suite (zero external dependencies).
"""

from __future__ import annotations

import json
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

from ruleset_diff_checklist import build_diff_checklist, format_markdown  # noqa: E402
from support_gate import check_model_support, compute_fiddliness  # noqa: E402

COOP_MANIFEST_PATH = REPO_ROOT / "tests" / "fixtures" / "wave10_coop_support.json"
GREM_MANIFEST_PATH = REPO_ROOT / "tests" / "fixtures" / "wave10_grem_support.json"
SUPPORT_CLI = SCRIPTS_DIR / "support_gate.py"
DIFF_CLI = SCRIPTS_DIR / "ruleset_diff_checklist.py"


def _write_json(td: str, name: str, obj: Any) -> Path:
    p = Path(td) / name
    p.write_text(json.dumps(obj), encoding="utf-8")
    return p


class TestSupportGate(unittest.TestCase):
    """Verify IN_SUPPORT, COLLIDING_FEATURES, UNENCODED_BLIND, EXTRAPOLATED_VISIBLE, fiddliness."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.coop_mf = json.loads(COOP_MANIFEST_PATH.read_text(encoding="utf-8"))
        cls.grem_mf = json.loads(GREM_MANIFEST_PATH.read_text(encoding="utf-8"))

    def test_wave10_baselines_in_support_zero_fiddliness(self) -> None:
        cs = check_model_support("coop_std", dict(self.coop_mf["base_ruleset"]), self.coop_mf)
        self.assertEqual(cs["status"], "IN_SUPPORT")
        self.assertTrue(cs["ok_for_eval"])
        self.assertTrue(cs["ok_for_promotion"])
        cf = compute_fiddliness("coop_std", dict(self.coop_mf["base_ruleset"]))
        self.assertEqual(cf["cost"], 0.0)
        self.assertEqual(cf["card_conflicts"], [])

        gs = check_model_support("1v3_gremlin", dict(self.grem_mf["base_config"]), self.grem_mf)
        self.assertEqual(gs["status"], "IN_SUPPORT")
        self.assertTrue(gs["ok_for_eval"])
        self.assertTrue(gs["ok_for_promotion"])
        gf = compute_fiddliness("1v3_gremlin", dict(self.grem_mf["base_config"]))
        self.assertEqual(gf["cost"], 0.0)
        self.assertEqual(gf["card_conflicts"], [])

    def test_wave5_pair_and_single_track_a_collisions(self) -> None:
        # Pair collision: one_more_thing + baton_pass
        cfg_pair = dict(self.coop_mf["base_ruleset"])
        cfg_pair["one_more_thing"] = True
        cfg_pair["baton_pass"] = True
        res_pair = check_model_support("coop_std", cfg_pair, self.coop_mf)
        self.assertEqual(res_pair["status"], "COLLIDING_FEATURES")
        self.assertFalse(res_pair["ok_for_eval"])
        self.assertFalse(res_pair["ok_for_promotion"])
        self.assertTrue(any("one_more_thing+baton_pass" in c for c in res_pair["colliding"]))

        # Single Wave 5 flag clobbering active Track A slot
        cfg_single = dict(self.coop_mf["base_ruleset"])
        cfg_single["baton_pass"] = True
        cfg_single["zone_blocked_lockout"] = True
        res_single = check_model_support("coop_std", cfg_single, self.coop_mf)
        self.assertEqual(res_single["status"], "COLLIDING_FEATURES")
        self.assertFalse(res_single["ok_for_eval"])
        self.assertIn("baton_pass->zone_blocked_lockout", res_single["colliding"])

        # Rush hour surge clobbering clean_house_to_win
        cfg_rhs = dict(self.coop_mf["base_ruleset"])
        cfg_rhs["rush_hour_surge"] = True
        cfg_rhs["clean_house_to_win"] = "MAX_1_BLOCKED"
        res_rhs = check_model_support("coop_std", cfg_rhs, self.coop_mf)
        self.assertEqual(res_rhs["status"], "COLLIDING_FEATURES")
        self.assertIn("rush_hour_surge->clean_house_to_win", res_rhs["colliding"])

    def test_unencoded_blind_both_modes(self) -> None:
        cfg_c = dict(self.coop_mf["base_ruleset"])
        cfg_c["max_blocked_meltdown"] = 5
        rc = check_model_support("coop_std", cfg_c, self.coop_mf)
        self.assertEqual(rc["status"], "UNENCODED_BLIND")
        self.assertFalse(rc["ok_for_eval"])
        self.assertIn("max_blocked_meltdown", rc["unencoded"])

        cfg_g = dict(self.grem_mf["base_config"])
        cfg_g["box_aviel"] = False
        rg = check_model_support("1v3_gremlin", cfg_g, self.grem_mf)
        self.assertEqual(rg["status"], "UNENCODED_BLIND")
        self.assertFalse(rg["ok_for_eval"])
        self.assertIn("box_aviel", rg["unencoded"])

    def test_extrapolated_visible_both_modes(self) -> None:
        cfg_c = dict(self.coop_mf["base_ruleset"])
        cfg_c["total_chores"] = 19
        rc = check_model_support("coop_std", cfg_c, self.coop_mf)
        self.assertEqual(rc["status"], "EXTRAPOLATED_VISIBLE")
        self.assertTrue(rc["ok_for_eval"])
        self.assertFalse(rc["ok_for_promotion"])
        self.assertIn("total_chores", rc["out_of_range"])

        cfg_g = dict(self.grem_mf["base_config"])
        cfg_g["clock_len"] = 7
        rg = check_model_support("1v3_gremlin", cfg_g, self.grem_mf)
        self.assertEqual(rg["status"], "EXTRAPOLATED_VISIBLE")
        self.assertTrue(rg["ok_for_eval"])
        self.assertFalse(rg["ok_for_promotion"])
        self.assertIn("clock_len", rg["out_of_range"])

    def test_fiddliness_tiers_0_1_2_3(self) -> None:
        cfg0 = dict(self.coop_mf["base_ruleset"])
        cfg0["total_chores"] = 14
        cfg0["clock_length"] = 7
        self.assertEqual(compute_fiddliness("coop_std", cfg0)["cost"], 0.0)

        cfg1 = dict(cfg0)
        cfg1["chore_row_target"] = 5
        f1 = compute_fiddliness("coop_std", cfg1)
        self.assertEqual(f1["cost"], 1.0)
        self.assertTrue(f1["tier1_ok"])

        cfg2 = dict(cfg1)
        cfg2["telegraphed_next_event"] = True
        f2 = compute_fiddliness("coop_std", cfg2)
        self.assertEqual(f2["cost"], 3.0)
        self.assertFalse(f2["tier1_ok"])
        self.assertTrue(f2["tier2_ok"])

        cfg3 = dict(cfg2)
        cfg3["blocked_stops_movement"] = True
        f3 = compute_fiddliness("coop_std", cfg3)
        self.assertGreaterEqual(f3["cost"], 6.0)
        self.assertFalse(f3["tier2_ok"])
        self.assertTrue(any("blocked_stops_movement" in m for m in f3["card_conflicts"]))

        gg = dict(self.grem_mf["base_config"])
        gg["allow_lure"] = True
        fg = compute_fiddliness("1v3_gremlin", gg)
        self.assertGreaterEqual(fg["cost"], 3.0)
        self.assertTrue(any("allow_lure" in m for m in fg["card_conflicts"]))

    def test_support_gate_cli_exit_codes_and_exploratory_flag(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            p_ok = _write_json(td, "ok.json", self.coop_mf["base_ruleset"])
            r_ok = subprocess.run(
                [sys.executable, str(SUPPORT_CLI), "--mode", "coop_std", "--config", str(p_ok), "--manifest", str(COOP_MANIFEST_PATH)],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(r_ok.returncode, 0, r_ok.stderr)
            self.assertTrue(json.loads(r_ok.stdout)["ok"])

            cfg_col = dict(self.coop_mf["base_ruleset"])
            cfg_col["baton_pass"] = True
            cfg_col["zone_blocked_lockout"] = True
            p_col = _write_json(td, "col.json", cfg_col)
            r_col = subprocess.run(
                [sys.executable, str(SUPPORT_CLI), "--mode", "coop_std", "--config", str(p_col), "--manifest", str(COOP_MANIFEST_PATH)],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(r_col.returncode, 2)
            self.assertEqual(json.loads(r_col.stdout)["support"]["status"], "COLLIDING_FEATURES")

            cfg_un = dict(self.coop_mf["base_ruleset"])
            cfg_un["max_blocked_meltdown"] = 5
            p_un = _write_json(td, "un.json", cfg_un)
            r_un = subprocess.run(
                [sys.executable, str(SUPPORT_CLI), "--mode", "coop_std", "--config", str(p_un), "--manifest", str(COOP_MANIFEST_PATH)],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(r_un.returncode, 2)
            self.assertEqual(json.loads(r_un.stdout)["support"]["status"], "UNENCODED_BLIND")

            r_exp = subprocess.run(
                [
                    sys.executable, str(SUPPORT_CLI), "--mode", "coop_std",
                    "--config", str(p_un), "--manifest", str(COOP_MANIFEST_PATH),
                    "--allow-unencoded-exploratory",
                ],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(r_exp.returncode, 0, r_exp.stdout)
            self.assertTrue(json.loads(r_exp.stdout)["ok"])

            cfg_fid = dict(self.coop_mf["base_ruleset"])
            cfg_fid["telegraphed_next_event"] = True
            p_fid = _write_json(td, "fid.json", cfg_fid)
            r_fid = subprocess.run(
                [
                    sys.executable, str(SUPPORT_CLI), "--mode", "coop_std",
                    "--config", str(p_fid), "--manifest", str(COOP_MANIFEST_PATH),
                    "--max-cost", "1.0",
                ],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(r_fid.returncode, 2)
            self.assertFalse(json.loads(r_fid.stdout)["ok"])


class TestRulesetDiffChecklist(unittest.TestCase):
    """Verify classification into ZERO_REPRINT_SETUP_ONLY, HOUSE_RULE_ADDENDUM, CARD_TEXT_CONFLICT."""

    def test_zero_diff_baseline(self) -> None:
        coop_mf = json.loads(COOP_MANIFEST_PATH.read_text(encoding="utf-8"))
        cl = build_diff_checklist("coop_std", dict(coop_mf["base_ruleset"]))
        self.assertEqual(cl["total_changes"], 0)
        self.assertFalse(cl["reprint_required"])
        self.assertEqual(cl["setup_only"], [])
        self.assertEqual(cl["house_rules"], [])
        self.assertEqual(cl["card_conflicts"], [])

    def test_all_three_categories_and_cli_formats(self) -> None:
        coop_mf = json.loads(COOP_MANIFEST_PATH.read_text(encoding="utf-8"))
        cfg = dict(coop_mf["base_ruleset"])
        cfg["total_chores"] = 14
        cfg["telegraphed_next_event"] = True
        cfg["blocked_stops_movement"] = True

        cl = build_diff_checklist("coop_std", cfg)
        self.assertEqual(cl["total_changes"], 3)
        self.assertTrue(cl["reprint_required"])
        self.assertEqual([x["field"] for x in cl["setup_only"]], ["total_chores"])
        self.assertEqual(cl["setup_only"][0]["category"], "ZERO_REPRINT_SETUP_ONLY")
        self.assertEqual([x["field"] for x in cl["house_rules"]], ["telegraphed_next_event"])
        self.assertEqual(cl["house_rules"][0]["category"], "HOUSE_RULE_ADDENDUM")
        self.assertEqual([x["field"] for x in cl["card_conflicts"]], ["blocked_stops_movement"])
        self.assertEqual(cl["card_conflicts"][0]["category"], "CARD_TEXT_CONFLICT")

        md = format_markdown(cl)
        self.assertIn("Physical reprint required:** YES", md)
        self.assertIn("blocked_stops_movement", md)

        with tempfile.TemporaryDirectory() as td:
            p = _write_json(td, "cand.json", cfg)
            rj = subprocess.run(
                [sys.executable, str(DIFF_CLI), "--mode", "coop_std", "--config", str(p), "--format", "json"],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(rj.returncode, 0, rj.stderr)
            self.assertEqual(json.loads(rj.stdout), cl)

            rm = subprocess.run(
                [sys.executable, str(DIFF_CLI), "--mode", "coop_std", "--config", str(p), "--format", "md"],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(rm.returncode, 0, rm.stderr)
            self.assertIn("# Ruleset Diff Checklist", rm.stdout)

    def test_gremlin_card_conflict(self) -> None:
        grem_mf = json.loads(GREM_MANIFEST_PATH.read_text(encoding="utf-8"))
        cfg = dict(grem_mf["base_config"])
        cfg["box_aviel"] = False
        cfg["clock_len"] = 7
        cl = build_diff_checklist("1v3_gremlin", cfg)
        self.assertTrue(cl["reprint_required"])
        self.assertEqual([x["field"] for x in cl["card_conflicts"]], ["box_aviel"])
        self.assertEqual([x["field"] for x in cl["setup_only"]], ["clock_len"])


if __name__ == "__main__":
    unittest.main()
