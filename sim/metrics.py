#!/usr/bin/env python3
"""Parallel Monte Carlo telemetry, benchmark, alignment, ablation, and transcript runner.

Subcommands:
  benchmark   Verify SmartCoopPlanner speed SLA (>=50 games/sec across 4 cores)
  sweep       Evaluate BEGINNER/STANDARD/HARD across Smart/Mixed/Casual (+ optional Random)
  align       Compare LLM playtest transcripts & DeepISMCTSPlanner vs SmartCoopPlanner
  ablate      Leave-one-out ablation runner over active House Rule fields
  transcript  Render human-readable play-by-play Markdown transcript of SmartCoopPlanner
"""

from __future__ import annotations

import argparse
import json
import multiprocessing as mp
import os
import sys
import time
from collections import Counter
from dataclasses import asdict
from pathlib import Path
from typing import Any

# Allow direct invocation via `python3 sim/metrics.py`
_REPO_ROOT = str(Path(__file__).resolve().parent.parent)
if _REPO_ROOT not in sys.path:
    sys.path.insert(0, _REPO_ROOT)

from sim.cards import (
    EVENT_CARD_ID,
    HELPER_NAMES,
    MANHATTAN_DIST,
    ROOM_DECK,
    DifficultyId,
)
from sim.engine import (
    apply_advance_turn,
    apply_end_turn_actions,
    apply_event_flip,
    create_initial_game_state,
    to_observable,
)
from sim.play_cli import _format_event_card_public, render_observable
from sim.rulesets import (
    V3_OFFICIAL_STANDARD,
    RuleSet,
    get_ruleset,
)
from sim.solver import (
    CasualPolicy,
    DeepISMCTSPlanner,
    GameTelemetry,
    MixedFamilyPolicy,
    Policy,
    RandomLegalPolicy,
    SmartCoopPlanner,
    apply_plan_step,
    format_plan,
    simulate_game,
)


# ---------------------------------------------------------------------------
# Worker Helpers (Top-level picklable functions for multiprocessing.Pool)
# ---------------------------------------------------------------------------


def _make_policy(policy_kind: str, seed: int) -> Policy:
    if policy_kind == "smart":
        return SmartCoopPlanner()
    if policy_kind == "smart_stage1":
        return SmartCoopPlanner(use_stage2=False, name="SmartStage1")
    if policy_kind == "mixed":
        return MixedFamilyPolicy()
    if policy_kind == "casual":
        return CasualPolicy()
    if policy_kind == "random":
        return RandomLegalPolicy(seed=seed)
    if policy_kind == "ismcts":
        return DeepISMCTSPlanner(seed=seed + 9001)
    raise ValueError(f"Unknown policy kind: {policy_kind}")


def _layout_toughness_score_from_state(st: Any) -> float:
    """Deterministic board-layout toughness score (higher = harder spatial spread) for seed-fairness quartiles."""
    z_slots = st.layout.zone_slots
    spread = 0.0
    for z in range(4):
        slots = z_slots[z]
        n_s = len(slots)
        if n_s >= 2:
            d_sum = sum(MANHATTAN_DIST[a][b] for i, a in enumerate(slots) for b in slots[i + 1 :])
            spread += d_sum / (n_s * (n_s - 1) / 2)
    corner_dist = sum(
        min(MANHATTAN_DIST[st.helper_pos[h]][s] for s in z_slots[h % 4])
        for h in range(4)
    )
    return spread + 0.25 * corner_dist


def _worker_run_batch(args: tuple[dict[str, Any], DifficultyId, str, list[int]]) -> list[dict[str, Any]]:
    rs_dict, diff, policy_kind, seeds = args
    rs = RuleSet.from_dict(rs_dict)
    out: list[dict[str, Any]] = []
    shared_pol = None if policy_kind in ("random", "ismcts") else _make_policy(policy_kind, 0)
    for seed in seeds:
        pol = shared_pol if shared_pol is not None else _make_policy(policy_kind, seed)
        st = create_initial_game_state(diff, seed=seed, ruleset=rs)
        lscore = _layout_toughness_score_from_state(st)
        _, tel = simulate_game(st, pol)
        d = asdict(tel)
        d["layout_score"] = lscore
        out.append(d)
    return out


def run_parallel_eval(
    ruleset: RuleSet,
    difficulty: DifficultyId,
    policy_kind: str,
    seeds: list[int],
    workers: int = 4,
) -> list[dict[str, Any]]:
    rs_dict = ruleset.to_dict()
    if workers <= 1 or len(seeds) <= 2:
        return _worker_run_batch((rs_dict, difficulty, policy_kind, seeds))

    n_workers = min(workers, len(seeds))
    # Interleave seeds across chunks for balanced load (esp. for ISMCTS)
    chunks = [seeds[i::n_workers] for i in range(n_workers)]
    tasks = [(rs_dict, difficulty, policy_kind, ch) for ch in chunks if ch]
    with mp.Pool(processes=len(tasks)) as pool:
        parts = pool.map(_worker_run_batch, tasks)
    rows = [row for part in parts for row in part]
    rows.sort(key=lambda r: r["seed"])
    return rows


# ---------------------------------------------------------------------------
# Scorecard Aggregation
# ---------------------------------------------------------------------------


def aggregate_telemetry(rows: list[dict[str, Any]]) -> dict[str, Any]:
    n = len(rows)
    if n == 0:
        return {"games": 0}

    wins = [r for r in rows if r["won"]]
    losses = [r for r in rows if not r["won"]]
    n_wins = len(wins)
    n_losses = len(losses)

    nail_biters = sum(
        1
        for r in rows
        if (r["won"] and r["clock_remaining"] <= 1 and r["clock_shields_left"] == 0)
        or (not r["won"] and r["missions_left"] <= 2)
    )
    early_wipes = sum(1 for r in losses if r["rounds_played"] <= 3)
    hopeless_losses = sum(1 for r in losses if r["missions_left"] >= 4)
    blowout_wins = sum(
        1
        for r in wins
        if (r["clock_remaining"] - 1 + r["clock_shields_left"]) >= 2
    )

    loss_causes = dict(Counter(r["loss_category"] for r in losses))

    # Seed fairness: sort by layout_score into quartiles Q1 (easiest) .. Q4 (hardest)
    by_layout = sorted(rows, key=lambda r: (r.get("layout_score", 0.0), r["seed"]))
    q_size = max(1, n // 4)
    q_wrs: list[float] = []
    for qi in range(4):
        lo = qi * q_size
        hi = n if qi == 3 else min(n, (qi + 1) * q_size)
        bucket = by_layout[lo:hi]
        if bucket:
            q_wrs.append(sum(1 for r in bucket if r["won"]) / len(bucket))
    quartile_spread = (max(q_wrs) - min(q_wrs)) if q_wrs else 0.0

    def _avg(key: str, subset: list[dict[str, Any]] | None = None) -> float:
        src = rows if subset is None else subset
        return (sum(r[key] for r in src) / len(src)) if src else 0.0

    return {
        "games": n,
        "wins": n_wins,
        "losses": n_losses,
        "win_rate": round(n_wins / n, 4),
        "nail_biter_rate": round(nail_biters / n, 4),
        "early_wipe_rate": round(early_wipes / n, 4),
        "hopeless_loss_rate": round(hopeless_losses / n, 4),
        "blowout_win_rate": round(blowout_wins / n, 4),
        "avg_rounds": round(_avg("rounds_played"), 2),
        "avg_turns": round(_avg("total_turns"), 2),
        "avg_missions_done": round(_avg("missions_done"), 2),
        "avg_missions_left_on_loss": round(_avg("missions_left", losses), 2),
        "avg_spare_rounds_on_win": round(
            sum(r["clock_remaining"] - 1 + r["clock_shields_left"] for r in wins) / n_wins
            if n_wins
            else 0.0,
            2,
        ),
        "avg_reshuffles": round(_avg("reshuffles"), 2),
        "loss_causes": loss_causes,
        "helper_equity": {
            "abba_solo_cleanups_per_game": round(_avg("abba_solo_cleanups"), 2),
            "abba_clutter_guards_per_game": round(_avg("abba_clutter_guards"), 2),
            "nael_learning_towers_per_game": round(_avg("nael_learning_towers"), 2),
            "mommy_free_errands_per_game": round(_avg("mommy_free_errands"), 2),
            "mommy_cluttered_errands_per_game": round(_avg("mommy_cluttered_errands"), 2),
            "mekimi_turbo_crawls_per_game": round(_avg("mekimi_turbo_crawls"), 2),
        },
        "tool_usage": {
            "ice_coffee_per_game": round(_avg("ice_coffee_uses"), 2),
            "snack_summons_per_game": round(_avg("snack_summons_uses"), 2),
            "aviel_per_game": round(_avg("aviel_uses"), 2),
        },
        "seed_fairness": {
            "quartile_wrs": [round(x, 4) for x in q_wrs],
            "quartile_wr_spread": round(quartile_spread, 4),
        },
    }


def _resolve_ruleset(args: argparse.Namespace, difficulty: DifficultyId) -> RuleSet:
    if getattr(args, "ruleset_json", None):
        raw = json.loads(args.ruleset_json)
        raw["difficulty"] = difficulty
        return RuleSet.from_dict(raw)
    if getattr(args, "ruleset_file", None):
        with open(args.ruleset_file, "r", encoding="utf-8") as f:
            raw = json.load(f)
        # Support either a single RuleSet dict or a {"BEGINNER": ..., "STANDARD": ..., "HARD": ...} map
        if difficulty in raw and isinstance(raw[difficulty], dict):
            return RuleSet.from_dict(raw[difficulty])
        raw["difficulty"] = difficulty
        return RuleSet.from_dict(raw)
    return get_ruleset(args.ruleset, difficulty)


# ---------------------------------------------------------------------------
# Subcommand 1: benchmark
# ---------------------------------------------------------------------------


def cmd_benchmark(args: argparse.Namespace) -> int:
    diff: DifficultyId = args.difficulty
    rs = _resolve_ruleset(args, diff)
    seeds = list(range(1, args.seeds + 1))
    workers = args.workers or (os.cpu_count() or 4)

    t0 = time.perf_counter()
    rows = run_parallel_eval(rs, diff, "smart", seeds, workers=workers)
    elapsed = time.perf_counter() - t0
    gps = len(seeds) / max(elapsed, 1e-9)
    agg = aggregate_telemetry(rows)

    print(
        f"Benchmark [{rs.name} | {diff} | {len(seeds)} seeds | {workers} cores]:\n"
        f"  Elapsed:    {elapsed:.2f}s\n"
        f"  Speed:      {gps:.1f} games/sec (SLA >= {args.min_gps:.1f} games/sec)\n"
        f"  Smart WR:   {agg['win_rate']*100:.1f}% ({agg['wins']}/{agg['games']})\n"
        f"  Avg turns:  {agg['avg_turns']:.1f} | Nail-biter: {agg['nail_biter_rate']*100:.1f}% | Early wipe: {agg['early_wipe_rate']*100:.1f}%"
    )
    if args.out:
        out_p = Path(args.out)
        out_p.parent.mkdir(parents=True, exist_ok=True)
        with open(out_p, "w", encoding="utf-8") as f:
            json.dump(
                {
                    "ruleset": rs.name,
                    "difficulty": diff,
                    "seeds": len(seeds),
                    "workers": workers,
                    "elapsed_sec": round(elapsed, 3),
                    "games_per_sec": round(gps, 2),
                    "min_gps": args.min_gps,
                    "passed_sla": gps >= args.min_gps,
                    "summary": agg,
                },
                f,
                indent=2,
            )
    if gps < args.min_gps:
        print(f"FAILED Speed SLA: {gps:.1f} < {args.min_gps:.1f} games/sec", file=sys.stderr)
        return 1
    print("PASSED Speed SLA!")
    return 0


# ---------------------------------------------------------------------------
# Subcommand 2: sweep
# ---------------------------------------------------------------------------


def cmd_sweep(args: argparse.Namespace) -> int:
    diffs: list[DifficultyId] = [d.strip().upper() for d in args.difficulties.split(",")]  # type: ignore[misc]
    policies = ["smart", "mixed", "casual"]
    if args.include_random:
        policies.append("random")
    seeds = list(range(1, args.seeds + 1))
    workers = args.workers or (os.cpu_count() or 4)

    t0 = time.perf_counter()
    results: dict[str, Any] = {
        "ruleset_name": args.ruleset,
        "seeds": len(seeds),
        "workers": workers,
        "difficulties": {},
    }

    md_lines = [
        f"### Sweep Scorecard: `{args.ruleset}` ({len(seeds)} seeds/tier, {workers} cores)",
        "",
        "| Mode | Smart WR | Mixed WR | Casual WR | Skill Gap | Nail-Biter (Smart) | Early Wipe | Hopeless Loss | Blowout Win | Nael LT/g |",
        "| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |",
    ]

    for diff in diffs:
        rs = _resolve_ruleset(args, diff)
        diff_block: dict[str, Any] = {
            "ruleset": rs.to_dict(),
            "policies": {},
        }
        for pol in policies:
            rows = run_parallel_eval(rs, diff, pol, seeds, workers=workers)
            diff_block["policies"][pol] = aggregate_telemetry(rows)

        s_agg = diff_block["policies"]["smart"]
        m_agg = diff_block["policies"]["mixed"]
        c_agg = diff_block["policies"]["casual"]
        skill_gap = round(s_agg["win_rate"] - c_agg["win_rate"], 4)
        diff_block["skill_gap"] = skill_gap
        results["difficulties"][diff] = diff_block

        md_lines.append(
            f"| **{diff}** | {s_agg['win_rate']*100:.1f}% | {m_agg['win_rate']*100:.1f}% | "
            f"{c_agg['win_rate']*100:.1f}% | +{skill_gap*100:.1f}pp | "
            f"{s_agg['nail_biter_rate']*100:.1f}% | {s_agg['early_wipe_rate']*100:.1f}% | "
            f"{s_agg['hopeless_loss_rate']*100:.1f}% | {s_agg['blowout_win_rate']*100:.1f}% | "
            f"{s_agg['helper_equity']['nael_learning_towers_per_game']:.2f} |"
        )

    results["elapsed_sec"] = round(time.perf_counter() - t0, 2)
    print("\n".join(md_lines))
    print(f"\nCompleted in {results['elapsed_sec']:.2f}s.")

    if args.out:
        out_p = Path(args.out)
        out_p.parent.mkdir(parents=True, exist_ok=True)
        with open(out_p, "w", encoding="utf-8") as f:
            json.dump(results, f, indent=2)
        print(f"Saved scorecard JSON to {out_p}")
    return 0


# ---------------------------------------------------------------------------
# Subcommand 3: align (LLM transcripts + DeepISMCTSPlanner vs SmartCoopPlanner)
# ---------------------------------------------------------------------------


def cmd_align(args: argparse.Namespace) -> int:
    workers = args.workers or (os.cpu_count() or 4)
    report: dict[str, Any] = {
        "ruleset": args.ruleset,
        "transcript_comparisons": [],
        "divergences_llm_beat_smart": [],
        "ismcts_audit": None,
    }

    # 1. Head-to-head comparison against LLM transcripts
    if args.transcripts:
        tdir = Path(args.transcripts)
        files = sorted(tdir.glob("*.json")) if tdir.exists() else []
        for fp in files:
            try:
                with open(fp, "r", encoding="utf-8") as f:
                    tr = json.load(f)
            except Exception:
                continue
            rname = tr.get("ruleset_name")
            if args.ruleset != "all" and rname != args.ruleset:
                continue
            diff: DifficultyId = tr["difficulty"]
            seed = int(tr["seed"])
            rs = RuleSet.from_dict(tr["ruleset"]) if "ruleset" in tr else get_ruleset(rname, diff)
            st = create_initial_game_state(diff, seed=seed, ruleset=rs)
            _, smart_tel = simulate_game(st, SmartCoopPlanner())

            llm_out = tr.get("outcome", {})
            llm_won = bool(llm_out.get("won", llm_out.get("phase") == "WON"))
            llm_rounds = int(llm_out.get("round", 0))
            llm_done = int(llm_out.get("missions_done", 0))
            player = tr.get("debrief", {}).get("player", fp.stem)

            llm_beat = (llm_won and not smart_tel.won) or (
                llm_won and smart_tel.won and llm_rounds < smart_tel.rounds_played
            )
            entry = {
                "file": str(fp),
                "player": player,
                "difficulty": diff,
                "seed": seed,
                "llm_won": llm_won,
                "llm_rounds": llm_rounds,
                "llm_missions_done": llm_done,
                "smart_won": smart_tel.won,
                "smart_rounds": smart_tel.rounds_played,
                "smart_missions_done": smart_tel.missions_done,
                "llm_outperformed_smart": llm_beat,
            }
            report["transcript_comparisons"].append(entry)
            if llm_beat:
                report["divergences_llm_beat_smart"].append(entry)

        print(f"Transcript Alignment ({len(report['transcript_comparisons'])} shared-seed games):")
        for e in report["transcript_comparisons"]:
            flag = " <-- LLM OUTPERFORMED!" if e["llm_outperformed_smart"] else ""
            print(
                f"  {e['difficulty']:8s} s{e['seed']:<4d} ({e['player']}): "
                f"LLM={'WIN' if e['llm_won'] else 'LOSS'}(R{e['llm_rounds']}, {e['llm_missions_done']}m) vs "
                f"Smart={'WIN' if e['smart_won'] else 'LOSS'}(R{e['smart_rounds']}, {e['smart_missions_done']}m){flag}"
            )

    # 2. Paired DeepISMCTSPlanner vs SmartCoopPlanner audit
    if args.include_ismcts:
        diff: DifficultyId = args.difficulty
        rs = _resolve_ruleset(args, diff)
        seeds = list(range(1, args.ismcts_seeds + 1))
        t0 = time.perf_counter()
        smart_rows = run_parallel_eval(rs, diff, "smart", seeds, workers=workers)
        ismcts_rows = run_parallel_eval(rs, diff, "ismcts", seeds, workers=workers)
        elapsed = time.perf_counter() - t0

        s_agg = aggregate_telemetry(smart_rows)
        i_agg = aggregate_telemetry(ismcts_rows)
        gap_pp = round(abs(i_agg["win_rate"] - s_agg["win_rate"]) * 100.0, 2)
        disagreements = [
            {
                "seed": sr["seed"],
                "smart_won": sr["won"],
                "ismcts_won": ir["won"],
                "smart_rounds": sr["rounds_played"],
                "ismcts_rounds": ir["rounds_played"],
            }
            for sr, ir in zip(smart_rows, ismcts_rows)
            if sr["won"] != ir["won"]
        ]
        report["ismcts_audit"] = {
            "difficulty": diff,
            "seeds": len(seeds),
            "elapsed_sec": round(elapsed, 2),
            "smart_wr": s_agg["win_rate"],
            "ismcts_wr": i_agg["win_rate"],
            "gap_pp": gap_pp,
            "within_6pp": gap_pp <= 6.0,
            "smart_summary": s_agg,
            "ismcts_summary": i_agg,
            "disagreements": disagreements,
        }
        print(
            f"\nDeepISMCTS Alignment [{rs.name} | {diff} | {len(seeds)} seeds | {elapsed:.1f}s]:\n"
            f"  SmartCoopPlanner WR:  {s_agg['win_rate']*100:.1f}% ({s_agg['wins']}/{len(seeds)})\n"
            f"  DeepISMCTSPlanner WR: {i_agg['win_rate']*100:.1f}% ({i_agg['wins']}/{len(seeds)})\n"
            f"  Absolute Gap:         {gap_pp:.2f}pp ({'ALIGNED <=6pp' if gap_pp <= 6.0 else 'GAP >6pp!'})"
        )

    if args.out:
        out_p = Path(args.out)
        out_p.parent.mkdir(parents=True, exist_ok=True)
        with open(out_p, "w", encoding="utf-8") as f:
            json.dump(report, f, indent=2)
        print(f"Saved alignment report to {out_p}")
    return 0


# ---------------------------------------------------------------------------
# Subcommand 4: ablate (Leave-One-Out Rule Ablations)
# ---------------------------------------------------------------------------

_ABLATABLE_CORE_DEFAULTS: dict[str, Any] = {
    "zone_blocked_lockout": False,
    "max_blocked_meltdown": None,
    "zone_overflow_rule": "NONE",
    "clean_house_to_win": "NONE",
    "errand_carry_limit": None,
    "event_draw_on_clock_remaining": None,
    "extra_event_on_mekimi_turn": False,
    "end_of_round_blocked_tax_threshold": None,
    "reshuffle_penalty": "NONE",
    "telegraphed_next_event": False,
    "priority_leftmost_mission": "NONE",
    "blocked_stops_movement": False,
    "refill_timing": "IMMEDIATE",
    "toolbox_cap": None,
    "helpers_start_together_slot": None,
    "starting_blocked_slots": (),
    "setup_slowdown_flips": 0,
    "max_aviel_in_play": 3,
}


def cmd_ablate(args: argparse.Namespace) -> int:
    diff: DifficultyId = args.difficulty
    rs = _resolve_ruleset(args, diff)
    seeds = list(range(1, args.seeds + 1))
    workers = args.workers or (os.cpu_count() or 4)

    t0 = time.perf_counter()
    base_smart = aggregate_telemetry(run_parallel_eval(rs, diff, "smart", seeds, workers=workers))
    base_mixed = aggregate_telemetry(run_parallel_eval(rs, diff, "mixed", seeds, workers=workers))
    base_casual = aggregate_telemetry(run_parallel_eval(rs, diff, "casual", seeds, workers=workers))

    active_fields = [
        (field, getattr(rs, field), default_val)
        for field, default_val in _ABLATABLE_CORE_DEFAULTS.items()
        if getattr(rs, field) != default_val
    ]

    ablations: list[dict[str, Any]] = []
    print(f"### Leave-One-Out Ablation: `{rs.name}` ({diff}, {len(seeds)} seeds)")
    print(
        f"Full Bundle -> Smart: {base_smart['win_rate']*100:.1f}% | Mixed: {base_mixed['win_rate']*100:.1f}% | "
        f"Casual: {base_casual['win_rate']*100:.1f}% | Nail-Biter: {base_smart['nail_biter_rate']*100:.1f}% | "
        f"Early Wipe: {base_smart['early_wipe_rate']*100:.1f}%\n"
    )
    print("| Dropped Rule | Value -> Default | Smart WR (Δ) | Mixed WR (Δ) | Nail-Biter (Δ) | Early Wipe (Δ) | Low-Impact? |")
    print("| :--- | :--- | :---: | :---: | :---: | :---: | :---: |")

    for field, cur_val, def_val in active_fields:
        dropped_rs = rs.with_overrides(**{field: def_val})
        s_agg = aggregate_telemetry(run_parallel_eval(dropped_rs, diff, "smart", seeds, workers=workers))
        m_agg = aggregate_telemetry(run_parallel_eval(dropped_rs, diff, "mixed", seeds, workers=workers))
        d_smart = (s_agg["win_rate"] - base_smart["win_rate"]) * 100.0
        d_mixed = (m_agg["win_rate"] - base_mixed["win_rate"]) * 100.0
        d_nb = (s_agg["nail_biter_rate"] - base_smart["nail_biter_rate"]) * 100.0
        d_ew = (s_agg["early_wipe_rate"] - base_smart["early_wipe_rate"]) * 100.0
        low_impact = max(abs(d_smart), abs(d_mixed), abs(d_nb)) < 2.0

        ablations.append(
            {
                "dropped_field": field,
                "original_value": cur_val if not isinstance(cur_val, tuple) else list(cur_val),
                "default_value": def_val if not isinstance(def_val, tuple) else list(def_val),
                "smart": s_agg,
                "mixed": m_agg,
                "delta_smart_wr_pp": round(d_smart, 2),
                "delta_mixed_wr_pp": round(d_mixed, 2),
                "delta_nail_biter_pp": round(d_nb, 2),
                "delta_early_wipe_pp": round(d_ew, 2),
                "low_impact_cut_candidate": low_impact,
            }
        )
        print(
            f"| `{field}` | `{cur_val}` → `{def_val}` | "
            f"{s_agg['win_rate']*100:.1f}% ({d_smart:+.1f}pp) | "
            f"{m_agg['win_rate']*100:.1f}% ({d_mixed:+.1f}pp) | "
            f"{s_agg['nail_biter_rate']*100:.1f}% ({d_nb:+.1f}pp) | "
            f"{s_agg['early_wipe_rate']*100:.1f}% ({d_ew:+.1f}pp) | "
            f"{'YES (cut?)' if low_impact else 'no'} |"
        )

    out_obj = {
        "ruleset_name": rs.name,
        "difficulty": diff,
        "seeds": len(seeds),
        "elapsed_sec": round(time.perf_counter() - t0, 2),
        "baseline": {
            "smart": base_smart,
            "mixed": base_mixed,
            "casual": base_casual,
        },
        "ablations": ablations,
    }
    if args.out:
        out_p = Path(args.out)
        out_p.parent.mkdir(parents=True, exist_ok=True)
        with open(out_p, "w", encoding="utf-8") as f:
            json.dump(out_obj, f, indent=2)
        print(f"\nSaved ablation report to {out_p}")
    return 0


# ---------------------------------------------------------------------------
# Subcommand 5: transcript (Human-Readable Play-by-Play for Josh!)
# ---------------------------------------------------------------------------


def generate_smart_transcript(ruleset: RuleSet, difficulty: DifficultyId, seed: int) -> str:
    """Run SmartCoopPlanner and produce a crisp play-by-play Markdown transcript."""
    planner = SmartCoopPlanner()
    st = create_initial_game_state(difficulty, seed=seed, ruleset=ruleset, track_log=True)

    lines: list[str] = [
        f"# SmartCoopPlanner Play-by-Play Transcript",
        f"- **Ruleset:** `{ruleset.name}` | **Difficulty:** `{difficulty}` | **Seed:** `{seed}`",
        "",
    ]

    guard = 0
    while st.phase not in ("WON", "LOST") and guard < 250:
        guard += 1
        if st.phase == "TURN":
            obs = to_observable(st)
            scored = planner.choose_scored_plan(obs)
            chosen_str = format_plan(obs, scored.steps)
            runner_str = (
                f"{format_plan(obs, scored.runner_up_steps)} ({scored.runner_up_win_prob*100:.1f}%)"
                if scored.runner_up_steps is not None and scored.runner_up_win_prob is not None
                else "none"
            )
            lines.append(
                f"## Round {obs.round_num} · Turn {obs.turn_in_round}/4 — {HELPER_NAMES[obs.active_helper]} "
                f"(Total Turn #{obs.total_turns}, AP={obs.actions_remaining})"
            )
            lines.append("```text")
            lines.append(render_observable(obs))
            lines.append("```")
            lines.append(
                f"- **Chosen Plan:** `{chosen_str}` — **Est. Win Prob:** `{scored.win_prob*100:.1f}%` "
                f"*(evaluated {scored.num_candidates} unique end-of-turn states)*"
            )
            lines.append(f"- **Runner-Up:** `{runner_str}`")

            # Execute receding-horizon
            exec_notes: list[str] = []
            for idx, step in enumerate(scored.steps):
                if st.phase != "TURN":
                    break
                prev_deck = len(st.chore_deck)
                st = apply_plan_step(st, step)
                if st.last_action_note:
                    exec_notes.append(st.last_action_note)
                if st.phase in ("WON", "LOST", "EVENT_READY"):
                    break
                if len(st.chore_deck) < prev_deck and idx + 1 < len(scored.steps):
                    exec_notes.append("(Mid-turn IMMEDIATE refill revealed — re-planning remaining actions!)")
                    break
            if exec_notes:
                lines.append("- **Executed:** " + " → ".join(exec_notes))
            lines.append("")

        elif st.phase == "EVENT_READY":
            st = apply_event_flip(st)
            if st.last_event is not None:
                cards = (
                    ", ".join(_format_event_card_public(c) for c in st.last_event.drawn_cards)
                    if st.last_event.drawn_cards
                    else "(none)"
                )
                reshuf = " **[RESHUFFLED DISCARD]**" if st.last_event.reshuffled_discard else ""
                notes = " | ".join(n.text for n in st.last_event.notes)
                lines.append(f"> **Event{reshuf}:** {cards} — {notes}")
                lines.append("")
        elif st.phase == "EVENT_RESOLVED":
            was_eor = st.turn_in_round == 4
            st = apply_advance_turn(st)
            if was_eor:
                eor_txt = st.loss_reason if st.phase == "LOST" else (st.last_action_note or "Next round.")
                lines.append(f"> **End of Round:** {eor_txt}")
                lines.append("")

    # Final summary banner
    missions_left = len(st.chore_row) + len(st.chore_deck) + sum(len(c) for c in st.carried_errands)
    lines.append("---")
    if st.phase == "WON":
        spare = (st.clock_remaining - 1) + len(st.clock_shields)
        lines.append(
            f"### Outcome: **VICTORY (Shabbat Shalom!)** in Round {st.round_num} "
            f"({st.total_turns} turns, {st.clock_remaining} Clock left, {len(st.clock_shields)} Aviel shields left, {spare} spare rounds)"
        )
    else:
        lines.append(
            f"### Outcome: **DEFEAT** in Round {st.round_num} ({st.total_turns} turns, "
            f"{len(st.done_chores)}/{ruleset.total_chores} Missions done, {missions_left} left) — {st.loss_reason}"
        )
    return "\n".join(lines) + "\n"


def cmd_transcript(args: argparse.Namespace) -> int:
    diff: DifficultyId = args.difficulty
    rs = _resolve_ruleset(args, diff)
    md = generate_smart_transcript(rs, diff, args.seed)
    if args.out:
        out_p = Path(args.out)
        out_p.parent.mkdir(parents=True, exist_ok=True)
        out_p.write_text(md, encoding="utf-8")
        print(f"Wrote play-by-play transcript ({len(md.splitlines())} lines) to {out_p}")
    else:
        print(md)
    return 0


# ---------------------------------------------------------------------------
# CLI Argument Parser
# ---------------------------------------------------------------------------


def _add_ruleset_args(p: argparse.ArgumentParser) -> None:
    p.add_argument("--ruleset", default="v3_official", help="Registered ruleset name")
    p.add_argument("--ruleset-json", default=None, help="Inline RuleSet JSON override")
    p.add_argument("--ruleset-file", default=None, help="Path to RuleSet JSON override")


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Preparing for Shabbat Telemetry & Evaluation Runner")
    sub = parser.add_subparsers(dest="subcmd", required=True)

    p_b = sub.add_parser("benchmark", help="Speed & WR benchmark for SmartCoopPlanner")
    _add_ruleset_args(p_b)
    p_b.add_argument("--difficulty", default="STANDARD", choices=["BEGINNER", "STANDARD", "HARD"])
    p_b.add_argument("--seeds", type=int, default=200)
    p_b.add_argument("--min-gps", type=float, default=50.0)
    p_b.add_argument("--workers", type=int, default=0)
    p_b.add_argument("--out", default=None)
    p_b.set_defaults(func=cmd_benchmark)

    p_s = sub.add_parser("sweep", help="Multi-difficulty scorecard across Smart/Mixed/Casual")
    _add_ruleset_args(p_s)
    p_s.add_argument("--difficulties", default="BEGINNER,STANDARD,HARD")
    p_s.add_argument("--seeds", type=int, default=300)
    p_s.add_argument("--include-random", action="store_true")
    p_s.add_argument("--workers", type=int, default=0)
    p_s.add_argument("--out", default=None)
    p_s.set_defaults(func=cmd_sweep)

    p_a = sub.add_parser("align", help="Align SmartCoopPlanner vs LLM transcripts and DeepISMCTSPlanner")
    _add_ruleset_args(p_a)
    p_a.add_argument("--transcripts", default=None, help="Directory of play_cli.py debrief JSONs")
    p_a.add_argument("--include-ismcts", action="store_true")
    p_a.add_argument("--ismcts-seeds", type=int, default=50)
    p_a.add_argument("--difficulty", default="STANDARD", choices=["BEGINNER", "STANDARD", "HARD"])
    p_a.add_argument("--workers", type=int, default=0)
    p_a.add_argument("--out", default=None)
    p_a.set_defaults(func=cmd_align)

    p_ab = sub.add_parser("ablate", help="Leave-one-out rule ablation runner")
    _add_ruleset_args(p_ab)
    p_ab.add_argument("--difficulty", default="STANDARD", choices=["BEGINNER", "STANDARD", "HARD"])
    p_ab.add_argument("--seeds", type=int, default=500)
    p_ab.add_argument("--workers", type=int, default=0)
    p_ab.add_argument("--out", default=None)
    p_ab.set_defaults(func=cmd_ablate)

    p_t = sub.add_parser("transcript", help="Render human-readable play-by-play transcript")
    _add_ruleset_args(p_t)
    p_t.add_argument("--difficulty", default="STANDARD", choices=["BEGINNER", "STANDARD", "HARD"])
    p_t.add_argument("--seed", type=int, default=101)
    p_t.add_argument("--out", default=None)
    p_t.set_defaults(func=cmd_transcript)

    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    return int(args.func(args))


if __name__ == "__main__":
    sys.exit(main())
