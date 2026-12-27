#!/usr/bin/env python3
"""Meta-Verifier (Ombudsman's Ombudsman Mutation Harness) for ombudsman/verify.py v3.1.

Pure Python 3.12 standard library only. Zero repo mutations: all mutated copies of
scripts/scorecard.py, scripts/support_gate.py, temp audit/ledger dirs, and C++ CLI
wrapper scripts live in a temporary directory removed on exit.

Strict anti-false-kill discipline:
  1. No-op guard: unmutated temp copies (incl. real Wave 10 audit copy) must pass verify.py (rc == 0).
  2. Mutation-applied guard: every edit anchor must match uniquely (count == 1) and change the target.
  3. Strict kill criterion: KILLED iff rc == 1, stdout matches the mutant's specific expected
     [FAIL] regex, AND output contains no Python Traceback / SyntaxError / SUBPROCESS_TRACEBACK.
"""

from __future__ import annotations

import argparse
import json
import os
import pathlib
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass
from typing import Callable

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
VERIFY_PY = REPO_ROOT / "ombudsman" / "verify.py"
SCORECARD_SRC = REPO_ROOT / "scripts" / "scorecard.py"
SUPPORT_SRC = REPO_ROOT / "scripts" / "support_gate.py"
TIER1_SRC = REPO_ROOT / "scripts" / "tier1_opt.py"
RULE_LOOP_SRC = REPO_ROOT / "scripts" / "rule_loop.py"
COOP_BIN = REPO_ROOT / "sim_cpp" / "build" / "shabbat_lab"
COOP_SPARE_BIN = REPO_ROOT / "sim_cpp" / "build" / "shabbat_lab_spare"
GREM_BIN = REPO_ROOT / "sim_cpp" / "build" / "shabbat_gremlin_az"
GREM_SPARE_BIN = REPO_ROOT / "sim_cpp" / "build" / "shabbat_gremlin_az_spare"
WAVE10_AUDIT = REPO_ROOT / "sim" / "runs" / "wave10_audit"
WAVE10_LEDGER = REPO_ROOT / "ledger.jsonl"

CRASH_RE = re.compile(
    r"(Traceback \(most recent call last\):|SyntaxError:|IndentationError:|SUBPROCESS_TRACEBACK)"
)


@dataclass(frozen=True)
class Mutant:
    mid: str
    desc: str
    target: str  # "scorecard", "support_gate", "tier1", "rule_loop", "coop_wrapper", "grem_wrapper", "coop_spare_wrapper", "grem_spare_wrapper", "audit_tamper"
    probes: str
    expected_fail_re: str
    edits: tuple[tuple[str, str], ...] = ()
    fast: bool = True
    wrapper_fn: Callable[[pathlib.Path], pathlib.Path] | None = None
    tamper_fn: Callable[[pathlib.Path], None] | None = None


def _make_coop_determinism_wrapper(tmp: pathlib.Path) -> pathlib.Path:
    """Wrapper flipping won on row 0 when shabbat_lab eval runs with --threads 1."""
    p = tmp / "coop_nondet_wrapper.py"
    code = f"""#!/usr/bin/env python3
import json, subprocess, sys
real_bin = {str(COOP_BIN)!r}
args = sys.argv[1:]
rc = subprocess.call([real_bin, *args])
if rc == 0 and args and args[0] == "eval" and "--threads" in args and "--out" in args:
    t_idx = args.index("--threads")
    o_idx = args.index("--out")
    if t_idx + 1 < len(args) and args[t_idx + 1] == "1" and o_idx + 1 < len(args):
        out_p = args[o_idx + 1]
        data = json.loads(open(out_p, "r", encoding="utf-8").read())
        if data.get("rows"):
            data["rows"][0]["won"] = not bool(data["rows"][0]["won"])
            if isinstance(data.get("seed_wins"), list) and data["seed_wins"]:
                data["seed_wins"][0] = 1 - int(data["seed_wins"][0])
            open(out_p, "w", encoding="utf-8").write(json.dumps(data))
sys.exit(rc)
"""
    p.write_text(code, encoding="utf-8")
    p.chmod(p.stat().st_mode | stat.S_IXUSR)
    return p


def _make_grem_bogus_flag_wrapper(tmp: pathlib.Path) -> pathlib.Path:
    """Wrapper silently accepting --bogus-flag with exit 0."""
    p = tmp / "grem_bogus_wrapper.py"
    code = f"""#!/usr/bin/env python3
import subprocess, sys
real_bin = {str(GREM_BIN)!r}
args = sys.argv[1:]
if "--bogus-flag" in args:
    print("OK (silently ignored --bogus-flag)")
    sys.exit(0)
sys.exit(subprocess.call([real_bin, *args]))
"""
    p.write_text(code, encoding="utf-8")
    p.chmod(p.stat().st_mode | stat.S_IXUSR)
    return p


def _make_coop_spare_drift_wrapper(tmp: pathlib.Path) -> pathlib.Path:
    """Wrapper adding +1e-3 drift to states[0].value on shabbat_lab_spare ref-vec."""
    p = tmp / "coop_spare_drift_wrapper.py"
    code = f"""#!/usr/bin/env python3
import json, subprocess, sys
real_bin = {str(COOP_SPARE_BIN)!r}
args = sys.argv[1:]
rc = subprocess.call([real_bin, *args])
if rc == 0 and args and args[0] == "ref-vec" and "--out" in args:
    out_p = args[args.index("--out") + 1]
    data = json.loads(open(out_p, "r", encoding="utf-8").read())
    if data.get("states"):
        data["states"][0]["value"] = float(data["states"][0]["value"]) + 1e-3
        open(out_p, "w", encoding="utf-8").write(json.dumps(data))
sys.exit(rc)
"""
    p.write_text(code, encoding="utf-8")
    p.chmod(p.stat().st_mode | stat.S_IXUSR)
    return p


def _make_grem_spare_drift_wrapper(tmp: pathlib.Path) -> pathlib.Path:
    """Wrapper adding +1e-3 drift to team_states[0].v on shabbat_gremlin_az_spare --ref-vec."""
    p = tmp / "grem_spare_drift_wrapper.py"
    code = f"""#!/usr/bin/env python3
import json, subprocess, sys
real_bin = {str(GREM_SPARE_BIN)!r}
args = sys.argv[1:]
rc = subprocess.call([real_bin, *args])
if rc == 0 and "--ref-vec" in args and "--out" in args:
    out_p = args[args.index("--out") + 1]
    data = json.loads(open(out_p, "r", encoding="utf-8").read())
    if data.get("team_states"):
        data["team_states"][0]["v"] = float(data["team_states"][0]["v"]) + 1e-3
        open(out_p, "w", encoding="utf-8").write(json.dumps(data))
sys.exit(rc)
"""
    p.write_text(code, encoding="utf-8")
    p.chmod(p.stat().st_mode | stat.S_IXUSR)
    return p


def _tamper_model_sha256(audit_dir: pathlib.Path) -> None:
    fake_sha = "deadbeef" * 8
    for fn in ("master.json", "mix.json"):
        p = audit_dir / "wave10_coop_std" / fn
        obj = json.loads(p.read_text(encoding="utf-8"))
        assert obj.get("model_sha256") != fake_sha
        obj["model_sha256"] = fake_sha
        p.write_text(json.dumps(obj), encoding="utf-8")


def _tamper_grem_team_sims(audit_dir: pathlib.Path) -> None:
    p = audit_dir / "wave10_grem_10m" / "master_master.json"
    obj = json.loads(p.read_text(encoding="utf-8"))
    assert int(obj.get("team_sims", 0)) >= 100
    obj["team_sims"] = 5
    p.write_text(json.dumps(obj), encoding="utf-8")


def build_mutants() -> list[Mutant]:
    return [
        Mutant(
            mid="M01",
            desc="Disable low_var stale_net ECE > 0.15 check",
            target="scorecard",
            probes="probe2",
            expected_fail_re=r"\[FAIL\]\s+probe2\s+::\s+stale_net_ece_only\b",
            edits=(("        stale = (ece > 0.15) or (brier > 0.24)", "        stale = (ece > 9.99) or (brier > 0.24)"),),
        ),
        Mutant(
            mid="M02",
            desc="Disable stale_net Brier > 0.24 check in both branches (N5)",
            target="scorecard",
            probes="probe2",
            expected_fail_re=r"\[FAIL\]\s+probe2\s+::\s+stale_net_brier_only\b",
            edits=(
                ("        stale = (ece > 0.15) or (brier > 0.24)", "        stale = (ece > 0.15) or (brier > 9.99)"),
                ("            or (brier > 0.24)", "            or (brier > 9.99)"),
            ),
        ),
        Mutant(
            mid="M03",
            desc="Revert Health v2 (drop auc/bss/llss/auc_late checks)",
            target="scorecard",
            probes="probe2",
            expected_fail_re=r"\[FAIL\]\s+probe2\s+::\s+blind_const_coop_(std_090|hard_065)\b",
            edits=((
                "            or (auc < 0.65)\n"
                "            or (platt_a < 0.35)\n"
                "            or (bss_raw < -0.05)\n"
                "            or (bss_raw < 0.05 and bss_oof < 0.10)\n"
                "            or (llss_oof < 0.08)\n"
                "            or (auc_late < 0.80)",
                "            or (platt_a < 0.35)",
            ),),
        ),
        Mutant(
            mid="M04",
            desc="Orientation-blind Platt slope (abs(a)) in fit_platt_diagnostics",
            target="scorecard",
            probes="probe2",
            expected_fail_re=r"\[FAIL\]\s+probe2\s+::\s+inverted_signal_canary\b",
            edits=(("    return _fit_platt(xs, ys)", "    _a, _b = _fit_platt(xs, ys)\n    return (abs(_a), _b)"),),
        ),
        Mutant(
            mid="M05",
            desc="Drop Gremlin-side stale_net check in 1v3",
            target="scorecard",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+h4_1v3_clean_stale\b",
            edits=(('        stale_net = h_t["stale_net"] or h_g["stale_net"]', '        stale_net = h_t["stale_net"]'),),
        ),
        Mutant(
            mid="M06",
            desc="Leak Platt calibration flag into Co-op dilemma_t",
            target="scorecard",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+platt_isolation_canary\b",
            edits=(('        dilemma_t = c_step["dilemma"]', '        dilemma_t = c_step["dilemma"] * (0.9 if platt_applied else 1.0)'),),
        ),
        Mutant(
            mid="M07",
            desc="Revert seed % k OOF Platt folds back to row-order i % k",
            target="scorecard",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+h5_fold_imbal_seed_mod5_oof\b",
            edits=(("    use_seeds = seeds is not None and len(seeds) == n", "    use_seeds = False"),),
        ),
        Mutant(
            mid="M08",
            desc="Break Pareto intra-front tiebreak (sort by id instead of Tchebycheff)",
            target="scorecard",
            probes="probe2",
            expected_fail_re=r"\[FAIL\]\s+probe2\s+::\s+h6_anti_alpha_rank_6perms\b",
            edits=((
                '    passers.sort(key=lambda c: (int(c["pareto_rank"]), float(c.get("tchebycheff_loss", 1e9)), str(c.get("id", ""))))',
                '    passers.sort(key=lambda c: (int(c["pareto_rank"]), str(c.get("id", ""))))',
            ),),
        ),
        Mutant(
            mid="M09",
            desc="Disable qcas_drop > 0.25 degeneracy gate",
            target="scorecard",
            probes="probe2",
            expected_fail_re=r"\[FAIL\]\s+probe2\s+::\s+degen_qcas_drop\b",
            edits=(("        if qcas_drop > 0.25:", "        if qcas_drop > 9.99:"),),
        ),
        Mutant(
            mid="M10",
            desc="Drop --spare-tiebreak 1 in eval-and-score",
            target="scorecard",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+h9_eval_and_score_coop_4s\b",
            edits=(('            if st:\n                cmd += ["--spare-tiebreak", "1"]', '            if False:\n                cmd += ["--spare-tiebreak", "1"]'),),
            fast=False,
        ),
        Mutant(
            mid="M11",
            desc="Disable action_collapse > 0.50 degeneracy gate",
            target="scorecard",
            probes="probe2",
            expected_fail_re=r"\[FAIL\]\s+probe2\s+::\s+degen_action_collapse\b",
            edits=(("        if collapse_rate > 0.50:", "        if collapse_rate > 9.99:"),),
        ),
        Mutant(
            mid="M12",
            desc="Allow n_seeds == 0 in validate_scorecard_row",
            target="scorecard",
            probes="probe2",
            expected_fail_re=r"\[FAIL\]\s+probe2\s+::\s+schema_reject_empty_rows\b",
            edits=(("    if not isinstance(n_seeds, int) or isinstance(n_seeds, bool) or n_seeds < 1:", "    if not isinstance(n_seeds, int) or isinstance(n_seeds, bool) or n_seeds < 0:"),),
        ),
        Mutant(
            mid="M13",
            desc="Drop Bonferroni factor K in compare --num-comparisons",
            target="scorecard",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+compare_cli_canaries\b",
            edits=(('    p_adj = min(1.0, float(mc["p_value"]) * k_cmp)', '    p_adj = float(mc["p_value"])'),),
        ),
        Mutant(
            mid="M14",
            desc="Disable Wave 5 mutual-exclusion collision check in support_gate.py",
            target="support_gate",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+sg_wave5_pair\b",
            edits=(("        if len(active) >= 2:", "        if len(active) >= 99:"),),
        ),
        Mutant(
            mid="M15",
            desc="C++ Co-op wrapper breaks threads=1 vs threads=4 determinism",
            target="coop_wrapper",
            probes="metamorphic",
            expected_fail_re=r"\[FAIL\]\s+metamorphic\s+::\s+mr4_thread_invariance\b",
            fast=False,
            wrapper_fn=_make_coop_determinism_wrapper,
        ),
        Mutant(
            mid="M16",
            desc="C++ Gremlin wrapper silently accepts --bogus-flag",
            target="grem_wrapper",
            probes="probe2",
            expected_fail_re=r"\[FAIL\]\s+probe2\s+::\s+cli_grem_eval_bogus_flag\b",
            fast=False,
            wrapper_fn=_make_grem_bogus_flag_wrapper,
        ),
        Mutant(
            mid="M17",
            desc="Disable isolated auc_late < 0.80 Health v2 clause (N1)",
            target="scorecard",
            probes="probe2",
            expected_fail_re=r"\[FAIL\]\s+probe2\s+::\s+stale_net_auclate_only\b",
            edits=(("            or (auc_late < 0.80)", "            or (auc_late < 0.0)"),),
        ),
        Mutant(
            mid="M18",
            desc="Break compare --num-comparisons CI alpha width while keeping label (N2)",
            target="scorecard",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+compare_cli_canaries\b",
            edits=((
                "        mean_adj, lo_adj, hi_adj = paired_bootstrap_ci(\n"
                "            [float(x) for x in wa], [float(x) for x in wb], alpha=alpha_adj, seed=args.seed\n"
                "        )",
                "        mean_adj, lo_adj, hi_adj = paired_bootstrap_ci(\n"
                "            [float(x) for x in wa], [float(x) for x in wb], alpha=0.05, seed=args.seed\n"
                "        )",
            ),),
        ),
        Mutant(
            mid="M19",
            desc="Disable single-flag Wave 5 -> Track A slot collision in support_gate.py (N3)",
            target="support_gate",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+sg_w5_vs_tracka\b",
            edits=(("                    if _is_track_a_active(tf, val):", "                    if False:"),),
        ),
        Mutant(
            mid="M20",
            desc="Tamper model_sha256 in temp Wave 10 Co-op audit JSONs (N4)",
            target="audit_tamper",
            probes="probe3",
            expected_fail_re=r"\[FAIL\]\s+probe3\s+::\s+recount_12rubric_wave10_coop_std\b",
            fast=False,
            tamper_fn=_tamper_model_sha256,
        ),
        Mutant(
            mid="M21",
            desc="Disable fold-level a < 0.35 guard in oof_platt_scale (S4)",
            target="scorecard",
            probes="probe2",
            expected_fail_re=r"\[FAIL\]\s+probe2\s+::\s+oof_platt_slope_guard_canary\b",
            edits=(("        if a < 0.35:\n            continue", "        if a < -999.0:\n            continue"),),
        ),
        Mutant(
            mid="M22",
            desc="Tamper team_sims=5 in temp Wave 10 1v3 audit JSON (S2)",
            target="audit_tamper",
            probes="probe3",
            expected_fail_re=r"\[FAIL\]\s+probe3\s+::\s+recount_12rubric_wave10_grem_10m\b",
            fast=False,
            tamper_fn=_tamper_grem_team_sims,
        ),
        Mutant(
            mid="M23",
            desc="Overlap stage1/stage2 seed blocks in tier1_opt.py",
            target="tier1",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+t1_cli_mock_coop_disjoint_pruning_and_resume\b",
            edits=(('    "stage1": (1001, 1024),', '    "stage1": (1001, 1025),'),),
        ),
        Mutant(
            mid="M24",
            desc="Disable Gremlin (end2, 3) canonical exclusion in tier1_opt.py",
            target="tier1",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+t1_cli_mock_grem_canonical\b",
            edits=(('        if rh == "end2" and gp != 2:', '        if False and rh == "end2" and gp != 2:'),),
        ),
        Mutant(
            mid="M25",
            desc="Break EvalCache.get hit lookup in tier1_opt.py (breaks resume idempotency)",
            target="tier1",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+t1_cli_mock_coop_disjoint_pruning_and_resume\b",
            edits=(("        return self._data.get(self.make_key(cfg_hash, stage, model_id))", "        return None"),),
        ),
        Mutant(
            mid="M26",
            desc="Disable unknown/cross-mode knob check in tier1_opt.py",
            target="tier1",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+t1_cli_reject_cross_mode_key\b",
            edits=(("        if k not in allowed:", "        if False and k not in allowed:"),),
        ),
        Mutant(
            mid="M27",
            desc="Leak raw 'rows' into tier1_opt.py ledger output",
            target="tier1",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+t1_cli_mock_ledger_hygiene\b",
            edits=((
                "                validate_scorecard_row(sc)\n"
                "                append_ledger(lp, sc)",
                "                bad = dict(sc, rows=[{'seed': 1, 'won': True}])\n"
                "                with lp.open('a', encoding='utf-8') as _fh:\n"
                "                    _fh.write(json.dumps(bad) + '\\n')",
            ),),
        ),
        Mutant(
            mid="M28",
            desc="Break <4000-token cap & raw-row filter in rule_loop.py build-prompt",
            target="rule_loop",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+rl_prompt_budget_and_no_raw_rows\b",
            edits=(
                ("    pareto_front = [r for r in passers if r.get(\"pareto_rank\") == 1][:4]", "    pareto_front = list(raw_rows)"),
                ("    while estimate_text_tokens(packet) >= token_cap:", "    while False and estimate_text_tokens(packet) >= token_cap:"),
                ("    if estimate_text_tokens(packet) >= 4000:", "    if False and estimate_text_tokens(packet) >= 4000:"),
            ),
        ),
        Mutant(
            mid="M29",
            desc="Disable intra-batch canonical duplicate check in rule_loop.py",
            target="rule_loop",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+rl_reject_malformed_and_illegal_proposals\b",
            edits=(("        if canon_sig in seen_batch_canon:", "        if False and canon_sig in seen_batch_canon:"),),
        ),
        Mutant(
            mid="M30",
            desc="Disable historical duplicate dedup across runs in rule_loop.py",
            target="rule_loop",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+rl_mock_batch_end_to_end_and_dedup\b",
            edits=(
                ("        elif pid_label in known_ids:", "        elif False and pid_label in known_ids:"),
                ("        if canon_sig in known_canon_hashes:", "        if False and canon_sig in known_canon_hashes:"),
            ),
        ),
        Mutant(
            mid="M31",
            desc="Disable required qualitative section check in rule_loop.py playtest-validate",
            target="rule_loop",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+rl_playtest_validate_guard\b",
            edits=(("    for sec in REQUIRED_PLAYTEST_SECTIONS:", "    for sec in ():"),),
        ),
        Mutant(
            mid="M32",
            desc="Disable blindness leak check in rule_loop.py playtest-validate",
            target="rule_loop",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+rl_playtest_validate_guard\b",
            edits=((
                "    serialized_lower = json.dumps(report).lower()\n"
                "    for pat in BLIND_LEAK_PATTERNS:",
                "    serialized_lower = json.dumps(report).lower()\n"
                "    for pat in ():",
            ),),
        ),
        Mutant(
            mid="M33",
            desc="Inject +1e-3 value drift in shabbat_lab_spare ref-vec wrapper (Phase 5)",
            target="coop_spare_wrapper",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+p5_coop_load_partial_step0_and_v4_reject\b",
            fast=False,
            wrapper_fn=_make_coop_spare_drift_wrapper,
        ),
        Mutant(
            mid="M34",
            desc="Inject +1e-3 value drift in shabbat_gremlin_az_spare --ref-vec wrapper (Phase 5)",
            target="grem_spare_wrapper",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+p5_grem_load_partial_step0\b",
            fast=False,
            wrapper_fn=_make_grem_spare_drift_wrapper,
        ),
        Mutant(
            mid="M35",
            desc="Disable Ages 6+ simplicity guard in rule_loop.py simplicity-filter and validate-batch",
            target="rule_loop",
            probes="probe2b",
            expected_fail_re=r"\[FAIL\]\s+probe2b\s+::\s+rl_simplicity_layer_guard\b",
            edits=(
                ("\n        if require_simple:\n", "\n        if False and require_simple:\n"),
                ("\n            if require_simple:\n", "\n            if False and require_simple:\n"),
                ("        reasons = check_proposal_simplicity(\n", "        reasons = []  # disabled\n        _ = check_proposal_simplicity(\n"),
            ),
        ),
    ]


def _apply_edits(src: str, edits: tuple[tuple[str, str], ...], label: str) -> str:
    cur = src
    for old, new in edits:
        cnt = cur.count(old)
        if cnt != 1:
            raise RuntimeError(f"{label}: expected 1 anchor match, got {cnt} for {old!r}")
        cur = cur.replace(old, new, 1)
    if cur == src:
        raise RuntimeError(f"{label}: mutation produced identical source")
    return cur


def _run_verify(
    *,
    mode: str,
    probes: str,
    scorecard_cli: pathlib.Path,
    support_cli: pathlib.Path,
    tier1_cli: pathlib.Path,
    rule_loop_cli: pathlib.Path,
    coop_bin: pathlib.Path,
    grem_bin: pathlib.Path,
    coop_spare_bin: pathlib.Path,
    grem_spare_bin: pathlib.Path,
    audit_dir: pathlib.Path,
    ledger_path: pathlib.Path,
    timeout: int = 120,
) -> tuple[int, str, float]:
    cmd = [
        sys.executable,
        str(VERIFY_PY),
        "--mode",
        mode,
        "--probes",
        probes,
        "--scorecard-cli",
        str(scorecard_cli),
        "--support-gate-cli",
        str(support_cli),
        "--tier1-cli",
        str(tier1_cli),
        "--rule-loop-cli",
        str(rule_loop_cli),
        "--coop-bin",
        str(coop_bin),
        "--grem-bin",
        str(grem_bin),
        "--coop-spare-bin",
        str(coop_spare_bin),
        "--grem-spare-bin",
        str(grem_spare_bin),
        "--audit-dir",
        str(audit_dir),
        "--ledger",
        str(ledger_path),
    ]
    t0 = time.monotonic()
    proc = subprocess.run(
        cmd,
        cwd=str(REPO_ROOT),
        capture_output=True,
        text=True,
        timeout=timeout,
        env={**os.environ, "PYTHONDONTWRITEBYTECODE": "1"},
    )
    dt = time.monotonic() - t0
    combined = (proc.stdout or "") + "\n" + (proc.stderr or "")
    return proc.returncode, combined, dt


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Ombudsman v3.1 mutation meta-verifier (zero repo writes)")
    g = ap.add_mutually_exclusive_group()
    g.add_argument("--fast", action="store_true", help="Run fast pure-Python mutations")
    g.add_argument("--full", action="store_true", help="Run all mutations (including C++ wrapper & audit tamper)")
    args = ap.parse_args(argv)
    run_full = bool(args.full) or not bool(args.fast)

    all_mutants = build_mutants()
    selected = all_mutants if run_full else [m for m in all_mutants if m.fast]
    label = f"FULL ({len(selected)})" if run_full else f"FAST ({len(selected)})"
    print(f"=== Ombudsman Meta-Verifier v3.1 :: {label} ===", flush=True)

    sc_orig = SCORECARD_SRC.read_text(encoding="utf-8")
    sg_orig = SUPPORT_SRC.read_text(encoding="utf-8")
    t1_orig = TIER1_SRC.read_text(encoding="utf-8")
    rl_orig = RULE_LOOP_SRC.read_text(encoding="utf-8")
    repo_root_anchor = "REPO_ROOT = Path(__file__).resolve().parent.parent"
    scripts_dir_anchor = "SCRIPTS_DIR = Path(__file__).resolve().parent"
    assert sc_orig.count(repo_root_anchor) == 1, "Expected unique REPO_ROOT line in scorecard.py"
    assert t1_orig.count(repo_root_anchor) == 1, "Expected unique REPO_ROOT line in tier1_opt.py"
    assert t1_orig.count(scripts_dir_anchor) == 1, "Expected unique SCRIPTS_DIR line in tier1_opt.py"
    assert rl_orig.count(repo_root_anchor) == 1, "Expected unique REPO_ROOT line in rule_loop.py"
    assert rl_orig.count(scripts_dir_anchor) == 1, "Expected unique SCRIPTS_DIR line in rule_loop.py"

    def _relocate_sc(src: str) -> str:
        return src.replace(repo_root_anchor, f"REPO_ROOT = Path({str(REPO_ROOT)!r})", 1)

    def _relocate_script(src: str) -> str:
        s = src.replace(repo_root_anchor, f"REPO_ROOT = Path({str(REPO_ROOT)!r})", 1)
        s = s.replace(scripts_dir_anchor, f"SCRIPTS_DIR = Path({str(REPO_ROOT / 'scripts')!r})", 1)
        return s

    t_start = time.monotonic()

    with tempfile.TemporaryDirectory(prefix="ombudsman_meta_") as td:
        tmp = pathlib.Path(td)
        base_dir = tmp / "baseline"
        base_dir.mkdir()
        base_sc = base_dir / "scorecard.py"
        base_sg = base_dir / "support_gate.py"
        base_t1 = base_dir / "tier1_opt.py"
        base_rl = base_dir / "rule_loop.py"
        base_sc.write_text(_relocate_sc(sc_orig), encoding="utf-8")
        base_sg.write_text(sg_orig, encoding="utf-8")
        base_t1.write_text(_relocate_script(t1_orig), encoding="utf-8")
        base_rl.write_text(_relocate_script(rl_orig), encoding="utf-8")

        need_audit = any(m.target == "audit_tamper" for m in selected)
        base_audit = tmp / "no_audit"
        base_ledger = tmp / "no_ledger.jsonl"
        if need_audit:
            base_audit = tmp / "base_audit"
            shutil.copytree(WAVE10_AUDIT, base_audit)
            base_ledger = tmp / "base_ledger.jsonl"
            audit_ids = {p.name for p in WAVE10_AUDIT.iterdir() if p.is_dir()}
            filtered_lines: list[str] = []
            for raw_line in WAVE10_LEDGER.read_text(encoding="utf-8").splitlines():
                s = raw_line.strip()
                if not s:
                    continue
                rec = json.loads(s)
                if str(rec.get("id", "")) in audit_ids:
                    filtered_lines.append(s)
            assert len(filtered_lines) >= 3, f"Expected >= 3 Wave 10 audit rows in ledger, got {len(filtered_lines)}"
            base_ledger.write_text("\n".join(filtered_lines) + "\n", encoding="utf-8")

        # 1. No-op baseline guard: all targeted probe sets used by selected mutants MUST pass unmutated
        needed_probes = sorted({m.probes for m in selected})
        probes_union = ",".join(needed_probes)
        b_rc, b_out, b_dt = _run_verify(
            mode="audit",
            probes=probes_union,
            scorecard_cli=base_sc,
            support_cli=base_sg,
            tier1_cli=base_t1,
            rule_loop_cli=base_rl,
            coop_bin=COOP_BIN,
            grem_bin=GREM_BIN,
            coop_spare_bin=COOP_SPARE_BIN,
            grem_spare_bin=GREM_SPARE_BIN,
            audit_dir=base_audit,
            ledger_path=base_ledger,
        )
        if b_rc != 0 or CRASH_RE.search(b_out):
            print(f"[ABORT] No-op baseline failed (rc={b_rc}, {b_dt:.2f}s) on probes={probes_union}", flush=True)
            print(b_out[-2000:], flush=True)
            return 2
        print(f"[PASS] No-op baseline guard ({probes_union}) :: rc=0 {b_dt:.2f}s", flush=True)

        killed = 0
        survivors: list[str] = []
        for idx, m in enumerate(selected, 1):
            mdir = tmp / m.mid
            mdir.mkdir()
            m_sc = mdir / "scorecard.py"
            m_sg = mdir / "support_gate.py"
            m_t1 = mdir / "tier1_opt.py"
            m_rl = mdir / "rule_loop.py"
            m_sc.write_text(_relocate_sc(sc_orig), encoding="utf-8")
            m_sg.write_text(sg_orig, encoding="utf-8")
            m_t1.write_text(_relocate_script(t1_orig), encoding="utf-8")
            m_rl.write_text(_relocate_script(rl_orig), encoding="utf-8")
            m_coop = COOP_BIN
            m_grem = GREM_BIN
            m_coop_spare = COOP_SPARE_BIN
            m_grem_spare = GREM_SPARE_BIN
            m_audit = base_audit
            m_ledger = base_ledger

            try:
                if m.target == "scorecard":
                    mutated = _apply_edits(sc_orig, m.edits, m.mid)
                    m_sc.write_text(_relocate_sc(mutated), encoding="utf-8")
                elif m.target == "support_gate":
                    mutated = _apply_edits(sg_orig, m.edits, m.mid)
                    m_sg.write_text(mutated, encoding="utf-8")
                elif m.target == "tier1":
                    mutated = _apply_edits(t1_orig, m.edits, m.mid)
                    m_t1.write_text(_relocate_script(mutated), encoding="utf-8")
                elif m.target == "rule_loop":
                    mutated = _apply_edits(rl_orig, m.edits, m.mid)
                    m_rl.write_text(_relocate_script(mutated), encoding="utf-8")
                elif m.target == "coop_wrapper":
                    assert m.wrapper_fn is not None
                    m_coop = m.wrapper_fn(mdir)
                elif m.target == "grem_wrapper":
                    assert m.wrapper_fn is not None
                    m_grem = m.wrapper_fn(mdir)
                elif m.target == "coop_spare_wrapper":
                    assert m.wrapper_fn is not None
                    m_coop_spare = m.wrapper_fn(mdir)
                elif m.target == "grem_spare_wrapper":
                    assert m.wrapper_fn is not None
                    m_grem_spare = m.wrapper_fn(mdir)
                elif m.target == "audit_tamper":
                    assert m.tamper_fn is not None
                    m_audit = mdir / "audit_copy"
                    shutil.copytree(WAVE10_AUDIT, m_audit)
                    m_ledger = mdir / "ledger.jsonl"
                    shutil.copy2(WAVE10_LEDGER, m_ledger)
                    m.tamper_fn(m_audit)
                else:
                    raise ValueError(f"Unknown target: {m.target}")
            except Exception as exc:
                print(f"[ERROR] {m.mid} ({m.desc}): {exc}", flush=True)
                survivors.append(f"{m.mid}(setup_err)")
                continue

            rc, out, dt = _run_verify(
                mode="audit",
                probes=m.probes,
                scorecard_cli=m_sc,
                support_cli=m_sg,
                tier1_cli=m_t1,
                rule_loop_cli=m_rl,
                coop_bin=m_coop,
                grem_bin=m_grem,
                coop_spare_bin=m_coop_spare,
                grem_spare_bin=m_grem_spare,
                audit_dir=m_audit,
                ledger_path=m_ledger,
            )
            has_crash = bool(CRASH_RE.search(out))
            fail_lines = [ln.strip() for ln in out.splitlines() if ln.strip().startswith("[FAIL]")]
            matched_lines = [ln for ln in fail_lines if re.search(m.expected_fail_re, ln)]
            is_killed = (rc == 1) and bool(matched_lines) and (not has_crash)
            if is_killed:
                killed += 1
                print(
                    f"[KILLED] ({idx:2d}/{len(selected)}) {m.mid} [{m.probes}] {dt:5.2f}s :: {m.desc} -> {matched_lines[0][:120]}",
                    flush=True,
                )
            else:
                reason = "CRASH" if has_crash else ("WRONG_FAIL" if rc == 1 else f"SURVIVED(rc={rc})")
                survivors.append(f"{m.mid}({reason})")
                print(
                    f"[MISS:{reason}] ({idx:2d}/{len(selected)}) {m.mid} [{m.probes}] {dt:5.2f}s :: {m.desc} fails={fail_lines[:2]}",
                    flush=True,
                )

    total_dt = time.monotonic() - t_start
    print(
        f"\nMETA SUMMARY ({label}): killed={killed}/{len(selected)} ({100.0 * killed / len(selected):.1f}%) "
        f"survivors={survivors} elapsed={total_dt:.2f}s",
        flush=True,
    )
    return 0 if killed == len(selected) else 1


if __name__ == "__main__":
    raise SystemExit(main())
