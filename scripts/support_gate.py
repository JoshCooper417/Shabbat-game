#!/usr/bin/env python3
"""Deterministic Model-Support, Feature-Collision & Ruleset Fiddliness Pre-Flight Gate.

Pure Python 3.12 stdlib (zero external dependencies).
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import Any

COOP_BASELINE: dict[str, Any] = {
    "name": "crunch3_only_final",
    "difficulty": "STANDARD",
    "total_chores": 15,
    "chore_row_target": 4,
    "refill_timing": "IMMEDIATE",
    "clock_length": 6,
    "starting_clutter_slots": [1, 7],
    "starting_blocked_slots": [],
    "setup_slowdown_flips": 0,
    "starting_toolbox_count": 2,
    "event_deck_tool_count": 4,
    "max_aviel_in_play": 3,
    "toolbox_cap": None,
    "box_time_flies": False,
    "helpers_start_together_slot": None,
    "zone_blocked_lockout": False,
    "max_blocked_meltdown": None,
    "zone_overflow_rule": "NONE",
    "clean_house_to_win": "NONE",
    "errand_carry_limit": None,
    "event_draw_on_clock_remaining": 3,
    "extra_event_on_mekimi_turn": False,
    "end_of_round_blocked_tax_threshold": None,
    "reshuffle_penalty": "NONE",
    "telegraphed_next_event": False,
    "priority_leftmost_mission": "NONE",
    "blocked_stops_movement": False,
    "balagan_spillover": False,
    "one_more_thing": False,
    "baton_pass": False,
    "rush_hour_surge": False,
    "double_or_nothing": False,
    "final_sprint_boost": False,
    "buddy_tidy_free": False,
    "calm_cleanup": False,
}

GREM_BASELINE: dict[str, Any] = {
    "total_chores": 10,
    "rhythm": "end3",
    "balagan_limit": 5,
    "clock_len": 6,
    "start_tools": 2,
    "grem_plays": 3,
    "tool_on_team_chore": True,
    "box_aviel": True,
    "allow_lure": False,
}

GREM_ALL4_DEFAULTS: dict[str, Any] = {
    "start_clutter": 2,
    "chore_row_size": 4,
    "start_center": False,
    "start_pairs": False,
    "nael_with_mommy": False,
    "all_team_chores": False,
    "grem_hand_size": 3,
    "dt_choose_both": False,
    "r1_grem_skip": False,
}

WAVE5_FLAGS = ("one_more_thing", "baton_pass", "rush_hour_surge", "double_or_nothing")

# Live Track A slots overwritten by single Wave 5 overlays in sim_cpp/src/features.cpp:283-298
WAVE5_TRACK_A_COLLISIONS: dict[str, tuple[str, ...]] = {
    "one_more_thing": ("end_of_round_blocked_tax_threshold", "zone_blocked_lockout"),
    "baton_pass": ("zone_blocked_lockout", "priority_leftmost_mission"),
    "rush_hour_surge": (
        "end_of_round_blocked_tax_threshold",
        "zone_blocked_lockout",
        "clean_house_to_win",
        "priority_leftmost_mission",
    ),
    "double_or_nothing": (
        "end_of_round_blocked_tax_threshold",
        "zone_blocked_lockout",
        "priority_leftmost_mission",
    ),
}

TIER_0_FIELDS = frozenset({
    "total_chores",
    "clock_length",
    "clock_len",
    "box_time_flies",
    "starting_toolbox_count",
    "event_deck_tool_count",
    "starting_clutter_slots",
    "start_clutter",
    "balagan_limit",
    "start_tools",
    "name",
    "difficulty",
})

TIER_1_FIELDS = frozenset({
    "event_draw_on_clock_remaining",
    "end_of_round_blocked_tax_threshold",
    "chore_row_target",
    "chore_row_size",
    "zone_blocked_lockout",
    "max_blocked_meltdown",
    "errand_carry_limit",
    "toolbox_cap",
    "clean_house_to_win",
    "tool_on_team_chore",
    "rhythm",
    "grem_plays",
    "starting_blocked_slots",
    "setup_slowdown_flips",
    "helpers_start_together_slot",
    "refill_timing",
    "final_sprint_boost",
    "buddy_tidy_free",
    "calm_cleanup",
    "start_center",
    "start_pairs",
    "nael_with_mommy",
    "all_team_chores",
    "grem_hand_size",
    "dt_choose_both",
    "r1_grem_skip",
})

TIER_2_FIELDS = frozenset({
    "telegraphed_next_event",
    "priority_leftmost_mission",
    "reshuffle_penalty",
    "zone_overflow_rule",
    "extra_event_on_mekimi_turn",
    "balagan_spillover",
    "one_more_thing",
    "baton_pass",
    "rush_hour_surge",
    "double_or_nothing",
})


def _is_track_a_active(field: str, val: Any) -> bool:
    if field == "end_of_round_blocked_tax_threshold":
        return val not in (None, -1)
    if field == "zone_blocked_lockout":
        return bool(val)
    if field in ("clean_house_to_win", "priority_leftmost_mission"):
        return val not in (None, "NONE")
    return bool(val)


def _in_varied_range(val: Any, spec: Any) -> bool:
    if isinstance(spec, list):
        if (
            len(spec) == 2
            and all(isinstance(x, (int, float)) and not isinstance(x, bool) for x in spec)
            and isinstance(val, (int, float))
            and not isinstance(val, bool)
        ):
            return spec[0] <= val <= spec[1]
        return val in spec
    return val == spec


def check_model_support(mode: str, cfg: dict[str, Any], manifest: dict[str, Any]) -> dict[str, Any]:
    """Classify candidate ruleset support against a trainer/Wave-10 support_manifest."""
    is_1v3 = mode == "1v3_gremlin"
    base_cfg = manifest.get("base_config" if is_1v3 else "base_ruleset", {})
    varied = manifest.get("varied_ranges", {})
    unencoded_fields = set(manifest.get("unencoded_fields", []))
    collision_groups = manifest.get("collision_groups", [])

    colliding: list[str] = []
    unencoded: list[str] = []
    extrapolated: list[str] = []
    out_of_range: list[str] = []
    reasons: list[str] = []

    # 1. Mutual exclusion collision groups (e.g. Wave 5 if/else if overlays)
    for grp in collision_groups:
        active = [k for k in grp if bool(cfg.get(k, False))]
        if len(active) >= 2:
            tag = "+".join(active)
            colliding.append(tag)
            reasons.append(f"Mutually exclusive feature overlay collision: {tag}")

    # 2. Single Wave 5 flag overwriting live Track A slots in Co-op features.cpp:283-298
    if not is_1v3:
        for w5, targets in WAVE5_TRACK_A_COLLISIONS.items():
            if bool(cfg.get(w5, False)):
                for tf in targets:
                    val = cfg.get(tf, base_cfg.get(tf))
                    if _is_track_a_active(tf, val):
                        tag = f"{w5}->{tf}"
                        colliding.append(tag)
                        reasons.append(f"Wave 5 overlay '{w5}' overwrites live Track A feature slot for '{tf}'={val!r}")

    # 3. Unencoded / blind fields changed relative to manifest base config
    for f in sorted(unencoded_fields):
        if f in cfg and f in base_cfg and cfg[f] != base_cfg[f]:
            unencoded.append(f)
            reasons.append(f"Field '{f}' changed ({base_cfg[f]!r} -> {cfg[f]!r}) but is unencoded in model features")

    # 4. Varied ranges & extrapolated visible fields
    skip_meta = {"name"}
    for k, v in sorted(cfg.items()):
        if k in skip_meta or k in unencoded:
            continue
        if k in varied:
            if not _in_varied_range(v, varied[k]):
                out_of_range.append(k)
                extrapolated.append(k)
                reasons.append(f"Field '{k}'={v!r} outside trained range {varied[k]!r}")
        elif k in base_cfg and v != base_cfg[k]:
            extrapolated.append(k)
            reasons.append(f"Field '{k}' changed ({base_cfg[k]!r} -> {v!r}) outside Wave 10 training variation")

    if colliding:
        status = "COLLIDING_FEATURES"
    elif unencoded:
        status = "UNENCODED_BLIND"
    elif extrapolated:
        status = "EXTRAPOLATED_VISIBLE"
    else:
        status = "IN_SUPPORT"

    return {
        "status": status,
        "ok_for_eval": status in ("IN_SUPPORT", "EXTRAPOLATED_VISIBLE"),
        "ok_for_promotion": status == "IN_SUPPORT",
        "colliding": colliding,
        "unencoded": unencoded,
        "extrapolated": extrapolated,
        "out_of_range": out_of_range,
        "reasons": reasons,
    }


def compute_fiddliness(mode: str, cfg: dict[str, Any]) -> dict[str, Any]:
    """Compute deterministic ruleset complexity/fiddliness cost vs shipped Wave 10 baseline."""
    is_1v3 = mode == "1v3_gremlin"
    base = GREM_BASELINE if is_1v3 else COOP_BASELINE
    cost = 0.0
    breakdown: list[dict[str, Any]] = []
    card_conflicts: list[str] = []

    for k in sorted(set(base) | set(cfg)):
        if k in ("name", "difficulty"):
            continue
        bv = base.get(k)
        if is_1v3 and bv is None and k in GREM_ALL4_DEFAULTS:
            bv = GREM_ALL4_DEFAULTS[k]
        cv = cfg.get(k, bv)
        if cv == bv:
            continue
        if k in TIER_0_FIELDS:
            pts = 0.0
            tier = 0
        elif k in TIER_1_FIELDS:
            pts = 1.0
            tier = 1
        elif k in TIER_2_FIELDS:
            pts = 2.0
            tier = 2
        else:
            pts = 1.0
            tier = 1
        cost += pts
        breakdown.append({"field": k, "base": bv, "value": cv, "tier": tier, "points": pts})

    # Tier 3 printed card-text contradictions
    if not is_1v3:
        if bool(cfg.get("blocked_stops_movement", False)):
            cost += 3.0
            card_conflicts.append("blocked_stops_movement=true contradicts printed Movement rules")
            breakdown.append({"field": "blocked_stops_movement", "base": False, "value": True, "tier": 3, "points": 3.0})
        max_av = cfg.get("max_aviel_in_play", base["max_aviel_in_play"])
        if isinstance(max_av, int) and not isinstance(max_av, bool) and max_av < 3:
            cost += 3.0
            card_conflicts.append(f"max_aviel_in_play={max_av} requires deck sorting (< 3)")
            breakdown.append({"field": "max_aviel_in_play", "base": 3, "value": max_av, "tier": 3, "points": 3.0})
    else:
        if cfg.get("box_aviel", base["box_aviel"]) is False:
            cost += 3.0
            card_conflicts.append("box_aviel=false contradicts Gremlin booklet p. 12")
            breakdown.append({"field": "box_aviel", "base": True, "value": False, "tier": 3, "points": 3.0})
        if bool(cfg.get("allow_lure", base["allow_lure"])):
            cost += 3.0
            card_conflicts.append("allow_lure=true contradicts Gremlin booklet p. 12")
            breakdown.append({"field": "allow_lure", "base": False, "value": True, "tier": 3, "points": 3.0})

    return {
        "cost": round(cost, 4),
        "tier1_ok": cost <= 2.0,
        "tier2_ok": cost <= 4.0,
        "breakdown": breakdown,
        "card_conflicts": card_conflicts,
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Deterministic model-support & fiddliness pre-flight gate")
    ap.add_argument("--mode", required=True, choices=["coop_std", "coop_hard", "1v3_gremlin"])
    ap.add_argument("--config", required=True, type=Path)
    ap.add_argument("--manifest", required=True, type=Path)
    ap.add_argument("--max-cost", type=float, default=4.0)
    ap.add_argument("--allow-unencoded-exploratory", action="store_true")
    args = ap.parse_args(argv)

    cfg = json.loads(args.config.read_text(encoding="utf-8"))
    raw_manifest = json.loads(args.manifest.read_text(encoding="utf-8"))
    manifest = raw_manifest.get("support_manifest", raw_manifest)

    support = check_model_support(args.mode, cfg, manifest)
    fiddliness = compute_fiddliness(args.mode, cfg)
    cost_ok = fiddliness["cost"] <= args.max_cost
    support_ok = support["ok_for_eval"] or (
        args.allow_unencoded_exploratory and support["status"] == "UNENCODED_BLIND"
    )
    ok = support_ok and cost_ok
    out = {"ok": ok, "support": support, "fiddliness": fiddliness, "max_cost": args.max_cost}
    sys.stdout.write(json.dumps(out, indent=2) + "\n")
    return 0 if ok else 2


if __name__ == "__main__":
    raise SystemExit(main())
