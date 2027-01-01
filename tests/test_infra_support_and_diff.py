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

    def test_gremlin_all4_default_fields_zero_cost(self) -> None:
        from support_gate import GREM_BASELINE

        self.assertEqual(compute_fiddliness("1v3_gremlin", dict(GREM_BASELINE))["cost"], 0.0)

        k1_cfg = {
            "total_chores": 15,
            "rhythm": "raw4",
            "balagan_limit": 6,
            "clock_len": 7,
            "start_tools": 2,
            "grem_plays": 4,
            "tool_on_team_chore": True,
            "box_aviel": True,
            "allow_lure": False,
            "start_clutter": 8,
            "chore_row_size": 4,
            "start_center": False,
            "all_team_chores": True,
            "grem_hand_size": 3,
            "dt_choose_both": False,
        }
        fk1 = compute_fiddliness("1v3_gremlin", k1_cfg)
        self.assertEqual(fk1["cost"], 3.0)
        self.assertTrue(fk1["tier2_ok"])

        k1_noatc = dict(k1_cfg, all_team_chores=False)
        fk1_n = compute_fiddliness("1v3_gremlin", k1_noatc)
        self.assertEqual(fk1_n["cost"], 2.0)
        self.assertTrue(fk1_n["tier1_ok"])

        w3d_cfg = {
            "total_chores": 13,
            "rhythm": "raw4",
            "balagan_limit": 6,
            "clock_len": 6,
            "start_tools": 1,
            "grem_plays": 4,
            "tool_on_team_chore": True,
            "box_aviel": True,
            "allow_lure": False,
            "start_clutter": 5,
            "chore_row_size": 5,
        }
        self.assertEqual(compute_fiddliness("1v3_gremlin", w3d_cfg)["cost"], 3.0)

        b1_cfg = dict(k1_cfg, clock_len=6, total_chores=14, start_clutter=9, r1_grem_skip=False)
        self.assertEqual(compute_fiddliness("1v3_gremlin", b1_cfg)["cost"], 3.0)
        b1_r1s = dict(b1_cfg, r1_grem_skip=True)
        fb1 = compute_fiddliness("1v3_gremlin", b1_r1s)
        self.assertEqual(fb1["cost"], 4.0)
        self.assertTrue(fb1["tier2_ok"])
        b4_r1s = dict(b1_r1s, total_chores=15, all_team_chores=False)
        self.assertEqual(compute_fiddliness("1v3_gremlin", b4_r1s)["cost"], 3.0)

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


class TestCardInvariants(unittest.TestCase):
    """Verify tests/fixtures/card_invariants.json matches src/data/cards.ts verbatim."""

    def test_card_invariants_match_cards_ts(self) -> None:
        inv_path = REPO_ROOT / "tests" / "fixtures" / "card_invariants.json"
        self.assertTrue(inv_path.is_file(), "Missing tests/fixtures/card_invariants.json")
        inv = json.loads(inv_path.read_text(encoding="utf-8"))

        # Load exact counts & rulesText directly from src/data/cards.ts via Node 22
        js = (
            "import fs from 'node:fs';"
            "import { registerHooks } from 'node:module';"
            "import path from 'node:path';"
            "import { fileURLToPath, pathToFileURL } from 'node:url';"
            "const root = process.cwd();"
            "registerHooks({"
            "  resolve(s, c, n) {"
            "    if ((s.startsWith('./') || s.startsWith('../')) && !path.extname(s) && c.parentURL) {"
            "      const b = path.resolve(path.dirname(fileURLToPath(c.parentURL)), s);"
            "      for (const e of ['.ts', '.tsx', '/index.ts']) { if (fs.existsSync(b + e)) return n(pathToFileURL(b + e).href, c); }"
            "    }"
            "    return n(s, c);"
            "  },"
            "  load(u, c, n) {"
            "    if (u.endsWith('.ts')) {"
            "      const src = fs.readFileSync(fileURLToPath(u), 'utf8');"
            "      const names = [...src.matchAll(/^\\s*export\\s+(?:interface|type)\\s+([A-Za-z0-9_]+)/gm)].map(m => m[1]);"
            "      const res = n(u, c);"
            "      if (names.length && (typeof res.source === 'string' || res.source instanceof Uint8Array)) {"
            "        const t = typeof res.source === 'string' ? res.source : Buffer.from(res.source).toString('utf8');"
            "        return { ...res, source: t + '\\n' + [...new Set(names)].map(x => `export const ${x} = undefined;`).join('\\n') + '\\n' };"
            "      }"
            "      return res;"
            "    }"
            "    return n(u, c);"
            "  }"
            "});"
            "const m = await import(pathToFileURL(path.join(root, 'src/data/cards.ts')).href);"
            "console.log(JSON.stringify({"
            "  helpers: Object.values(m.HELPER_DEFS).map(h => ({ id: h.id, powers: h.powers.map(p => p.text) })),"
            "  rooms: m.ROOM_DECK.length,"
            "  chores: m.CHORE_DECK.map(c => ({ id: c.id, type: c.type, rulesText: c.rulesText })),"
            "  tools: m.TOOL_DECK.map(t => ({ kind: t.kind, title: t.title, rulesText: t.rulesText })),"
            "  slow_downs: m.SLOW_DOWN_DECK.map(s => ({ id: s.id, kind: s.kind, zone: s.zone ?? null, rulesText: s.rulesText })),"
            "  clocks: { fri: m.CLOCK_DECK.filter(c => !c.isShabbatBegins).length, shab: m.CLOCK_DECK.filter(c => c.isShabbatBegins).length },"
            "}));"
        )
        proc = subprocess.run(
            ["node", "--input-type=module", "-e", js],
            cwd=str(REPO_ROOT), capture_output=True, text=True, check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        live = json.loads(proc.stdout)

        c = inv["counts"]
        self.assertEqual(c["total_cards"], 72)
        self.assertEqual(c["helpers"], len(live["helpers"]))
        self.assertEqual(c["rooms"], live["rooms"])
        self.assertEqual(c["rooms_dealt_per_game"], 9)
        self.assertEqual(c["chores"], len(live["chores"]))
        self.assertEqual(c["chores_team"], sum(1 for x in live["chores"] if x["type"] == "TEAM_CHORE"))
        self.assertEqual(c["chores_errand"], sum(1 for x in live["chores"] if x["type"] == "ERRAND"))
        self.assertEqual(c["tools"], len(live["tools"]))
        self.assertEqual(c["slow_downs"], len(live["slow_downs"]))
        self.assertEqual(c["clocks_friday_afternoon"], live["clocks"]["fri"])
        self.assertEqual(c["clocks_shabbat_begins"], live["clocks"]["shab"])
        self.assertEqual(
            c["single_zone_slow_downs_by_zone"],
            {"KITCHEN": 3, "DOWNSTAIRS": 4, "TABLE": 4, "UPSTAIRS": 4},
        )
        self.assertEqual(c["tools_by_kind"], {"ICE_COFFEE": 4, "SNACK_SUMMONS": 3, "EARLY_PREP": 3})

        # Verify verbatim rulesText matches src/data/cards.ts
        live_helper_texts = {h["id"]: h["powers"] for h in live["helpers"]}
        for h in inv["helpers"]:
            self.assertEqual([p["rulesText"] for p in h["powers"]], live_helper_texts[h["id"]])

        live_tool_text = {t["kind"]: t["rulesText"] for t in live["tools"]}
        for t in inv["tools"]:
            self.assertEqual(t["rulesText"], live_tool_text[t["kind"]])

        live_chore_text = {x["id"]: x["rulesText"] for x in live["chores"]}
        for m in inv["missions"]:
            self.assertEqual(m["rulesText"], live_chore_text[m["id"]])

        live_slow_text = {x["id"]: x["rulesText"] for x in live["slow_downs"]}
        for s in inv["slow_downs"]:
            self.assertEqual(s["rulesText"], live_slow_text[s["id"]])

        # Verify key hard-invariant verbatim clauses appear in printed tool/slow-down text
        all_text = " ".join(list(live_tool_text.values()) + list(live_slow_text.values()))
        for hi in inv["hard_invariants"]:
            self.assertIn(hi["verbatim_clause"], all_text, f"Missing clause for {hi['id']}")

        self.assertIn("mode2_override_contract", inv)
        self.assertEqual(inv["mode2_override_contract"]["approved_policy"], "strict_printed_fidelity_and_reduce_overrides")


if __name__ == "__main__":
    unittest.main()
