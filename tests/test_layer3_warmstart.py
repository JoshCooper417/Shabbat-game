"""Ring 1 Layer 3 tests (Phase 1B): Warm-Start Fine-Tuning, Differential Trunk LR,
L2-SP Anchoring, Gen-1 Pure-z Targets, Pre-Gen-1 Baseline Protection, Adaptive
Early Stopping, and Gremlin Freeze / hist_pool Stability.

Pure Python 3.12 stdlib unittest suite (zero external dependencies).
"""

from __future__ import annotations

import hashlib
import json
import math
import struct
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

from support_gate import check_model_support  # noqa: E402

SHABBAT_LAB = REPO_ROOT / "sim_cpp" / "build" / "shabbat_lab"
SHABBAT_TEST = REPO_ROOT / "sim_cpp" / "build" / "shabbat_test"
GREMLIN_AZ = REPO_ROOT / "sim_cpp" / "build" / "shabbat_gremlin_az"
COOP_MODEL = REPO_ROOT / "sim" / "runs" / "wave10" / "maz2_gen4_coop.bin"
GREM_MODEL = REPO_ROOT / "sim" / "runs" / "wave10" / "gaz2_gen22_gremlin.bin"
COOP_SUPPORT_PATH = REPO_ROOT / "tests" / "fixtures" / "wave10_coop_support.json"
GREM_SUPPORT_PATH = REPO_ROOT / "tests" / "fixtures" / "wave10_grem_support.json"

GAZ2_MAGIC = 0x47415A32
GAZ2_TEAM_PARAMS = 224029
GAZ2_GREM_PARAMS = 217653
GAZ2_HDR_BYTES = 12
GAZ2_TEAM_BYTES = GAZ2_TEAM_PARAMS * 4
GAZ2_GREM_BYTES = GAZ2_GREM_PARAMS * 4


def _run(args: list[str], timeout: int = 180) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        args,
        cwd=str(REPO_ROOT),
        capture_output=True,
        text=True,
        timeout=timeout,
    )


def _sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def _write_json(tmp_dir: str, name: str, payload: Any) -> Path:
    p = Path(tmp_dir) / name
    p.write_text(json.dumps(payload, indent=2), encoding="utf-8")
    return p


def _ece_and_brier(rows: list[dict[str, Any]], key: str, invert_y: bool = False) -> tuple[float, float]:
    pts: list[tuple[float, float]] = []
    for r in rows:
        won = bool(r["won"])
        y = (0.0 if won else 1.0) if invert_y else (1.0 if won else 0.0)
        for v in r.get(key, []):
            fv = float(v)
            if not math.isfinite(fv) or fv < -1e-6 or fv > 1.0 + 1e-6:
                raise AssertionError(f"Non-finite or out-of-bounds {key} value: {fv}")
            pts.append((max(0.0, min(1.0, fv)), y))
    if not pts:
        raise AssertionError(f"No {key} trace points found in eval output")
    n = len(pts)
    brier = sum((v - y) ** 2 for v, y in pts) / n
    bins: list[list[tuple[float, float]]] = [[] for _ in range(10)]
    for v, y in pts:
        b = min(9, max(0, int(v * 10.0)))
        bins[b].append((v, y))
    ece = 0.0
    for b in bins:
        if not b:
            continue
        mean_v = sum(v for v, _ in b) / len(b)
        mean_y = sum(y for _, y in b) / len(b)
        ece += (len(b) / n) * abs(mean_y - mean_v)
    return ece, brier


class TestPhase1BCppUnitHooks(unittest.TestCase):
    """Fast C++ mechanical invariants: Step-0 identity (50 states), differential
    0.25x trunk LR over [OFF_W_SLOT, OFF_W_TRUNK), zero-grad L2-SP anchor preserving
    RMSNorm gammas near 1.0, Gen-1 pure z vs Gen-2 blended targets, and LR schedules.
    """

    def test_coop_phase1b_internal_tests(self) -> None:
        res = _run([str(SHABBAT_TEST), "--phase1b-tests"], timeout=60)
        self.assertEqual(
            res.returncode,
            0,
            f"shabbat_test --phase1b-tests failed:\n{res.stderr}\n{res.stdout}",
        )
        for marker in (
            "[PASS] phase1b_step0_identity_50",
            "[PASS] phase1b_diff_trunk_lr",
            "[PASS] phase1b_l2sp_anchor",
            "[PASS] phase1b_gen1_pure_z_target",
            "[PASS] phase1b_finetune_gen_lr",
        ):
            self.assertIn(marker, res.stdout, f"Missing expected C++ unit marker {marker}\n{res.stdout}")

    def test_gremlin_phase1b_internal_tests(self) -> None:
        res = _run([str(GREMLIN_AZ), "--test-phase1b"], timeout=60)
        self.assertEqual(
            res.returncode,
            0,
            f"shabbat_gremlin_az --test-phase1b failed:\n{res.stderr}\n{res.stdout}",
        )
        for marker in (
            "[PASS] gaz_phase1b_step0_identity_50",
            "[PASS] gaz_phase1b_diff_trunk_lr",
            "[PASS] gaz_phase1b_l2sp_anchor",
            "[PASS] gaz_phase1b_finetune_lr_and_pool_guard",
        ):
            self.assertIn(marker, res.stdout, f"Missing expected Gremlin C++ unit marker {marker}\n{res.stdout}")


class TestPhase1BCoopWarmStart(unittest.TestCase):
    """End-to-end Co-op MAZ2 warm-start CLI validation, Step-0 identity,
    pre-Gen-1 baseline rollback, adaptive early stopping, and 1-tweak convergence.
    """

    @classmethod
    def setUpClass(cls) -> None:
        cls.coop_base = json.loads(COOP_SUPPORT_PATH.read_text(encoding="utf-8"))["base_ruleset"]
        cls.coop_sha = _sha256_file(COOP_MODEL)

    def test_coop_train_strict_cli_and_json_rejection(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            out_bin = str(Path(td) / "reject.bin")

            # Unknown CLI flag must fail
            r_bogus = _run([str(SHABBAT_LAB), "train", "--bogus-flag", "1", "--out", out_bin], timeout=30)
            self.assertNotEqual(r_bogus.returncode, 0, "train must reject --bogus-flag")
            self.assertIn("bogus-flag", r_bogus.stderr)

            # Cross-mode key in --ruleset-json must be rejected by RuleSet parser (NOT 'Unknown flag')
            bad_rs = _write_json(td, "bad_rs.json", {"clock_len": 6})
            r_bad_rs = _run([str(SHABBAT_LAB), "train", "--ruleset-json", str(bad_rs), "--out", out_bin], timeout=30)
            self.assertNotEqual(r_bad_rs.returncode, 0, "train must reject cross-mode key clock_len")
            self.assertNotIn("Unknown flag", r_bad_rs.stderr, f"--ruleset-json not wired yet: {r_bad_rs.stderr}")
            self.assertIn("clock_len", r_bad_rs.stderr)

            # Missing --init-model file must fail cleanly on load (NOT 'Unknown flag')
            r_missing = _run(
                [str(SHABBAT_LAB), "train", "--init-model", str(Path(td) / "nope.bin"), "--out", out_bin],
                timeout=30,
            )
            self.assertNotEqual(r_missing.returncode, 0, "train must fail on nonexistent --init-model")
            self.assertNotIn("Unknown flag", r_missing.stderr, f"--init-model not wired yet: {r_missing.stderr}")

            # --skip-gen0 1 without --init-model must fail
            r_no_init = _run([str(SHABBAT_LAB), "train", "--skip-gen0", "1", "--out", out_bin], timeout=30)
            self.assertNotEqual(r_no_init.returncode, 0, "--skip-gen0 1 requires --init-model")
            self.assertNotIn("Unknown flag", r_no_init.stderr, f"--skip-gen0 not wired yet: {r_no_init.stderr}")

            # Negative --lr-scale and --l2sp must fail
            r_neg_lr = _run(
                [str(SHABBAT_LAB), "train", "--init-model", str(COOP_MODEL), "--lr-scale", "-0.5", "--out", out_bin],
                timeout=30,
            )
            self.assertNotEqual(r_neg_lr.returncode, 0, "negative --lr-scale must fail")
            self.assertNotIn("Unknown flag", r_neg_lr.stderr, f"--lr-scale not wired yet: {r_neg_lr.stderr}")

            r_neg_l2 = _run(
                [str(SHABBAT_LAB), "train", "--init-model", str(COOP_MODEL), "--l2sp", "-0.01", "--out", out_bin],
                timeout=30,
            )
            self.assertNotEqual(r_neg_l2.returncode, 0, "negative --l2sp must fail")
            self.assertNotIn("Unknown flag", r_neg_l2.stderr, f"--l2sp not wired yet: {r_neg_l2.stderr}")

            # --l2sp > 0 without --init-model must fail
            r_l2_no_init = _run([str(SHABBAT_LAB), "train", "--l2sp", "0.001", "--out", out_bin], timeout=30)
            self.assertNotEqual(r_l2_no_init.returncode, 0, "--l2sp > 0 requires --init-model")
            self.assertNotIn("Unknown flag", r_l2_no_init.stderr, f"--l2sp not wired yet: {r_l2_no_init.stderr}")

    def test_coop_step0_cli_identity_and_metadata(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            out_bin = Path(td) / "step0.bin"
            res = _run([
                str(SHABBAT_LAB), "train",
                "--ruleset", "crunch3_only_final",
                "--init-model", str(COOP_MODEL),
                "--skip-gen0", "1",
                "--joint-hard", "0",
                "--gens", "1",
                "--games", "4",
                "--fast-sims", "8",
                "--full-sims", "16",
                "--val-std", "4",
                "--val-hard", "0",
                "--val-sims", "8",
                "--epochs", "1",
                "--lr-scale", "0",
                "--l2sp", "0",
                "--threads", "2",
                "--seed", "4242",
                "--out", str(out_bin),
            ], timeout=90)
            self.assertEqual(res.returncode, 0, f"Step-0 train failed:\n{res.stderr}\n{res.stdout}")
            gen1_bin = Path(str(out_bin) + ".gen1.bin")
            self.assertTrue(out_bin.is_file(), "Missing saved best out.bin")
            self.assertTrue(gen1_bin.is_file(), "Missing .gen1.bin")

            # Verify outputs match Wave 10 baseline < 1e-6 via multi-state ref-vec
            ref_base = Path(td) / "ref_base.json"
            ref_gen1 = Path(td) / "ref_gen1.json"
            r1 = _run([str(SHABBAT_LAB), "ref-vec", "--model", str(COOP_MODEL), "--multi", "1", "--out", str(ref_base)])
            r2 = _run([str(SHABBAT_LAB), "ref-vec", "--model", str(gen1_bin), "--multi", "1", "--out", str(ref_gen1)])
            self.assertEqual(r1.returncode, 0, r1.stderr)
            self.assertEqual(r2.returncode, 0, r2.stderr)
            d1 = json.loads(ref_base.read_text(encoding="utf-8"))["states"]
            d2 = json.loads(ref_gen1.read_text(encoding="utf-8"))["states"]
            self.assertEqual(len(d1), len(d2))
            self.assertGreaterEqual(len(d1), 8)
            for s1, s2 in zip(d1, d2):
                self.assertLess(abs(s1["value"] - s2["value"]), 1e-6, f"Value drift at {s1['tag']}")
                for a, (l1, l2) in enumerate(zip(s1["policy_logits"], s2["policy_logits"])):
                    self.assertLess(abs(l1 - l2), 1e-6, f"Logit drift at {s1['tag']} act={a}")

            # Verify fine-tune metadata in .train.json
            tlog = json.loads(Path(str(out_bin) + ".train.json").read_text(encoding="utf-8"))
            self.assertTrue(tlog["is_finetune"])
            self.assertTrue(tlog["skip_gen0"])
            self.assertEqual(tlog["init_model_sha256"], self.coop_sha)
            self.assertIsNotNone(tlog["baseline_val_brier"])
            self.assertGreaterEqual(tlog["baseline_val_brier"], 0.0)
            self.assertLessEqual(tlog["baseline_val_brier"], 1.0)
            self.assertIsNotNone(tlog["baseline_val_std_wr"])
            self.assertEqual(len(tlog["generations"]), 1)
            g1 = tlog["generations"][0]
            self.assertEqual(g1["gen"], 1)
            self.assertTrue(g1["pure_z_targets"])
            self.assertAlmostEqual(g1["trunk_lr_scale"], 0.25, places=6)
            self.assertAlmostEqual(g1["lr"], 0.0, places=9)

    def test_coop_pre_gen1_baseline_rollback_on_destructive_lr(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            out_bin = Path(td) / "bad_lr.bin"
            res = _run([
                str(SHABBAT_LAB), "train",
                "--ruleset", "crunch3_only_final",
                "--init-model", str(COOP_MODEL),
                "--skip-gen0", "1",
                "--joint-hard", "0",
                "--gens", "1",
                "--games", "8",
                "--fast-sims", "8",
                "--full-sims", "16",
                "--val-std", "12",
                "--val-hard", "0",
                "--val-sims", "16",
                "--epochs", "2",
                "--lr-scale", "5000",
                "--l2sp", "0",
                "--threads", "4",
                "--seed", "4242",
                "--out", str(out_bin),
            ], timeout=120)
            self.assertEqual(res.returncode, 0, f"Destructive LR run failed:\n{res.stderr}\n{res.stdout}")
            gen1_bin = Path(str(out_bin) + ".gen1.bin")
            self.assertTrue(out_bin.is_file())
            self.assertTrue(gen1_bin.is_file())

            # Gen 1 weights MUST have actually mutated under destructive LR
            self.assertNotEqual(
                _sha256_file(gen1_bin),
                self.coop_sha,
                "Gen 1 checkpoint unexpectedly identical to init-model under lr-scale=5000",
            )
            # Saved best checkpoint MUST remain bit-identical to --init-model
            self.assertEqual(
                _sha256_file(out_bin),
                self.coop_sha,
                "Pre-Gen-1 baseline gate failed to protect out.bin from destructive LR!",
            )
            tlog = json.loads(Path(str(out_bin) + ".train.json").read_text(encoding="utf-8"))
            self.assertEqual(len(tlog["generations"]), 1)
            self.assertFalse(tlog["generations"][0]["saved_best"])
            self.assertEqual(tlog["support_manifest"]["model_sha256"], self.coop_sha)

    def test_coop_early_stop_on_plateau(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            out_bin = Path(td) / "early.bin"
            res = _run([
                str(SHABBAT_LAB), "train",
                "--ruleset", "crunch3_only_final",
                "--init-model", str(COOP_MODEL),
                "--skip-gen0", "1",
                "--joint-hard", "0",
                "--gens", "5",
                "--games", "4",
                "--fast-sims", "8",
                "--full-sims", "16",
                "--val-std", "8",
                "--val-hard", "0",
                "--val-sims", "8",
                "--epochs", "1",
                "--lr-scale", "0",
                "--l2sp", "0",
                "--early-stop", "1",
                "--threads", "2",
                "--seed", "4242",
                "--out", str(out_bin),
            ], timeout=90)
            self.assertEqual(res.returncode, 0, f"Early-stop run failed:\n{res.stderr}\n{res.stdout}")
            tlog = json.loads(Path(str(out_bin) + ".train.json").read_text(encoding="utf-8"))
            self.assertTrue(tlog["early_stop_enabled"])
            self.assertTrue(tlog["early_stopped"])
            self.assertEqual(len(tlog["generations"]), 2, "Expected adaptive early stop after 2 plateau gens")
            self.assertEqual([g["gen"] for g in tlog["generations"]], [1, 2])
            self.assertEqual(_sha256_file(out_bin), self.coop_sha)

    def test_coop_warmstart_1tweak_convergence_smoke(self) -> None:
        """Shifting one moderate-drift knob (tax=3) and running 2 fine-tune gens
        reduces held-out Brier score and ECE_V vs zero-shot Wave 10.
        """
        with tempfile.TemporaryDirectory() as td:
            cand_cfg = dict(self.coop_base)
            cand_cfg["end_of_round_blocked_tax_threshold"] = 3
            cfg_path = _write_json(td, "coop_tax3.json", cand_cfg)

            # 1. Zero-shot Wave 10 held-out baseline (seeds 500000..500039)
            zs_eval = Path(td) / "zs_eval.json"
            r_zs = _run([
                str(SHABBAT_LAB), "eval",
                "--ruleset-json", str(cfg_path),
                "--policy", "master",
                "--model", str(COOP_MODEL),
                "--sims", "32",
                "--expectimax", "0",
                "--trace-metrics", "1",
                "--seed-start", "500000",
                "--seed-end", "500039",
                "--threads", "4",
                "--out", str(zs_eval),
            ], timeout=120)
            self.assertEqual(r_zs.returncode, 0, r_zs.stderr)
            zs_ece, zs_brier = _ece_and_brier(json.loads(zs_eval.read_text(encoding="utf-8"))["rows"], "v_r")

            # 2. 2-gen warm-start fine-tune with L2-SP + Gen-1 pure z + 0.25x trunk LR
            ft_bin = Path(td) / "coop_tax3_ft.bin"
            r_ft = _run([
                str(SHABBAT_LAB), "train",
                "--ruleset-json", str(cfg_path),
                "--init-model", str(COOP_MODEL),
                "--skip-gen0", "1",
                "--joint-hard", "0",
                "--gens", "2",
                "--games", "40",
                "--fast-sims", "16",
                "--full-sims", "48",
                "--val-std", "24",
                "--val-hard", "0",
                "--val-sims", "24",
                "--epochs", "4",
                "--lr-scale", "1.0",
                "--l2sp", "0.001",
                "--early-stop", "0",
                "--threads", "4",
                "--seed", "4242",
                "--out", str(ft_bin),
            ], timeout=180)
            self.assertEqual(r_ft.returncode, 0, f"Co-op 1-tweak FT failed:\n{r_ft.stderr}\n{r_ft.stdout}")
            tlog = json.loads(Path(str(ft_bin) + ".train.json").read_text(encoding="utf-8"))
            self.assertTrue(tlog["is_finetune"])
            self.assertEqual(len(tlog["generations"]), 2)
            g1, g2 = tlog["generations"]
            self.assertEqual((g1["gen"], g2["gen"]), (1, 2))
            self.assertTrue(g1["pure_z_targets"])
            self.assertFalse(g2["pure_z_targets"])
            self.assertAlmostEqual(g1["trunk_lr_scale"], 0.25, places=6)
            self.assertAlmostEqual(g2["trunk_lr_scale"], 1.0, places=6)
            self.assertGreater(g1["lr"], g2["lr"], "Fine-tune cosine LR must decay from Gen 1 to Gen 2")
            self.assertTrue(g1["saved_best"] or g2["saved_best"], "Expected fine-tune to beat zero-shot baseline")

            # Support manifest must reflect tweaked ruleset and clear support_gate as IN_SUPPORT
            mf = tlog["support_manifest"]
            self.assertEqual(mf["base_ruleset"]["end_of_round_blocked_tax_threshold"], 3)
            self.assertEqual(mf["model_sha256"], _sha256_file(ft_bin))
            sg = check_model_support("coop_std", cand_cfg, mf)
            self.assertEqual(sg["status"], "IN_SUPPORT", f"Fine-tuned manifest failed support_gate: {sg}")

            # 3. Held-out post-FT eval: strictly lower Brier and ECE_V than zero-shot
            ft_eval = Path(td) / "ft_eval.json"
            r_ev = _run([
                str(SHABBAT_LAB), "eval",
                "--ruleset-json", str(cfg_path),
                "--policy", "master",
                "--model", str(ft_bin),
                "--sims", "32",
                "--expectimax", "0",
                "--trace-metrics", "1",
                "--seed-start", "500000",
                "--seed-end", "500039",
                "--threads", "4",
                "--out", str(ft_eval),
            ], timeout=120)
            self.assertEqual(r_ev.returncode, 0, r_ev.stderr)
            ft_ece, ft_brier = _ece_and_brier(json.loads(ft_eval.read_text(encoding="utf-8"))["rows"], "v_r")
            self.assertLess(
                ft_brier,
                zs_brier - 0.05,
                f"Expected Co-op 1-tweak FT Brier to drop by >=0.05 (zs={zs_brier:.4f}, ft={ft_brier:.4f})",
            )
            self.assertLess(
                ft_ece,
                zs_ece - 0.05,
                f"Expected Co-op 1-tweak FT ECE_V to drop by >=0.05 (zs={zs_ece:.4f}, ft={ft_ece:.4f})",
            )


class TestPhase1BGremlinWarmStart(unittest.TestCase):
    """End-to-end Gremlin GAZ2 warm-start CLI validation, --freeze-team / --freeze-grem
    byte identity, Gen-1 seeded hist_pool, duplicate-pair rollback protection, early stop,
    and 1-tweak convergence.
    """

    @classmethod
    def setUpClass(cls) -> None:
        cls.grem_base = json.loads(GREM_SUPPORT_PATH.read_text(encoding="utf-8"))["base_config"]
        cls.grem_sha = _sha256_file(GREM_MODEL)
        raw = GREM_MODEL.read_bytes()
        expected_len = GAZ2_HDR_BYTES + GAZ2_TEAM_BYTES + GAZ2_GREM_BYTES
        if len(raw) != expected_len:
            raise AssertionError(f"Unexpected GAZ2 .bin size {len(raw)} != {expected_len}")
        hdr = struct.unpack("<III", raw[:GAZ2_HDR_BYTES])
        if hdr != (GAZ2_MAGIC, GAZ2_TEAM_PARAMS, GAZ2_GREM_PARAMS):
            raise AssertionError(f"Unexpected GAZ2 header: {hdr}")
        cls.grem_hdr_bytes = raw[:GAZ2_HDR_BYTES]
        cls.grem_team_bytes = raw[GAZ2_HDR_BYTES : GAZ2_HDR_BYTES + GAZ2_TEAM_BYTES]
        cls.grem_grem_bytes = raw[GAZ2_HDR_BYTES + GAZ2_TEAM_BYTES :]

    def test_gremlin_train_strict_cli_and_json_rejection(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            out_bin = str(Path(td) / "grej.bin")

            # Unknown CLI flag on --train must exit non-zero (pass --gens 0 so unmodified binary cannot hang)
            r_bogus = _run(
                [str(GREMLIN_AZ), "--train", "--bogus-flag", "1", "--gens", "0", "--out", out_bin],
                timeout=30,
            )
            self.assertNotEqual(r_bogus.returncode, 0, "gremlin --train must reject --bogus-flag")
            self.assertIn("bogus-flag", r_bogus.stderr)

            # Cross-mode key in --config-json must be rejected
            bad_cfg = _write_json(td, "bad_gc.json", {"clock_length": 6})
            r_bad_cfg = _run(
                [str(GREMLIN_AZ), "--train", "--config-json", str(bad_cfg), "--gens", "0", "--out", out_bin],
                timeout=30,
            )
            self.assertNotEqual(r_bad_cfg.returncode, 0, "gremlin --train must reject cross-mode key clock_length")
            self.assertIn("clock_length", r_bad_cfg.stderr)

            # Missing --init-model file must fail
            r_missing = _run(
                [
                    str(GREMLIN_AZ), "--train",
                    "--init-model", str(Path(td) / "nope.bin"),
                    "--gens", "0", "--out", out_bin,
                ],
                timeout=30,
            )
            self.assertNotEqual(r_missing.returncode, 0, "gremlin --train must fail on nonexistent --init-model")

            # --skip-gen0 1 without --init-model must fail
            r_no_init = _run(
                [str(GREMLIN_AZ), "--train", "--skip-gen0", "1", "--gens", "0", "--out", out_bin],
                timeout=30,
            )
            self.assertNotEqual(r_no_init.returncode, 0, "gremlin --skip-gen0 1 requires --init-model")

            # Negative --lr-scale and --l2sp must fail
            r_neg_lr = _run(
                [
                    str(GREMLIN_AZ), "--train",
                    "--init-model", str(GREM_MODEL),
                    "--lr-scale", "-1.0", "--gens", "0", "--out", out_bin,
                ],
                timeout=30,
            )
            self.assertNotEqual(r_neg_lr.returncode, 0, "negative --lr-scale must fail")

            r_neg_l2 = _run(
                [
                    str(GREMLIN_AZ), "--train",
                    "--init-model", str(GREM_MODEL),
                    "--l2sp", "-0.1", "--gens", "0", "--out", out_bin,
                ],
                timeout=30,
            )
            self.assertNotEqual(r_neg_l2.returncode, 0, "negative --l2sp must fail")

            # --l2sp > 0 without --init-model must fail
            r_l2_no_init = _run(
                [str(GREMLIN_AZ), "--train", "--l2sp", "0.001", "--gens", "0", "--out", out_bin],
                timeout=30,
            )
            self.assertNotEqual(r_l2_no_init.returncode, 0, "--l2sp > 0 requires --init-model")

    def test_gremlin_freeze_team_and_freeze_grem_byte_identity_and_gen1_pool(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            cfg_path = _write_json(td, "w10_grem.json", self.grem_base)

            # 1. --freeze-team 1: Team weights byte-identical, Gremlin weights change, hist_pool active on Gen 1
            out_ft = Path(td) / "freeze_team.bin"
            r_ft = _run([
                str(GREMLIN_AZ), "--train",
                "--config-json", str(cfg_path),
                "--init-model", str(GREM_MODEL),
                "--skip-gen0", "1",
                "--gens", "1",
                "--games", "20",
                "--gen0-games", "4",
                "--fast-sims", "8",
                "--full-sims", "16",
                "--steps", "16",
                "--val-pairs", "4",
                "--val-sims", "8",
                "--freeze-team", "1",
                "--threads", "4",
                "--seed", "2026",
                "--out", str(out_ft),
            ], timeout=120)
            self.assertEqual(r_ft.returncode, 0, f"--freeze-team 1 failed:\n{r_ft.stderr}\n{r_ft.stdout}")
            gen1_ft = Path(str(out_ft) + ".gen1.bin")
            self.assertTrue(gen1_ft.is_file(), "Missing .gen1.bin for --freeze-team 1")
            b_ft = gen1_ft.read_bytes()
            self.assertEqual(len(b_ft), GAZ2_HDR_BYTES + GAZ2_TEAM_BYTES + GAZ2_GREM_BYTES)
            self.assertEqual(b_ft[:GAZ2_HDR_BYTES], self.grem_hdr_bytes)
            self.assertEqual(
                b_ft[GAZ2_HDR_BYTES : GAZ2_HDR_BYTES + GAZ2_TEAM_BYTES],
                self.grem_team_bytes,
                "--freeze-team 1 modified Team weight bytes!",
            )
            self.assertNotEqual(
                b_ft[GAZ2_HDR_BYTES + GAZ2_TEAM_BYTES :],
                self.grem_grem_bytes,
                "--freeze-team 1 did not update Gremlin weights!",
            )

            tlog_ft = json.loads(Path(str(out_ft) + ".train.json").read_text(encoding="utf-8"))
            self.assertTrue(tlog_ft["is_finetune"])
            self.assertTrue(tlog_ft["skip_gen0"])
            self.assertTrue(tlog_ft["freeze_team"])
            self.assertFalse(tlog_ft["freeze_grem"])
            self.assertTrue(tlog_ft["hist_pool_seeded"])
            self.assertEqual(len(tlog_ft["generations"]), 1)
            g1 = tlog_ft["generations"][0]
            self.assertEqual(g1["gen"], 1)
            self.assertGreaterEqual(g1["pool_size_before"], 1, "hist_pool must be pre-seeded before Gen 1")
            self.assertGreaterEqual(
                g1["hist_pool_games"],
                4,
                f"Expected hist_pool to be sampled on Gen 1 (games=20), got hist_pool_games={g1['hist_pool_games']}",
            )

            # 2. --freeze-grem 1: Gremlin weights byte-identical, Team weights change
            out_fg = Path(td) / "freeze_grem.bin"
            r_fg = _run([
                str(GREMLIN_AZ), "--train",
                "--config-json", str(cfg_path),
                "--init-model", str(GREM_MODEL),
                "--skip-gen0", "1",
                "--gens", "1",
                "--games", "20",
                "--gen0-games", "4",
                "--fast-sims", "8",
                "--full-sims", "16",
                "--steps", "16",
                "--val-pairs", "4",
                "--val-sims", "8",
                "--freeze-grem", "1",
                "--threads", "4",
                "--seed", "2026",
                "--out", str(out_fg),
            ], timeout=120)
            self.assertEqual(r_fg.returncode, 0, f"--freeze-grem 1 failed:\n{r_fg.stderr}\n{r_fg.stdout}")
            gen1_fg = Path(str(out_fg) + ".gen1.bin")
            self.assertTrue(gen1_fg.is_file(), "Missing .gen1.bin for --freeze-grem 1")
            b_fg = gen1_fg.read_bytes()
            self.assertEqual(len(b_fg), GAZ2_HDR_BYTES + GAZ2_TEAM_BYTES + GAZ2_GREM_BYTES)
            self.assertEqual(b_fg[:GAZ2_HDR_BYTES], self.grem_hdr_bytes)
            self.assertEqual(
                b_fg[GAZ2_HDR_BYTES + GAZ2_TEAM_BYTES :],
                self.grem_grem_bytes,
                "--freeze-grem 1 modified Gremlin weight bytes!",
            )
            self.assertNotEqual(
                b_fg[GAZ2_HDR_BYTES : GAZ2_HDR_BYTES + GAZ2_TEAM_BYTES],
                self.grem_team_bytes,
                "--freeze-grem 1 did not update Team weights!",
            )

    def test_gremlin_baseline_rollback_on_destructive_lr(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            cfg_path = _write_json(td, "w10_grem.json", self.grem_base)
            out_bin = Path(td) / "grem_bad_lr.bin"
            res = _run([
                str(GREMLIN_AZ), "--train",
                "--config-json", str(cfg_path),
                "--init-model", str(GREM_MODEL),
                "--skip-gen0", "1",
                "--gens", "1",
                "--games", "20",
                "--gen0-games", "4",
                "--fast-sims", "8",
                "--full-sims", "16",
                "--steps", "24",
                "--val-pairs", "8",
                "--val-sims", "16",
                "--lr-scale", "5000",
                "--l2sp", "0",
                "--threads", "4",
                "--seed", "2026",
                "--out", str(out_bin),
            ], timeout=120)
            self.assertEqual(res.returncode, 0, f"Gremlin destructive LR failed:\n{res.stderr}\n{res.stdout}")
            gen1_bin = Path(str(out_bin) + ".gen1.bin")
            self.assertTrue(out_bin.is_file())
            self.assertTrue(gen1_bin.is_file())

            # Gen 1 weights MUST have mutated
            self.assertNotEqual(_sha256_file(gen1_bin), self.grem_sha)
            # Duplicate-pair validation gate MUST protect out.bin bit-identically
            self.assertEqual(
                _sha256_file(out_bin),
                self.grem_sha,
                "Gremlin duplicate-pair baseline gate failed to protect out.bin from destructive LR!",
            )
            tlog = json.loads(Path(str(out_bin) + ".train.json").read_text(encoding="utf-8"))
            self.assertTrue(tlog["hist_pool_seeded"])
            self.assertEqual(len(tlog["generations"]), 1)
            g1 = tlog["generations"][0]
            self.assertFalse(g1["saved_best"])
            self.assertLess(g1["val_dup_score"], 0.50)
            self.assertEqual(tlog["support_manifest"]["model_sha256"], self.grem_sha)

    def test_gremlin_early_stop_on_plateau(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            cfg_path = _write_json(td, "w10_grem.json", self.grem_base)
            out_bin = Path(td) / "grem_early.bin"
            res = _run([
                str(GREMLIN_AZ), "--train",
                "--config-json", str(cfg_path),
                "--init-model", str(GREM_MODEL),
                "--skip-gen0", "1",
                "--gens", "3",
                "--games", "8",
                "--gen0-games", "4",
                "--fast-sims", "4",
                "--full-sims", "8",
                "--steps", "4",
                "--val-pairs", "4",
                "--val-sims", "8",
                "--lr-scale", "0",
                "--l2sp", "0",
                "--early-stop", "1",
                "--threads", "4",
                "--seed", "2026",
                "--out", str(out_bin),
            ], timeout=120)
            self.assertEqual(res.returncode, 0, f"Gremlin early-stop failed:\n{res.stderr}\n{res.stdout}")
            tlog = json.loads(Path(str(out_bin) + ".train.json").read_text(encoding="utf-8"))
            self.assertTrue(tlog["early_stop_enabled"])
            self.assertTrue(tlog["early_stopped"])
            self.assertEqual(len(tlog["generations"]), 2, "Expected Gremlin early stop after 2 plateau gens")
            self.assertEqual([g["gen"] for g in tlog["generations"]], [1, 2])
            self.assertEqual(_sha256_file(out_bin), self.grem_sha)

    def test_gremlin_warmstart_1tweak_convergence_smoke(self) -> None:
        """Shifting one moderate-drift knob (balagan_limit=4) and running 2 fine-tune gens
        reduces two-sided held-out Brier score and ECE_V vs zero-shot Wave 10.
        """
        with tempfile.TemporaryDirectory() as td:
            cand_cfg = dict(self.grem_base)
            cand_cfg["balagan_limit"] = 4
            cfg_path = _write_json(td, "grem_bl4.json", cand_cfg)

            # 1. Zero-shot Wave 10 held-out baseline (seeds 500000..500039)
            zs_eval = Path(td) / "zs_grem_eval.json"
            r_zs = _run([
                str(GREMLIN_AZ), "--eval",
                "--config-json", str(cfg_path),
                "--model", str(GREM_MODEL),
                "--team-sims", "32",
                "--grem-sims", "32",
                "--trace-metrics", "1",
                "--seeds", "500000", "40",
                "--threads", "4",
                "--out", str(zs_eval),
            ], timeout=120)
            self.assertEqual(r_zs.returncode, 0, r_zs.stderr)
            zs_rows = json.loads(zs_eval.read_text(encoding="utf-8"))["rows"]
            zs_et, zs_bt = _ece_and_brier(zs_rows, "v_r", invert_y=False)
            zs_eg, zs_bg = _ece_and_brier(zs_rows, "v_r_grem", invert_y=True)
            zs_max_ece = max(zs_et, zs_eg)
            zs_max_brier = max(zs_bt, zs_bg)

            # 2. 2-gen warm-start fine-tune with L2-SP + seeded hist_pool + 0.25x trunk LR
            ft_bin = Path(td) / "grem_bl4_ft.bin"
            r_ft = _run([
                str(GREMLIN_AZ), "--train",
                "--config-json", str(cfg_path),
                "--init-model", str(GREM_MODEL),
                "--skip-gen0", "1",
                "--gens", "2",
                "--games", "40",
                "--gen0-games", "4",
                "--fast-sims", "16",
                "--full-sims", "48",
                "--steps", "80",
                "--val-pairs", "12",
                "--val-sims", "24",
                "--lr-scale", "1.0",
                "--l2sp", "0.001",
                "--early-stop", "0",
                "--threads", "4",
                "--seed", "2026",
                "--out", str(ft_bin),
            ], timeout=180)
            self.assertEqual(r_ft.returncode, 0, f"Gremlin 1-tweak FT failed:\n{r_ft.stderr}\n{r_ft.stdout}")
            tlog = json.loads(Path(str(ft_bin) + ".train.json").read_text(encoding="utf-8"))
            self.assertTrue(tlog["is_finetune"])
            self.assertTrue(tlog["skip_gen0"])
            self.assertTrue(tlog["hist_pool_seeded"])
            self.assertEqual(len(tlog["generations"]), 2)
            g1, g2 = tlog["generations"]
            self.assertEqual((g1["gen"], g2["gen"]), (1, 2))
            self.assertAlmostEqual(g1["trunk_lr_scale"], 0.25, places=6)
            self.assertAlmostEqual(g2["trunk_lr_scale"], 1.0, places=6)
            self.assertGreater(g1["lr"], g2["lr"], "Gremlin fine-tune cosine LR must decay from Gen 1 to Gen 2")
            self.assertGreaterEqual(g1["pool_size_before"], 1)
            self.assertGreater(g1["hist_pool_games"], 0)
            self.assertTrue(g1["saved_best"] or g2["saved_best"], "Expected Gremlin fine-tune to beat baseline")

            # Support manifest must reflect balagan_limit=4 and clear support_gate as IN_SUPPORT
            mf = tlog["support_manifest"]
            self.assertEqual(mf["base_config"]["balagan_limit"], 4)
            self.assertEqual(mf["model_sha256"], _sha256_file(ft_bin))
            sg = check_model_support("1v3_gremlin", cand_cfg, mf)
            self.assertEqual(sg["status"], "IN_SUPPORT", f"Fine-tuned Gremlin manifest failed support_gate: {sg}")

            # 3. Held-out post-FT eval: strictly lower max(Brier_T, Brier_G) and max(ECE_T, ECE_G)
            ft_eval = Path(td) / "ft_grem_eval.json"
            r_ev = _run([
                str(GREMLIN_AZ), "--eval",
                "--config-json", str(cfg_path),
                "--model", str(ft_bin),
                "--team-sims", "32",
                "--grem-sims", "32",
                "--trace-metrics", "1",
                "--seeds", "500000", "40",
                "--threads", "4",
                "--out", str(ft_eval),
            ], timeout=120)
            self.assertEqual(r_ev.returncode, 0, r_ev.stderr)
            ft_rows = json.loads(ft_eval.read_text(encoding="utf-8"))["rows"]
            ft_et, ft_bt = _ece_and_brier(ft_rows, "v_r", invert_y=False)
            ft_eg, ft_bg = _ece_and_brier(ft_rows, "v_r_grem", invert_y=True)
            ft_max_ece = max(ft_et, ft_eg)
            ft_max_brier = max(ft_bt, ft_bg)
            self.assertLess(
                ft_max_brier,
                zs_max_brier - 0.03,
                f"Expected Gremlin 1-tweak FT max Brier to drop by >=0.03 (zs={zs_max_brier:.4f}, ft={ft_max_brier:.4f})",
            )
            self.assertLess(
                ft_max_ece,
                zs_max_ece - 0.03,
                f"Expected Gremlin 1-tweak FT max ECE to drop by >=0.03 (zs={zs_max_ece:.4f}, ft={ft_max_ece:.4f})",
            )


if __name__ == "__main__":
    unittest.main()
