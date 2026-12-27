"""Ring 1 Layer 4 tests (Phase 3): Zero-Token Tier 1 Parametric Optimizer
(scripts/tier1_opt.py) stress tests using pluggable --backend mock.

Pure Python 3.12 stdlib unittest suite (zero external dependencies).
"""

from __future__ import annotations

import json
import math
import random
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

TIER1_CLI = SCRIPTS_DIR / "tier1_opt.py"
OMBUDSMAN_CLI = REPO_ROOT / "ombudsman" / "verify.py"


def _import_tier1():
    import tier1_opt  # type: ignore[import-not-found]
    return tier1_opt


class PlantedSurfaceMockEvaluator:
    """Deterministic controllable mock evaluator for Tier 1 optimizer stress tests.

    Models:
    - True win rate surface over Co-op or Gremlin configs (strictly monotonic in difficulty).
    - Controllable binomial noise seeded per (config_hash, seed) for CRN paired-seed coupling.
    - Controllable zero-shot underestimation bias (e.g. -0.14 on Moderate-Drift configs)
      that vanishes after warmstart_finetune().
    - Controllable Stage 3 calibration error (ECE / Brier) and search-depth delta.
    - Optional crash injection after `crash_after_evals` uncached evaluations.
    - Exact call log recording every (config_hash, stage, model_id, seed_start, seed_end).
    """

    def __init__(
        self,
        mode: str,
        true_wr_fn: Any,
        *,
        oracle_wr_fn: Any | None = None,
        zero_shot_bias_fn: Any | None = None,
        ece_fn: Any | None = None,
        brier_fn: Any | None = None,
        quality_fn: Any | None = None,
        deterministic_wr: bool = False,
        crash_after_evals: int | None = None,
    ) -> None:
        self.mode = mode
        self.true_wr_fn = true_wr_fn
        self.oracle_wr_fn = oracle_wr_fn
        self.zero_shot_bias_fn = zero_shot_bias_fn or (lambda _cfg, _stage: 0.0)
        self.ece_fn = ece_fn or (lambda _cfg, _ft: (0.04, 0.04))
        self.brier_fn = brier_fn or (lambda _cfg, _ft: (0.12, 0.12))
        self.quality_fn = quality_fn or (lambda _cfg: 0.12)
        self.deterministic_wr = deterministic_wr
        self.crash_after_evals = crash_after_evals

        self.eval_calls: list[tuple[str, str, str, int, int]] = []
        self.ft_calls: list[str] = []
        self._uncached_count = 0

    def _cfg_hash(self, cfg: dict[str, Any]) -> str:
        t1 = _import_tier1()
        return t1.config_hash(self.mode, cfg)

    def _check_crash(self) -> None:
        self._uncached_count += 1
        if self.crash_after_evals is not None and self._uncached_count > self.crash_after_evals:
            raise RuntimeError("INJECTED_CRASH_FOR_RESUME_TEST")

    def _simulate_seed_wins(self, p: float, seed_start: int, seed_end: int) -> list[int]:
        p = max(0.0, min(1.0, float(p)))
        n = seed_end - seed_start + 1
        if self.deterministic_wr:
            k = int(round(p * n))
            return [1] * k + [0] * (n - k)
        # Paired Common Random Numbers: uniform draw depends ONLY on seed (induces rho ~ 0.7-1.0)
        wins: list[int] = []
        for s in range(seed_start, seed_end + 1):
            u = random.Random(s * 2654435761 + 17).random()
            wins.append(1 if u < p else 0)
        return wins

    def eval_stage0_oracle(
        self, mode: str, cfg: dict[str, Any], seed_start: int, seed_end: int
    ) -> dict[str, Any]:
        self._check_crash()
        ch = self._cfg_hash(cfg)
        self.eval_calls.append((ch, "stage0", "oracle", seed_start, seed_end))
        p_true = float(self.true_wr_fn(cfg))
        p_orc = float(self.oracle_wr_fn(cfg)) if self.oracle_wr_fn else min(1.0, p_true + 0.08)
        sw = self._simulate_seed_wins(p_orc, seed_start, seed_end)
        n = len(sw)
        w = sum(sw)
        return {
            "wins": w,
            "n": n,
            "wr": w / n,
            "casual_wr": max(0.0, p_true - 0.55),
            "seed_wins": sw,
        }

    def eval_stage(
        self,
        mode: str,
        cfg: dict[str, Any],
        stage: str,
        seed_start: int,
        seed_end: int,
        model_id: str = "base",
    ) -> dict[str, Any]:
        self._check_crash()
        ch = self._cfg_hash(cfg)
        self.eval_calls.append((ch, stage, model_id, seed_start, seed_end))
        is_ft = model_id != "base"
        p_true = float(self.true_wr_fn(cfg))
        bias = 0.0 if is_ft else float(self.zero_shot_bias_fn(cfg, stage))
        p_eff = max(0.0, min(1.0, p_true + bias))
        sw = self._simulate_seed_wins(p_eff, seed_start, seed_end)
        n = len(sw)
        w = sum(sw)
        wr = w / n

        res: dict[str, Any] = {
            "wins": w,
            "n": n,
            "wr": wr,
            "seed_wins": sw,
            "model_id": model_id,
        }
        if stage in ("stage3", "stage4", "champion"):
            ece_t, ece_g = self.ece_fn(cfg, is_ft)
            br_t, br_g = self.brier_fn(cfg, is_ft)
            ece = max(ece_t, ece_g) if mode == "1v3_gremlin" else ece_t
            brier = max(br_t, br_g) if mode == "1v3_gremlin" else br_t
            stale = bool(ece > 0.15 or brier > 0.24)
            tcheb = float(self.quality_fn(cfg))
            lo, hi = (0.80, 0.95) if mode == "coop_std" else ((0.60, 0.80) if mode == "coop_hard" else (0.42, 0.58))
            gates_passed = (lo <= wr <= hi) and (not stale)
            res.update({
                "ece": ece,
                "ece_t": ece_t,
                "ece_g": ece_g,
                "brier": brier,
                "brier_t": br_t,
                "brier_g": br_g,
                "stale_net": stale,
                "gates_passed": gates_passed,
                "tchebycheff_loss": tcheb,
                "scorecard": {
                    "id": f"mock_{ch[:8]}_{stage}",
                    "mode": mode,
                    "n_seeds": n,
                    "net_health": (
                        {
                            "ece_t": round(ece_t, 6),
                            "ece_g": round(ece_g, 6),
                            "brier_t": round(br_t, 6),
                            "brier_g": round(br_g, 6),
                            "brier": round(brier, 6),
                            "bss": 0.25,
                            "auc": 0.88,
                            "auc_late": 0.95,
                            "llss_oof": 0.22,
                            "platt_a": 1.0,
                            "platt_applied": False,
                        }
                        if mode == "1v3_gremlin"
                        else {
                            "ece": round(ece, 6),
                            "brier": round(brier, 6),
                            "bss": 0.25,
                            "auc": 0.88,
                            "auc_late": 0.95,
                            "llss_oof": 0.22,
                            "platt_a": 1.0,
                            "platt_applied": False,
                        }
                    ),
                    "gates": {
                        "passed": gates_passed,
                        "failed": [] if gates_passed else (["stale_net"] if stale else ["w_master"]),
                    },
                    "skill": (
                        {
                            "w_child": 0.20,
                            "w_child_sym": 0.45,
                            "w_mix": max(0.0, wr - 0.08),
                            "w_master": round(wr, 4),
                            "r_fam": 0.84,
                            "d_team": 0.25,
                            "d_grem": 0.25,
                            "asym_agency": 1.0,
                        }
                        if mode == "1v3_gremlin"
                        else {
                            "w_rand": 0.0,
                            "w_child": 0.10,
                            "w_mix": round(max(0.0, wr - 0.20), 4),
                            "w_master": round(wr, 4),
                            "w_oracle": round(min(1.0, wr + 0.08), 4),
                            "r_fam": 0.76,
                        }
                    ),
                    "fairness": (
                        {"r2_setup": 0.03, "sigma_0": 0.05, "ambush": 0.03}
                        if mode == "1v3_gremlin"
                        else {"unwin": 0.01, "luck_tax": 0.08, "r2_setup": 0.02, "sigma_0": 0.06}
                    ),
                    "agency": (
                        {"dilemma_t": 0.40, "dilemma_g": 0.42, "triv": 0.15, "lookahead_q": 0.06, "b_eff": 2.6, "cushion": 0.45}
                        if mode == "1v3_gremlin"
                        else {"dilemma_t": 0.40, "triv": 0.20, "lookahead_q": 0.06, "b_eff": 2.4, "cushion": 0.48}
                    ),
                    "drama": (
                        {"susp": 0.62, "surp": 0.14, "comeback": 0.16, "zombie": 0.08, "zombie_loss": 0.04, "lead_chg": 1.6}
                        if mode == "1v3_gremlin"
                        else {"susp": 0.56, "surp": 0.12, "comeback": 0.14, "zombie": 0.08, "zombie_loss": 0.04}
                    ),
                    "pacing": {"nail": 0.60, "mu_r": 6.2, "cv_r": 0.14, "wipe": 0.01},
                    "variety": (
                        {"spot_h": 0.92, "dead_helper": 0.06, "subset_gap": 0.06, "loss_h": 0.85, "tool_h": 0.92, "dead_tools": 0}
                        if mode == "1v3_gremlin"
                        else {"spot_h": 0.93, "dead_helper": 0.05, "loss_h": None, "tool_h": 0.94, "dead_tools": 0}
                    ),
                    "pillars": [0.90, 0.90, 0.92, 0.92, 0.95],
                    "pareto_rank": 1 if gates_passed else None,
                    "tchebycheff_loss": round(tcheb, 6),
                    "flags": ["stale_net"] if stale else [],
                },
            })
        return res

    def warmstart_finetune(
        self, mode: str, cfg: dict[str, Any], out_dir: Path
    ) -> dict[str, Any]:
        ch = self._cfg_hash(cfg)
        self.ft_calls.append(ch)
        return {
            "model_id": f"ft_{ch[:8]}",
            "model_path": str(out_dir / f"ft_{ch[:8]}.bin"),
            "support_manifest": None,
        }


class TestStageSeedsAndGridCanonicalization(unittest.TestCase):
    """Exact disjoint stage seed blocks, canonicalized Gremlin grid, Co-op physical guards,
    drift classification, and signed difficulty partial order.
    """

    def test_stage_seed_blocks_strictly_pairwise_disjoint(self) -> None:
        t1 = _import_tier1()
        expected = {
            "stage1": (1001, 1024),
            "stage2": (1025, 1084),
            "stage3": (2001, 2120),
            "stage4": (3001, 3200),
            "champion": (4001, 4500),
        }
        for name, rng in expected.items():
            self.assertEqual(t1.STAGE_SEED_BLOCKS[name], rng, f"Wrong seed range for {name}")

        seen: set[int] = set()
        for name, (s0, s1) in expected.items():
            cur = set(range(s0, s1 + 1))
            self.assertEqual(seen & cur, set(), f"Seed overlap detected at {name}")
            seen |= cur
        # Must also remain strictly disjoint from Ombudsman holdout vault (9001..9100)
        self.assertEqual(seen & set(range(9001, 9101)), set())

    def test_gremlin_grid_canonicalization_excludes_illegal_rhythm_pairs(self) -> None:
        t1 = _import_tier1()
        space = {
            "total_chores": [8, 10, 12],
            "clock_len": [5, 6, 7],
            "rhythm": ["raw", "inter2", "end2", "end3"],
            "grem_plays": [2, 3],
        }
        grid = t1.expand_and_canonicalize_grid("1v3_gremlin", space)
        # Raw Cartesian = 3 * 3 * 4 * 2 = 72; excluding (end2, 3) and (end3, 2) removes 18 -> 54 valid configs
        self.assertEqual(len(grid), 54)
        for cfg in grid:
            self.assertFalse(
                cfg["rhythm"] == "end2" and cfg["grem_plays"] == 3,
                "Canonicalized Gremlin grid must exclude (rhythm=end2, grem_plays=3)",
            )
            self.assertFalse(
                cfg["rhythm"] == "end3" and cfg["grem_plays"] == 2,
                "Canonicalized Gremlin grid must exclude (rhythm=end3, grem_plays=2)",
            )

    def test_coop_grid_filters_inventory_and_feature_collisions(self) -> None:
        t1 = _import_tier1()
        space = {
            "total_chores": [14, 15],
            "starting_toolbox_count": [2, 5],
            "event_deck_tool_count": [4, 7],  # 5 + 7 = 12 > 7 + 3 = 10 -> illegal!
            "one_more_thing": [False, True],
            "baton_pass": [False, True],  # both True -> COLLIDING_FEATURES!
        }
        grid = t1.expand_and_canonicalize_grid("coop_std", space)
        self.assertGreater(len(grid), 0)
        for cfg in grid:
            max_tools = 7 + int(cfg.get("max_aviel_in_play", 3))
            self.assertLessEqual(
                cfg["starting_toolbox_count"] + cfg["event_deck_tool_count"],
                max_tools,
                f"Illegal tool inventory leaked into Co-op grid: {cfg}",
            )
            self.assertFalse(
                cfg["one_more_thing"] and cfg["baton_pass"],
                f"Colliding Wave 5 pair leaked into Co-op grid: {cfg}",
            )

    def test_drift_classification_and_partial_order(self) -> None:
        t1 = _import_tier1()
        from support_gate import COOP_BASELINE, GREM_BASELINE

        # Co-op drift classes
        c_low = dict(COOP_BASELINE, total_chores=16, clock_length=7, box_time_flies=True)
        c_mod = dict(COOP_BASELINE, end_of_round_blocked_tax_threshold=3)
        c_ood = dict(COOP_BASELINE, max_blocked_meltdown=5)
        self.assertEqual(t1.classify_drift("coop_std", c_low), "low")
        self.assertEqual(t1.classify_drift("coop_std", c_mod), "moderate")
        self.assertEqual(t1.classify_drift("coop_std", c_ood), "ood_high")

        # Gremlin drift classes
        g_low = dict(GREM_BASELINE, total_chores=11, clock_len=5)
        g_mod = dict(GREM_BASELINE, balagan_limit=4)
        g_ood = dict(GREM_BASELINE, allow_lure=True)
        self.assertEqual(t1.classify_drift("1v3_gremlin", g_low), "low")
        self.assertEqual(t1.classify_drift("1v3_gremlin", g_mod), "moderate")
        self.assertEqual(t1.classify_drift("1v3_gremlin", g_ood), "ood_high")

        # Partial order monotonicity: 14M/7C <=_hard 16M/6C, but 14M/5C vs 16M/7C are incomparable
        c_easy = dict(COOP_BASELINE, total_chores=14, clock_length=7)
        c_hard = dict(COOP_BASELINE, total_chores=16, clock_length=6)
        c_incomp = dict(COOP_BASELINE, total_chores=14, clock_length=5)
        self.assertTrue(t1.dominates_harder("coop_std", c_easy, c_hard))
        self.assertFalse(t1.dominates_harder("coop_std", c_hard, c_easy))
        self.assertFalse(t1.dominates_harder("coop_std", c_incomp, c_hard))
        self.assertFalse(t1.dominates_harder("coop_std", c_hard, c_incomp))

        # Gremlin different rhythm classes must NOT dominate each other
        g_r1 = dict(GREM_BASELINE, rhythm="raw", grem_plays=2, total_chores=8)
        g_r2 = dict(GREM_BASELINE, rhythm="end3", grem_plays=3, total_chores=12)
        self.assertFalse(t1.dominates_harder("1v3_gremlin", g_r1, g_r2))


class TestConePruningBinarySearchAndLHS(unittest.TestCase):
    """Cone pruning + total_chores binary search efficiency (<= 35/120), Oracle beam-slack,
    and >3-knob LHS + local coordinate refinement.
    """

    def test_3knob_low_drift_120_configs_evaluates_at_most_35_and_finds_optimum(self) -> None:
        t1 = _import_tier1()
        # 12 total_chores * 5 clock_length * 2 box_time_flies = 120 Low-Drift configs
        space = {
            "total_chores": list(range(7, 19)),  # 12 values: 7..18
            "clock_length": [4, 5, 6, 7, 8],     # 5 values
            "box_time_flies": [False, True],     # 2 values
        }
        # Planted monotone surface: optimum at (15M, 6C, box_time_flies=False) -> WR = 0.88 (target [0.80, 0.95])
        def true_wr(cfg: dict[str, Any]) -> float:
            m = cfg["total_chores"]
            c = cfg["clock_length"]
            btf = 0.05 if cfg["box_time_flies"] else 0.0
            return max(0.0, min(1.0, 0.88 - 0.10 * (m - 15) + 0.14 * (c - 6) + btf))

        def quality(cfg: dict[str, Any]) -> float:
            # Strictly best Tchebycheff loss at planted optimum (15M, 6C, btf=False)
            d = abs(cfg["total_chores"] - 15) + abs(cfg["clock_length"] - 6) + (1 if cfg["box_time_flies"] else 0)
            return 0.05 + 0.04 * d

        ev = PlantedSurfaceMockEvaluator("coop_std", true_wr, quality_fn=quality, deterministic_wr=True)
        with tempfile.TemporaryDirectory() as td:
            summary = t1.run_tier1_opt("coop_std", space, Path(td), evaluator=ev, seed=42)
            self.assertEqual(summary["total_grid_size"], 120)
            self.assertLessEqual(
                summary["stage1_evaluated"],
                35,
                f"Expected <= 35/120 Stage 1 evals via cone pruning + binary search, got {summary['stage1_evaluated']}",
            )
            self.assertGreater(summary["cone_pruned_count"], 0, "Expected cone pruning to prune dominated cones")
            self.assertGreaterEqual(len(summary["finalists"]), 1)
            top = summary["finalists"][0]["config"]
            self.assertEqual((top["total_chores"], top["clock_length"], top["box_time_flies"]), (15, 6, False))
            # Low-Drift with ECE=0.04 <= 0.08 must skip warm-start fine-tuning
            self.assertEqual(summary["warmstarts_run"], [])
            self.assertEqual(ev.ft_calls, [])

    def test_oracle_beam_slack_protects_borderline_and_prunes_truly_unwinnable(self) -> None:
        t1 = _import_tier1()
        # Co-op Std target L = 0.80. Beam slack = 0.05 -> prune only if Oracle UCB < 0.75.
        space = {
            "total_chores": [14, 15, 16, 17, 18],
            "clock_length": [6],
        }
        # 14M: Oracle=0.95 (safe); 15M: Oracle=0.79 (within beam slack of L=0.80 -> MUST NOT prune!);
        # 16M: Oracle=0.35 (UCB << 0.75 -> MUST prune 16M, 17M, 18M before Stage 1!)
        orc_map = {14: 0.95, 15: 0.79, 16: 0.35, 17: 0.20, 18: 0.10}
        wr_map = {14: 0.92, 15: 0.84, 16: 0.30, 17: 0.15, 18: 0.05}

        ev = PlantedSurfaceMockEvaluator(
            "coop_std",
            lambda c: wr_map[c["total_chores"]],
            oracle_wr_fn=lambda c: orc_map[c["total_chores"]],
            deterministic_wr=True,
        )
        with tempfile.TemporaryDirectory() as td:
            summary = t1.run_tier1_opt("coop_std", space, Path(td), evaluator=ev, seed=7)
            s1_chores = {
                ch for (ch, st, _m, _s0, _s1) in ev.eval_calls if st == "stage1"
            }
            from support_gate import COOP_BASELINE
            ch_15 = t1.config_hash("coop_std", dict(COOP_BASELINE, total_chores=15, clock_length=6))
            ch_16 = t1.config_hash("coop_std", dict(COOP_BASELINE, total_chores=16, clock_length=6))
            ch_18 = t1.config_hash("coop_std", dict(COOP_BASELINE, total_chores=18, clock_length=6))
            self.assertIn(ch_15, s1_chores, "Borderline Oracle=0.79 (within 0.05 beam-slack) must reach Stage 1")
            self.assertNotIn(ch_16, s1_chores, "Unwinnable Oracle=0.35 must be pruned at Stage 0 before Stage 1")
            self.assertNotIn(ch_18, s1_chores, "Harder cone member 18M must be cone-pruned before Stage 1")
            self.assertGreaterEqual(summary["cone_pruned_count"], 1)

    def test_gt3_knob_lhs_plus_local_refinement(self) -> None:
        t1 = _import_tier1()
        # 5 knobs -> Cartesian size = 5 * 4 * 3 * 3 * 2 = 360 (> 3 knobs triggers LHS + local refinement)
        space = {
            "total_chores": [12, 14, 15, 16, 18],
            "clock_length": [5, 6, 7, 8],
            "event_draw_on_clock_remaining": [1, 2, 3],
            "end_of_round_blocked_tax_threshold": [-1, 3, 5],
            "box_time_flies": [False, True],
        }
        def true_wr(cfg: dict[str, Any]) -> float:
            m = cfg["total_chores"]
            c = cfg["clock_length"]
            cr = cfg["event_draw_on_clock_remaining"]
            tx = 10 if cfg["end_of_round_blocked_tax_threshold"] in (None, -1) else cfg["end_of_round_blocked_tax_threshold"]
            btf = 0.04 if cfg["box_time_flies"] else 0.0
            return max(0.0, min(1.0, 0.87 - 0.08 * (m - 15) + 0.10 * (c - 6) - 0.03 * (cr - 3) + 0.01 * (tx - 10) + btf))

        ev = PlantedSurfaceMockEvaluator("coop_std", true_wr, deterministic_wr=True)
        with tempfile.TemporaryDirectory() as td:
            summary = t1.run_tier1_opt(
                "coop_std", space, Path(td), evaluator=ev, lhs_samples=24, local_refine_rounds=1, seed=11
            )
            self.assertEqual(summary["total_grid_size"], 360)
            self.assertLessEqual(summary["stage1_evaluated"], 64, "LHS + local refine exceeded budget")
            self.assertGreaterEqual(len(summary["finalists"]), 1)
            self.assertTrue(summary["finalists"][0]["stage4"]["gates_passed"])


class TestDriftGuardWarmStartAndNeighborSnap(unittest.TestCase):
    """Moderate-Drift -0.14 zero-shot underestimation recovery, two-sided 1v3 drift guard,
    and post-FT ±1 neighbor snap.
    """

    def test_moderate_drift_underestimation_survives_stages1_2_and_recovers_in_stage4(self) -> None:
        t1 = _import_tier1()
        # Single moderate-drift knob varied (tax=3 -> Moderate Drift)
        space = {
            "total_chores": [13, 14, 15, 16],
            "clock_length": [6],
            "end_of_round_blocked_tax_threshold": [3],
        }
        # True WR at 15M is 0.86 (square in [0.80, 0.95]), but zero-shot underestimates by -0.14 -> 0.72!
        # Under Low-Drift bounds (L - 0.06 = 0.74), 0.72 would be rejected; under Moderate-Drift (L - 0.18 = 0.62,
        # lower cone prune disabled), 15M MUST survive Stages 1-2, trigger Stage 4 warm-start via ECE=0.22 > 0.15,
        # and recover true WR = 0.86 in Stage 4!
        wr_map = {13: 0.98, 14: 0.93, 15: 0.86, 16: 0.60}

        def zs_bias(cfg: dict[str, Any], stage: str) -> float:
            return -0.14 if cfg["total_chores"] == 15 else 0.0

        def ece_fn(cfg: dict[str, Any], is_ft: bool) -> tuple[float, float]:
            if cfg["total_chores"] == 15 and not is_ft:
                return (0.22, 0.22)  # triggers Rubric 12 drift guard -> warm-start FT
            return (0.04, 0.04)

        def quality_fn(cfg: dict[str, Any]) -> float:
            return 0.04 if cfg["total_chores"] == 15 else 0.20

        ev = PlantedSurfaceMockEvaluator(
            "coop_std",
            lambda c: wr_map[c["total_chores"]],
            zero_shot_bias_fn=zs_bias,
            ece_fn=ece_fn,
            quality_fn=quality_fn,
            deterministic_wr=True,
        )
        with tempfile.TemporaryDirectory() as td:
            summary = t1.run_tier1_opt("coop_std", space, Path(td), evaluator=ev, seed=99)
            from support_gate import COOP_BASELINE
            ch_15 = t1.config_hash(
                "coop_std", dict(COOP_BASELINE, total_chores=15, clock_length=6, end_of_round_blocked_tax_threshold=3)
            )
            self.assertIn(ch_15, summary["warmstarts_run"], "Planted Moderate-Drift 15M must trigger Stage 4 warm-start")
            self.assertGreaterEqual(len(summary["finalists"]), 1)
            top = summary["finalists"][0]
            self.assertEqual(top["config"]["total_chores"], 15, "Moderate-Drift optimum 15M must be recovered in Stage 4")
            self.assertTrue(top["ft_used"])
            self.assertAlmostEqual(top["stage4"]["wr"], 0.86, places=2)
            self.assertTrue(top["stage4"]["gates_passed"])

    def test_two_sided_1v3_drift_guard_triggers_on_gremlin_side_and_delta_search(self) -> None:
        t1 = _import_tier1()
        from support_gate import GREM_BASELINE

        g_low = dict(GREM_BASELINE, total_chores=10)
        g_ood = dict(GREM_BASELINE, box_aviel=False)

        # Clean Low-Drift -> NO warmstart
        trig, reasons = t1.should_trigger_warmstart(
            "1v3_gremlin", g_low,
            {"ece": 0.05, "ece_t": 0.05, "ece_g": 0.04, "brier": 0.14, "brier_t": 0.14, "brier_g": 0.13, "wr": 0.50, "stale_net": False},
            stage1_wr=0.52,
        )
        self.assertFalse(trig, f"Clean Low-Drift should skip warm-start, got {reasons}")

        # Gremlin-side ECE > 0.15 only (Team clean!) -> MUST trigger
        trig_g, reasons_g = t1.should_trigger_warmstart(
            "1v3_gremlin", g_low,
            {"ece": 0.18, "ece_t": 0.03, "ece_g": 0.18, "brier": 0.15, "brier_t": 0.10, "brier_g": 0.15, "wr": 0.50, "stale_net": True},
            stage1_wr=0.50,
        )
        self.assertTrue(trig_g)
        self.assertTrue(any("ece" in r for r in reasons_g))

        # Gremlin-side Brier > 0.24 only -> MUST trigger
        trig_b, reasons_b = t1.should_trigger_warmstart(
            "1v3_gremlin", g_low,
            {"ece": 0.06, "ece_t": 0.04, "ece_g": 0.06, "brier": 0.26, "brier_t": 0.14, "brier_g": 0.26, "wr": 0.50, "stale_net": True},
            stage1_wr=0.50,
        )
        self.assertTrue(trig_b)
        self.assertTrue(any("brier" in r for r in reasons_b))

        # Large search-depth delta |WR_stage3 - WR_stage1| > 0.12 -> MUST trigger
        trig_d, reasons_d = t1.should_trigger_warmstart(
            "1v3_gremlin", g_low,
            {"ece": 0.05, "ece_t": 0.05, "ece_g": 0.05, "brier": 0.15, "brier_t": 0.15, "brier_g": 0.15, "wr": 0.50, "stale_net": False},
            stage1_wr=0.66,
        )
        self.assertTrue(trig_d)
        self.assertTrue(any("delta_search" in r for r in reasons_d))

        # OOD-High-Drift config -> MUST trigger even if Stage 3 ECE/Brier look clean
        trig_o, reasons_o = t1.should_trigger_warmstart(
            "1v3_gremlin", g_ood,
            {"ece": 0.04, "ece_t": 0.04, "ece_g": 0.04, "brier": 0.14, "brier_t": 0.14, "brier_g": 0.14, "wr": 0.50, "stale_net": False},
            stage1_wr=0.50,
        )
        self.assertTrue(trig_o)
        self.assertTrue(any("ood" in r for r in reasons_o))

    def test_post_finetune_neighbor_snap_triggers_on_large_wr_shift(self) -> None:
        t1 = _import_tier1()
        # Candidate 15M has zero-shot WR = 0.84 (looks great in Stage 3), but after fine-tuning its true WR jumps
        # to 0.97 (> U=0.95, shift +0.13 > 0.06). Optimizer MUST snap to harder neighbor 16M (true WR = 0.88) using
        # the fine-tuned model!
        space = {
            "total_chores": [15],
            "clock_length": [6],
            "end_of_round_blocked_tax_threshold": [3],
        }
        wr_map = {15: 0.97, 16: 0.88}

        def zs_bias(cfg: dict[str, Any], _stage: str) -> float:
            return -0.13 if cfg["total_chores"] == 15 else 0.0

        def ece_fn(cfg: dict[str, Any], is_ft: bool) -> tuple[float, float]:
            return (0.04, 0.04) if is_ft else (0.19, 0.19)

        ev = PlantedSurfaceMockEvaluator(
            "coop_std",
            lambda c: wr_map.get(c["total_chores"], 0.50),
            zero_shot_bias_fn=zs_bias,
            ece_fn=ece_fn,
            deterministic_wr=True,
        )
        with tempfile.TemporaryDirectory() as td:
            summary = t1.run_tier1_opt("coop_std", space, Path(td), evaluator=ev, seed=3)
            self.assertGreaterEqual(len(summary["neighbor_snaps_run"]), 1, "Expected ±1 neighbor snap after >0.06 FT WR shift")
            top = summary["finalists"][0]
            self.assertEqual(top["config"]["total_chores"], 16, "Expected snap to harder neighbor 16M (WR=0.88)")
            self.assertTrue(top["stage4"]["gates_passed"])


class TestCrashResumeAndOmbudsmanIntegration(unittest.TestCase):
    """On-disk crash/resume idempotency (zero duplicate evaluations) and end-to-end
    CLI + Ombudsman Probe 3 stage_logs_disjoint verification.
    """

    def test_crash_resume_zero_duplicate_evaluations_and_identical_output(self) -> None:
        t1 = _import_tier1()
        space = {
            "total_chores": [13, 14, 15, 16, 17],
            "clock_length": [5, 6, 7],
        }
        def true_wr(cfg: dict[str, Any]) -> float:
            return max(0.0, min(1.0, 0.88 - 0.10 * (cfg["total_chores"] - 15) + 0.14 * (cfg["clock_length"] - 6)))

        with tempfile.TemporaryDirectory() as td:
            # 1. Clean uninterrupted baseline run
            dir_clean = Path(td) / "clean"
            ev_clean = PlantedSurfaceMockEvaluator("coop_std", true_wr, deterministic_wr=True)
            res_clean = t1.run_tier1_opt("coop_std", space, dir_clean, evaluator=ev_clean, seed=42)

            # 2. Interrupted run that crashes after 7 uncached evaluations
            dir_res = Path(td) / "resumed"
            ev_part1 = PlantedSurfaceMockEvaluator("coop_std", true_wr, deterministic_wr=True, crash_after_evals=7)
            with self.assertRaises(RuntimeError) as ctx:
                t1.run_tier1_opt("coop_std", space, dir_res, evaluator=ev_part1, seed=42)
            self.assertIn("INJECTED_CRASH_FOR_RESUME_TEST", str(ctx.exception))
            self.assertEqual(len(ev_part1.eval_calls), 7)

            # 3. Resume on the SAME directory: must execute ZERO duplicate (config_hash, stage, model_id) calls!
            ev_part2 = PlantedSurfaceMockEvaluator("coop_std", true_wr, deterministic_wr=True)
            res_resumed = t1.run_tier1_opt("coop_std", space, dir_res, evaluator=ev_part2, seed=42)

            keys_1 = {(ch, st, m) for (ch, st, m, _s0, _s1) in ev_part1.eval_calls}
            keys_2 = {(ch, st, m) for (ch, st, m, _s0, _s1) in ev_part2.eval_calls}
            self.assertEqual(
                keys_1 & keys_2,
                set(),
                f"Crash/resume re-evaluated cached (config_hash, stage, model_id) keys: {keys_1 & keys_2}",
            )
            self.assertEqual(
                len(ev_part1.eval_calls) + len(ev_part2.eval_calls),
                len(ev_clean.eval_calls),
                "Combined crash+resume eval count must equal uninterrupted run count",
            )
            self.assertEqual(
                [f["config_hash"] for f in res_resumed["finalists"]],
                [f["config_hash"] for f in res_clean["finalists"]],
                "Resumed run finalist ranking diverged from clean run",
            )

    def test_cli_mock_end_to_end_and_ombudsman_probe3_disjoint_seeds(self) -> None:
        self.assertTrue(TIER1_CLI.is_file(), f"Missing {TIER1_CLI}")
        with tempfile.TemporaryDirectory() as td:
            sp_path = Path(td) / "space.json"
            sp_path.write_text(json.dumps({
                "total_chores": [13, 14, 15, 16],
                "clock_length": [5, 6, 7],
            }), encoding="utf-8")
            out_dir = Path(td) / "run_out"
            ledger_out = Path(td) / "ledger_mock.jsonl"

            proc = subprocess.run(
                [
                    sys.executable, str(TIER1_CLI),
                    "--mode", "coop_std",
                    "--backend", "mock",
                    "--space", str(sp_path),
                    "--out-dir", str(out_dir),
                    "--promote-champion",
                    "--append-ledger", str(ledger_out),
                    "--seed", "42",
                ],
                cwd=str(REPO_ROOT),
                capture_output=True,
                text=True,
                timeout=60,
            )
            self.assertEqual(proc.returncode, 0, f"tier1_opt.py --backend mock failed:\n{proc.stderr}\n{proc.stdout}")
            stage_logs = out_dir / "stage_logs.json"
            summary_json = out_dir / "summary.json"
            self.assertTrue(stage_logs.is_file(), "Missing stage_logs.json")
            self.assertTrue(summary_json.is_file(), "Missing summary.json")
            self.assertTrue(ledger_out.is_file(), "Missing appended ledger JSONL")

            # Verify Ombudsman Probe 3 independently accepts our stage_logs.json as strictly disjoint!
            # Filter ledger.jsonl to rows with raw directories under sim/runs/wave10_audit.
            audit_dir = REPO_ROOT / "sim" / "runs" / "wave10_audit"
            audit_ids = {p.name for p in audit_dir.iterdir() if p.is_dir()}
            w10_lines = [
                ln.strip()
                for ln in (REPO_ROOT / "ledger.jsonl").read_text(encoding="utf-8").splitlines()
                if ln.strip() and str(json.loads(ln).get("id", "")) in audit_ids
            ]
            self.assertGreaterEqual(len(w10_lines), 3)
            w10_ledger = Path(td) / "wave10_ledger.jsonl"
            w10_ledger.write_text("\n".join(w10_lines) + "\n", encoding="utf-8")
            omb = subprocess.run(
                [
                    sys.executable, str(OMBUDSMAN_CLI),
                    "--probes", "probe3",
                    "--audit-dir", "sim/runs/wave10_audit",
                    "--ledger", str(w10_ledger),
                    "--stage-logs", str(stage_logs),
                ],
                cwd=str(REPO_ROOT),
                capture_output=True,
                text=True,
                timeout=60,
            )
            self.assertEqual(omb.returncode, 0, f"Ombudsman probe3 rejected stage_logs.json:\n{omb.stdout}\n{omb.stderr}")
            self.assertIn("[PASS] probe3 :: stage_logs_disjoint", omb.stdout)

            # Verify fail-fast CLI rejection on unknown knob in space.json
            bad_sp = Path(td) / "bad_space.json"
            bad_sp.write_text(json.dumps({"clock_len": [5, 6]}), encoding="utf-8")
            r_bad = subprocess.run(
                [
                    sys.executable, str(TIER1_CLI),
                    "--mode", "coop_std",
                    "--backend", "mock",
                    "--space", str(bad_sp),
                    "--out-dir", str(Path(td) / "bad_out"),
                ],
                cwd=str(REPO_ROOT),
                capture_output=True,
                text=True,
                timeout=30,
            )
            self.assertNotEqual(r_bad.returncode, 0, "tier1_opt.py must reject cross-mode key clock_len in coop_std")
            self.assertIn("ERROR:", r_bad.stderr)
            self.assertNotIn("Traceback", r_bad.stderr)

    def test_chunked_stop_after_matches_unchunked_and_reuses_cache(self) -> None:
        t1 = _import_tier1()
        space = {"total_chores": [14, 15, 16], "box_time_flies": [False, True]}

        class CountingMock:
            def __init__(self, inner: Any) -> None:
                self.inner = inner
                self.eval_calls: list[tuple[str, str, str]] = []
                self.ws_calls: list[str] = []

            def eval_stage0_oracle(self, mode: str, cfg: dict[str, Any], s0: int, s1: int) -> dict[str, Any]:
                self.eval_calls.append((t1.config_hash(mode, cfg), "stage0", "oracle"))
                return self.inner.eval_stage0_oracle(mode, cfg, s0, s1)

            def eval_stage(self, mode: str, cfg: dict[str, Any], stage: str, s0: int, s1: int, model_id: str = "base") -> dict[str, Any]:
                self.eval_calls.append((t1.config_hash(mode, cfg), stage, model_id))
                return self.inner.eval_stage(mode, cfg, stage, s0, s1, model_id=model_id)

            def warmstart_finetune(self, mode: str, cfg: dict[str, Any], out_dir: Path) -> dict[str, Any]:
                self.ws_calls.append(t1.config_hash(mode, cfg))
                return self.inner.warmstart_finetune(mode, cfg, out_dir)

        with tempfile.TemporaryDirectory() as td:
            full_ev = CountingMock(t1.DefaultMockEvaluator("coop_std"))
            full_res = t1.run_tier1_opt(
                "coop_std", space, Path(td) / "full",
                evaluator=full_ev, max_stage2=6, max_stage3=2, max_stage4=1, seed=42,
            )

            chunk_dir = Path(td) / "chunked"
            chunk_ev = CountingMock(t1.DefaultMockEvaluator("coop_std"))
            s3 = t1.run_tier1_opt(
                "coop_std", space, chunk_dir,
                evaluator=chunk_ev, max_stage2=6, max_stage3=2, max_stage4=1, seed=42,
                stop_after="stage3",
            )
            self.assertEqual(s3["stopped_after"], "stage3")
            self.assertEqual(s3["stage4_evaluated"], 0)
            self.assertEqual(s3["finalists"], [])

            ws = t1.run_tier1_opt(
                "coop_std", space, chunk_dir,
                evaluator=chunk_ev, max_stage2=6, max_stage3=2, max_stage4=1, seed=42,
                stop_after="warmstart",
            )
            self.assertEqual(ws["stopped_after"], "warmstart")
            self.assertEqual(ws["stage4_evaluated"], 0)

            fin = t1.run_tier1_opt(
                "coop_std", space, chunk_dir,
                evaluator=chunk_ev, max_stage2=6, max_stage3=2, max_stage4=1, seed=42,
                stop_after=None,
            )
            self.assertEqual(
                [f["config_hash"] for f in fin["finalists"]],
                [f["config_hash"] for f in full_res["finalists"]],
            )
            self.assertEqual(len(chunk_ev.eval_calls), len(set(chunk_ev.eval_calls)), "Cache miss caused duplicate evals")
            self.assertEqual(len(chunk_ev.ws_calls), len(set(chunk_ev.ws_calls)), "Cache miss caused duplicate warmstarts")

    def test_stage3_ranks_stale_net_only_ahead_of_gameplay_failures(self) -> None:
        t1 = _import_tier1()
        space = {"total_chores": [14, 16]}

        class Stage3RankMock:
            def eval_stage0_oracle(self, mode: str, cfg: dict[str, Any], s0: int, s1: int) -> dict[str, Any]:
                n = s1 - s0 + 1
                return {"wins": n, "n": n, "wr": 1.0, "casual_wr": 0.0, "seed_wins": [1] * n}

            def eval_stage(self, mode: str, cfg: dict[str, Any], stage: str, s0: int, s1: int, model_id: str = "base") -> dict[str, Any]:
                n = s1 - s0 + 1
                chores = int(cfg["total_chores"])
                wr = 0.90 if chores == 14 else 0.92
                w = int(round(wr * n))
                res: dict[str, Any] = {"wins": w, "n": n, "wr": w / n, "seed_wins": [1] * w + [0] * (n - w), "model_id": model_id}
                if stage in ("stage3", "stage4"):
                    if chores == 14 and model_id == "base":
                        # Fails ONLY stale_net, higher zero-shot tcheb (1.046)
                        res.update({
                            "ece": 0.097, "brier": 0.056, "stale_net": True,
                            "gates_passed": False, "tchebycheff_loss": 1.046,
                            "scorecard": {
                                "id": "c14", "mode": mode, "n_seeds": n,
                                "net_health": {"ece": 0.097, "brier": 0.056, "bss": -0.20},
                                "gates": {"passed": False, "failed": ["stale_net"]},
                                "tchebycheff_loss": 1.046, "flags": ["stale_net"],
                            },
                        })
                    elif chores == 16 and model_id == "base":
                        # Fails gameplay gates w_master + unwin, lower zero-shot tcheb (0.243)
                        res.update({
                            "ece": 0.129, "brier": 0.061, "stale_net": False,
                            "gates_passed": False, "tchebycheff_loss": 0.243,
                            "scorecard": {
                                "id": "c16", "mode": mode, "n_seeds": n,
                                "net_health": {"ece": 0.129, "brier": 0.061, "bss": -0.82},
                                "gates": {"passed": False, "failed": ["w_master", "unwin"]},
                                "tchebycheff_loss": 0.243, "flags": ["mild_calibration_drift"],
                            },
                        })
                    else:
                        res.update({
                            "ece": 0.04, "brier": 0.05, "stale_net": False,
                            "gates_passed": True, "tchebycheff_loss": 0.12,
                            "scorecard": {
                                "id": f"c{chores}_ft", "mode": mode, "n_seeds": n,
                                "net_health": {"ece": 0.04, "brier": 0.05, "bss": 0.25},
                                "gates": {"passed": True, "failed": []},
                                "tchebycheff_loss": 0.12, "flags": [],
                            },
                        })
                return res

            def warmstart_finetune(self, mode: str, cfg: dict[str, Any], out_dir: Path) -> dict[str, Any]:
                ch = t1.config_hash(mode, cfg)
                return {"model_id": f"ft_{ch[:8]}", "model_path": str(out_dir / f"ft_{ch[:8]}.bin"), "support_manifest": None}

        with tempfile.TemporaryDirectory() as td:
            res = t1.run_tier1_opt(
                "coop_std", space, Path(td),
                evaluator=Stage3RankMock(), max_stage2=2, max_stage3=2, max_stage4=1, seed=42,
            )
            self.assertEqual(len(res["finalists"]), 1)
            self.assertEqual(res["finalists"][0]["config"]["total_chores"], 14)
            self.assertTrue(res["finalists"][0]["ft_used"])


if __name__ == "__main__":
    unittest.main()
