"""Ring 1 Layer 2 tests: analytical known-answer tests for scripts/scorecard.py.

Pure Python 3.12 stdlib unittest suite (zero external dependencies).

Expected public interface of scripts/scorecard.py:
  - compute_ece_brier(v_series_list, outcomes, n_bins=10) -> tuple[float, float]
  - oof_platt_scale(v_series_list, outcomes, n_folds=5) -> list[list[float]]
  - compute_drama_metrics(v_series_list, outcomes, is_1v3=False) -> dict
      keys: susp, surp, comeback, zombie, lead_chg, ambush
  - compute_step_trace_metrics(step_traces) -> dict
      keys: dilemma, triv, lookahead_q, b_eff, cushion
  - build_scorecard(candidate_id, mode, evals, ruleset_config=None, seed_range=None) -> dict
      Co-op evals keys:  {"random", "child", "mix", "master", "oracle"}
      1v3 evals keys:    {"master_master", "child_child", "child_master", "master_child", "mix_master"}
  - rank_candidates(scorecards) -> list[dict]
  - paired_mcnemar_test(wins_a, wins_b) -> dict
      keys: n10, n01, diff, p_value, chi2_cc
  - paired_bootstrap_ci(vals_a, vals_b, n_boot=2000, alpha=0.05, seed=42) -> tuple[float, float, float]
  - validate_scorecard_row(row) -> None   (raises ValueError on violation)
  - estimate_tokens(row) -> int
"""

from __future__ import annotations

import math
import sys
import unittest
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
SCRIPTS_DIR = REPO_ROOT / "scripts"
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

from scorecard import (  # noqa: E402
    build_scorecard,
    compute_drama_metrics,
    compute_ece_brier,
    compute_step_trace_metrics,
    estimate_tokens,
    holm_bonferroni,
    main as scorecard_main,
    oof_platt_scale,
    paired_bootstrap_ci,
    paired_mcnemar_test,
    rank_candidates,
    validate_scorecard_row,
)

# Standard 7-tuple: [q_best, q_2nd, q_top50, q_cas, n_legal, h_pi, n_cushion]
HEALTHY_STEP_TUPLE = [0.75, 0.72, 0.67, 0.68, 4, math.log(2.6), 2]


def _coop_ruleset_cfg(
    *,
    name: str = "synth_coop",
    difficulty: str = "STANDARD",
    total_chores: int = 15,
    clock_length: int = 6,
    max_blocked_meltdown: int | None = 5,
    zone_blocked_lockout: bool = False,
) -> dict[str, Any]:
    return {
        "name": name,
        "difficulty": difficulty,
        "total_chores": total_chores,
        "chore_row_target": 4,
        "refill_timing": "IMMEDIATE",
        "clock_length": clock_length,
        "starting_clutter_slots": [1, 7],
        "starting_blocked_slots": [],
        "setup_slowdown_flips": 0,
        "starting_toolbox_count": 2,
        "event_deck_tool_count": 4,
        "max_aviel_in_play": 3,
        "toolbox_cap": None,
        "box_time_flies": False,
        "helpers_start_together_slot": None,
        "zone_blocked_lockout": zone_blocked_lockout,
        "max_blocked_meltdown": max_blocked_meltdown,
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
        "balagan_spillover": False,
        "one_more_thing": False,
        "baton_pass": False,
        "rush_hour_surge": False,
        "double_or_nothing": False,
    }


def _grem_cfg(*, total_chores: int = 10, clock_len: int = 6, balagan_limit: int = 5) -> dict[str, Any]:
    return {
        "total_chores": total_chores,
        "rhythm": "end3",
        "balagan_limit": balagan_limit,
        "clock_len": clock_len,
        "start_tools": 2,
        "grem_plays": 3,
        "tool_on_team_chore": True,
        "box_aviel": True,
        "allow_lure": False,
    }


def _calibrated_vr_series(wins_mask: list[bool], rounds_list: list[int]) -> list[list[float]]:
    n = len(wins_mask)
    if n == 0:
        return []
    win_indices = [i for i, w in enumerate(wins_mask) if w]
    loss_indices = [i for i, w in enumerate(wins_mask) if not w]
    w_cnt = len(win_indices)
    l_cnt = len(loss_indices)
    p = w_cnt / n
    if min(w_cnt, l_cnt) < 2:
        v_const = round(min(0.90, max(0.10, p)), 4)
        return [[v_const] * r for r in rounds_list]

    # Exact calibrated buckets:
    # - Mid-game (r = 1..R-2): moderately sharp, capped to [0.06, 0.94] so pre-final zombie == 0.
    # - Final round (r = R-1): sharply calibrated so AUROC_late >= 0.85, BSS >= 0.30, Platt a ~ 1.0.
    def _assign_bucket(target_w_hi_frac: float, target_l_hi_frac: float, clamp_lo: float, clamp_hi: float) -> dict[int, float]:
        w_hi = max(1, min(w_cnt, int(round(w_cnt * target_w_hi_frac))))
        l_hi = max(0, min(l_cnt - 1, int(round(l_cnt * target_l_hi_frac))))
        w_lo = w_cnt - w_hi
        l_lo = l_cnt - l_hi
        v_hi_raw = w_hi / (w_hi + l_hi) if (w_hi + l_hi) > 0 else 0.90
        v_lo_raw = w_lo / (w_lo + l_lo) if (w_lo + l_lo) > 0 else 0.10
        v_hi = round(min(clamp_hi, max(clamp_lo, v_hi_raw)), 4)
        v_lo = round(min(clamp_hi, max(clamp_lo, v_lo_raw)), 4)
        amap: dict[int, float] = {}
        for rank, idx in enumerate(win_indices):
            amap[idx] = v_hi if rank < w_hi else v_lo
        for rank, idx in enumerate(loss_indices):
            amap[idx] = v_hi if rank < l_hi else v_lo
        return amap

    v0 = round(min(0.94, max(0.06, p)), 4)
    mid_map = _assign_bucket(0.88, 0.20, 0.06, 0.94)
    end_map = _assign_bucket(0.95, 0.08, 0.06, 0.96)

    out: list[list[float]] = []
    for i, r in enumerate(rounds_list):
        if r <= 0:
            out.append([])
        elif r == 1:
            out.append([end_map[i]])
        elif r == 2:
            out.append([v0, end_map[i]])
        else:
            out.append([v0] + [mid_map[i]] * (r - 2) + [end_map[i]])
    return out


def _make_coop_eval(
    wins_mask: list[bool],
    *,
    policy: str = "master",
    difficulty: str = "STANDARD",
    rs_cfg: dict[str, Any] | None = None,
    seed_start: int = 3001,
    v_r_fn: Any = None,
    step_traces_fn: Any = None,
    loss_cat_fn: Any = None,
    rounds_fn: Any = None,
    layout_fn: Any = None,
    helpers_fn: Any = None,
    tools_fn: Any = None,
    clock_rem_on_win: int = 1,
    missions_left_on_loss: int = 1,
    with_trace: bool = False,
) -> dict[str, Any]:
    cfg = rs_cfg if rs_cfg is not None else _coop_ruleset_cfg(difficulty=difficulty)
    rounds_list = [int(rounds_fn(i, won)) if rounds_fn else 6 for i, won in enumerate(wins_mask)]
    default_vrs = _calibrated_vr_series(wins_mask, rounds_list) if (with_trace and v_r_fn is None) else []
    rows: list[dict[str, Any]] = []
    loss_causes: dict[str, int] = {}
    for i, won in enumerate(wins_mask):
        seed = seed_start + i
        rounds = rounds_list[i]
        lc = "NONE" if won else (loss_cat_fn(i) if loss_cat_fn else "SHABBAT_CLOCK")
        if not won:
            loss_causes[lc] = loss_causes.get(lc, 0) + 1
        h_abba_s, h_abba_g, h_nael, h_mom_f, h_mom_c, h_mek = (
            helpers_fn(i, won) if helpers_fn else (1, 1, 2, 2, 0, 2)
        )
        t_ic, t_ss, t_av = tools_fn(i, won) if tools_fn else (1, 1, 1)
        m_left = 0 if won else missions_left_on_loss
        row: dict[str, Any] = {
            "seed": seed,
            "difficulty": difficulty,
            "ruleset_name": cfg["name"],
            "policy_name": policy,
            "won": bool(won),
            "phase": "WON" if won else "LOST",
            "rounds_played": rounds,
            "total_turns": rounds * 4,
            "missions_done": cfg["total_chores"] - m_left,
            "missions_total": cfg["total_chores"],
            "missions_left": m_left,
            "clock_remaining": clock_rem_on_win if won else 0,
            "clock_length": cfg["clock_length"],
            "clock_shields_left": 0,
            "loss_category": lc,
            "abba_solo_cleanups": h_abba_s,
            "abba_clutter_guards": h_abba_g,
            "nael_learning_towers": h_nael,
            "mommy_free_errands": h_mom_f,
            "mommy_cluttered_errands": h_mom_c,
            "mekimi_turbo_crawls": h_mek,
            "ice_coffee_uses": t_ic,
            "snack_summons_uses": t_ss,
            "aviel_uses": t_av,
            "reshuffles": 0,
            "layout_score": float(layout_fn(i, won)) if layout_fn else float((i % 5) * 0.25),
        }
        if with_trace or v_r_fn is not None or step_traces_fn is not None:
            vr = list(v_r_fn(i, won, rounds)) if v_r_fn else (default_vrs[i] if default_vrs else [0.80 if won else 0.20] * rounds)
            trs = list(step_traces_fn(i, won)) if step_traces_fn else [list(HEALTHY_STEP_TUPLE)]
            row["v_r"] = vr
            row["n_forced_win_steps"] = 0
            row["n_expectimax_steps"] = 0
            row["step_traces"] = trs
        rows.append(row)

    n = len(wins_mask)
    wins = sum(1 for w in wins_mask if w)
    return {
        "ruleset": cfg["name"],
        "ruleset_config": cfg,
        "difficulty": difficulty,
        "policy": policy,
        "seed_start": seed_start,
        "seed_end": seed_start + n - 1,
        "seed_wins": [1 if w else 0 for w in wins_mask],
        "elapsed_sec": 0.1,
        "scorecard": {
            "games": n,
            "wins": wins,
            "losses": n - wins,
            "win_rate": round(wins / n, 4) if n else 0.0,
            "loss_causes": loss_causes,
        },
        "rows": rows,
    }


def _make_oracle_eval(wins_mask: list[bool], *, difficulty: str = "STANDARD", seed_start: int = 3001) -> dict[str, Any]:
    n = len(wins_mask)
    solved = sum(1 for w in wins_mask if w)
    return {
        "ruleset": "synth_coop",
        "difficulty": difficulty,
        "beam1": 800,
        "beam2": 4000,
        "games": n,
        "proven_winnable": solved,
        "oracle_unsolved": n - solved,
        "winnable_rate": round(solved / n, 4) if n else 0.0,
        "elapsed_sec": 0.1,
        "rows": [
            {
                "seed": seed_start + i,
                "status": "SOLVED" if w else "UNSOLVED",
                "solved": bool(w),
                "verified": bool(w),
                "beam_used": 800,
                "win_round": 6 if w else 0,
                "win_turn": 20 if w else 0,
                "clock_remaining": 1 if w else 0,
                "shields_left": 0,
                "best_missions_done": 15 if w else 13,
                "total_missions": 15,
                "elapsed_sec": 0.01,
            }
            for i, w in enumerate(wins_mask)
        ],
    }


def _make_grem_eval(
    wins_mask: list[bool],
    *,
    team_policy: str = "az",
    grem_policy: str = "az",
    cfg: dict[str, Any] | None = None,
    seed_start: int = 3001,
    v_r_fn: Any = None,
    v_rg_fn: Any = None,
    team_traces_fn: Any = None,
    grem_traces_fn: Any = None,
    loss_cat_fn: Any = None,
    rounds_fn: Any = None,
    helpers_fn: Any = None,
    tools_fn: Any = None,
    grem_helper_fn: Any = None,
    with_trace: bool = False,
) -> dict[str, Any]:
    gcfg = cfg if cfg is not None else _grem_cfg()
    rounds_list = [int(rounds_fn(i, won)) if rounds_fn else 6 for i, won in enumerate(wins_mask)]
    default_vrs = _calibrated_vr_series(wins_mask, rounds_list) if (with_trace or v_r_fn is not None or v_rg_fn is not None) else []
    rows: list[dict[str, Any]] = []
    sub_wins = [0, 0, 0, 0]
    sub_cnts = [0, 0, 0, 0]
    l_clk = 0
    l_bal = 0
    for i, won in enumerate(wins_mask):
        gh = int(grem_helper_fn(i)) if grem_helper_fn else (i % 4)
        sub_cnts[gh] += 1
        if won:
            sub_wins[gh] += 1
        rounds = rounds_list[i]
        lc = "NONE" if won else (loss_cat_fn(i) if loss_cat_fn else ("SHABBAT_CLOCK" if i % 2 == 0 else "TOTAL_BALAGAN"))
        if lc == "SHABBAT_CLOCK":
            l_clk += 1
        elif lc == "TOTAL_BALAGAN":
            l_bal += 1
        if helpers_fn is not None:
            h_abba_s, h_abba_g, h_nael, h_mom_f, h_mom_c, h_mek = helpers_fn(i, gh, won)
        else:
            # Active team helpers always trigger >= 1 ability; Gremlin seat triggers 0
            h_abba_s = 0 if gh == 0 else 1
            h_abba_g = 0 if gh == 0 else 1
            h_nael = 0 if gh == 1 else 2
            h_mom_f = 0 if gh == 2 else 2
            h_mom_c = 0
            h_mek = 0 if gh == 3 else 2
        t_ic, t_ss, t_av = tools_fn(i, won) if tools_fn else (1, 1, 1)
        m_left = 0 if won else 1
        row: dict[str, Any] = {
            "seed": seed_start + i,
            "won": bool(won),
            "gremlin_helper": gh,
            "rounds_played": rounds,
            "missions_done": gcfg["total_chores"] - m_left,
            "missions_left": m_left,
            "blocked_end": 2 if won else 4,
            "clock_remaining": 1 if won else 0,
            "clock_shields_left": 0,
            "loss_category": lc,
            "layout_score": float((i % 5) * 0.25),
            "abba_solo_cleanups": h_abba_s,
            "abba_clutter_guards": h_abba_g,
            "nael_learning_towers": h_nael,
            "mommy_free_errands": h_mom_f,
            "mommy_cluttered_errands": h_mom_c,
            "mekimi_turbo_crawls": h_mek,
            "ice_coffee_uses": t_ic,
            "snack_summons_uses": t_ss,
            "aviel_uses": t_av,
        }
        if with_trace or v_r_fn is not None or v_rg_fn is not None:
            vr = list(v_r_fn(i, won, rounds)) if v_r_fn else default_vrs[i]
            vrg = list(v_rg_fn(i, won, rounds)) if v_rg_fn else [round(1.0 - v, 4) for v in default_vrs[i]]
            t_trs = list(team_traces_fn(i, won)) if team_traces_fn else [list(HEALTHY_STEP_TUPLE)]
            g_trs = list(grem_traces_fn(i, won)) if grem_traces_fn else [list(HEALTHY_STEP_TUPLE)]
            row["v_r"] = vr
            row["v_r_grem"] = vrg
            row["n_team_tactical_steps"] = 0
            row["n_grem_tactical_steps"] = 0
            row["team_traces"] = t_trs
            row["grem_traces"] = g_trs
        rows.append(row)

    n = len(wins_mask)
    tw = sum(1 for w in wins_mask if w)
    return {
        "engine": "gremlin_az2",
        "config": "end3_gp3_b5_c6_t2_tc1_ba1_l0",
        "config_json": gcfg,
        "team_policy": team_policy,
        "grem_policy": grem_policy,
        "team_sims": 300 if team_policy == "az" else 0,
        "grem_sims": 300 if grem_policy == "az" else 0,
        "seed_start": seed_start,
        "total_chores": gcfg["total_chores"],
        "games": n,
        "team_wins": tw,
        "gremlin_wins": n - tw,
        "team_win_rate": round(tw / n, 4) if n else 0.0,
        "gremlin_win_rate": round((n - tw) / n, 4) if n else 0.0,
        "loss_shabbat_clock": l_clk,
        "loss_total_balagan": l_bal,
        "avg_rounds": 6.0,
        "avg_missions_done": float(gcfg["total_chores"]),
        "avg_blocked_end": 2.5,
        "nail_biter_rate": 0.6,
        "early_wipe_rate": 0.0,
        "avg_spare_rounds_on_win": 1.0,
        "avg_missions_left_on_loss": 1.0,
        "seed_wins": [1 if w else 0 for w in wins_mask],
        "subset_wins": sub_wins,
        "subset_counts": sub_cnts,
        "subset_wrs": [round(sub_wins[k] / sub_cnts[k], 4) if sub_cnts[k] else 0.0 for k in range(4)],
        "helper_equity": {
            "abba_solo_cleanups_per_game": 0.75,
            "abba_clutter_guards_per_game": 0.75,
            "nael_learning_towers_per_game": 1.5,
            "mommy_free_errands_per_game": 1.5,
            "mommy_cluttered_errands_per_game": 0.0,
            "mekimi_turbo_crawls_per_game": 1.5,
        },
        "tool_usage": {
            "ice_coffee_per_game": 1.0,
            "snack_summons_per_game": 1.0,
            "aviel_per_game": 1.0,
        },
        "elapsed_sec": 0.1,
        "rows": rows,
    }


def _healthy_coop_evals(n: int = 100, *, difficulty: str = "STANDARD", master_vr_fn: Any = None, step_fn: Any = None) -> dict[str, Any]:
    rs_cfg = _coop_ruleset_cfg(difficulty=difficulty)

    def mask(wins: int) -> list[bool]:
        # Spread wins/losses evenly across indices so folds stay balanced
        out = [False] * n
        for k in range(wins):
            out[(k * n) // wins] = True
        return out

    if difficulty == "HARD":
        m_rand = mask(int(round(0.02 * n)))
        m_child = mask(int(round(0.25 * n)))
        m_mix = mask(int(round(0.45 * n)))
        m_master = mask(int(round(0.70 * n)))
        m_oracle = mask(int(round(0.95 * n)))
    else:
        m_rand = mask(int(round(0.05 * n)))
        m_child = mask(int(round(0.35 * n)))
        m_mix = mask(int(round(0.65 * n)))
        m_master = mask(int(round(0.88 * n)))
        m_oracle = mask(int(round(0.98 * n)))

    return {
        "random": _make_coop_eval(m_rand, policy="random", difficulty=difficulty, rs_cfg=rs_cfg),
        "child": _make_coop_eval(m_child, policy="casual", difficulty=difficulty, rs_cfg=rs_cfg),
        "mix": _make_coop_eval(
            m_mix,
            policy="mixed",
            difficulty=difficulty,
            rs_cfg=rs_cfg,
            loss_cat_fn=lambda i: "MELTDOWN" if i % 2 == 0 else "SHABBAT_CLOCK",
        ),
        "master": _make_coop_eval(
            m_master,
            policy="master",
            difficulty=difficulty,
            rs_cfg=rs_cfg,
            with_trace=True,
            v_r_fn=master_vr_fn,
            step_traces_fn=step_fn,
            loss_cat_fn=lambda i: "SHABBAT_CLOCK" if i % 2 == 0 else "MELTDOWN",
        ),
        "oracle": _make_oracle_eval(m_oracle, difficulty=difficulty),
    }


def _healthy_grem_evals(n: int = 100, *, mm_vr_fn: Any = None, mm_vrg_fn: Any = None) -> dict[str, Any]:
    gcfg = _grem_cfg()

    def mask(wins: int) -> list[bool]:
        if wins == n // 2:
            # Stratified across all 4 gremlin_helper seats (i % 4) so subset_gap <= 0.04 at n=100
            return [(((i // 4) + i) % 2) == 0 for i in range(n)]
        return [i < wins for i in range(n)]

    mm_mask = mask(int(round(0.50 * n)))
    cc_mask = mask(int(round(0.48 * n)))
    cm_mask = mask(int(round(0.25 * n)))
    mc_mask = mask(int(round(0.75 * n)))
    mx_mask = mask(int(round(0.42 * n)))

    return {
        "master_master": _make_grem_eval(
            mm_mask, team_policy="az", grem_policy="az", cfg=gcfg, with_trace=True,
            v_r_fn=mm_vr_fn,
            v_rg_fn=mm_vrg_fn,
        ),
        "child_child": _make_grem_eval(cc_mask, team_policy="heur", grem_policy="heur", cfg=gcfg),
        "child_master": _make_grem_eval(cm_mask, team_policy="heur", grem_policy="az", cfg=gcfg),
        "master_child": _make_grem_eval(mc_mask, team_policy="az", grem_policy="heur", cfg=gcfg),
        "mix_master": _make_grem_eval(mx_mask, team_policy="mixed", grem_policy="az", cfg=gcfg),
    }


class TestDramaAndBeliefMartingale(unittest.TestCase):
    """Analytical tests for Rubrics 5, 6, and 11 drama/comeback/zombie/lead_chg."""

    def test_always_locked_blowout_win_and_loss(self) -> None:
        m_win = compute_drama_metrics([[0.99, 0.99, 0.99, 0.99]], [1], is_1v3=False)
        self.assertAlmostEqual(m_win["zombie"], 1.0, places=9)
        self.assertAlmostEqual(m_win["comeback"], 0.0, places=9)
        self.assertAlmostEqual(m_win["susp"], 4.0 * 0.99 * 0.01, places=9)
        self.assertAlmostEqual(m_win["surp"], 0.01 / 4.0, places=9)
        self.assertIsNone(m_win["lead_chg"])

        m_loss = compute_drama_metrics([[0.02, 0.01, 0.01]], [0], is_1v3=False)
        self.assertAlmostEqual(m_loss["zombie"], 1.0, places=9)
        self.assertAlmostEqual(m_loss["comeback"], 0.0, places=9)

    def test_coop_rollercoaster_exact(self) -> None:
        vr = [0.50, 0.20, 0.80, 0.40]
        m = compute_drama_metrics([vr], [1], is_1v3=False)
        # Weighted avg with w_r = (r+1)/R => 1,2,3,4 over 10
        exp_susp = (
            1 * (4 * 0.50 * 0.50)
            + 2 * (4 * 0.20 * 0.80)
            + 3 * (4 * 0.80 * 0.20)
            + 4 * (4 * 0.40 * 0.60)
        ) / 10.0
        exp_surp = (abs(0.20 - 0.50) + abs(0.80 - 0.20) + abs(0.40 - 0.80) + abs(1.00 - 0.40)) / 4.0
        self.assertAlmostEqual(m["zombie"], 0.0, places=9)
        self.assertAlmostEqual(m["comeback"], 0.30, places=9)
        self.assertAlmostEqual(m["susp"], exp_susp, places=9)
        self.assertAlmostEqual(m["surp"], exp_surp, places=9)
        self.assertIsNone(m["lead_chg"])

    def test_early_lock_broken_midgame_uses_permanent_suffix(self) -> None:
        m = compute_drama_metrics([[0.97, 0.50, 0.96, 0.97, 0.98]], [1], is_1v3=False)
        # Pre-final rounds r=0..3: r=3 (0.97) and r=2 (0.96) locked outside (0.05, 0.95); r=1 (0.50) breaks
        self.assertAlmostEqual(m["zombie"], 0.50, places=9)
        m_final = compute_drama_metrics([[0.50, 0.60, 0.70, 0.98]], [1], is_1v3=False)
        self.assertAlmostEqual(m_final["zombie"], 0.0, places=9)

    def test_1v3_rollercoaster_harmonic_comeback_and_ambush(self) -> None:
        m = compute_drama_metrics(
            [
                [0.60, 0.25, 0.70, 0.35],  # y=1: D_T=0.25, 4 lead changes, no ambush
                [0.40, 0.75, 0.30, 0.65],  # y=0: D_G=0.25, 4 lead changes, ambush (0.65 >= 0.65)
            ],
            [1, 0],
            is_1v3=True,
        )
        self.assertAlmostEqual(m["comeback"], 0.25, places=5)
        self.assertAlmostEqual(m["zombie"], 0.0, places=9)
        self.assertAlmostEqual(m["lead_chg"], 4.0, places=9)
        self.assertAlmostEqual(m["ambush"], 0.5, places=9)

    def test_1v3_onesided_comeback_harmonic_mean_zero(self) -> None:
        m = compute_drama_metrics(
            [
                [0.50, 0.20, 0.80],  # y=1: D_T=0.30
                [0.40, 0.30, 0.20],  # y=0: D_G=0.0
            ],
            [1, 0],
            is_1v3=True,
        )
        self.assertAlmostEqual(m["comeback"], 0.0, places=9)

    def test_hysteresis_jitter_inside_band_has_zero_lead_changes(self) -> None:
        m = compute_drama_metrics(
            [
                [0.50, 0.46, 0.54, 0.47, 0.53],
                [0.60, 0.46, 0.54, 0.48, 0.58],
            ],
            [1, 1],
            is_1v3=True,
        )
        self.assertAlmostEqual(m["lead_chg"], 0.0, places=9)


class TestStepTraceAndVisitedActionGuard(unittest.TestCase):
    """Exact denominators (T vs |T_ge2|) and q_cas == -1.0 exclusion."""

    def test_exact_step_trace_denominators(self) -> None:
        h1 = math.log(1.5)
        h2 = math.log(3.0)
        h3 = math.log(2.0)
        traces = [
            [0.60, 0.60, 0.60, 0.60, 1, 0.0, 0],   # n_legal=1 -> trivial, excluded from T_ge2
            [0.50, 0.495, 0.495, -1.0, 2, h1, 1],  # delta_Q=0.005<0.01 -> trivial; q_cas=-1 excluded
            [0.80, 0.77, 0.72, 0.70, 4, h2, 2],    # delta_Q=0.08, gap2=0.03 -> dilemma; cushion=2
            [0.80, 0.65, 0.60, 0.68, 3, h3, 1],    # delta_Q=0.20, gap2=0.15 -> not dilemma; cushion=1
        ]
        res = compute_step_trace_metrics(traces)
        self.assertAlmostEqual(res["triv"], 2.0 / 4.0, places=9)
        self.assertAlmostEqual(res["dilemma"], 1.0 / 3.0, places=9)
        self.assertAlmostEqual(res["cushion"], 1.0 / 3.0, places=9)
        self.assertAlmostEqual(res["lookahead_q"], (0.10 + 0.12) / 2.0, places=9)
        self.assertAlmostEqual(res["b_eff"], (1.0 + 1.5 + 3.0 + 2.0) / 4.0, places=9)


class TestCalibrationPlattAndStaleNet(unittest.TestCase):
    """Rubric 12: ECE/Brier, two-sided 1v3 stale_net, and OOF 5-fold Platt scope."""

    def test_perfect_calibration(self) -> None:
        v_list = [[0.8]] * 5 + [[0.2]] * 5
        y_list = [1, 1, 1, 1, 0, 1, 0, 0, 0, 0]
        ece, brier = compute_ece_brier(v_list, y_list, n_bins=10)
        self.assertAlmostEqual(ece, 0.0, places=9)
        self.assertAlmostEqual(brier, 0.16, places=9)

        evals = _healthy_coop_evals(n=20)
        sc = build_scorecard("cal_ok", "coop_std", evals)
        self.assertFalse(sc["net_health"]["platt_applied"])
        self.assertNotIn("stale_net", sc["flags"])
        self.assertNotIn("stale_net", sc["gates"]["failed"])

    def test_coop_overconfident_triggers_stale_net(self) -> None:
        evals = _healthy_coop_evals(
            n=20,
            master_vr_fn=lambda i, won, r: [0.95, 0.95],
        )
        # Force exact 50% wins on master to guarantee ECE=0.45 > 0.15 and Brier > 0.24
        evals["master"] = _make_coop_eval(
            [i % 2 == 0 for i in range(20)],
            policy="master",
            with_trace=True,
            v_r_fn=lambda i, won, r: [0.95, 0.95],
        )
        sc = build_scorecard("coop_stale", "coop_std", evals)
        self.assertGreater(sc["net_health"]["ece"], 0.15)
        self.assertGreater(sc["net_health"]["brier"], 0.24)
        self.assertFalse(sc["gates"]["passed"])
        self.assertIn("stale_net", sc["gates"]["failed"])
        self.assertIn("stale_net", sc["flags"])
        self.assertFalse(sc["net_health"]["platt_applied"])

    def test_1v3_two_sided_stale_net_both_directions(self) -> None:
        # Gremlin stale, Team calibrated
        ev_g_stale = _healthy_grem_evals(
            n=20,
            mm_vrg_fn=lambda i, won, r: [0.95, 0.95],
        )
        sc_g = build_scorecard("grem_stale", "1v3_gremlin", ev_g_stale)
        self.assertLess(sc_g["net_health"]["ece_t"], 0.05)
        self.assertGreater(sc_g["net_health"]["ece_g"], 0.15)
        self.assertFalse(sc_g["gates"]["passed"])
        self.assertIn("stale_net", sc_g["gates"]["failed"])
        self.assertIn("stale_net", sc_g["flags"])

        # Team stale, Gremlin calibrated
        ev_t_stale = _healthy_grem_evals(
            n=20,
            mm_vr_fn=lambda i, won, r: [0.95, 0.95],
        )
        sc_t = build_scorecard("team_stale", "1v3_gremlin", ev_t_stale)
        self.assertGreater(sc_t["net_health"]["ece_t"], 0.15)
        self.assertLess(sc_t["net_health"]["ece_g"], 0.05)
        self.assertFalse(sc_t["gates"]["passed"])
        self.assertIn("stale_net", sc_t["gates"]["failed"])
        self.assertIn("stale_net", sc_t["flags"])

    def test_oof_5fold_platt_scales_round_metrics_only(self) -> None:
        # 60 games in 3 buckets of 20 with exact +0.11 monotone positive bias (ECE = 0.11)
        wins_60: list[bool] = []
        vr_60: list[list[float]] = []
        # Bucket A (0..19): 5 wins / 15 losses (p_true=0.25), r=0 -> 0.36
        for j in range(20):
            wins_60.append(j % 4 == 0)
            vr_60.append([0.36, 0.0])
        # Bucket B (20..39): 10 wins / 10 losses (p_true=0.50), r=0 -> 0.61
        for j in range(20):
            wins_60.append(j % 2 == 0)
            vr_60.append([0.61, 0.0])
        # Bucket C (40..59): 15 wins / 5 losses (p_true=0.75), r=0 -> 0.86
        for j in range(20):
            wins_60.append(j % 4 != 0)
            vr_60.append([0.86, 0.0])
        # r=1: 2 sharp buckets of 30 (25W/5L -> p=5/6+0.11, 5W/25L -> p=1/6+0.11) so AUROC_late=0.8333 >= 0.80
        win_idx = [i for i, w in enumerate(wins_60) if w]
        loss_idx = [i for i, w in enumerate(wins_60) if not w]
        for rank, i in enumerate(win_idx):
            vr_60[i][1] = round((25.0 / 30.0) + 0.11, 6) if rank < 25 else round((5.0 / 30.0) + 0.11, 6)
        for rank, i in enumerate(loss_idx):
            vr_60[i][1] = round((25.0 / 30.0) + 0.11, 6) if rank < 5 else round((5.0 / 30.0) + 0.11, 6)

        outcomes = [1 if w else 0 for w in wins_60]
        raw_ece, raw_brier = compute_ece_brier(vr_60, outcomes, n_bins=10)
        self.assertGreater(raw_ece, 0.08)
        self.assertLessEqual(raw_ece, 0.15)
        self.assertLessEqual(raw_brier, 0.24)

        cal_vr = oof_platt_scale(vr_60, outcomes, n_folds=5)
        cal_ece, _ = compute_ece_brier(cal_vr, outcomes, n_bins=10)
        self.assertLess(cal_ece, raw_ece)

        fixed_traces = [
            [0.80, 0.77, 0.72, 0.70, 4, math.log(3.0), 2],
            [0.75, 0.60, 0.58, 0.65, 3, math.log(2.0), 1],
        ]
        raw_step = compute_step_trace_metrics(fixed_traces)
        raw_drama = compute_drama_metrics(vr_60, outcomes, is_1v3=False)

        evals = _healthy_coop_evals(n=60)
        evals["master"] = _make_coop_eval(
            wins_60,
            policy="master",
            with_trace=True,
            rounds_fn=lambda i, won: 2,
            v_r_fn=lambda i, won, r: vr_60[i],
            step_traces_fn=lambda i, won: [list(t) for t in fixed_traces],
        )
        sc = build_scorecard("platt_mid", "coop_std", evals)
        self.assertTrue(sc["net_health"]["platt_applied"])
        self.assertIn("mild_calibration_drift", sc["flags"])
        self.assertNotIn("stale_net", sc["flags"])
        # Round-level metric must change under OOF Platt
        self.assertNotAlmostEqual(sc["drama"]["susp"], raw_drama["susp"], places=4)
        # Step-level Q-gaps MUST remain unscaled by Platt
        self.assertAlmostEqual(sc["agency"]["dilemma_t"], raw_step["dilemma"], places=9)
        self.assertAlmostEqual(sc["agency"]["lookahead_q"], raw_step["lookahead_q"], places=9)
        self.assertAlmostEqual(sc["agency"]["cushion"], raw_step["cushion"], places=9)

    def test_platt_smooth_trigger_at_006(self) -> None:
        # 60 games in 3 buckets of 20 with exact +0.06 monotone bias (0.04 < ECE <= 0.08)
        wins_60: list[bool] = []
        vr_60: list[list[float]] = []
        for j in range(20):
            wins_60.append(j % 4 == 0)
            vr_60.append([0.31, 0.0])
        for j in range(20):
            wins_60.append(j % 2 == 0)
            vr_60.append([0.56, 0.0])
        for j in range(20):
            wins_60.append(j % 4 != 0)
            vr_60.append([0.81, 0.0])
        win_idx = [i for i, w in enumerate(wins_60) if w]
        loss_idx = [i for i, w in enumerate(wins_60) if not w]
        for rank, i in enumerate(win_idx):
            vr_60[i][1] = round((25.0 / 30.0) + 0.06, 6) if rank < 25 else round((5.0 / 30.0) + 0.06, 6)
        for rank, i in enumerate(loss_idx):
            vr_60[i][1] = round((25.0 / 30.0) + 0.06, 6) if rank < 5 else round((5.0 / 30.0) + 0.06, 6)

        outcomes = [1 if w else 0 for w in wins_60]
        raw_ece, raw_brier = compute_ece_brier(vr_60, outcomes, n_bins=10)
        self.assertAlmostEqual(raw_ece, 0.06, places=5)
        self.assertLessEqual(raw_brier, 0.24)

        evals = _healthy_coop_evals(n=60)
        evals["master"] = _make_coop_eval(
            wins_60,
            policy="master",
            with_trace=True,
            rounds_fn=lambda i, won: 2,
            v_r_fn=lambda i, won, r: vr_60[i],
        )
        sc = build_scorecard("platt_006", "coop_std", evals)
        self.assertTrue(sc["net_health"]["platt_applied"])
        self.assertNotIn("mild_calibration_drift", sc["flags"])
        self.assertNotIn("stale_net", sc["flags"])


class TestLossCauseHelperEquityAndSkillLadder(unittest.TestCase):
    """Rubrics 1, 8, 9, 10, 11 with Child / Family (Mixed) / Master (no Adult)."""

    def test_c1_loss_cause_guard(self) -> None:
        rs_c1 = _coop_ruleset_cfg(max_blocked_meltdown=None, zone_blocked_lockout=False)
        evals = _healthy_coop_evals(n=50)
        for key in ("random", "child", "mix", "master"):
            evals[key]["ruleset_config"] = rs_c1
            for r in evals[key]["rows"]:
                if not r["won"]:
                    r["loss_category"] = "SHABBAT_CLOCK"
        sc = build_scorecard("coop_c1", "coop_std", evals, ruleset_config=rs_c1)
        self.assertIsNone(sc["variety"]["loss_h"])
        self.assertTrue(math.isfinite(sc["tchebycheff_loss"]))
        self.assertGreaterEqual(sc["tchebycheff_loss"], 0.0)

    def test_c2_pooled_loss_diversity_mix_and_master(self) -> None:
        rs_c2 = _coop_ruleset_cfg(max_blocked_meltdown=5)
        evals = _healthy_coop_evals(n=40)
        # Master: 5 SHABBAT_CLOCK losses; Mix: 5 MELTDOWN losses => pooled 5/5 => H_loss == 1.0
        evals["master"] = _make_coop_eval(
            [i >= 5 for i in range(40)],
            policy="master",
            rs_cfg=rs_c2,
            with_trace=True,
            loss_cat_fn=lambda i: "SHABBAT_CLOCK",
        )
        evals["mix"] = _make_coop_eval(
            [i >= 5 for i in range(40)],
            policy="mixed",
            rs_cfg=rs_c2,
            loss_cat_fn=lambda i: "MELTDOWN",
        )
        sc_div = build_scorecard("coop_c2_div", "coop_std", evals, ruleset_config=rs_c2)
        self.assertAlmostEqual(sc_div["variety"]["loss_h"], 1.0, places=9)

        # All losses one cause under C=2 => H_loss == 0.0
        evals["mix"] = _make_coop_eval(
            [i >= 5 for i in range(40)],
            policy="mixed",
            rs_cfg=rs_c2,
            loss_cat_fn=lambda i: "SHABBAT_CLOCK",
        )
        sc_one = build_scorecard("coop_c2_one", "coop_std", evals, ruleset_config=rs_c2)
        self.assertAlmostEqual(sc_one["variety"]["loss_h"], 0.0, places=9)

    def test_1v3_helper_dead_rate_and_subset_gap(self) -> None:
        # 20 games stratified 5 per gremlin_helper; subset wins = [5, 4, 3, 2] => gap = 0.6
        wins_20: list[bool] = []
        gh_20: list[int] = []
        for gh, w_cnt in enumerate([5, 4, 3, 2]):
            for k in range(5):
                gh_20.append(gh)
                wins_20.append(k < w_cnt)
        evals = _healthy_grem_evals(n=20)
        evals["master_master"] = _make_grem_eval(
            wins_20,
            team_policy="az",
            grem_policy="az",
            with_trace=True,
            grem_helper_fn=lambda i: gh_20[i],
        )
        sc = build_scorecard("grem_sub", "1v3_gremlin", evals)
        self.assertAlmostEqual(sc["variety"]["dead_helper"], 0.0, places=9)
        self.assertGreater(sc["variety"]["spot_h"], 0.99)
        self.assertAlmostEqual(sc["variety"]["subset_gap"], 0.6, places=9)

    def test_skill_ladder_child_mix_master_no_adult(self) -> None:
        # Healthy Co-op Std
        sc_c = build_scorecard("coop_ok", "coop_std", _healthy_coop_evals(n=100))
        self.assertTrue(sc_c["gates"]["passed"], f"Expected Co-op pass, failed={sc_c['gates']['failed']}")
        self.assertNotIn("w_adult", sc_c["skill"])
        self.assertAlmostEqual(sc_c["skill"]["w_child"], 0.35, places=6)
        self.assertAlmostEqual(sc_c["skill"]["w_mix"], 0.65, places=6)
        self.assertAlmostEqual(sc_c["skill"]["w_master"], 0.88, places=6)
        self.assertAlmostEqual(sc_c["skill"]["r_fam"], 0.65 / (0.88 + 1e-6), places=5)

        # Monotonicity violation: w_mix=0.85, w_master=0.80 => delta=-0.05 < -0.02
        ev_mono = _healthy_coop_evals(n=100)
        ev_mono["mix"] = _make_coop_eval([i < 85 for i in range(100)], policy="mixed")
        ev_mono["master"] = _make_coop_eval([i < 80 for i in range(100)], policy="master", with_trace=True)
        sc_mono = build_scorecard("coop_mono_bad", "coop_std", ev_mono)
        self.assertFalse(sc_mono["gates"]["passed"])

        # Insufficient Child -> Master gap: 0.88 - 0.80 = 0.08 < 0.12
        ev_gap = _healthy_coop_evals(n=100)
        ev_gap["child"] = _make_coop_eval([i < 80 for i in range(100)], policy="casual")
        sc_gap = build_scorecard("coop_gap_bad", "coop_std", ev_gap)
        self.assertFalse(sc_gap["gates"]["passed"])

        # Healthy 1v3
        sc_g = build_scorecard("grem_ok", "1v3_gremlin", _healthy_grem_evals(n=100))
        self.assertTrue(sc_g["gates"]["passed"], f"Expected 1v3 pass, failed={sc_g['gates']['failed']}")
        self.assertNotIn("w_adult", sc_g["skill"])
        self.assertAlmostEqual(sc_g["skill"]["w_child_sym"], 0.48, places=6)
        self.assertAlmostEqual(sc_g["skill"]["d_team"], 0.25, places=6)
        self.assertAlmostEqual(sc_g["skill"]["d_grem"], 0.25, places=6)
        self.assertAlmostEqual(sc_g["skill"]["asym_agency"], 1.0, places=4)

    def test_1v3_within_subset_sigma0(self) -> None:
        # 40 games (10 per gremlin_helper seat), exact calibrated subset WRs [0.2, 0.4, 0.6, 0.8]
        # Large between-subset v_0 spread, zero within-subset variance => sigma_0 == 0.0
        subset_w = [2, 4, 6, 8]
        wins_40: list[bool] = []
        gh_40: list[int] = []
        v_map = {0: 0.20, 1: 0.40, 2: 0.60, 3: 0.80}
        for gh, w_cnt in enumerate(subset_w):
            for k in range(10):
                gh_40.append(gh)
                wins_40.append(k < w_cnt)
        # r=1 calibrated sharp buckets: 18W/2L -> 0.90, 2W/18L -> 0.10 (AUROC_late = 0.86 >= 0.80, ECE = 0.0)
        win_idx = [i for i, w in enumerate(wins_40) if w]
        loss_idx = [i for i, w in enumerate(wins_40) if not w]
        v1 = [0.0] * 40
        for rank, i in enumerate(win_idx):
            v1[i] = 0.90 if rank < 18 else 0.10
        for rank, i in enumerate(loss_idx):
            v1[i] = 0.90 if rank < 2 else 0.10

        evals = _healthy_grem_evals(n=40)
        evals["master_master"] = _make_grem_eval(
            wins_40,
            team_policy="az",
            grem_policy="az",
            with_trace=True,
            grem_helper_fn=lambda i: gh_40[i],
            rounds_fn=lambda i, won: 2,
            v_r_fn=lambda i, won, r: [v_map[gh_40[i]], v1[i]],
            v_rg_fn=lambda i, won, r: [round(1.0 - v_map[gh_40[i]], 4), round(1.0 - v1[i], 4)],
        )
        sc = build_scorecard("grem_sigma0", "1v3_gremlin", evals)
        self.assertFalse(sc["net_health"]["platt_applied"])
        self.assertNotIn("stale_net", sc["gates"]["failed"])
        self.assertAlmostEqual(sc["fairness"]["sigma_0"], 0.0, places=9)

    def test_coop_std_loss_only_zombie_gate(self) -> None:
        # Case A: 88 wins locked at 0.97 (zombie=0.88), 12 losses unlocked at 0.10 (zombie_loss=0.0)
        # ECE = 0.88*0.03 + 0.12*0.10 = 0.0384 <= 0.04 => Platt off, passes coop_std
        ev_win_lock = _healthy_coop_evals(
            n=100,
            master_vr_fn=lambda i, won, r: [0.97] * r if won else [0.10] * r,
        )
        sc_win_lock = build_scorecard("coop_win_lock", "coop_std", ev_win_lock)
        self.assertFalse(sc_win_lock["net_health"]["platt_applied"])
        self.assertAlmostEqual(sc_win_lock["drama"]["zombie"], 0.88, places=6)
        self.assertAlmostEqual(sc_win_lock["drama"]["zombie_loss"], 0.0, places=6)
        self.assertNotIn("zombie", sc_win_lock["gates"]["failed"])
        self.assertNotIn("zombie_loss", sc_win_lock["gates"]["failed"])
        self.assertTrue(sc_win_lock["gates"]["passed"], f"Unexpected fails: {sc_win_lock['gates']['failed']}")

        # Case B: 12 losses locked at 0.03 (zombie_loss=1.0 > 0.25), n_losses >= 5 => fails zombie_loss
        ev_loss_lock = _healthy_coop_evals(
            n=100,
            master_vr_fn=lambda i, won, r: [0.97] * r if won else [0.03] * r,
        )
        sc_loss_lock = build_scorecard("coop_loss_lock", "coop_std", ev_loss_lock)
        self.assertFalse(sc_loss_lock["net_health"]["platt_applied"])
        self.assertAlmostEqual(sc_loss_lock["drama"]["zombie_loss"], 1.0, places=6)
        self.assertFalse(sc_loss_lock["gates"]["passed"])
        self.assertIn("zombie_loss", sc_loss_lock["gates"]["failed"])

        # Case C: n_losses = 4 (< 5) locked at 0.03 => zombie_loss gate skipped
        ev_few_losses = _healthy_coop_evals(n=50)
        ev_few_losses["master"] = _make_coop_eval(
            [i < 46 for i in range(50)],
            policy="master",
            with_trace=True,
            v_r_fn=lambda i, won, r: [0.97] * r if won else [0.03] * r,
        )
        sc_few = build_scorecard("coop_few_losses", "coop_std", ev_few_losses)
        self.assertNotIn("zombie_loss", sc_few["gates"]["failed"])

    def test_se_aware_subset_gap_gate(self) -> None:
        def make_grem_subset_evals(n_per_seat: int, wins_per_seat: list[int]) -> dict[str, Any]:
            n_tot = 4 * n_per_seat
            wins: list[bool] = []
            ghs: list[int] = []
            for gh, wc in enumerate(wins_per_seat):
                for k in range(n_per_seat):
                    ghs.append(gh)
                    wins.append(k < wc)
            ev = _healthy_grem_evals(n=n_tot)
            ev["master_master"] = _make_grem_eval(
                wins,
                team_policy="az",
                grem_policy="az",
                with_trace=True,
                grem_helper_fn=lambda i: ghs[i],
            )
            return ev

        # M=200 (50/seat): thresh = max(0.12, 1.8*sqrt(0.5/50)) = 0.18
        # gap = (29-21)/50 = 0.16 <= 0.18 => PASS
        sc_200_ok = build_scorecard("grem_200_ok", "1v3_gremlin", make_grem_subset_evals(50, [29, 25, 25, 21]))
        self.assertAlmostEqual(sc_200_ok["variety"]["subset_gap"], 0.16, places=6)
        self.assertNotIn("subset_gap", sc_200_ok["gates"]["failed"])

        # M=200 (50/seat): gap = (32-18)/50 = 0.28 > 0.18 => FAIL
        sc_200_bad = build_scorecard("grem_200_bad", "1v3_gremlin", make_grem_subset_evals(50, [32, 25, 25, 18]))
        self.assertAlmostEqual(sc_200_bad["variety"]["subset_gap"], 0.28, places=6)
        self.assertIn("subset_gap", sc_200_bad["gates"]["failed"])

        # M=500 (125/seat): thresh = max(0.12, 1.8*sqrt(0.5/125)) = 0.12
        # gap = (73-53)/125 = 0.16 > 0.12 => FAIL
        sc_500_bad = build_scorecard("grem_500_bad", "1v3_gremlin", make_grem_subset_evals(125, [73, 62, 62, 53]))
        self.assertAlmostEqual(sc_500_bad["variety"]["subset_gap"], 0.16, places=6)
        self.assertIn("subset_gap", sc_500_bad["gates"]["failed"])


class TestAntiGoodhartRankingAndStats(unittest.TestCase):
    """5-pillar geometric-mean ranking, Pareto/Tchebycheff, fallback, and paired stats."""

    def test_geometric_mean_penalizes_lopsided_pillar(self) -> None:
        ev_bal = _healthy_coop_evals(
            n=100,
            step_fn=lambda i, won: [[0.80, 0.77, 0.72, 0.7625, 4, math.log(2.6), 2]],
        )
        ev_lop = _healthy_coop_evals(
            n=100,
            step_fn=lambda i, won: [[0.80, 0.77, 0.72, 0.798, 4, math.log(2.6), 2]],
        )
        sc_bal = build_scorecard("balanced", "coop_std", ev_bal)
        sc_lop = build_scorecard("lopsided", "coop_std", ev_lop)
        self.assertLess(sc_bal["tchebycheff_loss"], sc_lop["tchebycheff_loss"])
        if "pillars" in sc_bal and "pillars" in sc_lop:
            self.assertGreater(sc_bal["pillars"][0], sc_lop["pillars"][0])

    def test_pareto_frontier_tchebycheff_and_gate_failer_last(self) -> None:
        # Build 3 passing candidates: two non-dominated + one dominated, plus 1 gate-failer
        ev_p1 = _healthy_coop_evals(n=100)
        ev_p2 = _healthy_coop_evals(n=100, step_fn=lambda i, won: [[0.80, 0.77, 0.72, 0.725, 4, math.log(2.6), 2]])
        ev_dom = _healthy_coop_evals(n=100, step_fn=lambda i, won: [[0.80, 0.77, 0.74, 0.78, 4, math.log(2.6), 2]])
        sc_p1 = build_scorecard("p1", "coop_std", ev_p1)
        sc_p2 = build_scorecard("p2", "coop_std", ev_p2)
        sc_dom = build_scorecard("dom", "coop_std", ev_dom)

        # Force exact controlled pillars & losses to isolate ranking logic deterministically
        sc_p1["pillars"] = [0.90, 0.80, 0.85, 0.85, 0.85]
        sc_p1["tchebycheff_loss"] = 0.22
        sc_p2["pillars"] = [0.85, 0.86, 0.85, 0.85, 0.85]
        sc_p2["tchebycheff_loss"] = 0.16
        sc_dom["pillars"] = [0.80, 0.75, 0.80, 0.80, 0.80]
        sc_dom["tchebycheff_loss"] = 0.28

        sc_fail = build_scorecard("failer", "coop_std", _healthy_coop_evals(n=100))
        sc_fail["gates"] = {"passed": False, "failed": ["w_master"]}
        sc_fail["pillars"] = [0.99, 0.99, 0.99, 0.99, 0.99]
        sc_fail["tchebycheff_loss"] = 0.01

        ranked = rank_candidates([sc_dom, sc_fail, sc_p1, sc_p2])
        self.assertEqual([c["id"] for c in ranked], ["p2", "p1", "dom", "failer"])
        self.assertEqual(ranked[0]["pareto_rank"], 1)
        self.assertEqual(ranked[1]["pareto_rank"], 1)
        self.assertEqual(ranked[2]["pareto_rank"], 2)
        self.assertIsNone(ranked[3]["pareto_rank"])

    def test_all_fail_minimum_max_violation_fallback(self) -> None:
        ev_small = _healthy_coop_evals(n=100)
        ev_small["master"] = _make_coop_eval([i < 78 for i in range(100)], policy="master", with_trace=True)
        sc_small = build_scorecard("miss_002", "coop_std", ev_small)

        ev_large = _healthy_coop_evals(n=100)
        ev_large["master"] = _make_coop_eval([i < 55 for i in range(100)], policy="master", with_trace=True)
        sc_large = build_scorecard("miss_025", "coop_std", ev_large)

        ev_stale = _healthy_coop_evals(n=100)
        ev_stale["master"] = _make_coop_eval(
            [i % 2 == 0 for i in range(100)],
            policy="master",
            with_trace=True,
            v_r_fn=lambda i, won, r: [0.95, 0.95],
        )
        sc_stale = build_scorecard("stale", "coop_std", ev_stale)

        ranked = rank_candidates([sc_stale, sc_large, sc_small])
        self.assertEqual([c["id"] for c in ranked], ["miss_002", "miss_025", "stale"])

    def test_paired_mcnemar_exact_and_zero_discordant(self) -> None:
        wins_a = [1] * 15 + [0] * 2 + [1] * 10 + [0] * 10
        wins_b = [0] * 15 + [1] * 2 + [1] * 10 + [0] * 10
        res = paired_mcnemar_test(wins_a, wins_b)
        self.assertEqual(res["n10"], 15)
        self.assertEqual(res["n01"], 2)
        exp_p = 2.0 * (math.comb(17, 0) + math.comb(17, 1) + math.comb(17, 2)) / (2 ** 17)
        self.assertAlmostEqual(res["p_value"], exp_p, places=9)

        zero_res = paired_mcnemar_test([1, 0, 1, 0], [1, 0, 1, 0])
        self.assertEqual(zero_res["n10"], 0)
        self.assertEqual(zero_res["n01"], 0)
        self.assertAlmostEqual(zero_res["p_value"], 1.0, places=9)

    def test_paired_bootstrap_ci_determinism_and_coverage(self) -> None:
        a = [0.60, 0.70, 0.80, 0.50, 0.90]
        b = [0.50, 0.60, 0.70, 0.40, 0.80]
        m1, lo1, hi1 = paired_bootstrap_ci(a, b, n_boot=2000, alpha=0.05, seed=42)
        m2, lo2, hi2 = paired_bootstrap_ci(a, b, n_boot=2000, alpha=0.05, seed=42)
        self.assertAlmostEqual(m1, 0.10, places=9)
        self.assertAlmostEqual(lo1, 0.10, places=9)
        self.assertAlmostEqual(hi1, 0.10, places=9)
        self.assertEqual((m1, lo1, hi1), (m2, lo2, hi2))

        c = [0.60, 0.40, 0.60, 0.40, 0.60, 0.40]
        d = [0.50, 0.50, 0.50, 0.50, 0.50, 0.50]
        _, lo_bal, hi_bal = paired_bootstrap_ci(c, d, n_boot=2000, alpha=0.05, seed=42)
        self.assertLessEqual(lo_bal, 0.0)
        self.assertGreaterEqual(hi_bal, 0.0)


class TestLedgerSchemaAndTokenBudget(unittest.TestCase):
    """Strict compact ledger.jsonl schema validation & < 400-token budget lint."""

    def test_valid_modes_pass_and_under_400_tokens(self) -> None:
        samples = [
            build_scorecard("s_std", "coop_std", _healthy_coop_evals(n=40, difficulty="STANDARD")),
            build_scorecard("s_hard", "coop_hard", _healthy_coop_evals(n=40, difficulty="HARD")),
            build_scorecard("s_grem", "1v3_gremlin", _healthy_grem_evals(n=40)),
        ]
        for row in samples:
            validate_scorecard_row(row)
            self.assertLess(estimate_tokens(row), 400, f"Row {row['id']} exceeded 400 tokens")

    def test_rejects_bad_schema_and_token_bloat(self) -> None:
        base = build_scorecard("s_ok", "coop_std", _healthy_coop_evals(n=40))

        # Forbidden raw fields
        for bad_key in ("rows", "step_traces"):
            r = dict(base)
            r[bad_key] = []
            with self.assertRaises(ValueError):
                validate_scorecard_row(r)

        # Deprecated w_adult field
        r_adult = json_copy(base)
        r_adult["skill"]["w_adult"] = 0.80
        with self.assertRaises(ValueError):
            validate_scorecard_row(r_adult)

        # Missing required top-level key
        r_miss = json_copy(base)
        del r_miss["agency"]
        with self.assertRaises(ValueError):
            validate_scorecard_row(r_miss)

        # Invalid mode
        r_mode = json_copy(base)
        r_mode["mode"] = "invalid_mode"
        with self.assertRaises(ValueError):
            validate_scorecard_row(r_mode)

        # Token bloat via padded flags
        r_bloat = json_copy(base)
        r_bloat["flags"] = [f"very_long_verbose_diagnostic_flag_entry_{k:03d}" for k in range(60)]
        self.assertGreaterEqual(estimate_tokens(r_bloat), 400)
        with self.assertRaises(ValueError):
            validate_scorecard_row(r_bloat)

        # Nested NaN / Inf
        for bad_val in (float("nan"), float("inf"), float("-inf")):
            r_nan = json_copy(base)
            r_nan["fairness"]["r2_setup"] = bad_val
            with self.assertRaises(ValueError):
                validate_scorecard_row(r_nan)

        # Float, bool, negative, or zero n_seeds
        for bad_n in (40.0, True, -1, 0):
            r_n = json_copy(base)
            r_n["n_seeds"] = bad_n
            with self.assertRaises(ValueError):
                validate_scorecard_row(r_n)

        # Duplicate gates.failed & inconsistent gates.passed
        r_dup = json_copy(base)
        r_dup["gates"] = {"passed": False, "failed": ["w_master", "w_master"]}
        with self.assertRaises(ValueError):
            validate_scorecard_row(r_dup)

        r_inc1 = json_copy(base)
        r_inc1["gates"] = {"passed": True, "failed": ["w_master"]}
        with self.assertRaises(ValueError):
            validate_scorecard_row(r_inc1)

        r_inc2 = json_copy(base)
        r_inc2["gates"] = {"passed": False, "failed": []}
        with self.assertRaises(ValueError):
            validate_scorecard_row(r_inc2)

        # Invalid pareto_rank & negative tchebycheff_loss
        for bad_pr in (0, -1, 1.5, True):
            r_pr = json_copy(base)
            r_pr["pareto_rank"] = bad_pr
            with self.assertRaises(ValueError):
                validate_scorecard_row(r_pr)

        r_neg = json_copy(base)
        r_neg["tchebycheff_loss"] = -0.01
        with self.assertRaises(ValueError):
            validate_scorecard_row(r_neg)


class TestEvaluatorHealthV2DegeneracyAndMultiComparison(unittest.TestCase):
    """v3 tests: blind constants, inverted signals, seed-grouped Platt, degeneracy monitors, Holm/compare, support gate."""

    def test_blind_constants_fail_stale_net_despite_low_ece(self) -> None:
        ev_std = _healthy_coop_evals(n=100, difficulty="STANDARD", master_vr_fn=lambda i, won, r: [0.90] * r)
        sc_std = build_scorecard("blind_std", "coop_std", ev_std)
        self.assertLessEqual(sc_std["net_health"]["ece"], 0.15)
        self.assertLessEqual(sc_std["net_health"]["brier"], 0.24)
        self.assertAlmostEqual(sc_std["net_health"]["auc"], 0.5, places=6)
        self.assertLessEqual(sc_std["net_health"]["bss"], 0.0)
        self.assertIn("stale_net", sc_std["gates"]["failed"])
        self.assertIn("stale_net", sc_std["flags"])

        ev_hard = _healthy_coop_evals(n=100, difficulty="HARD")
        ev_hard["master"] = _make_coop_eval(
            [i < 65 for i in range(100)],
            policy="master",
            difficulty="HARD",
            with_trace=True,
            v_r_fn=lambda i, won, r: [0.65] * r,
        )
        sc_hard = build_scorecard("blind_hard", "coop_hard", ev_hard)
        self.assertLessEqual(sc_hard["net_health"]["ece"], 0.15)
        self.assertLessEqual(sc_hard["net_health"]["brier"], 0.24)
        self.assertIn("stale_net", sc_hard["gates"]["failed"])

    def test_inverted_signal_triggers_stale_net_and_skips_platt(self) -> None:
        v_list = [[0.20, 0.20] if i < 50 else [0.80, 0.80] for i in range(100)]
        y_list = [1 if i < 50 else 0 for i in range(100)]
        seeds = [3001 + i for i in range(100)]
        out = oof_platt_scale(v_list, y_list, n_folds=5, seeds=seeds)
        # Every fold has negative slope a < 0.35, so oof_platt_scale must leave predictions untouched
        self.assertEqual(out, v_list)

        ev = _healthy_coop_evals(n=100, difficulty="HARD")
        ev["master"] = _make_coop_eval(
            [i < 65 for i in range(100)],
            policy="master",
            difficulty="HARD",
            with_trace=True,
            v_r_fn=lambda i, won, r: [0.20, 0.20] if won else [0.80, 0.80],
        )
        sc = build_scorecard("inverted", "coop_hard", ev)
        self.assertLess(sc["net_health"]["platt_a"], 0.35)
        self.assertIn("stale_net", sc["gates"]["failed"])
        self.assertFalse(sc["net_health"]["platt_applied"])

    def test_seed_grouped_platt_row_order_invariance(self) -> None:
        import random

        ev = _healthy_coop_evals(n=60, difficulty="HARD")
        # Add +0.09 bias to trigger OOF Platt cleanly
        wins = [((i * 13) % 20) < 13 for i in range(60)]
        vr_map = {
            3001 + i: [0.40 if i % 3 == 0 else (0.70 if i % 3 == 1 else 0.85), 0.90 if wins[i] else 0.15]
            for i in range(60)
        }
        ev["master"] = _make_coop_eval(
            wins,
            policy="master",
            difficulty="HARD",
            with_trace=True,
            rounds_fn=lambda i, won: 2,
            v_r_fn=lambda i, won, r: vr_map[3001 + i],
        )
        sc1 = build_scorecard("ord_1", "coop_hard", ev)
        rows_copy = json_copy({"rows": ev["master"]["rows"]})["rows"]
        random.Random(99).shuffle(rows_copy)
        ev2 = json_copy(ev)
        ev2["master"]["rows"] = rows_copy
        sc2 = build_scorecard("ord_1", "coop_hard", ev2)
        self.assertEqual(sc1, sc2)

    def test_zombie_loss_present_in_all_three_modes(self) -> None:
        for mode, evals in [
            ("coop_std", _healthy_coop_evals(n=40, difficulty="STANDARD")),
            ("coop_hard", _healthy_coop_evals(n=40, difficulty="HARD")),
            ("1v3_gremlin", _healthy_grem_evals(n=40)),
        ]:
            sc = build_scorecard(f"zl_{mode}", mode, evals)
            self.assertIn("zombie_loss", sc["drama"])
            self.assertIsNotNone(sc["drama"]["zombie_loss"])

    def test_degeneracy_monitors_fail_and_warn(self) -> None:
        # qcas_drop fail (>0.25) and warn (>0.15)
        ev_qd_fail = _healthy_coop_evals(
            n=40,
            step_fn=lambda i, won: [[0.80, 0.75, 0.70, -1.0 if i < 12 else 0.70, 4, math.log(2.6), 2]],
        )
        sc_qd_fail = build_scorecard("qd_fail", "coop_std", ev_qd_fail)
        self.assertIn("qcas_drop", sc_qd_fail["gates"]["failed"])

        ev_qd_warn = _healthy_coop_evals(
            n=40,
            step_fn=lambda i, won: [[0.80, 0.75, 0.70, -1.0 if i < 8 else 0.70, 4, math.log(2.6), 2]],
        )
        sc_qd_warn = build_scorecard("qd_warn", "coop_std", ev_qd_warn)
        self.assertNotIn("qcas_drop", sc_qd_warn["gates"]["failed"])
        self.assertIn("qcas_drop_warn", sc_qd_warn["flags"])

        # qcas_gt_qbest fail (>0.02)
        ev_gt = _healthy_coop_evals(
            n=40,
            step_fn=lambda i, won: [[0.70, 0.65, 0.60, 0.75 if i < 2 else 0.65, 4, math.log(2.6), 2]],
        )
        sc_gt = build_scorecard("gt_fail", "coop_std", ev_gt)
        self.assertIn("qcas_gt_qbest", sc_gt["gates"]["failed"])

        # action_collapse fail (>0.50) and warn (>0.35)
        ev_ac_fail = _healthy_coop_evals(
            n=40,
            step_fn=lambda i, won: [[0.80, 0.75, 0.70, 0.70, 4, 0.01 if i < 22 else math.log(2.6), 2]],
        )
        sc_ac_fail = build_scorecard("ac_fail", "coop_std", ev_ac_fail)
        self.assertIn("action_collapse", sc_ac_fail["gates"]["failed"])

        ev_ac_warn = _healthy_coop_evals(
            n=40,
            step_fn=lambda i, won: [[0.80, 0.75, 0.70, 0.70, 4, 0.01 if i < 16 else math.log(2.6), 2]],
        )
        sc_ac_warn = build_scorecard("ac_warn", "coop_std", ev_ac_warn)
        self.assertNotIn("action_collapse", sc_ac_warn["gates"]["failed"])
        self.assertIn("action_collapse_warn", sc_ac_warn["flags"])

        # fpu_fallback fail (>0.75) and warn (>0.50) for Co-op and 1v3
        ev_fpu_c = _healthy_coop_evals(n=40)
        for i, r in enumerate(ev_fpu_c["master"]["rows"]):
            r["n_cas_fpu_fallback"] = 1 if i < 32 else 0
        self.assertIn("fpu_fallback", build_scorecard("fpu_c_fail", "coop_std", ev_fpu_c)["gates"]["failed"])

        for i, r in enumerate(ev_fpu_c["master"]["rows"]):
            r["n_cas_fpu_fallback"] = 1 if i < 24 else 0
        sc_fpu_cw = build_scorecard("fpu_c_warn", "coop_std", ev_fpu_c)
        self.assertNotIn("fpu_fallback", sc_fpu_cw["gates"]["failed"])
        self.assertIn("fpu_fallback_warn", sc_fpu_cw["flags"])

        ev_fpu_g = _healthy_grem_evals(n=40)
        for i, r in enumerate(ev_fpu_g["master_master"]["rows"]):
            r["n_team_cas_fpu"] = 1 if i < 32 else 0
            r["n_grem_cas_fpu"] = 1 if i < 32 else 0
        self.assertIn("fpu_fallback", build_scorecard("fpu_g_fail", "1v3_gremlin", ev_fpu_g)["gates"]["failed"])

        # high_shortcut_rate (>0.40 warn) & whiplash_surp (>0.28 warn)
        ev_sc = _healthy_coop_evals(n=40)
        for r in ev_sc["master"]["rows"]:
            r["n_expectimax_steps"] = 2
        self.assertIn("high_shortcut_rate", build_scorecard("sc_warn", "coop_std", ev_sc)["flags"])

        ev_wh = _healthy_coop_evals(
            n=40,
            master_vr_fn=lambda i, won, r: [0.10, 0.90, 0.10, 0.90] if won else [0.90, 0.10, 0.90, 0.10],
        )
        self.assertIn("whiplash_surp", build_scorecard("wh_warn", "coop_std", ev_wh)["flags"])

    def test_holm_bonferroni_and_compare_cli_num_comparisons(self) -> None:
        import io
        import json
        import tempfile
        from contextlib import redirect_stdout

        adj = holm_bonferroni([0.04, 0.01, 0.025, 0.20])
        # sorted: 0.01*4=0.04, 0.025*3=0.075, 0.04*2=0.08, 0.20*1=0.20
        self.assertAlmostEqual(adj[1], 0.04, places=9)
        self.assertAlmostEqual(adj[2], 0.075, places=9)
        self.assertAlmostEqual(adj[0], 0.08, places=9)
        self.assertAlmostEqual(adj[3], 0.20, places=9)

        # Raw p ~ 0.0127 (n10=12, n01=2 -> 2*(1+14+91)/16384 = 0.01293945)
        # With K=5: p_value_adj = min(1, 5*p) = 0.064697 >= 0.05 -> significant=False
        wins_a = [1] * 12 + [0] * 2 + [1] * 10 + [0] * 10
        wins_b = [0] * 12 + [1] * 2 + [1] * 10 + [0] * 10
        with tempfile.TemporaryDirectory() as td:
            pa = Path(td) / "a.json"
            pb = Path(td) / "b.json"
            pa.write_text(json.dumps({"seed_wins": wins_a}), encoding="utf-8")
            pb.write_text(json.dumps({"seed_wins": wins_b}), encoding="utf-8")
            buf = io.StringIO()
            with redirect_stdout(buf):
                rc = scorecard_main(["compare", str(pa), str(pb), "--num-comparisons", "5"])
            self.assertEqual(rc, 0)
            res = json.loads(buf.getvalue())
            p_raw = res["mcnemar"]["p_value"]
            self.assertLess(p_raw, 0.05)
            self.assertEqual(res["num_comparisons"], 5)
            self.assertAlmostEqual(res["p_value_adj"], min(1.0, p_raw * 5.0), places=9)
            self.assertAlmostEqual(res["bootstrap_ci_adj"]["alpha"], 0.01, places=9)
            self.assertFalse(res["significant"])

    def test_build_scorecard_support_manifest_and_fiddliness(self) -> None:
        import json

        mf = json.loads((REPO_ROOT / "tests" / "fixtures" / "wave10_coop_support.json").read_text(encoding="utf-8"))
        ev = _healthy_coop_evals(n=40)

        cfg_col = dict(mf["base_ruleset"])
        cfg_col["baton_pass"] = True
        cfg_col["zone_blocked_lockout"] = True
        sc_col = build_scorecard("s_col", "coop_std", ev, ruleset_config=cfg_col, support_manifest=mf)
        self.assertIn("colliding_features", sc_col["gates"]["failed"])

        cfg_un = dict(mf["base_ruleset"])
        cfg_un["max_blocked_meltdown"] = 5
        sc_un = build_scorecard("s_un", "coop_std", ev, ruleset_config=cfg_un, support_manifest=mf)
        self.assertIn("unencoded_blind", sc_un["gates"]["failed"])

        cfg_ext = dict(mf["base_ruleset"])
        cfg_ext["total_chores"] = 19
        sc_ext = build_scorecard("s_ext", "coop_std", ev, ruleset_config=cfg_ext, support_manifest=mf)
        self.assertIn("ood_extrapolated_knobs", sc_ext["flags"])
        self.assertNotIn("colliding_features", sc_ext["gates"]["failed"])

        cfg_fid = dict(mf["base_ruleset"])
        cfg_fid["telegraphed_next_event"] = True
        sc_fid = build_scorecard("s_fid", "coop_std", ev, ruleset_config=cfg_fid, support_manifest=mf, max_fiddliness=1.0)
        self.assertIn("fiddliness_budget", sc_fid["gates"]["failed"])

    def test_v31_missing_vr_fails_closed_both_modes(self) -> None:
        ev_c = _healthy_coop_evals(n=40)
        for r in ev_c["master"]["rows"]:
            r["v_r"] = []
        sc_c = build_scorecard("miss_vr_c", "coop_std", ev_c)
        self.assertIn("stale_net", sc_c["gates"]["failed"])
        self.assertIn("missing_vr_traces", sc_c["flags"])
        self.assertFalse(sc_c["gates"]["passed"])

        ev_g = _healthy_grem_evals(n=40)
        for r in ev_g["master_master"]["rows"]:
            r["v_r_grem"] = []
        sc_g = build_scorecard("miss_vrg_g", "1v3_gremlin", ev_g)
        self.assertIn("stale_net", sc_g["gates"]["failed"])
        self.assertIn("missing_vr_traces", sc_g["flags"])

    def test_v31_stride5_seed_fold_collapse_prevented(self) -> None:
        import random

        # 40 games with seeds all == 0 mod 5, exact +0.11 positive bias, AUROC_late=0.90
        wins = [i % 2 == 0 for i in range(40)]
        seeds = [1000 + 5 * i for i in range(40)]
        vr = [[0.91, 0.91] if (i < 36 and wins[i]) or (i >= 36 and not wins[i]) else [0.21, 0.21] for i in range(40)]
        out1 = oof_platt_scale(vr, [1 if w else 0 for w in wins], n_folds=5, seeds=seeds)
        # Must NOT collapse to raw unscaled values
        self.assertNotEqual(out1, vr)
        # Must remain row-order invariant across shuffled inputs
        perm = list(range(40))
        random.Random(7).shuffle(perm)
        out2_shuf = oof_platt_scale([vr[i] for i in perm], [1 if wins[i] else 0 for i in perm], n_folds=5, seeds=[seeds[i] for i in perm])
        inv = [None] * 40
        for pos, orig_i in enumerate(perm):
            inv[orig_i] = out2_shuf[pos]
        self.assertEqual(out1, inv)

    def test_v31_isolated_auclate_brier_oof_slope_and_counter_mismatch(self) -> None:
        # N1: isolated auc_late < 0.80 while pooled auc, bss, llss_oof, platt_a, ece, brier all pass
        ev_al = _healthy_coop_evals(n=40, difficulty="HARD")
        ev_al["master"] = _make_coop_eval(
            [i < 20 for i in range(40)],
            policy="master",
            difficulty="HARD",
            with_trace=True,
            rounds_fn=lambda i, won: 4,
            v_r_fn=lambda i, won, r: [0.90, 0.90, 0.90, 0.50] if won else [0.10, 0.10, 0.10, 0.50],
        )
        sc_al = build_scorecard("al_only", "coop_hard", ev_al)
        self.assertIn("stale_net", sc_al["gates"]["failed"])
        self.assertAlmostEqual(sc_al["net_health"]["auc_late"], 0.5, places=6)
        self.assertGreater(sc_al["net_health"]["auc"], 0.85)
        self.assertGreater(sc_al["net_health"]["llss_oof"], 0.30)

        # N5: low_var isolated brier > 0.24 (4W/6L, v=0.50 -> ece=0.10<=0.15, brier=0.25>0.24)
        ev_br = _healthy_coop_evals(n=10, difficulty="HARD")
        ev_br["master"] = _make_coop_eval(
            [i < 4 for i in range(10)],
            policy="master",
            difficulty="HARD",
            with_trace=True,
            rounds_fn=lambda i, won: 2,
            v_r_fn=lambda i, won, r: [0.50, 0.50],
        )
        sc_br = build_scorecard("br_only", "coop_hard", ev_br)
        self.assertIn("stale_net", sc_br["gates"]["failed"])
        self.assertIn("low_outcome_variance", sc_br["flags"])
        self.assertAlmostEqual(sc_br["net_health"]["ece"], 0.10, places=6)
        self.assertAlmostEqual(sc_br["net_health"]["brier"], 0.25, places=6)

        # S4: oof_platt_scale slope guard a < 0.35 keeps llss_oof negative on overconfident 0.999/0.001
        # 50 games: 25 high (22W/3L, v=0.999) + 25 low (3W/22L, v=0.001) -> platt_a ~ 0.288 < 0.35
        wins_50: list[bool] = []
        v_50: list[list[float]] = []
        for j in range(25):
            wins_50.append(j < 22)
            v_50.append([0.999, 0.999])
        for j in range(25):
            wins_50.append(j < 3)
            v_50.append([0.001, 0.001])
        ev_sl = _healthy_coop_evals(n=50, difficulty="HARD")
        ev_sl["master"] = _make_coop_eval(
            wins_50,
            policy="master",
            difficulty="HARD",
            with_trace=True,
            rounds_fn=lambda i, won: 2,
            v_r_fn=lambda i, won, r: v_50[i],
        )
        sc_sl = build_scorecard("oof_slope", "coop_hard", ev_sl)
        self.assertIn("stale_net", sc_sl["gates"]["failed"])
        self.assertLess(sc_sl["net_health"]["platt_a"], 0.35)
        self.assertLess(sc_sl["net_health"]["llss_oof"], 0.0)

        # S8: counter_mismatch when n_fpu > n_qcas_valid
        ev_cm = _healthy_coop_evals(n=40)
        ev_cm["master"]["rows"][0]["n_cas_fpu_fallback"] = 999
        sc_cm = build_scorecard("cm_fail", "coop_std", ev_cm)
        self.assertIn("counter_mismatch", sc_cm["gates"]["failed"])
        self.assertIn("counter_mismatch", sc_cm["flags"])

    def test_v31_compare_disjoint_seeds_and_clean_cli_error(self) -> None:
        import io
        import json
        import tempfile
        from contextlib import redirect_stderr

        with tempfile.TemporaryDirectory() as td:
            pa = Path(td) / "a.json"
            pb = Path(td) / "b.json"
            pa.write_text(json.dumps({"seed_start": 1, "seed_end": 4, "seed_wins": [1, 0, 1, 0]}), encoding="utf-8")
            pb.write_text(json.dumps({"seed_start": 9001, "seed_end": 9004, "seed_wins": [1, 0, 1, 0]}), encoding="utf-8")
            err_buf = io.StringIO()
            with redirect_stderr(err_buf):
                rc = scorecard_main(["compare", str(pa), str(pb)])
            self.assertEqual(rc, 1)
            self.assertIn("ERROR:", err_buf.getvalue())
            self.assertNotIn("Traceback", err_buf.getvalue())

            # S3: empty rows -> clean ERROR: without Traceback
            pe = Path(td) / "empty.json"
            pe.write_text(json.dumps({"policy": "master", "rows": []}), encoding="utf-8")
            err_buf2 = io.StringIO()
            with redirect_stderr(err_buf2):
                rc2 = scorecard_main(["score", "--id", "e0", "--mode", "coop_std", "--master", str(pe)])
            self.assertEqual(rc2, 1)
            self.assertIn("ERROR:", err_buf2.getvalue())
            self.assertIn("n_seeds", err_buf2.getvalue())
            self.assertNotIn("Traceback", err_buf2.getvalue())


def json_copy(obj: dict[str, Any]) -> dict[str, Any]:
    import json
    return json.loads(json.dumps(obj))


if __name__ == "__main__":
    unittest.main()
