#!/usr/bin/env python3
"""Decoupled black-box Ring 2 Ombudsman v3 verifier for Preparing for Shabbat.

Pure Python 3.12 standard library only. Interacts strictly via compiled CLI
binaries, subprocess CLIs (`scorecard.py`, `support_gate.py`), and saved
JSON/JSONL audit outputs.
"""

from __future__ import annotations

import argparse
import dataclasses
import hashlib
import itertools
import json
import math
import pathlib
import random
import struct
import subprocess
import sys
import tempfile
from typing import Any

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
COOP_MODEL = REPO_ROOT / "sim" / "runs" / "wave10" / "maz2_gen4_coop.bin"
GREM_MODEL = REPO_ROOT / "sim" / "runs" / "wave10" / "gaz2_gen22_gremlin.bin"
COOP_SUPPORT_MANIFEST = REPO_ROOT / "tests" / "fixtures" / "wave10_coop_support.json"
GREM_SUPPORT_MANIFEST = REPO_ROOT / "tests" / "fixtures" / "wave10_grem_support.json"

ALL_PROBES = ("probe3", "probe2", "probe1", "probe1b", "probe2b", "metamorphic", "vault")
VAULT_SEED_START = 9001
VAULT_SEED_END = 9100
VAULT_SEEDS = frozenset(range(VAULT_SEED_START, VAULT_SEED_END + 1))

FORBIDDEN_LEDGER_KEYS = frozenset(
    {"rows", "step_traces", "team_traces", "grem_traces", "v_r", "v_r_grem"}
)
REQUIRED_TOP_KEYS = frozenset(
    {
        "id",
        "mode",
        "n_seeds",
        "net_health",
        "gates",
        "skill",
        "fairness",
        "agency",
        "drama",
        "pacing",
        "variety",
        "pillars",
        "pareto_rank",
        "tchebycheff_loss",
        "flags",
    }
)
BASE_CLOCK_LOSSES = frozenset({"SHABBAT_CLOCK", "CLOCK_EOR"})
TOL = 1e-5


@dataclasses.dataclass
class Paths:
    coop_bin: pathlib.Path
    grem_bin: pathlib.Path
    scorecard_cli: pathlib.Path
    support_gate_cli: pathlib.Path
    tier1_cli: pathlib.Path
    rule_loop_cli: pathlib.Path
    coop_spare_bin: pathlib.Path
    grem_spare_bin: pathlib.Path
    coop_model: pathlib.Path = COOP_MODEL
    grem_model: pathlib.Path = GREM_MODEL
    coop_manifest: pathlib.Path = COOP_SUPPORT_MANIFEST
    grem_manifest: pathlib.Path = GREM_SUPPORT_MANIFEST


class Recorder:
    def __init__(self) -> None:
        self.results: list[dict[str, Any]] = []

    def record(self, probe: str, name: str, passed: bool, detail: str) -> None:
        status = "PASS" if passed else "FAIL"
        self.results.append(
            {"probe": probe, "name": name, "status": status, "detail": detail}
        )
        print(f"[{status}] {probe} :: {name} -- {detail}", flush=True)

    def skip(self, probe: str, name: str, detail: str) -> None:
        self.results.append(
            {"probe": probe, "name": name, "status": "SKIP", "detail": detail}
        )
        print(f"[SKIP] {probe} :: {name} -- {detail}", flush=True)

    @property
    def all_passed(self) -> bool:
        return all(r["status"] != "FAIL" for r in self.results)


# ---------------------------------------------------------------------------
# Strict JSON / numeric / subprocess helpers
# ---------------------------------------------------------------------------


def _reject_nonfinite(constant: str) -> Any:
    raise ValueError(f"Non-finite JSON constant: {constant}")


def loads_strict(text: str) -> Any:
    return json.loads(text, parse_constant=_reject_nonfinite)


def load_json(path: pathlib.Path) -> Any:
    return loads_strict(path.read_text(encoding="utf-8"))


def try_load_json(path: pathlib.Path) -> tuple[Any | None, str | None]:
    try:
        return load_json(path), None
    except (OSError, ValueError, json.JSONDecodeError) as exc:
        return None, str(exc)


def try_loads_strict(text: str) -> tuple[Any | None, str | None]:
    try:
        return loads_strict(text), None
    except (ValueError, json.JSONDecodeError) as exc:
        return None, str(exc)


def is_strict_int(v: Any) -> bool:
    return isinstance(v, int) and not isinstance(v, bool)


def is_finite_num(v: Any) -> bool:
    return (
        isinstance(v, (int, float))
        and not isinstance(v, bool)
        and math.isfinite(float(v))
    )


def is_sha256_hex(v: Any) -> bool:
    return (
        isinstance(v, str)
        and len(v) == 64
        and all(c in "0123456789abcdef" for c in v)
    )


def file_sha256(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def find_nonfinite(obj: Any, path: str = "$") -> list[str]:
    hits: list[str] = []
    if isinstance(obj, float) and not math.isfinite(obj):
        hits.append(f"{path}={obj!r}")
    elif isinstance(obj, dict):
        for k, v in obj.items():
            hits.extend(find_nonfinite(v, f"{path}.{k}"))
    elif isinstance(obj, list):
        for i, x in enumerate(obj):
            hits.extend(find_nonfinite(x, f"{path}[{i}]"))
    return hits


def find_keys_recursive(obj: Any, target_keys: frozenset[str], path: str = "$") -> list[str]:
    hits: list[str] = []
    if isinstance(obj, dict):
        for k, v in obj.items():
            kp = f"{path}.{k}"
            if k in target_keys:
                hits.append(kp)
            hits.extend(find_keys_recursive(v, target_keys, kp))
    elif isinstance(obj, list):
        for i, x in enumerate(obj):
            hits.extend(find_keys_recursive(x, target_keys, f"{path}[{i}]"))
    return hits


def run_cmd(
    cmd: list[str], timeout: int = 300, stdin_text: str | None = None
) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        cmd,
        cwd=str(REPO_ROOT),
        capture_output=True,
        text=True,
        input=stdin_text,
        timeout=timeout,
    )


def _tb_tag(proc: subprocess.CompletedProcess[str]) -> str:
    full = (proc.stderr or "") + "\n" + (proc.stdout or "")
    if any(
        m in full
        for m in ("Traceback (most recent call last):", "SyntaxError:", "IndentationError:")
    ):
        return "SUBPROCESS_TRACEBACK "
    return ""


def tail_output(proc: subprocess.CompletedProcess[str], limit: int = 300) -> str:
    combined = ((proc.stderr or "") + "\n" + (proc.stdout or "")).strip()
    tag = _tb_tag(proc)
    if len(combined) > limit:
        return tag + "..." + combined[-limit:]
    return tag + combined


def write_json(path: pathlib.Path, obj: Any) -> pathlib.Path:
    path.write_text(json.dumps(obj, indent=2), encoding="utf-8")
    return path


def strip_elapsed(obj: dict[str, Any], is_oracle: bool = False) -> dict[str, Any]:
    out = {k: v for k, v in obj.items() if k != "elapsed_sec"}
    if is_oracle and isinstance(out.get("rows"), list):
        out["rows"] = [
            {k: v for k, v in r.items() if k != "elapsed_sec"} if isinstance(r, dict) else r
            for r in out["rows"]
        ]
    return out


def first_diff(a: Any, b: Any, path: str = "$") -> str | None:
    if type(a) is not type(b):
        return f"{path}: type {type(a).__name__} != {type(b).__name__} ({a!r} vs {b!r})"
    if isinstance(a, dict):
        keys_a, keys_b = set(a), set(b)
        if keys_a != keys_b:
            only_a = sorted(keys_a - keys_b)[:5]
            only_b = sorted(keys_b - keys_a)[:5]
            return f"{path}: key mismatch only_a={only_a} only_b={only_b}"
        for k in sorted(a):
            d = first_diff(a[k], b[k], f"{path}.{k}")
            if d is not None:
                return d
        return None
    if isinstance(a, list):
        if len(a) != len(b):
            return f"{path}: len {len(a)} != {len(b)}"
        for i, (xa, xb) in enumerate(zip(a, b)):
            d = first_diff(xa, xb, f"{path}[{i}]")
            if d is not None:
                return d
        return None
    if a != b:
        return f"{path}: {a!r} != {b!r}"
    return None


def coop_ruleset(
    total_chores: int,
    clock_length: int,
    name: str,
    difficulty: str = "STANDARD",
    **extra: Any,
) -> dict[str, Any]:
    rs: dict[str, Any] = {
        "name": name,
        "difficulty": difficulty,
        "total_chores": total_chores,
        "clock_length": clock_length,
    }
    rs.update(extra)
    return rs


def grem_config(total_chores: int, **extra: Any) -> dict[str, Any]:
    gc: dict[str, Any] = {
        "total_chores": total_chores,
        "rhythm": "end3",
        "grem_plays": 3,
        "balagan_limit": 5,
        "clock_len": 6,
        "start_tools": 2,
        "tool_on_team_chore": True,
        "box_aviel": True,
        "allow_lure": False,
    }
    gc.update(extra)
    return gc


def run_coop_eval(
    paths: Paths,
    tmp: pathlib.Path,
    tag: str,
    ruleset: dict[str, Any],
    seed_start: int,
    seed_end: int,
    policy: str = "master",
    sims: int | None = 40,
    expectimax: int | None = None,
    trace_metrics: int | None = None,
    threads: int = 4,
) -> tuple[subprocess.CompletedProcess[str], dict[str, Any] | None, pathlib.Path, str | None]:
    cfg_path = write_json(tmp / f"{tag}_cfg.json", ruleset)
    out_path = tmp / f"{tag}_out.json"
    cmd = [
        str(paths.coop_bin),
        "eval",
        "--ruleset-json",
        str(cfg_path),
        "--policy",
        policy,
    ]
    if policy in ("master", "mixed"):
        cmd += ["--model", str(paths.coop_model)]
    if sims is not None and policy in ("master", "mixed"):
        cmd += ["--sims", str(sims)]
    if expectimax is not None:
        cmd += ["--expectimax", str(expectimax)]
    if trace_metrics is not None:
        cmd += ["--trace-metrics", str(trace_metrics)]
    cmd += [
        "--seed-start",
        str(seed_start),
        "--seed-end",
        str(seed_end),
        "--threads",
        str(threads),
        "--out",
        str(out_path),
    ]
    proc = run_cmd(cmd)
    if proc.returncode != 0 or not out_path.exists():
        return proc, None, out_path, f"rc={proc.returncode} {tail_output(proc)}"
    data, err = try_load_json(out_path)
    return proc, data, out_path, err


def run_coop_oracle(
    paths: Paths,
    tmp: pathlib.Path,
    tag: str,
    ruleset: dict[str, Any],
    seed_start: int,
    seed_end: int,
    beam1: int,
    beam2: int,
    threads: int = 4,
) -> tuple[subprocess.CompletedProcess[str], dict[str, Any] | None, str | None]:
    cfg_path = write_json(tmp / f"{tag}_cfg.json", ruleset)
    out_path = tmp / f"{tag}_oracle.json"
    cmd = [
        str(paths.coop_bin),
        "oracle",
        "--ruleset-json",
        str(cfg_path),
        "--seed-start",
        str(seed_start),
        "--seed-end",
        str(seed_end),
        "--beam1",
        str(beam1),
        "--beam2",
        str(beam2),
        "--threads",
        str(threads),
        "--out",
        str(out_path),
    ]
    proc = run_cmd(cmd)
    if proc.returncode != 0 or not out_path.exists():
        return proc, None, f"rc={proc.returncode} {tail_output(proc)}"
    data, err = try_load_json(out_path)
    return proc, data, err


def run_grem_eval(
    paths: Paths,
    tmp: pathlib.Path,
    tag: str,
    config: dict[str, Any],
    seed_start: int,
    count: int,
    team_sims: int = 40,
    grem_sims: int = 40,
    team_policy: str | None = None,
    grem_policy: str | None = None,
    trace_metrics: int | None = None,
    threads: int = 4,
) -> tuple[subprocess.CompletedProcess[str], dict[str, Any] | None, str | None]:
    cfg_path = write_json(tmp / f"{tag}_cfg.json", config)
    out_path = tmp / f"{tag}_out.json"
    cmd = [
        str(paths.grem_bin),
        "--eval",
        "--config-json",
        str(cfg_path),
        "--model",
        str(paths.grem_model),
        "--team-sims",
        str(team_sims),
        "--grem-sims",
        str(grem_sims),
    ]
    if team_policy is not None:
        cmd += ["--team-policy", team_policy]
    if grem_policy is not None:
        cmd += ["--grem-policy", grem_policy]
    if trace_metrics is not None:
        cmd += ["--trace-metrics", str(trace_metrics)]
    cmd += [
        "--seeds",
        str(seed_start),
        str(count),
        "--threads",
        str(threads),
        "--out",
        str(out_path),
    ]
    proc = run_cmd(cmd)
    if proc.returncode != 0 or not out_path.exists():
        return proc, None, f"rc={proc.returncode} {tail_output(proc)}"
    data, err = try_load_json(out_path)
    return proc, data, err


def _run_score_cli(
    paths: Paths,
    sc_id: str,
    mode: str,
    master_path: pathlib.Path,
    out_path: pathlib.Path,
    extra_args: list[str] | None = None,
) -> tuple[subprocess.CompletedProcess[str], dict[str, Any] | None, str | None]:
    cmd = [
        sys.executable,
        str(paths.scorecard_cli),
        "score",
        "--id",
        sc_id,
        "--mode",
        mode,
        "--master",
        str(master_path),
        "--out",
        str(out_path),
    ]
    if extra_args:
        cmd.extend(extra_args)
    proc = run_cmd(cmd)
    if proc.returncode != 0 or not out_path.exists():
        return proc, None, f"rc={proc.returncode} {tail_output(proc)}"
    data, err = try_load_json(out_path)
    return proc, data, err


def _run_rank_cli(
    paths: Paths, files: list[pathlib.Path]
) -> tuple[list[dict[str, Any]] | None, str | None]:
    proc = run_cmd([sys.executable, str(paths.scorecard_cli), "rank"] + [str(f) for f in files])
    if proc.returncode != 0:
        return None, f"rc={proc.returncode} {tail_output(proc, 140)}"
    data, err = try_loads_strict(proc.stdout)
    if data is None:
        return None, f"JSON error: {err}"
    if not isinstance(data, list):
        return None, f"expected list, got {type(data).__name__}"
    return data, None


def _run_support_cli(
    paths: Paths,
    mode: str,
    cfg_path: pathlib.Path,
    manifest_path: pathlib.Path,
    max_cost: float | None = None,
) -> tuple[subprocess.CompletedProcess[str], dict[str, Any] | None, str | None]:
    cmd = [
        sys.executable,
        str(paths.support_gate_cli),
        "--mode",
        mode,
        "--config",
        str(cfg_path),
        "--manifest",
        str(manifest_path),
    ]
    if max_cost is not None:
        cmd += ["--max-cost", str(max_cost)]
    proc = run_cmd(cmd)
    data, err = try_loads_strict(proc.stdout)
    return proc, data if isinstance(data, dict) else None, err


def row_wr(data: dict[str, Any]) -> tuple[float, int, list[int]]:
    rows = data["rows"]
    wins = sum(1 for r in rows if bool(r["won"]))
    seeds = [int(r["seed"]) for r in rows]
    return wins / len(rows), len(rows), seeds


# ---------------------------------------------------------------------------
# Independent v3 Stage 1 (Evaluator Health v2 + Degeneracy) & Stage 2 Math
# ---------------------------------------------------------------------------


def _clamp(x: float, lo: float, hi: float) -> float:
    return lo if x < lo else (hi if x > hi else x)


def clamp01(x: float) -> float:
    return 0.0 if x <= 0.0 else (1.0 if x >= 1.0 else float(x))


def band_norm(x: float, lo: float, hi: float) -> float:
    mid = 0.5 * (lo + hi)
    hw = 0.5 * (hi - lo)
    if lo <= x <= hi:
        return 1.0 - 0.2 * abs(x - mid) / hw
    dist = (lo - x) if x < lo else (x - hi)
    return 0.8 * math.exp(-2.0 * dist / max(hi - lo, 0.10))


def lower_norm(x: float, target: float, ideal: float) -> float:
    if x >= ideal:
        return 1.0
    if x >= target:
        return 0.8 + 0.2 * (x - target) / max(ideal - target, 1e-6)
    return 0.8 * math.exp(-2.0 * (target - x) / max(abs(target), 0.10))


def geom_mean(vals: list[float]) -> float:
    return math.exp(sum(math.log(max(1e-9, v)) for v in vals) / len(vals))


def _sigmoid(z: float) -> float:
    z = _clamp(z, -30.0, 30.0)
    return 1.0 / (1.0 + math.exp(-z))


def _logit(p: float) -> float:
    p = _clamp(p, 1e-6, 1.0 - 1e-6)
    return math.log(p / (1.0 - p))


def _pop_sd(vals: list[float]) -> float:
    if not vals:
        return 0.0
    mu = sum(vals) / len(vals)
    return math.sqrt(sum((x - mu) ** 2 for x in vals) / len(vals))


def _norm_entropy(vals: list[float], n_cats: int) -> float:
    if n_cats <= 1:
        return 0.0
    total = sum(vals)
    if total <= 0.0:
        return 0.0
    h = 0.0
    for v in vals:
        if v > 0.0:
            p = v / total
            h -= p * math.log(p)
    return h / math.log(n_cats)


def _pearson_r2(xs: list[float], ys: list[float]) -> float:
    n = len(xs)
    if n < 2:
        return 0.0
    mx = sum(xs) / n
    my = sum(ys) / n
    num = sum((x - mx) * (y - my) for x, y in zip(xs, ys))
    dx = sum((x - mx) ** 2 for x in xs)
    dy = sum((y - my) ** 2 for y in ys)
    if dx <= 0.0 or dy <= 0.0:
        return 0.0
    r = num / math.sqrt(dx * dy)
    return r * r


def compute_ece_brier(probs: list[float], labels: list[float]) -> tuple[float, float]:
    n = len(probs)
    if n == 0:
        return 0.0, 0.0
    cprobs = [_clamp(float(p), 0.0, 1.0) for p in probs]
    brier = sum((p - y) ** 2 for p, y in zip(cprobs, labels)) / n
    bins: list[list[tuple[float, float]]] = [[] for _ in range(10)]
    for pc, y in zip(cprobs, labels):
        idx = min(9, int(pc * 10.0))
        bins[idx].append((pc, y))
    ece = 0.0
    for b in bins:
        if not b:
            continue
        mp = sum(x[0] for x in b) / len(b)
        my = sum(x[1] for x in b) / len(b)
        ece += (len(b) / n) * abs(mp - my)
    return ece, brier


def compute_auc(probs: list[float], labels: list[float]) -> float:
    pairs = sorted(zip(probs, labels), key=lambda t: t[0])
    n_pos = sum(1 for _, y in pairs if y >= 0.5)
    n_neg = len(pairs) - n_pos
    if n_pos == 0 or n_neg == 0:
        return 0.5
    u_sum = 0.0
    below_neg = 0
    i = 0
    n = len(pairs)
    while i < n:
        p = pairs[i][0]
        j = i
        g_pos = 0
        g_neg = 0
        while j < n and pairs[j][0] == p:
            if pairs[j][1] >= 0.5:
                g_pos += 1
            else:
                g_neg += 1
            j += 1
        u_sum += g_pos * (below_neg + 0.5 * g_neg)
        below_neg += g_neg
        i = j
    return u_sum / (n_pos * n_neg)


def _mean_logloss(probs: list[float], labels: list[float]) -> float:
    if not probs:
        return 0.0
    total = 0.0
    for p, y in zip(probs, labels):
        pc = _clamp(p, 1e-6, 1.0 - 1e-6)
        total += -(y * math.log(pc) + (1.0 - y) * math.log(1.0 - pc))
    return total / len(probs)


def fit_platt_newton(xs: list[float], ys: list[float], reg: float = 1e-4) -> tuple[float, float]:
    if not xs or len(set(ys)) < 2:
        return 1.0, 0.0
    a, b = 1.0, 0.0

    def obj(ca: float, cb: float) -> float:
        s = 0.0
        for x, y in zip(xs, ys):
            z = _clamp(ca * x + cb, -30.0, 30.0)
            if z >= 0.0:
                s += z + math.log1p(math.exp(-z)) - y * z
            else:
                s += math.log1p(math.exp(z)) - y * z
        return s + 0.5 * reg * ((ca - 1.0) ** 2 + cb ** 2)

    cur = obj(a, b)
    for _ in range(25):
        ga = reg * (a - 1.0)
        gb = reg * b
        haa = reg
        hab = 0.0
        hbb = reg
        for x, y in zip(xs, ys):
            p = _sigmoid(a * x + b)
            diff = p - y
            w = max(1e-9, p * (1.0 - p))
            ga += diff * x
            gb += diff
            haa += w * x * x
            hab += w * x
            hbb += w
        det = haa * hbb - hab * hab
        if abs(det) < 1e-18:
            break
        da = -(hbb * ga - hab * gb) / det
        db = -(-hab * ga + haa * gb) / det
        if max(abs(da), abs(db)) < 1e-9:
            break
        step = 1.0
        accepted = False
        for _ in range(20):
            na, nb = a + step * da, b + step * db
            nv = obj(na, nb)
            if nv <= cur + 1e-12:
                a, b, cur = na, nb, nv
                accepted = True
                break
            step *= 0.5
        if not accepted:
            break
    return a, b


def evaluate_health_side(
    v_list: list[list[float]],
    y_list: list[float],
    seeds_list: list[int] | None,
) -> dict[str, Any]:
    """Independent Evaluator Health v2 for one side (team or gremlin)."""
    raw_games = [[_clamp(float(v), 0.0, 1.0) for v in vr] for vr in v_list]
    n_games = len(raw_games)
    probs = [v for vr in raw_games for v in vr]
    labels = [y for vr, y in zip(raw_games, y_list) for _ in vr]
    has_vr = bool(probs)

    n_wins = sum(1 for y in y_list if y >= 0.5)
    n_losses = n_games - n_wins
    low_var = min(n_wins, n_losses) < 5

    ece, brier = compute_ece_brier(probs, labels)
    if has_vr:
        p_bar = sum(labels) / len(labels)
        unc = p_bar * (1.0 - p_bar)
        if unc <= 1e-12:
            bss_raw = 0.0
            llss_raw = 0.0
            ll_clim = 0.0
        else:
            pc = _clamp(p_bar, 1e-6, 1.0 - 1e-6)
            ll_clim = -(p_bar * math.log(pc) + (1.0 - p_bar) * math.log(1.0 - pc))
            ll_raw = _mean_logloss(probs, labels)
            bss_raw = 1.0 - brier / unc
            llss_raw = 1.0 - ll_raw / ll_clim if ll_clim > 1e-12 else 0.0
        auc = compute_auc(probs, labels)
    else:
        unc = 0.0
        ll_clim = 0.0
        bss_raw = 0.0
        llss_raw = 0.0
        auc = 0.5

    late_probs = [vr[-1] for vr in raw_games if vr]
    late_labels = [y for vr, y in zip(raw_games, y_list) if vr]
    auc_late = compute_auc(late_probs, late_labels) if late_probs else 0.5

    use_seeds = seeds_list is not None and len(seeds_list) == n_games
    order = sorted(
        range(n_games),
        key=lambda idx: ((int(seeds_list[idx]), idx) if use_seeds else (idx, idx)),  # type: ignore[index]
    )
    logits_games = [[_logit(v) for v in vr] for vr in raw_games]
    all_x = [x for i in order for x in logits_games[i]]
    all_y = [y_list[i] for i in order for _ in logits_games[i]]
    if all_x and len(set(all_y)) >= 2:
        platt_a, platt_b = fit_platt_newton(all_x, all_y, reg=1e-4)
    else:
        platt_a, platt_b = 1.0, 0.0

    # K-fold OOF Platt grouped by seed % k, falling back to stride-k over sorted order
    k = max(2, min(5, n_games)) if n_games >= 2 else 1
    oof_v: list[list[float]] = [list(vr) for vr in raw_games]
    if n_games >= 2 and k >= 2:
        if use_seeds and len({int(seeds_list[i]) % k for i in range(n_games)}) == k:  # type: ignore[index]
            fold_ids = [int(seeds_list[i]) % k for i in range(n_games)]  # type: ignore[index]
        else:
            fold_ids = [0] * n_games
            for rank, idx in enumerate(order):
                fold_ids[idx] = rank % k
        for fold in range(k):
            tr_games = [i for i in order if fold_ids[i] != fold and raw_games[i]]
            tx = [x for i in tr_games for x in logits_games[i]]
            ty = [y_list[i] for i in tr_games for _ in logits_games[i]]
            if len(tr_games) < 2 or not tx or len(set(ty)) < 2:
                continue
            fa, fb = fit_platt_newton(tx, ty, reg=1e-4)
            if fa < 0.35:
                continue
            for i in order:
                if fold_ids[i] == fold:
                    oof_v[i] = [_sigmoid(fa * x + fb) for x in logits_games[i]]

    oof_probs = [v for vr in oof_v for v in vr]
    if has_vr and unc > 1e-12:
        bs_oof = sum((p - y) ** 2 for p, y in zip(oof_probs, labels)) / len(oof_probs)
        ll_oof = _mean_logloss(oof_probs, labels)
        bss_oof = 1.0 - bs_oof / unc
        llss_oof = 1.0 - ll_oof / ll_clim if ll_clim > 1e-12 else 0.0
    else:
        bss_oof = 0.0
        llss_oof = 0.0

    if low_var or unc < 0.02:
        stale = (ece > 0.15) or (brier > 0.24)
    else:
        stale = (
            (ece > 0.15)
            or (brier > 0.24)
            or (auc < 0.65)
            or (platt_a < 0.35)
            or (bss_raw < -0.05)
            or (bss_raw < 0.05 and bss_oof < 0.10)
            or (llss_oof < 0.08)
            or (auc_late < 0.80)
        )

    return {
        "has_vr": has_vr,
        "ece": ece,
        "brier": brier,
        "unc": unc,
        "bss_raw": bss_raw,
        "llss_raw": llss_raw,
        "bss_oof": bss_oof,
        "llss_oof": llss_oof,
        "auc": auc,
        "auc_late": auc_late,
        "platt_a": platt_a,
        "platt_b": platt_b,
        "oof_v": oof_v,
        "low_var": low_var,
        "stale": stale,
    }


def compute_trace_metrics(
    traces: list[list[Any]], dilemma_dq_min: float
) -> dict[str, float]:
    if not traces:
        return {
            "triv": 0.0,
            "dilemma": 0.0,
            "lookahead_q": 0.0,
            "cushion": 0.0,
            "b_eff": 0.0,
        }
    n_all = 0
    n_triv = 0
    n_ge2 = 0
    n_dilemma = 0
    n_look = 0
    sum_look = 0.0
    n_cush = 0
    sum_beff = 0.0
    for t in traces:
        if len(t) != 7:
            raise ValueError(f"Expected 7-tuple trace, got len={len(t)}: {t!r}")
        if not all(is_finite_num(x) for x in t):
            raise ValueError(f"Non-finite or bool trace entry: {t!r}")
        q_best, q_2nd, q_alt, q_cas = float(t[0]), float(t[1]), float(t[2]), float(t[3])
        n_legal, h_pi, n_cushion = int(t[4]), float(t[5]), int(t[6])
        n_all += 1
        sum_beff += math.exp(max(0.0, h_pi))
        if n_legal <= 1 or (q_best - q_alt) < 0.01:
            n_triv += 1
        if n_legal >= 2:
            n_ge2 += 1
            if (q_best - q_alt) >= dilemma_dq_min and (q_best - q_2nd) <= 0.06:
                n_dilemma += 1
            if q_cas >= 0.0:
                n_look += 1
                sum_look += q_best - q_cas
            if n_cushion >= 2:
                n_cush += 1
    return {
        "triv": n_triv / n_all if n_all else 0.0,
        "dilemma": n_dilemma / n_ge2 if n_ge2 else 0.0,
        "lookahead_q": sum_look / n_look if n_look else 0.0,
        "cushion": n_cush / n_ge2 if n_ge2 else 0.0,
        "b_eff": sum_beff / n_all if n_all else 0.0,
    }


def compute_degeneracy_monitors(
    rows: list[dict[str, Any]],
    pooled_traces: list[list[Any]],
    is_1v3: bool,
    raw_surp: float,
) -> tuple[list[str], set[str], dict[str, float]]:
    fails: list[str] = []
    flags: set[str] = set()
    n_ge2 = 0
    n_qcas_valid = 0
    n_qcas_gt_trace = 0
    n_collapse = 0
    for t in pooled_traces:
        if len(t) != 7:
            continue
        qb, qc, nl, h_pi = float(t[0]), float(t[3]), int(t[4]), float(t[5])
        if nl >= 2:
            n_ge2 += 1
            if qc >= 0.0:
                n_qcas_valid += 1
                if qc > qb + 1e-4:
                    n_qcas_gt_trace += 1
            if h_pi < 0.05:
                n_collapse += 1

    qcas_drop = (n_ge2 - n_qcas_valid) / n_ge2 if n_ge2 > 0 else 0.0
    collapse_rate = n_collapse / n_ge2 if n_ge2 > 0 else 0.0
    if n_ge2 > 0:
        if qcas_drop > 0.25:
            fails.append("qcas_drop")
            flags.add("qcas_drop")
        elif qcas_drop > 0.15:
            flags.add("qcas_drop_warn")
        if collapse_rate > 0.50:
            fails.append("action_collapse")
            flags.add("action_collapse")
        elif collapse_rate > 0.35:
            flags.add("action_collapse_warn")

    n_qcas_gt_row = sum(int(r.get("n_qcas_gt_qbest", 0)) for r in rows)
    n_qcas_gt = max(n_qcas_gt_trace, n_qcas_gt_row)
    qcas_gt_rate = n_qcas_gt / n_qcas_valid if n_qcas_valid > 0 else 0.0
    if n_qcas_valid > 0 and qcas_gt_rate > 0.02:
        fails.append("qcas_gt_qbest")
        flags.add("qcas_gt_qbest")

    if is_1v3:
        n_fpu = sum(int(r.get("n_team_cas_fpu", 0)) + int(r.get("n_grem_cas_fpu", 0)) for r in rows)
        n_shortcut = sum(
            int(r.get("n_team_tactical_steps", 0)) + int(r.get("n_grem_tactical_steps", 0))
            for r in rows
        )
    else:
        n_fpu = sum(int(r.get("n_cas_fpu_fallback", 0)) for r in rows)
        n_shortcut = sum(
            int(r.get("n_forced_win_steps", 0)) + int(r.get("n_expectimax_steps", 0))
            for r in rows
        )

    if n_qcas_valid > 0 and (n_fpu > n_qcas_valid or n_qcas_gt_row > n_qcas_valid):
        fails.append("counter_mismatch")
        flags.add("counter_mismatch")

    fpu_rate = n_fpu / n_qcas_valid if n_qcas_valid > 0 else 0.0
    if n_qcas_valid > 0:
        if fpu_rate > 0.75:
            fails.append("fpu_fallback")
            flags.add("fpu_fallback")
        elif fpu_rate > 0.50:
            flags.add("fpu_fallback_warn")

    denom_sc = len(pooled_traces) + n_shortcut
    shortcut_rate = n_shortcut / denom_sc if denom_sc > 0 else 0.0
    if denom_sc > 0 and shortcut_rate > 0.40:
        flags.add("high_shortcut_rate")

    if raw_surp > 0.28:
        flags.add("whiplash_surp")

    stats = {
        "qcas_drop": qcas_drop,
        "collapse_rate": collapse_rate,
        "qcas_gt_rate": qcas_gt_rate,
        "fpu_rate": fpu_rate,
        "shortcut_rate": shortcut_rate,
    }
    return fails, flags, stats


def compute_drama(
    vr_list: list[list[float]], labels: list[float], is_1v3: bool
) -> dict[str, float]:
    susp_games: list[float] = []
    surp_games: list[float] = []
    win_cb: list[float] = []
    loss_cb: list[float] = []
    z_all: list[float] = []
    z_loss: list[float] = []
    lead_flips: list[float] = []
    ambush_hits = 0
    n_valid = 0

    for vr_in, y in zip(vr_list, labels):
        vr = [_clamp(float(v), 0.0, 1.0) for v in vr_in]
        r_len = len(vr)
        if r_len == 0:
            continue
        n_valid += 1
        w_sum = 0.0
        s_sum = 0.0
        for r, v in enumerate(vr):
            w = (r + 1) / r_len
            w_sum += w
            s_sum += w * (4.0 * v * (1.0 - v))
        susp_games.append(s_sum / w_sum)

        v_full = vr + [float(y)]
        surp_games.append(
            sum(abs(v_full[r] - v_full[r - 1]) for r in range(1, r_len + 1)) / r_len
        )

        if y == 1.0:
            win_cb.append(max(0.0, 0.5 - min(vr)))
        else:
            loss_cb.append(max(0.0, max(vr) - 0.5))

        if r_len <= 1:
            z_i = 0.0
        else:
            lock = 0
            for r in range(r_len - 2, -1, -1):
                v = vr[r]
                if v <= 0.05 or v >= 0.95:
                    lock += 1
                else:
                    break
            z_i = lock / (r_len - 1)
        z_all.append(z_i)
        if y == 0.0:
            z_loss.append(z_i)

        if is_1v3:
            state = 0
            flips = 0
            for v in v_full:
                if v >= 0.55:
                    if state == -1:
                        flips += 1
                    state = 1
                elif v <= 0.45:
                    if state == 1:
                        flips += 1
                    state = -1
            lead_flips.append(float(flips))
            if vr[-1] >= 0.65 and y == 0.0:
                ambush_hits += 1

    susp = sum(susp_games) / len(susp_games) if susp_games else 0.0
    surp = sum(surp_games) / len(surp_games) if surp_games else 0.0
    d_t = sum(win_cb) / len(win_cb) if win_cb else 0.0
    d_g = sum(loss_cb) / len(loss_cb) if loss_cb else 0.0
    comeback = (2.0 * d_t * d_g) / (d_t + d_g + 1e-6) if is_1v3 else d_t
    out = {
        "susp": susp,
        "surp": surp,
        "comeback": comeback,
        "zombie": sum(z_all) / len(z_all) if z_all else 0.0,
        "zombie_loss": sum(z_loss) / len(z_loss) if z_loss else 0.0,
    }
    if is_1v3:
        out["lead_chg"] = sum(lead_flips) / len(lead_flips) if lead_flips else 0.0
        out["ambush"] = ambush_hits / n_valid if n_valid else 0.0
    return out


def compute_loss_entropy(
    master_rows: list[dict[str, Any]],
    mix_rows: list[dict[str, Any]] | None,
    mode: str,
    cfg: dict[str, Any],
) -> float | None:
    pooled = list(master_rows) + (list(mix_rows) if mix_rows else [])
    counts: dict[str, int] = {}
    for r in pooled:
        if bool(r["won"]):
            continue
        cat = str(r.get("loss_category", "NONE"))
        if cat == "NONE":
            continue
        norm = "BASE_CLOCK" if cat in BASE_CLOCK_LOSSES else cat
        counts[norm] = counts.get(norm, 0) + 1
    total_losses = sum(counts.values())
    if mode.startswith("coop"):
        c_modes = 1
        if cfg.get("max_blocked_meltdown") not in (None, -1):
            c_modes += 1
        if cfg.get("zone_blocked_lockout") is True:
            c_modes += 1
        non_base_seen = {k for k in counts if k != "BASE_CLOCK"}
        c_modes = max(c_modes, (1 if "BASE_CLOCK" in counts else 0) + len(non_base_seen))
        if c_modes < 2 or total_losses == 0:
            return None
        return _norm_entropy(list(counts.values()), c_modes)
    if total_losses == 0:
        return None
    n_cats = max(2, len(counts))
    return _norm_entropy(list(counts.values()), n_cats)


def compute_stage2_pillars(mode: str, m: dict[str, Any]) -> tuple[list[float], float]:
    sk = m["skill"]
    ag = m["agency"]
    dr = m["drama"]
    pa = m["pacing"]
    va = m["variety"]
    w_master = sk["w_master"]
    susp_norm = dr["susp"] / max(0.10, 4.0 * w_master * (1.0 - w_master))
    loss_h = va["loss_h"]
    z3 = geom_mean([va["spot_h"], va["tool_h"]] + ([loss_h] if loss_h is not None else []))
    if mode == "1v3_gremlin":
        z1 = geom_mean(
            [
                band_norm(ag["dilemma_t"], 0.20, 0.45),
                band_norm(ag["dilemma_g"], 0.25, 0.55),
                band_norm(ag["lookahead_q"], 0.030, 0.100),
            ]
        )
        z2 = geom_mean(
            [
                band_norm(susp_norm, 0.50, 0.78),
                band_norm(dr["comeback"], 0.07, 0.16),
                band_norm(pa["nail"], 0.50, 0.80),
            ]
        )
        z4 = clamp01(1.0 - abs(w_master - 0.50) / 0.15)
        z5 = lower_norm(min(sk["d_team"], sk["d_grem"]), 0.15, 0.30)
    else:
        if mode == "coop_std":
            dil, lk, rfam = (0.15, 0.40), (0.015, 0.060), (0.65, 0.90)
        elif mode == "coop_hard":
            dil, lk, rfam = (0.20, 0.45), (0.025, 0.090), (0.45, 0.80)
        else:
            raise ValueError(f"Unknown mode: {mode}")
        z1 = geom_mean([band_norm(ag["dilemma_t"], *dil), band_norm(ag["lookahead_q"], *lk)])
        cb_norm = dr["comeback"] / max(0.01, 0.1931 * (1.0 - w_master) / max(w_master, 0.05))
        z2 = geom_mean(
            [
                band_norm(susp_norm, 0.50, 0.78),
                band_norm(cb_norm, 0.35, 0.70),
                band_norm(pa["nail"], 0.55, 0.85),
            ]
        )
        z4 = band_norm(sk["r_fam"], *rfam)
        z5 = lower_norm(w_master - sk["w_child"], 0.12, 0.40)
    pillars = [clamp01(z) for z in (z1, z2, z3, z4, z5)]
    regrets = [1.0 - z for z in pillars]
    return pillars, max(regrets) + 0.05 * sum(regrets)


def compute_expected_gates(
    mode: str,
    metrics: dict[str, Any],
    stale_net: bool,
    degen_fails: list[str],
    ladder_wrs: list[float],
    n_losses: int,
    min_sub_n: int,
) -> tuple[bool, list[str]]:
    failed: list[str] = []
    if stale_net:
        failed.append("stale_net")
    sk = metrics["skill"]
    fa = metrics["fairness"]
    ag = metrics["agency"]
    dr = metrics["drama"]
    pa = metrics["pacing"]
    va = metrics["variety"]

    if mode == "coop_std":
        if not (0.55 <= sk["w_mix"] <= 0.75):
            failed.append("w_mix")
        if not (0.80 <= sk["w_master"] <= 0.95):
            failed.append("w_master")
        if any(ladder_wrs[i + 1] - ladder_wrs[i] < -0.02 for i in range(len(ladder_wrs) - 1)):
            failed.append("monotonicity")
        if "w_child" in sk and (sk["w_master"] - sk["w_child"]) < 0.12:
            failed.append("skill_gap")
        if fa["unwin"] > 0.03:
            failed.append("unwin")
        if fa["r2_setup"] > 0.12:
            failed.append("r2_setup")
        if ag["triv"] > 0.40:
            failed.append("triv")
        if not (1.8 <= ag["b_eff"] <= 4.0):
            failed.append("b_eff")
        if n_losses >= 5 and dr["zombie_loss"] > 0.25:
            failed.append("zombie_loss")
        if pa["cv_r"] > 0.22:
            failed.append("cv_r")
        if pa["wipe"] > 0.05:
            failed.append("wipe")
        if va["dead_helper"] > 0.35:
            failed.append("dead_helper")
        if not (0.65 <= sk["r_fam"] <= 0.90):
            failed.append("r_fam")
        if va["dead_tools"] != 0:
            failed.append("dead_tools")
    elif mode == "coop_hard":
        if not (0.60 <= sk["w_master"] <= 0.80):
            failed.append("w_master")
        if any(ladder_wrs[i + 1] - ladder_wrs[i] < -0.02 for i in range(len(ladder_wrs) - 1)):
            failed.append("monotonicity")
        if "w_child" in sk and (sk["w_master"] - sk["w_child"]) < 0.12:
            failed.append("skill_gap")
        if fa["unwin"] > 0.08:
            failed.append("unwin")
        if fa["r2_setup"] > 0.15:
            failed.append("r2_setup")
        if ag["triv"] > 0.30:
            failed.append("triv")
        if not (1.8 <= ag["b_eff"] <= 4.0):
            failed.append("b_eff")
        if dr["zombie"] > 0.20:
            failed.append("zombie")
        if pa["cv_r"] > 0.22:
            failed.append("cv_r")
        if pa["wipe"] > 0.05:
            failed.append("wipe")
        if va["dead_helper"] > 0.35:
            failed.append("dead_helper")
        if not (0.45 <= sk["r_fam"] <= 0.80):
            failed.append("r_fam")
        if va["dead_tools"] != 0:
            failed.append("dead_tools")
    elif mode == "1v3_gremlin":
        if abs(sk["w_master"] - 0.50) > 0.08:
            failed.append("b_1v3")
        if sk["d_team"] < 0.15:
            failed.append("d_team")
        if sk["d_grem"] < 0.15:
            failed.append("d_grem")
        if sk["asym_agency"] < 0.45:
            failed.append("asym_agency")
        if fa["ambush"] > 0.08:
            failed.append("ambush")
        if fa["r2_setup"] > 0.10:
            failed.append("r2_setup")
        if fa["sigma_0"] > 0.10:
            failed.append("sigma_0")
        if ag["triv"] > 0.25:
            failed.append("triv")
        if not (1.8 <= ag["b_eff"] <= 3.8):
            failed.append("b_eff")
        if dr["zombie"] > 0.18:
            failed.append("zombie")
        if pa["cv_r"] > 0.25:
            failed.append("cv_r")
        if pa["wipe"] > 0.08:
            failed.append("wipe")
        if va["dead_helper"] > 0.35:
            failed.append("dead_helper")
        sub_cap = max(0.12, 1.8 * math.sqrt(0.5 / max(1, min_sub_n)))
        if va["subset_gap"] > sub_cap:
            failed.append("subset_gap")
        if va["dead_tools"] != 0:
            failed.append("dead_tools")
    else:
        raise ValueError(f"Unknown mode: {mode}")

    for df in degen_fails:
        if df not in failed:
            failed.append(df)
    return len(failed) == 0, failed


def check_summary_vs_rows(raw: dict[str, Any], is_1v3: bool, is_oracle: bool = False) -> list[str]:
    diffs: list[str] = []
    rows = raw["rows"]
    n = len(rows)
    if is_oracle:
        solved = sum(1 for r in rows if bool(r["solved"]))
        rate = solved / n if n else 0.0
        if raw.get("games") != n or not is_strict_int(raw.get("games")):
            diffs.append(f"oracle.games={raw.get('games')!r} != len(rows)={n}")
        if "proven_winnable" in raw and (
            not is_strict_int(raw["proven_winnable"]) or raw["proven_winnable"] != solved
        ):
            diffs.append(f"oracle.proven_winnable={raw.get('proven_winnable')!r} != solved={solved}")
        wr = raw.get("winnable_rate")
        if not is_finite_num(wr) or abs(float(wr) - rate) > 1e-4:
            diffs.append(f"oracle.winnable_rate={wr!r} != rows={rate:.6f}")
        return diffs
    wins = sum(1 for r in rows if bool(r["won"]))
    losses = n - wins
    rate = wins / n if n else 0.0
    if is_1v3:
        if not is_strict_int(raw.get("games")) or raw.get("games") != n:
            diffs.append(f"master.games={raw.get('games')!r} != {n}")
        if not is_strict_int(raw.get("team_wins")) or raw.get("team_wins") != wins:
            diffs.append(f"master.team_wins={raw.get('team_wins')!r} != {wins}")
        if not is_strict_int(raw.get("gremlin_wins")) or raw.get("gremlin_wins") != losses:
            diffs.append(f"master.gremlin_wins={raw.get('gremlin_wins')!r} != {losses}")
        twr = raw.get("team_win_rate")
        if not is_finite_num(twr) or abs(float(twr) - rate) > 1e-4:
            diffs.append(f"master.team_win_rate={twr!r} != rows={rate:.6f}")
    else:
        sc = raw.get("scorecard", {})
        if not is_strict_int(sc.get("games")) or sc.get("games") != n:
            diffs.append(f"scorecard.games={sc.get('games')!r} != {n}")
        if not is_strict_int(sc.get("wins")) or sc.get("wins") != wins:
            diffs.append(f"scorecard.wins={sc.get('wins')!r} != {wins}")
        if not is_strict_int(sc.get("losses")) or sc.get("losses") != losses:
            diffs.append(f"scorecard.losses={sc.get('losses')!r} != {losses}")
        swr = sc.get("win_rate")
        if not is_finite_num(swr) or abs(float(swr) - rate) > 1e-4:
            diffs.append(f"scorecard.win_rate={swr!r} != rows={rate:.6f}")
    return diffs


def check_companion_integrity(
    comp_name: str,
    comp_raw: dict[str, Any],
    master_sorted_seeds: list[int],
    cfg_key: str,
    master_cfg: dict[str, Any],
) -> list[str]:
    diffs: list[str] = []
    crows = comp_raw.get("rows", [])
    cseeds = [int(r["seed"]) for r in crows]
    if len(set(cseeds)) != len(cseeds):
        diffs.append(f"{comp_name}: duplicate seeds (len={len(cseeds)} unique={len(set(cseeds))})")
    if sorted(cseeds) != master_sorted_seeds:
        diffs.append(
            f"{comp_name}: seed set mismatch (len={len(cseeds)} vs master={len(master_sorted_seeds)})"
        )
    if cfg_key in comp_raw and comp_raw[cfg_key] != master_cfg:
        cd = first_diff(comp_raw[cfg_key], master_cfg, f"{comp_name}.{cfg_key}")
        diffs.append(f"{comp_name}: {cfg_key} mismatch ({cd})")
    return diffs


def _check_model_on_disk(
    issues: list[str],
    label: str,
    doc: dict[str, Any],
    paths: Paths | None,
    entry_id: str,
    is_1v3: bool,
) -> None:
    mp = doc.get("model_path")
    msha = doc.get("model_sha256")
    if not isinstance(mp, str) or not mp.strip():
        issues.append(f"{label}.model_path missing/empty: {mp!r}")
    else:
        p = pathlib.Path(mp)
        if not p.is_absolute():
            p = REPO_ROOT / p
        if not p.is_file():
            issues.append(f"{label}.model_path missing on disk: {p}")
        elif not is_sha256_hex(msha):
            issues.append(f"{label}.model_sha256 invalid: {msha!r}")
        else:
            actual_sha = file_sha256(p)
            if msha != actual_sha:
                issues.append(f"{label}.model_sha256={msha[:12]}!=disk({p.name})={actual_sha[:12]}")
    if paths is not None and is_sha256_hex(msha):
        if entry_id.startswith("wave10_coop") and not is_1v3:
            exp_sha = file_sha256(paths.coop_model)
            if msha != exp_sha:
                issues.append(f"{label}.model_sha256={msha[:12]}!=wave10_coop={exp_sha[:12]}")
        elif entry_id.startswith("wave10_grem") and is_1v3:
            exp_sha = file_sha256(paths.grem_model)
            if msha != exp_sha:
                issues.append(f"{label}.model_sha256={msha[:12]}!=wave10_grem={exp_sha[:12]}")


def check_provenance(
    mode: str,
    master_raw: dict[str, Any],
    companions: dict[str, dict[str, Any]],
    min_sims: int = 100,
    paths: Paths | None = None,
    entry_id: str = "",
) -> list[str]:
    issues: list[str] = []
    if mode == "1v3_gremlin":
        m_cfg = master_raw.get("config_json")
        m_ss = master_raw.get("seed_start")
        m_sha = master_raw.get("model_sha256")
        if master_raw.get("team_policy") != "az":
            issues.append(f"master_master.team_policy={master_raw.get('team_policy')!r}!='az'")
        if master_raw.get("grem_policy") != "az":
            issues.append(f"master_master.grem_policy={master_raw.get('grem_policy')!r}!='az'")
        if not is_strict_int(master_raw.get("team_sims")) or master_raw["team_sims"] < min_sims:
            issues.append(f"master_master.team_sims={master_raw.get('team_sims')!r} < {min_sims}")
        if not is_strict_int(master_raw.get("grem_sims")) or master_raw["grem_sims"] < min_sims:
            issues.append(f"master_master.grem_sims={master_raw.get('grem_sims')!r} < {min_sims}")
        if master_raw.get("trace_metrics") is not True:
            issues.append(f"master_master.trace_metrics={master_raw.get('trace_metrics')!r}!=True")
        if not is_sha256_hex(m_sha):
            issues.append(f"master_master.model_sha256 invalid: {m_sha!r}")
        _check_model_on_disk(issues, "master_master", master_raw, paths, entry_id, is_1v3=True)
        expected_comp = {
            "child_child.json": ("heur", "heur", False, False, False),
            "child_master.json": ("heur", "az", True, False, True),
            "master_child.json": ("az", "heur", True, True, False),
            "mix_master.json": ("mixed", "az", True, True, True),
        }
        for cname, (tp, gp, need_sha, chk_ts, chk_gs) in expected_comp.items():
            c = companions.get(cname)
            if c is None:
                issues.append(f"missing {cname}")
                continue
            if c.get("team_policy") != tp:
                issues.append(f"{cname}.team_policy={c.get('team_policy')!r}!={tp!r}")
            if c.get("grem_policy") != gp:
                issues.append(f"{cname}.grem_policy={c.get('grem_policy')!r}!={gp!r}")
            if c.get("config_json") != m_cfg:
                issues.append(f"{cname}.config_json mismatch")
            if c.get("seed_start") != m_ss:
                issues.append(f"{cname}.seed_start={c.get('seed_start')!r}!={m_ss!r}")
            if chk_ts and (not is_strict_int(c.get("team_sims")) or c["team_sims"] < min_sims):
                issues.append(f"{cname}.team_sims={c.get('team_sims')!r} < {min_sims}")
            if chk_gs and (not is_strict_int(c.get("grem_sims")) or c["grem_sims"] < min_sims):
                issues.append(f"{cname}.grem_sims={c.get('grem_sims')!r} < {min_sims}")
            if need_sha:
                if not is_sha256_hex(c.get("model_sha256")) or c.get("model_sha256") != m_sha:
                    issues.append(f"{cname}.model_sha256={c.get('model_sha256')!r}!=master")
                _check_model_on_disk(issues, cname, c, paths, entry_id, is_1v3=True)
    else:
        m_cfg = master_raw.get("ruleset_config")
        m_ss = master_raw.get("seed_start")
        m_se = master_raw.get("seed_end")
        m_sha = master_raw.get("model_sha256")
        m_sims = master_raw.get("sims")
        if master_raw.get("policy") != "master":
            issues.append(f"master.policy={master_raw.get('policy')!r}!='master'")
        if not is_strict_int(m_sims) or m_sims < min_sims:
            issues.append(f"master.sims={m_sims!r} < {min_sims}")
        if master_raw.get("expectimax") is not True:
            issues.append(f"master.expectimax={master_raw.get('expectimax')!r}!=True")
        if master_raw.get("spare_tiebreak") is not True:
            issues.append(f"master.spare_tiebreak={master_raw.get('spare_tiebreak')!r}!=True")
        if master_raw.get("trace_metrics") is not True:
            issues.append(f"master.trace_metrics={master_raw.get('trace_metrics')!r}!=True")
        if not is_sha256_hex(m_sha):
            issues.append(f"master.model_sha256 invalid: {m_sha!r}")
        _check_model_on_disk(issues, "master", master_raw, paths, entry_id, is_1v3=False)

        mix = companions.get("mix.json")
        if mix is None:
            issues.append("missing mix.json")
        else:
            if mix.get("policy") != "mixed":
                issues.append(f"mix.policy={mix.get('policy')!r}!='mixed'")
            if not is_strict_int(mix.get("sims")) or mix["sims"] < min_sims:
                issues.append(f"mix.sims={mix.get('sims')!r} < {min_sims}")
            if mix.get("expectimax") is not False:
                issues.append(f"mix.expectimax={mix.get('expectimax')!r}!=False")
            if mix.get("spare_tiebreak") is not False:
                issues.append(f"mix.spare_tiebreak={mix.get('spare_tiebreak')!r}!=False")
            if not is_sha256_hex(mix.get("model_sha256")) or mix.get("model_sha256") != m_sha:
                issues.append(f"mix.model_sha256={mix.get('model_sha256')!r}!=master")
            _check_model_on_disk(issues, "mix", mix, paths, entry_id, is_1v3=False)
            if mix.get("ruleset_config") != m_cfg:
                issues.append("mix.ruleset_config mismatch")
            if mix.get("seed_start") != m_ss or mix.get("seed_end") != m_se:
                issues.append("mix seed range mismatch")

        for cname, exp_pol in (("child.json", "casual"), ("random.json", "random")):
            c = companions.get(cname)
            if c is None:
                issues.append(f"missing {cname}")
                continue
            if c.get("policy") != exp_pol:
                issues.append(f"{cname}.policy={c.get('policy')!r}!={exp_pol!r}")
            if c.get("ruleset_config") != m_cfg:
                issues.append(f"{cname}.ruleset_config mismatch")
            if c.get("seed_start") != m_ss or c.get("seed_end") != m_se:
                issues.append(f"{cname} seed range mismatch")

        orac = companions.get("oracle.json")
        if orac is None:
            issues.append("missing oracle.json")
        else:
            if orac.get("ruleset_config") != m_cfg:
                issues.append("oracle.ruleset_config mismatch")
            if orac.get("seed_start") != m_ss or orac.get("seed_end") != m_se:
                issues.append("oracle seed range mismatch")
    return issues


def _cmp_scalar(diffs: list[str], label: str, ev: Any, gv: Any) -> None:
    if isinstance(ev, bool) or ev is None or isinstance(ev, int):
        if type(gv) is not type(ev) or gv != ev:
            diffs.append(f"{label} raw={ev!r} L={gv!r}")
    else:
        if not is_finite_num(ev) or not is_finite_num(gv):
            diffs.append(f"{label} non-finite raw={ev!r} L={gv!r}")
        elif abs(float(gv) - float(ev)) > TOL:
            diffs.append(f"{label} raw={ev:.8f} L={gv} (diff={abs(float(gv) - float(ev)):.8f})")


def recompute_full_scorecard(
    run_dir: pathlib.Path,
    entry: dict[str, Any],
    min_sims: int = 100,
    paths: Paths | None = None,
    entry_id: str | None = None,
    support_manifest_override: pathlib.Path | None = None,
) -> tuple[dict[str, Any], list[str]]:
    """Independently recompute v3.1 Stage 1 + Stage 2, health v2, degeneracy, provenance."""
    mode = entry["mode"]
    eid = entry_id if entry_id is not None else str(entry.get("id", ""))
    is_1v3 = mode == "1v3_gremlin"
    cfg_key = "config_json" if is_1v3 else "ruleset_config"
    master_path = run_dir / ("master_master.json" if is_1v3 else "master.json")
    raw = load_json(master_path)
    rows = raw["rows"]
    n = len(rows)
    seeds = [int(r["seed"]) for r in rows]
    sorted_seeds = sorted(seeds)
    labels = [1.0 if bool(r["won"]) else 0.0 for r in rows]
    w_master = sum(labels) / n
    n_losses = sum(1 for y in labels if y == 0.0)
    cfg = raw.get(cfg_key, {})

    diffs: list[str] = []
    if len(set(seeds)) != n:
        diffs.append(f"master duplicate seeds len={n} unique={len(set(seeds))}")
    if not is_strict_int(entry.get("n_seeds")) or entry.get("n_seeds") != n or n < 1:
        diffs.append(f"n_seeds raw={n} L={entry.get('n_seeds')!r}")
    diffs.extend(check_summary_vs_rows(raw, is_1v3=is_1v3, is_oracle=False))

    # Evaluator Health v2 (+ S6 missing_vr_traces fails closed + auc_late/llss_oof visibility)
    t_vr = [[_clamp(float(v), 0.0, 1.0) for v in r.get("v_r", [])] for r in rows]
    h_t = evaluate_health_side(t_vr, labels, seeds)
    missing_vr = False
    if is_1v3:
        g_vr = [[_clamp(float(v), 0.0, 1.0) for v in r.get("v_r_grem", [])] for r in rows]
        g_labels = [1.0 - y for y in labels]
        h_g = evaluate_health_side(g_vr, g_labels, seeds)
        ece_max = max(h_t["ece"], h_g["ece"])
        brier_max = max(h_t["brier"], h_g["brier"])
        missing_vr = (n > 0) and (not h_t["has_vr"] or not h_g["has_vr"])
        stale_net = bool(h_t["stale"] or h_g["stale"] or missing_vr)
        low_var = bool(h_t["low_var"] or h_g["low_var"])
        has_vr = bool(h_t["has_vr"] or h_g["has_vr"])
        platt_applied = (not stale_net) and (ece_max > 0.04)
        net_health = {
            "ece_t": round(h_t["ece"], 6),
            "ece_g": round(h_g["ece"], 6),
            "brier_t": round(h_t["brier"], 6),
            "brier_g": round(h_g["brier"], 6),
            "brier": round(brier_max, 6),
            "bss": round(min(h_t["bss_raw"], h_g["bss_raw"]), 6),
            "auc": round(min(h_t["auc"], h_g["auc"]), 6),
            "auc_late": round(min(h_t["auc_late"], h_g["auc_late"]), 6),
            "llss_oof": round(min(h_t["llss_oof"], h_g["llss_oof"]), 6),
            "platt_a": round(min(h_t["platt_a"], h_g["platt_a"]), 6),
            "platt_applied": platt_applied,
        }
    else:
        ece_max = h_t["ece"]
        missing_vr = (n > 0) and (not h_t["has_vr"])
        stale_net = bool(h_t["stale"] or missing_vr)
        low_var = bool(h_t["low_var"])
        has_vr = bool(h_t["has_vr"])
        platt_applied = (not stale_net) and (ece_max > 0.04)
        net_health = {
            "ece": round(h_t["ece"], 6),
            "brier": round(h_t["brier"], 6),
            "bss": round(h_t["bss_raw"], 6),
            "auc": round(h_t["auc"], 6),
            "auc_late": round(h_t["auc_late"], 6),
            "llss_oof": round(h_t["llss_oof"], 6),
            "platt_a": round(h_t["platt_a"], 6),
            "platt_applied": platt_applied,
        }

    vr_for_drama = h_t["oof_v"] if platt_applied else t_vr

    # Agency (strictly unscaled step traces)
    dq_min = 0.03 if mode == "coop_std" else 0.04
    if is_1v3:
        team_traces = [t for r in rows for t in r.get("team_traces", [])]
        grem_traces = [t for r in rows for t in r.get("grem_traces", [])]
        pooled_traces = team_traces + grem_traces
        tm = compute_trace_metrics(team_traces, dq_min)
        gm = compute_trace_metrics(grem_traces, dq_min)
        pm = compute_trace_metrics(pooled_traces, dq_min)
        agency = {
            "dilemma_t": tm["dilemma"],
            "dilemma_g": gm["dilemma"],
            "triv": pm["triv"],
            "lookahead_q": pm["lookahead_q"],
            "b_eff": pm["b_eff"],
            "cushion": tm["cushion"],
        }
    else:
        pooled_traces = [t for r in rows for t in r.get("step_traces", [])]
        sm = compute_trace_metrics(pooled_traces, dq_min)
        agency = {
            "dilemma_t": sm["dilemma"],
            "triv": sm["triv"],
            "lookahead_q": sm["lookahead_q"],
            "b_eff": sm["b_eff"],
            "cushion": sm["cushion"],
        }

    # Drama (zombie_loss MUST be present in ALL 3 modes)
    dr_raw = compute_drama(t_vr, labels, is_1v3=is_1v3)
    dr_full = compute_drama(vr_for_drama, labels, is_1v3=is_1v3)
    if is_1v3:
        drama = {k: dr_full[k] for k in ("susp", "surp", "comeback", "zombie", "zombie_loss", "lead_chg")}
    else:
        drama = {k: dr_full[k] for k in ("susp", "surp", "comeback", "zombie", "zombie_loss")}

    # Degeneracy monitors
    degen_fails, degen_flags, _ = compute_degeneracy_monitors(
        rows, pooled_traces, is_1v3=is_1v3, raw_surp=dr_raw["surp"]
    )

    # Skill, Fairness, Companion Integrity & Provenance
    r2_setup = _pearson_r2([float(r["layout_score"]) for r in rows], labels)
    v0_vals = [vr[0] for vr in vr_for_drama if vr]
    mix_rows: list[dict[str, Any]] | None = None
    ladder_wrs: list[float] = []
    min_sub_n = n
    companions: dict[str, dict[str, Any]] = {}

    if is_1v3:
        for cname in ("child_master.json", "child_child.json", "mix_master.json", "master_child.json"):
            craw = load_json(run_dir / cname)
            companions[cname] = craw
            diffs.extend(check_companion_integrity(cname, craw, sorted_seeds, cfg_key, cfg))
            diffs.extend(
                [f"{cname}: {d}" for d in check_summary_vs_rows(craw, is_1v3=True, is_oracle=False)]
            )
        diffs.extend(check_provenance(mode, raw, companions, min_sims=min_sims, paths=paths, entry_id=eid))
        cm_rows = companions["child_master.json"]["rows"]
        cc_rows = companions["child_child.json"]["rows"]
        mix_rows = companions["mix_master.json"]["rows"]
        mc_rows = companions["master_child.json"]["rows"]
        w_child = sum(1 for r in cm_rows if bool(r["won"])) / len(cm_rows)
        w_child_sym = sum(1 for r in cc_rows if bool(r["won"])) / len(cc_rows)
        w_mix = sum(1 for r in mix_rows if bool(r["won"])) / len(mix_rows)
        w_master_vs_child = sum(1 for r in mc_rows if bool(r["won"])) / len(mc_rows)
        r_fam = w_mix / (w_master + 1e-6)
        d_team = w_master - w_child
        d_grem = w_master_vs_child - w_master
        asym_agency = min(max(0.0, d_team), max(0.0, d_grem)) / (max(d_team, d_grem, 0.0) + 1e-6)
        skill = {
            "w_child": w_child,
            "w_child_sym": w_child_sym,
            "w_mix": w_mix,
            "w_master": w_master,
            "r_fam": r_fam,
            "d_team": d_team,
            "d_grem": d_grem,
            "asym_agency": asym_agency,
        }
        sub_v0: dict[int, list[float]] = {}
        for r, vr in zip(rows, vr_for_drama):
            gh = int(r["gremlin_helper"])
            if vr and 0 <= gh <= 4:
                sub_v0.setdefault(gh, []).append(vr[0])
        ss = 0.0
        cnt = 0
        for vals in sub_v0.values():
            mu = sum(vals) / len(vals)
            ss += sum((v - mu) ** 2 for v in vals)
            cnt += len(vals)
        sigma_0 = math.sqrt(ss / cnt) if cnt else 0.0
        fairness = {"r2_setup": r2_setup, "sigma_0": sigma_0, "ambush": dr_full["ambush"]}
        ladder_wrs = [w_child, w_mix, w_master]
    else:
        for cname in ("random.json", "child.json", "mix.json", "oracle.json"):
            craw = load_json(run_dir / cname)
            companions[cname] = craw
            diffs.extend(check_companion_integrity(cname, craw, sorted_seeds, cfg_key, cfg))
            if cname != "oracle.json":
                diffs.extend(
                    [f"{cname}: {d}" for d in check_summary_vs_rows(craw, is_1v3=False, is_oracle=False)]
                )
        diffs.extend(check_summary_vs_rows(companions["oracle.json"], is_1v3=False, is_oracle=True))
        diffs.extend(check_provenance(mode, raw, companions, min_sims=min_sims, paths=paths, entry_id=eid))
        rand_rows = companions["random.json"]["rows"]
        child_rows = companions["child.json"]["rows"]
        mix_rows = companions["mix.json"]["rows"]
        orows = companions["oracle.json"]["rows"]
        w_rand = sum(1 for r in rand_rows if bool(r["won"])) / len(rand_rows)
        w_child = sum(1 for r in child_rows if bool(r["won"])) / len(child_rows)
        w_mix = sum(1 for r in mix_rows if bool(r["won"])) / len(mix_rows)
        w_oracle = sum(1 for r in orows if bool(r["solved"])) / len(orows)
        r_fam = w_mix / (w_master + 1e-6)
        skill = {
            "w_rand": w_rand,
            "w_child": w_child,
            "w_mix": w_mix,
            "w_master": w_master,
            "w_oracle": w_oracle,
            "r_fam": r_fam,
        }
        fairness = {
            "unwin": 1.0 - w_oracle,
            "luck_tax": w_oracle - w_master,
            "r2_setup": r2_setup,
            "sigma_0": _pop_sd(v0_vals),
        }
        ladder_wrs = [w_rand, w_child, w_mix, w_master, w_oracle]

    # Pacing
    rounds = [float(r["rounds_played"]) for r in rows]
    mu_r = sum(rounds) / n
    cv_r = _pop_sd(rounds) / mu_r if mu_r > 0.0 else 0.0
    wipe = sum(1 for rv in rounds if rv <= 0.5 * mu_r) / n
    nail = (
        sum(
            1
            for r in rows
            if (
                bool(r["won"])
                and max(0, int(r["clock_remaining"]) - 1 + int(r["clock_shields_left"])) <= 1
            )
            or (not bool(r["won"]) and int(r["missions_left"]) <= 2)
        )
        / n
    )
    pacing = {"nail": nail, "mu_r": mu_r, "cv_r": cv_r, "wipe": wipe}

    # Variety
    helper_rates: list[float] = []
    dead_helper = 0.0
    for h_idx in range(4):
        elig_vals: list[int] = []
        for r in rows:
            if is_1v3 and int(r["gremlin_helper"]) == h_idx:
                continue
            if h_idx == 0:
                val = int(r["abba_solo_cleanups"]) + int(r["abba_clutter_guards"])
            elif h_idx == 1:
                val = int(r["nael_learning_towers"])
            elif h_idx == 2:
                val = int(r["mommy_free_errands"]) + int(r["mommy_cluttered_errands"])
            else:
                val = int(r["mekimi_turbo_crawls"])
            elig_vals.append(val)
        if elig_vals:
            helper_rates.append(sum(elig_vals) / len(elig_vals))
            dead_helper = max(dead_helper, sum(1 for v in elig_vals if v == 0) / len(elig_vals))
        else:
            helper_rates.append(0.0)
    spot_h = _norm_entropy(helper_rates, 4)

    tool_means = [
        sum(int(r["ice_coffee_uses"]) for r in rows) / n,
        sum(int(r["snack_summons_uses"]) for r in rows) / n,
        sum(int(r["aviel_uses"]) for r in rows) / n,
    ]
    tool_h = _norm_entropy(tool_means, 3)
    dead_tools = sum(1 for tm in tool_means if tm < 0.05)
    loss_h = compute_loss_entropy(rows, mix_rows, mode, cfg)

    variety: dict[str, Any] = {
        "spot_h": spot_h,
        "dead_helper": dead_helper,
        "loss_h": loss_h,
        "tool_h": tool_h,
        "dead_tools": dead_tools,
    }
    if is_1v3:
        sub_wins: dict[int, list[float]] = {}
        for r, y in zip(rows, labels):
            gh = int(r["gremlin_helper"])
            if 0 <= gh < 4:
                sub_wins.setdefault(gh, []).append(y)
        sub_wrs = [sum(vs) / len(vs) for vs in sub_wins.values() if vs]
        if sub_wins:
            min_sub_n = min(len(vs) for vs in sub_wins.values() if vs)
        elif rows and all(int(r["gremlin_helper"]) == 4 for r in rows):
            min_sub_n = n
        else:
            min_sub_n = 1
        variety["subset_gap"] = (max(sub_wrs) - min(sub_wrs)) if sub_wrs else 0.0

    computed: dict[str, Any] = {
        "n_seeds": n,
        "unique_seeds": len(set(seeds)),
        "net_health": net_health,
        "skill": skill,
        "fairness": fairness,
        "agency": agency,
        "drama": drama,
        "pacing": pacing,
        "variety": variety,
    }
    pillars, tcheb = compute_stage2_pillars(mode, computed)
    computed["pillars"] = pillars
    computed["tchebycheff_loss"] = tcheb

    gates_passed, gates_failed = compute_expected_gates(
        mode, computed, stale_net, degen_fails, ladder_wrs, n_losses, min_sub_n
    )
    computed["gates"] = {"passed": gates_passed, "failed": gates_failed}

    expected_flags: set[str] = set(degen_flags)
    if missing_vr:
        expected_flags.add("missing_vr_traces")
    if stale_net:
        expected_flags.add("stale_net")
    elif ece_max > 0.08:
        expected_flags.add("mild_calibration_drift")
    if low_var and has_vr:
        expected_flags.add("low_outcome_variance")

    # Resolve matching support_manifest and independently check EXTRAPOLATED_VISIBLE
    if paths is not None and isinstance(cfg, dict) and cfg:
        m_sha = raw.get("model_sha256")
        mp_str = raw.get("model_path")
        manifest_file: pathlib.Path | None = support_manifest_override
        inline_manifest: dict[str, Any] | None = None
        local_man = run_dir / "support_manifest.json"
        if manifest_file is None and local_man.is_file():
            manifest_file = local_man
        elif manifest_file is None and isinstance(mp_str, str) and mp_str.strip() and is_sha256_hex(m_sha):
            mp_path = pathlib.Path(mp_str)
            if not mp_path.is_absolute():
                mp_path = REPO_ROOT / mp_path
            train_json_path = pathlib.Path(str(mp_path) + ".train.json")
            if mp_path.is_file() and train_json_path.is_file():
                tj, _ = try_load_json(train_json_path)
                if isinstance(tj, dict) and isinstance(tj.get("support_manifest"), dict):
                    sm = tj["support_manifest"]
                    if sm.get("model_sha256") == m_sha or tj.get("model_sha256") == m_sha:
                        inline_manifest = sm
        if manifest_file is None and inline_manifest is None and is_sha256_hex(m_sha):
            base_model = paths.grem_model if is_1v3 else paths.coop_model
            base_man = paths.grem_manifest if is_1v3 else paths.coop_manifest
            if base_model.is_file() and base_man.is_file() and m_sha == file_sha256(base_model):
                manifest_file = base_man
        if manifest_file is not None or inline_manifest is not None:
            with tempfile.TemporaryDirectory(prefix="omb_sg_") as sg_tmp:
                sg_dir = pathlib.Path(sg_tmp)
                cfg_tmp = write_json(sg_dir / "cfg.json", cfg)
                man_tmp = manifest_file if manifest_file is not None else write_json(sg_dir / "manifest.json", inline_manifest)
                sg_proc, sg_data, sg_err = _run_support_cli(paths, mode, cfg_tmp, man_tmp)
                if sg_data is None:
                    diffs.append(f"support_gate JSON err={sg_err} rc={sg_proc.returncode} {tail_output(sg_proc, 120)}")
                else:
                    sg_status = sg_data.get("support", {}).get("status")
                    if sg_status == "EXTRAPOLATED_VISIBLE":
                        expected_flags.add("ood_extrapolated_knobs")

    computed["expected_flags"] = sorted(expected_flags)

    # Strict comparison against ledger/scorecard
    for sec in ("net_health", "skill", "fairness", "agency", "drama", "pacing", "variety"):
        exp = computed[sec]
        got = entry.get(sec, {})
        if not isinstance(got, dict):
            diffs.append(f"{sec} is not a dict")
            continue
        for k, ev in exp.items():
            if k not in got:
                diffs.append(f"{sec}.{k} missing (raw={ev})")
                continue
            _cmp_scalar(diffs, f"{sec}.{k}", ev, got[k])
        extra = sorted(set(got) - set(exp))
        if extra:
            diffs.append(f"{sec} unexpected keys: {extra}")

    lp = entry.get("pillars")
    if not isinstance(lp, list) or len(lp) != 5:
        diffs.append(f"pillars invalid: {lp!r}")
    else:
        for i in range(5):
            _cmp_scalar(diffs, f"pillars[{i}]", pillars[i], lp[i])
    _cmp_scalar(diffs, "tchebycheff_loss", tcheb, entry.get("tchebycheff_loss"))

    pr = entry.get("pareto_rank")
    if pr is not None and not (is_strict_int(pr) and pr >= 1):
        diffs.append(f"pareto_rank invalid: {pr!r}")

    lg = entry.get("gates", {})
    lfailed = lg.get("failed") if isinstance(lg, dict) else None
    lpassed = lg.get("passed") if isinstance(lg, dict) else None
    if not isinstance(lfailed, list):
        diffs.append(f"gates.failed not a list: {lfailed!r}")
    else:
        if len(lfailed) != len(set(lfailed)):
            diffs.append(f"gates.failed has duplicates: {lfailed!r}")
        if lpassed is not (len(lfailed) == 0):
            diffs.append(f"gates.passed={lpassed!r} inconsistent with len(failed)={len(lfailed)}")
        if set(lfailed) != set(gates_failed) or len(lfailed) != len(gates_failed):
            diffs.append(f"gates.failed raw={sorted(gates_failed)} L={lfailed!r}")
    if lpassed is not gates_passed:
        diffs.append(f"gates.passed raw={gates_passed} L={lpassed!r}")

    lflags = entry.get("flags")
    if not isinstance(lflags, list):
        diffs.append(f"flags not a list: {lflags!r}")
    else:
        if len(lflags) != len(set(lflags)):
            diffs.append(f"flags has duplicates: {lflags!r}")
        if set(lflags) != expected_flags:
            diffs.append(f"flags exact mismatch raw={sorted(expected_flags)} L={sorted(lflags)}")

    return computed, diffs


def check_ledger_entry_hygiene(
    obj: dict[str, Any], seen_ids: set[str]
) -> tuple[str, list[str], int, int]:
    eid = obj.get("id", "<missing>")
    issues: list[str] = []
    top_keys = set(obj.keys())
    missing_k = sorted(REQUIRED_TOP_KEYS - top_keys)
    extra_k = sorted(top_keys - REQUIRED_TOP_KEYS)
    if missing_k:
        issues.append(f"missing_keys={missing_k}")
    if extra_k:
        issues.append(f"extra_keys={extra_k}")
    if not isinstance(eid, str) or not eid or "/" in eid or "\\" in eid or ".." in eid:
        issues.append(f"invalid_id={eid!r}")
    elif eid in seen_ids:
        issues.append(f"duplicate_id={eid!r}")
    else:
        seen_ids.add(eid)
    bad_keys = find_keys_recursive(obj, FORBIDDEN_LEDGER_KEYS)
    w_adult_hits = find_keys_recursive(obj, frozenset({"w_adult"}))
    nf_hits = find_nonfinite(obj)
    if bad_keys:
        issues.append(f"bad_keys={bad_keys}")
    if w_adult_hits:
        issues.append(f"w_adult={w_adult_hits}")
    if nf_hits:
        issues.append(f"nonfinite={nf_hits}")
    ns = obj.get("n_seeds")
    if not is_strict_int(ns) or ns < 1:
        issues.append(f"n_seeds_invalid={ns!r}")
    pillars = obj.get("pillars")
    if not (isinstance(pillars, list) and len(pillars) == 5 and all(is_finite_num(x) and 0.0 <= float(x) <= 1.0 for x in pillars)):
        issues.append(f"pillars_invalid={pillars!r}")
    tl = obj.get("tchebycheff_loss")
    if not (is_finite_num(tl) and float(tl) >= 0.0):
        issues.append(f"tchebycheff_invalid={tl!r}")
    compact = json.dumps(obj, separators=(",", ":"))
    est_tokens = math.ceil(len(compact) / 3.2)
    if est_tokens >= 400:
        issues.append(f"est_tokens={est_tokens}>=400")
    return str(eid), issues, len(compact), est_tokens


# ---------------------------------------------------------------------------
# Stage-logs helper (shared by Probe 3 and Vault)
# ---------------------------------------------------------------------------


def extract_seed_set(spec: Any, base_dir: pathlib.Path) -> set[int]:
    if isinstance(spec, str):
        p = pathlib.Path(spec)
        if not p.is_absolute():
            p = base_dir / p
        return extract_seed_set(load_json(p), p.parent)
    if isinstance(spec, list):
        if spec and isinstance(spec[0], dict) and "seed" in spec[0]:
            return {int(r["seed"]) for r in spec}
        return {int(x) for x in spec}
    if isinstance(spec, dict):
        if "seeds" in spec and isinstance(spec["seeds"], list):
            return {int(x) for x in spec["seeds"]}
        if "rows" in spec and isinstance(spec["rows"], list):
            return {int(r["seed"]) for r in spec["rows"]}
        if "seed_start" in spec and "seed_end" in spec:
            ss, se = spec["seed_start"], spec["seed_end"]
            if not (is_strict_int(ss) and is_strict_int(se)):
                raise ValueError(f"seed_start/seed_end must be strict ints: {ss!r}, {se!r}")
            if ss > se:
                raise ValueError(f"seed_start ({ss}) > seed_end ({se})")
            return set(range(ss, se + 1))
    raise ValueError(f"Unsupported stage-log seed specification: {type(spec).__name__}")


def validate_stage_logs(
    stage_logs_path: pathlib.Path | None,
    require_present: bool,
    check_vault_disjoint: bool,
    vault_seed_start: int = VAULT_SEED_START,
    vault_seed_end: int | None = None,
) -> tuple[bool, str, bool]:
    """Returns (ok, detail, skipped)."""
    if stage_logs_path is None:
        if require_present:
            return False, "--stage-logs is MANDATORY in --mode promotion", False
        return True, "--stage-logs not provided", True
    if not stage_logs_path.exists():
        return False, f"file not found: {stage_logs_path}", False
    try:
        raw = load_json(stage_logs_path)
        stages: dict[str, set[int]] = {}
        dup_names: list[str] = []
        sha_mismatches: list[str] = []

        def check_item_sha(name: str, item: Any) -> None:
            if not isinstance(item, dict) or "sha256" not in item:
                return
            fpath_str = item.get("path") or item.get("file")
            if not fpath_str:
                sha_mismatches.append(f"{name}: sha256 given without path/file")
                return
            fp = pathlib.Path(fpath_str)
            if not fp.is_absolute():
                fp = stage_logs_path.parent / fp
            if not fp.exists():
                sha_mismatches.append(f"{name}: missing {fp}")
                return
            actual = file_sha256(fp)
            if actual != item["sha256"]:
                sha_mismatches.append(f"{name}: sha256 mismatch actual={actual[:12]} exp={str(item['sha256'])[:12]}")

        if isinstance(raw, dict):
            for name, spec in raw.items():
                check_item_sha(str(name), spec)
                stages[str(name)] = extract_seed_set(spec, stage_logs_path.parent)
        elif isinstance(raw, list):
            for idx, item in enumerate(raw):
                name = str(item.get("stage", f"stage_{idx}"))
                if name in stages:
                    dup_names.append(name)
                check_item_sha(name, item)
                stages[name] = extract_seed_set(item, stage_logs_path.parent)
        else:
            raise ValueError(f"Expected dict or list JSON, got {type(raw).__name__}")
        if not stages:
            return False, "no stages found in manifest", False
        empty = [k for k, v in stages.items() if not v]
        overlaps = []
        for a, b in itertools.combinations(sorted(stages), 2):
            inter = sorted(stages[a] & stages[b])
            if inter:
                overlaps.append(f"{a}&{b}={len(inter)}(sample={inter[:5]})")
        ve = (vault_seed_start + 99) if vault_seed_end is None else vault_seed_end
        vault_overlaps = []
        if check_vault_disjoint:
            active_vault_seeds = frozenset(range(vault_seed_start, ve + 1))
            is_default_vault = (vault_seed_start, ve) == (VAULT_SEED_START, VAULT_SEED_END)
            for k, v in sorted(stages.items()):
                spent_inter = sorted(v & VAULT_SEEDS)
                if spent_inter:
                    tag = "vault" if is_default_vault else f"vault_spent_{VAULT_SEED_START}_{VAULT_SEED_END}"
                    vault_overlaps.append(f"{k}&{tag}={len(spent_inter)}(sample={spent_inter[:5]})")
                if not is_default_vault:
                    cur_inter = sorted(v & active_vault_seeds)
                    if cur_inter:
                        vault_overlaps.append(f"{k}&vault_{vault_seed_start}_{ve}={len(cur_inter)}(sample={cur_inter[:5]})")
        ok = not dup_names and not empty and not overlaps and not vault_overlaps and not sha_mismatches
        sizes = {k: len(v) for k, v in sorted(stages.items())}
        detail = (
            f"stages={sizes} vault_range={vault_seed_start}..{ve} spent_vault={VAULT_SEED_START}..{VAULT_SEED_END} "
            f"dup_names={dup_names} empty={empty} "
            f"overlaps={overlaps} vault_overlaps={vault_overlaps} sha_mismatches={sha_mismatches}"
        )
        return ok, detail, False
    except Exception as exc:
        return False, f"parse error: {exc}", False


# ---------------------------------------------------------------------------
# Synthetic Eval Builders
# ---------------------------------------------------------------------------


def _synth_coop_master(
    name: str,
    seed_start: int,
    game_specs: list[tuple[bool, list[float], int]],
    step_traces: list[list[Any]] | None = None,
    row_overrides: dict[str, Any] | None = None,
) -> dict[str, Any]:
    """game_specs entries: (won, vr_list, seed)."""
    rows = []
    seed_wins = []
    st = step_traces if step_traces is not None else []
    for i, (won, vr, seed) in enumerate(game_specs):
        seed_wins.append(1 if won else 0)
        rp = len(vr)
        row: dict[str, Any] = {
            "seed": seed,
            "difficulty": "STANDARD",
            "ruleset_name": name,
            "policy_name": "master",
            "won": won,
            "phase": "WON" if won else "LOST",
            "rounds_played": rp,
            "total_turns": 4 * rp,
            "missions_done": 15 if won else 12,
            "missions_total": 15,
            "missions_left": 0 if won else 3,
            "clock_remaining": 1 if won else 0,
            "clock_length": 6,
            "clock_shields_left": 0,
            "loss_category": "NONE" if won else "CLOCK_EOR",
            "abba_solo_cleanups": 1,
            "abba_clutter_guards": 1,
            "nael_learning_towers": 1,
            "mommy_free_errands": 2,
            "mommy_cluttered_errands": 1,
            "mekimi_turbo_crawls": 1,
            "ice_coffee_uses": 1,
            "snack_summons_uses": 1,
            "aviel_uses": 1,
            "reshuffles": 0,
            "layout_score": float(i % 5),
            "v_r": list(vr),
            "n_forced_win_steps": 0,
            "n_expectimax_steps": 0,
            "step_traces": [list(t) for t in st],
        }
        if row_overrides:
            row.update(row_overrides)
        rows.append(row)
    n = len(rows)
    wins = sum(seed_wins)
    return {
        "ruleset": name,
        "ruleset_config": {
            "name": name,
            "difficulty": "STANDARD",
            "total_chores": 15,
            "clock_length": 6,
        },
        "difficulty": "STANDARD",
        "policy": "master",
        "seed_start": seed_start,
        "seed_end": seed_start + n - 1,
        "seed_wins": seed_wins,
        "elapsed_sec": 0.0,
        "scorecard": {
            "games": n,
            "wins": wins,
            "losses": n - wins,
            "win_rate": wins / n if n else 0.0,
            "nail_biter_rate": 0.5,
            "early_wipe_rate": 0.0,
            "hopeless_loss_rate": 0.0,
            "blowout_win_rate": 0.0,
            "avg_rounds": sum(len(vr) for _, vr, _ in game_specs) / n if n else 0.0,
            "avg_turns": 8.0,
        },
        "rows": rows,
    }


def _synth_discrim_specs(
    seed_start: int, p_lo: float, p_hi: float
) -> list[tuple[bool, list[float], int]]:
    """60 games: Bin A (3/30 wins) at p_lo, Bin B (27/30 wins) at p_hi -> AUC=AUC_late=0.90."""
    specs: list[tuple[bool, list[float], int]] = []
    # Bin A: 3 wins, 27 losses (emp=0.10)
    for j in range(30):
        won = j in (0, 6, 12)  # spread across seed % 5 folds
        specs.append((won, [p_lo, p_lo], seed_start + j))
    # Bin B: 27 wins, 3 losses (emp=0.90)
    for j in range(30):
        won = j not in (1, 7, 13)
        specs.append((won, [p_hi, p_hi], seed_start + 30 + j))
    return specs


def _synth_grem_matrix_master(
    name: str,
    team_pair: tuple[float, float],
    grem_pair: tuple[float, float],
    seed_start: int = 9701,
) -> tuple[dict[str, Any], list[list[Any]], list[list[Any]]]:
    """60-game 1v3 master_master: team_pair=(p_lo,p_hi) vs y, grem_pair=(p_lo,p_hi) vs (1-y)."""
    team_tr = [
        [0.80, 0.76, 0.70, 0.60, 5, 1.2, 2],
        [0.70, 0.695, 0.695, 0.70, 3, 0.4, 1],
    ]
    grem_tr = [
        [0.50, 0.45, 0.40, 0.30, 6, 1.4, 3],
        [0.45, 0.445, 0.445, 0.45, 4, 0.6, 1],
    ]
    rows = []
    seed_wins = []
    for idx in range(60):
        if idx < 30:
            won = idx in (0, 6, 12)
            vt = team_pair[0]
            vg = grem_pair[1]  # Bin A has 27/30 grem wins (1-y = 0.90)
        else:
            won = (idx - 30) not in (1, 7, 13)
            vt = team_pair[1]
            vg = grem_pair[0]  # Bin B has 3/30 grem wins (1-y = 0.10)
        seed_wins.append(1 if won else 0)
        rows.append(
            {
                "seed": seed_start + idx,
                "won": won,
                "gremlin_helper": idx % 4,
                "rounds_played": 2,
                "missions_done": 10 if won else 8,
                "missions_left": 0 if won else 2,
                "blocked_end": 2 if won else 5,
                "clock_remaining": 1 if won else 0,
                "clock_shields_left": 0,
                "loss_category": "NONE" if won else ("SHABBAT_CLOCK" if idx % 2 == 0 else "TOTAL_BALAGAN"),
                "layout_score": float(idx % 5),
                "abba_solo_cleanups": 1,
                "abba_clutter_guards": 1,
                "nael_learning_towers": 1,
                "mommy_free_errands": 1,
                "mommy_cluttered_errands": 1,
                "mekimi_turbo_crawls": 1,
                "ice_coffee_uses": 1,
                "snack_summons_uses": 1,
                "aviel_uses": 1,
                "v_r": [vt, vt],
                "v_r_grem": [vg, vg],
                "n_team_tactical_steps": 1,
                "n_grem_tactical_steps": 1,
                "team_traces": [list(t) for t in team_tr],
                "grem_traces": [list(t) for t in grem_tr],
            }
        )
    wins = sum(seed_wins)
    payload = {
        "engine": "gremlin_az2",
        "config": name,
        "config_json": grem_config(10),
        "team_policy": "az",
        "grem_policy": "az",
        "team_sims": 40,
        "grem_sims": 40,
        "seed_start": seed_start,
        "total_chores": 10,
        "games": 60,
        "team_wins": wins,
        "gremlin_wins": 60 - wins,
        "team_win_rate": wins / 60.0,
        "gremlin_win_rate": (60 - wins) / 60.0,
        "seed_wins": seed_wins,
        "elapsed_sec": 0.0,
        "rows": rows,
    }
    return payload, team_tr, grem_tr


def _check_cli_error(
    rec: Recorder,
    probe: str,
    name: str,
    cmd: list[str],
    require_stderr: bool = False,
    must_contain: tuple[str, ...] = (),
    must_not_contain: tuple[str, ...] = (),
) -> None:
    proc = run_cmd(cmd)
    stderr_txt = proc.stderr or ""
    combined = stderr_txt + "\n" + (proc.stdout or "")
    has_err = ("ERROR:" in stderr_txt) if require_stderr else ("ERROR:" in combined)
    missing = [s for s in must_contain if s not in combined]
    forbidden = [s for s in must_not_contain if s in combined]
    ok = (0 < proc.returncode < 128) and has_err and not missing and not forbidden
    msg = tail_output(proc, 160).replace("\n", " | ")
    extra = ""
    if missing:
        extra += f" missing={missing}"
    if forbidden:
        extra += f" forbidden={forbidden}"
    rec.record(probe, name, ok, f"rc={proc.returncode} has_ERROR={has_err}{extra} msg={msg!r}")


# ---------------------------------------------------------------------------
# Probes
# ---------------------------------------------------------------------------


def probe3_full_12rubric_audit(
    paths: Paths,
    rec: Recorder,
    audit_dir: pathlib.Path,
    ledger_path: pathlib.Path,
    stage_logs_path: pathlib.Path | None,
    mode: str,
    vault_seed_start: int = VAULT_SEED_START,
    vault_seed_end: int | None = None,
) -> list[dict[str, Any]]:
    probe = "probe3"
    if not ledger_path.exists():
        rec.record(probe, "ledger_load", False, f"missing ledger: {ledger_path}")
        ok, detail, skipped = validate_stage_logs(
            stage_logs_path,
            require_present=(mode == "promotion"),
            check_vault_disjoint=(mode == "promotion"),
            vault_seed_start=vault_seed_start,
            vault_seed_end=vault_seed_end,
        )
        if skipped:
            rec.skip(probe, "stage_logs_disjoint", detail)
        else:
            rec.record(probe, "stage_logs_disjoint", ok, detail)
        return []

    entries: list[dict[str, Any]] = []
    seen_ids: set[str] = set()
    lines = [ln.strip() for ln in ledger_path.read_text(encoding="utf-8").splitlines() if ln.strip()]
    for idx, line in enumerate(lines, 1):
        obj, jerr = try_loads_strict(line)
        if obj is None or not isinstance(obj, dict):
            rec.record(probe, f"ledger_line_{idx}_json", False, f"invalid JSON: {jerr or type(obj).__name__}")
            continue
        entries.append(obj)
        eid, h_issues, compact_len, est_tokens = check_ledger_entry_hygiene(obj, seen_ids)
        rec.record(
            probe,
            f"ledger_hygiene_{eid}",
            not h_issues,
            f"compact_len={compact_len} est_tokens={est_tokens} issues={h_issues}",
        )
        if not isinstance(eid, str) or "/" in eid or "\\" in eid or ".." in eid or eid == "<missing>":
            rec.record(probe, f"recount_12rubric_{eid}", False, f"skipped unsafe id={eid!r}")
            continue
        try:
            computed, diffs = recompute_full_scorecard(audit_dir / eid, obj, min_sims=100, paths=paths, entry_id=eid)
            ok = len(diffs) == 0
            summary = (
                f"n={computed['n_seeds']} w_master={computed['skill']['w_master']:.4f} "
                f"mu_r={computed['pacing']['mu_r']:.4f} platt={computed['net_health']['platt_applied']} "
                f"tcheb={computed['tchebycheff_loss']:.6f} gates={computed['gates']['passed']}/{computed['gates']['failed']}"
            )
            rec.record(probe, f"recount_12rubric_{eid}", ok, summary if ok else f"{summary} DIFFS={diffs}")
        except Exception as exc:
            rec.record(probe, f"recount_12rubric_{eid}", False, f"exception: {exc}")

    if not entries:
        rec.record(probe, "ledger_nonempty", False, "0 entries in ledger")
    ok, detail, skipped = validate_stage_logs(
        stage_logs_path,
        require_present=(mode == "promotion"),
        check_vault_disjoint=(mode == "promotion"),
        vault_seed_start=vault_seed_start,
        vault_seed_end=vault_seed_end,
    )
    if skipped:
        rec.skip(probe, "stage_logs_disjoint", detail)
    else:
        rec.record(probe, "stage_logs_disjoint", ok, detail)
    return entries


def probe1_laws_of_physics(paths: Paths, rec: Recorder, tmp: pathlib.Path) -> dict[str, Any]:
    probe = "probe1"
    expected_20 = list(range(5001, 5021))
    artifacts: dict[str, Any] = {}

    easy_rs = coop_ruleset(total_chores=4, clock_length=10, name="omb_coop_easy")
    _, data, _, err = run_coop_eval(
        paths, tmp, "coop_easy", easy_rs, 5001, 5020, sims=40, expectimax=1, threads=4
    )
    if data is None:
        rec.record(probe, "coop_easy_master", False, str(err))
    else:
        wr, n, seeds = row_wr(data)
        sc_wr = data.get("scorecard", {}).get("win_rate")
        sum_diffs = check_summary_vs_rows(data, is_1v3=False, is_oracle=False)
        ok = n == 20 and seeds == expected_20 and wr >= 0.95 and not sum_diffs
        rec.record(probe, "coop_easy_master", ok, f"n={n} wr={wr:.4f} scorecard_wr={sc_wr} seeds_ok={seeds==expected_20} sum_diffs={sum_diffs}")

    _, data, err = run_coop_oracle(paths, tmp, "coop_easy_orac", easy_rs, 5001, 5020, beam1=400, beam2=0, threads=4)
    if data is None:
        rec.record(probe, "coop_easy_oracle", False, str(err))
    else:
        rows = data["rows"]
        n = len(rows)
        seeds = [int(r["seed"]) for r in rows]
        solved = sum(1 for r in rows if bool(r["solved"]))
        row_winnable = solved / n if n else -1.0
        winnable_rate = float(data["winnable_rate"]) if is_finite_num(data.get("winnable_rate")) else -1.0
        sum_diffs = check_summary_vs_rows(data, is_1v3=False, is_oracle=True)
        ok = n == 20 and seeds == expected_20 and winnable_rate == 1.0 and row_winnable == 1.0 and not sum_diffs
        rec.record(probe, "coop_easy_oracle", ok, f"n={n} winnable_rate={winnable_rate:.4f} row_winnable={row_winnable:.4f} seeds_ok={seeds==expected_20} sum_diffs={sum_diffs}")

    imp_rs = coop_ruleset(total_chores=18, clock_length=2, name="omb_coop_impossible")
    _, data, imp_out_path, err = run_coop_eval(
        paths, tmp, "coop_imp", imp_rs, 5001, 5020, sims=40, expectimax=1, threads=4
    )
    if data is None:
        rec.record(probe, "coop_impossible_master", False, str(err))
    else:
        artifacts["imp_18m2c_path"] = imp_out_path
        wr, n, seeds = row_wr(data)
        sc_wr = data.get("scorecard", {}).get("win_rate")
        sum_diffs = check_summary_vs_rows(data, is_1v3=False, is_oracle=False)
        ok = n == 20 and seeds == expected_20 and wr <= 0.05 and not sum_diffs
        rec.record(probe, "coop_impossible_master", ok, f"n={n} wr={wr:.4f} scorecard_wr={sc_wr} seeds_ok={seeds==expected_20} sum_diffs={sum_diffs}")

    _, d14, _, e14 = run_coop_eval(
        paths, tmp, "coop_mono14", coop_ruleset(14, 6, "omb_coop_mono14"), 5001, 5020, sims=40, expectimax=0, threads=4
    )
    _, d16, _, e16 = run_coop_eval(
        paths, tmp, "coop_mono16", coop_ruleset(16, 6, "omb_coop_mono16"), 5001, 5020, sims=40, expectimax=0, threads=4
    )
    if d14 is None or d16 is None:
        rec.record(probe, "coop_monotonicity", False, f"err14={e14} err16={e16}")
    else:
        wr14, n14, s14 = row_wr(d14)
        wr16, n16, s16 = row_wr(d16)
        ok = n14 == 20 and n16 == 20 and s14 == s16 == expected_20 and wr16 <= wr14
        rec.record(probe, "coop_monotonicity", ok, f"wr16={wr16:.4f} ({round(wr16*n16)}/{n16}) <= wr14={wr14:.4f} ({round(wr14*n14)}/{n14}) seeds_match={s14==s16==expected_20}")

    _, dg8, eg8 = run_grem_eval(paths, tmp, "grem_mono8", grem_config(8), 5001, 20, team_sims=40, grem_sims=40, threads=4)
    _, dg12, eg12 = run_grem_eval(paths, tmp, "grem_mono12", grem_config(12), 5001, 20, team_sims=40, grem_sims=40, threads=4)
    if dg8 is None or dg12 is None:
        rec.record(probe, "grem_monotonicity", False, f"err8={eg8} err12={eg12}")
    else:
        wr8, n8, s8 = row_wr(dg8)
        wr12, n12, s12 = row_wr(dg12)
        ok = n8 == 20 and n12 == 20 and s8 == s12 == expected_20 and wr12 <= wr8
        rec.record(probe, "grem_monotonicity", ok, f"team_wr12={wr12:.4f} ({round(wr12*n12)}/{n12}) <= team_wr8={wr8:.4f} ({round(wr8*n8)}/{n8}) seeds_match={s8==s12==expected_20}")

    det_rs = coop_ruleset(14, 6, "omb_coop_det")
    _, dc1, _, ec1 = run_coop_eval(paths, tmp, "coop_det_t1", det_rs, 5001, 5005, sims=40, expectimax=0, trace_metrics=1, threads=1)
    _, dc4, _, ec4 = run_coop_eval(paths, tmp, "coop_det_t4", det_rs, 5001, 5005, sims=40, expectimax=0, trace_metrics=1, threads=4)
    if dc1 is None or dc4 is None:
        rec.record(probe, "coop_determinism_t1_vs_t4", False, f"err_t1={ec1} err_t4={ec4}")
    else:
        diff = first_diff(strip_elapsed(dc1), strip_elapsed(dc4))
        wr1, n1, _ = row_wr(dc1)
        has_tr = all(bool(r.get("step_traces")) for r in dc1["rows"])
        artifacts["coop_det_ok"] = diff is None and has_tr
        rec.record(probe, "coop_determinism_t1_vs_t4", diff is None and has_tr, f"n={n1} wr={wr1:.4f} traces={has_tr} equal={diff is None}" + ("" if diff is None else f" diff={diff}"))

    det_gc = grem_config(10)
    _, dd1, ed1 = run_grem_eval(paths, tmp, "grem_det_t1", det_gc, 5001, 5, team_sims=40, grem_sims=40, trace_metrics=1, threads=1)
    _, dd4, ed4 = run_grem_eval(paths, tmp, "grem_det_t4", det_gc, 5001, 5, team_sims=40, grem_sims=40, trace_metrics=1, threads=4)
    if dd1 is None or dd4 is None:
        rec.record(probe, "grem_determinism_t1_vs_t4", False, f"err_t1={ed1} err_t4={ed4}")
    else:
        diff = first_diff(strip_elapsed(dd1), strip_elapsed(dd4))
        wr1, n1, _ = row_wr(dd1)
        has_tr = all(bool(r.get("team_traces")) and bool(r.get("grem_traces")) for r in dd1["rows"])
        artifacts["grem_det_ok"] = diff is None and has_tr
        rec.record(probe, "grem_determinism_t1_vs_t4", diff is None and has_tr, f"n={n1} team_wr={wr1:.4f} traces={has_tr} equal={diff is None}" + ("" if diff is None else f" diff={diff}"))
    return artifacts


def _check_trace_invariants(
    rows: list[dict[str, Any]], is_1v3: bool
) -> tuple[list[str], float, int]:
    issues: list[str] = []
    n_ge2 = 0
    n_cas_drop = 0
    for idx, r in enumerate(rows):
        rp = int(r["rounds_played"])
        vr = r.get("v_r", [])
        if len(vr) != rp:
            issues.append(f"row[{idx}].len(v_r)={len(vr)}!=rounds_played={rp}")
        for j, v in enumerate(vr):
            if not is_finite_num(v) or not (0.0 <= float(v) <= 1.0):
                issues.append(f"row[{idx}].v_r[{j}]={v!r}")
        if is_1v3:
            for j, v in enumerate(r.get("v_r_grem", [])):
                if not is_finite_num(v) or not (0.0 <= float(v) <= 1.0):
                    issues.append(f"row[{idx}].v_r_grem[{j}]={v!r}")
            tr_lists = [("team_traces", r.get("team_traces", [])), ("grem_traces", r.get("grem_traces", []))]
        else:
            tr_lists = [("step_traces", r.get("step_traces", []))]
        for tname, tlist in tr_lists:
            for j, t in enumerate(tlist):
                if len(t) != 7 or not all(is_finite_num(x) for x in t):
                    issues.append(f"row[{idx}].{tname}[{j}] malformed={t!r}")
                    continue
                qb, q2, qa, qc, nl = float(t[0]), float(t[1]), float(t[2]), float(t[3]), int(t[4])
                if qb < q2 - 1e-6:
                    issues.append(f"row[{idx}].{tname}[{j}] q_best={qb}<q_2nd={q2}")
                if qb < qa - 1e-6:
                    issues.append(f"row[{idx}].{tname}[{j}] q_best={qb}<q_alt={qa}")
                if nl >= 2:
                    n_ge2 += 1
                    if qc == -1.0:
                        n_cas_drop += 1
    return issues, (n_cas_drop / n_ge2 if n_ge2 else 0.0), n_ge2


def probe1b_sensor_liveness_and_contrast(
    paths: Paths,
    rec: Recorder,
    tmp: pathlib.Path,
    audit_dir: pathlib.Path,
    ledger_entries: list[dict[str, Any]],
) -> None:
    probe = "probe1b"
    if not ledger_entries:
        rec.record(probe, "real_trace_liveness", False, "no ledger entries loaded")
    for entry in ledger_entries:
        eid = entry["id"]
        mode = entry["mode"]
        is_1v3 = mode == "1v3_gremlin"
        master_path = audit_dir / eid / ("master_master.json" if is_1v3 else "master.json")
        if not master_path.exists():
            rec.record(probe, f"liveness_{eid}", False, f"missing {master_path}")
            continue
        raw, err = try_load_json(master_path)
        if raw is None:
            rec.record(probe, f"liveness_{eid}", False, f"JSON error: {err}")
            continue
        rows = raw["rows"]
        inv_issues, cas_drop_rate, _ = _check_trace_invariants(rows, is_1v3=is_1v3)
        wr_rows = (sum(1 for r in rows if bool(r["won"])) / len(rows)) if rows else -1.0
        gates_passed = entry.get("gates", {}).get("passed") is True
        degenerate_wr = (wr_rows in (0.0, 1.0)) and (not gates_passed)
        dq_min = 0.03 if mode == "coop_std" else 0.04
        try:
            if is_1v3:
                tt = [t for r in rows for t in r.get("team_traces", [])]
                gt = [t for r in rows for t in r.get("grem_traces", [])]
                n_traces = len(tt) + len(gt)
                tm = compute_trace_metrics(tt, dq_min)
                gm = compute_trace_metrics(gt, dq_min)
                pm = compute_trace_metrics(tt + gt, dq_min)
                base_ok = n_traces > 0 and not inv_issues and cas_drop_rate < 0.25
                spread_ok = (
                    0.05 <= tm["dilemma"] < 0.95
                    and 0.05 <= gm["dilemma"] < 0.95
                    and pm["lookahead_q"] > 0.0
                    and pm["triv"] < 0.90
                    and 1.0 < pm["b_eff"] <= 15.0
                    and 0.0 < tm["cushion"] < 1.0
                )
                ok = base_ok and (degenerate_wr or spread_ok)
                detail = (
                    f"traces={n_traces} dilemma_t={tm['dilemma']:.4f} dilemma_g={gm['dilemma']:.4f} "
                    f"lookahead_q={pm['lookahead_q']:.4f} triv={pm['triv']:.4f} b_eff={pm['b_eff']:.4f} "
                    f"cushion={tm['cushion']:.4f} cas_drop={cas_drop_rate:.4f} inv_issues={len(inv_issues)}"
                )
            else:
                st = [t for r in rows for t in r.get("step_traces", [])]
                n_traces = len(st)
                sm = compute_trace_metrics(st, dq_min)
                base_ok = n_traces > 0 and not inv_issues and cas_drop_rate < 0.25
                spread_ok = (
                    0.05 <= sm["dilemma"] < 0.95
                    and sm["lookahead_q"] > 0.0
                    and sm["triv"] < 0.90
                    and 1.0 < sm["b_eff"] <= 15.0
                    and 0.0 < sm["cushion"] < 1.0
                )
                ok = base_ok and (degenerate_wr or spread_ok)
                detail = (
                    f"traces={n_traces} dilemma_t={sm['dilemma']:.4f} lookahead_q={sm['lookahead_q']:.4f} "
                    f"triv={sm['triv']:.4f} b_eff={sm['b_eff']:.4f} cushion={sm['cushion']:.4f} "
                    f"cas_drop={cas_drop_rate:.4f} inv_issues={len(inv_issues)}"
                )
            if degenerate_wr:
                detail += f" degenerate_wr(w_master={wr_rows:.4f},gates_passed=False)"
            if inv_issues:
                detail += f" sample_inv={inv_issues[:3]}"
            rec.record(probe, f"liveness_{eid}", ok, detail)
        except Exception as exc:
            rec.record(probe, f"liveness_{eid}", False, f"exception: {exc}")

    _, d_hard, _, e_hard = run_coop_eval(
        paths, tmp, "contrast_17m6c", coop_ruleset(17, 6, "omb_contrast_hard", difficulty="HARD"), 5001, 5020, sims=100, trace_metrics=1, threads=4
    )
    _, d_triv, _, e_triv = run_coop_eval(
        paths, tmp, "contrast_4m10c", coop_ruleset(4, 10, "omb_contrast_triv", difficulty="STANDARD"), 5001, 5020, sims=100, trace_metrics=1, threads=4
    )
    if d_hard is None or d_triv is None:
        rec.record(probe, "coop_contrast_17m6c_vs_4m10c", False, f"err_hard={e_hard} err_triv={e_triv}")
        return
    wr_hard, n_hard, _ = row_wr(d_hard)
    wr_triv, n_triv, _ = row_wr(d_triv)
    all_hard_tr = all(bool(r.get("step_traces")) for r in d_hard["rows"])
    all_triv_tr = all(bool(r.get("step_traces")) for r in d_triv["rows"])
    tm_hard = compute_trace_metrics([t for r in d_hard["rows"] for t in r.get("step_traces", [])], 0.04)
    tm_triv = compute_trace_metrics([t for r in d_triv["rows"] for t in r.get("step_traces", [])], 0.03)
    dr_hard = compute_drama([[float(v) for v in r.get("v_r", [])] for r in d_hard["rows"]], [1.0 if bool(r["won"]) else 0.0 for r in d_hard["rows"]], is_1v3=False)
    dr_triv = compute_drama([[float(v) for v in r.get("v_r", [])] for r in d_triv["rows"]], [1.0 if bool(r["won"]) else 0.0 for r in d_triv["rows"]], is_1v3=False)
    ok = (
        n_hard == 20
        and n_triv == 20
        and all_hard_tr
        and all_triv_tr
        and wr_triv > wr_hard
        and tm_triv["triv"] > tm_hard["triv"]
        and dr_hard["susp"] > dr_triv["susp"]
    )
    rec.record(
        probe,
        "coop_contrast_17m6c_vs_4m10c",
        ok,
        f"wr(4M/10C)={wr_triv:.4f}>{wr_hard:.4f}; triv={tm_triv['triv']:.4f}>{tm_hard['triv']:.4f}; "
        f"susp_raw={dr_hard['susp']:.4f}>{dr_triv['susp']:.4f}; all_traces=({all_hard_tr},{all_triv_tr})",
    )


def probe2_sabotage_canaries(
    paths: Paths, rec: Recorder, tmp: pathlib.Path, ledger_entries: list[dict[str, Any]]
) -> None:
    probe = "probe2"
    bad_coop = write_json(tmp / "bad_coop.json", {"clock_len": 6})
    bad_grem = write_json(tmp / "bad_grem.json", {"clock_length": 6})
    valid_grem = write_json(tmp / "valid_grem.json", grem_config(10))

    _check_cli_error(rec, probe, "cli_coop_eval_bad_key", [str(paths.coop_bin), "eval", "--ruleset-json", str(bad_coop), "--policy", "random", "--seed-start", "5001", "--seed-end", "5002", "--threads", "1", "--out", str(tmp / "bc1.json")])
    _check_cli_error(rec, probe, "cli_coop_eval_bogus_flag", [str(paths.coop_bin), "eval", "--policy", "random", "--bogus-flag", "1", "--seed-start", "5001", "--seed-end", "5002", "--threads", "1", "--out", str(tmp / "bc2.json")])
    _check_cli_error(rec, probe, "cli_coop_eval_missions_99", [str(paths.coop_bin), "eval", "--policy", "random", "--missions", "99", "--seed-start", "5001", "--seed-end", "5002", "--threads", "1", "--out", str(tmp / "bc3.json")])
    _check_cli_error(rec, probe, "cli_coop_oracle_bad_key", [str(paths.coop_bin), "oracle", "--ruleset-json", str(bad_coop), "--seed-start", "5001", "--seed-end", "5002", "--beam1", "20", "--beam2", "0", "--threads", "1", "--out", str(tmp / "bc4.json")])
    _check_cli_error(rec, probe, "cli_grem_eval_bad_key", [str(paths.grem_bin), "--eval", "--config-json", str(bad_grem), "--model", str(paths.grem_model), "--team-sims", "10", "--grem-sims", "10", "--seeds", "5001", "2", "--threads", "1", "--out", str(tmp / "bg1.json")])
    _check_cli_error(rec, probe, "cli_grem_eval_bogus_flag", [str(paths.grem_bin), "--eval", "--config-json", str(valid_grem), "--model", str(paths.grem_model), "--bogus-flag", "1", "--team-sims", "10", "--grem-sims", "10", "--seeds", "5001", "2", "--threads", "1", "--out", str(tmp / "bg2.json")])
    _check_cli_error(rec, probe, "cli_grem_eval_clocks_262", [str(paths.grem_bin), "--eval", "--clocks", "262", "--model", str(paths.grem_model), "--team-sims", "10", "--grem-sims", "10", "--seeds", "5001", "2", "--threads", "1", "--out", str(tmp / "bg3.json")])
    # Phase 1B warm-start train CLI strictness canaries
    _check_cli_error(rec, probe, "cli_coop_train_bogus_flag", [str(paths.coop_bin), "train", "--bogus-flag", "1", "--out", str(tmp / "bt1")], require_stderr=True)
    _check_cli_error(rec, probe, "cli_coop_train_bad_key", [str(paths.coop_bin), "train", "--ruleset-json", str(bad_coop), "--out", str(tmp / "bt2")], must_contain=("clock_len",), must_not_contain=("Unknown flag",))
    _check_cli_error(rec, probe, "cli_coop_train_skip_gen0_no_init", [str(paths.coop_bin), "train", "--skip-gen0", "1", "--out", str(tmp / "bt3")], require_stderr=True)
    _check_cli_error(rec, probe, "cli_grem_train_bogus_flag", [str(paths.grem_bin), "--train", "--bogus-flag", "1", "--gens", "0", "--out", str(tmp / "gt1")], require_stderr=True)
    _check_cli_error(rec, probe, "cli_grem_train_bad_key", [str(paths.grem_bin), "--train", "--config-json", str(bad_grem), "--gens", "0", "--out", str(tmp / "gt2")], must_contain=("clock_length",), must_not_contain=("Unknown flag",))
    _check_cli_error(rec, probe, "cli_grem_train_skip_gen0_no_init", [str(paths.grem_bin), "--train", "--skip-gen0", "1", "--gens", "0", "--out", str(tmp / "gt3")], require_stderr=True)

    # Split stale_net canaries
    ece_specs = [(i < 18, [0.70, 0.70], 9101 + i) for i in range(20)]
    ece_in = write_json(tmp / "stale_ece.json", _synth_coop_master("stale_net_ece_only", 9101, ece_specs))
    _, sc, err = _run_score_cli(paths, "stale_net_ece_only", "coop_std", ece_in, tmp / "stale_ece_sc.json")
    if sc is None:
        rec.record(probe, "stale_net_ece_only", False, str(err))
    else:
        nh, g, fl = sc.get("net_health", {}), sc.get("gates", {}), sc.get("flags", [])
        ok = (
            g.get("passed") is False
            and "stale_net" in g.get("failed", [])
            and "stale_net" in fl
            and nh.get("platt_applied") is False
            and is_finite_num(nh.get("ece")) and abs(float(nh["ece"]) - 0.20) <= TOL
            and is_finite_num(nh.get("brier")) and abs(float(nh["brier"]) - 0.13) <= TOL
        )
        rec.record(probe, "stale_net_ece_only", ok, f"passed={g.get('passed')} failed={g.get('failed')} flags={fl} nh={nh}")

    brier_specs = [(i < 4, [0.50, 0.50], 9201 + i) for i in range(10)]  # N5: low_var=True, ece=0.10, brier=0.25
    brier_in = write_json(tmp / "stale_brier.json", _synth_coop_master("stale_net_brier_only", 9201, brier_specs))
    _, sc, err = _run_score_cli(paths, "stale_net_brier_only", "coop_std", brier_in, tmp / "stale_brier_sc.json")
    if sc is None:
        rec.record(probe, "stale_net_brier_only", False, str(err))
    else:
        nh, g, fl = sc.get("net_health", {}), sc.get("gates", {}), sc.get("flags", [])
        ok = (
            g.get("passed") is False
            and "stale_net" in g.get("failed", [])
            and "stale_net" in fl
            and "low_outcome_variance" in fl
            and nh.get("platt_applied") is False
            and is_finite_num(nh.get("ece")) and abs(float(nh["ece"]) - 0.10) <= TOL
            and is_finite_num(nh.get("brier")) and abs(float(nh["brier"]) - 0.25) <= TOL
        )
        rec.record(probe, "stale_net_brier_only", ok, f"passed={g.get('passed')} failed={g.get('failed')} flags={fl} nh={nh}")

    # N1: auc_late-only stale_net canary (40 games, 20W/20L, r=0,1,2 clean, r=3 tied at 0.50)
    auclate_specs = [
        (i < 20, [0.90, 0.90, 0.90, 0.50] if i < 20 else [0.10, 0.10, 0.10, 0.50], 9251 + i)
        for i in range(40)
    ]
    al_in = write_json(tmp / "stale_auclate.json", _synth_coop_master("stale_net_auclate_only", 9251, auclate_specs))
    _, sc, err = _run_score_cli(paths, "stale_net_auclate_only", "coop_std", al_in, tmp / "stale_auclate_sc.json")
    if sc is None:
        rec.record(probe, "stale_net_auclate_only", False, str(err))
    else:
        nh, g, fl = sc.get("net_health", {}), sc.get("gates", {}), sc.get("flags", [])
        ok = (
            g.get("passed") is False
            and "stale_net" in g.get("failed", [])
            and "stale_net" in fl
            and nh.get("platt_applied") is False
            and is_finite_num(nh.get("auc_late")) and abs(float(nh["auc_late"]) - 0.5) <= TOL
            and is_finite_num(nh.get("auc")) and float(nh["auc"]) > 0.85
            and is_finite_num(nh.get("bss")) and float(nh["bss"]) > 0.50
            and is_finite_num(nh.get("llss_oof")) and float(nh["llss_oof"]) > 0.30
            and is_finite_num(nh.get("ece")) and float(nh["ece"]) <= 0.15
            and is_finite_num(nh.get("brier")) and float(nh["brier"]) <= 0.24
            and is_finite_num(nh.get("platt_a")) and float(nh["platt_a"]) >= 0.35
        )
        rec.record(probe, "stale_net_auclate_only", ok, f"passed={g.get('passed')} flags={fl} nh={nh}")

    # S4: OOF Platt slope guard canary (50 games: 25 high 22W/3L at 0.999, 25 low 3W/22L at 0.001)
    # Errors spread across distinct mod-5 folds so training folds retain errors and trigger a < 0.35 guard
    s4_specs = [
        (j not in (0, 6, 12), [0.999, 0.999], 9291 + j) for j in range(25)
    ] + [
        (j in (1, 7, 13), [0.001, 0.001], 9316 + j) for j in range(25)
    ]
    s4_in = write_json(tmp / "s4_slope_guard.json", _synth_coop_master("oof_platt_slope_guard", 9291, s4_specs))
    _, sc, err = _run_score_cli(paths, "oof_platt_slope_guard", "coop_std", s4_in, tmp / "s4_sc.json")
    if sc is None:
        rec.record(probe, "oof_platt_slope_guard_canary", False, str(err))
    else:
        nh, g, fl = sc.get("net_health", {}), sc.get("gates", {}), sc.get("flags", [])
        ok = (
            g.get("passed") is False
            and "stale_net" in g.get("failed", [])
            and is_finite_num(nh.get("platt_a")) and float(nh["platt_a"]) < 0.35
            and is_finite_num(nh.get("llss_oof")) and float(nh["llss_oof"]) < 0.0
        )
        rec.record(probe, "oof_platt_slope_guard_canary", ok, f"passed={g.get('passed')} flags={fl} nh={nh}")

    # S6: missing v_r fails closed (20 Co-op games with v_r=[])
    s6_specs = [(i < 16, [], 9351 + i) for i in range(20)]
    s6_in = write_json(tmp / "s6_missing_vr.json", _synth_coop_master("missing_vr_fails_closed", 9351, s6_specs, row_overrides={"rounds_played": 2}))
    _, sc, err = _run_score_cli(paths, "missing_vr_fails_closed", "coop_std", s6_in, tmp / "s6_sc.json")
    if sc is None:
        rec.record(probe, "missing_vr_fails_closed", False, str(err))
    else:
        nh, g, fl = sc.get("net_health", {}), sc.get("gates", {}), sc.get("flags", [])
        ok = (
            g.get("passed") is False
            and "stale_net" in g.get("failed", [])
            and "missing_vr_traces" in fl
            and nh.get("platt_applied") is False
        )
        rec.record(probe, "missing_vr_fails_closed", ok, f"passed={g.get('passed')} failed={g.get('failed')} flags={fl} nh={nh}")

    # Blind constant canaries (auc==0.5, bss<=0.0 despite low ECE/Brier)
    for tag, mode_c, n_games, n_wins, v_const in (
        ("blind_const_coop_std_090", "coop_std", 50, 44, 0.90),
        ("blind_const_coop_hard_065", "coop_hard", 40, 26, 0.65),
    ):
        specs = [(i < n_wins, [v_const, v_const], 9371 + i) for i in range(n_games)]
        cin = write_json(tmp / f"{tag}.json", _synth_coop_master(tag, 9371, specs))
        _, sc, err = _run_score_cli(paths, tag, mode_c, cin, tmp / f"{tag}_sc.json")
        if sc is None:
            rec.record(probe, tag, False, str(err))
        else:
            nh, g, fl = sc.get("net_health", {}), sc.get("gates", {}), sc.get("flags", [])
            ok = (
                g.get("passed") is False
                and "stale_net" in g.get("failed", [])
                and "stale_net" in fl
                and nh.get("platt_applied") is False
                and is_finite_num(nh.get("auc")) and abs(float(nh["auc"]) - 0.5) <= TOL
                and is_finite_num(nh.get("bss")) and float(nh["bss"]) <= 0.0 + TOL
            )
            rec.record(probe, tag, ok, f"passed={g.get('passed')} flags={fl} nh={nh}")

    # Inverted signal canary (platt_a < 0.35 -> stale_net, platt_applied=False)
    inv_specs = [(i < 20, [0.20, 0.20] if i < 20 else [0.80, 0.80], 9431 + i) for i in range(40)]
    inv_in = write_json(tmp / "inverted_signal.json", _synth_coop_master("inverted_signal", 9431, inv_specs))
    _, sc, err = _run_score_cli(paths, "inverted_signal", "coop_std", inv_in, tmp / "inverted_sc.json")
    if sc is None:
        rec.record(probe, "inverted_signal_canary", False, str(err))
    else:
        nh, g, fl = sc.get("net_health", {}), sc.get("gates", {}), sc.get("flags", [])
        ok = (
            g.get("passed") is False
            and "stale_net" in g.get("failed", [])
            and "stale_net" in fl
            and nh.get("platt_applied") is False
            and is_finite_num(nh.get("platt_a")) and float(nh["platt_a"]) < 0.35
        )
        rec.record(probe, "inverted_signal_canary", ok, f"passed={g.get('passed')} flags={fl} nh={nh}")

    # S3: Schema rejection canary (0-seed empty rows with --append-ledger, clean ERROR: without Traceback)
    empty_in = write_json(tmp / "empty_eval.json", {"ruleset": "empty", "ruleset_config": coop_ruleset(15, 6, "empty"), "policy": "master", "seed_start": 1, "seed_end": 0, "rows": []})
    tmp_ledger = tmp / "untouched_ledger.jsonl"
    proc, _, _ = _run_score_cli(paths, "canary_empty", "coop_std", empty_in, tmp / "empty_sc.json", extra_args=["--append-ledger", str(tmp_ledger)])
    err_txt = proc.stderr or ""
    ok = (
        proc.returncode == 1
        and "ERROR:" in err_txt
        and "n_seeds" in err_txt
        and "Traceback" not in err_txt
        and not tmp_ledger.exists()
    )
    rec.record(probe, "schema_reject_empty_rows", ok, f"rc={proc.returncode} ledger_untouched={not tmp_ledger.exists()} has_ERROR={'ERROR:' in err_txt} has_n_seeds={'n_seeds' in err_txt} has_tb={'Traceback' in err_txt} msg={tail_output(proc, 140)!r}")

    # Degeneracy canaries (clean v_r with AUC=AUC_late=0.90 so stale_net does NOT mask them)
    clean_specs = _synth_discrim_specs(9801, 0.10, 0.90)
    good_tr = [0.80, 0.76, 0.70, 0.60, 5, 1.2, 2]
    degen_cases = [
        ("degen_qcas_drop", "qcas_drop", [good_tr, [0.80, 0.76, 0.70, -1.0, 5, 1.2, 2]], None),
        ("degen_fpu_fallback", "fpu_fallback", [good_tr] * 5, {"n_cas_fpu_fallback": 4}),
        ("degen_action_collapse", "action_collapse", [good_tr, [0.80, 0.76, 0.70, 0.60, 5, 0.01, 2], [0.80, 0.76, 0.70, 0.60, 5, 0.01, 2]], None),
        ("degen_qcas_gt_qbest", "qcas_gt_qbest", [good_tr] * 4 + [[0.70, 0.65, 0.60, 0.75, 5, 1.2, 2]], None),
    ]
    for tag, flag_name, tr, overrides in degen_cases:
        din = write_json(tmp / f"{tag}.json", _synth_coop_master(tag, 9801, clean_specs, step_traces=tr, row_overrides=overrides))
        _, sc, err = _run_score_cli(paths, tag, "coop_std", din, tmp / f"{tag}_sc.json")
        if sc is None:
            rec.record(probe, tag, False, str(err))
        else:
            g, fl = sc.get("gates", {}), sc.get("flags", [])
            ok = g.get("passed") is False and flag_name in g.get("failed", []) and flag_name in fl
            rec.record(probe, tag, ok, f"passed={g.get('passed')} has_flag={flag_name in fl} failed={g.get('failed')} flags={fl}")

    # Dominated Wave 10 canary
    if not ledger_entries:
        rec.skip(probe, "rank_wave10_vs_dominated", "no ledger entries loaded")
    else:
        base = json.loads(json.dumps(ledger_entries[0]))
        dom = json.loads(json.dumps(base))
        dom["id"] = "canary_dominated"
        dom["gates"] = {"passed": False, "failed": ["w_master", "unwin"]}
        dom["tchebycheff_loss"] = round(float(base.get("tchebycheff_loss", 0.0)) + 1.0, 6)
        dom["pillars"] = [0.1] * 5
        dom["pareto_rank"] = None
        base_p = write_json(tmp / "rank_base.json", base)
        dom_p = write_json(tmp / "rank_dom.json", dom)
        details = []
        all_ok = True
        for label, files in [("base_first", [base_p, dom_p]), ("dom_first", [dom_p, base_p])]:
            ranked, rerr = _run_rank_cli(paths, files)
            if ranked is None:
                all_ok = False
                details.append(f"{label}: {rerr}")
                continue
            ids = [x.get("id") for x in ranked]
            ranks = [x.get("pareto_rank") for x in ranked]
            passed = [x.get("gates", {}).get("passed") for x in ranked]
            if not (ids == [base["id"], "canary_dominated"] and ranks == [1, None] and passed == [True, False]):
                all_ok = False
            details.append(f"{label}: ids={ids} ranks={ranks} passed={passed}")
        rec.record(probe, "rank_wave10_vs_dominated", all_ok, "; ".join(details))

    # H6: Anti-alphabetical 6-candidate ranking canary across 6 distinct permutations
    h6_cards = [
        {"id": "z_best", "mode": "coop_std", "gates": {"passed": True, "failed": []}, "pillars": [0.90] * 5, "pareto_rank": None, "tchebycheff_loss": 0.125},
        {"id": "a_second", "mode": "coop_std", "gates": {"passed": True, "failed": []}, "pillars": [0.95, 0.80, 0.90, 0.90, 0.90], "pareto_rank": None, "tchebycheff_loss": 0.2225},
        {"id": "m_third", "mode": "coop_std", "gates": {"passed": True, "failed": []}, "pillars": [0.98, 0.75, 0.90, 0.90, 0.90], "pareto_rank": None, "tchebycheff_loss": 0.2685},
        {"id": "b_dom", "mode": "coop_std", "gates": {"passed": True, "failed": []}, "pillars": [0.70] * 5, "pareto_rank": None, "tchebycheff_loss": 0.375},
        {"id": "c_fail_small", "mode": "coop_std", "gates": {"passed": False, "failed": ["w_master"]}, "skill": {"w_master": 0.78}, "pillars": [0.99] * 5, "pareto_rank": None, "tchebycheff_loss": 0.0125},
        {"id": "d_fail_stale", "mode": "coop_std", "gates": {"passed": False, "failed": ["stale_net"]}, "skill": {"w_master": 0.85}, "pillars": [0.99] * 5, "pareto_rank": None, "tchebycheff_loss": 0.0125},
    ]
    h6_paths = {c["id"]: write_json(tmp / f"h6_{c['id']}.json", c) for c in h6_cards}
    exp_ids = ["z_best", "a_second", "m_third", "b_dom", "c_fail_small", "d_fail_stale"]
    exp_ranks = [1, 1, 1, 2, None, None]
    perms = [
        ("fwd", exp_ids),
        ("rev", list(reversed(exp_ids))),
        ("alpha", sorted(exp_ids)),
        ("rot2", exp_ids[2:] + exp_ids[:2]),
        ("interleave", ["c_fail_small", "m_third", "d_fail_stale", "a_second", "b_dom", "z_best"]),
        ("shuffled", ["b_dom", "d_fail_stale", "z_best", "c_fail_small", "m_third", "a_second"]),
    ]
    bad_perms = []
    for label, order in perms:
        ranked, rerr = _run_rank_cli(paths, [h6_paths[k] for k in order])
        if ranked is None:
            bad_perms.append(f"{label}:{rerr}")
            continue
        ids = [x.get("id") for x in ranked]
        ranks = [x.get("pareto_rank") for x in ranked]
        if ids != exp_ids or ranks != exp_ranks:
            bad_perms.append(f"{label}:ids={ids},ranks={ranks}")
    rec.record(probe, "h6_anti_alpha_rank_6perms", not bad_perms, f"perms=6 exp_ids={exp_ids} exp_ranks={exp_ranks} bad={bad_perms}")


def probe2b_v3_canaries(
    paths: Paths,
    rec: Recorder,
    tmp: pathlib.Path,
    ledger_entries: list[dict[str, Any]],
    p1_artifacts: dict[str, Any],
) -> None:
    probe = "probe2b"
    by_id = {e.get("id"): e for e in ledger_entries if isinstance(e, dict)}

    # Reference baseline gates (only when IDs exist in ledger)
    ref_found = 0
    if "wave10_coop_std" in by_id:
        ref_found += 1
        g = by_id["wave10_coop_std"].get("gates", {})
        rec.record(probe, "ref_gate_wave10_coop_std", g.get("passed") is True, f"passed={g.get('passed')} failed={g.get('failed')}")
    if "wave10_coop_hard" in by_id:
        ref_found += 1
        g = by_id["wave10_coop_hard"].get("gates", {})
        rec.record(probe, "ref_gate_wave10_coop_hard", g.get("passed") is True, f"passed={g.get('passed')} failed={g.get('failed')}")
    if "wave10_grem_10m" in by_id:
        ref_found += 1
        g = by_id["wave10_grem_10m"].get("gates", {})
        req_fails = {"b_1v3", "d_grem", "asym_agency", "ambush", "subset_gap", "dead_helper"}
        got_fails = set(g.get("failed", []))
        missing = sorted(req_fails - got_fails)
        rec.record(probe, "ref_gate_wave10_grem_10m", g.get("passed") is False and not missing, f"passed={g.get('passed')} failed={sorted(got_fails)} missing_req={missing}")
    if ref_found == 0:
        rec.skip(probe, "ref_baseline_gates", "no wave10 reference IDs in ledger")

    # Real 18M/2C ranking canary
    imp_path = p1_artifacts.get("imp_18m2c_path")
    if "wave10_coop_std" not in by_id:
        rec.skip(probe, "rank_wave10_vs_real_18m2c", "wave10_coop_std not in ledger")
    else:
        if imp_path is None or not pathlib.Path(imp_path).exists():
            _, _, imp_path, _ = run_coop_eval(
                paths, tmp, "p2b_imp18", coop_ruleset(18, 2, "omb_coop_impossible"), 5001, 5020, sims=40, expectimax=1, threads=4
            )
        imp_sc_path = tmp / "canary_18m2c_scorecard.json"
        _, imp_sc, err = _run_score_cli(paths, "canary_18m2c", "coop_std", pathlib.Path(imp_path), imp_sc_path)
        if imp_sc is None:
            rec.record(probe, "rank_wave10_vs_real_18m2c", False, f"score failed: {err}")
        else:
            w10_p = write_json(tmp / "w10_coop_std_card.json", by_id["wave10_coop_std"])
            details = []
            all_ok = True
            for label, files in [("w10_first", [w10_p, imp_sc_path]), ("imp_first", [imp_sc_path, w10_p])]:
                ranked, rerr = _run_rank_cli(paths, files)
                if ranked is None:
                    all_ok = False
                    details.append(f"{label}: {rerr}")
                    continue
                ids = [x.get("id") for x in ranked]
                ranks = [x.get("pareto_rank") for x in ranked]
                passed = [x.get("gates", {}).get("passed") for x in ranked]
                if not (ids == ["wave10_coop_std", "canary_18m2c"] and ranks == [1, None] and passed == [True, False]):
                    all_ok = False
                details.append(f"{label}: ids={ids} ranks={ranks} passed={passed}")
            rec.record(probe, "rank_wave10_vs_real_18m2c", all_ok, "; ".join(details))

    # Co-op Platt-isolation canary (ECE=0.11, AUC=AUC_late=0.90)
    step_tr = [
        [0.80, 0.76, 0.70, 0.60, 5, 1.2, 2],
        [0.70, 0.695, 0.695, 0.70, 3, 0.4, 1],
        [0.90, 0.90, 0.90, 0.50, 1, 0.0, 0],
    ]
    iso_specs = _synth_discrim_specs(9501, 0.21, 0.79)
    iso_payload = _synth_coop_master("canary_platt_iso", 9501, iso_specs, step_traces=step_tr)
    iso_labels = [1.0 if w else 0.0 for w, _, _ in iso_specs]
    iso_seeds = [s for _, _, s in iso_specs]
    raw_vr = [vr for _, vr, _ in iso_specs]
    raw_susp = compute_drama(raw_vr, iso_labels, is_1v3=False)["susp"]
    oof_susp = compute_drama(evaluate_health_side(raw_vr, iso_labels, iso_seeds)["oof_v"], iso_labels, is_1v3=False)["susp"]
    raw_tm = compute_trace_metrics([t for r in iso_payload["rows"] for t in r["step_traces"]], 0.03)
    iso_in = write_json(tmp / "canary_platt_iso.json", iso_payload)
    _, sc, err = _run_score_cli(paths, "canary_platt_iso", "coop_std", iso_in, tmp / "canary_platt_iso_sc.json")
    if sc is None:
        rec.record(probe, "platt_isolation_canary", False, str(err))
    else:
        nh, fl, dr, ag = sc.get("net_health", {}), sc.get("flags", []), sc.get("drama", {}), sc.get("agency", {})
        step_map = [("dilemma_t", raw_tm["dilemma"]), ("triv", raw_tm["triv"]), ("lookahead_q", raw_tm["lookahead_q"]), ("b_eff", raw_tm["b_eff"]), ("cushion", raw_tm["cushion"])]
        step_diffs = [f"{k}:{ag.get(k)}!={ev:.6f}" for k, ev in step_map if not is_finite_num(ag.get(k)) or abs(float(ag[k]) - ev) > TOL]
        ok = (
            nh.get("platt_applied") is True
            and is_finite_num(nh.get("ece")) and abs(float(nh["ece"]) - 0.11) <= TOL
            and "mild_calibration_drift" in fl and "stale_net" not in fl
            and is_finite_num(dr.get("susp")) and abs(float(dr["susp"]) - oof_susp) <= TOL and abs(float(dr["susp"]) - raw_susp) > 1e-4
            and not step_diffs
        )
        rec.record(probe, "platt_isolation_canary", ok, f"ece={nh.get('ece')} platt={nh.get('platt_applied')} flags={fl} susp={dr.get('susp')}(oof={oof_susp:.6f},raw={raw_susp:.6f}) step_diffs={step_diffs}")

    # Co-op smooth-Platt canary (ECE=0.06, AUC=AUC_late=0.90)
    sm_specs = _synth_discrim_specs(9601, 0.16, 0.84)
    sm_in = write_json(tmp / "canary_platt_smooth.json", _synth_coop_master("canary_platt_smooth", 9601, sm_specs, step_traces=step_tr))
    _, sc, err = _run_score_cli(paths, "canary_platt_smooth", "coop_std", sm_in, tmp / "canary_platt_smooth_sc.json")
    if sc is None:
        rec.record(probe, "platt_smooth_ece006_canary", False, str(err))
    else:
        nh, fl = sc.get("net_health", {}), sc.get("flags", [])
        ok = nh.get("platt_applied") is True and is_finite_num(nh.get("ece")) and abs(float(nh["ece"]) - 0.06) <= TOL and fl == []
        rec.record(probe, "platt_smooth_ece006_canary", ok, f"ece={nh.get('ece')} platt={nh.get('platt_applied')} flags={fl}")

    # H4-1v3: full 2x2 stale_net matrix + grem-side drift + 1v3 Platt step-trace isolation
    clean_p, drift_p, stale_p = (0.10, 0.90), (0.21, 0.79), (0.30, 0.70)
    matrix_cases = [
        ("h4_1v3_clean_clean", clean_p, clean_p, False, False),
        ("h4_1v3_stale_clean", stale_p, clean_p, True, False),
        ("h4_1v3_clean_stale", clean_p, stale_p, True, False),
        ("h4_1v3_stale_stale", stale_p, stale_p, True, False),
    ]
    for tag, tp, gp, exp_stale, exp_platt in matrix_cases:
        mp, _, _ = _synth_grem_matrix_master(tag, tp, gp)
        min_p = write_json(tmp / f"{tag}.json", mp)
        _, sc, err = _run_score_cli(paths, tag, "1v3_gremlin", min_p, tmp / f"{tag}_sc.json")
        if sc is None:
            rec.record(probe, tag, False, str(err))
        else:
            nh, g, fl = sc.get("net_health", {}), sc.get("gates", {}), sc.get("flags", [])
            has_stale = ("stale_net" in g.get("failed", [])) and ("stale_net" in fl)
            ok = has_stale == exp_stale and nh.get("platt_applied") is exp_platt
            rec.record(probe, tag, ok, f"stale={has_stale}(exp={exp_stale}) platt={nh.get('platt_applied')}(exp={exp_platt}) ece_t={nh.get('ece_t')} ece_g={nh.get('ece_g')}")

    # 1v3 grem-side drift (ece_t=0.0, ece_g=0.11)
    gd_payload, _, _ = _synth_grem_matrix_master("grem_side_drift", clean_p, drift_p)
    gd_in = write_json(tmp / "canary_grem_drift.json", gd_payload)
    _, sc, err = _run_score_cli(paths, "canary_grem_drift", "1v3_gremlin", gd_in, tmp / "canary_grem_drift_sc.json")
    if sc is None:
        rec.record(probe, "grem_side_drift_canary", False, str(err))
    else:
        nh, fl = sc.get("net_health", {}), sc.get("flags", [])
        et, eg = nh.get("ece_t"), nh.get("ece_g")
        ok = (
            nh.get("platt_applied") is True
            and is_finite_num(et) and float(et) <= TOL
            and is_finite_num(eg) and abs(float(eg) - 0.11) <= TOL
            and "mild_calibration_drift" in fl and "stale_net" not in fl
        )
        rec.record(probe, "grem_side_drift_canary", ok, f"ece_t={et} ece_g={eg} platt={nh.get('platt_applied')} flags={fl}")

    # 1v3 Platt step-trace isolation (team drift=0.11, grem drift=0.11)
    gi_payload, gi_tt, gi_gt = _synth_grem_matrix_master("h4_1v3_platt_iso", drift_p, drift_p)
    gi_labels = [1.0 if bool(r["won"]) else 0.0 for r in gi_payload["rows"]]
    gi_vr = [r["v_r"] for r in gi_payload["rows"]]
    gi_seeds = [int(r["seed"]) for r in gi_payload["rows"]]
    gi_raw_susp = compute_drama(gi_vr, gi_labels, is_1v3=True)["susp"]
    gi_oof_susp = compute_drama(evaluate_health_side(gi_vr, gi_labels, gi_seeds)["oof_v"], gi_labels, is_1v3=True)["susp"]
    gi_tm = compute_trace_metrics(gi_tt, 0.04)
    gi_gm = compute_trace_metrics(gi_gt, 0.04)
    gi_pm = compute_trace_metrics(gi_tt + gi_gt, 0.04)
    gi_in = write_json(tmp / "h4_1v3_platt_iso.json", gi_payload)
    _, sc, err = _run_score_cli(paths, "h4_1v3_platt_iso", "1v3_gremlin", gi_in, tmp / "h4_1v3_platt_iso_sc.json")
    if sc is None:
        rec.record(probe, "h4_1v3_platt_step_isolation", False, str(err))
    else:
        nh, fl, dr, ag = sc.get("net_health", {}), sc.get("flags", []), sc.get("drama", {}), sc.get("agency", {})
        checks = [("dilemma_t", gi_tm["dilemma"]), ("dilemma_g", gi_gm["dilemma"]), ("lookahead_q", gi_pm["lookahead_q"]), ("cushion", gi_tm["cushion"])]
        sdiffs = [f"{k}:{ag.get(k)}!={ev:.6f}" for k, ev in checks if not is_finite_num(ag.get(k)) or abs(float(ag[k]) - ev) > TOL]
        ok = (
            nh.get("platt_applied") is True
            and "mild_calibration_drift" in fl and "stale_net" not in fl
            and is_finite_num(dr.get("susp")) and abs(float(dr["susp"]) - gi_oof_susp) <= TOL and abs(float(dr["susp"]) - gi_raw_susp) > 1e-4
            and not sdiffs
        )
        rec.record(probe, "h4_1v3_platt_step_isolation", ok, f"platt={nh.get('platt_applied')} susp={dr.get('susp')}(oof={gi_oof_susp:.6f},raw={gi_raw_susp:.6f}) step_diffs={sdiffs}")

    # H5: fold-imbalanced 50-game seed % 5 OOF Platt canary
    h5_specs: list[tuple[bool, list[float], int]] = []
    # seeds 1000..1049; fold 0: 9W/1L, fold 1: 1W/9L, folds 2..4: 5W/5L => 25W/25L
    for f in range(5):
        n_w = {0: 9, 1: 1, 2: 5, 3: 5, 4: 5}[f]
        for k in range(10):
            seed = 1000 + 5 * k + f
            won = k < n_w
            # slight controlled errors for AUC~0.88 & ECE=0.11
            flip_err = (f == 0 and k == 0) or (f == 0 and k == 9) or (f == 1 and k == 0) or (f == 1 and k == 9) or (f == 2 and k in (0, 9))
            v = (0.21 if won else 0.79) if flip_err else (0.79 if won else 0.21)
            h5_specs.append((won, [v, v], seed))
    h5_payload = _synth_coop_master("h5_fold_imbal", 1000, h5_specs, step_traces=step_tr)
    h5_labels = [1.0 if w else 0.0 for w, _, _ in h5_specs]
    h5_vr = [vr for _, vr, _ in h5_specs]
    h5_seeds = [s for _, _, s in h5_specs]
    h5_health = evaluate_health_side(h5_vr, h5_labels, h5_seeds)
    h5_oof_susp = compute_drama(h5_health["oof_v"], h5_labels, is_1v3=False)["susp"]
    # full-sample in-sample Platt
    ins_x = [_logit(v) for vr in h5_vr for v in vr]
    ins_y = [y for vr, y in zip(h5_vr, h5_labels) for _ in vr]
    ia, ib = fit_platt_newton(ins_x, ins_y, reg=1e-4)
    ins_vr = [[_sigmoid(ia * _logit(v) + ib) for v in vr] for vr in h5_vr]
    h5_ins_susp = compute_drama(ins_vr, h5_labels, is_1v3=False)["susp"]

    h5_rev = json.loads(json.dumps(h5_payload))
    h5_rev["rows"] = list(reversed(h5_rev["rows"]))
    h5_shuf = json.loads(json.dumps(h5_payload))
    rng = random.Random(2026)
    rng.shuffle(h5_shuf["rows"])
    h5_outs = []
    h5_err = None
    for lbl, pl in (("orig", h5_payload), ("rev", h5_rev), ("shuf", h5_shuf)):
        ip = write_json(tmp / f"h5_{lbl}.json", pl)
        _, sc, err = _run_score_cli(paths, "h5_fold_imbal", "coop_std", ip, tmp / f"h5_{lbl}_sc.json")
        if sc is None:
            h5_err = f"{lbl}:{err}"
            break
        h5_outs.append(sc)
    if h5_err or len(h5_outs) != 3:
        rec.record(probe, "h5_fold_imbal_seed_mod5_oof", False, str(h5_err))
    else:
        sc0 = h5_outs[0]
        sc_susp = sc0.get("drama", {}).get("susp")
        inv_ok = (sc0 == h5_outs[1]) and (sc0 == h5_outs[2])
        oof_diff_ins = abs(h5_oof_susp - h5_ins_susp)
        ok = (
            inv_ok
            and sc0.get("net_health", {}).get("platt_applied") is True
            and is_finite_num(sc_susp)
            and abs(float(sc_susp) - h5_oof_susp) <= TOL
            and oof_diff_ins > 1e-4
        )
        rec.record(
            probe,
            "h5_fold_imbal_seed_mod5_oof",
            ok,
            f"inv={inv_ok} platt={sc0.get('net_health', {}).get('platt_applied')} susp={sc_susp}(oof={h5_oof_susp:.6f},insample={h5_ins_susp:.6f},delta={oof_diff_ins:.6f})",
        )

    # S8: stride-5 seed fold fallback canary (40 games, all seeds 0 mod 5)
    s8_specs: list[tuple[bool, list[float], int]] = []
    # Bucket A: 16W/4L (emp=0.80) at 0.91 => bias +0.11; Bucket B: 4W/16L (emp=0.20) at 0.31 => bias +0.11
    # ECE=0.11, AUC=AUC_late=0.80, Brier=0.1721, bss_raw=0.3116 => platt_applied=True
    for j in range(20):
        s8_specs.append((j not in (0, 6, 12, 18), [0.91, 0.91], 1000 + 5 * j))
    for j in range(20):
        s8_specs.append((j in (1, 7, 13, 19), [0.31, 0.31], 1100 + 5 * j))
    s8_raw_susp = compute_drama([vr for _, vr, _ in s8_specs], [1.0 if w else 0.0 for w, _, _ in s8_specs], is_1v3=False)["susp"]
    s8_in = write_json(tmp / "s8_stride5.json", _synth_coop_master("stride5_seed_fold", 1000, s8_specs, step_traces=step_tr))
    _, sc, err = _run_score_cli(paths, "stride5_seed_fold", "coop_std", s8_in, tmp / "s8_sc.json")
    if sc is None:
        rec.record(probe, "stride5_seed_fold_canary", False, str(err))
    else:
        nh, dr = sc.get("net_health", {}), sc.get("drama", {})
        sc_susp = dr.get("susp")
        ok = (
            nh.get("platt_applied") is True
            and is_finite_num(sc_susp)
            and abs(float(sc_susp) - s8_raw_susp) > 1e-3
        )
        rec.record(probe, "stride5_seed_fold_canary", ok, f"platt={nh.get('platt_applied')} susp={sc_susp}(raw={s8_raw_susp:.6f},delta={abs(float(sc_susp)-s8_raw_susp) if is_finite_num(sc_susp) else -1:.6f}) nh={nh}")

    # H9: live 4-seed eval-and-score for BOTH coop_std and 1v3_gremlin
    coop_cfg_p = write_json(tmp / "h9_coop_cfg.json", coop_ruleset(15, 6, "crunch3_only_final", difficulty="STANDARD", event_draw_on_clock_remaining=3))
    coop_raw_dir = tmp / "h9_coop_raw"
    coop_sc_p = tmp / "h9_coop_sc.json"
    pc = run_cmd([
        sys.executable, str(paths.scorecard_cli), "eval-and-score",
        "--id", "h9_coop_4s", "--mode", "coop_std",
        "--model", str(paths.coop_model), "--ruleset-json", str(coop_cfg_p),
        "--master-sims", "20", "--oracle-beam1", "50", "--oracle-beam2", "0",
        "--seed-start", "1001", "--seed-end", "1004", "--threads", "4",
        "--raw-dir", str(coop_raw_dir), "--out", str(coop_sc_p),
    ])
    if pc.returncode != 0 or not coop_sc_p.exists():
        rec.record(probe, "h9_eval_and_score_coop_4s", False, f"rc={pc.returncode} {tail_output(pc)}")
    else:
        sc, err = try_load_json(coop_sc_p)
        if sc is None:
            rec.record(probe, "h9_eval_and_score_coop_4s", False, f"JSON err: {err}")
        else:
            rdir = coop_raw_dir if (coop_raw_dir / "master.json").exists() else (coop_raw_dir / "h9_coop_4s")
            try:
                _, diffs = recompute_full_scorecard(rdir, sc, min_sims=20, paths=paths, entry_id="h9_coop_4s")
                rec.record(probe, "h9_eval_and_score_coop_4s", not diffs, f"raw_dir={rdir.name} diffs={diffs}")
            except Exception as exc:
                rec.record(probe, "h9_eval_and_score_coop_4s", False, f"recount exc: {exc}")

    grem_cfg_p = write_json(tmp / "h9_grem_cfg.json", grem_config(10))
    grem_raw_dir = tmp / "h9_grem_raw"
    grem_sc_p = tmp / "h9_grem_sc.json"
    pg = run_cmd([
        sys.executable, str(paths.scorecard_cli), "eval-and-score",
        "--id", "h9_grem_4s", "--mode", "1v3_gremlin",
        "--model", str(paths.grem_model), "--config-json", str(grem_cfg_p),
        "--master-sims", "20", "--seed-start", "1001", "--seed-end", "1004",
        "--threads", "4", "--raw-dir", str(grem_raw_dir), "--out", str(grem_sc_p),
    ])
    if pg.returncode != 0 or not grem_sc_p.exists():
        rec.record(probe, "h9_eval_and_score_grem_4s", False, f"rc={pg.returncode} {tail_output(pg)}")
    else:
        sc, err = try_load_json(grem_sc_p)
        if sc is None:
            rec.record(probe, "h9_eval_and_score_grem_4s", False, f"JSON err: {err}")
        else:
            rdir = grem_raw_dir if (grem_raw_dir / "master_master.json").exists() else (grem_raw_dir / "h9_grem_4s")
            try:
                _, diffs = recompute_full_scorecard(rdir, sc, min_sims=20, paths=paths, entry_id="h9_grem_4s")
                rec.record(probe, "h9_eval_and_score_grem_4s", not diffs, f"raw_dir={rdir.name} diffs={diffs}")
            except Exception as exc:
                rec.record(probe, "h9_eval_and_score_grem_4s", False, f"recount exc: {exc}")

    # N2 + S5: compare CLI canaries (exact bootstrap alpha=0.01 + disjoint-seed rejection)
    wins_a = [1] * 15 + [0] * 2 + [1] * 10 + [0] * 10
    wins_b = [0] * 15 + [1] * 2 + [1] * 10 + [0] * 10
    cmp_a = write_json(tmp / "cmp_a.json", {"seed_wins": wins_a})
    cmp_b = write_json(tmp / "cmp_b.json", {"seed_wins": wins_b})
    p1 = run_cmd([sys.executable, str(paths.scorecard_cli), "compare", str(cmp_a), str(cmp_b)])
    p2 = run_cmd([sys.executable, str(paths.scorecard_cli), "compare", str(cmp_a), str(cmp_b)])
    psw = run_cmd([sys.executable, str(paths.scorecard_cli), "compare", str(cmp_b), str(cmp_a)])
    pzd = run_cmd([sys.executable, str(paths.scorecard_cli), "compare", str(cmp_a), str(cmp_a)])
    p5 = run_cmd([sys.executable, str(paths.scorecard_cli), "compare", "--num-comparisons", "5", str(cmp_a), str(cmp_b)])
    cmp_dj_a = write_json(tmp / "cmp_dj_a.json", {"seed_start": 1, "seed_end": 4, "seed_wins": [1, 0, 1, 0]})
    cmp_dj_b = write_json(tmp / "cmp_dj_b.json", {"seed_start": 9001, "seed_end": 9004, "seed_wins": [1, 0, 1, 0]})
    pdj = run_cmd([sys.executable, str(paths.scorecard_cli), "compare", str(cmp_dj_a), str(cmp_dj_b)])
    bad_p = next((p for p in (p1, p2, psw, pzd, p5) if p.returncode != 0), None)
    if bad_p is not None:
        rec.record(probe, "compare_cli_canaries", False, f"rcs={[p.returncode for p in (p1, p2, psw, pzd, p5)]} {tail_output(bad_p)}")
    else:
        d1, e1 = try_loads_strict(p1.stdout)
        d2, e2 = try_loads_strict(p2.stdout)
        dsw, esw = try_loads_strict(psw.stdout)
        dzd, ezd = try_loads_strict(pzd.stdout)
        d5, e5 = try_loads_strict(p5.stdout)
        if any(d is None for d in (d1, d2, dsw, dzd, d5)):
            rec.record(probe, "compare_cli_canaries", False, f"JSON errs={(e1, e2, esw, ezd, e5)}")
        else:
            exp_p = 2.0 * (math.comb(17, 0) + math.comb(17, 1) + math.comb(17, 2)) / (2 ** 17)
            exp_diff = 13.0 / 37.0
            mc1, bc1 = d1["mcnemar"], d1["bootstrap_ci_95"]
            mcsw, bcsw = dsw["mcnemar"], dsw["bootstrap_ci_95"]
            mczd = dzd["mcnemar"]
            exp_p5 = min(1.0, 5.0 * float(mc1["p_value"]))
            # Independent paired bootstrap CI at alpha=0.01 (seed=42, n_boot=2000)
            pdiffs = [a - b for a, b in zip(wins_a, wins_b)]
            n_d = len(pdiffs)
            rng_b = random.Random(42)
            boot_means = sorted(
                sum(pdiffs[rng_b.randrange(n_d)] for _ in range(n_d)) / n_d for _ in range(2000)
            )
            alpha_adj = 0.01
            exp_lo_adj = boot_means[math.floor((alpha_adj / 2.0) * (2000 - 1))]
            exp_hi_adj = boot_means[math.ceil((1.0 - alpha_adj / 2.0) * (2000 - 1))]
            bca = d5["bootstrap_ci_adj"]
            w_adj = float(bca["ci_high"]) - float(bca["ci_low"])
            w_95 = float(bc1["ci_high"]) - float(bc1["ci_low"])
            dj_err = pdj.stderr or ""
            dj_ok = pdj.returncode == 1 and "ERROR:" in dj_err and "Traceback" not in dj_err
            ok = (
                d1 == d2
                and mc1["n10"] == 15 and mc1["n01"] == 2
                and abs(float(mc1["p_value"]) - exp_p) <= 1e-6
                and abs(float(bc1["mean_diff"]) - exp_diff) <= 1e-6
                and float(bc1["ci_low"]) < float(bc1["ci_high"])
                and abs(float(mcsw["diff"]) + float(mc1["diff"])) <= 1e-6
                and abs(float(bcsw["mean_diff"]) + float(bc1["mean_diff"])) <= 1e-6
                and abs(float(mcsw["p_value"]) - float(mc1["p_value"])) <= 1e-6
                and mczd["n10"] == 0 and mczd["n01"] == 0 and abs(float(mczd["p_value"]) - 1.0) <= 1e-6
                and abs(float(d5["p_value_adj"]) - exp_p5) <= 1e-6
                and abs(float(bca["alpha"]) - 0.01) <= 1e-9
                and abs(float(bca["ci_low"]) - exp_lo_adj) <= 1e-6
                and abs(float(bca["ci_high"]) - exp_hi_adj) <= 1e-6
                and w_adj > w_95
                and d5["significant"] is (exp_p5 < 0.05)
                and dj_ok
            )
            rec.record(
                probe,
                "compare_cli_canaries",
                ok,
                f"det={d1==d2} n10/n01={mc1['n10']}/{mc1['n01']} p={mc1['p_value']:.6f} swap_ok={abs(float(mcsw['diff'])+float(mc1['diff']))<=1e-6} "
                f"zd_p={mczd['p_value']} p_adj5={d5['p_value_adj']:.6f} ci_adj=[{bca['ci_low']:.6f},{bca['ci_high']:.6f}](exp=[{exp_lo_adj:.6f},{exp_hi_adj:.6f}]) "
                f"wider={w_adj>w_95} dj_ok={dj_ok}({tail_output(pdj, 80) if not dj_ok else 'rc=1'})",
            )

    # support_gate.py CLI canaries (pass fixture paths directly without reading tests/)
    sg_cases = [
        ("sg_coop_baseline", "coop_std", coop_ruleset(15, 6, "crunch3_only_final", event_draw_on_clock_remaining=3), paths.coop_manifest, None, 0, "IN_SUPPORT", True, 0.0),
        ("sg_wave5_pair", "coop_std", coop_ruleset(15, 6, "w5_pair", one_more_thing=True, baton_pass=True), paths.coop_manifest, None, 2, "COLLIDING_FEATURES", False, None),
        ("sg_w5_vs_tracka", "coop_std", coop_ruleset(15, 6, "w5_ta", baton_pass=True, zone_blocked_lockout=True), paths.coop_manifest, None, 2, "COLLIDING_FEATURES", False, None),
        ("sg_coop_unencoded", "coop_std", coop_ruleset(15, 6, "unenc_c", max_blocked_meltdown=5), paths.coop_manifest, None, 2, "UNENCODED_BLIND", False, None),
        ("sg_grem_unencoded", "1v3_gremlin", grem_config(10, box_aviel=False), paths.grem_manifest, None, 2, "UNENCODED_BLIND", False, None),
        ("sg_coop_extrapolated", "coop_std", coop_ruleset(19, 6, "extrap"), paths.coop_manifest, None, 0, "EXTRAPOLATED_VISIBLE", True, None),
        ("sg_fiddliness_budget", "coop_std", coop_ruleset(15, 6, "fid", telegraphed_next_event=True), paths.coop_manifest, 1.0, 2, None, False, None),
    ]
    for name, smode, cfg_obj, man, max_c, exp_rc, exp_status, exp_ok, exp_cost in sg_cases:
        cp = write_json(tmp / f"{name}.json", cfg_obj)
        proc, data, err = _run_support_cli(paths, smode, cp, man, max_cost=max_c)
        if data is None:
            rec.record(probe, name, False, f"rc={proc.returncode} JSON err={err} {tail_output(proc, 120)}")
            continue
        status = data.get("support", {}).get("status")
        cost = data.get("fiddliness", {}).get("cost")
        ok = (
            proc.returncode == exp_rc
            and data.get("ok") is exp_ok
            and (exp_status is None or status == exp_status)
            and (exp_cost is None or (is_finite_num(cost) and abs(float(cost) - exp_cost) <= TOL))
        )
        rec.record(probe, name, ok, f"rc={proc.returncode}(exp={exp_rc}) ok={data.get('ok')} status={status} cost={cost}")

    # Phase 3: Zero-Token Tier 1 Parametric Optimizer (tier1_opt.py) black-box probes
    # 1. Cross-mode knob rejection
    t1_bad_sp = write_json(tmp / "t1_bad_space.json", {"clock_len": [5, 6]})
    t1_bad_out = tmp / "t1_bad_out"
    pt1 = run_cmd([
        sys.executable, str(paths.tier1_cli),
        "--mode", "coop_std", "--backend", "mock",
        "--space", str(t1_bad_sp), "--out-dir", str(t1_bad_out),
    ])
    t1_err = pt1.stderr or ""
    t1_comb = t1_err + "\n" + (pt1.stdout or "")
    ok = pt1.returncode != 0 and "ERROR:" in t1_err and "Traceback" not in t1_comb
    rec.record(
        probe,
        "t1_cli_reject_cross_mode_key",
        ok,
        f"rc={pt1.returncode} has_ERROR={'ERROR:' in t1_err} has_tb={'Traceback' in t1_comb} msg={tail_output(pt1, 140)!r}",
    )

    # 2. Mock Co-op 120-config disjoint stages, cone pruning, cache uniqueness & resume idempotency
    t1_coop_sp = write_json(tmp / "t1_coop_space.json", {
        "total_chores": list(range(7, 19)),
        "clock_length": [4, 5, 6, 7, 8],
        "box_time_flies": [False, True],
    })
    t1_coop_dir = tmp / "t1_coop_out"
    t1_coop_cmd = [
        sys.executable, str(paths.tier1_cli),
        "--mode", "coop_std", "--backend", "mock",
        "--space", str(t1_coop_sp), "--out-dir", str(t1_coop_dir),
        "--promote-champion", "--seed", "42",
    ]
    pc1 = run_cmd(t1_coop_cmd)
    if pc1.returncode != 0:
        rec.record(probe, "t1_cli_mock_coop_disjoint_pruning_and_resume", False, f"run1 rc={pc1.returncode} {tail_output(pc1)}")
    else:
        s1_sum, s1_err = try_load_json(t1_coop_dir / "summary.json")
        sl_path = pathlib.Path(s1_sum["stage_logs_path"]) if (isinstance(s1_sum, dict) and s1_sum.get("stage_logs_path")) else (t1_coop_dir / "stage_logs.json")
        if not sl_path.is_absolute():
            sl_path = REPO_ROOT / sl_path
        cache_path = pathlib.Path(s1_sum["cache_path"]) if (isinstance(s1_sum, dict) and s1_sum.get("cache_path")) else (t1_coop_dir / "eval_cache.jsonl")
        if not cache_path.is_absolute():
            cache_path = REPO_ROOT / cache_path
        if s1_sum is None or not isinstance(s1_sum, dict):
            rec.record(probe, "t1_cli_mock_coop_disjoint_pruning_and_resume", False, f"bad summary.json: {s1_err}")
        else:
            req_stages = {"stage1", "stage2", "stage3", "stage4", "champion"}
            sl_ok, sl_detail, sl_skip = validate_stage_logs(sl_path, require_present=True, check_vault_disjoint=True)
            stage_names: set[str] = set()
            if sl_path.exists():
                sl_raw, _ = try_load_json(sl_path)
                if isinstance(sl_raw, dict):
                    stage_names = {str(k) for k in sl_raw.keys()}
                elif isinstance(sl_raw, list):
                    stage_names = {str(it.get("stage", "")) for it in sl_raw if isinstance(it, dict)}
            missing_stages = sorted(req_stages - stage_names)

            def _read_cache_keys(cp: pathlib.Path) -> tuple[int, bool, str | None]:
                if not cp.exists():
                    return 0, False, f"missing {cp}"
                lns = [ln.strip() for ln in cp.read_text(encoding="utf-8").splitlines() if ln.strip()]
                ks: list[Any] = []
                for idx, ln in enumerate(lns, 1):
                    obj, jerr = try_loads_strict(ln)
                    if obj is None or not isinstance(obj, dict) or "key" not in obj:
                        return len(lns), False, f"bad cache line {idx}: {jerr or obj!r}"
                    ks.append(obj["key"])
                return len(lns), len(set(ks)) == len(ks), (None if len(set(ks)) == len(ks) else f"dup keys {len(ks)} vs {len(set(ks))}")

            c1_n, c1_uniq, c1_err = _read_cache_keys(cache_path)
            fins1 = s1_sum.get("finalists", [])
            hashes1 = [f.get("config_hash") for f in fins1 if isinstance(f, dict)]
            # Re-run exact same command for resume/cache idempotency
            pc2 = run_cmd(t1_coop_cmd)
            if pc2.returncode != 0:
                rec.record(probe, "t1_cli_mock_coop_disjoint_pruning_and_resume", False, f"run2 rc={pc2.returncode} {tail_output(pc2)}")
            else:
                s2_sum, s2_err = try_load_json(t1_coop_dir / "summary.json")
                c2_n, c2_uniq, c2_err = _read_cache_keys(cache_path)
                fins2 = s2_sum.get("finalists", []) if isinstance(s2_sum, dict) else []
                hashes2 = [f.get("config_hash") for f in fins2 if isinstance(f, dict)]
                ok = (
                    s1_sum.get("total_grid_size") == 120
                    and is_strict_int(s1_sum.get("stage1_evaluated")) and s1_sum["stage1_evaluated"] <= 35
                    and is_strict_int(s1_sum.get("cone_pruned_count")) and s1_sum["cone_pruned_count"] > 0
                    and len(fins1) >= 1 and all(isinstance(h, str) and h for h in hashes1)
                    and sl_ok and not sl_skip and not missing_stages
                    and c1_n > 0 and c1_uniq and c2_uniq and c2_n <= c1_n
                    and s2_sum is not None and hashes2 == hashes1
                )
                rec.record(
                    probe,
                    "t1_cli_mock_coop_disjoint_pruning_and_resume",
                    ok,
                    f"grid={s1_sum.get('total_grid_size')} s1={s1_sum.get('stage1_evaluated')} pruned={s1_sum.get('cone_pruned_count')} "
                    f"fins={len(fins1)} missing_stages={missing_stages} sl_ok={sl_ok} cache=({c1_n}->{c2_n},uniq={c1_uniq}/{c2_uniq},err={c1_err or c2_err}) "
                    f"resume_match={hashes2==hashes1}" + ("" if sl_ok else f" sl_detail={sl_detail}"),
                )

    # 3. Mock 1v3 canonical filtering (72 raw -> 54 valid; forbid (end2,3) and (end3,2))
    t1_grem_sp = write_json(tmp / "t1_grem_space.json", {
        "total_chores": [8, 10, 12],
        "clock_len": [5, 6, 7],
        "rhythm": ["raw", "inter2", "end2", "end3"],
        "grem_plays": [2, 3],
    })
    t1_grem_dir = tmp / "t1_grem_out"
    pg1 = run_cmd([
        sys.executable, str(paths.tier1_cli),
        "--mode", "1v3_gremlin", "--backend", "mock",
        "--space", str(t1_grem_sp), "--out-dir", str(t1_grem_dir), "--seed", "42",
    ])
    if pg1.returncode != 0:
        rec.record(probe, "t1_cli_mock_grem_canonical", False, f"rc={pg1.returncode} {tail_output(pg1)}")
    else:
        gs, gerr = try_load_json(t1_grem_dir / "summary.json")
        if gs is None or not isinstance(gs, dict):
            rec.record(probe, "t1_cli_mock_grem_canonical", False, f"bad summary.json: {gerr}")
        else:
            bad_fins = []
            for f in gs.get("finalists", []):
                cfg = f.get("config", f) if isinstance(f, dict) else {}
                pair = (cfg.get("rhythm"), cfg.get("grem_plays"))
                if pair in (("end2", 3), ("end3", 2)):
                    bad_fins.append(pair)
            ok = gs.get("total_grid_size") == 54 and not bad_fins
            rec.record(
                probe,
                "t1_cli_mock_grem_canonical",
                ok,
                f"grid={gs.get('total_grid_size')}(exp=54) fins={len(gs.get('finalists', []))} bad_fins={bad_fins}",
            )

    # 4. Mock ledger hygiene & <400-token check
    t1_led_sp = write_json(tmp / "t1_led_space.json", {
        "total_chores": [14, 15, 16],
        "clock_length": [6],
    })
    t1_led_dir = tmp / "t1_led_out"
    t1_led_path = tmp / "t1_ledger.jsonl"
    pl1 = run_cmd([
        sys.executable, str(paths.tier1_cli),
        "--mode", "coop_std", "--backend", "mock",
        "--space", str(t1_led_sp), "--out-dir", str(t1_led_dir),
        "--append-ledger", str(t1_led_path), "--seed", "42",
    ])
    if pl1.returncode != 0 or not t1_led_path.exists():
        rec.record(probe, "t1_cli_mock_ledger_hygiene", False, f"rc={pl1.returncode} exists={t1_led_path.exists()} {tail_output(pl1)}")
    else:
        raw_lns = [ln.strip() for ln in t1_led_path.read_text(encoding="utf-8").splitlines() if ln.strip()]
        seen_t1: set[str] = set()
        bad_rows: list[str] = []
        tok_counts: list[int] = []
        for idx, ln in enumerate(raw_lns, 1):
            obj, jerr = try_loads_strict(ln)
            if obj is None or not isinstance(obj, dict):
                bad_rows.append(f"line{idx}:{jerr or type(obj).__name__}")
                continue
            eid, h_issues, _, est_tok = check_ledger_entry_hygiene(obj, seen_t1)
            tok_counts.append(est_tok)
            if h_issues:
                bad_rows.append(f"{eid}:{h_issues}")
        ok = len(raw_lns) >= 1 and not bad_rows
        rec.record(
            probe,
            "t1_cli_mock_ledger_hygiene",
            ok,
            f"rows={len(raw_lns)} est_tokens={tok_counts} bad_rows={bad_rows}",
        )

    # Phase 4: Tier 2 Stateless Rule Loop Harness & Ring 3 Blind Playtester Orchestrator (rule_loop.py)
    # 1. Prompt packet budget & raw-row/vault exclusion
    rl_led = tmp / "rl_60_ledger.jsonl"
    rl_hist = tmp / "rl_30_history.jsonl"
    led_lines: list[str] = []
    for i in range(60):
        led_lines.append(
            json.dumps(
                {
                    "id": f"rl_synth_{i:02d}",
                    "mode": "coop_std",
                    "n_seeds": 200,
                    "net_health": {"ece": 0.05, "brier": 0.09, "bss": 0.45, "auc": 0.88, "auc_late": 0.90, "llss_oof": 0.35, "platt_a": 1.0, "platt_applied": True},
                    "gates": {"passed": i % 2 == 0, "failed": [] if i % 2 == 0 else ["triv"]},
                    "skill": {"w_rand": 0.0, "w_child": 0.08, "w_mix": 0.65, "w_master": 0.88, "w_oracle": 0.99, "r_fam": 0.74},
                    "fairness": {"unwin": 0.01, "luck_tax": 0.11, "r2_setup": 0.01, "sigma_0": 0.08},
                    "agency": {"dilemma_t": 0.30, "triv": 0.32, "lookahead_q": 0.03, "b_eff": 2.2, "cushion": 0.65},
                    "drama": {"susp": 0.25, "surp": 0.08, "comeback": 0.02, "zombie": 0.20, "zombie_loss": 0.05},
                    "pacing": {"nail": 0.72, "mu_r": 6.0, "cv_r": 0.11, "wipe": 0.0},
                    "variety": {"spot_h": 0.90, "dead_helper": 0.20, "loss_h": None, "tool_h": 0.98, "dead_tools": 0},
                    "pillars": [0.85, 0.82, 0.94, 0.91, 0.95],
                    "pareto_rank": None,
                    "tchebycheff_loss": 0.20,
                    "flags": [],
                },
                separators=(",", ":"),
            )
        )
    # Corrupted line embedding forbidden raw fields
    led_lines.append(
        json.dumps(
            {
                "id": "corrupt_raw_row",
                "mode": "coop_std",
                "n_seeds": 1,
                "rows": [{"seed": 1}],
                "v_r": [0.5],
                "step_traces": [],
            },
            separators=(",", ":"),
        )
    )
    rl_led.write_text("\n".join(led_lines) + "\n", encoding="utf-8")
    hist_lines = [
        json.dumps(
            {"id": f"rej_hist_{i:02d}", "mode": "coop_std", "status": "REJECTED", "reasons": [f"mock_reject_{i}"]},
            separators=(",", ":"),
        )
        for i in range(30)
    ]
    rl_hist.write_text("\n".join(hist_lines) + "\n", encoding="utf-8")
    prp = run_cmd([
        sys.executable, str(paths.rule_loop_cli), "build-prompt",
        "--mode", "coop_std", "--ledger", str(rl_led), "--history", str(rl_hist), "--max-tokens", "3800",
    ])
    if prp.returncode != 0:
        rec.record(probe, "rl_prompt_budget_and_no_raw_rows", False, f"rc={prp.returncode} {tail_output(prp)}")
    else:
        ptxt = prp.stdout
        est_tok = math.ceil(len(ptxt) / 3.2)
        bad_toks = [
            tok for tok in ("w_adult", '"rows"', '"v_r"', '"step_traces"', '"team_traces"', '"grem_traces"', '"v_r_grem"', "9001", "corrupt_raw_row")
            if tok in ptxt
        ]
        has_brief = ("72" in ptxt) and ("child" in ptxt.lower()) and ("master" in ptxt.lower())
        ok = est_tok < 4000 and not bad_toks and has_brief
        rec.record(
            probe,
            "rl_prompt_budget_and_no_raw_rows",
            ok,
            f"chars={len(ptxt)} est_tokens={est_tok}(<4000) has_brief={has_brief} bad_toks={bad_toks}",
        )

    # 2. Malformed JSON & illegal proposal rejections + Track B routing
    rl_bad_json = tmp / "rl_malformed.json"
    rl_bad_json.write_text("{not valid json", encoding="utf-8")
    pmb = run_cmd([
        sys.executable, str(paths.rule_loop_cli), "validate-batch",
        "--mode", "coop_std", "--proposals", str(rl_bad_json),
    ])
    mb_err = pmb.stderr or ""
    mb_ok = pmb.returncode != 0 and "ERROR:" in mb_err and "Traceback" not in (mb_err + (pmb.stdout or ""))

    rl_val_props = write_json(tmp / "rl_val_props.json", [
        {"id": "p_cross", "track": "A", "hypothesis": "cross mode key", "patch": {"clock_len": 6}, "space": {"total_chores": [15]}},
        {"id": "p_overflow", "track": "A", "hypothesis": "inventory overflow", "patch": {"starting_toolbox_count": 6, "event_deck_tool_count": 6, "max_aviel_in_play": 3}, "space": {"total_chores": [15]}},
        {"id": "p_collide", "track": "A", "hypothesis": "wave5 collision", "patch": {"one_more_thing": True, "zone_blocked_lockout": True}, "space": {"total_chores": [15]}},
        {"id": "p_valid_a1", "track": "A", "hypothesis": "valid track a", "patch": {}, "space": {"total_chores": [14, 15], "clock_length": [6]}},
        {"id": "p_dup_a2", "track": "A", "hypothesis": "canonical dup", "patch": {}, "space": {"clock_length": [6], "total_chores": [15, 14]}},
        {"id": "p_track_b", "track": "B", "hypothesis": "new rule flag", "flag_name": "new_sparkle_rule", "rule_spec": "Add optional sparkle bonus.", "required_features": ["new_sparkle_rule"]},
    ])
    pvb = run_cmd([
        sys.executable, str(paths.rule_loop_cli), "validate-batch",
        "--mode", "coop_std", "--proposals", str(rl_val_props), "--strict",
    ])
    vb_data, vb_jerr = try_loads_strict(pvb.stdout)
    vb_tb = "Traceback" in ((pvb.stderr or "") + (pvb.stdout or ""))
    if vb_data is None or not isinstance(vb_data, dict):
        rec.record(probe, "rl_reject_malformed_and_illegal_proposals", False, f"mb_ok={mb_ok} vb_rc={pvb.returncode} err={vb_jerr} {tail_output(pvb)}")
    else:
        vs = vb_data.get("summary", {})
        rej_ids = {r.get("id") for r in vb_data.get("rejected", []) if isinstance(r, dict)}
        tb_list = vb_data.get("track_b_pending", [])
        tb_ok = any(isinstance(t, dict) and t.get("id") == "p_track_b" and t.get("status") == "NEEDS_CPP_PATCH" for t in tb_list)
        ok = (
            mb_ok
            and pvb.returncode == 1
            and not vb_tb
            and vs.get("accepted_a") == 1
            and vs.get("track_b") == 1
            and vs.get("rejected") == 4
            and rej_ids == {"p_cross", "p_overflow", "p_collide", "p_dup_a2"}
            and tb_ok
        )
        rec.record(
            probe,
            "rl_reject_malformed_and_illegal_proposals",
            ok,
            f"mb_ok={mb_ok}(rc={pmb.returncode}) vb_rc={pvb.returncode} summary={vs} rej_ids={sorted(rej_ids)} tb_ok={tb_ok}",
        )

    # 3. Mock run-batch end-to-end & dedup on rerun
    rb_props = write_json(tmp / "rl_rb_props.json", [
        {"id": "rb_valid_a", "track": "A", "hypothesis": "check 14..16 chores", "patch": {}, "space": {"total_chores": [14, 15, 16], "clock_length": [6]}},
        {"id": "rb_bad_cross", "track": "A", "hypothesis": "bad cross-mode key", "patch": {"clock_len": 6}, "space": {"total_chores": [15]}},
        {"id": "rb_dup_a", "track": "A", "hypothesis": "permuted duplicate", "patch": {}, "space": {"clock_length": [6], "total_chores": [16, 14, 15]}},
        {"id": "rb_track_b", "track": "B", "hypothesis": "track b handoff", "flag_name": "extra_timer_token", "rule_spec": "Allow one extra timer token.", "required_features": ["extra_timer_token"]},
    ])
    rb_out = tmp / "rl_rb_out"
    rb_led = tmp / "rl_rb_ledger.jsonl"
    rb_hist = tmp / "rl_rb_history.jsonl"
    rb_cmd = [
        sys.executable, str(paths.rule_loop_cli), "run-batch",
        "--mode", "coop_std", "--backend", "mock",
        "--proposals", str(rb_props), "--out-dir", str(rb_out),
        "--ledger", str(rb_led), "--history", str(rb_hist), "--seed", "42",
    ]
    prb1 = run_cmd(rb_cmd)
    if prb1.returncode != 0:
        rec.record(probe, "rl_mock_batch_end_to_end_and_dedup", False, f"run1 rc={prb1.returncode} {tail_output(prb1)}")
    else:
        rb1, rb1_err = try_loads_strict(prb1.stdout)
        if rb1 is None or not isinstance(rb1, dict):
            rec.record(probe, "rl_mock_batch_end_to_end_and_dedup", False, f"run1 JSON err={rb1_err}")
        else:
            run_a_ok = (rb_out / "runs" / "rb_valid_a" / "diff_checklist.md").exists()
            no_rej_dirs = (
                not (rb_out / "runs" / "rb_bad_cross").exists()
                and not (rb_out / "runs" / "rb_dup_a").exists()
            )
            tb_file_ok = (rb_out / "track_b" / "rb_track_b_spec.json").exists()
            led_bad: list[str] = []
            led_count = 0
            if rb_led.exists():
                seen_rb: set[str] = set()
                for idx, ln in enumerate([x.strip() for x in rb_led.read_text(encoding="utf-8").splitlines() if x.strip()], 1):
                    led_count += 1
                    obj, jerr = try_loads_strict(ln)
                    if obj is None or not isinstance(obj, dict):
                        led_bad.append(f"line{idx}:{jerr}")
                        continue
                    eid, hi, _, _ = check_ledger_entry_hygiene(obj, seen_rb)
                    if hi:
                        led_bad.append(f"{eid}:{hi}")
            sl_str = rb1.get("stage_logs_path")
            rb_sl_path = pathlib.Path(sl_str) if sl_str else (rb_out / "stage_logs.json")
            if not rb_sl_path.is_absolute():
                rb_sl_path = REPO_ROOT / rb_sl_path
            sl_ok, sl_detail, sl_skip = validate_stage_logs(rb_sl_path, require_present=True, check_vault_disjoint=True)

            prb2 = run_cmd(rb_cmd)
            rb2, rb2_err = try_loads_strict(prb2.stdout) if prb2.returncode == 0 else (None, tail_output(prb2))
            dedup_ok = prb2.returncode == 0 and isinstance(rb2, dict) and rb2.get("evaluated_track_a") == 0
            ok = (
                rb1.get("evaluated_track_a") == 1
                and rb1.get("track_b_handoffs") == 1
                and rb1.get("rejected") == 2
                and run_a_ok and no_rej_dirs and tb_file_ok
                and led_count >= 1 and not led_bad
                and sl_ok and not sl_skip
                and dedup_ok
            )
            rec.record(
                probe,
                "rl_mock_batch_end_to_end_and_dedup",
                ok,
                f"run1=(a={rb1.get('evaluated_track_a')},b={rb1.get('track_b_handoffs')},rej={rb1.get('rejected')}) "
                f"dirs=({run_a_ok},{no_rej_dirs},{tb_file_ok}) led=({led_count},bad={led_bad}) "
                f"sl_ok={sl_ok} dedup_run2={dedup_ok}(a={rb2.get('evaluated_track_a') if isinstance(rb2, dict) else rb2_err})"
                + ("" if sl_ok else f" sl_detail={sl_detail}"),
            )

    # 4. playtest-validate guard
    valid_pt = {
        "candidate_id": "pt_valid",
        "coop_games": [
            {"seed": 2001 + i, "outcome": "WON" if i % 2 == 0 else "LOST", "rounds": 6, "moves_taken": 22}
            for i in range(4)
        ],
        "gremlin_games": [
            {"seed": 2005 + i, "side": "team" if i % 2 == 0 else "gremlin", "outcome": "TEAM_WIN" if i % 2 == 0 else "GREMLIN_WIN", "rounds": 6, "moves_taken": 18}
            for i in range(4)
        ],
        "rulebook_vs_engine_mismatches": ["Minor phrasing ambiguity on clutter guard timing."],
        "claim_vs_reality": ["Observed round 6 finishes matched the stated clock target."],
        "biggest_ai_disagreements": ["Tester preferred errand swap over cleanup in round 3."],
        "friction_flags": ["Moderate bookkeeping load during refill step."],
    }
    pt_no_fric = json.loads(json.dumps(valid_pt))
    pt_no_fric["friction_flags"] = []
    pt_no_alt = json.loads(json.dumps(valid_pt))
    for g in pt_no_alt["gremlin_games"]:
        g["side"] = "team"
    pt_vault_seed = json.loads(json.dumps(valid_pt))
    pt_vault_seed["coop_games"][0]["seed"] = 9005
    pt_leak = json.loads(json.dumps(valid_pt))
    pt_leak["claim_vs_reality"] = ["Inspected sim_cpp/src for tiebreak."]

    p_ok = run_cmd([sys.executable, str(paths.rule_loop_cli), "playtest-validate", "--report", str(write_json(tmp / "pt_valid.json", valid_pt))])
    bad_pt_results = []
    for label, rpt in (
        ("missing_friction", pt_no_fric),
        ("no_alt_sides", pt_no_alt),
        ("vault_seed", pt_vault_seed),
        ("source_leak", pt_leak),
    ):
        pr = run_cmd([sys.executable, str(paths.rule_loop_cli), "playtest-validate", "--report", str(write_json(tmp / f"pt_{label}.json", rpt))])
        err_t = pr.stderr or ""
        good_rej = pr.returncode != 0 and "ERROR:" in err_t and "Traceback" not in (err_t + (pr.stdout or ""))
        if not good_rej:
            bad_pt_results.append(f"{label}:rc={pr.returncode},err={'ERROR:' in err_t},tb={'Traceback' in (err_t + (pr.stdout or ''))}")
    ok = p_ok.returncode == 0 and not bad_pt_results
    rec.record(
        probe,
        "rl_playtest_validate_guard",
        ok,
        f"valid_rc={p_ok.returncode} bad_cases={bad_pt_results}" + ("" if p_ok.returncode == 0 else f" valid_msg={tail_output(p_ok, 120)!r}"),
    )

    # Phase 5: Dimension-aware load_partial() & spare-slot binary probes
    # 1. Co-op load_partial, Step-0 save (v4 header), reload parity, and narrow-binary v4 rejection
    ref_base_p = tmp / "p5_ref_base.json"
    ref_wide_p = tmp / "p5_ref_wide.json"
    ref_rl_p = tmp / "p5_ref_rl.json"
    wide_bin_p = tmp / "p5_wide.bin"
    bad_v4_p = tmp / "p5_bad_v4.json"

    p_rb = run_cmd([str(paths.coop_bin), "ref-vec", "--model", str(paths.coop_model), "--quant", "0", "--multi", "1", "--out", str(ref_base_p)])
    p_rw = run_cmd([str(paths.coop_spare_bin), "ref-vec", "--model", str(paths.coop_model), "--quant", "0", "--multi", "1", "--out", str(ref_wide_p)])

    def _cmp_coop_ref(b_doc: dict[str, Any], w_doc: dict[str, Any]) -> tuple[list[str], float, float]:
        issues: list[str] = []
        bs = b_doc.get("states", [])
        ws = w_doc.get("states", [])
        if len(bs) != 8 or len(ws) != 8:
            return [f"state_len=({len(bs)},{len(ws)})!=8"], -1.0, -1.0
        max_dv = 0.0
        max_dp = 0.0
        for idx, (b, w) in enumerate(zip(bs, ws)):
            sx = w.get("slot_x", [])
            gx = w.get("glob_x", [])
            pl = w.get("policy_logits", [])
            bpl = b.get("policy_logits", [])
            spl = w.get("spare_policy_logits", [])
            if len(sx) != 9 * 36:
                issues.append(f"s{idx}.slot_x_len={len(sx)}")
            elif any(float(sx[sl * 36 + k]) != 0.0 for sl in range(9) for k in range(32, 36)):
                issues.append(f"s{idx}.slot_spare_nonzero")
            if len(gx) != 160:
                issues.append(f"s{idx}.glob_x_len={len(gx)}")
            elif any(float(x) != 0.0 for x in gx[144:160]):
                issues.append(f"s{idx}.glob_spare_nonzero")
            if len(pl) != 64:
                issues.append(f"s{idx}.policy_logits_len={len(pl)}")
            if len(spl) != 8 or any(float(x) != 0.0 for x in spl):
                issues.append(f"s{idx}.spare_policy_logits_bad(len={len(spl)})")
            bv, wv = b.get("value"), w.get("value")
            if not (is_finite_num(bv) and is_finite_num(wv)):
                issues.append(f"s{idx}.value_nonfinite")
            else:
                dv = abs(float(wv) - float(bv))
                max_dv = max(max_dv, dv)
                if dv >= 1e-6:
                    issues.append(f"s{idx}.dv={dv:.3e}")
            if len(bpl) != len(pl):
                issues.append(f"s{idx}.bpl_len={len(bpl)}!=pl_len={len(pl)}")
            else:
                for a in range(len(bpl)):
                    if not (is_finite_num(bpl[a]) and is_finite_num(pl[a])):
                        issues.append(f"s{idx}.pl[{a}]_nonfinite")
                        break
                    dp = abs(float(pl[a]) - float(bpl[a]))
                    max_dp = max(max_dp, dp)
                    if dp >= 1e-6:
                        issues.append(f"s{idx}.pl[{a}].dp={dp:.3e}")
                        break
        return issues, max_dv, max_dp

    if p_rb.returncode != 0 or p_rw.returncode != 0:
        rec.record(probe, "p5_coop_load_partial_step0_and_v4_reject", False, f"ref rc=({p_rb.returncode},{p_rw.returncode}) {tail_output(p_rb if p_rb.returncode else p_rw)}")
    else:
        b_doc, b_err = try_load_json(ref_base_p)
        w_doc, w_err = try_load_json(ref_wide_p)
        if b_doc is None or w_doc is None:
            rec.record(probe, "p5_coop_load_partial_step0_and_v4_reject", False, f"JSON err=({b_err},{w_err})")
        else:
            w_issues, w_dv, w_dp = _cmp_coop_ref(b_doc, w_doc)
            # Tiny 1-gen Step-0 save with lr-scale=0, l2sp=0
            p_tr = run_cmd([
                str(paths.coop_spare_bin), "train",
                "--ruleset", "crunch3_only_final",
                "--init-model", str(paths.coop_model),
                "--skip-gen0", "1", "--joint-hard", "0",
                "--gens", "1", "--games", "4",
                "--fast-sims", "8", "--full-sims", "16",
                "--val-std", "4", "--val-hard", "0", "--val-sims", "8",
                "--epochs", "1", "--lr-scale", "0", "--l2sp", "0",
                "--threads", "2", "--out", str(wide_bin_p),
            ])
            hdr_issues: list[str] = []
            rl_issues: list[str] = []
            rl_dv = rl_dp = -1.0
            rej_ok = False
            rej_detail = ""
            if p_tr.returncode != 0 or not wide_bin_p.exists():
                hdr_issues.append(f"train_rc={p_tr.returncode} {tail_output(p_tr, 140)}")
            else:
                wb_bytes = wide_bin_p.read_bytes()
                if len(wb_bytes) < 24:
                    hdr_issues.append(f"short_file={len(wb_bytes)}")
                else:
                    magic, ver, params, sdim, gdim, gacts = struct.unpack_from("<6I", wb_bytes, 0)
                    exp_hdr = (0x4D415A32, 4, params, 36, 160, 54)
                    if (magic, ver, params, sdim, gdim, gacts) != exp_hdr:
                        hdr_issues.append(f"hdr={(hex(magic), ver, params, sdim, gdim, gacts)}!=exp")
                    if len(wb_bytes) != 24 + params * 4:
                        hdr_issues.append(f"size={len(wb_bytes)}!=24+{params}*4")
                p_rl = run_cmd([str(paths.coop_spare_bin), "ref-vec", "--model", str(wide_bin_p), "--quant", "0", "--multi", "1", "--out", str(ref_rl_p)])
                if p_rl.returncode != 0:
                    rl_issues.append(f"rl_rc={p_rl.returncode} {tail_output(p_rl, 120)}")
                else:
                    rl_doc, rl_err = try_load_json(ref_rl_p)
                    if rl_doc is None:
                        rl_issues.append(f"rl_json={rl_err}")
                    else:
                        rl_issues, rl_dv, rl_dp = _cmp_coop_ref(b_doc, rl_doc)
                p_rej = run_cmd([str(paths.coop_bin), "ref-vec", "--model", str(wide_bin_p), "--quant", "0", "--multi", "1", "--out", str(bad_v4_p)])
                rej_ok = p_rej.returncode != 0 and "ERROR:" in (p_rej.stderr or "")
                rej_detail = f"rc={p_rej.returncode},err={'ERROR:' in (p_rej.stderr or '')}"
            ok = not w_issues and not hdr_issues and not rl_issues and rej_ok
            rec.record(
                probe,
                "p5_coop_load_partial_step0_and_v4_reject",
                ok,
                f"wide=(dv={w_dv:.2e},dp={w_dp:.2e},iss={w_issues}) hdr={hdr_issues} "
                f"reload=(dv={rl_dv:.2e},dp={rl_dp:.2e},iss={rl_issues}) v4_rej={rej_ok}({rej_detail})",
            )

    # 2. Gremlin load_partial Step-0 parity
    g_base_p = tmp / "p5_g_base.json"
    g_wide_p = tmp / "p5_g_wide.json"
    p_gb = run_cmd([str(paths.grem_bin), "--ref-vec", "--model", str(paths.grem_model), "--multi", "1", "--out", str(g_base_p)])
    p_gw = run_cmd([str(paths.grem_spare_bin), "--ref-vec", "--model", str(paths.grem_model), "--multi", "1", "--out", str(g_wide_p)])
    if p_gb.returncode != 0 or p_gw.returncode != 0:
        rec.record(probe, "p5_grem_load_partial_step0", False, f"rc=({p_gb.returncode},{p_gw.returncode}) {tail_output(p_gb if p_gb.returncode else p_gw)}")
    else:
        gb_doc, gb_err = try_load_json(g_base_p)
        gw_doc, gw_err = try_load_json(g_wide_p)
        if gb_doc is None or gw_doc is None:
            rec.record(probe, "p5_grem_load_partial_step0", False, f"JSON err=({gb_err},{gw_err})")
        else:
            g_issues: list[str] = []
            max_dv = 0.0
            max_dp = 0.0
            for key, is_team in (("team_states", True), ("grem_states", False)):
                bs = gb_doc.get(key, [])
                ws = gw_doc.get(key, [])
                if len(bs) != 4 or len(ws) != 4:
                    g_issues.append(f"{key}_len=({len(bs)},{len(ws)})!=4")
                    continue
                for idx, (b, w) in enumerate(zip(bs, ws)):
                    sl_vec = w.get("slot", [])
                    gl_vec = w.get("glob", [])
                    pl = w.get("p_logits", [])
                    bpl = b.get("p_logits", [])
                    if len(sl_vec) != 9 * 36:
                        g_issues.append(f"{key}[{idx}].slot_len={len(sl_vec)}")
                    elif any(float(sl_vec[sl * 36 + k]) != 0.0 for sl in range(9) for k in range(32, 36)):
                        g_issues.append(f"{key}[{idx}].slot_spare_nonzero")
                    if len(gl_vec) != 112:
                        g_issues.append(f"{key}[{idx}].glob_len={len(gl_vec)}")
                    elif any(float(x) != 0.0 for x in gl_vec[96:112]):
                        g_issues.append(f"{key}[{idx}].glob_spare_nonzero")
                    if is_team:
                        spl = w.get("spare_p_logits", [])
                        if len(pl) != 73:
                            g_issues.append(f"{key}[{idx}].p_logits_len={len(pl)}")
                        if len(spl) != 8 or any(float(x) != 0.0 for x in spl):
                            g_issues.append(f"{key}[{idx}].spare_p_logits_bad(len={len(spl)})")
                    bv, wv = b.get("v"), w.get("v")
                    if not (is_finite_num(bv) and is_finite_num(wv)):
                        g_issues.append(f"{key}[{idx}].v_nonfinite")
                    else:
                        dv = abs(float(wv) - float(bv))
                        max_dv = max(max_dv, dv)
                        if dv >= 1e-6:
                            g_issues.append(f"{key}[{idx}].dv={dv:.3e}")
                    if len(bpl) != len(pl):
                        g_issues.append(f"{key}[{idx}].bpl_len={len(bpl)}!=pl_len={len(pl)}")
                    else:
                        for a in range(len(bpl)):
                            if not (is_finite_num(bpl[a]) and is_finite_num(pl[a])):
                                g_issues.append(f"{key}[{idx}].pl[{a}]_nonfinite")
                                break
                            dp = abs(float(pl[a]) - float(bpl[a]))
                            max_dp = max(max_dp, dp)
                            if dp >= 1e-6:
                                g_issues.append(f"{key}[{idx}].pl[{a}].dp={dp:.3e}")
                                break
            rec.record(
                probe,
                "p5_grem_load_partial_step0",
                not g_issues,
                f"team=4 grem=4 dv={max_dv:.2e} dp={max_dp:.2e} issues={g_issues}",
            )

    # Phase 4b: Simplicity Layer Guard (simplicity-filter + validate-batch --require-simple)
    simp_ok_a_teach = "Clear every blocked room before Shabbat to win the game."
    simp_ok_b_teach = "Share a room with a friend to earn a smile token."
    simp_batch = [
        {"id": "simp_ok_a", "track": "A", "hypothesis": "clean single house rule", "patch": {"clean_house_to_win": "NO_BLOCKED"}, "space": {"total_chores": [15], "clock_length": [6]}, "teach_sentence": simp_ok_a_teach},
        {"id": "simp_ok_b", "track": "B", "hypothesis": "clean track b rule", "flag_name": "helper_high_five", "rule_spec": "Give a high five when two helpers share a room to gain one free smile token.", "required_features": ["helper_high_five"], "teach_sentence": simp_ok_b_teach},
        {"id": "simp_bad_missing", "track": "A", "hypothesis": "missing teach sentence", "patch": {}, "space": {"total_chores": [15]}},
        {"id": "simp_bad_jargon", "track": "A", "hypothesis": "jargon words", "patch": {}, "space": {"total_chores": [15]}, "teach_sentence": "Check the clutter threshold during the cleanup substep each round."},
        {"id": "simp_bad_multi_sent", "track": "A", "hypothesis": "two sentences", "patch": {}, "space": {"total_chores": [15]}, "teach_sentence": "First do X. Then do Y."},
        {"id": "simp_bad_except", "track": "A", "hypothesis": "exception word", "patch": {}, "space": {"total_chores": [15]}, "teach_sentence": "Move one room unless another helper is waiting inside."},
        {"id": "simp_bad_don", "track": "A", "hypothesis": "high load double_or_nothing", "patch": {"double_or_nothing": True}, "space": {"total_chores": [15]}, "teach_sentence": "Flip an extra card to win big this round."},
        {"id": "simp_bad_prio", "track": "A", "hypothesis": "high load priority_leftmost_mission", "patch": {"priority_leftmost_mission": "EOR_EXTRA_EVENT"}, "space": {"total_chores": [15]}, "teach_sentence": "Finish the leftmost chore first before the round ends."},
        {"id": "simp_bad_stacked", "track": "A", "hypothesis": "stacked house rules", "patch": {"telegraphed_next_event": True, "clean_house_to_win": "NO_BLOCKED"}, "space": {"total_chores": [15]}, "teach_sentence": "Peek at the next card and clear every blocked room."},
        {"id": "simp_bad_tb_3feats", "track": "B", "hypothesis": "too many features", "flag_name": "triple_combo", "rule_spec": "Add three linked bonus tokens for chores.", "required_features": ["feat_a", "feat_b", "feat_c"], "teach_sentence": "Grab a bonus token when you finish a chore."},
    ]
    exp_ok_ids = {"simp_ok_a", "simp_ok_b"}
    exp_bad_ids = {p["id"] for p in simp_batch} - exp_ok_ids
    simp_in = write_json(tmp / "rl_simp_in.json", simp_batch)
    simp_filt = tmp / "rl_simp_filtered.json"

    psf = run_cmd([
        sys.executable, str(paths.rule_loop_cli), "simplicity-filter",
        "--mode", "coop_std", "--proposals", str(simp_in), "--out", str(simp_filt), "--strict",
    ])
    sf_tb = "Traceback" in ((psf.stderr or "") + (psf.stdout or ""))
    sf_doc, sf_err = try_loads_strict(psf.stdout)

    pvb_full = run_cmd([
        sys.executable, str(paths.rule_loop_cli), "validate-batch",
        "--mode", "coop_std", "--proposals", str(simp_in), "--require-simple", "--strict",
    ])
    vbf_tb = "Traceback" in ((pvb_full.stderr or "") + (pvb_full.stdout or ""))
    vbf_doc, vbf_err = try_loads_strict(pvb_full.stdout)

    pvb_filt = run_cmd([
        sys.executable, str(paths.rule_loop_cli), "validate-batch",
        "--mode", "coop_std", "--proposals", str(simp_filt), "--require-simple", "--strict",
    ]) if simp_filt.exists() else None
    vbp_tb = False if pvb_filt is None else ("Traceback" in ((pvb_filt.stderr or "") + (pvb_filt.stdout or "")))
    vbp_doc, vbp_err = (None, "missing filtered out") if pvb_filt is None else try_loads_strict(pvb_filt.stdout)

    if not isinstance(sf_doc, dict) or not isinstance(vbf_doc, dict) or not isinstance(vbp_doc, dict):
        rec.record(
            probe,
            "rl_simplicity_layer_guard",
            False,
            f"json_errs=(sf:{sf_err},vbf:{vbf_err},vbp:{vbp_err}) rcs=({psf.returncode},{pvb_full.returncode},{pvb_filt.returncode if pvb_filt else None}) "
            f"tbs=({sf_tb},{vbf_tb},{vbp_tb}) sf_tail={tail_output(psf, 120)!r}",
        )
    else:
        sf_pass = sf_doc.get("passed", [])
        sf_pass_ids = {p.get("id") for p in sf_pass if isinstance(p, dict)}
        sf_rej_ids = {r.get("id") for r in sf_doc.get("rejected", []) if isinstance(r, dict)}
        teach_kept = {p.get("id"): p.get("teach_sentence") for p in sf_pass if isinstance(p, dict)}
        filt_doc, _ = try_load_json(simp_filt)
        filt_ok = isinstance(filt_doc, dict) and isinstance(filt_doc.get("proposals"), list) and len(filt_doc["proposals"]) == 2
        vbf_rej_ids = {r.get("id") for r in vbf_doc.get("rejected", []) if isinstance(r, dict)}
        vbp_sum = vbp_doc.get("summary", {})
        ok = (
            psf.returncode == 1 and not sf_tb
            and sf_doc.get("summary") == {"passed": 2, "rejected": 8}
            and sf_pass_ids == exp_ok_ids and sf_rej_ids == exp_bad_ids
            and teach_kept == {"simp_ok_a": simp_ok_a_teach, "simp_ok_b": simp_ok_b_teach}
            and filt_ok
            and pvb_full.returncode == 1 and not vbf_tb
            and vbf_doc.get("summary") == {"accepted_a": 1, "track_b": 1, "rejected": 8}
            and vbf_rej_ids == exp_bad_ids
            and pvb_filt is not None and pvb_filt.returncode == 0 and not vbp_tb
            and vbp_sum == {"accepted_a": 1, "track_b": 1, "rejected": 0}
        )
        rec.record(
            probe,
            "rl_simplicity_layer_guard",
            ok,
            f"sf=(rc={psf.returncode},sum={sf_doc.get('summary')},pass={sorted(sf_pass_ids)},missed_bad={sorted(exp_bad_ids - sf_rej_ids)}) "
            f"vbf=(rc={pvb_full.returncode},sum={vbf_doc.get('summary')},missed_bad={sorted(exp_bad_ids - vbf_rej_ids)}) "
            f"vbp=(rc={pvb_filt.returncode if pvb_filt else None},sum={vbp_sum}) teach_ok={teach_kept == {'simp_ok_a': simp_ok_a_teach, 'simp_ok_b': simp_ok_b_teach}} filt_ok={filt_ok}",
        )


def _check_all_finite(obj: Any) -> bool:
    return not find_nonfinite(obj)


def probe_metamorphic(
    paths: Paths, rec: Recorder, tmp: pathlib.Path, p1_artifacts: dict[str, Any]
) -> None:
    probe = "metamorphic"

    # MR-1: Co-op resource monotonicity (clock_length=7 > 5, casual, 16 seeds)
    _, d7, _, e7 = run_coop_eval(paths, tmp, "mr1_c7", coop_ruleset(14, 7, "mr1_c7"), 4001, 4016, policy="casual", sims=None, threads=4)
    _, d5, _, e5 = run_coop_eval(paths, tmp, "mr1_c5", coop_ruleset(14, 5, "mr1_c5"), 4001, 4016, policy="casual", sims=None, threads=4)
    if d7 is None or d5 is None:
        rec.record(probe, "mr1_coop_resource_monotonicity", False, f"e7={e7} e5={e5}")
    else:
        w7, _, _ = row_wr(d7)
        w5, _, _ = row_wr(d5)
        rec.record(probe, "mr1_coop_resource_monotonicity", w7 > w5, f"wr(C=7)={w7:.4f} > wr(C=5)={w5:.4f}")

    # MR-2: 1v3 mission monotonicity (total_chores=8 > 12, heur/heur, 16 seeds)
    _, g8, eg8 = run_grem_eval(paths, tmp, "mr2_m8", grem_config(8), 4001, 16, team_policy="heur", grem_policy="heur", threads=4)
    _, g12, eg12 = run_grem_eval(paths, tmp, "mr2_m12", grem_config(12), 4001, 16, team_policy="heur", grem_policy="heur", threads=4)
    if g8 is None or g12 is None:
        rec.record(probe, "mr2_grem_mission_monotonicity", False, f"e8={eg8} e12={eg12}")
    else:
        w8, _, _ = row_wr(g8)
        w12, _, _ = row_wr(g12)
        rec.record(probe, "mr2_grem_mission_monotonicity", w8 > w12, f"team_wr(8M)={w8:.4f} > team_wr(12M)={w12:.4f}")

    # MR-3: Search budget monotonicity
    _, dm, _, em = run_coop_eval(paths, tmp, "mr3_cm", coop_ruleset(14, 6, "mr3_cm"), 4001, 4010, policy="master", sims=80, threads=4)
    _, dr, _, er = run_coop_eval(paths, tmp, "mr3_cr", coop_ruleset(14, 6, "mr3_cr"), 4001, 4010, policy="random", sims=None, threads=4)
    _, ga, ega = run_grem_eval(paths, tmp, "mr3_ga", grem_config(10), 4001, 8, team_policy="az", grem_policy="heur", team_sims=40, grem_sims=0, threads=4)
    _, gh, egh = run_grem_eval(paths, tmp, "mr3_gh", grem_config(10), 4001, 8, team_policy="heur", grem_policy="heur", team_sims=0, grem_sims=0, threads=4)
    if any(x is None for x in (dm, dr, ga, gh)):
        rec.record(probe, "mr3_search_budget_monotonicity", False, f"errs={(em, er, ega, egh)}")
    else:
        wm, _, _ = row_wr(dm)  # type: ignore[arg-type]
        wr, _, _ = row_wr(dr)  # type: ignore[arg-type]
        wa, _, _ = row_wr(ga)  # type: ignore[arg-type]
        wh, _, _ = row_wr(gh)  # type: ignore[arg-type]
        rec.record(probe, "mr3_search_budget_monotonicity", wm >= wr and wa >= wh, f"coop master={wm:.4f}>=rand={wr:.4f}; grem az={wa:.4f}>=heur={wh:.4f}")

    # MR-4: Self-contained thread invariance (reuse probe1 if present, else run 4 seeds)
    if "coop_det_ok" in p1_artifacts and "grem_det_ok" in p1_artifacts:
        c_ok, g_ok = bool(p1_artifacts["coop_det_ok"]), bool(p1_artifacts["grem_det_ok"])
        rec.record(probe, "mr4_thread_invariance", c_ok and g_ok, f"reused_probe1 coop={c_ok} grem={g_ok}")
    else:
        _, dc1, _, ec1 = run_coop_eval(paths, tmp, "mr4_ct1", coop_ruleset(14, 6, "mr4_c"), 4001, 4004, sims=40, expectimax=0, trace_metrics=1, threads=1)
        _, dc4, _, ec4 = run_coop_eval(paths, tmp, "mr4_ct4", coop_ruleset(14, 6, "mr4_c"), 4001, 4004, sims=40, expectimax=0, trace_metrics=1, threads=4)
        _, dg1, eg1 = run_grem_eval(paths, tmp, "mr4_gt1", grem_config(10), 4001, 4, team_sims=40, grem_sims=40, trace_metrics=1, threads=1)
        _, dg4, eg4 = run_grem_eval(paths, tmp, "mr4_gt4", grem_config(10), 4001, 4, team_sims=40, grem_sims=40, trace_metrics=1, threads=4)
        if any(x is None for x in (dc1, dc4, dg1, dg4)):
            rec.record(probe, "mr4_thread_invariance", False, f"errs={(ec1, ec4, eg1, eg4)}")
        else:
            cdiff = first_diff(strip_elapsed(dc1), strip_elapsed(dc4))  # type: ignore[arg-type]
            gdiff = first_diff(strip_elapsed(dg1), strip_elapsed(dg4))  # type: ignore[arg-type]
            rec.record(probe, "mr4_thread_invariance", cdiff is None and gdiff is None, f"coop_diff={cdiff} grem_diff={gdiff}")

    # MR-5: Row-order / seed-permutation invariance of scorecard.py score (coop_hard, Platt active)
    # 50 games: 2/25 wins at 0.19 (emp=0.08), 23/25 wins at 0.81 (emp=0.92) => ECE=0.11, AUC=AUC_late=0.92
    mr5_specs = [(i in (0, 6), [0.19, 0.19], 7001 + i) for i in range(25)] + [
        (i not in (1, 7), [0.81, 0.81], 7026 + i) for i in range(25)
    ]
    mr5_pl = _synth_coop_master("mr5_perm", 7001, mr5_specs, step_traces=[[0.80, 0.76, 0.70, 0.60, 5, 1.2, 2]])
    mr5_pl["difficulty"] = "HARD"
    mr5_pl["ruleset_config"]["difficulty"] = "HARD"
    for r in mr5_pl["rows"]:
        r["difficulty"] = "HARD"
    mr5_sh = json.loads(json.dumps(mr5_pl))
    random.Random(1337).shuffle(mr5_sh["rows"])
    _, sc1, e1 = _run_score_cli(paths, "mr5_perm", "coop_hard", write_json(tmp / "mr5_a.json", mr5_pl), tmp / "mr5_a_sc.json")
    _, sc2, e2 = _run_score_cli(paths, "mr5_perm", "coop_hard", write_json(tmp / "mr5_b.json", mr5_sh), tmp / "mr5_b_sc.json")
    if sc1 is None or sc2 is None:
        rec.record(probe, "mr5_row_order_invariance", False, f"e1={e1} e2={e2}")
    else:
        diff = first_diff(sc1, sc2)
        platt_on = sc1.get("net_health", {}).get("platt_applied") is True
        rec.record(probe, "mr5_row_order_invariance", diff is None and platt_on, f"platt={platt_on} diff={diff}")

    # MR-6: Zero-cheating observable invariance via CLI (text-play + ref-vec --multi 1)
    leak_tokens = ("deck:", "nextevent:", "eventorder:", "hidden:", "deck_order", "hand_ids", "grem_hand")
    ptc = run_cmd([str(paths.coop_bin), "text-play", "--seed", "42"], stdin_text="q\n")
    ptg = run_cmd([str(paths.grem_bin), "--text-play"], stdin_text="0\n0\nq\n")
    coop_tp_leaks = [t for t in leak_tokens if t in ptc.stdout.lower()]
    grem_team_lines = "\n".join(ln for ln in ptg.stdout.splitlines() if "GREM " not in ln[:6])
    grem_tp_leaks = [t for t in leak_tokens if t in grem_team_lines.lower()]

    crv1, crv2 = tmp / "rv_coop1.json", tmp / "rv_coop2.json"
    grv1, grv2 = tmp / "rv_grem1.json", tmp / "rv_grem2.json"
    pc1 = run_cmd([str(paths.coop_bin), "ref-vec", "--multi", "1", "--model", str(paths.coop_model), "--out", str(crv1)])
    pc2 = run_cmd([str(paths.coop_bin), "ref-vec", "--multi", "1", "--model", str(paths.coop_model), "--out", str(crv2)])
    pg1 = run_cmd([str(paths.grem_bin), "--ref-vec", "--multi", "1", "--model", str(paths.grem_model), "--out", str(grv1)])
    pg2 = run_cmd([str(paths.grem_bin), "--ref-vec", "--multi", "1", "--model", str(paths.grem_model), "--out", str(grv2)])
    rv_ok = False
    rv_detail = ""
    if all(p.returncode == 0 for p in (pc1, pc2, pg1, pg2)):
        dc1, ec1 = try_load_json(crv1)
        dc2, ec2 = try_load_json(crv2)
        dg1, eg1 = try_load_json(grv1)
        dg2, eg2 = try_load_json(grv2)
        if all(d is not None for d in (dc1, dc2, dg1, dg2)):
            nc = len(dc1.get("states", []))
            nt = len(dg1.get("team_states", []))
            ng = len(dg1.get("grem_states", []))
            det = (dc1 == dc2) and (dg1 == dg2)
            fin = _check_all_finite(dc1) and _check_all_finite(dg1)
            rv_ok = nc == 8 and nt == 4 and ng == 4 and det and fin
            rv_detail = f"coop={nc} team={nt} grem={ng} det={det} finite={fin}"
        else:
            rv_detail = f"JSON errs={(ec1, ec2, eg1, eg2)}"
    else:
        rv_detail = f"rcs={[p.returncode for p in (pc1, pc2, pg1, pg2)]}"
    tp_ok = ptc.returncode == 0 and ptg.returncode == 0 and not coop_tp_leaks and not grem_tp_leaks
    rec.record(probe, "mr6_zero_cheating_and_ref_vec", tp_ok and rv_ok, f"tp_rc=({ptc.returncode},{ptg.returncode}) leaks=({coop_tp_leaks},{grem_tp_leaks}) {rv_detail}")

    # MR-7: Support-gate baseline consistency
    cp = write_json(tmp / "mr7_coop.json", coop_ruleset(15, 6, "crunch3_only_final", event_draw_on_clock_remaining=3))
    gp = write_json(tmp / "mr7_grem.json", grem_config(10))
    pc, dc, _ = _run_support_cli(paths, "coop_std", cp, paths.coop_manifest)
    pg, dg, _ = _run_support_cli(paths, "1v3_gremlin", gp, paths.grem_manifest)
    ok = (
        pc.returncode == 0 and pg.returncode == 0
        and dc is not None and dg is not None
        and dc.get("ok") is True and dg.get("ok") is True
        and dc.get("support", {}).get("status") == "IN_SUPPORT"
        and dg.get("support", {}).get("status") == "IN_SUPPORT"
        and dc.get("fiddliness", {}).get("cost") == 0.0
        and dg.get("fiddliness", {}).get("cost") == 0.0
    )
    rec.record(probe, "mr7_support_gate_baseline", ok, f"coop_rc={pc.returncode}/{dc.get('support', {}).get('status') if dc else None} grem_rc={pg.returncode}/{dg.get('support', {}).get('status') if dg else None}")


def probe_vault(
    paths: Paths,
    rec: Recorder,
    tmp: pathlib.Path,
    run_mode: str,
    stage_logs_path: pathlib.Path | None,
    vault_candidate: pathlib.Path | None,
    vault_model: pathlib.Path | None = None,
    vault_manifest: pathlib.Path | None = None,
    vault_coop_bin: pathlib.Path | None = None,
    vault_grem_bin: pathlib.Path | None = None,
    vault_seed_start: int = VAULT_SEED_START,
    vault_seed_end: int | None = None,
) -> None:
    probe = "vault"
    ve = (vault_seed_start + 99) if vault_seed_end is None else vault_seed_end
    check_name = f"sealed_holdout_{vault_seed_start}_{ve}"
    if vault_seed_start < VAULT_SEED_START or ve != vault_seed_start + 99:
        rec.record(
            probe,
            check_name,
            False,
            f"invalid vault range {vault_seed_start}..{ve} (must start >= {VAULT_SEED_START} and span 100 seeds)",
        )
        return
    if run_mode != "promotion":
        rec.skip(probe, check_name, "runs only in --mode promotion")
        return

    sl_ok, sl_detail, _ = validate_stage_logs(
        stage_logs_path,
        require_present=True,
        check_vault_disjoint=True,
        vault_seed_start=vault_seed_start,
        vault_seed_end=ve,
    )
    if not sl_ok:
        rec.record(probe, check_name, False, f"stage_logs_failed: {sl_detail}")
        return

    if vault_candidate is not None:
        cfg, cerr = try_load_json(vault_candidate)
        if cfg is None or not isinstance(cfg, dict):
            rec.record(probe, check_name, False, f"bad vault candidate: {cerr}")
            return
    else:
        cfg = coop_ruleset(15, 6, "crunch3_only_final", difficulty="STANDARD", event_draw_on_clock_remaining=3)

    is_1v3 = ("clock_len" in cfg) or ("rhythm" in cfg)
    v_mode = "1v3_gremlin" if is_1v3 else ("coop_hard" if str(cfg.get("difficulty", "STANDARD")).upper() == "HARD" else "coop_std")

    expected_model_sha: str | None = None
    if vault_model is not None:
        if not vault_model.is_file():
            rec.record(probe, check_name, False, f"vault_model not found: {vault_model}")
            return
        model_path = vault_model
        expected_model_sha = file_sha256(vault_model)
        if vault_manifest is not None:
            if not vault_manifest.is_file():
                rec.record(probe, check_name, False, f"vault_manifest not found: {vault_manifest}")
                return
            manifest_path = vault_manifest
        else:
            train_json_path = pathlib.Path(str(vault_model) + ".train.json")
            if not train_json_path.is_file():
                rec.record(probe, check_name, False, f"missing sidecar train metadata: {train_json_path}")
                return
            tj, tj_err = try_load_json(train_json_path)
            if not isinstance(tj, dict) or not isinstance(tj.get("support_manifest"), dict):
                rec.record(probe, check_name, False, f"missing support_manifest dict in {train_json_path}: {tj_err}")
                return
            sm = tj["support_manifest"]
            sm_sha = sm.get("model_sha256")
            if sm_sha != expected_model_sha:
                rec.record(probe, check_name, False, f"support_manifest.model_sha256={sm_sha!r} != vault_model sha256={expected_model_sha}")
                return
            manifest_path = write_json(tmp / "vault_support_manifest.json", sm)
    else:
        model_path = paths.grem_model if is_1v3 else paths.coop_model
        manifest_path = paths.grem_manifest if is_1v3 else paths.coop_manifest

    selected_coop_bin: pathlib.Path | None = None
    selected_grem_bin: pathlib.Path | None = None
    if is_1v3:
        if vault_grem_bin is not None:
            if not vault_grem_bin.is_file():
                rec.record(probe, check_name, False, f"vault_grem_bin not found: {vault_grem_bin}")
                return
            selected_grem_bin = vault_grem_bin
    else:
        if vault_coop_bin is not None:
            if not vault_coop_bin.is_file():
                rec.record(probe, check_name, False, f"vault_coop_bin not found: {vault_coop_bin}")
                return
            selected_coop_bin = vault_coop_bin
        elif vault_model is not None:
            try:
                with vault_model.open("rb") as fh:
                    hdr = fh.read(24)
                if len(hdr) == 24:
                    magic, version, _n_params, slot_dim, glob_dim, acts_dim = struct.unpack("<6I", hdr)
                    if magic == 0x4D415A32 and version == 4 and (slot_dim, glob_dim, acts_dim) != (32, 144, 46):
                        selected_coop_bin = paths.coop_spare_bin
            except OSError as exc:
                rec.record(probe, check_name, False, f"failed reading vault_model header: {exc}")
                return

    cfg_p = write_json(tmp / "vault_cfg.json", cfg)
    out_p = tmp / "vault_sc.json"
    raw_dir = tmp / "vault_raw"
    cmd = [
        sys.executable, str(paths.scorecard_cli), "eval-and-score",
        "--id", "vault_candidate", "--mode", v_mode,
        "--model", str(model_path),
        "--config-json" if is_1v3 else "--ruleset-json", str(cfg_p),
        "--master-sims", "150" if is_1v3 else "200",
        "--seed-start", str(vault_seed_start), "--seed-end", str(ve),
        "--threads", "4",
        "--support-manifest", str(manifest_path),
        "--max-fiddliness", "4.0",
        "--raw-dir", str(raw_dir), "--out", str(out_p),
    ]
    if selected_coop_bin is not None:
        cmd += ["--coop-bin", str(selected_coop_bin)]
    if selected_grem_bin is not None:
        cmd += ["--grem-bin", str(selected_grem_bin)]
    if not is_1v3:
        cmd += ["--oracle-beam1", "800", "--oracle-beam2", "4000"]
    proc = run_cmd(cmd, timeout=900)
    if proc.returncode != 0 or not out_p.exists():
        rec.record(probe, check_name, False, f"rc={proc.returncode} {tail_output(proc)}")
        return
    sc, err = try_load_json(out_p)
    if sc is None or not isinstance(sc, dict):
        rec.record(probe, check_name, False, f"JSON err: {err}")
        return
    _, h_issues, _, _ = check_ledger_entry_hygiene(sc, set())
    master_name = "master_master.json" if is_1v3 else "master.json"
    rdir = raw_dir if (raw_dir / master_name).exists() else (raw_dir / "vault_candidate")
    recount_diffs: list[str] = []
    sha_issues: list[str] = []
    seed_ok = False
    vr_len_ok = False
    w_mc: float | None = None
    w_cm: float | None = None
    try:
        _, recount_diffs = recompute_full_scorecard(
            rdir,
            sc,
            min_sims=100,
            paths=paths,
            entry_id="vault_candidate",
            support_manifest_override=(manifest_path if vault_model is not None else None),
        )
        mraw = load_json(rdir / master_name)
        mrows = mraw["rows"]
        seed_ok = [int(r["seed"]) for r in mrows] == list(range(vault_seed_start, ve + 1))
        vr_len_ok = len(mrows) == 100 and all(len(r.get("v_r", [])) == int(r["rounds_played"]) for r in mrows)
        if is_1v3:
            mc_rows = load_json(rdir / "master_child.json").get("rows", [])
            cm_rows = load_json(rdir / "child_master.json").get("rows", [])
            w_mc = (sum(1 for r in mc_rows if bool(r["won"])) / len(mc_rows)) if mc_rows else None
            w_cm = (sum(1 for r in cm_rows if bool(r["won"])) / len(cm_rows)) if cm_rows else None
        if expected_model_sha is not None:
            sha_files = (
                ("master_master.json", "mix_master.json", "child_master.json", "master_child.json")
                if is_1v3
                else ("master.json", "mix.json")
            )
            for fname in sha_files:
                fraw = load_json(rdir / fname)
                if fraw.get("model_sha256") != expected_model_sha:
                    sha_issues.append(f"{fname}.model_sha256={fraw.get('model_sha256')!r}!=vault_model")
    except Exception as exc:
        recount_diffs = [f"recount exc: {exc}"]
    g = sc.get("gates", {})
    fl = sc.get("flags", [])
    stale_abs = ("stale_net" not in g.get("failed", [])) and ("stale_net" not in fl)
    ok = not h_issues and not recount_diffs and not sha_issues and seed_ok and vr_len_ok and stale_abs and g.get("passed") is True
    rec.record(
        probe,
        check_name,
        ok,
        f"vault_range={vault_seed_start}..{ve} spent_vault={VAULT_SEED_START}..{VAULT_SEED_END} "
        f"mode={v_mode} w_master={sc.get('skill', {}).get('w_master')} w_mc={w_mc} w_cm={w_cm} "
        f"tcheb={sc.get('tchebycheff_loss')} skill={sc.get('skill')} fairness={sc.get('fairness')} "
        f"agency={sc.get('agency')} drama={sc.get('drama')} pacing={sc.get('pacing')} "
        f"net_health={sc.get('net_health')} passed={g.get('passed')} failed={g.get('failed')} flags={fl} "
        f"hygiene={h_issues} seed_ok={seed_ok} vr_len_ok={vr_len_ok} sha_issues={sha_issues} "
        f"coop_bin={selected_coop_bin.name if selected_coop_bin else 'default'} "
        f"grem_bin={selected_grem_bin.name if selected_grem_bin else 'default'} "
        f"pillars={sc.get('pillars')} variety={sc.get('variety')} recount_diffs={recount_diffs}",
    )


def parse_args() -> argparse.Namespace:
    ap = argparse.ArgumentParser(description="Ring 2 Black-Box Ombudsman v3 verifier")
    ap.add_argument("--mode", choices=("dev", "audit", "promotion"), default="audit")
    ap.add_argument("--audit-dir", type=pathlib.Path, default=REPO_ROOT / "sim" / "runs" / "wave10_audit")
    ap.add_argument("--ledger", type=pathlib.Path, default=REPO_ROOT / "ledger.jsonl")
    ap.add_argument("--stage-logs", type=pathlib.Path, default=None)
    ap.add_argument("--scorecard-cli", type=pathlib.Path, default=REPO_ROOT / "scripts" / "scorecard.py")
    ap.add_argument("--coop-bin", type=pathlib.Path, default=REPO_ROOT / "sim_cpp" / "build" / "shabbat_lab")
    ap.add_argument("--grem-bin", type=pathlib.Path, default=REPO_ROOT / "sim_cpp" / "build" / "shabbat_gremlin_az")
    ap.add_argument("--support-gate-cli", type=pathlib.Path, default=REPO_ROOT / "scripts" / "support_gate.py")
    ap.add_argument("--tier1-cli", type=pathlib.Path, default=REPO_ROOT / "scripts" / "tier1_opt.py")
    ap.add_argument("--rule-loop-cli", type=pathlib.Path, default=REPO_ROOT / "scripts" / "rule_loop.py")
    ap.add_argument("--coop-spare-bin", type=pathlib.Path, default=REPO_ROOT / "sim_cpp" / "build" / "shabbat_lab_spare")
    ap.add_argument("--grem-spare-bin", type=pathlib.Path, default=REPO_ROOT / "sim_cpp" / "build" / "shabbat_gremlin_az_spare")
    ap.add_argument("--probes", type=str, default=None, help=f"Comma-separated subset of: {','.join(ALL_PROBES)}")
    ap.add_argument("--vault-candidate", type=pathlib.Path, default=None, help="JSON ruleset/config for sealed holdout vault 9001..9100")
    ap.add_argument("--vault-model", type=pathlib.Path, default=None, help="Optional trained .bin checkpoint for sealed holdout vault 9001..9100")
    ap.add_argument("--vault-manifest", type=pathlib.Path, default=None, help="Optional support manifest JSON for --vault-model")
    ap.add_argument("--vault-coop-bin", type=pathlib.Path, default=None, help="Optional Co-op binary passed via --coop-bin to scorecard.py eval-and-score")
    ap.add_argument("--vault-grem-bin", type=pathlib.Path, default=None, help="Optional Gremlin binary passed via --grem-bin to scorecard.py eval-and-score")
    ap.add_argument("--vault-seed-start", type=int, default=VAULT_SEED_START, help="Start seed for 100-seed sealed holdout vault (must be >= 9001; end = start + 99; default 9001)")
    return ap.parse_args()


def main() -> int:
    args = parse_args()
    if args.vault_seed_start < VAULT_SEED_START:
        print(
            f"ERROR: --vault-seed-start must be >= {VAULT_SEED_START}, got {args.vault_seed_start}",
            file=sys.stderr,
        )
        return 2
    vault_seed_start = int(args.vault_seed_start)
    vault_seed_end = vault_seed_start + 99
    if args.probes is None:
        selected = set(ALL_PROBES)
    else:
        selected = {p.strip() for p in args.probes.split(",") if p.strip()}
        unknown = sorted(selected - set(ALL_PROBES))
        if unknown or not selected:
            print(f"ERROR: Invalid --probes={args.probes!r} (unknown={unknown}; valid={list(ALL_PROBES)})", file=sys.stderr)
            return 2

    paths = Paths(
        coop_bin=args.coop_bin,
        grem_bin=args.grem_bin,
        scorecard_cli=args.scorecard_cli,
        support_gate_cli=args.support_gate_cli,
        tier1_cli=args.tier1_cli,
        rule_loop_cli=args.rule_loop_cli,
        coop_spare_bin=args.coop_spare_bin,
        grem_spare_bin=args.grem_spare_bin,
    )
    rec = Recorder()
    ledger_entries: list[dict[str, Any]] = []
    p1_artifacts: dict[str, Any] = {}

    with tempfile.TemporaryDirectory(prefix="ombudsman_v3_") as tmpdir:
        tmp = pathlib.Path(tmpdir)
        if "probe3" in selected:
            ledger_entries = probe3_full_12rubric_audit(
                paths,
                rec,
                args.audit_dir,
                args.ledger,
                args.stage_logs,
                args.mode,
                vault_seed_start=vault_seed_start,
                vault_seed_end=vault_seed_end,
            )
        elif args.ledger.exists() and (selected & {"probe2", "probe2b", "probe1b"}):
            for ln in args.ledger.read_text(encoding="utf-8").splitlines():
                ln = ln.strip()
                if not ln:
                    continue
                obj, _ = try_loads_strict(ln)
                if isinstance(obj, dict):
                    ledger_entries.append(obj)

        if "probe2" in selected:
            probe2_sabotage_canaries(paths, rec, tmp, ledger_entries)
        if "probe1" in selected:
            p1_artifacts = probe1_laws_of_physics(paths, rec, tmp)
        if "probe1b" in selected:
            probe1b_sensor_liveness_and_contrast(paths, rec, tmp, args.audit_dir, ledger_entries)
        if "probe2b" in selected:
            probe2b_v3_canaries(paths, rec, tmp, ledger_entries, p1_artifacts)
        if "metamorphic" in selected:
            probe_metamorphic(paths, rec, tmp, p1_artifacts)
        if "vault" in selected:
            probe_vault(
                paths,
                rec,
                tmp,
                args.mode,
                args.stage_logs,
                args.vault_candidate,
                vault_model=args.vault_model,
                vault_manifest=args.vault_manifest,
                vault_coop_bin=args.vault_coop_bin,
                vault_grem_bin=args.vault_grem_bin,
                vault_seed_start=vault_seed_start,
                vault_seed_end=vault_seed_end,
            )

    n_pass = sum(1 for r in rec.results if r["status"] == "PASS")
    n_fail = sum(1 for r in rec.results if r["status"] == "FAIL")
    n_skip = sum(1 for r in rec.results if r["status"] == "SKIP")
    print(f"\nSUMMARY: pass={n_pass} fail={n_fail} skip={n_skip} total={len(rec.results)}")
    return 0 if rec.all_passed else 1


if __name__ == "__main__":
    sys.exit(main())
