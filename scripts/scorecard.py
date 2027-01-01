#!/usr/bin/env python3
"""12-Rubric Scorecard Engine, Anti-Goodhart Ranking & CLI for Preparing for Shabbat.

Pure Python 3.12 stdlib (zero external dependencies).
Skill ladder: Child / Family (Mixed) / Master (no Adult tier).
"""

from __future__ import annotations

import argparse
import json
import math
import random
import subprocess
import sys
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
SHABBAT_LAB = REPO_ROOT / "sim_cpp" / "build" / "shabbat_lab"
GREMLIN_AZ = REPO_ROOT / "sim_cpp" / "build" / "shabbat_gremlin_az"

ALLOWED_MODES = {"coop_std", "coop_hard", "1v3_gremlin"}
REQUIRED_TOP_KEYS = {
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
FORBIDDEN_TOP_KEYS = {
    "rows",
    "step_traces",
    "team_traces",
    "grem_traces",
    "v_r",
    "v_r_grem",
}


def _clamp01(x: float) -> float:
    if x <= 0.0:
        return 0.0
    if x >= 1.0:
        return 1.0
    return float(x)


def _r4(x: float | None) -> float | None:
    if x is None:
        return None
    if not math.isfinite(x):
        return 0.0
    return round(float(x), 6)


def _mean(xs: list[float]) -> float:
    return sum(xs) / len(xs) if xs else 0.0


def _pop_sd(xs: list[float]) -> float:
    if len(xs) <= 1:
        return 0.0
    mu = _mean(xs)
    return math.sqrt(sum((x - mu) ** 2 for x in xs) / len(xs))


def _pearson_r2(xs: list[float], ys: list[float]) -> float:
    if len(xs) < 2 or len(xs) != len(ys):
        return 0.0
    mx = _mean(xs)
    my = _mean(ys)
    num = sum((x - mx) * (y - my) for x, y in zip(xs, ys))
    dx = sum((x - mx) ** 2 for x in xs)
    dy = sum((y - my) ** 2 for y in ys)
    denom = math.sqrt(dx * dy)
    if denom <= 1e-12:
        return 0.0
    r = num / denom
    return _clamp01(r * r)


def _norm_entropy(counts: list[float]) -> float:
    k = len(counts)
    if k <= 1:
        return 0.0
    total = sum(max(0.0, c) for c in counts)
    if total <= 0.0:
        return 0.0
    h = 0.0
    for c in counts:
        if c > 0.0:
            p = c / total
            h -= p * math.log(p)
    return _clamp01(h / math.log(k))


def _geom_mean(vals: list[float]) -> float:
    if not vals:
        return 0.0
    eps = 1e-9
    return math.exp(sum(math.log(max(eps, v)) for v in vals) / len(vals))


def _band_norm(x: float, lo: float, hi: float) -> float:
    if hi <= lo:
        return 1.0 if abs(x - lo) <= 1e-9 else 0.5
    mid = 0.5 * (lo + hi)
    hw = 0.5 * (hi - lo)
    if lo <= x <= hi:
        return 1.0 - 0.2 * abs(x - mid) / hw
    dist = (lo - x) if x < lo else (x - hi)
    return 0.8 * math.exp(-2.0 * dist / max(hi - lo, 0.10))


def _lower_norm(x: float, target: float, ideal: float) -> float:
    if x >= ideal:
        return 1.0
    if x >= target:
        denom = max(ideal - target, 1e-6)
        return 0.8 + 0.2 * (x - target) / denom
    return 0.8 * math.exp(-2.0 * (target - x) / max(abs(target), 0.10))


def _sigmoid(z: float) -> float:
    if z >= 35.0:
        return 1.0
    if z <= -35.0:
        return 0.0
    return 1.0 / (1.0 + math.exp(-z))


def _logit(p: float) -> float:
    pc = min(1.0 - 1e-6, max(1e-6, p))
    return math.log(pc / (1.0 - pc))


def _log1p_exp(z: float) -> float:
    if z >= 35.0:
        return z
    if z <= -35.0:
        return math.exp(z)
    return math.log1p(math.exp(z))


def compute_ece_brier(
    v_series_list: list[list[float]],
    outcomes: list[int],
    n_bins: int = 10,
) -> tuple[float, float]:
    """Compute pooled equal-width ECE and Brier score across all rounds 0..R_i-1."""
    if len(v_series_list) != len(outcomes):
        raise ValueError("v_series_list and outcomes length mismatch")
    bin_cnt = [0] * n_bins
    bin_v_sum = [0.0] * n_bins
    bin_y_sum = [0.0] * n_bins
    total = 0
    brier_sum = 0.0

    for vr, y_raw in zip(v_series_list, outcomes):
        y = float(y_raw)
        for v_raw in vr:
            v = _clamp01(float(v_raw))
            b = min(n_bins - 1, int(v * n_bins))
            bin_cnt[b] += 1
            bin_v_sum[b] += v
            bin_y_sum[b] += y
            diff = v - y
            brier_sum += diff * diff
            total += 1

    if total == 0:
        return (0.0, 0.0)

    ece = 0.0
    for b in range(n_bins):
        if bin_cnt[b] > 0:
            v_bar = bin_v_sum[b] / bin_cnt[b]
            y_bar = bin_y_sum[b] / bin_cnt[b]
            ece += (bin_cnt[b] / total) * abs(y_bar - v_bar)
    return (ece, brier_sum / total)


def _auroc_flat(probs: list[float], labels: list[int]) -> float:
    pairs = sorted(zip(probs, labels), key=lambda t: t[0])
    n_pos = sum(1 for _, y in pairs if y == 1)
    n_neg = len(pairs) - n_pos
    if n_pos == 0 or n_neg == 0:
        return 0.5
    rank_sum_pos = 0.0
    i = 0
    m = len(pairs)
    while i < m:
        j = i + 1
        while j < m and pairs[j][0] == pairs[i][0]:
            j += 1
        avg_rank = 0.5 * (i + 1 + j)
        for k in range(i, j):
            if pairs[k][1] == 1:
                rank_sum_pos += avg_rank
        i = j
    u = rank_sum_pos - (n_pos * (n_pos + 1)) / 2.0
    return u / (n_pos * n_neg)


def compute_auroc(v_series_list: list[list[float]], outcomes: list[int]) -> float:
    """Exact pooled Mann-Whitney U AUROC across all rounds with 0.5 tie credit."""
    probs: list[float] = []
    labs: list[int] = []
    for vr, y_raw in zip(v_series_list, outcomes):
        y = 1 if y_raw else 0
        for v_raw in vr:
            probs.append(_clamp01(float(v_raw)))
            labs.append(y)
    return _auroc_flat(probs, labs)


def compute_auroc_late(v_series_list: list[list[float]], outcomes: list[int]) -> float:
    """Exact AUROC at the start of each game's final round (vr[-1])."""
    probs: list[float] = []
    labs: list[int] = []
    for vr, y_raw in zip(v_series_list, outcomes):
        if vr:
            probs.append(_clamp01(float(vr[-1])))
            labs.append(1 if y_raw else 0)
    return _auroc_flat(probs, labs)


def compute_bss_llss(
    v_series_list: list[list[float]],
    outcomes: list[int],
) -> tuple[float, float, float]:
    """Compute Brier Skill Score, Log-Loss Skill Score, and climatology UNC."""
    n = 0
    y_sum = 0.0
    bs_sum = 0.0
    ll_sum = 0.0
    eps = 1e-6
    for vr, y_raw in zip(v_series_list, outcomes):
        y = 1.0 if y_raw else 0.0
        for v_raw in vr:
            v = _clamp01(float(v_raw))
            d = v - y
            bs_sum += d * d
            vc = min(1.0 - eps, max(eps, v))
            ll_sum += -(y * math.log(vc) + (1.0 - y) * math.log(1.0 - vc))
            y_sum += y
            n += 1
    if n == 0:
        return (0.0, 0.0, 0.0)
    p_bar = y_sum / n
    unc = p_bar * (1.0 - p_bar)
    bs = bs_sum / n
    ll = ll_sum / n
    if unc <= 1e-12:
        return (0.0, 0.0, unc)
    pc = min(1.0 - eps, max(eps, p_bar))
    ll_clim = -(p_bar * math.log(pc) + (1.0 - p_bar) * math.log(1.0 - pc))
    bss = 1.0 - (bs / unc)
    llss = (1.0 - (ll / ll_clim)) if ll_clim > 1e-12 else 0.0
    return (bss, llss, unc)


def _fit_platt(xs: list[float], ys: list[float], reg: float = 1e-4) -> tuple[float, float]:
    a = 1.0
    b = 0.0

    def obj(pa: float, pb: float) -> float:
        s = 0.0
        for x, y in zip(xs, ys):
            z = pa * x + pb
            s += _log1p_exp(z) - y * z
        return s + 0.5 * reg * ((pa - 1.0) ** 2 + pb * pb)

    cur_loss = obj(a, b)
    for _ in range(25):
        ga = reg * (a - 1.0)
        gb = reg * b
        haa = reg
        hab = 0.0
        hbb = reg
        for x, y in zip(xs, ys):
            s = _sigmoid(a * x + b)
            d = s - y
            w = max(1e-9, s * (1.0 - s))
            ga += d * x
            gb += d
            haa += w * x * x
            hab += w * x
            hbb += w
        det = haa * hbb - hab * hab
        if det <= 1e-18:
            break
        da = (hbb * ga - hab * gb) / det
        db = (-hab * ga + haa * gb) / det
        if max(abs(da), abs(db)) < 1e-9:
            break
        step = 1.0
        accepted = False
        for _ in range(20):
            na = a - step * da
            nb = b - step * db
            nl = obj(na, nb)
            if math.isfinite(nl) and nl <= cur_loss + 1e-12:
                a, b, cur_loss = na, nb, nl
                accepted = True
                break
            step *= 0.5
        if not accepted:
            break
    return (a, b)


def fit_platt_diagnostics(
    v_series_list: list[list[float]],
    outcomes: list[int],
) -> tuple[float, float]:
    """Fit full-sample Platt (a, b) strictly for orientation/slope diagnostics."""
    xs: list[float] = []
    ys: list[float] = []
    classes: set[int] = set()
    for vr, y_raw in zip(v_series_list, outcomes):
        yi = 1 if y_raw else 0
        if vr:
            classes.add(yi)
        for v in vr:
            xs.append(_logit(float(v)))
            ys.append(float(yi))
    if len(classes) < 2 or not xs:
        return (1.0, 0.0)
    return _fit_platt(xs, ys)


def holm_bonferroni(p_values: list[float]) -> list[float]:
    """Holm-Bonferroni step-down adjusted p-values (preserving input order)."""
    m = len(p_values)
    if m == 0:
        return []
    indexed = sorted(enumerate(p_values), key=lambda t: t[1])
    adj = [0.0] * m
    running_max = 0.0
    for rank, (orig_idx, p) in enumerate(indexed):
        val = min(1.0, max(0.0, float(p)) * (m - rank))
        if val > running_max:
            running_max = val
        adj[orig_idx] = running_max
    return adj


def oof_platt_scale(
    v_series_list: list[list[float]],
    outcomes: list[int],
    n_folds: int = 5,
    seeds: list[int] | None = None,
) -> list[list[float]]:
    """5-fold out-of-fold Platt scaling grouped by seed % k (row-order invariant) with a >= 0.35 guard."""
    n = len(v_series_list)
    if n != len(outcomes):
        raise ValueError("v_series_list and outcomes length mismatch")
    if n == 0:
        return []
    k = max(2, min(n_folds, n))
    use_seeds = seeds is not None and len(seeds) == n
    if use_seeds:
        assert seeds is not None
        order = sorted(range(n), key=lambda idx: (int(seeds[idx]), idx))
        raw_folds = [int(seeds[i]) % k for i in range(n)]
        if len(set(raw_folds)) == k:
            fold_ids = raw_folds
        else:
            # Row-order invariant fallback for stride-k seed sets (e.g., 1000, 1005, 1010, ...)
            fold_ids = [0] * n
            for rank, idx in enumerate(order):
                fold_ids[idx] = rank % k
    else:
        order = list(range(n))
        fold_ids = [i % k for i in range(n)]
    cal_out: list[list[float]] = [[_clamp01(float(v)) for v in vr] for vr in v_series_list]

    for fold in range(k):
        tr_x: list[float] = []
        tr_y: list[float] = []
        tr_classes: set[int] = set()
        tr_games = 0
        for i in order:
            if fold_ids[i] == fold:
                continue
            tr_games += 1
            yi = 1 if outcomes[i] else 0
            tr_classes.add(yi)
            for v in v_series_list[i]:
                tr_x.append(_logit(float(v)))
                tr_y.append(float(yi))
        if tr_games < 2 or len(tr_classes) < 2 or not tr_x:
            continue
        a, b = _fit_platt(tr_x, tr_y)
        if a < 0.35:
            continue
        for i in order:
            if fold_ids[i] == fold:
                cal_out[i] = [_clamp01(_sigmoid(a * _logit(float(v)) + b)) for v in v_series_list[i]]
    return cal_out


def compute_drama_metrics(
    v_series_list: list[list[float]],
    outcomes: list[int],
    is_1v3: bool = False,
) -> dict[str, float | None]:
    """Compute Rubrics 5, 6, and 11 ambush from 0-indexed v_r[] (terminal y appended here)."""
    if len(v_series_list) != len(outcomes):
        raise ValueError("v_series_list and outcomes length mismatch")
    if not v_series_list:
        return {
            "susp": 0.0,
            "surp": 0.0,
            "comeback": 0.0,
            "zombie": 0.0,
            "zombie_loss": 0.0,
            "lead_chg": 0.0 if is_1v3 else None,
            "ambush": 0.0 if is_1v3 else None,
        }

    susps: list[float] = []
    surps: list[float] = []
    zombies: list[float] = []
    zombie_losses: list[float] = []
    dt_vals: list[float] = []
    dg_vals: list[float] = []
    lead_chgs: list[float] = []
    ambushes: list[float] = []

    for vr_raw, y_raw in zip(v_series_list, outcomes):
        y = 1 if y_raw else 0
        vr = [_clamp01(float(v)) for v in vr_raw]
        r_cnt = len(vr)
        if r_cnt == 0:
            continue
        v_full = vr + [float(y)]

        # Rubric 5: suspense (linearly recency-weighted 4v(1-v)) & surprise
        w_sum = 0.0
        s_num = 0.0
        for r, v in enumerate(vr):
            w = (r + 1) / r_cnt
            w_sum += w
            s_num += w * (4.0 * v * (1.0 - v))
        susps.append(s_num / w_sum if w_sum > 0.0 else 0.0)
        surps.append(sum(abs(v_full[r] - v_full[r - 1]) for r in range(1, r_cnt + 1)) / r_cnt)

        # Rubric 6: comeback deficits & pre-final-round permanent lock-in outside (0.05, 0.95)
        if y == 1:
            dt_vals.append(max(max(0.0, 0.5 - v) for v in vr))
        else:
            dg_vals.append(max(max(0.0, v - 0.5) for v in vr))

        if r_cnt <= 1:
            z_i = 0.0
        else:
            k_locked = 0
            for r in range(r_cnt - 2, -1, -1):
                if vr[r] <= 0.05 or vr[r] >= 0.95:
                    k_locked += 1
                else:
                    break
            z_i = k_locked / (r_cnt - 1)
        zombies.append(z_i)
        if y == 0:
            zombie_losses.append(z_i)

        if is_1v3:
            leader = 0
            flips = 0
            for v in v_full:
                if v >= 0.55:
                    new_leader = 1
                elif v <= 0.45:
                    new_leader = -1
                else:
                    continue
                if leader != 0 and new_leader != leader:
                    flips += 1
                leader = new_leader
            lead_chgs.append(float(flips))
            ambushes.append(1.0 if (vr[-1] >= 0.65 and y == 0) else 0.0)

    d_t = _mean(dt_vals) if dt_vals else 0.0
    if is_1v3:
        d_g = _mean(dg_vals) if dg_vals else 0.0
        comeback = (2.0 * d_t * d_g) / (d_t + d_g + 1e-6)
        lead_chg: float | None = _mean(lead_chgs)
        ambush: float | None = _mean(ambushes)
    else:
        comeback = d_t
        lead_chg = None
        ambush = None

    return {
        "susp": _mean(susps),
        "surp": _mean(surps),
        "comeback": comeback,
        "zombie": _mean(zombies),
        "zombie_loss": _mean(zombie_losses) if zombie_losses else 0.0,
        "lead_chg": lead_chg,
        "ambush": ambush,
    }


def compute_step_trace_metrics(
    step_traces: list[list[float | int]],
    dilemma_dq_min: float = 0.04,
) -> dict[str, float]:
    """Compute Rubrics 3, 4, and 9 cushion from 7-tuples [q_best, q_2nd, q_alt, q_cas, n_legal, h_pi, n_cushion]."""
    total = len(step_traces)
    if total == 0:
        return {
            "dilemma": 0.0,
            "triv": 0.0,
            "lookahead_q": 0.0,
            "b_eff": 1.0,
            "cushion": 0.0,
        }

    triv_cnt = 0
    ge2_cnt = 0
    dilemma_cnt = 0
    cushion_cnt = 0
    look_vals: list[float] = []
    beff_vals: list[float] = []

    for tup in step_traces:
        q_best, q_2nd, q_alt, q_cas, n_legal, h_pi, n_cushion = tup
        qb = float(q_best)
        q2 = float(q_2nd)
        qt = float(q_alt)
        qc = float(q_cas)
        nl = int(n_legal)
        hp = float(h_pi)
        nc = int(n_cushion)

        dq = qb - qt
        if nl <= 1 or dq < 0.01:
            triv_cnt += 1
        if nl >= 2:
            ge2_cnt += 1
            if dq >= dilemma_dq_min and (qb - q2) <= 0.06:
                dilemma_cnt += 1
            if nc >= 2:
                cushion_cnt += 1
            if qc >= 0.0:
                look_vals.append(qb - qc)
        beff_vals.append(math.exp(max(0.0, hp)))

    return {
        "dilemma": (dilemma_cnt / ge2_cnt) if ge2_cnt > 0 else 0.0,
        "triv": triv_cnt / total,
        "lookahead_q": _mean(look_vals) if look_vals else 0.0,
        "b_eff": _mean(beff_vals),
        "cushion": (cushion_cnt / ge2_cnt) if ge2_cnt > 0 else 0.0,
    }


def _eval_wr(ev: dict[str, Any] | None) -> float | None:
    if ev is None:
        return None
    if "rows" in ev and ev["rows"]:
        return sum(1 for r in ev["rows"] if r.get("won")) / len(ev["rows"])
    if "scorecard" in ev and "win_rate" in ev["scorecard"]:
        return float(ev["scorecard"]["win_rate"])
    if "team_win_rate" in ev:
        return float(ev["team_win_rate"])
    if "seed_wins" in ev and ev["seed_wins"]:
        return sum(1 for w in ev["seed_wins"] if w) / len(ev["seed_wins"])
    return None


def _helper_triggers(row: dict[str, Any]) -> list[int]:
    return [
        int(row.get("abba_solo_cleanups", 0)) + int(row.get("abba_clutter_guards", 0)),
        int(row.get("nael_learning_towers", 0)),
        int(row.get("mommy_free_errands", 0)) + int(row.get("mommy_cluttered_errands", 0)),
        int(row.get("mekimi_turbo_crawls", 0)),
    ]


def _coop_loss_modes(rs_cfg: dict[str, Any] | None, pooled_counts: dict[str, int]) -> int:
    c = 1  # Base clock loss (CLOCK_EOR in Co-op C++ / SHABBAT_CLOCK in synthetic fixtures)
    if rs_cfg:
        if rs_cfg.get("max_blocked_meltdown") not in (None, -1):
            c += 1
        if bool(rs_cfg.get("zone_blocked_lockout", False)):
            c += 1
    extras = {k for k in pooled_counts if k not in ("NONE", "SHABBAT_CLOCK", "CLOCK_EOR")}
    c = max(c, 1 + len(extras))
    return c


def _eval_side_health(
    v_list: list[list[float]],
    y_list: list[int],
    seeds_list: list[int] | None,
    low_var: bool,
) -> dict[str, Any]:
    ece, brier = compute_ece_brier(v_list, y_list)
    bss_raw, llss_raw, unc = compute_bss_llss(v_list, y_list)
    auc = compute_auroc(v_list, y_list)
    auc_late = compute_auroc_late(v_list, y_list)
    platt_a, _ = fit_platt_diagnostics(v_list, y_list)
    oof_v = oof_platt_scale(v_list, y_list, n_folds=5, seeds=seeds_list)
    bss_oof, llss_oof, _ = compute_bss_llss(oof_v, y_list)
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
        "ece": ece,
        "brier": brier,
        "bss_raw": bss_raw,
        "bss_oof": bss_oof,
        "llss_raw": llss_raw,
        "llss_oof": llss_oof,
        "auc": auc,
        "auc_late": auc_late,
        "platt_a": platt_a,
        "unc": unc,
        "stale_net": stale,
        "oof_v": oof_v,
    }


def build_scorecard(
    candidate_id: str,
    mode: str,
    evals: dict[str, Any],
    ruleset_config: dict[str, Any] | None = None,
    seed_range: tuple[int, int] | None = None,
    support_manifest: dict[str, Any] | None = None,
    max_fiddliness: float | None = None,
) -> dict[str, Any]:
    """Build a compact validated 12-rubric scorecard row from raw C++ eval dicts."""
    if mode not in ALLOWED_MODES:
        raise ValueError(f"Invalid mode: {mode!r}")
    is_1v3 = mode == "1v3_gremlin"
    _ = seed_range

    if is_1v3:
        master_ev = evals.get("master_master") or evals.get("master")
        if master_ev is None:
            raise ValueError("1v3_gremlin evals must contain 'master_master'")
        mix_ev = evals.get("mix_master")
        cc_ev = evals.get("child_child")
        cm_ev = evals.get("child_master")
        mc_ev = evals.get("master_child")
        w_master = float(_eval_wr(master_ev) or 0.0)
        w_child_sym = _eval_wr(cc_ev)
        w_child = _eval_wr(cm_ev)
        w_master_vs_child = _eval_wr(mc_ev)
        w_mix = _eval_wr(mix_ev)
        w_rand = _eval_wr(evals.get("random_master"))
        w_oracle = None
    else:
        master_ev = evals.get("master")
        if master_ev is None:
            raise ValueError(f"{mode} evals must contain 'master'")
        mix_ev = evals.get("mix")
        oracle_ev = evals.get("oracle")
        w_master = float(_eval_wr(master_ev) or 0.0)
        w_child_sym = None
        w_child = _eval_wr(evals.get("child"))
        w_mix = _eval_wr(mix_ev)
        w_rand = _eval_wr(evals.get("random"))
        w_master_vs_child = None
        w_oracle = float(oracle_ev["winnable_rate"]) if oracle_ev and "winnable_rate" in oracle_ev else None

    rows = master_ev.get("rows", [])
    n_seeds = len(rows) if rows else int(master_ev.get("games", master_ev.get("scorecard", {}).get("games", 0)))
    rs_cfg = ruleset_config if ruleset_config is not None else master_ev.get("config_json" if is_1v3 else "ruleset_config")

    outcomes = [1 if r.get("won") else 0 for r in rows]
    seeds_list: list[int] | None = (
        [int(r["seed"]) for r in rows] if (rows and all("seed" in r for r in rows)) else None
    )
    vr_raw = [list(r.get("v_r", [])) for r in rows]
    has_vr = bool(rows) and all(len(v) > 0 for v in vr_raw)
    n_win_g = sum(outcomes)
    n_loss_g = len(outcomes) - n_win_g
    low_var = min(n_win_g, n_loss_g) < 5

    flags: list[str] = []
    failed: list[str] = []

    # Optional pre-flight support_manifest & fiddliness budget checks
    if support_manifest is not None and rs_cfg is not None:
        scripts_dir = str(Path(__file__).resolve().parent)
        if scripts_dir not in sys.path:
            sys.path.insert(0, scripts_dir)
        from support_gate import check_model_support, compute_fiddliness
        mf = support_manifest.get("support_manifest", support_manifest)
        sup = check_model_support(mode, rs_cfg, mf)
        if sup["status"] == "COLLIDING_FEATURES":
            failed.append("colliding_features")
            flags.append("colliding_features")
        elif sup["status"] == "UNENCODED_BLIND":
            failed.append("unencoded_blind")
            flags.append("unencoded_blind")
        elif sup["status"] == "EXTRAPOLATED_VISIBLE":
            flags.append("ood_extrapolated_knobs")
        if max_fiddliness is not None:
            fid = compute_fiddliness(mode, rs_cfg)
            if fid["cost"] > max_fiddliness:
                failed.append("fiddliness_budget")
                flags.append("fiddliness_budget")

    # Rubric 12: Evaluator Health v2 (two-sided in 1v3) & seed-grouped OOF 5-fold Platt
    missing_vr = False
    if is_1v3:
        vrg_raw = [list(r.get("v_r_grem", [])) for r in rows]
        has_vrg = bool(rows) and all(len(v) > 0 for v in vrg_raw)
        if has_vr:
            h_t = _eval_side_health(vr_raw, outcomes, seeds_list, low_var)
        else:
            missing_vr = bool(rows)
            h_t = {
                "ece": 0.0, "brier": 0.0, "bss_raw": 0.0, "llss_oof": 0.0,
                "auc": 0.5, "auc_late": 0.5, "platt_a": 1.0,
                "stale_net": bool(rows), "oof_v": vr_raw,
            }
        if has_vrg:
            h_g = _eval_side_health(vrg_raw, [1 - y for y in outcomes], seeds_list, low_var)
        else:
            missing_vr = missing_vr or bool(rows)
            h_g = {
                "ece": 0.0, "brier": 0.0, "bss_raw": 0.0, "llss_oof": 0.0,
                "auc": 0.5, "auc_late": 0.5, "platt_a": 1.0,
                "stale_net": bool(rows), "oof_v": vrg_raw,
            }
        ece_t, brier_t = h_t["ece"], h_t["brier"]
        ece_g, brier_g = h_g["ece"], h_g["brier"]
        ece_max = max(ece_t, ece_g)
        brier_max = max(brier_t, brier_g)
        stale_net = h_t["stale_net"] or h_g["stale_net"]
        platt_applied = (not stale_net) and (ece_max > 0.04)
        net_health: dict[str, Any] = {
            "ece_t": _r4(ece_t),
            "ece_g": _r4(ece_g),
            "brier_t": _r4(brier_t),
            "brier_g": _r4(brier_g),
            "brier": _r4(brier_max),
            "bss": _r4(min(h_t["bss_raw"], h_g["bss_raw"])),
            "auc": _r4(min(h_t["auc"], h_g["auc"])),
            "auc_late": _r4(min(h_t["auc_late"], h_g["auc_late"])),
            "llss_oof": _r4(min(h_t["llss_oof"], h_g["llss_oof"])),
            "platt_a": _r4(min(h_t["platt_a"], h_g["platt_a"])),
            "platt_applied": platt_applied,
        }
        vr_for_drama = h_t["oof_v"] if (platt_applied and has_vr) else vr_raw
    else:
        if has_vr:
            h = _eval_side_health(vr_raw, outcomes, seeds_list, low_var)
        else:
            missing_vr = bool(rows)
            h = {
                "ece": 0.0, "brier": 0.0, "bss_raw": 0.0, "llss_oof": 0.0,
                "auc": 0.5, "auc_late": 0.5, "platt_a": 1.0,
                "stale_net": bool(rows), "oof_v": vr_raw,
            }
        ece, brier = h["ece"], h["brier"]
        ece_max = ece
        brier_max = brier
        stale_net = h["stale_net"]
        platt_applied = (not stale_net) and (ece > 0.04)
        net_health = {
            "ece": _r4(ece),
            "brier": _r4(brier),
            "bss": _r4(h["bss_raw"]),
            "auc": _r4(h["auc"]),
            "auc_late": _r4(h["auc_late"]),
            "llss_oof": _r4(h["llss_oof"]),
            "platt_a": _r4(h["platt_a"]),
            "platt_applied": platt_applied,
        }
        vr_for_drama = h["oof_v"] if (platt_applied and has_vr) else vr_raw

    if missing_vr:
        flags.append("missing_vr_traces")
    if stale_net:
        failed.append("stale_net")
        flags.append("stale_net")
    elif ece_max > 0.08:
        flags.append("mild_calibration_drift")
    if low_var and has_vr:
        flags.append("low_outcome_variance")

    drama_raw = compute_drama_metrics(vr_for_drama, outcomes, is_1v3=is_1v3)

    # Rubric 2: Fairness & Setup Correlation (calibrated sigma_0; within-subset in 1v3)
    layout_scores = [float(r.get("layout_score", 0.0)) for r in rows]
    r2_setup = _pearson_r2(layout_scores, [float(y) for y in outcomes])
    if is_1v3 and rows and all("gremlin_helper" in r for r in rows):
        groups: dict[int, list[float]] = {}
        for r, vr in zip(rows, vr_for_drama):
            if vr:
                gh = int(r["gremlin_helper"])
                groups.setdefault(gh, []).append(_clamp01(float(vr[0])))
        ss = 0.0
        cnt = 0
        for vs in groups.values():
            if vs:
                gm = _mean(vs)
                ss += sum((v - gm) ** 2 for v in vs)
                cnt += len(vs)
        sigma_0 = math.sqrt(ss / cnt) if cnt > 0 else 0.0
    else:
        opening_v0 = [_clamp01(float(vr[0])) for vr in vr_for_drama if vr]
        sigma_0 = _pop_sd(opening_v0)
    unwin = (1.0 - w_oracle) if (not is_1v3 and w_oracle is not None) else None
    luck_tax = (w_oracle - w_master) if (not is_1v3 and w_oracle is not None) else None

    # Rubrics 3, 4, 9: Step traces (STRICTLY unscaled by Platt!)
    dilemma_dq_min = 0.03 if mode == "coop_std" else 0.04
    if is_1v3:
        t_traces = [t for r in rows for t in r.get("team_traces", [])]
        g_traces = [t for r in rows for t in r.get("grem_traces", [])]
        t_step = compute_step_trace_metrics(t_traces, dilemma_dq_min=dilemma_dq_min)
        g_step = compute_step_trace_metrics(g_traces, dilemma_dq_min=dilemma_dq_min)
        pooled_step = compute_step_trace_metrics(t_traces + g_traces, dilemma_dq_min=dilemma_dq_min)
        dilemma_t = t_step["dilemma"]
        dilemma_g: float | None = g_step["dilemma"]
        cushion = t_step["cushion"]
        triv = pooled_step["triv"]
        lookahead_q = pooled_step["lookahead_q"]
        b_eff = pooled_step["b_eff"]
    else:
        c_traces = [t for r in rows for t in r.get("step_traces", [])]
        c_step = compute_step_trace_metrics(c_traces, dilemma_dq_min=dilemma_dq_min)
        dilemma_t = c_step["dilemma"]
        dilemma_g = None
        cushion = c_step["cushion"]
        triv = c_step["triv"]
        lookahead_q = c_step["lookahead_q"]
        b_eff = c_step["b_eff"]

    # Rubric 7: Pacing & Endgame Tightness
    rounds_f = [float(r.get("rounds_played", 0)) for r in rows]
    mu_r = _mean(rounds_f)
    cv_r = (_pop_sd(rounds_f) / mu_r) if mu_r > 0.0 else 0.0
    if rows:
        nail_cnt = 0
        wipe_cnt = 0
        for r in rows:
            won = bool(r.get("won"))
            spare = max(0, int(r.get("clock_remaining", 0)) - 1 + int(r.get("clock_shields_left", 0)))
            m_left = int(r.get("missions_left", 0))
            rp = float(r.get("rounds_played", 0))
            if (won and spare <= 1) or ((not won) and m_left <= 2):
                nail_cnt += 1
            if mu_r > 0.0 and rp <= 0.5 * mu_r:
                wipe_cnt += 1
        nail = nail_cnt / len(rows)
        wipe = wipe_cnt / len(rows)
    else:
        nail = 0.0
        wipe = 0.0

    # Rubric 8: Helper Equity & 1v3 Subset Balance
    h_totals = [0.0, 0.0, 0.0, 0.0]
    h_zero = [0, 0, 0, 0]
    h_elig = [0, 0, 0, 0]
    for r in rows:
        trig = _helper_triggers(r)
        gh = int(r.get("gremlin_helper", -1)) if is_1v3 else -1
        for k in range(4):
            if is_1v3 and gh == k:
                continue
            h_elig[k] += 1
            h_totals[k] += trig[k]
            if trig[k] == 0:
                h_zero[k] += 1
    h_rates = [(h_totals[k] / h_elig[k]) if h_elig[k] > 0 else 0.0 for k in range(4)]
    spot_h = _norm_entropy(h_rates)
    dead_helper = max(((h_zero[k] / h_elig[k]) if h_elig[k] > 0 else 0.0) for k in range(4))

    subset_gap: float | None = None
    if is_1v3:
        sub_wins = [0, 0, 0, 0]
        sub_cnts = [0, 0, 0, 0]
        for r in rows:
            gh = int(r.get("gremlin_helper", -1))
            if 0 <= gh < 4:
                sub_cnts[gh] += 1
                if r.get("won"):
                    sub_wins[gh] += 1
        if any(c > 0 for c in sub_cnts):
            swrs = [sub_wins[k] / sub_cnts[k] for k in range(4) if sub_cnts[k] > 0]
            subset_gap = max(swrs) - min(swrs)
        elif master_ev.get("subset_wrs"):
            swrs = [float(x) for x in master_ev["subset_wrs"]]
            subset_gap = max(swrs) - min(swrs)

    # Rubric 10: Pooled Loss Diversity (Family Mixed + Master) & Tool Diversity
    pooled_losses: dict[str, int] = {}
    pool_sources = [master_ev] + ([mix_ev] if mix_ev is not None else [])
    for src in pool_sources:
        src_rows = src.get("rows", [])
        if src_rows:
            for r in src_rows:
                if not r.get("won"):
                    lc = str(r.get("loss_category", "NONE"))
                    if lc != "NONE":
                        pooled_losses[lc] = pooled_losses.get(lc, 0) + 1
        elif is_1v3:
            c1 = int(src.get("loss_shabbat_clock", 0))
            c2 = int(src.get("loss_total_balagan", 0))
            if c1:
                pooled_losses["SHABBAT_CLOCK"] = pooled_losses.get("SHABBAT_CLOCK", 0) + c1
            if c2:
                pooled_losses["TOTAL_BALAGAN"] = pooled_losses.get("TOTAL_BALAGAN", 0) + c2
        else:
            for lc, cnt in src.get("scorecard", {}).get("loss_causes", {}).items():
                if lc != "NONE":
                    pooled_losses[lc] = pooled_losses.get(lc, 0) + int(cnt)

    if is_1v3:
        c_modes = 2
        total_l = sum(pooled_losses.values())
        loss_h: float | None = (
            _norm_entropy([float(pooled_losses.get("SHABBAT_CLOCK", 0)), float(pooled_losses.get("TOTAL_BALAGAN", 0))])
            if total_l > 0
            else None
        )
    else:
        c_modes = _coop_loss_modes(rs_cfg, pooled_losses)
        total_l = sum(pooled_losses.values())
        if c_modes < 2 or total_l == 0:
            loss_h = None
        else:
            l_vec = [float(v) for v in pooled_losses.values()]
            while len(l_vec) < c_modes:
                l_vec.append(0.0)
            loss_h = _norm_entropy(l_vec)

    if rows:
        u_ic = _mean([float(r.get("ice_coffee_uses", 0)) for r in rows])
        u_ss = _mean([float(r.get("snack_summons_uses", 0)) for r in rows])
        u_av = _mean([float(r.get("aviel_uses", 0)) for r in rows])
    else:
        tu = master_ev.get("tool_usage", master_ev.get("scorecard", {}).get("tool_usage", {}))
        u_ic = float(tu.get("ice_coffee_per_game", 0.0))
        u_ss = float(tu.get("snack_summons_per_game", 0.0))
        u_av = float(tu.get("aviel_per_game", 0.0))
    u_bars = [u_ic, u_ss, u_av]
    tool_h = _norm_entropy(u_bars)
    dead_tools = sum(1 for u in u_bars if u < 0.05)

    # Skill Ladder (Child / Family (Mixed) / Master — NO w_adult)
    r_fam = (w_mix / (w_master + 1e-6)) if w_mix is not None else None
    if is_1v3:
        b_1v3 = abs(w_master - 0.50)
        d_team = (w_master - w_child) if w_child is not None else None
        d_grem = (w_master_vs_child - w_master) if w_master_vs_child is not None else None
        asym_agency = (
            min(max(0.0, d_team), max(0.0, d_grem)) / (max(d_team, d_grem, 0.0) + 1e-6)
            if (d_team is not None and d_grem is not None)
            else None
        )
        skill: dict[str, Any] = {
            "w_child": _r4(w_child),
            "w_child_sym": _r4(w_child_sym),
            "w_mix": _r4(w_mix),
            "w_master": _r4(w_master),
            "r_fam": _r4(r_fam),
            "d_team": _r4(d_team),
            "d_grem": _r4(d_grem),
            "asym_agency": _r4(asym_agency),
        }
        fairness: dict[str, Any] = {
            "r2_setup": _r4(r2_setup),
            "sigma_0": _r4(sigma_0),
            "ambush": _r4(drama_raw["ambush"]),
        }
        agency: dict[str, Any] = {
            "dilemma_t": _r4(dilemma_t),
            "dilemma_g": _r4(dilemma_g),
            "triv": _r4(triv),
            "lookahead_q": _r4(lookahead_q),
            "b_eff": _r4(b_eff),
            "cushion": _r4(cushion),
        }
        drama: dict[str, Any] = {
            "susp": _r4(drama_raw["susp"]),
            "surp": _r4(drama_raw["surp"]),
            "comeback": _r4(drama_raw["comeback"]),
            "zombie": _r4(drama_raw["zombie"]),
            "zombie_loss": _r4(drama_raw["zombie_loss"]),
            "lead_chg": _r4(drama_raw["lead_chg"]),
        }
        variety: dict[str, Any] = {
            "spot_h": _r4(spot_h),
            "dead_helper": _r4(dead_helper),
            "subset_gap": _r4(subset_gap),
            "loss_h": _r4(loss_h),
            "tool_h": _r4(tool_h),
            "dead_tools": int(dead_tools),
        }
    else:
        b_1v3 = 0.0
        d_team = None
        d_grem = None
        asym_agency = None
        skill = {
            "w_rand": _r4(w_rand),
            "w_child": _r4(w_child),
            "w_mix": _r4(w_mix),
            "w_master": _r4(w_master),
            "w_oracle": _r4(w_oracle),
            "r_fam": _r4(r_fam),
        }
        fairness = {
            "unwin": _r4(unwin),
            "luck_tax": _r4(luck_tax),
            "r2_setup": _r4(r2_setup),
            "sigma_0": _r4(sigma_0),
        }
        agency = {
            "dilemma_t": _r4(dilemma_t),
            "triv": _r4(triv),
            "lookahead_q": _r4(lookahead_q),
            "b_eff": _r4(b_eff),
            "cushion": _r4(cushion),
        }
        drama = {
            "susp": _r4(drama_raw["susp"]),
            "surp": _r4(drama_raw["surp"]),
            "comeback": _r4(drama_raw["comeback"]),
            "zombie": _r4(drama_raw["zombie"]),
            "zombie_loss": _r4(drama_raw["zombie_loss"]),
        }
        variety = {
            "spot_h": _r4(spot_h),
            "dead_helper": _r4(dead_helper),
            "loss_h": _r4(loss_h),
            "tool_h": _r4(tool_h),
            "dead_tools": int(dead_tools),
        }

    # Degeneracy monitors over pooled decision traces & per-game counters
    pooled_traces = (t_traces + g_traces) if is_1v3 else c_traces
    n_ge2 = 0
    n_qcas_valid = 0
    n_qcas_gt_trace = 0
    n_collapse = 0
    for tup in pooled_traces:
        qb, _q2, _qt, qc, nl, hp, _nc = tup
        if int(nl) >= 2:
            n_ge2 += 1
            if float(qc) >= 0.0:
                n_qcas_valid += 1
                if float(qc) > float(qb) + 1e-4:
                    n_qcas_gt_trace += 1
            if float(hp) < 0.05:
                n_collapse += 1
    if n_ge2 > 0:
        qcas_drop = (n_ge2 - n_qcas_valid) / n_ge2
        if qcas_drop > 0.25:
            failed.append("qcas_drop")
            flags.append("qcas_drop")
        elif qcas_drop > 0.15:
            flags.append("qcas_drop_warn")
        collapse_rate = n_collapse / n_ge2
        if collapse_rate > 0.50:
            failed.append("action_collapse")
            flags.append("action_collapse")
        elif collapse_rate > 0.35:
            flags.append("action_collapse_warn")
    n_qcas_gt_row = sum(int(r.get("n_qcas_gt_qbest", 0)) for r in rows)
    n_qcas_gt = max(n_qcas_gt_trace, n_qcas_gt_row)
    if n_qcas_valid > 0 and (n_qcas_gt / n_qcas_valid) > 0.02:
        failed.append("qcas_gt_qbest")
        flags.append("qcas_gt_qbest")
    if is_1v3:
        n_fpu = sum(int(r.get("n_team_cas_fpu", 0)) + int(r.get("n_grem_cas_fpu", 0)) for r in rows)
        n_shortcut = sum(int(r.get("n_team_tactical_steps", 0)) + int(r.get("n_grem_tactical_steps", 0)) for r in rows)
    else:
        n_fpu = sum(int(r.get("n_cas_fpu_fallback", 0)) for r in rows)
        n_shortcut = sum(int(r.get("n_forced_win_steps", 0)) + int(r.get("n_expectimax_steps", 0)) for r in rows)
    if n_qcas_valid > 0:
        if n_fpu > n_qcas_valid or n_qcas_gt_row > n_qcas_valid:
            failed.append("counter_mismatch")
            flags.append("counter_mismatch")
        fpu_rate = n_fpu / n_qcas_valid
        if fpu_rate > 0.75:
            failed.append("fpu_fallback")
            flags.append("fpu_fallback")
        elif fpu_rate > 0.50:
            flags.append("fpu_fallback_warn")
    n_decisions_total = len(pooled_traces) + n_shortcut
    if n_decisions_total > 0 and (n_shortcut / n_decisions_total) > 0.40:
        flags.append("high_shortcut_rate")
    if drama_raw["surp"] > 0.28:
        flags.append("whiplash_surp")

    # Stage 1 Hard Gates
    n_losses = sum(1 for y in outcomes if y == 0)
    if mode == "coop_std":
        if w_mix is not None and not (0.55 <= w_mix <= 0.75):
            failed.append("w_mix")
        if not (0.80 <= w_master <= 0.95):
            failed.append("w_master")
        ladder = [x for x in (w_rand, w_child, w_mix, w_master, w_oracle) if x is not None]
        if any((ladder[i + 1] - ladder[i]) < -0.02 for i in range(len(ladder) - 1)):
            failed.append("monotonicity")
        if w_child is not None and (w_master - w_child) < 0.12:
            failed.append("skill_gap")
        if unwin is not None and unwin > 0.03:
            failed.append("unwin")
        if r2_setup > 0.12:
            failed.append("r2_setup")
        if triv > 0.40:
            failed.append("triv")
        if not (1.8 <= b_eff <= 4.0):
            failed.append("b_eff")
        if n_losses >= 5 and drama_raw["zombie_loss"] > 0.25:
            failed.append("zombie_loss")
        if cv_r > 0.22:
            failed.append("cv_r")
        if wipe > 0.05:
            failed.append("wipe")
        if dead_helper > 0.35:
            failed.append("dead_helper")
        if r_fam is not None and not (0.65 <= r_fam <= 0.90):
            failed.append("r_fam")
        if dead_tools > 0:
            failed.append("dead_tools")
    elif mode == "coop_hard":
        if not (0.60 <= w_master <= 0.80):
            failed.append("w_master")
        ladder = [x for x in (w_rand, w_child, w_mix, w_master, w_oracle) if x is not None]
        if any((ladder[i + 1] - ladder[i]) < -0.02 for i in range(len(ladder) - 1)):
            failed.append("monotonicity")
        if w_child is not None and (w_master - w_child) < 0.12:
            failed.append("skill_gap")
        if unwin is not None and unwin > 0.08:
            failed.append("unwin")
        if r2_setup > 0.15:
            failed.append("r2_setup")
        if triv > 0.30:
            failed.append("triv")
        if not (1.8 <= b_eff <= 4.0):
            failed.append("b_eff")
        if drama_raw["zombie"] > 0.20:
            failed.append("zombie")
        if cv_r > 0.22:
            failed.append("cv_r")
        if wipe > 0.05:
            failed.append("wipe")
        if dead_helper > 0.35:
            failed.append("dead_helper")
        if r_fam is not None and not (0.45 <= r_fam <= 0.80):
            failed.append("r_fam")
        if dead_tools > 0:
            failed.append("dead_tools")
    else:  # 1v3_gremlin
        if b_1v3 > 0.08:
            failed.append("b_1v3")
        if d_team is not None and d_team < 0.15:
            failed.append("d_team")
        if d_grem is not None and d_grem < 0.15:
            failed.append("d_grem")
        if asym_agency is not None and asym_agency < 0.45:
            failed.append("asym_agency")
        if drama_raw["ambush"] is not None and drama_raw["ambush"] > 0.08:
            failed.append("ambush")
        if r2_setup > 0.10:
            failed.append("r2_setup")
        if sigma_0 > 0.10:
            failed.append("sigma_0")
        if triv > 0.25:
            failed.append("triv")
        if not (1.8 <= b_eff <= 3.8):
            failed.append("b_eff")
        if drama_raw["zombie"] > 0.18:
            failed.append("zombie")
        if cv_r > 0.25:
            failed.append("cv_r")
        if wipe > 0.08:
            failed.append("wipe")
        if dead_helper > 0.35:
            failed.append("dead_helper")
        sub_c = [0, 0, 0, 0]
        for r in rows:
            gh = int(r.get("gremlin_helper", -1))
            if 0 <= gh < 4:
                sub_c[gh] += 1
        min_sub_n = min((c for c in sub_c if c > 0), default=max(1, n_seeds // 4))
        sub_thresh = max(0.12, 1.8 * math.sqrt(0.5 / max(1, min_sub_n)))
        if subset_gap is not None and subset_gap > sub_thresh:
            failed.append("subset_gap")
        if dead_tools > 0:
            failed.append("dead_tools")

    # Stage 2: 5 Normalized Pillars (geometric mean inside each pillar)
    susp_norm = drama_raw["susp"] / max(0.10, 4.0 * w_master * (1.0 - w_master))
    if is_1v3:
        z1 = _geom_mean([
            _band_norm(dilemma_t, 0.20, 0.45),
            _band_norm(dilemma_g if dilemma_g is not None else dilemma_t, 0.25, 0.55),
            _band_norm(lookahead_q, 0.030, 0.100),
        ])
        z2 = _geom_mean([
            _band_norm(susp_norm, 0.50, 0.78),
            _band_norm(drama_raw["comeback"], 0.07, 0.16),
            _band_norm(nail, 0.50, 0.80),
        ])
        z3_items = [spot_h, tool_h]
        if loss_h is not None:
            z3_items.append(loss_h)
        z3 = _geom_mean(z3_items)
        z4 = _clamp01(1.0 - b_1v3 / 0.15)
        d_min = min(d_team, d_grem) if (d_team is not None and d_grem is not None) else 0.20
        z5 = _lower_norm(d_min, 0.15, 0.30)
    else:
        if mode == "coop_std":
            dil_lo, dil_hi = 0.15, 0.40
            lk_lo, lk_hi = 0.015, 0.060
        else:
            dil_lo, dil_hi = 0.20, 0.45
            lk_lo, lk_hi = 0.025, 0.090
        z1 = _geom_mean([
            _band_norm(dilemma_t, dil_lo, dil_hi),
            _band_norm(lookahead_q, lk_lo, lk_hi),
        ])
        cb_norm = drama_raw["comeback"] / max(0.01, 0.1931 * (1.0 - w_master) / max(w_master, 0.05))
        z2 = _geom_mean([
            _band_norm(susp_norm, 0.50, 0.78),
            _band_norm(cb_norm, 0.35, 0.70),
            _band_norm(nail, 0.55, 0.85),
        ])
        z3_items = [spot_h, tool_h]
        if loss_h is not None:
            z3_items.append(loss_h)
        z3 = _geom_mean(z3_items)
        rfam_lo, rfam_hi = (0.45, 0.80) if mode == "coop_hard" else (0.65, 0.90)
        z4 = _band_norm(r_fam, rfam_lo, rfam_hi) if r_fam is not None else 0.80
        gap_cm = (w_master - w_child) if w_child is not None else 0.25
        z5 = _lower_norm(gap_cm, 0.12, 0.40)

    pillars = [_clamp01(z) for z in (z1, z2, z3, z4, z5)]
    regrets = [1.0 - z for z in pillars]
    tcheb = max(regrets) + 0.05 * sum(regrets)

    row: dict[str, Any] = {
        "id": candidate_id,
        "mode": mode,
        "n_seeds": int(n_seeds),
        "net_health": net_health,
        "gates": {"passed": len(failed) == 0, "failed": failed},
        "skill": skill,
        "fairness": fairness,
        "agency": agency,
        "drama": drama,
        "pacing": {
            "nail": _r4(nail),
            "mu_r": _r4(mu_r),
            "cv_r": _r4(cv_r),
            "wipe": _r4(wipe),
        },
        "variety": variety,
        "pillars": [_r4(z) for z in pillars],
        "pareto_rank": None,
        "tchebycheff_loss": _r4(tcheb),
        "flags": flags,
    }
    return row


def _dominates(p_a: list[float], p_b: list[float]) -> bool:
    return all(a >= b - 1e-12 for a, b in zip(p_a, p_b)) and any(a > b + 1e-12 for a, b in zip(p_a, p_b))


def _band_viol(x: float | None, lo: float, hi: float) -> float:
    if x is None:
        return 0.0
    if x < lo:
        return lo - x
    if x > hi:
        return x - hi
    return 0.0


def _compute_max_violation(sc: dict[str, Any]) -> float:
    mode = sc.get("mode", "coop_std")
    nh = sc.get("net_health", {})
    sk = sc.get("skill", {})
    fa = sc.get("fairness", {})
    ag = sc.get("agency", {})
    dr = sc.get("drama", {})
    pa = sc.get("pacing", {})
    va = sc.get("variety", {})
    failed = set(sc.get("gates", {}).get("failed", []))

    if "stale_net" in failed:
        if mode == "1v3_gremlin":
            ece_m = max(float(nh.get("ece_t") or 0.0), float(nh.get("ece_g") or 0.0))
            bs_m = max(float(nh.get("brier_t") or 0.0), float(nh.get("brier_g") or 0.0), float(nh.get("brier") or 0.0))
        else:
            ece_m = float(nh.get("ece") or 0.0)
            bs_m = float(nh.get("brier") or 0.0)
        return 10.0 + max(0.0, ece_m - 0.15, bs_m - 0.24)

    viols = [0.0]
    if mode == "coop_std":
        viols.append(_band_viol(sk.get("w_mix"), 0.55, 0.75))
        viols.append(_band_viol(sk.get("w_master"), 0.80, 0.95))
        if sk.get("w_child") is not None and sk.get("w_master") is not None:
            viols.append(max(0.0, 0.12 - (float(sk["w_master"]) - float(sk["w_child"]))))
        viols.append(max(0.0, float(fa.get("unwin") or 0.0) - 0.03))
        viols.append(max(0.0, float(fa.get("r2_setup") or 0.0) - 0.12))
        viols.append(max(0.0, float(ag.get("triv") or 0.0) - 0.40))
        viols.append(_band_viol(ag.get("b_eff"), 1.8, 4.0))
        if "zombie_loss" in failed:
            viols.append(max(0.0, float(dr.get("zombie_loss") or 0.0) - 0.25))
        viols.append(max(0.0, float(pa.get("cv_r") or 0.0) - 0.22))
        viols.append(max(0.0, float(pa.get("wipe") or 0.0) - 0.05))
        viols.append(max(0.0, float(va.get("dead_helper") or 0.0) - 0.35))
        viols.append(_band_viol(sk.get("r_fam"), 0.65, 0.90))
        viols.append(float(va.get("dead_tools") or 0) * 0.10)
    elif mode == "coop_hard":
        viols.append(_band_viol(sk.get("w_master"), 0.60, 0.80))
        if sk.get("w_child") is not None and sk.get("w_master") is not None:
            viols.append(max(0.0, 0.12 - (float(sk["w_master"]) - float(sk["w_child"]))))
        viols.append(max(0.0, float(fa.get("unwin") or 0.0) - 0.08))
        viols.append(max(0.0, float(fa.get("r2_setup") or 0.0) - 0.15))
        viols.append(max(0.0, float(ag.get("triv") or 0.0) - 0.30))
        viols.append(_band_viol(ag.get("b_eff"), 1.8, 4.0))
        viols.append(max(0.0, float(dr.get("zombie") or 0.0) - 0.20))
        viols.append(max(0.0, float(pa.get("cv_r") or 0.0) - 0.22))
        viols.append(max(0.0, float(pa.get("wipe") or 0.0) - 0.05))
        viols.append(max(0.0, float(va.get("dead_helper") or 0.0) - 0.35))
        viols.append(_band_viol(sk.get("r_fam"), 0.45, 0.80))
        viols.append(float(va.get("dead_tools") or 0) * 0.10)
    else:
        viols.append(max(0.0, abs(float(sk.get("w_master") or 0.5) - 0.50) - 0.08))
        if sk.get("d_team") is not None:
            viols.append(max(0.0, 0.15 - float(sk["d_team"])))
        if sk.get("d_grem") is not None:
            viols.append(max(0.0, 0.15 - float(sk["d_grem"])))
        if sk.get("asym_agency") is not None:
            viols.append(max(0.0, 0.45 - float(sk["asym_agency"])))
        viols.append(max(0.0, float(fa.get("ambush") or 0.0) - 0.08))
        viols.append(max(0.0, float(fa.get("r2_setup") or 0.0) - 0.10))
        viols.append(max(0.0, float(fa.get("sigma_0") or 0.0) - 0.10))
        viols.append(max(0.0, float(ag.get("triv") or 0.0) - 0.25))
        viols.append(_band_viol(ag.get("b_eff"), 1.8, 3.8))
        viols.append(max(0.0, float(dr.get("zombie") or 0.0) - 0.18))
        viols.append(max(0.0, float(pa.get("cv_r") or 0.0) - 0.25))
        viols.append(max(0.0, float(pa.get("wipe") or 0.0) - 0.08))
        viols.append(max(0.0, float(va.get("dead_helper") or 0.0) - 0.35))
        n_sub = max(1, int(sc.get("n_seeds", 0)) // 4)
        sub_thresh = max(0.12, 1.8 * math.sqrt(0.5 / n_sub))
        viols.append(max(0.0, float(va.get("subset_gap") or 0.0) - sub_thresh))
        viols.append(float(va.get("dead_tools") or 0) * 0.10)

    mv = max(viols)
    if mv <= 0.0 and failed:
        return 0.01 * len(failed)
    return mv


def rank_candidates(scorecards: list[dict[str, Any]]) -> list[dict[str, Any]]:
    """3-stage anti-Goodhart ranking: Hard Gates -> 5-Pillar Pareto -> Augmented Tchebycheff."""
    passers = [json.loads(json.dumps(sc)) for sc in scorecards if sc.get("gates", {}).get("passed")]
    failers = [json.loads(json.dumps(sc)) for sc in scorecards if not sc.get("gates", {}).get("passed")]

    # Assign Pareto front ranks by iterative non-dominated peeling
    remaining = list(range(len(passers)))
    rank = 1
    while remaining:
        front: list[int] = []
        for i in remaining:
            pi = [float(x) for x in passers[i].get("pillars", [])]
            if not any(_dominates([float(x) for x in passers[j].get("pillars", [])], pi) for j in remaining if j != i):
                front.append(i)
        for i in front:
            passers[i]["pareto_rank"] = rank
        remaining = [i for i in remaining if i not in front]
        rank += 1

    passers.sort(key=lambda c: (int(c["pareto_rank"]), float(c.get("tchebycheff_loss", 1e9)), str(c.get("id", ""))))
    for c in failers:
        c["pareto_rank"] = None
    failers.sort(
        key=lambda c: (
            round(_compute_max_violation(c), 6),
            float(c.get("tchebycheff_loss", 1e9)),
            len(c.get("gates", {}).get("failed", [])),
            str(c.get("id", "")),
        )
    )
    return passers + failers


def paired_mcnemar_test(wins_a: list[int], wins_b: list[int]) -> dict[str, float | int]:
    """Exact two-sided McNemar test on paired binary outcomes + continuity-corrected chi2."""
    if len(wins_a) != len(wins_b):
        raise ValueError("Paired arrays must have equal length")
    n = len(wins_a)
    n10 = sum(1 for a, b in zip(wins_a, wins_b) if int(a) == 1 and int(b) == 0)
    n01 = sum(1 for a, b in zip(wins_a, wins_b) if int(a) == 0 and int(b) == 1)
    diff = ((sum(int(a) for a in wins_a) - sum(int(b) for b in wins_b)) / n) if n > 0 else 0.0
    disc = n10 + n01
    if disc == 0:
        return {"n10": 0, "n01": 0, "diff": diff, "p_value": 1.0, "chi2_cc": 0.0}
    k = min(n10, n01)
    denom = float(1 << disc) if disc <= 1000 else math.inf
    if disc <= 1000:
        tail = sum(math.comb(disc, i) for i in range(k + 1)) / denom
        p_val = min(1.0, 2.0 * tail)
    else:
        # Normal approximation fallback for very large discordant counts
        z = (abs(n10 - n01) - 1.0) / math.sqrt(disc)
        p_val = math.erfc(max(0.0, z) / math.sqrt(2.0))
    chi2_cc = ((max(0.0, abs(n10 - n01) - 1.0)) ** 2) / disc
    return {"n10": n10, "n01": n01, "diff": diff, "p_value": p_val, "chi2_cc": chi2_cc}


def paired_bootstrap_ci(
    vals_a: list[float],
    vals_b: list[float],
    n_boot: int = 2000,
    alpha: float = 0.05,
    seed: int = 42,
) -> tuple[float, float, float]:
    """Deterministic paired bootstrap confidence interval for mean(vals_a - vals_b)."""
    if len(vals_a) != len(vals_b):
        raise ValueError("Paired arrays must have equal length")
    n = len(vals_a)
    if n == 0:
        return (0.0, 0.0, 0.0)
    diffs = [float(a) - float(b) for a, b in zip(vals_a, vals_b)]
    obs_mean = _mean(diffs)
    rng = random.Random(seed)
    boot_means: list[float] = []
    for _ in range(n_boot):
        s = 0.0
        for _ in range(n):
            s += diffs[rng.randrange(n)]
        boot_means.append(s / n)
    boot_means.sort()
    lo_idx = max(0, min(n_boot - 1, int(math.floor((alpha / 2.0) * (n_boot - 1)))))
    hi_idx = max(0, min(n_boot - 1, int(math.ceil((1.0 - alpha / 2.0) * (n_boot - 1)))))
    return (obs_mean, boot_means[lo_idx], boot_means[hi_idx])


def estimate_tokens(row: dict[str, Any]) -> int:
    """Conservative token estimate from compact JSON string length."""
    compact = json.dumps(row, separators=(",", ":"))
    return math.ceil(len(compact) / 3.2)


def _assert_all_finite(obj: Any, path: str = "$") -> None:
    if isinstance(obj, float):
        if not math.isfinite(obj):
            raise ValueError(f"Non-finite float at {path}: {obj!r}")
    elif isinstance(obj, dict):
        for k, v in obj.items():
            _assert_all_finite(v, f"{path}.{k}")
    elif isinstance(obj, list):
        for idx, v in enumerate(obj):
            _assert_all_finite(v, f"{path}[{idx}]")


def validate_scorecard_row(row: dict[str, Any]) -> None:
    """Strict schema and < 400-token budget linter for ledger.jsonl rows."""
    if not isinstance(row, dict):
        raise ValueError("Scorecard row must be a JSON object")
    _assert_all_finite(row)
    for bad in FORBIDDEN_TOP_KEYS:
        if bad in row:
            raise ValueError(f"Forbidden raw key in scorecard row: {bad}")
    missing = REQUIRED_TOP_KEYS - set(row.keys())
    if missing:
        raise ValueError(f"Missing required scorecard keys: {sorted(missing)}")
    if row["mode"] not in ALLOWED_MODES:
        raise ValueError(f"Invalid scorecard mode: {row['mode']!r}")
    n_seeds = row.get("n_seeds")
    if not isinstance(n_seeds, int) or isinstance(n_seeds, bool) or n_seeds < 1:
        raise ValueError(f"n_seeds must be a positive int (>= 1), got {n_seeds!r}")
    skill = row.get("skill")
    if not isinstance(skill, dict):
        raise ValueError("skill must be an object")
    if "w_adult" in skill:
        raise ValueError("Deprecated skill key 'w_adult' is forbidden")
    pillars = row.get("pillars")
    if not isinstance(pillars, list) or len(pillars) != 5:
        raise ValueError("pillars must be a list of 5 floats")
    for idx, p in enumerate(pillars):
        if not isinstance(p, (int, float)) or isinstance(p, bool) or not math.isfinite(p) or not (0.0 <= float(p) <= 1.0):
            raise ValueError(f"pillars[{idx}] must be finite in [0, 1], got {p!r}")
    tcheb = row.get("tchebycheff_loss")
    if not isinstance(tcheb, (int, float)) or isinstance(tcheb, bool) or not math.isfinite(tcheb) or float(tcheb) < 0.0:
        raise ValueError(f"tchebycheff_loss must be finite and >= 0, got {tcheb!r}")
    pr = row.get("pareto_rank")
    if pr is not None and (not isinstance(pr, int) or isinstance(pr, bool) or pr < 1):
        raise ValueError(f"pareto_rank must be None or int >= 1, got {pr!r}")
    if not isinstance(row.get("flags"), list):
        raise ValueError("flags must be a list")
    gates = row.get("gates")
    if not isinstance(gates, dict) or not isinstance(gates.get("passed"), bool) or not isinstance(gates.get("failed"), list):
        raise ValueError("gates must have bool 'passed' and list 'failed'")
    failed = gates["failed"]
    if not all(isinstance(x, str) for x in failed):
        raise ValueError("gates.failed entries must all be strings")
    if len(set(failed)) != len(failed):
        raise ValueError(f"gates.failed contains duplicate entries: {failed!r}")
    if gates["passed"] != (len(failed) == 0):
        raise ValueError(f"gates.passed={gates['passed']!r} inconsistent with failed={failed!r}")
    toks = estimate_tokens(row)
    if toks >= 400:
        raise ValueError(f"Scorecard row exceeds 400-token budget: {toks} tokens")


def append_ledger(ledger_path: Path, row: dict[str, Any]) -> None:
    validate_scorecard_row(row)
    ledger_path.parent.mkdir(parents=True, exist_ok=True)
    with ledger_path.open("a", encoding="utf-8") as fh:
        fh.write(json.dumps(row, separators=(",", ":")) + "\n")


def _run_cmd(args: list[str]) -> None:
    proc = subprocess.run(args, cwd=str(REPO_ROOT), capture_output=True, text=True)
    if proc.returncode != 0:
        raise RuntimeError(f"Command failed ({proc.returncode}): {' '.join(args)}\n{proc.stderr}\n{proc.stdout}")


def _load_json(path: str | Path) -> dict[str, Any]:
    return json.loads(Path(path).read_text(encoding="utf-8"))


def _cli_score(args: argparse.Namespace) -> int:
    evals: dict[str, Any] = {}
    if args.mode == "1v3_gremlin":
        for key, path in [
            ("master_master", args.master),
            ("child_child", args.child_sym),
            ("child_master", args.child),
            ("master_child", args.master_child),
            ("mix_master", args.mix),
        ]:
            if path:
                evals[key] = _load_json(path)
    else:
        for key, path in [
            ("random", args.random),
            ("child", args.child),
            ("mix", args.mix),
            ("master", args.master),
            ("oracle", args.oracle),
        ]:
            if path:
                evals[key] = _load_json(path)

    rs_cfg = _load_json(args.ruleset_json) if args.ruleset_json else None
    sup_mf = _load_json(args.support_manifest) if args.support_manifest else None
    sc = build_scorecard(
        args.id,
        args.mode,
        evals,
        ruleset_config=rs_cfg,
        support_manifest=sup_mf,
        max_fiddliness=args.max_fiddliness,
    )
    validate_scorecard_row(sc)
    out_text = json.dumps(sc, indent=2) + "\n"
    if args.out:
        Path(args.out).parent.mkdir(parents=True, exist_ok=True)
        Path(args.out).write_text(out_text, encoding="utf-8")
    else:
        sys.stdout.write(out_text)
    if args.append_ledger:
        append_ledger(Path(args.append_ledger), sc)
    return 0


def _cli_eval_and_score(args: argparse.Namespace) -> int:
    raw_dir = Path(args.raw_dir) if args.raw_dir else (REPO_ROOT / "sim" / "runs" / "scorecard_raw" / args.id)
    raw_dir.mkdir(parents=True, exist_ok=True)
    evals: dict[str, Any] = {}
    s0 = int(args.seed_start)
    s1 = int(args.seed_end)
    count = s1 - s0 + 1
    if count <= 0:
        raise ValueError("seed_end must be >= seed_start")

    if args.mode == "1v3_gremlin":
        grem_bin = str(getattr(args, "grem_bin", GREMLIN_AZ) or GREMLIN_AZ)
        base = [grem_bin, "--eval", "--seeds", str(s0), str(count), "--threads", str(args.threads)]
        if args.config_json:
            base += ["--config-json", str(args.config_json)]
        else:
            base += [
                "--rhythm", "end3", "--grem-plays", "3", "--balagan", "5",
                "--clocks", "6", "--start-tools", "2", "--tool-on-tc", "1",
                "--box-aviel", "1", "--allow-lure", "0", "--missions", str(args.missions),
            ]
        matchups = [
            ("master_master", "az", "az", args.master_sims, args.master_sims, True),
            ("child_child", "heur", "heur", 0, 0, False),
            ("child_master", "heur", "az", 0, args.master_sims, False),
            ("master_child", "az", "heur", args.master_sims, 0, False),
            ("mix_master", "mixed", "az", args.master_sims, args.master_sims, False),
        ]
        for key, tp, gp, ts, gs, tr in matchups:
            out_p = raw_dir / f"{key}.json"
            cmd = list(base) + [
                "--model", str(args.model),
                "--team-policy", tp, "--grem-policy", gp,
                "--team-sims", str(ts), "--grem-sims", str(gs),
                "--out", str(out_p),
            ]
            if tr:
                cmd += ["--trace-metrics", "1"]
            _run_cmd(cmd)
            evals[key] = _load_json(out_p)
        rs_cfg = evals["master_master"].get("config_json")
    else:
        diff = "HARD" if args.mode == "coop_hard" else args.difficulty
        rs_flags = (
            ["--ruleset-json", str(args.ruleset_json)]
            if args.ruleset_json
            else ["--ruleset", str(args.ruleset), "--difficulty", str(diff)]
        )
        tiers = [
            ("random", "random", 0, 0, False, False),
            ("child", "casual", 0, 0, False, False),
            ("mix", "mixed", args.master_sims, 0, False, False),
            ("master", "master", args.master_sims, 1, True, True),
        ]
        coop_bin = str(getattr(args, "coop_bin", SHABBAT_LAB) or SHABBAT_LAB)
        for key, pol, sims, ex, tr, st in tiers:
            out_p = raw_dir / f"{key}.json"
            cmd = [
                coop_bin, "eval", *rs_flags,
                "--policy", pol,
                "--seed-start", str(s0), "--seed-end", str(s1),
                "--threads", str(args.threads),
                "--out", str(out_p),
            ]
            if pol in ("mixed", "master"):
                cmd += ["--model", str(args.model), "--sims", str(sims), "--expectimax", str(ex)]
            if tr:
                cmd += ["--trace-metrics", "1"]
            if st:
                cmd += ["--spare-tiebreak", "1"]
            _run_cmd(cmd)
            evals[key] = _load_json(out_p)

        out_o = raw_dir / "oracle.json"
        _run_cmd([
            coop_bin, "oracle", *rs_flags,
            "--seed-start", str(s0), "--seed-end", str(s1),
            "--beam1", str(args.oracle_beam1), "--beam2", str(args.oracle_beam2),
            "--threads", str(args.threads),
            "--out", str(out_o),
        ])
        evals["oracle"] = _load_json(out_o)
        rs_cfg = evals["master"].get("ruleset_config")

    sup_mf = _load_json(args.support_manifest) if args.support_manifest else None
    sc = build_scorecard(
        args.id,
        args.mode,
        evals,
        ruleset_config=rs_cfg,
        seed_range=(s0, s1),
        support_manifest=sup_mf,
        max_fiddliness=args.max_fiddliness,
    )
    validate_scorecard_row(sc)
    out_text = json.dumps(sc, indent=2) + "\n"
    if args.out:
        Path(args.out).parent.mkdir(parents=True, exist_ok=True)
        Path(args.out).write_text(out_text, encoding="utf-8")
    else:
        sys.stdout.write(out_text)
    if args.append_ledger:
        append_ledger(Path(args.append_ledger), sc)
    return 0


def _cli_rank(args: argparse.Namespace) -> int:
    cards: list[dict[str, Any]] = []
    for p_str in args.inputs:
        txt = Path(p_str).read_text(encoding="utf-8").strip()
        if not txt:
            continue
        if p_str.endswith(".jsonl"):
            for line in txt.splitlines():
                if line.strip():
                    cards.append(json.loads(line))
        else:
            obj = json.loads(txt)
            if isinstance(obj, list):
                cards.extend(obj)
            else:
                cards.append(obj)
    ranked = rank_candidates(cards)
    out_text = json.dumps(ranked, indent=2) + "\n"
    if args.out:
        Path(args.out).parent.mkdir(parents=True, exist_ok=True)
        Path(args.out).write_text(out_text, encoding="utf-8")
    else:
        sys.stdout.write(out_text)
    return 0


def _cli_compare(args: argparse.Namespace) -> int:
    k_cmp = int(args.num_comparisons)
    if k_cmp < 1:
        raise ValueError("--num-comparisons must be >= 1")
    da = _load_json(args.eval_a)
    db = _load_json(args.eval_b)
    if isinstance(da.get("rows"), list) and isinstance(db.get("rows"), list):
        ra, rb = da["rows"], db["rows"]
        if ra and rb and all(isinstance(r, dict) and "seed" in r for r in ra) and all(isinstance(r, dict) and "seed" in r for r in rb):
            sa = [int(r["seed"]) for r in ra]
            sb = [int(r["seed"]) for r in rb]
            if sa != sb:
                raise ValueError(f"Paired compare requires identical seed sequences (got {sa[:3]}.. vs {sb[:3]}..)")
    if "seed_start" in da and "seed_start" in db and int(da["seed_start"]) != int(db["seed_start"]):
        raise ValueError(f"Paired compare seed_start mismatch: {da['seed_start']} != {db['seed_start']}")
    if "seed_end" in da and "seed_end" in db and int(da["seed_end"]) != int(db["seed_end"]):
        raise ValueError(f"Paired compare seed_end mismatch: {da['seed_end']} != {db['seed_end']}")
    wa = [int(x) for x in da["seed_wins"]]
    wb = [int(x) for x in db["seed_wins"]]
    mc = paired_mcnemar_test(wa, wb)
    mean_d, lo, hi = paired_bootstrap_ci([float(x) for x in wa], [float(x) for x in wb], seed=args.seed)
    alpha_adj = 0.05 / k_cmp
    p_adj = min(1.0, float(mc["p_value"]) * k_cmp)
    if k_cmp == 1:
        mean_adj, lo_adj, hi_adj = mean_d, lo, hi
    else:
        mean_adj, lo_adj, hi_adj = paired_bootstrap_ci(
            [float(x) for x in wa], [float(x) for x in wb], alpha=alpha_adj, seed=args.seed
        )
    res = {
        "mcnemar": mc,
        "bootstrap_ci_95": {"mean_diff": mean_d, "ci_low": lo, "ci_high": hi},
        "num_comparisons": k_cmp,
        "p_value_adj": p_adj,
        "bootstrap_ci_adj": {"alpha": alpha_adj, "mean_diff": mean_adj, "ci_low": lo_adj, "ci_high": hi_adj},
        "significant": bool(p_adj < 0.05),
    }
    sys.stdout.write(json.dumps(res, indent=2) + "\n")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="12-Rubric Scorecard Engine (pure stdlib)")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_score = sub.add_parser("score", help="Build scorecard from raw eval JSON files")
    p_score.add_argument("--id", required=True)
    p_score.add_argument("--mode", required=True, choices=sorted(ALLOWED_MODES))
    p_score.add_argument("--master", required=True)
    p_score.add_argument("--mix")
    p_score.add_argument("--child")
    p_score.add_argument("--random")
    p_score.add_argument("--oracle")
    p_score.add_argument("--child-sym")
    p_score.add_argument("--master-child")
    p_score.add_argument("--ruleset-json")
    p_score.add_argument("--support-manifest")
    p_score.add_argument("--max-fiddliness", type=float)
    p_score.add_argument("--out")
    p_score.add_argument("--append-ledger")
    p_score.set_defaults(func=_cli_score)

    p_ev = sub.add_parser("eval-and-score", help="Run full skill ladder evals and emit scorecard")
    p_ev.add_argument("--id", required=True)
    p_ev.add_argument("--mode", required=True, choices=sorted(ALLOWED_MODES))
    p_ev.add_argument("--model", required=True)
    p_ev.add_argument("--ruleset", default="crunch3_only_final")
    p_ev.add_argument("--difficulty", default="STANDARD")
    p_ev.add_argument("--ruleset-json")
    p_ev.add_argument("--config-json")
    p_ev.add_argument("--missions", type=int, default=10)
    p_ev.add_argument("--master-sims", type=int, default=400)
    p_ev.add_argument("--oracle-beam1", type=int, default=800)
    p_ev.add_argument("--oracle-beam2", type=int, default=4000)
    p_ev.add_argument("--seed-start", type=int, default=3001)
    p_ev.add_argument("--seed-end", type=int, default=3200)
    p_ev.add_argument("--threads", type=int, default=4)
    p_ev.add_argument("--support-manifest")
    p_ev.add_argument("--max-fiddliness", type=float)
    p_ev.add_argument("--raw-dir")
    p_ev.add_argument("--out")
    p_ev.add_argument("--append-ledger")
    p_ev.add_argument("--coop-bin", default=str(SHABBAT_LAB), help="Optional override path for shabbat_lab binary")
    p_ev.add_argument("--grem-bin", default=str(GREMLIN_AZ), help="Optional override path for shabbat_gremlin_az binary")
    p_ev.set_defaults(func=_cli_eval_and_score)

    p_rk = sub.add_parser("rank", help="Rank scorecards via Hard Gates -> Pareto -> Tchebycheff")
    p_rk.add_argument("inputs", nargs="+")
    p_rk.add_argument("--out")
    p_rk.set_defaults(func=_cli_rank)

    p_cmp = sub.add_parser("compare", help="Paired McNemar + 95%% bootstrap CI on two eval JSONs")
    p_cmp.add_argument("eval_a")
    p_cmp.add_argument("eval_b")
    p_cmp.add_argument("--seed", type=int, default=42)
    p_cmp.add_argument("--num-comparisons", type=int, default=1)
    p_cmp.set_defaults(func=_cli_compare)

    args = parser.parse_args(argv)
    try:
        return int(args.func(args))
    except ValueError as exc:
        sys.stderr.write(f"ERROR: {exc}\n")
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
