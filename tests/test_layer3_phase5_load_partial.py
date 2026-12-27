"""Ring 1 Layer 3 tests (Phase 5): Dimension-aware load_partial(), zero-init
spare slots (+4 slot, +16 glob, +8 actions), v4 / GAZ3 headers, Step-0 output
identity (< 1e-6), Step-1 non-zero gradients on spare weights, and shrink
rejection for both Co-op (MAZ2) and Gremlin (GAZ2).

Pure Python 3.12 stdlib unittest suite (zero external dependencies).
"""

from __future__ import annotations

import json
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
SHABBAT_LAB = REPO_ROOT / "sim_cpp" / "build" / "shabbat_lab"
SHABBAT_LAB_SPARE = REPO_ROOT / "sim_cpp" / "build" / "shabbat_lab_spare"
SHABBAT_TEST = REPO_ROOT / "sim_cpp" / "build" / "shabbat_test"
GREMLIN_AZ = REPO_ROOT / "sim_cpp" / "build" / "shabbat_gremlin_az"
GREMLIN_AZ_SPARE = REPO_ROOT / "sim_cpp" / "build" / "shabbat_gremlin_az_spare"
COOP_MODEL = REPO_ROOT / "sim" / "runs" / "wave10" / "maz2_gen4_coop.bin"
GREM_MODEL = REPO_ROOT / "sim" / "runs" / "wave10" / "gaz2_gen22_gremlin.bin"

MAZ2_MAGIC = 0x4D415A32
GAZ3_MAGIC = 0x47415A33


def _run(args: list[str], timeout: int = 120) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        args,
        cwd=str(REPO_ROOT),
        capture_output=True,
        text=True,
        timeout=timeout,
    )


class TestPhase5LoadPartialAndSpareSlots(unittest.TestCase):
    """Verify dimension-aware load_partial() and spare-slot binaries for MAZ2 & GAZ2."""

    def test_coop_phase5_internal_tests(self) -> None:
        res = _run([str(SHABBAT_TEST), "--phase5-tests"], timeout=60)
        self.assertEqual(
            res.returncode,
            0,
            f"shabbat_test --phase5-tests failed:\n{res.stderr}\n{res.stdout}",
        )
        for marker in (
            "[PASS] phase5_coop_load_partial_step0_50",
            "[PASS] phase5_coop_spare_grad_nonzero",
            "[PASS] phase5_coop_v4_roundtrip_and_reject",
        ):
            self.assertIn(marker, res.stdout, f"Missing expected marker {marker}\n{res.stdout}")

    def test_gremlin_phase5_internal_tests(self) -> None:
        res = _run([str(GREMLIN_AZ), "--test-phase5"], timeout=60)
        self.assertEqual(
            res.returncode,
            0,
            f"shabbat_gremlin_az --test-phase5 failed:\n{res.stderr}\n{res.stdout}",
        )
        for marker in (
            "[PASS] gaz_phase5_load_partial_step0_50",
            "[PASS] gaz_phase5_spare_grad_nonzero",
            "[PASS] gaz_phase5_gaz3_roundtrip_and_reject",
        ):
            self.assertIn(marker, res.stdout, f"Missing expected marker {marker}\n{res.stdout}")

    def test_coop_spare_binary_step0_identity_and_v4_rejection(self) -> None:
        self.assertTrue(SHABBAT_LAB_SPARE.is_file(), f"Missing spare binary: {SHABBAT_LAB_SPARE}")
        with tempfile.TemporaryDirectory() as td:
            ref_base = Path(td) / "ref_base.json"
            ref_wide = Path(td) / "ref_wide.json"
            r1 = _run([str(SHABBAT_LAB), "ref-vec", "--model", str(COOP_MODEL), "--quant", "0", "--multi", "1", "--out", str(ref_base)])
            r2 = _run([str(SHABBAT_LAB_SPARE), "ref-vec", "--model", str(COOP_MODEL), "--quant", "0", "--multi", "1", "--out", str(ref_wide)])
            self.assertEqual(r1.returncode, 0, r1.stderr)
            self.assertEqual(r2.returncode, 0, r2.stderr)

            d1 = json.loads(ref_base.read_text(encoding="utf-8"))["states"]
            d2 = json.loads(ref_wide.read_text(encoding="utf-8"))["states"]
            self.assertEqual(len(d1), 8)
            self.assertEqual(len(d2), 8)
            for s1, s2 in zip(d1, d2):
                self.assertEqual(len(s2["slot_x"]), 9 * 36)
                self.assertEqual(len(s2["glob_x"]), 160)
                self.assertEqual(len(s2["policy_logits"]), 64)
                self.assertEqual(len(s2["spare_policy_logits"]), 8)
                for sl in range(9):
                    self.assertTrue(all(x == 0.0 for x in s2["slot_x"][sl * 36 + 32 : (sl + 1) * 36]))
                self.assertTrue(all(x == 0.0 for x in s2["glob_x"][144:160]))
                self.assertTrue(all(x == 0.0 for x in s2["spare_policy_logits"]))
                self.assertLess(abs(s1["value"] - s2["value"]), 1e-6, f"Value drift at {s1['tag']}")
                for a, (l1, l2) in enumerate(zip(s1["policy_logits"], s2["policy_logits"])):
                    self.assertLess(abs(l1 - l2), 1e-6, f"Logit drift at {s1['tag']} act={a}")

            # 1-gen Step-0 save produces v4 6-uint32 header, reloads in spare binary, rejected by narrow binary
            wide_bin = Path(td) / "wide.bin"
            rt = _run([
                str(SHABBAT_LAB_SPARE), "train",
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
                "--out", str(wide_bin),
            ], timeout=90)
            self.assertEqual(rt.returncode, 0, f"spare train failed:\n{rt.stderr}\n{rt.stdout}")
            self.assertTrue(wide_bin.is_file())
            hdr = struct.unpack("<6I", wide_bin.read_bytes()[:24])
            self.assertEqual(hdr[0], MAZ2_MAGIC)
            self.assertEqual(hdr[1], 4)
            self.assertEqual(hdr[3], 36)
            self.assertEqual(hdr[4], 160)
            self.assertEqual(hdr[5], 54)
            expected_params = hdr[2]
            self.assertEqual(wide_bin.stat().st_size, 24 + expected_params * 4)

            ref_reloaded = Path(td) / "ref_reloaded.json"
            r3 = _run([str(SHABBAT_LAB_SPARE), "ref-vec", "--model", str(wide_bin), "--quant", "0", "--multi", "1", "--out", str(ref_reloaded)])
            self.assertEqual(r3.returncode, 0, r3.stderr)
            d3 = json.loads(ref_reloaded.read_text(encoding="utf-8"))["states"]
            for s1, s3 in zip(d1, d3):
                self.assertLess(abs(s1["value"] - s3["value"]), 1e-6)
                for l1, l3 in zip(s1["policy_logits"], s3["policy_logits"]):
                    self.assertLess(abs(l1 - l3), 1e-6)

            r_rej = _run([str(SHABBAT_LAB), "ref-vec", "--model", str(wide_bin), "--quant", "0", "--multi", "1", "--out", str(Path(td) / "bad.json")])
            self.assertNotEqual(r_rej.returncode, 0, "Narrow shabbat_lab must reject wider v4 checkpoint")
            self.assertIn("ERROR:", r_rej.stderr)

    def test_gremlin_spare_binary_step0_identity_and_gaz3_rejection(self) -> None:
        self.assertTrue(GREMLIN_AZ_SPARE.is_file(), f"Missing spare binary: {GREMLIN_AZ_SPARE}")
        with tempfile.TemporaryDirectory() as td:
            ref_base = Path(td) / "g_base.json"
            ref_wide = Path(td) / "g_wide.json"
            r1 = _run([str(GREMLIN_AZ), "--ref-vec", "--model", str(GREM_MODEL), "--multi", "1", "--out", str(ref_base)])
            r2 = _run([str(GREMLIN_AZ_SPARE), "--ref-vec", "--model", str(GREM_MODEL), "--multi", "1", "--out", str(ref_wide)])
            self.assertEqual(r1.returncode, 0, r1.stderr)
            self.assertEqual(r2.returncode, 0, r2.stderr)

            g1 = json.loads(ref_base.read_text(encoding="utf-8"))
            g2 = json.loads(ref_wide.read_text(encoding="utf-8"))
            self.assertEqual(len(g1["team_states"]), 4)
            self.assertEqual(len(g2["team_states"]), 4)
            self.assertEqual(len(g1["grem_states"]), 4)
            self.assertEqual(len(g2["grem_states"]), 4)

            for s1, s2 in zip(g1["team_states"], g2["team_states"]):
                self.assertEqual(len(s2["slot"]), 9 * 36)
                self.assertEqual(len(s2["glob"]), 112)
                self.assertEqual(len(s2["p_logits"]), 73)
                self.assertEqual(len(s2["spare_p_logits"]), 8)
                for sl in range(9):
                    self.assertTrue(all(x == 0.0 for x in s2["slot"][sl * 36 + 32 : (sl + 1) * 36]))
                self.assertTrue(all(x == 0.0 for x in s2["glob"][96:112]))
                self.assertTrue(all(x == 0.0 for x in s2["spare_p_logits"]))
                self.assertLess(abs(s1["v"] - s2["v"]), 1e-6)
                for l1, l2 in zip(s1["p_logits"], s2["p_logits"]):
                    self.assertLess(abs(l1 - l2), 1e-6)

            for s1, s2 in zip(g1["grem_states"], g2["grem_states"]):
                self.assertEqual(len(s2["slot"]), 9 * 36)
                self.assertEqual(len(s2["glob"]), 112)
                for sl in range(9):
                    self.assertTrue(all(x == 0.0 for x in s2["slot"][sl * 36 + 32 : (sl + 1) * 36]))
                self.assertTrue(all(x == 0.0 for x in s2["glob"][96:112]))
                self.assertLess(abs(s1["v"] - s2["v"]), 1e-6)
                for l1, l2 in zip(s1["p_logits"], s2["p_logits"]):
                    self.assertLess(abs(l1 - l2), 1e-6)

            wide_bin = Path(td) / "wide_grem.bin"
            rt = _run([
                str(GREMLIN_AZ_SPARE), "--train",
                "--init-model", str(GREM_MODEL),
                "--skip-gen0", "1",
                "--gens", "1",
                "--games", "4",
                "--fast-sims", "8",
                "--full-sims", "16",
                "--val-pairs", "4",
                "--val-sims", "8",
                "--lr-scale", "0",
                "--l2sp", "0",
                "--threads", "2",
                "--out", str(wide_bin),
            ], timeout=90)
            self.assertEqual(rt.returncode, 0, f"spare gremlin train failed:\n{rt.stderr}\n{rt.stdout}")
            self.assertTrue(wide_bin.is_file())
            hdr = struct.unpack("<6I", wide_bin.read_bytes()[:24])
            self.assertEqual(hdr[0], GAZ3_MAGIC)
            self.assertEqual(hdr[3], 36)
            self.assertEqual(hdr[4], 112)
            self.assertEqual(hdr[5], 63)
            self.assertEqual(wide_bin.stat().st_size, 24 + (hdr[1] + hdr[2]) * 4)

            ref_reloaded = Path(td) / "g_reloaded.json"
            r3 = _run([str(GREMLIN_AZ_SPARE), "--ref-vec", "--model", str(wide_bin), "--multi", "1", "--out", str(ref_reloaded)])
            self.assertEqual(r3.returncode, 0, r3.stderr)
            g3 = json.loads(ref_reloaded.read_text(encoding="utf-8"))
            for s1, s3 in zip(g1["team_states"], g3["team_states"]):
                self.assertLess(abs(s1["v"] - s3["v"]), 1e-6)
                for l1, l3 in zip(s1["p_logits"], s3["p_logits"]):
                    self.assertLess(abs(l1 - l3), 1e-6)

            r_rej = _run([str(GREMLIN_AZ), "--ref-vec", "--model", str(wide_bin), "--multi", "1", "--out", str(Path(td) / "g_bad.json")])
            self.assertNotEqual(r_rej.returncode, 0, "Narrow shabbat_gremlin_az must reject wider GAZ3 checkpoint")
            self.assertIn("ERROR:", r_rej.stderr)


if __name__ == "__main__":
    unittest.main()
