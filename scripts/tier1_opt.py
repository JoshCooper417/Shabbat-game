#!/usr/bin/env python3
"""Zero-Token Tier 1 Parametric Optimizer (Master Plan v3, Phase 3).

Features (pure Python 3.12 stdlib, zero external dependencies):
- Strict schema validation & canonicalization (excludes non-canonical Gremlin
  (rhythm, grem_plays) pairs, Co-op tool-inventory violations, and colliding features).
- Signed difficulty partial-order cone pruning (drift-aware: disables lower cone
  pruning and widens L - 0.18 on Moderate/OOD-High drift during Stages 1-2;
  Oracle beam-slack 0.05 on Co-op Stage 0).
- total_chores binary search for 2-3 knob sweeps (>24 configs) and seeded LHS +
  1-step local coordinate refinement for >3 knob sweeps.
- 5-stage multi-fidelity ASHA on strictly pairwise-disjoint paired seed blocks:
    Stage 0/1: 1001..1024 (24)
    Stage 2:   1025..1084 (60)
    Stage 3:   2001..2120 (120, Lean Audit + two-sided Rubric 12 drift guard)
    Stage 4:   3001..3200 (200, Warm-Start FT if triggered + Full Skill Ladder + ±1 snap)
    Champion:  4001..4500 (500, Paired McNemar + bootstrap CI vs incumbent)
- Atomic on-disk crash/resume cache (eval_cache.jsonl) guaranteeing zero duplicate
  (config_hash, stage, model_id) evaluations across restarts.
- Emits Ombudsman Probe 3-compatible stage_logs.json.
"""

from __future__ import annotations

import argparse
import hashlib
import itertools
import json
import math
import os
import random
import subprocess
import sys
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
SCRIPTS_DIR = Path(__file__).resolve().parent
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

from scorecard import (  # noqa: E402
    ALLOWED_MODES,
    GREMLIN_AZ,
    SHABBAT_LAB,
    append_ledger,
    build_scorecard,
    paired_bootstrap_ci,
    paired_mcnemar_test,
    rank_candidates,
    validate_scorecard_row,
)
from support_gate import (  # noqa: E402
    COOP_BASELINE,
    GREM_BASELINE,
    check_model_support,
)

DEFAULT_COOP_MODEL = REPO_ROOT / "sim" / "runs" / "wave10" / "maz2_gen4_coop.bin"
DEFAULT_GREM_MODEL = REPO_ROOT / "sim" / "runs" / "wave10" / "gaz2_gen22_gremlin.bin"
SHABBAT_LAB_SPARE = REPO_ROOT / "sim_cpp" / "build" / "shabbat_lab_spare"
COOP_SPARE_FLAG_KEYS = frozenset({
    "final_sprint_boost",
    "buddy_tidy_free",
    "calm_cleanup",
})
COOP_SUPPORT_FIXTURE = REPO_ROOT / "tests" / "fixtures" / "wave10_coop_support.json"
GREM_SUPPORT_FIXTURE = REPO_ROOT / "tests" / "fixtures" / "wave10_grem_support.json"

STAGE_SEED_BLOCKS: dict[str, tuple[int, int]] = {
    "stage0": (1001, 1024),
    "stage1": (1001, 1024),
    "stage2": (1025, 1084),
    "stage3": (2001, 2120),
    "stage4": (3001, 3200),
    "champion": (4001, 4500),
}

TARGET_WR_BANDS: dict[str, tuple[float, float]] = {
    "coop_std": (0.80, 0.95),
    "coop_hard": (0.60, 0.80),
    "1v3_gremlin": (0.42, 0.58),
}

CLUTTER_PRESETS: dict[int, list[int]] = {
    0: [],
    1: [4],
    2: [1, 7],
    3: [1, 4, 7],
    4: [1, 3, 5, 7],
}
BLOCKED_PRESETS: dict[int, list[int]] = {
    0: [],
    1: [4],
    2: [1, 7],
}
RHYTHM_INT_TO_STR: dict[int, str] = {
    0: "raw",
    1: "inter2",
    2: "end2",
    3: "end3",
}

COOP_LOW_DRIFT_KEYS = frozenset({"total_chores", "clock_length", "box_time_flies", "name", "difficulty"})
COOP_OOD_HIGH_KEYS = frozenset({
    "toolbox_cap",
    "max_blocked_meltdown",
    "errand_carry_limit",
    "max_aviel_in_play",
    "refill_timing",
    "zone_overflow_rule",
    "reshuffle_penalty",
    "balagan_spillover",
    "final_sprint_boost",
    "buddy_tidy_free",
    "calm_cleanup",
})
GREM_LOW_DRIFT_KEYS = frozenset({"total_chores", "clock_len"})
GREM_OOD_HIGH_KEYS = frozenset({"box_aviel", "allow_lure"})

COOP_NULLABLE_INT_KEYS = frozenset({
    "end_of_round_blocked_tax_threshold",
    "toolbox_cap",
    "max_blocked_meltdown",
    "errand_carry_limit",
    "helpers_start_together_slot",
})

COOP_CLASS_KEYS = (
    "helpers_start_together_slot",
    "zone_blocked_lockout",
    "clean_house_to_win",
    "priority_leftmost_mission",
    "blocked_stops_movement",
    "telegraphed_next_event",
    "extra_event_on_mekimi_turn",
    "one_more_thing",
    "baton_pass",
    "rush_hour_surge",
    "double_or_nothing",
    "refill_timing",
    "zone_overflow_rule",
    "reshuffle_penalty",
    "balagan_spillover",
    "toolbox_cap",
    "max_blocked_meltdown",
    "errand_carry_limit",
    "max_aviel_in_play",
    "final_sprint_boost",
    "buddy_tidy_free",
    "calm_cleanup",
)


def _load_default_manifest(mode: str) -> dict[str, Any]:
    path = GREM_SUPPORT_FIXTURE if mode == "1v3_gremlin" else COOP_SUPPORT_FIXTURE
    return json.loads(path.read_text(encoding="utf-8"))


def _default_base_config(mode: str) -> dict[str, Any]:
    if mode == "1v3_gremlin":
        return dict(GREM_BASELINE)
    cfg = dict(COOP_BASELINE)
    if mode == "coop_hard":
        cfg["difficulty"] = "HARD"
        cfg["total_chores"] = 17
    return cfg


def _normalize_config(mode: str, cfg: dict[str, Any]) -> dict[str, Any]:
    out = dict(cfg)
    if mode == "1v3_gremlin":
        r = out.get("rhythm", "end3")
        if isinstance(r, int) and not isinstance(r, bool):
            if r not in RHYTHM_INT_TO_STR:
                raise ValueError(f"Invalid Gremlin rhythm int: {r}")
            out["rhythm"] = RHYTHM_INT_TO_STR[r]
        return out

    # Co-op synthetic count helpers -> symmetric presets
    if "starting_clutter_count" in out:
        cnt = out.pop("starting_clutter_count")
        if not isinstance(cnt, int) or isinstance(cnt, bool) or cnt not in CLUTTER_PRESETS:
            raise ValueError(f"Invalid starting_clutter_count: {cnt!r}")
        out["starting_clutter_slots"] = list(CLUTTER_PRESETS[cnt])
    if "starting_blocked_count" in out:
        cnt = out.pop("starting_blocked_count")
        if not isinstance(cnt, int) or isinstance(cnt, bool) or cnt not in BLOCKED_PRESETS:
            raise ValueError(f"Invalid starting_blocked_count: {cnt!r}")
        out["starting_blocked_slots"] = list(BLOCKED_PRESETS[cnt])
    for nk in COOP_NULLABLE_INT_KEYS:
        if nk in out and out[nk] == -1:
            out[nk] = None
    if "event_draw_on_clock_remaining" in out and out["event_draw_on_clock_remaining"] is None:
        out["event_draw_on_clock_remaining"] = -1
    return out


def config_hash(mode: str, cfg: dict[str, Any]) -> str:
    """Stable SHA-256 hex digest of canonical (mode, config) representation."""
    norm = _normalize_config(mode, cfg)
    payload = json.dumps({"mode": mode, "config": norm}, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(payload.encode("utf-8")).hexdigest()


def wilson_interval(wins: int, n: int, z: float = 2.81) -> tuple[float, float]:
    """Two-sided Wilson score confidence interval (default z=2.81, alpha'=0.005)."""
    if n <= 0:
        return (0.0, 1.0)
    p = max(0.0, min(1.0, float(wins) / float(n)))
    z2 = z * z
    denom = 1.0 + z2 / n
    center = (p + z2 / (2.0 * n)) / denom
    half = (z * math.sqrt((p * (1.0 - p) + z2 / (4.0 * n)) / n)) / denom
    return (max(0.0, center - half), min(1.0, center + half))


def validate_space_keys(mode: str, space: dict[str, list[Any]]) -> None:
    if mode not in ALLOWED_MODES:
        raise ValueError(f"Invalid mode: {mode!r} (expected one of {sorted(ALLOWED_MODES)})")
    if not isinstance(space, dict) or not space:
        raise ValueError("Search space must be a non-empty JSON object mapping knob -> list of values")
    allowed = (
        set(GREM_BASELINE.keys())
        if mode == "1v3_gremlin"
        else (set(COOP_BASELINE.keys()) | {"starting_clutter_count", "starting_blocked_count"})
    )
    for k, vals in space.items():
        if k not in allowed:
            raise ValueError(f"Unknown knob {k!r} for mode {mode!r}")
        if not isinstance(vals, list) or len(vals) == 0:
            raise ValueError(f"Knob {k!r} must map to a non-empty list of candidate values")


def _is_valid_config(mode: str, cfg: dict[str, Any], manifest: dict[str, Any]) -> bool:
    if mode == "1v3_gremlin":
        tc = cfg.get("total_chores")
        cl = cfg.get("clock_len")
        bl = cfg.get("balagan_limit")
        st = cfg.get("start_tools")
        gp = cfg.get("grem_plays")
        rh = cfg.get("rhythm")
        if not (isinstance(tc, int) and not isinstance(tc, bool) and 4 <= tc <= 18):
            return False
        if not (isinstance(cl, int) and not isinstance(cl, bool) and 4 <= cl <= 8):
            return False
        if not (isinstance(bl, int) and not isinstance(bl, bool) and 3 <= bl <= 7):
            return False
        if not (isinstance(st, int) and not isinstance(st, bool) and 1 <= st <= 3):
            return False
        if not (isinstance(gp, int) and not isinstance(gp, bool) and gp in (2, 3)):
            return False
        if rh not in ("raw", "inter2", "end2", "end3"):
            return False
        # Canonicalization rule: exclude (end2, 3) and (end3, 2)
        if rh == "end2" and gp != 2:
            return False
        if rh == "end3" and gp != 3:
            return False
        return True

    tc = cfg.get("total_chores")
    cl = cfg.get("clock_length")
    crt = cfg.get("chore_row_target")
    st = cfg.get("starting_toolbox_count")
    et = cfg.get("event_deck_tool_count")
    ma = cfg.get("max_aviel_in_play", 3)
    cr = cfg.get("event_draw_on_clock_remaining", -1)
    tx = cfg.get("end_of_round_blocked_tax_threshold")
    if not (isinstance(tc, int) and not isinstance(tc, bool) and 4 <= tc <= 18):
        return False
    if not (isinstance(cl, int) and not isinstance(cl, bool) and 2 <= cl <= 10):
        return False
    if not (isinstance(crt, int) and not isinstance(crt, bool) and 1 <= crt <= min(tc, 18)):
        return False
    if not (isinstance(ma, int) and not isinstance(ma, bool) and 1 <= ma <= 3):
        return False
    if not (isinstance(st, int) and not isinstance(st, bool) and st >= 0):
        return False
    if not (isinstance(et, int) and not isinstance(et, bool) and et >= 0):
        return False
    if st + et > 7 + ma:
        return False
    if cr is not None and cr != -1:
        if not (isinstance(cr, int) and not isinstance(cr, bool) and 0 <= cr <= cl):
            return False
    if tx is not None and tx != -1:
        if not (isinstance(tx, int) and not isinstance(tx, bool) and 1 <= tx <= 9):
            return False
    c_slots = cfg.get("starting_clutter_slots", [])
    b_slots = cfg.get("starting_blocked_slots", [])
    if len(set(c_slots)) != len(c_slots) or len(set(b_slots)) != len(b_slots):
        return False
    if set(c_slots) & set(b_slots):
        return False
    if any(not (0 <= s <= 8) for s in list(c_slots) + list(b_slots)):
        return False

    sup = check_model_support(mode, cfg, manifest)
    if sup["status"] == "COLLIDING_FEATURES":
        return False
    return True


def expand_and_canonicalize_grid(
    mode: str,
    space: dict[str, list[Any]],
    base_cfg: dict[str, Any] | None = None,
) -> list[dict[str, Any]]:
    """Expand search space into valid, canonicalized, collision-free configs."""
    validate_space_keys(mode, space)
    base = _normalize_config(mode, dict(base_cfg) if base_cfg is not None else _default_base_config(mode))
    manifest = _load_default_manifest(mode)
    keys = list(space.keys())
    value_lists = [space[k] for k in keys]

    grid: list[dict[str, Any]] = []
    seen: set[str] = set()
    for combo in itertools.product(*value_lists):
        cand = dict(base)
        for k, v in zip(keys, combo):
            cand[k] = v
        cand = _normalize_config(mode, cand)
        if not _is_valid_config(mode, cand, manifest):
            continue
        ch = config_hash(mode, cand)
        if ch not in seen:
            seen.add(ch)
            grid.append(cand)
    return grid


def classify_drift(mode: str, cfg: dict[str, Any]) -> str:
    """Classify candidate config Wave 10 zero-shot drift: 'low' | 'moderate' | 'ood_high'."""
    norm = _normalize_config(mode, cfg)
    if mode == "1v3_gremlin":
        base = _normalize_config(mode, GREM_BASELINE)
        for k in GREM_OOD_HIGH_KEYS:
            if norm.get(k, base[k]) != base[k]:
                return "ood_high"
        for k, bv in base.items():
            if k in GREM_LOW_DRIFT_KEYS or k in GREM_OOD_HIGH_KEYS:
                continue
            if norm.get(k, bv) != bv:
                return "moderate"
        return "low"

    base = _normalize_config(mode, COOP_BASELINE)
    for k in COOP_OOD_HIGH_KEYS:
        if norm.get(k, base[k]) != base[k]:
            return "ood_high"
    for k, bv in base.items():
        if k in COOP_LOW_DRIFT_KEYS or k in COOP_OOD_HIGH_KEYS:
            continue
        if norm.get(k, bv) != bv:
            return "moderate"
    return "low"


def difficulty_signature(mode: str, cfg: dict[str, Any]) -> tuple[tuple[Any, ...], tuple[float, ...]]:
    """Return (class_key, phi_vector) where larger phi component = strictly harder (lower Team WR)."""
    norm = _normalize_config(mode, cfg)
    if mode == "1v3_gremlin":
        class_key = (
            str(norm.get("rhythm", "end3")),
            bool(norm.get("box_aviel", True)),
            bool(norm.get("allow_lure", False)),
        )
        phi = (
            float(norm.get("total_chores", 10)),
            -float(norm.get("clock_len", 6)),
            -float(norm.get("balagan_limit", 5)),
            float(norm.get("grem_plays", 3)),
            -float(norm.get("start_tools", 2)),
            0.0 if bool(norm.get("tool_on_team_chore", True)) else 1.0,
        )
        return class_key, phi

    class_key = tuple(norm.get(k) for k in COOP_CLASS_KEYS)
    cr_raw = norm.get("event_draw_on_clock_remaining", -1)
    cr_val = 0.0 if cr_raw in (None, -1) else float(cr_raw)
    tx_raw = norm.get("end_of_round_blocked_tax_threshold")
    tx_val = 10.0 if tx_raw in (None, -1) else float(tx_raw)
    phi = (
        float(norm.get("total_chores", 15)),
        -float(norm.get("clock_length", 6)),
        cr_val,
        -tx_val,
        -float(norm.get("chore_row_target", 4)),
        -float(norm.get("starting_toolbox_count", 2)),
        -float(norm.get("event_deck_tool_count", 4)),
        0.0 if bool(norm.get("box_time_flies", False)) else 1.0,
        float(len(norm.get("starting_clutter_slots", []))),
        float(len(norm.get("starting_blocked_slots", []))),
        float(norm.get("setup_slowdown_flips", 0)),
    )
    return class_key, phi


def dominates_harder(mode: str, easier_cfg: dict[str, Any], harder_cfg: dict[str, Any]) -> bool:
    """True iff easier_cfg <=_hard harder_cfg (same non-monotonic class & phi_easier <= phi_harder)."""
    ck_a, phi_a = difficulty_signature(mode, easier_cfg)
    ck_b, phi_b = difficulty_signature(mode, harder_cfg)
    if ck_a != ck_b:
        return False
    return all(a <= b for a, b in zip(phi_a, phi_b))


def should_trigger_warmstart(
    mode: str,
    cfg: dict[str, Any],
    stage3_metrics: dict[str, Any],
    stage1_wr: float | None = None,
) -> tuple[bool, list[str]]:
    """Two-sided Rubric 12 + delta_search + OOD zero-shot drift guard."""
    reasons: list[str] = []
    if mode == "1v3_gremlin":
        ece_t = float(stage3_metrics.get("ece_t", stage3_metrics.get("ece", 0.0)))
        ece_g = float(stage3_metrics.get("ece_g", 0.0))
        ece = max(ece_t, ece_g)
        br_t = float(stage3_metrics.get("brier_t", stage3_metrics.get("brier", 0.0)))
        br_g = float(stage3_metrics.get("brier_g", 0.0))
        brier = max(br_t, br_g)
    else:
        ece = float(stage3_metrics.get("ece", 0.0))
        brier = float(stage3_metrics.get("brier", 0.0))

    if ece > 0.15:
        reasons.append(f"ece={ece:.4f}>0.15")
    if brier > 0.24:
        reasons.append(f"brier={brier:.4f}>0.24")
    if bool(stage3_metrics.get("stale_net", False)) and not reasons:
        reasons.append("stale_net")
    if stage1_wr is not None and "wr" in stage3_metrics:
        d_search = abs(float(stage3_metrics["wr"]) - float(stage1_wr))
        if d_search > 0.12:
            reasons.append(f"delta_search={d_search:.4f}>0.12")
    drift = classify_drift(mode, cfg)
    if drift == "ood_high":
        reasons.append("ood_high_drift")

    return (len(reasons) > 0), reasons


class EvalCache:
    """Append-only crash/resume on-disk evaluation cache."""

    def __init__(self, path: Path) -> None:
        self.path = path
        self._data: dict[str, dict[str, Any]] = {}
        self.path.parent.mkdir(parents=True, exist_ok=True)
        if self.path.is_file():
            for line in self.path.read_text(encoding="utf-8").splitlines():
                line = line.strip()
                if not line:
                    continue
                try:
                    rec = json.loads(line)
                except json.JSONDecodeError:
                    # Ignore any partial trailing line from an abrupt crash
                    continue
                if isinstance(rec, dict) and "key" in rec and "result" in rec:
                    self._data[str(rec["key"])] = rec["result"]

    @staticmethod
    def make_key(cfg_hash: str, stage: str, model_id: str) -> str:
        return f"{cfg_hash}|{stage}|{model_id}"

    def get(self, cfg_hash: str, stage: str, model_id: str) -> dict[str, Any] | None:
        return self._data.get(self.make_key(cfg_hash, stage, model_id))

    def put(
        self,
        cfg_hash: str,
        stage: str,
        model_id: str,
        seed_start: int,
        seed_end: int,
        result: dict[str, Any],
    ) -> None:
        key = self.make_key(cfg_hash, stage, model_id)
        self._data[key] = result
        rec = {
            "key": key,
            "config_hash": cfg_hash,
            "stage": stage,
            "model_id": model_id,
            "seed_start": seed_start,
            "seed_end": seed_end,
            "result": result,
        }
        with self.path.open("a", encoding="utf-8") as fh:
            fh.write(json.dumps(rec, separators=(",", ":")) + "\n")
            fh.flush()
            os.fsync(fh.fileno())


class DefaultMockEvaluator:
    """Built-in deterministic synthetic surface evaluator for --backend mock CLI runs."""

    def __init__(self, mode: str) -> None:
        self.mode = mode

    def _true_wr(self, cfg: dict[str, Any]) -> float:
        if self.mode == "1v3_gremlin":
            m = float(cfg.get("total_chores", 10))
            c = float(cfg.get("clock_len", 6))
            bl = float(cfg.get("balagan_limit", 5))
            gp = float(cfg.get("grem_plays", 3))
            st = float(cfg.get("start_tools", 2))
            p = 0.50 - 0.08 * (m - 10.0) + 0.10 * (c - 6.0) + 0.07 * (bl - 5.0) - 0.06 * (gp - 3.0) + 0.04 * (st - 2.0)
            return max(0.0, min(1.0, p))
        m = float(cfg.get("total_chores", 15))
        c = float(cfg.get("clock_length", 6))
        btf = 0.04 if bool(cfg.get("box_time_flies", False)) else 0.0
        tx = cfg.get("end_of_round_blocked_tax_threshold")
        tx_pen = 0.0 if tx in (None, -1) else max(0.0, (5.0 - float(tx)) * 0.05)
        base_m = 17.0 if self.mode == "coop_hard" else 15.0
        base_wr = 0.70 if self.mode == "coop_hard" else 0.88
        p = base_wr - 0.09 * (m - base_m) + 0.13 * (c - 6.0) + btf - tx_pen
        return max(0.0, min(1.0, p))

    def _sim_wins(self, p: float, seed_start: int, seed_end: int) -> list[int]:
        wins: list[int] = []
        for s in range(seed_start, seed_end + 1):
            u = random.Random(s * 2654435761 + 17).random()
            wins.append(1 if u < p else 0)
        return wins

    def eval_stage0_oracle(
        self, mode: str, cfg: dict[str, Any], seed_start: int, seed_end: int
    ) -> dict[str, Any]:
        p = self._true_wr(cfg)
        p_orc = min(1.0, p + 0.08)
        sw = self._sim_wins(p_orc, seed_start, seed_end)
        return {"wins": sum(sw), "n": len(sw), "wr": sum(sw) / len(sw), "casual_wr": max(0.0, p - 0.55), "seed_wins": sw}

    def eval_stage(
        self,
        mode: str,
        cfg: dict[str, Any],
        stage: str,
        seed_start: int,
        seed_end: int,
        model_id: str = "base",
    ) -> dict[str, Any]:
        ch = config_hash(mode, cfg)
        p_true = self._true_wr(cfg)
        drift = classify_drift(mode, cfg)
        bias = 0.0 if (model_id != "base" or drift == "low") else -0.08
        sw = self._sim_wins(max(0.0, min(1.0, p_true + bias)), seed_start, seed_end)
        w = sum(sw)
        n = len(sw)
        wr = w / n
        res: dict[str, Any] = {"wins": w, "n": n, "wr": wr, "seed_wins": sw, "model_id": model_id}
        if stage in ("stage3", "stage4", "champion"):
            ece = 0.04 if (model_id != "base" or drift == "low") else 0.17
            brier = 0.11 if (model_id != "base" or drift == "low") else 0.21
            stale = bool(ece > 0.15 or brier > 0.24)
            lo, hi = TARGET_WR_BANDS[mode]
            mid = 0.5 * (lo + hi)
            tcheb = round(0.08 + abs(wr - mid), 6)
            passed = (lo <= wr <= hi) and (not stale)
            nh = (
                {
                    "ece_t": ece, "ece_g": ece, "brier_t": brier, "brier_g": brier, "brier": brier,
                    "bss": 0.25, "auc": 0.88, "auc_late": 0.95, "llss_oof": 0.22, "platt_a": 1.0, "platt_applied": False,
                }
                if mode == "1v3_gremlin"
                else {
                    "ece": ece, "brier": brier, "bss": 0.25, "auc": 0.88, "auc_late": 0.95,
                    "llss_oof": 0.22, "platt_a": 1.0, "platt_applied": False,
                }
            )
            sc: dict[str, Any] = {
                "id": f"t1_{ch[:8]}_{stage}",
                "mode": mode,
                "n_seeds": n,
                "net_health": nh,
                "gates": {"passed": passed, "failed": [] if passed else (["stale_net"] if stale else ["w_master"])},
                "skill": (
                    {"w_child": 0.20, "w_child_sym": 0.48, "w_mix": round(max(0.0, wr - 0.08), 4), "w_master": round(wr, 4), "r_fam": 0.84, "d_team": 0.25, "d_grem": 0.25, "asym_agency": 1.0}
                    if mode == "1v3_gremlin"
                    else {"w_rand": 0.0, "w_child": 0.10, "w_mix": round(max(0.0, wr - 0.20), 4), "w_master": round(wr, 4), "w_oracle": round(min(1.0, wr + 0.08), 4), "r_fam": 0.76}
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
                "pareto_rank": 1 if passed else None,
                "tchebycheff_loss": tcheb,
                "flags": ["stale_net"] if stale else [],
            }
            res.update({
                "ece": ece, "ece_t": ece, "ece_g": ece,
                "brier": brier, "brier_t": brier, "brier_g": brier,
                "stale_net": stale, "gates_passed": passed,
                "tchebycheff_loss": tcheb, "scorecard": sc,
            })
        return res

    def warmstart_finetune(self, mode: str, cfg: dict[str, Any], out_dir: Path) -> dict[str, Any]:
        ch = config_hash(mode, cfg)
        return {"model_id": f"ft_{ch[:8]}", "model_path": str(out_dir / f"ft_{ch[:8]}.bin"), "support_manifest": None}


class CppEvaluator:
    """Production C++20 evaluator backend wrapping shabbat_lab, shabbat_gremlin_az, and scorecard.py."""

    def __init__(self, mode: str, model_path: str | Path, out_dir: Path, threads: int = 4) -> None:
        self.mode = mode
        self.base_model = Path(model_path)
        if not self.base_model.is_file():
            raise ValueError(f"Model file not found: {self.base_model}")
        self.out_dir = out_dir
        self.threads = int(threads)
        self._models: dict[str, Path] = {"base": self.base_model}
        self._manifests: dict[str, Path | None] = {
            "base": GREM_SUPPORT_FIXTURE if mode == "1v3_gremlin" else COOP_SUPPORT_FIXTURE
        }

    def _run(self, cmd: list[str]) -> None:
        proc = subprocess.run(cmd, cwd=str(REPO_ROOT), capture_output=True, text=True, check=False)
        if proc.returncode != 0:
            raise RuntimeError(f"Command failed ({proc.returncode}): {' '.join(cmd)}\n{proc.stderr}\n{proc.stdout}")

    def _coop_bin_for(self, cfg: dict[str, Any]) -> Path:
        if any(bool(cfg.get(k, False)) for k in COOP_SPARE_FLAG_KEYS):
            return SHABBAT_LAB_SPARE
        return SHABBAT_LAB

    def _write_cfg(self, ch: str, cfg: dict[str, Any]) -> Path:
        p = self.out_dir / "configs" / f"{ch[:12]}.json"
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(json.dumps(cfg, indent=2), encoding="utf-8")
        return p

    def eval_stage0_oracle(
        self, mode: str, cfg: dict[str, Any], seed_start: int, seed_end: int
    ) -> dict[str, Any]:
        ch = config_hash(mode, cfg)
        cfg_p = self._write_cfg(ch, cfg)
        coop_bin = self._coop_bin_for(cfg)
        orc_p = self.out_dir / "raw" / ch[:12] / "stage0_oracle.json"
        cas_p = self.out_dir / "raw" / ch[:12] / "stage0_casual.json"
        orc_p.parent.mkdir(parents=True, exist_ok=True)
        self._run([
            str(coop_bin), "oracle", "--ruleset-json", str(cfg_p),
            "--seed-start", str(seed_start), "--seed-end", str(seed_end),
            "--beam1", "400", "--beam2", "0", "--threads", str(self.threads),
            "--out", str(orc_p),
        ])
        self._run([
            str(coop_bin), "eval", "--ruleset-json", str(cfg_p), "--policy", "casual",
            "--seed-start", str(seed_start), "--seed-end", str(seed_end),
            "--threads", str(self.threads), "--summary-only", "1", "--out", str(cas_p),
        ])
        od = json.loads(orc_p.read_text(encoding="utf-8"))
        cd = json.loads(cas_p.read_text(encoding="utf-8"))
        n = int(od["games"])
        w = int(od["proven_winnable"])
        sw = [1 if r.get("solved") else 0 for r in od.get("rows", [])]
        return {
            "wins": w,
            "n": n,
            "wr": w / max(1, n),
            "casual_wr": float(cd["scorecard"]["win_rate"]),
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
        ch = config_hash(mode, cfg)
        cfg_p = self._write_cfg(ch, cfg)
        coop_bin = self._coop_bin_for(cfg)
        if model_id not in self._models and model_id != "base":
            cand_bin = self.out_dir / "finetuned" / f"ft_{ch[:12]}.bin"
            cand_mf = self.out_dir / "finetuned" / f"ft_{ch[:12]}_manifest.json"
            if not cand_bin.is_file():
                # Fallback: match by 8-char model_id prefix (used by neighbor snaps reusing parent FT model)
                matches = sorted((self.out_dir / "finetuned").glob(f"{model_id}*.bin"))
                if matches:
                    cand_bin = matches[0]
                    cand_mf = cand_bin.with_name(cand_bin.stem + "_manifest.json")
            if cand_bin.is_file():
                self._models[model_id] = cand_bin
                self._manifests[model_id] = cand_mf if cand_mf.is_file() else None
        model_p = self._models[model_id]
        raw_dir = self.out_dir / "raw" / ch[:12] / f"{stage}_{model_id}"
        raw_dir.mkdir(parents=True, exist_ok=True)
        count = seed_end - seed_start + 1

        if stage in ("stage1", "stage2"):
            sims = 60 if stage == "stage1" else 120
            out_p = raw_dir / "eval.json"
            if mode == "1v3_gremlin":
                self._run([
                    str(GREMLIN_AZ), "--eval", "--config-json", str(cfg_p),
                    "--model", str(model_p), "--team-sims", str(sims), "--grem-sims", str(sims),
                    "--seeds", str(seed_start), str(count), "--threads", str(self.threads),
                    "--summary-only", "1", "--out", str(out_p),
                ])
                d = json.loads(out_p.read_text(encoding="utf-8"))
                sw = [int(x) for x in d["seed_wins"]]
                return {"wins": sum(sw), "n": len(sw), "wr": sum(sw) / max(1, len(sw)), "seed_wins": sw, "model_id": model_id}
            self._run([
                str(coop_bin), "eval", "--ruleset-json", str(cfg_p), "--policy", "master",
                "--model", str(model_p), "--sims", str(sims), "--expectimax", "0",
                "--seed-start", str(seed_start), "--seed-end", str(seed_end),
                "--threads", str(self.threads), "--summary-only", "1", "--out", str(out_p),
            ])
            d = json.loads(out_p.read_text(encoding="utf-8"))
            sw = [int(x) for x in d["seed_wins"]]
            return {"wins": sum(sw), "n": len(sw), "wr": sum(sw) / max(1, len(sw)), "seed_wins": sw, "model_id": model_id}

        if stage == "stage3":
            # Lean Audit (120 seeds): Master trace + Child + (Co-op Oracle 400/0) -> build_scorecard
            evals: dict[str, Any] = {}
            if mode == "1v3_gremlin":
                mm_p = raw_dir / "master_master.json"
                self._run([
                    str(GREMLIN_AZ), "--eval", "--config-json", str(cfg_p), "--model", str(model_p),
                    "--team-policy", "az", "--grem-policy", "az", "--team-sims", "300", "--grem-sims", "300",
                    "--trace-metrics", "1", "--seeds", str(seed_start), str(count),
                    "--threads", str(self.threads), "--out", str(mm_p),
                ])
                evals["master_master"] = json.loads(mm_p.read_text(encoding="utf-8"))
                sw = [int(x) for x in evals["master_master"]["seed_wins"]]
            else:
                m_p = raw_dir / "master.json"
                c_p = raw_dir / "child.json"
                o_p = raw_dir / "oracle.json"
                self._run([
                    str(coop_bin), "eval", "--ruleset-json", str(cfg_p), "--policy", "master",
                    "--model", str(model_p), "--sims", "400", "--expectimax", "1",
                    "--trace-metrics", "1", "--spare-tiebreak", "1",
                    "--seed-start", str(seed_start), "--seed-end", str(seed_end),
                    "--threads", str(self.threads), "--out", str(m_p),
                ])
                self._run([
                    str(coop_bin), "eval", "--ruleset-json", str(cfg_p), "--policy", "casual",
                    "--seed-start", str(seed_start), "--seed-end", str(seed_end),
                    "--threads", str(self.threads), "--out", str(c_p),
                ])
                self._run([
                    str(coop_bin), "oracle", "--ruleset-json", str(cfg_p),
                    "--beam1", "400", "--beam2", "0",
                    "--seed-start", str(seed_start), "--seed-end", str(seed_end),
                    "--threads", str(self.threads), "--out", str(o_p),
                ])
                evals["master"] = json.loads(m_p.read_text(encoding="utf-8"))
                evals["child"] = json.loads(c_p.read_text(encoding="utf-8"))
                evals["oracle"] = json.loads(o_p.read_text(encoding="utf-8"))
                sw = [int(x) for x in evals["master"]["seed_wins"]]

            sc = build_scorecard(f"t1_{ch[:8]}_s3", mode, evals, ruleset_config=cfg, seed_range=(seed_start, seed_end))
            nh = sc["net_health"]
            ece_t = float(nh.get("ece_t", nh.get("ece", 0.0)))
            ece_g = float(nh.get("ece_g", 0.0))
            br_t = float(nh.get("brier_t", nh.get("brier", 0.0)))
            br_g = float(nh.get("brier_g", 0.0))
            return {
                "wins": sum(sw),
                "n": len(sw),
                "wr": sum(sw) / max(1, len(sw)),
                "seed_wins": sw,
                "model_id": model_id,
                "ece": max(ece_t, ece_g) if mode == "1v3_gremlin" else ece_t,
                "ece_t": ece_t,
                "ece_g": ece_g,
                "brier": float(nh["brier"]),
                "brier_t": br_t,
                "brier_g": br_g,
                "stale_net": "stale_net" in sc["flags"] or "stale_net" in sc["gates"]["failed"],
                "gates_passed": bool(sc["gates"]["passed"]),
                "tchebycheff_loss": float(sc["tchebycheff_loss"]),
                "scorecard": sc,
            }

        # Stage 4 (200 seeds) or Champion (500 seeds): Full skill ladder via scorecard.py eval-and-score
        sc_out = raw_dir / "scorecard.json"
        cmd = [
            sys.executable, str(SCRIPTS_DIR / "scorecard.py"), "eval-and-score",
            "--id", f"t1_{ch[:8]}_{stage}",
            "--mode", mode,
            "--model", str(model_p),
            "--seed-start", str(seed_start),
            "--seed-end", str(seed_end),
            "--threads", str(self.threads),
            "--raw-dir", str(raw_dir),
            "--out", str(sc_out),
        ]
        if mode == "1v3_gremlin":
            cmd += ["--config-json", str(cfg_p), "--master-sims", "300"]
        else:
            cmd += ["--ruleset-json", str(cfg_p), "--master-sims", "400"]
            if coop_bin != SHABBAT_LAB:
                cmd += ["--coop-bin", str(coop_bin)]
        mf_p = self._manifests.get(model_id)
        if mf_p and mf_p.is_file():
            cmd += ["--support-manifest", str(mf_p)]
        self._run(cmd)
        sc = json.loads(sc_out.read_text(encoding="utf-8"))
        master_raw_p = raw_dir / ("master_master.json" if mode == "1v3_gremlin" else "master.json")
        md = json.loads(master_raw_p.read_text(encoding="utf-8"))
        sw = [int(x) for x in md["seed_wins"]]
        nh = sc["net_health"]
        ece_t = float(nh.get("ece_t", nh.get("ece", 0.0)))
        ece_g = float(nh.get("ece_g", 0.0))
        return {
            "wins": sum(sw),
            "n": len(sw),
            "wr": sum(sw) / max(1, len(sw)),
            "seed_wins": sw,
            "model_id": model_id,
            "ece": max(ece_t, ece_g) if mode == "1v3_gremlin" else ece_t,
            "ece_t": ece_t,
            "ece_g": ece_g,
            "brier": float(nh["brier"]),
            "brier_t": float(nh.get("brier_t", nh["brier"])),
            "brier_g": float(nh.get("brier_g", 0.0)),
            "stale_net": "stale_net" in sc["flags"] or "stale_net" in sc["gates"]["failed"],
            "gates_passed": bool(sc["gates"]["passed"]),
            "tchebycheff_loss": float(sc["tchebycheff_loss"]),
            "scorecard": sc,
        }

    def warmstart_finetune(self, mode: str, cfg: dict[str, Any], out_dir: Path) -> dict[str, Any]:
        ch = config_hash(mode, cfg)
        cfg_p = self._write_cfg(ch, cfg)
        coop_bin = self._coop_bin_for(cfg)
        ft_dir = out_dir / "finetuned"
        ft_dir.mkdir(parents=True, exist_ok=True)
        ft_bin = ft_dir / f"ft_{ch[:12]}.bin"
        train_json = Path(str(ft_bin) + ".train.json")
        mf_path: Path | None = None
        mf_obj: dict[str, Any] | None = None
        mid = f"ft_{ch[:8]}"

        # Reuse a completed warm-start checkpoint if SHA-256 matches its recorded support_manifest
        if ft_bin.is_file() and train_json.is_file():
            try:
                tj_existing = json.loads(train_json.read_text(encoding="utf-8"))
                sm = tj_existing.get("support_manifest") if isinstance(tj_existing, dict) else None
                gens = tj_existing.get("generations") if isinstance(tj_existing, dict) else None
                if (
                    isinstance(sm, dict)
                    and isinstance(gens, list)
                    and len(gens) >= 1
                    and hashlib.sha256(ft_bin.read_bytes()).hexdigest() == sm.get("model_sha256")
                ):
                    mf_obj = sm
                    mf_path = ft_dir / f"ft_{ch[:12]}_manifest.json"
                    if not mf_path.is_file():
                        mf_path.write_text(json.dumps(mf_obj, indent=2), encoding="utf-8")
                    self._models[mid] = ft_bin
                    self._manifests[mid] = mf_path
                    return {"model_id": mid, "model_path": str(ft_bin), "support_manifest": mf_obj}
            except (OSError, json.JSONDecodeError):
                pass

        if mode == "1v3_gremlin":
            self._run([
                str(GREMLIN_AZ), "--train",
                "--config-json", str(cfg_p),
                "--init-model", str(self.base_model),
                "--skip-gen0", "1", "--gens", "3", "--games", "300",
                "--fast-sims", "48", "--full-sims", "160",
                "--val-pairs", "40", "--val-sims", "48",
                "--l2sp", "0.001", "--early-stop", "1",
                "--threads", str(self.threads), "--out", str(ft_bin),
            ])
        else:
            self._run([
                str(coop_bin), "train",
                "--ruleset-json", str(cfg_p),
                "--init-model", str(self.base_model),
                "--skip-gen0", "1", "--joint-hard", "0", "--val-hard", "0",
                "--gens", "3", "--games", "400",
                "--fast-sims", "48", "--full-sims", "160",
                "--val-std", "100", "--val-sims", "60",
                "--epochs", "3", "--l2sp", "0.001", "--early-stop", "1",
                "--threads", str(self.threads), "--out", str(ft_bin),
            ])
        if train_json.is_file():
            tj = json.loads(train_json.read_text(encoding="utf-8"))
            if isinstance(tj.get("support_manifest"), dict):
                mf_obj = tj["support_manifest"]
                mf_path = ft_dir / f"ft_{ch[:12]}_manifest.json"
                mf_path.write_text(json.dumps(mf_obj, indent=2), encoding="utf-8")
        self._models[mid] = ft_bin
        self._manifests[mid] = mf_path
        return {"model_id": mid, "model_path": str(ft_bin), "support_manifest": mf_obj}


def _lhs_sample_discrete(
    mode: str,
    space: dict[str, list[Any]],
    base_cfg: dict[str, Any],
    manifest: dict[str, Any],
    n_samples: int,
    seed: int,
) -> list[dict[str, Any]]:
    """Deterministic discrete Latin Hypercube Sampling over valid canonicalized configs."""
    rng = random.Random(seed)
    keys = list(space.keys())
    sampled: list[dict[str, Any]] = []
    seen: set[str] = set()

    # Build stratified permutations per dimension
    perms: dict[str, list[Any]] = {}
    for k in keys:
        vals = space[k]
        strata: list[Any] = []
        for i in range(n_samples):
            idx = int((i + rng.random()) / max(1, n_samples) * len(vals))
            idx = min(len(vals) - 1, max(0, idx))
            strata.append(vals[idx])
        rng.shuffle(strata)
        perms[k] = strata

    for i in range(n_samples):
        cand = dict(base_cfg)
        for k in keys:
            cand[k] = perms[k][i]
        cand = _normalize_config(mode, cand)
        if not _is_valid_config(mode, cand, manifest):
            continue
        ch = config_hash(mode, cand)
        if ch not in seen:
            seen.add(ch)
            sampled.append(cand)

    # Top up randomly if collisions/invalid combos reduced sample count
    attempts = 0
    while len(sampled) < n_samples and attempts < n_samples * 25:
        attempts += 1
        cand = dict(base_cfg)
        for k in keys:
            cand[k] = rng.choice(space[k])
        cand = _normalize_config(mode, cand)
        if not _is_valid_config(mode, cand, manifest):
            continue
        ch = config_hash(mode, cand)
        if ch not in seen:
            seen.add(ch)
            sampled.append(cand)
    return sampled


def _generate_1step_neighbors(
    mode: str,
    center_cfg: dict[str, Any],
    space: dict[str, list[Any]],
    manifest: dict[str, Any],
) -> list[dict[str, Any]]:
    neighbors: list[dict[str, Any]] = []
    for k, vals in space.items():
        if len(vals) <= 1:
            continue
        # Find current index in space[k]
        cur_val = center_cfg.get(k)
        if k == "starting_clutter_count":
            cur_val = len(center_cfg.get("starting_clutter_slots", []))
        elif k == "starting_blocked_count":
            cur_val = len(center_cfg.get("starting_blocked_slots", []))
        norm_vals = [
            (None if (k in COOP_NULLABLE_INT_KEYS and v == -1) else (RHYTHM_INT_TO_STR.get(v, v) if (mode == "1v3_gremlin" and k == "rhythm" and isinstance(v, int)) else v))
            for v in vals
        ]
        try:
            idx = norm_vals.index(cur_val)
        except ValueError:
            continue
        for step in (-1, 1):
            ni = idx + step
            if 0 <= ni < len(vals):
                nb = dict(center_cfg)
                nb[k] = vals[ni]
                nb = _normalize_config(mode, nb)
                if _is_valid_config(mode, nb, manifest):
                    neighbors.append(nb)
    return neighbors


def _write_stage_logs(out_dir: Path, executed_stages: list[str]) -> Path:
    """Write Ombudsman Probe 3-compatible disjoint stage_logs.json."""
    # Note: Stage 0 (Co-op Oracle pre-screen) shares Stage 1's 1001..1024 block by design;
    # emit canonical disjoint rungs stage1..champion for Probe 3 disjointness auditing.
    order = ["stage1", "stage2", "stage3", "stage4", "champion"]
    payload: dict[str, dict[str, int]] = {}
    for st in order:
        if st in executed_stages:
            s0, s1 = STAGE_SEED_BLOCKS[st]
            payload[st] = {"seed_start": s0, "seed_end": s1}
    p = out_dir / "stage_logs.json"
    p.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
    return p


def run_tier1_opt(
    mode: str,
    space: dict[str, list[Any]],
    out_dir: Path | str,
    *,
    evaluator: Any | None = None,
    base_cfg: dict[str, Any] | None = None,
    max_stage2: int = 12,
    max_stage3: int = 6,
    max_stage4: int = 3,
    lhs_samples: int = 32,
    local_refine_rounds: int = 1,
    seed: int = 42,
    run_champion_vs: dict[str, Any] | None = None,
    append_ledger_path: Path | str | None = None,
    stop_after: str | None = None,
    force_warmstart: bool = False,
) -> dict[str, Any]:
    """Execute the 5-stage zero-token Tier 1 parametric optimizer."""
    if stop_after not in (None, "stage3", "warmstart"):
        raise ValueError(f"Invalid stop_after: {stop_after!r} (expected None, 'stage3', or 'warmstart')")
    validate_space_keys(mode, space)
    out_path = Path(out_dir)
    out_path.mkdir(parents=True, exist_ok=True)
    cache = EvalCache(out_path / "eval_cache.jsonl")
    ev = evaluator if evaluator is not None else DefaultMockEvaluator(mode)
    base = _normalize_config(mode, dict(base_cfg) if base_cfg is not None else _default_base_config(mode))
    manifest = _load_default_manifest(mode)

    target_lo, target_hi = TARGET_WR_BANDS[mode]
    target_mid = 0.5 * (target_lo + target_hi)
    varied_knobs = [k for k, v in space.items() if len(v) > 1]

    # Expand full grid for exact size (or compute exact count for >3 knobs if huge)
    use_lhs = len(varied_knobs) > 3
    if not use_lhs:
        full_grid = expand_and_canonicalize_grid(mode, space, base)
        total_grid_size = len(full_grid)
    else:
        # Compute exact valid size when small (<= 5000 raw combinations), else product size
        raw_prod = 1
        for vals in space.values():
            raw_prod *= len(vals)
        if raw_prod <= 5000:
            full_grid = expand_and_canonicalize_grid(mode, space, base)
            total_grid_size = len(full_grid)
        else:
            full_grid = []
            total_grid_size = raw_prod

    if total_grid_size == 0:
        raise ValueError("Search space contains zero valid canonicalized configurations")

    too_hard_cones: list[dict[str, Any]] = []
    too_easy_cones: list[dict[str, Any]] = []
    saturated_easy_cones: list[dict[str, Any]] = []
    cone_pruned_hashes: set[str] = set()
    stage0_results: dict[str, dict[str, Any]] = {}
    stage1_results: dict[str, dict[str, Any]] = {}
    stage2_results: dict[str, dict[str, Any]] = {}
    stage3_results: dict[str, dict[str, Any]] = {}
    stage4_results: dict[str, dict[str, Any]] = {}
    cfg_by_hash: dict[str, dict[str, Any]] = {}
    executed_stages: set[str] = set()

    def is_too_easy_pruned(cfg: dict[str, Any]) -> bool:
        drift = classify_drift(mode, cfg)
        if not (drift == "low" or mode != "1v3_gremlin"):
            return False
        for te in too_easy_cones:
            if dominates_harder(mode, cfg, te):
                return True
        if drift == "low" and mode != "1v3_gremlin":
            ch = config_hash(mode, cfg)
            for sat in saturated_easy_cones:
                if config_hash(mode, sat) != ch and dominates_harder(mode, cfg, sat):
                    return True
        return False

    def is_cone_pruned(cfg: dict[str, Any]) -> bool:
        drift = classify_drift(mode, cfg)
        for th in too_hard_cones:
            # Moderate/OOD-High disables lower-bound cone pruning in Stages 1-2
            if drift == "low" and dominates_harder(mode, th, cfg):
                return True
        return is_too_easy_pruned(cfg)

    def is_oracle_cone_pruned(cfg: dict[str, Any]) -> bool:
        for th in too_hard_cones:
            if dominates_harder(mode, th, cfg):
                return True
        return False

    def cached_stage0(cfg: dict[str, Any]) -> dict[str, Any]:
        ch = config_hash(mode, cfg)
        cfg_by_hash[ch] = cfg
        s0, s1 = STAGE_SEED_BLOCKS["stage0"]
        hit = cache.get(ch, "stage0", "oracle")
        if hit is not None:
            stage0_results[ch] = hit
            return hit
        res = ev.eval_stage0_oracle(mode, cfg, s0, s1)
        cache.put(ch, "stage0", "oracle", s0, s1, res)
        stage0_results[ch] = res
        return res

    def cached_eval(cfg: dict[str, Any], stage: str, model_id: str = "base") -> dict[str, Any]:
        ch = config_hash(mode, cfg)
        cfg_by_hash[ch] = cfg
        executed_stages.add(stage)
        s0, s1 = STAGE_SEED_BLOCKS[stage]
        hit = cache.get(ch, stage, model_id)
        if hit is not None:
            return hit
        res = ev.eval_stage(mode, cfg, stage, s0, s1, model_id=model_id)
        cache.put(ch, stage, model_id, s0, s1, res)
        return res

    def cached_warmstart(cfg: dict[str, Any]) -> dict[str, Any]:
        ch = config_hash(mode, cfg)
        hit = cache.get(ch, "warmstart", "ft")
        if hit is not None:
            # Restore model registration in CppEvaluator if resuming from disk
            if isinstance(ev, CppEvaluator) and hit.get("model_path"):
                mid = str(hit["model_id"])
                ev._models[mid] = Path(hit["model_path"])
                mf_p = out_path / "finetuned" / f"ft_{ch[:12]}_manifest.json"
                ev._manifests[mid] = mf_p if mf_p.is_file() else None
            return hit
        res = ev.warmstart_finetune(mode, cfg, out_path)
        cache.put(ch, "warmstart", "ft", 0, 0, res)
        return res

    stage1_survivors: dict[str, dict[str, Any]] = {}

    def screen_candidate_stage0_1(cfg: dict[str, Any]) -> str:
        """Evaluate one config through Stage 0 (Co-op) and Stage 1.
        Returns: 'survivor' | 'too_hard' | 'too_easy' | 'pruned'
        """
        ch = config_hash(mode, cfg)
        cfg_by_hash[ch] = cfg
        if ch in stage1_results:
            return "survivor" if ch in stage1_survivors else ("too_hard" if stage1_results[ch]["wr"] < target_mid else "too_easy")

        if mode != "1v3_gremlin" and is_oracle_cone_pruned(cfg):
            cone_pruned_hashes.add(ch)
            return "pruned"
        if is_cone_pruned(cfg):
            cone_pruned_hashes.add(ch)
            return "pruned"

        drift = classify_drift(mode, cfg)

        # Stage 0: Co-op Oracle cone gate (beam-slack = 0.05, 99% UCB z = 2.576)
        if mode != "1v3_gremlin":
            orc = cached_stage0(cfg)
            _, orc_ucb = wilson_interval(int(orc["wins"]), int(orc["n"]), z=2.576)
            if orc_ucb < target_lo - 0.05:
                too_hard_cones.append(cfg)
                return "too_hard"

        # Stage 1: 24 paired seeds (1001..1024), Wilson z=2.81
        res1 = cached_eval(cfg, "stage1", "base")
        stage1_results[ch] = res1
        w1, n1 = int(res1["wins"]), int(res1["n"])
        lcb, ucb = wilson_interval(w1, n1, z=2.81)
        eps_low = 0.06 if drift == "low" else 0.18
        eps_high = 0.06 if drift == "low" else (0.06 if mode != "1v3_gremlin" else 0.18)

        if ucb < target_lo - eps_low:
            if drift == "low":
                too_hard_cones.append(cfg)
            return "too_hard"
        if lcb > target_hi + eps_high:
            if drift == "low" or mode != "1v3_gremlin":
                too_easy_cones.append(cfg)
            return "too_easy"
        if drift == "low" and mode != "1v3_gremlin" and target_hi < 1.0 and n1 >= 24 and w1 == n1:
            # 24/24 (100%) saturation: strictly easier configs cannot re-enter [L, U]
            saturated_easy_cones.append(cfg)

        stage1_survivors[ch] = cfg
        return "survivor"

    # ---- Stage 0 + Stage 1 Exploration ----
    use_binary_search = (
        not use_lhs
        and "total_chores" in varied_knobs
        and len(full_grid) > 24
    )

    if use_binary_search:
        # Group configs by non-total_chores slice and binary search total_chores within each slice
        slices: dict[str, list[dict[str, Any]]] = {}
        for cfg in full_grid:
            sk_obj = {k: v for k, v in cfg.items() if k != "total_chores"}
            sk = json.dumps(sk_obj, sort_keys=True, separators=(",", ":"))
            slices.setdefault(sk, []).append(cfg)
        for sk in slices:
            slices[sk].sort(key=lambda c: int(c["total_chores"]))

        # Sort slices from center difficulty outward so cone bounds prune extreme slices early
        slice_items = list(slices.values())
        slice_items.sort(key=lambda lst: difficulty_signature(mode, lst[len(lst) // 2])[1])
        # Interleave middle-outward
        ordered_slices: list[list[dict[str, Any]]] = []
        mid_i = len(slice_items) // 2
        for delta in range(len(slice_items)):
            for idx in (mid_i + delta, mid_i - delta):
                if 0 <= idx < len(slice_items) and slice_items[idx] not in ordered_slices:
                    ordered_slices.append(slice_items[idx])

        for sl_cfgs in ordered_slices:
            lo_idx, hi_idx = 0, len(sl_cfgs) - 1
            while lo_idx <= hi_idx:
                # Shrink binary-search bracket using already-discovered difficulty cones
                while lo_idx <= hi_idx and is_too_easy_pruned(sl_cfgs[lo_idx]):
                    cone_pruned_hashes.add(config_hash(mode, sl_cfgs[lo_idx]))
                    lo_idx += 1
                while lo_idx <= hi_idx and (
                    (mode != "1v3_gremlin" and is_oracle_cone_pruned(sl_cfgs[hi_idx]))
                    or (
                        is_cone_pruned(sl_cfgs[hi_idx])
                        and any(dominates_harder(mode, th, sl_cfgs[hi_idx]) for th in too_hard_cones)
                    )
                ):
                    cone_pruned_hashes.add(config_hash(mode, sl_cfgs[hi_idx]))
                    hi_idx -= 1
                if lo_idx > hi_idx:
                    break

                mid_idx = (lo_idx + hi_idx) // 2
                cand = sl_cfgs[mid_idx]
                status = screen_candidate_stage0_1(cand)
                if status == "pruned":
                    if any(dominates_harder(mode, th, cand) for th in too_hard_cones):
                        hi_idx = mid_idx - 1
                    else:
                        lo_idx = mid_idx + 1
                    continue
                if status == "too_hard":
                    hi_idx = mid_idx - 1
                elif status == "too_easy":
                    lo_idx = mid_idx + 1
                else:
                    ch = config_hash(mode, cand)
                    wr = float(stage1_results[ch]["wr"])
                    if abs(wr - target_mid) <= 0.03:
                        break
                    # Monotonic in total_chores (higher total_chores -> lower WR)
                    if wr > target_mid:
                        lo_idx = mid_idx + 1
                    else:
                        hi_idx = mid_idx - 1

        # Mark remaining unevaluated grid points that are dominated by discovered cones
        for cfg in full_grid:
            ch = config_hash(mode, cfg)
            if ch not in stage1_results and (is_cone_pruned(cfg) or (mode != "1v3_gremlin" and is_oracle_cone_pruned(cfg))):
                cone_pruned_hashes.add(ch)

    elif not use_lhs:
        # Small/targeted <= 24 config grid: evaluate easiest -> hardest so cones prune cleanly
        ordered = sorted(full_grid, key=lambda c: difficulty_signature(mode, c)[1])
        for cfg in ordered:
            screen_candidate_stage0_1(cfg)
    else:
        # >3 knobs: seeded LHS + Stage 2 + local 1-step coordinate refinement
        lhs_cfgs = _lhs_sample_discrete(mode, space, base, manifest, lhs_samples, seed)
        for cfg in lhs_cfgs:
            screen_candidate_stage0_1(cfg)

    def _promote_stage1_to_stage2(cand_hashes: list[str], cap: int) -> list[str]:
        ranked_s1 = sorted(
            cand_hashes,
            key=lambda ch: (abs(float(stage1_results[ch]["wr"]) - target_mid), ch),
        )
        n_prom = max(cap, int(math.ceil(len(ranked_s1) / 3.0))) if len(ranked_s1) <= cap else max(cap, int(math.ceil(len(ranked_s1) / 3.0)))
        promoted = ranked_s1[: min(len(ranked_s1), max(cap, int(math.ceil(len(ranked_s1) / 3.0))))]
        s2_surv: list[str] = []
        for ch in promoted:
            cfg = cfg_by_hash[ch]
            drift = classify_drift(mode, cfg)
            res2 = cached_eval(cfg, "stage2", "base")
            stage2_results[ch] = res2
            lcb, ucb = wilson_interval(int(res2["wins"]), int(res2["n"]), z=2.81)
            eps_low = 0.06 if drift == "low" else 0.18
            eps_high = 0.05 if drift == "low" else (0.05 if mode != "1v3_gremlin" else 0.18)
            if ucb < target_lo - eps_low or lcb > target_hi + eps_high:
                continue
            s2_surv.append(ch)
        return s2_surv

    # ---- Stage 2: 60 disjoint paired seeds (1025..1084) ----
    s1_pool = list(stage1_survivors.keys())
    if not s1_pool and stage1_results:
        # Fallback: take closest Stage 1 configs if all missed Wilson bounds
        s1_pool = sorted(stage1_results.keys(), key=lambda ch: (abs(float(stage1_results[ch]["wr"]) - target_mid), ch))[:max_stage2]

    s2_survivors = _promote_stage1_to_stage2(s1_pool, max_stage2)

    # Local 1-step coordinate refinement for >3 knob sweeps
    if use_lhs and local_refine_rounds > 0:
        max_total_s1 = max(lhs_samples + 32, 64)
        for _rd in range(local_refine_rounds):
            centers = sorted(
                s2_survivors or list(stage2_results.keys()),
                key=lambda ch: (abs(float(stage2_results[ch]["wr"]) - target_mid), ch),
            )[:4]
            new_s1_surv: list[str] = []
            for ch_c in centers:
                for nb in _generate_1step_neighbors(mode, cfg_by_hash[ch_c], space, manifest):
                    if len(stage1_results) >= max_total_s1:
                        break
                    nb_h = config_hash(mode, nb)
                    if nb_h in stage1_results:
                        continue
                    st = screen_candidate_stage0_1(nb)
                    if st == "survivor":
                        new_s1_surv.append(nb_h)
            if new_s1_surv:
                new_s2 = _promote_stage1_to_stage2(new_s1_surv, max_stage2)
                for h in new_s2:
                    if h not in s2_survivors:
                        s2_survivors.append(h)

    # ---- Stage 3: 120 disjoint paired seeds (2001..2120) Lean Audit + Drift Check ----
    s2_pool = s2_survivors if s2_survivors else list(stage2_results.keys())
    s2_ranked = sorted(
        s2_pool,
        key=lambda ch: (abs(float(stage2_results[ch]["wr"]) - target_mid), ch),
    )[:max_stage3]

    for ch in s2_ranked:
        cfg = cfg_by_hash[ch]
        stage3_results[ch] = cached_eval(cfg, "stage3", "base")

    if stop_after == "stage3":
        stage_logs_path = _write_stage_logs(out_path, sorted(executed_stages))
        summary = {
            "mode": mode,
            "total_grid_size": total_grid_size,
            "stage0_evaluated": len(stage0_results),
            "stage1_evaluated": len(stage1_results),
            "stage2_evaluated": len(stage2_results),
            "stage3_evaluated": len(stage3_results),
            "stage4_evaluated": 0,
            "cone_pruned_count": len(cone_pruned_hashes),
            "warmstarts_run": [],
            "neighbor_snaps_run": [],
            "finalists": [],
            "champion": None,
            "stage_logs_path": str(stage_logs_path),
            "cache_path": str(cache.path),
            "stopped_after": "stage3",
        }
        (out_path / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
        return summary

    def _stage3_sort_key(ch: str) -> tuple[Any, ...]:
        r3 = stage3_results[ch]
        tcheb = float(r3.get("tchebycheff_loss", abs(float(r3["wr"]) - target_mid)))
        # Keep moderate/OOD drift candidates eligible even if zero-shot stale_net triggered
        drift_flag = should_trigger_warmstart(mode, cfg_by_hash[ch], r3, stage1_results.get(ch, {}).get("wr"))[0]
        gates_ok = bool(r3.get("gates_passed", False))
        sc_obj = r3.get("scorecard")
        if isinstance(sc_obj, dict) and isinstance(sc_obj.get("gates"), dict) and "failed" in sc_obj["gates"]:
            failed_gates = [str(g) for g in sc_obj["gates"]["failed"]]
        else:
            failed_gates = [] if gates_ok else ["unknown"]
        gameplay_failed = [g for g in failed_gates if g != "stale_net"]
        if gates_ok:
            tier = 0
        elif not gameplay_failed and drift_flag:
            tier = 1
        elif drift_flag:
            tier = 2
        else:
            tier = 3
        return (tier, len(gameplay_failed), tcheb if tier == 0 else abs(float(r3["wr"]) - target_mid), tcheb, ch)

    s3_finalist_hashes = sorted(stage3_results.keys(), key=_stage3_sort_key)[:max_stage4]

    # ---- Stage 4: 200 disjoint holdout seeds (3001..3200) Warm-Start FT + Full Ladder + ±1 Snap ----
    warmstarts_run: list[str] = []
    neighbor_snaps_run: list[str] = []
    finalist_entries: list[dict[str, Any]] = []

    if stop_after == "warmstart":
        for ch in s3_finalist_hashes:
            cfg = cfg_by_hash[ch]
            r3 = stage3_results[ch]
            s1_wr = stage1_results.get(ch, {}).get("wr")
            need_ft, _ft_reasons = should_trigger_warmstart(mode, cfg, r3, stage1_wr=s1_wr)
            if force_warmstart:
                need_ft = True
            if need_ft:
                cached_warmstart(cfg)
                warmstarts_run.append(ch)
        stage_logs_path = _write_stage_logs(out_path, sorted(executed_stages))
        summary = {
            "mode": mode,
            "total_grid_size": total_grid_size,
            "stage0_evaluated": len(stage0_results),
            "stage1_evaluated": len(stage1_results),
            "stage2_evaluated": len(stage2_results),
            "stage3_evaluated": len(stage3_results),
            "stage4_evaluated": 0,
            "cone_pruned_count": len(cone_pruned_hashes),
            "warmstarts_run": warmstarts_run,
            "neighbor_snaps_run": [],
            "finalists": [],
            "champion": None,
            "stage_logs_path": str(stage_logs_path),
            "cache_path": str(cache.path),
            "stopped_after": "warmstart",
        }
        (out_path / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
        return summary

    for ch in s3_finalist_hashes:
        cfg = cfg_by_hash[ch]
        r3 = stage3_results[ch]
        s1_wr = stage1_results.get(ch, {}).get("wr")
        need_ft, ft_reasons = should_trigger_warmstart(mode, cfg, r3, stage1_wr=s1_wr)
        if force_warmstart:
            need_ft = True
            if "forced_warmstart" not in ft_reasons:
                ft_reasons = list(ft_reasons) + ["forced_warmstart"]

        model_id = "base"
        ft_used = False
        if need_ft:
            ft_meta = cached_warmstart(cfg)
            model_id = str(ft_meta["model_id"])
            ft_used = True
            warmstarts_run.append(ch)

        r4 = cached_eval(cfg, "stage4", model_id)
        stage4_results[ch] = r4
        finalist_entries.append({
            "config_hash": ch,
            "config": cfg,
            "drift_class": classify_drift(mode, cfg),
            "ft_used": ft_used,
            "ft_reasons": ft_reasons,
            "model_id": model_id,
            "stage3": r3,
            "stage4": r4,
            "scorecard": r4.get("scorecard"),
            "is_neighbor_snap": False,
        })

        # Post-FT ±1 monotonic neighbor snap if |WR_ft - WR_zs| > 0.06
        if ft_used:
            zs_wr = float(r3["wr"])
            ft_wr = float(r4["wr"])
            if abs(ft_wr - zs_wr) > 0.06:
                cur_m = int(cfg["total_chores"])
                # If fine-tuned WR overshot target_mid -> harder (+1 chore); else easier (-1 chore)
                snap_m = cur_m + 1 if ft_wr > target_mid else cur_m - 1
                if 4 <= snap_m <= 18:
                    snap_cfg = _normalize_config(mode, dict(cfg, total_chores=snap_m))
                    if _is_valid_config(mode, snap_cfg, manifest):
                        snap_h = config_hash(mode, snap_cfg)
                        cfg_by_hash[snap_h] = snap_cfg
                        r4_snap = cached_eval(snap_cfg, "stage4", model_id)
                        stage4_results[snap_h] = r4_snap
                        neighbor_snaps_run.append(snap_h)
                        finalist_entries.append({
                            "config_hash": snap_h,
                            "config": snap_cfg,
                            "drift_class": classify_drift(mode, snap_cfg),
                            "ft_used": True,
                            "ft_reasons": ft_reasons + [f"neighbor_snap_from_{cur_m}M"],
                            "model_id": model_id,
                            "stage3": r3,
                            "stage4": r4_snap,
                            "scorecard": r4_snap.get("scorecard"),
                            "is_neighbor_snap": True,
                        })

    # Rank finalists via scorecard.py 3-stage funnel (Hard Gates -> Pareto -> Tchebycheff)
    sc_cards = [e["scorecard"] for e in finalist_entries if isinstance(e.get("scorecard"), dict)]
    if sc_cards and len(sc_cards) == len(finalist_entries):
        id_to_entry = {e["scorecard"]["id"]: e for e in finalist_entries}
        ranked_cards = rank_candidates(sc_cards)
        ordered_finalists: list[dict[str, Any]] = []
        for rc in ranked_cards:
            entry = id_to_entry[rc["id"]]
            entry["scorecard"] = rc
            ordered_finalists.append(entry)
        finalist_entries = ordered_finalists
    else:
        finalist_entries.sort(
            key=lambda e: (
                0 if e["stage4"].get("gates_passed", False) else 1,
                float(e["stage4"].get("tchebycheff_loss", abs(float(e["stage4"]["wr"]) - target_mid))),
                e["config_hash"],
            )
        )

    # Optional Champion Promotion (500 paired seeds 4001..4500 vs incumbent)
    champion_result: dict[str, Any] | None = None
    if run_champion_vs is not None and finalist_entries:
        top_entry = finalist_entries[0]
        top_cfg = top_entry["config"]
        inc_cfg = _normalize_config(mode, dict(run_champion_vs))
        r_champ_cand = cached_eval(top_cfg, "champion", top_entry["model_id"])
        r_champ_inc = cached_eval(inc_cfg, "champion", "base")
        wa = [int(x) for x in r_champ_cand["seed_wins"]]
        wb = [int(x) for x in r_champ_inc["seed_wins"]]
        mc = paired_mcnemar_test(wa, wb)
        mean_d, ci_lo, ci_hi = paired_bootstrap_ci([float(x) for x in wa], [float(x) for x in wb], seed=seed)
        champion_result = {
            "candidate_hash": top_entry["config_hash"],
            "candidate_config": top_cfg,
            "incumbent_config": inc_cfg,
            "candidate_wr": r_champ_cand["wr"],
            "incumbent_wr": r_champ_inc["wr"],
            "mcnemar": mc,
            "bootstrap_ci_95": {"mean_diff": mean_d, "ci_low": ci_lo, "ci_high": ci_hi},
            "gates_passed": bool(r_champ_cand.get("gates_passed", False)),
            "promoted": bool(r_champ_cand.get("gates_passed", False) and (ci_lo > 0.0 or float(r_champ_cand.get("tchebycheff_loss", 1e9)) < float(r_champ_inc.get("tchebycheff_loss", 1e9)))),
        }

    # Optional append top finalist scorecards to ledger.jsonl
    if append_ledger_path is not None:
        lp = Path(append_ledger_path)
        for fe in finalist_entries:
            sc = fe.get("scorecard")
            if isinstance(sc, dict):
                validate_scorecard_row(sc)
                append_ledger(lp, sc)

    stage_logs_path = _write_stage_logs(out_path, sorted(executed_stages))
    summary = {
        "mode": mode,
        "total_grid_size": total_grid_size,
        "stage0_evaluated": len(stage0_results),
        "stage1_evaluated": len(stage1_results),
        "stage2_evaluated": len(stage2_results),
        "stage3_evaluated": len(stage3_results),
        "stage4_evaluated": len(stage4_results),
        "cone_pruned_count": len(cone_pruned_hashes),
        "warmstarts_run": warmstarts_run,
        "neighbor_snaps_run": neighbor_snaps_run,
        "finalists": finalist_entries,
        "champion": champion_result,
        "stage_logs_path": str(stage_logs_path),
        "cache_path": str(cache.path),
    }
    (out_path / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    return summary


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Zero-Token Tier 1 Parametric Optimizer (pure stdlib)")
    parser.add_argument("--mode", required=True, choices=sorted(ALLOWED_MODES))
    parser.add_argument("--backend", default="cpp", choices=["cpp", "mock"])
    parser.add_argument("--space", required=True, help="JSON file mapping knob names -> list of values")
    parser.add_argument("--base-config", help="Optional baseline JSON config override")
    parser.add_argument("--out-dir", required=True, help="Output directory for cache, stage_logs.json, summary.json")
    parser.add_argument("--model", help="Path to Wave 10 .bin model (required for --backend cpp)")
    parser.add_argument("--threads", type=int, default=4)
    parser.add_argument("--seed", type=int, default=42)
    parser.add_argument("--max-stage2", type=int, default=12)
    parser.add_argument("--max-stage3", type=int, default=6)
    parser.add_argument("--max-stage4", type=int, default=3)
    parser.add_argument("--lhs-samples", type=int, default=32)
    parser.add_argument("--local-refine-rounds", type=int, default=1)
    parser.add_argument("--promote-champion", action="store_true", help="Run 500-seed Champion stage (4001..4500)")
    parser.add_argument("--append-ledger", help="Optional ledger.jsonl path to append Stage 4 finalist scorecards")
    parser.add_argument("--stop-after", choices=["stage3", "warmstart"], default=None, help="Optional early stop point for bounded chunked runs")
    parser.add_argument("--force-warmstart", action="store_true", help="Force 3-gen warm-start FT on all Stage 4 finalists")

    args = parser.parse_args(argv)
    try:
        space_raw = json.loads(Path(args.space).read_text(encoding="utf-8"))
        if not isinstance(space_raw, dict):
            raise ValueError("--space JSON must be an object")
        validate_space_keys(args.mode, space_raw)
        base_cfg = (
            json.loads(Path(args.base_config).read_text(encoding="utf-8"))
            if args.base_config
            else None
        )
        out_dir = Path(args.out_dir)
        out_dir.mkdir(parents=True, exist_ok=True)
        if args.backend == "cpp":
            model_p = args.model or str(DEFAULT_GREM_MODEL if args.mode == "1v3_gremlin" else DEFAULT_COOP_MODEL)
            evaluator: Any = CppEvaluator(args.mode, model_p, out_dir, threads=args.threads)
        else:
            evaluator = DefaultMockEvaluator(args.mode)

        inc = (base_cfg if base_cfg is not None else _default_base_config(args.mode)) if args.promote_champion else None
        summary = run_tier1_opt(
            args.mode,
            space_raw,
            out_dir,
            evaluator=evaluator,
            base_cfg=base_cfg,
            max_stage2=args.max_stage2,
            max_stage3=args.max_stage3,
            max_stage4=args.max_stage4,
            lhs_samples=args.lhs_samples,
            local_refine_rounds=args.local_refine_rounds,
            seed=args.seed,
            run_champion_vs=inc,
            append_ledger_path=args.append_ledger,
            stop_after=args.stop_after,
            force_warmstart=args.force_warmstart,
        )
        compact = {
            "mode": summary["mode"],
            "total_grid_size": summary["total_grid_size"],
            "stage1_evaluated": summary["stage1_evaluated"],
            "cone_pruned_count": summary["cone_pruned_count"],
            "warmstarts_run": len(summary["warmstarts_run"]),
            "neighbor_snaps_run": len(summary["neighbor_snaps_run"]),
            "top_finalist": summary["finalists"][0]["config"] if summary["finalists"] else None,
            "stage_logs_path": summary["stage_logs_path"],
        }
        sys.stdout.write(json.dumps(compact, indent=2) + "\n")
        return 0
    except (ValueError, json.JSONDecodeError, FileNotFoundError) as exc:
        sys.stderr.write(f"ERROR: {exc}\n")
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
