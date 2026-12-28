#!/usr/bin/env python3
"""Tier 2 Stateless LLM Game-Design Loop Harness & Ring 3 Blind Playtester Orchestrator.

Master Plan v3 — Phase 4 (pure Python 3.12 stdlib, zero external dependencies).

Subcommands:
  build-prompt      Build a stateless < 4,000-token design prompt packet from ledger.jsonl
                    + proposal_history.jsonl (zero raw per-seed rows or step traces).
  validate-batch    Pre-C++ guardrail validation of LLM JSON proposal batches (Track A/B),
                    checking malformed JSON, schema, cross-mode/unknown keys, physical box
                    inventory bounds, Gremlin canonicalization, feature collisions, reprint
                    conflicts, fiddliness caps, and intra-batch / historical duplicates.
  run-batch         Validate batch, record rejections & Track B C++-patch handoffs, dispatch
                    accepted Track A proposals into scripts/tier1_opt.py, append validated
                    < 400-token scorecards to ledger.jsonl, generate diff checklists, and
                    emit Ombudsman Probe 3-compatible stage_logs.json.
  playtest-prep     Prepare a strictly blind Ring 3 Playtester brief (plain-English rules +
                    --text-play CLI instructions, zero source code or NN probabilities) and
                    sealed reference_maz2/ baseline on paired Co-op seeds + alternating 1v3.
  playtest-compare  Compare blind playtester game transcripts against sealed MAZ2 reference
                    to surface the largest AI-vs-human/LLM disagreements.
  playtest-validate Enforce all 4 mandatory qualitative Playtester Report sections, game
                    counts & Gremlin side alternation, and zero blindness/vault leaks.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import re
import subprocess
import sys
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
SCRIPTS_DIR = Path(__file__).resolve().parent
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

from ruleset_diff_checklist import build_diff_checklist, format_markdown  # noqa: E402
from scorecard import (  # noqa: E402
    ALLOWED_MODES,
    FORBIDDEN_TOP_KEYS,
    SHABBAT_LAB,
    append_ledger,
    estimate_tokens,
    rank_candidates,
    validate_scorecard_row,
)
from support_gate import (  # noqa: E402
    COOP_BASELINE,
    GREM_BASELINE,
    check_model_support,
    compute_fiddliness,
)
from tier1_opt import (  # noqa: E402
    DEFAULT_COOP_MODEL,
    DEFAULT_GREM_MODEL,
    STAGE_SEED_BLOCKS,
    TARGET_WR_BANDS,
    CppEvaluator,
    DefaultMockEvaluator,
    _default_base_config,
    _is_valid_config,
    _load_default_manifest,
    _normalize_config,
    _write_stage_logs,
    config_hash,
    expand_and_canonicalize_grid,
    run_tier1_opt,
    validate_space_keys,
)

PROPOSAL_ID_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{1,63}$")
FLAG_NAME_RE = re.compile(r"^[a-z][a-z0-9_]{1,48}$")

REQUIRED_PLAYTEST_SECTIONS = (
    "rulebook_vs_engine_mismatches",
    "claim_vs_reality",
    "biggest_ai_disagreements",
    "friction_flags",
)

BLIND_LEAK_PATTERNS = (
    "sim_cpp/src",
    "reference_maz2",
    "off_w_trunk",
    "v_r_grem",
    "step_traces",
    "team_traces",
    "grem_traces",
)

VAULT_SEED_MIN = 9001
VAULT_SEED_MAX = 9100

HIGH_COGNITIVE_LOAD_FIELDS = frozenset({
    "double_or_nothing",
    "rush_hour_surge",
    "priority_leftmost_mission",
    "zone_blocked_lockout",
    "zone_overflow_rule",
    "reshuffle_penalty",
    "errand_carry_limit",
    "toolbox_cap",
    "refill_timing",
    "max_blocked_meltdown",
    "balagan_spillover",
})

SIMPLE_JARGON_RE = re.compile(
    r"\b(ruleset|substep|threshold|modifier|modulo|bitmask|mask|counter|tracker|phase|"
    r"trigger|flag|tier|tchebycheff|win_rate|fiddliness|pareto|heuristic|eval|state)\b",
    re.IGNORECASE,
)
COMPLEX_CLAUSE_RE = re.compile(
    r"\b(unless|except|provided that|otherwise if|if and only if)\b|;",
    re.IGNORECASE,
)


def check_proposal_simplicity(
    mode: str,
    item: dict[str, Any],
    *,
    grid_cfgs: list[dict[str, Any]] | None = None,
    max_house_rules: int = 1,
    max_fiddliness: float = 2.0,
    max_teach_words: int = 22,
    max_track_b_words: int = 35,
    max_track_b_features: int = 2,
) -> list[str]:
    """Enforce the Ages 6+ '1-sentence, zero-bookkeeping' simplicity gate on a proposal."""
    reasons: list[str] = []

    teach = item.get("teach_sentence")
    if not isinstance(teach, str) or not teach.strip():
        reasons.append("missing_teach_sentence")
    else:
        t_clean = teach.strip()
        words = t_clean.split()
        if len(words) > max_teach_words:
            reasons.append(f"teach_sentence_too_long({len(words)} > {max_teach_words} words)")
        sents = [s.strip() for s in re.split(r"[.!?]+", t_clean) if s.strip()]
        if len(sents) > 1:
            reasons.append(f"teach_sentence_multiple_sentences({len(sents)} > 1)")
        m_jargon = SIMPLE_JARGON_RE.search(t_clean)
        if m_jargon:
            reasons.append(f"teach_sentence_jargon({m_jargon.group(0).lower()})")
        if COMPLEX_CLAUSE_RE.search(t_clean):
            reasons.append("teach_sentence_complex_exception")

    track = item.get("track")
    base = GREM_BASELINE if mode == "1v3_gremlin" else COOP_BASELINE
    if track == "A":
        cfgs = grid_cfgs if grid_cfgs is not None else []
        if not cfgs and isinstance(item.get("patch"), dict):
            # Fallback when called without pre-expanded grid
            raw_c = dict(base)
            raw_c.update(item["patch"])
            try:
                cfgs = [_normalize_config(mode, raw_c)]
            except ValueError:
                cfgs = [raw_c]
        seen_hcl: set[str] = set()
        too_many_hr = False
        reprint_hit = False
        max_fid_seen = 0.0
        for cfg in cfgs:
            for k in sorted(HIGH_COGNITIVE_LOAD_FIELDS):
                if k in cfg and cfg[k] != base.get(k) and k not in seen_hcl:
                    seen_hcl.add(k)
                    reasons.append(f"high_cognitive_load_rule({k})")
            cl = build_diff_checklist(mode, cfg)
            if len(cl["house_rules"]) > max_house_rules:
                too_many_hr = True
            if cl["card_conflicts"]:
                reprint_hit = True
            fid_cost = float(compute_fiddliness(mode, cfg)["cost"])
            if fid_cost > max_fid_seen:
                max_fid_seen = fid_cost
        if too_many_hr:
            reasons.append(f"too_many_house_rules(>{max_house_rules})")
        if reprint_hit:
            reasons.append("reprint_card_conflict")
        if max_fid_seen > float(max_fiddliness):
            reasons.append(f"fiddliness_exceeds_simple_cap(cost={max_fid_seen:.1f} > {float(max_fiddliness):.1f})")
    elif track == "B":
        spec = str(item.get("rule_spec", "")).strip()
        if len(spec.split()) > max_track_b_words:
            reasons.append(f"track_b_rule_spec_too_long(>{max_track_b_words} words)")
        if COMPLEX_CLAUSE_RE.search(spec):
            reasons.append("track_b_conditional_exceptions")
        req_feats = item.get("required_features")
        if isinstance(req_feats, list) and len(req_feats) > max_track_b_features:
            reasons.append(f"track_b_too_much_hidden_state(>{max_track_b_features} features)")

    return reasons


def filter_simple_proposals(
    mode: str,
    proposals_raw: Any,
    *,
    max_house_rules: int = 1,
    max_fiddliness: float = 2.0,
    max_teach_words: int = 22,
    max_track_b_words: int = 35,
    max_track_b_features: int = 2,
) -> dict[str, Any]:
    """Filter a proposal batch through the deterministic Ages 6+ Simplicity Layer."""
    if mode not in ALLOWED_MODES:
        raise ValueError(f"Invalid mode: {mode!r} (expected one of {sorted(ALLOWED_MODES)})")
    if isinstance(proposals_raw, dict) and "proposals" in proposals_raw:
        proposals = proposals_raw["proposals"]
    else:
        proposals = proposals_raw
    if not isinstance(proposals, list):
        raise ValueError("Proposals payload must be a JSON list or {\"proposals\": [...]}")

    base_default = _default_base_config(mode)
    passed: list[dict[str, Any]] = []
    rejected: list[dict[str, Any]] = []
    for idx, item in enumerate(proposals):
        if not isinstance(item, dict):
            rejected.append({"id": f"item_{idx}", "reasons": ["proposal_not_object"]})
            continue
        pid = str(item.get("id") or f"item_{idx}")
        grid_cfgs: list[dict[str, Any]] | None = None
        if item.get("track") == "A" and isinstance(item.get("patch"), dict) and isinstance(item.get("space"), dict) and item["space"]:
            try:
                patched_raw = dict(base_default)
                patched_raw.update(item["patch"])
                patched_norm = _normalize_config(mode, patched_raw)
                grid_cfgs = expand_and_canonicalize_grid(mode, item["space"], base_cfg=patched_norm)
            except ValueError:
                grid_cfgs = None
        reasons = check_proposal_simplicity(
            mode,
            item,
            grid_cfgs=grid_cfgs,
            max_house_rules=max_house_rules,
            max_fiddliness=max_fiddliness,
            max_teach_words=max_teach_words,
            max_track_b_words=max_track_b_words,
            max_track_b_features=max_track_b_features,
        )
        if reasons:
            rejected.append({"id": pid, "track": item.get("track"), "reasons": reasons})
        else:
            passed.append(item)
    return {
        "mode": mode,
        "total": len(proposals),
        "passed": passed,
        "rejected": rejected,
        "summary": {"passed": len(passed), "rejected": len(rejected)},
    }


def estimate_text_tokens(text: str) -> int:
    """Conservative token estimate matching scorecard.py (ceil(len / 3.2))."""
    return math.ceil(len(text) / 3.2)


def _read_jsonl_lenient(path: Path | None) -> list[dict[str, Any]]:
    if path is None or not path.is_file():
        return []
    out: list[dict[str, Any]] = []
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line:
            continue
        try:
            obj = json.loads(line)
        except json.JSONDecodeError:
            continue
        if isinstance(obj, dict):
            out.append(obj)
    return out


def _append_jsonl(path: Path, record: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("a", encoding="utf-8") as fh:
        fh.write(json.dumps(record, separators=(",", ":")) + "\n")


def _compact_card_for_prompt(row: dict[str, Any]) -> str:
    """Render a strictly sanitized, token-compact single-line scorecard summary."""
    # Never copy any raw/forbidden keys even if somehow present
    clean = {k: v for k, v in row.items() if k not in FORBIDDEN_TOP_KEYS}
    return json.dumps(clean, separators=(",", ":"))


def _design_brief_block(mode: str) -> str:
    lo, hi = TARGET_WR_BANDS[mode]
    if mode == "1v3_gremlin":
        mode_goal = (
            f"Mode: 1v3_gremlin | Target Master symmetry WR: [{lo:.2f}, {hi:.2f}] (|W(T_M,G_M)-0.50| <= 0.08), "
            "Delta_T >= 0.15, Delta_G >= 0.15, AsymAgency >= 0.55, Ambush <= 0.08, Helper subset gap <= 0.12.\n"
            "Allowed GremConfig knobs: total_chores (4..18), clock_len (4..8), balagan_limit (3..7), "
            "start_tools (1..3), grem_plays (2|3), rhythm (raw|inter2|end2|end3; exclude (end2,3)&(end3,2)), "
            "tool_on_team_chore (bool), box_aviel (bool; reprint if false), allow_lure (bool; reprint if true)."
        )
    elif mode == "coop_hard":
        mode_goal = (
            f"Mode: coop_hard | Target Master WR: [{lo:.2f}, {hi:.2f}], Unwin <= 0.08, LuckTax [0.08, 0.22], "
            "R_fam = W_Mix/W_Master in [0.45, 0.80], Skill gap W_Master - W_Child >= 0.12.\n"
            "Allowed RuleSet knobs: total_chores (4..18), clock_length (2..10), chore_row_target (1..min(18,chores)), "
            "starting_toolbox_count + event_deck_tool_count <= 7 + max_aviel_in_play, box_time_flies, "
            "event_draw_on_clock_remaining, end_of_round_blocked_tax_threshold, starting_clutter_count (0..4), "
            "starting_blocked_count (0..2), setup_slowdown_flips, and existing Track A flags (no Wave 5 collisions)."
        )
    else:
        mode_goal = (
            f"Mode: coop_std | Target Master WR: [{lo:.2f}, {hi:.2f}], Family Mixed WR [0.55, 0.75], "
            "Unwin <= 0.03, LuckTax [0.04, 0.15], R_fam = W_Mix/W_Master in [0.65, 0.90], "
            "Skill gap W_Master - W_Child >= 0.12.\n"
            "Allowed RuleSet knobs: total_chores (4..18), clock_length (2..10), chore_row_target (1..min(18,chores)), "
            "starting_toolbox_count + event_deck_tool_count <= 7 + max_aviel_in_play, box_time_flies, "
            "event_draw_on_clock_remaining, end_of_round_blocked_tax_threshold, starting_clutter_count (0..4), "
            "starting_blocked_count (0..2), setup_slowdown_flips, and existing Track A flags (no Wave 5 collisions)."
        )
    return (
        "# Preparing for Shabbat (Cooper Family Edition) — Stateless Tier 2 Design Brief\n"
        "- Physical box: 72 printed cards (4 Helpers, 12 Rooms, 18 Missions, 10 Tools, 18 Slow-Downs, 10 Clocks). "
        "Prefer ZERO-REPRINT setup or 1-line house-rule addenda (fiddliness <= 4; no printed card text conflicts).\n"
        "- Ages 6+ Simplicity Mandate: Every proposal must be VERY SIMPLE and teachable to a 6-year-old in 1 short sentence "
        "(`teach_sentence`, <= 22 words): zero bookkeeping, zero cross-turn memory, zero nested exceptions ('unless'/'except'), "
        "zero jargon, and at most 1 house-rule concept (fiddliness <= 2.0).\n"
        "- Audience: Cooper family, ages 6+, 15-20 min. Skill ladder: Child / Family (Mixed) / Master.\n"
        f"- {mode_goal}\n"
        "- Output STRICT JSON: {\"proposals\": [4-6 diverse items]}. "
        "Track A item: {\"id\", \"track\":\"A\", \"teach_sentence\", \"hypothesis\", \"patch\":{...}, \"space\":{knob:[vals...]}}. "
        "Track B item: {\"id\", \"track\":\"B\", \"teach_sentence\", \"hypothesis\", \"flag_name\", \"rule_spec\", \"required_features\":[...]}.\n"
    )


def build_prompt_packet(
    mode: str,
    ledger_path: Path | None,
    *,
    history_path: Path | None = None,
    max_tokens: int = 3800,
) -> str:
    """Build a stateless < 4,000-token LLM prompt packet from ledger.jsonl & proposal_history.jsonl."""
    if mode not in ALLOWED_MODES:
        raise ValueError(f"Invalid mode: {mode!r} (expected one of {sorted(ALLOWED_MODES)})")
    token_cap = min(int(max_tokens), 3950)
    if token_cap < 600:
        raise ValueError(f"max_tokens too small: {max_tokens}")

    raw_rows = _read_jsonl_lenient(ledger_path)
    valid_rows: list[dict[str, Any]] = []
    for r in raw_rows:
        if r.get("mode") != mode:
            continue
        try:
            validate_scorecard_row(r)
        except ValueError:
            continue
        valid_rows.append(r)

    ranked = rank_candidates(valid_rows) if valid_rows else []
    passers = [r for r in ranked if r.get("gates", {}).get("passed")]
    near_feasible = [r for r in ranked if not r.get("gates", {}).get("passed")]

    champion = passers[0] if passers else (near_feasible[0] if near_feasible else None)
    pareto_front = [r for r in passers if r.get("pareto_rank") == 1][:4]
    if not pareto_front and passers:
        pareto_front = passers[:3]
    selected_near = near_feasible[:3]

    # Gather deduplicated 1-line rejected lessons from history + failed ledger rows
    lessons: list[str] = []
    seen_lesson_keys: set[str] = set()
    for h in _read_jsonl_lenient(history_path):
        if h.get("mode") not in (None, mode):
            continue
        if h.get("status") == "REJECTED":
            reasons = h.get("reasons", [])
            r_str = "; ".join(str(x) for x in reasons[:2]) if isinstance(reasons, list) else str(reasons)
            key = r_str.lower()[:60]
            if key and key not in seen_lesson_keys:
                seen_lesson_keys.add(key)
                lessons.append(f"- {h.get('id', '?')}: {r_str[:120]}")
    for nf in near_feasible:
        failed = nf.get("gates", {}).get("failed", [])
        f_key = ",".join(sorted(str(x) for x in failed))
        if f_key and f_key not in seen_lesson_keys:
            seen_lesson_keys.add(f_key)
            lessons.append(f"- {nf.get('id', '?')} failed gates [{f_key}] (tcheb={nf.get('tchebycheff_loss')})")

    brief = _design_brief_block(mode)

    def _assemble(p_list: list[dict[str, Any]], nf_list: list[dict[str, Any]], l_list: list[str]) -> str:
        parts = [brief]
        parts.append("## Current Champion")
        if champion is not None:
            parts.append(_compact_card_for_prompt(champion))
        else:
            parts.append("None evaluated yet for this mode.")

        parts.append("\n## Pareto Front Scorecards")
        if p_list:
            for row in p_list:
                parts.append(_compact_card_for_prompt(row))
        else:
            parts.append("None passing all hard gates yet.")

        parts.append("\n## Top Near-Feasible Candidates")
        if nf_list:
            for row in nf_list:
                parts.append(_compact_card_for_prompt(row))
        else:
            parts.append("None.")

        parts.append("\n## Lessons From Rejected / Failed Families")
        if l_list:
            parts.extend(l_list)
        else:
            parts.append("- None yet.")

        parts.append(
            "\n## Request\n"
            "Propose 4-6 diverse, non-duplicate hypotheses addressing the weakest pillar or failed hard gate above. "
            "Return ONLY valid JSON."
        )
        return "\n".join(parts) + "\n"

    # Dynamically trim to guarantee strictly < token_cap (< 4,000 tokens)
    cur_p = list(pareto_front)
    cur_nf = list(selected_near)
    cur_l = list(lessons[:8])

    packet = _assemble(cur_p, cur_nf, cur_l)
    while estimate_text_tokens(packet) >= token_cap:
        if cur_l:
            cur_l.pop()
        elif cur_nf:
            cur_nf.pop()
        elif len(cur_p) > 1:
            cur_p.pop()
        else:
            break
        packet = _assemble(cur_p, cur_nf, cur_l)

    if estimate_text_tokens(packet) >= 4000:
        # Hard safety truncation preserving clean lines
        max_chars = int(3950 * 3.2) - 40
        packet = packet[:max_chars].rsplit("\n", 1)[0] + "\n"
    return packet


def _allowed_keys_for_mode(mode: str) -> set[str]:
    if mode == "1v3_gremlin":
        return set(GREM_BASELINE.keys())
    return set(COOP_BASELINE.keys()) | {"starting_clutter_count", "starting_blocked_count"}


def canonical_track_a_signature(
    mode: str,
    patch: dict[str, Any],
    space: dict[str, list[Any]],
) -> str:
    """Order-invariant SHA-256 signature of a Track A proposal's canonical expanded grid."""
    base = _default_base_config(mode)
    patched = dict(base)
    patched.update(patch)
    grid = expand_and_canonicalize_grid(mode, space, base_cfg=patched)
    hashes = sorted(config_hash(mode, c) for c in grid)
    payload = json.dumps({"mode": mode, "grid_hashes": hashes}, separators=(",", ":"))
    return hashlib.sha256(payload.encode("utf-8")).hexdigest()


def _diagnose_invalid_config(mode: str, cfg: dict[str, Any], manifest: dict[str, Any]) -> list[str]:
    reasons: list[str] = []
    if mode == "1v3_gremlin":
        rh = cfg.get("rhythm")
        gp = cfg.get("grem_plays")
        if (rh == "end2" and gp != 2) or (rh == "end3" and gp != 3):
            reasons.append(f"non_canonical_gremlin_pair(rhythm={rh!r}, grem_plays={gp!r})")
        if not _is_valid_config(mode, cfg, manifest) and not reasons:
            reasons.append("gremlin_config_out_of_bounds")
        return reasons

    st = cfg.get("starting_toolbox_count")
    et = cfg.get("event_deck_tool_count")
    ma = cfg.get("max_aviel_in_play", 3)
    if (
        isinstance(st, int) and not isinstance(st, bool)
        and isinstance(et, int) and not isinstance(et, bool)
        and isinstance(ma, int) and not isinstance(ma, bool)
        and st + et > 7 + ma
    ):
        reasons.append(f"inventory_overflow(start_tools={st}+ev_tools={et} > 7+max_aviel={ma})")
    c_slots = cfg.get("starting_clutter_slots", [])
    b_slots = cfg.get("starting_blocked_slots", [])
    if isinstance(c_slots, list) and isinstance(b_slots, list) and (set(c_slots) & set(b_slots)):
        reasons.append("overlapping_clutter_and_blocked_slots")
    sup = check_model_support(mode, cfg, manifest)
    if sup["status"] == "COLLIDING_FEATURES":
        reasons.append("feature_collision:" + ",".join(sup["colliding"]))
    if not _is_valid_config(mode, cfg, manifest) and not reasons:
        reasons.append("coop_config_out_of_bounds")
    return reasons


def validate_proposal_batch(
    mode: str,
    proposals_raw: Any,
    *,
    ledger_path: Path | None = None,
    history_path: Path | None = None,
    allow_reprint: bool = False,
    max_fiddliness: float = 4.0,
    require_simple: bool = False,
) -> dict[str, Any]:
    """Validate an LLM batch of Track A / Track B proposals strictly BEFORE invoking C++."""
    if mode not in ALLOWED_MODES:
        raise ValueError(f"Invalid mode: {mode!r} (expected one of {sorted(ALLOWED_MODES)})")

    if isinstance(proposals_raw, dict) and "proposals" in proposals_raw:
        proposals = proposals_raw["proposals"]
    else:
        proposals = proposals_raw
    if not isinstance(proposals, list):
        raise ValueError("Proposals payload must be a JSON list or {\"proposals\": [...]}")

    allowed_keys = _allowed_keys_for_mode(mode)
    manifest = _load_default_manifest(mode)
    base_default = _default_base_config(mode)

    known_ids: set[str] = set()
    known_canon_hashes: set[str] = set()
    known_track_b_flags: set[str] = set()

    for row in _read_jsonl_lenient(ledger_path):
        rid = row.get("id")
        if isinstance(rid, str):
            known_ids.add(rid)

    for rec in _read_jsonl_lenient(history_path):
        if rec.get("mode") not in (None, mode):
            continue
        rid = rec.get("id")
        if isinstance(rid, str) and rec.get("status") in ("EVALUATED", "NEEDS_CPP_PATCH"):
            known_ids.add(rid)
        ch = rec.get("canonical_hash")
        if isinstance(ch, str) and rec.get("status") == "EVALUATED":
            known_canon_hashes.add(ch)
        fn = rec.get("flag_name")
        if isinstance(fn, str) and rec.get("status") == "NEEDS_CPP_PATCH":
            known_track_b_flags.add(fn)

    seen_batch_ids: set[str] = set()
    seen_batch_canon: set[str] = set()
    seen_batch_flags: set[str] = set()

    accepted_a: list[dict[str, Any]] = []
    track_b_pending: list[dict[str, Any]] = []
    rejected: list[dict[str, Any]] = []

    for idx, item in enumerate(proposals):
        if not isinstance(item, dict):
            rejected.append({"id": f"item_{idx}", "reasons": ["proposal_not_object"]})
            continue

        pid = item.get("id")
        track = item.get("track")
        hyp = item.get("hypothesis")
        reasons: list[str] = []

        if not isinstance(pid, str) or not PROPOSAL_ID_RE.match(pid):
            reasons.append("missing_or_invalid_id")
            pid_label = str(pid) if isinstance(pid, str) and pid else f"item_{idx}"
        else:
            pid_label = pid

        if track not in ("A", "B"):
            reasons.append(f"invalid_track({track!r}; expected 'A' or 'B')")

        if not isinstance(hyp, str) or not hyp.strip():
            reasons.append("missing_or_empty_hypothesis")
        elif len(hyp) > 400:
            reasons.append("hypothesis_too_long(>400 chars)")

        if pid_label in seen_batch_ids:
            reasons.append(f"duplicate_proposal_id_in_batch({pid_label})")
        elif pid_label in known_ids:
            reasons.append(f"duplicate_proposal_id_in_history({pid_label})")

        if reasons:
            rejected.append({"id": pid_label, "track": track, "reasons": reasons})
            continue

        if track == "B":
            flag_name = item.get("flag_name")
            rule_spec = item.get("rule_spec")
            req_feats = item.get("required_features")
            if not isinstance(flag_name, str) or not FLAG_NAME_RE.match(flag_name):
                reasons.append("invalid_or_missing_flag_name")
            elif flag_name in allowed_keys:
                reasons.append(f"flag_name_already_exists_in_baseline({flag_name})")
            elif flag_name in seen_batch_flags or flag_name in known_track_b_flags:
                reasons.append(f"duplicate_track_b_flag_name({flag_name})")
            if not isinstance(rule_spec, str) or len(rule_spec.strip()) < 10:
                reasons.append("missing_or_too_short_rule_spec")
            if not isinstance(req_feats, list) or not req_feats or not all(
                isinstance(x, str) and x.strip() for x in req_feats
            ):
                reasons.append("missing_or_invalid_required_features")
            opt_space = item.get("space")
            if opt_space is not None:
                if not isinstance(opt_space, dict):
                    reasons.append("track_b_space_must_be_object")
                else:
                    for k, vs in opt_space.items():
                        if k != flag_name and k not in allowed_keys:
                            reasons.append(f"unknown_track_b_space_key({k})")
                        if not isinstance(vs, list) or not vs:
                            reasons.append(f"empty_space_values({k})")

            if require_simple:
                simp_reasons = check_proposal_simplicity(mode, item)
                if simp_reasons:
                    reasons.extend(simp_reasons)

            if reasons:
                rejected.append({"id": pid_label, "track": "B", "reasons": reasons})
                continue

            seen_batch_ids.add(pid_label)
            seen_batch_flags.add(str(flag_name))
            tb_entry: dict[str, Any] = {
                "id": pid_label,
                "mode": mode,
                "track": "B",
                "status": "NEEDS_CPP_PATCH",
                "hypothesis": hyp.strip(),
                "flag_name": flag_name,
                "rule_spec": rule_spec.strip(),
                "required_features": [str(x).strip() for x in req_feats],
                "space": opt_space or {},
                "required_files": [
                    "sim_cpp/src/ruleset.hpp" if mode != "1v3_gremlin" else "sim_cpp/src/gremlin_az.cpp",
                    "sim_cpp/src/engine.cpp" if mode != "1v3_gremlin" else "sim_cpp/src/gremlin_az.cpp",
                    "sim_cpp/src/features.cpp" if mode != "1v3_gremlin" else "sim_cpp/src/gremlin_az.cpp",
                ],
                "required_gates": ["bash scripts/check.sh", "python3 ombudsman/verify.py"],
            }
            if isinstance(item.get("teach_sentence"), str) and item["teach_sentence"].strip():
                tb_entry["teach_sentence"] = item["teach_sentence"].strip()
            track_b_pending.append(tb_entry)
            continue

        # ---- Track A pre-C++ validation ----
        patch = item.get("patch", {})
        space = item.get("space")
        if patch is None:
            patch = {}
        if not isinstance(patch, dict):
            reasons.append("patch_must_be_object")
        if not isinstance(space, dict) or not space:
            reasons.append("space_must_be_non_empty_object")

        if reasons:
            rejected.append({"id": pid_label, "track": "A", "reasons": reasons})
            continue

        for pk in patch:
            if pk not in allowed_keys:
                reasons.append(f"unknown_or_cross_mode_patch_key({pk})")

        try:
            validate_space_keys(mode, space)
        except ValueError as exc:
            reasons.append(f"invalid_space:{exc}")

        if reasons:
            rejected.append({"id": pid_label, "track": "A", "reasons": reasons})
            continue

        # Normalize patched baseline and check fixed-patch validity
        patched_raw = dict(base_default)
        patched_raw.update(patch)
        try:
            patched_norm = _normalize_config(mode, patched_raw)
        except ValueError as exc:
            rejected.append({"id": pid_label, "track": "A", "reasons": [f"invalid_patch_value:{exc}"]})
            continue

        patch_diag = _diagnose_invalid_config(mode, patched_norm, manifest)
        if patch_diag:
            rejected.append({"id": pid_label, "track": "A", "reasons": patch_diag})
            continue

        # Expand & canonicalize full Track A grid
        try:
            grid = expand_and_canonicalize_grid(mode, space, base_cfg=patched_norm)
        except ValueError as exc:
            rejected.append({"id": pid_label, "track": "A", "reasons": [f"grid_expansion_error:{exc}"]})
            continue

        if not grid:
            # Diagnose the first raw combination to produce an informative rejection reason
            sample = dict(patched_norm)
            for k, vs in space.items():
                sample[k] = vs[0]
            try:
                sample_norm = _normalize_config(mode, sample)
                diag = _diagnose_invalid_config(mode, sample_norm, manifest)
            except ValueError as exc:
                diag = [f"invalid_space_value:{exc}"]
            rejected.append({
                "id": pid_label,
                "track": "A",
                "reasons": diag or ["empty_valid_canonical_grid"],
            })
            continue

        # Check physical card reprint & fiddliness caps across the expanded grid
        ok_grid: list[dict[str, Any]] = []
        reprint_hits = 0
        fiddliness_hits = 0
        max_seen_fiddliness = 0.0
        for cfg in grid:
            cl = build_diff_checklist(mode, cfg)
            fid = compute_fiddliness(mode, cfg)
            max_seen_fiddliness = max(max_seen_fiddliness, float(fid["cost"]))
            if cl["reprint_required"] and not allow_reprint:
                reprint_hits += 1
                continue
            if float(fid["cost"]) > float(max_fiddliness):
                fiddliness_hits += 1
                continue
            ok_grid.append(cfg)

        if not ok_grid:
            if reprint_hits > 0:
                reasons.append("reprint_required(card_text_conflict; pass --allow-reprint to permit)")
            if fiddliness_hits > 0:
                reasons.append(f"fiddliness_exceeded(cost={max_seen_fiddliness:.1f} > max={max_fiddliness:.1f})")
            rejected.append({"id": pid_label, "track": "A", "reasons": reasons})
            continue

        canon_sig = hashlib.sha256(
            json.dumps(
                {"mode": mode, "grid_hashes": sorted(config_hash(mode, c) for c in ok_grid)},
                separators=(",", ":"),
            ).encode("utf-8")
        ).hexdigest()

        if canon_sig in seen_batch_canon:
            rejected.append({
                "id": pid_label,
                "track": "A",
                "reasons": ["duplicate_canonical_proposal_in_batch"],
            })
            continue
        if canon_sig in known_canon_hashes:
            rejected.append({
                "id": pid_label,
                "track": "A",
                "reasons": ["duplicate_canonical_proposal_in_history"],
            })
            continue

        if require_simple:
            simp_reasons = check_proposal_simplicity(
                mode,
                item,
                grid_cfgs=ok_grid,
                max_fiddliness=min(float(max_fiddliness), 2.0),
            )
            if simp_reasons:
                rejected.append({
                    "id": pid_label,
                    "track": "A",
                    "reasons": simp_reasons,
                })
                continue

        seen_batch_ids.add(pid_label)
        seen_batch_canon.add(canon_sig)
        ta_entry: dict[str, Any] = {
            "id": pid_label,
            "mode": mode,
            "track": "A",
            "hypothesis": hyp.strip(),
            "patch": patch,
            "patched_base": patched_norm,
            "space": space,
            "canonical_grid_size": len(ok_grid),
            "canonical_hash": canon_sig,
        }
        if isinstance(item.get("teach_sentence"), str) and item["teach_sentence"].strip():
            ta_entry["teach_sentence"] = item["teach_sentence"].strip()
        accepted_a.append(ta_entry)

    return {
        "mode": mode,
        "total": len(proposals),
        "accepted_track_a": accepted_a,
        "track_b_pending": track_b_pending,
        "rejected": rejected,
        "summary": {
            "accepted_a": len(accepted_a),
            "track_b": len(track_b_pending),
            "rejected": len(rejected),
        },
    }


def run_proposal_batch(
    mode: str,
    proposals_raw: Any,
    out_dir: Path,
    *,
    ledger_path: Path,
    history_path: Path,
    backend: str = "cpp",
    model_path: str | None = None,
    threads: int = 4,
    seed: int = 42,
    allow_reprint: bool = False,
    max_fiddliness: float = 4.0,
    require_simple: bool = False,
    force_warmstart: bool = False,
    max_stage2: int = 12,
    max_stage3: int = 6,
    max_stage4: int = 3,
) -> dict[str, Any]:
    """Validate and dispatch an LLM proposal batch through tier1_opt.py + ledger.jsonl."""
    out_dir.mkdir(parents=True, exist_ok=True)
    validation = validate_proposal_batch(
        mode,
        proposals_raw,
        ledger_path=ledger_path,
        history_path=history_path,
        allow_reprint=allow_reprint,
        max_fiddliness=max_fiddliness,
        require_simple=require_simple,
    )

    # Record rejected proposals without invoking C++ or Tier 1
    for rej in validation["rejected"]:
        _append_jsonl(history_path, {
            "id": rej["id"],
            "mode": mode,
            "track": rej.get("track"),
            "status": "REJECTED",
            "reasons": rej["reasons"],
        })

    # Write Track B handoff specs without invoking C++
    track_b_dir = out_dir / "track_b"
    for tb in validation["track_b_pending"]:
        track_b_dir.mkdir(parents=True, exist_ok=True)
        (track_b_dir / f"{tb['id']}_spec.json").write_text(json.dumps(tb, indent=2) + "\n", encoding="utf-8")
        _append_jsonl(history_path, {
            "id": tb["id"],
            "mode": mode,
            "track": "B",
            "status": "NEEDS_CPP_PATCH",
            "flag_name": tb["flag_name"],
            "hypothesis": tb["hypothesis"],
        })

    executed_stages: set[str] = set()
    evaluated_runs: list[dict[str, Any]] = []
    appended_ids: list[str] = []

    for prop in validation["accepted_track_a"]:
        pid = prop["id"]
        run_dir = out_dir / "runs" / pid
        run_dir.mkdir(parents=True, exist_ok=True)
        if backend == "cpp":
            mp = model_path or str(DEFAULT_GREM_MODEL if mode == "1v3_gremlin" else DEFAULT_COOP_MODEL)
            evaluator: Any = CppEvaluator(mode, mp, run_dir, threads=threads)
        else:
            evaluator = DefaultMockEvaluator(mode)

        t1_summary = run_tier1_opt(
            mode,
            prop["space"],
            run_dir,
            evaluator=evaluator,
            base_cfg=prop["patched_base"],
            max_stage2=max_stage2,
            max_stage3=max_stage3,
            max_stage4=max_stage4,
            seed=seed,
            append_ledger_path=None,
            force_warmstart=force_warmstart,
        )

        # Collect executed stages from stage_logs.json for top-level Ombudsman Probe 3 audit
        sl_path = Path(t1_summary["stage_logs_path"])
        if sl_path.is_file():
            sl_data = json.loads(sl_path.read_text(encoding="utf-8"))
            if isinstance(sl_data, dict):
                executed_stages.update(sl_data.keys())

        finalists = t1_summary.get("finalists", [])
        top_sc_id: str | None = None
        top_passed = False
        top_tcheb: float | None = None

        for rank_idx, fe in enumerate(finalists):
            sc = fe.get("scorecard")
            if not isinstance(sc, dict):
                continue
            sc_copy = dict(sc)
            ch = str(fe.get("config_hash", ""))[:6]
            sc_copy["id"] = f"{pid[:20]}_{ch}" if rank_idx > 0 else f"{pid[:26]}"
            validate_scorecard_row(sc_copy)
            if estimate_tokens(sc_copy) >= 400:
                raise ValueError(f"Scorecard {sc_copy['id']} exceeded 400 tokens")
            append_ledger(ledger_path, sc_copy)
            appended_ids.append(sc_copy["id"])
            if rank_idx == 0:
                top_sc_id = sc_copy["id"]
                top_passed = bool(sc_copy.get("gates", {}).get("passed", False))
                top_tcheb = float(sc_copy.get("tchebycheff_loss", 1e9))

        # Generate physical card & rulebook diff checklist for top finalist
        if finalists:
            top_cfg = finalists[0]["config"]
            cl = build_diff_checklist(mode, top_cfg)
            (run_dir / "diff_checklist.json").write_text(json.dumps(cl, indent=2) + "\n", encoding="utf-8")
            (run_dir / "diff_checklist.md").write_text(format_markdown(cl), encoding="utf-8")

        _append_jsonl(history_path, {
            "id": pid,
            "mode": mode,
            "track": "A",
            "status": "EVALUATED",
            "hypothesis": prop["hypothesis"],
            "canonical_hash": prop["canonical_hash"],
            "top_scorecard_id": top_sc_id,
            "gates_passed": top_passed,
            "tchebycheff_loss": top_tcheb,
        })
        evaluated_runs.append({
            "id": pid,
            "canonical_hash": prop["canonical_hash"],
            "total_grid_size": t1_summary["total_grid_size"],
            "stage1_evaluated": t1_summary["stage1_evaluated"],
            "finalists_count": len(finalists),
            "top_scorecard_id": top_sc_id,
            "gates_passed": top_passed,
            "tchebycheff_loss": top_tcheb,
        })

    stage_logs_path: str | None = None
    if executed_stages:
        stage_logs_path = str(_write_stage_logs(out_dir, sorted(executed_stages)))

    batch_summary = {
        "mode": mode,
        "backend": backend,
        "evaluated_track_a": len(evaluated_runs),
        "track_b_handoffs": len(validation["track_b_pending"]),
        "rejected": len(validation["rejected"]),
        "appended_ledger_ids": appended_ids,
        "runs": evaluated_runs,
        "rejected_details": validation["rejected"],
        "stage_logs_path": stage_logs_path,
    }
    (out_dir / "batch_summary.json").write_text(json.dumps(batch_summary, indent=2) + "\n", encoding="utf-8")
    return batch_summary


# ---------------------------------------------------------------------------
# Ring 3 Blind Agent Playtester Orchestrator
# ---------------------------------------------------------------------------

def _parse_seed_range(spec: str) -> tuple[int, int]:
    parts = [p.strip() for p in spec.split(",")]
    if len(parts) != 2:
        raise ValueError(f"Seed range must be 'start,end', got {spec!r}")
    s0, s1 = int(parts[0]), int(parts[1])
    if s0 > s1 or s0 < 1:
        raise ValueError(f"Invalid seed range: {s0}..{s1}")
    if not (s1 < VAULT_SEED_MIN or s0 > VAULT_SEED_MAX):
        raise ValueError(f"Seed range {s0}..{s1} overlaps sealed Ombudsman vault {VAULT_SEED_MIN}..{VAULT_SEED_MAX}")
    return s0, s1


def _build_blind_brief_markdown(
    *,
    candidate_id: str,
    coop_cfg: dict[str, Any],
    grem_cfg: dict[str, Any],
    coop_cfg_path: Path,
    grem_cfg_path: Path,
    grem_model_path: Path,
    coop_seeds: list[int],
    grem_games: list[dict[str, Any]],
    out_dir: Path,
    advertised_feel: str,
) -> str:
    coop_diff = build_diff_checklist("coop_std", coop_cfg)
    grem_diff = build_diff_checklist("1v3_gremlin", grem_cfg)

    def _diff_bullets(cl: dict[str, Any]) -> str:
        items = cl["setup_only"] + cl["house_rules"] + cl["card_conflicts"]
        if not items:
            return "- Identical to the printed Wave 10 rulebook baseline."
        return "\n".join(
            f"- `{it['field']}` changed from `{it['baseline']}` to `{it['candidate']}`"
            for it in items
        )

    c_lines = [
        f"  - Seed `{s}`: `./sim_cpp/build/shabbat_lab text-play --ruleset-json {coop_cfg_path} --seed {s} --session {out_dir}/sessions/coop_{s}.sess`"
        f" (step moves with `--session {out_dir}/sessions/coop_{s}.sess --move <ID>`)"
        for s in coop_seeds
    ]
    g_lines = [
        f"  - Game {idx + 1} (Seed `{g['seed']}`, play as **{g['side'].upper()}**): "
        f"`./sim_cpp/build/shabbat_gremlin_az --text-play --config-json {grem_cfg_path} --seed {g['seed']} "
        f"--side {g['side']} --model {grem_model_path} --ai-sims 60 --session {out_dir}/sessions/grem_{idx + 1}_{g['side']}_{g['seed']}.sess`"
        f" (step moves with `--session ... --move <ID>`)"
        for idx, g in enumerate(grem_games)
    ]

    return (
        f"# Blind Playtester Brief — Candidate `{candidate_id}`\n\n"
        "You are a **strictly blind human-like playtester** evaluating a tabletop family game via text CLI.\n"
        "- **STRICT BLINDNESS RULE:** Do NOT read any source code, scripts, tests, or any directory other than this brief and your session files. "
        "Judge the game solely from the plain-English rules below and what happens during play.\n\n"
        "## Advertised Feel (Claim to Reality-Check)\n"
        f"{advertised_feel}\n\n"
        "## Plain-English Rules Summary\n"
        "### Mode 1: Cooperative (4 Helpers vs. Friday Sunset)\n"
        f"- **Goal:** Finish all **{coop_cfg.get('total_chores', 15)} Missions** before *Shabbat Begins!* flips on the **{coop_cfg.get('clock_length', 6)}-card Clock**.\n"
        "- **Board:** 3x3 grid of rooms across 4 Zones (`K`=Kitchen, `D`=Downstairs Balagan, `T`=Table, `U`=Upstairs). "
        "Rooms are `CLR` (Clear), `CLU` (Cluttered/sideways), or `BLK` (Red Blocked).\n"
        "- **Helpers & Turn Order:** Abba (A, TL), Nael (N, TR), Mommy (M, BR), Mekimi (K, BL). Each turn: up to **2 Actions**, then flip Event card(s).\n"
        "  - **Abba:** Unblocks `BLK` rooms alone (1 Action); while standing in a `CLU` room, Slow-Downs cannot flip it `BLK` (Clutter Guard).\n"
        "  - **Nael:** Sharing a `CLU` room with any teammate lets either finish a Team Chore there.\n"
        "  - **Mommy:** Once per turn, Pick Up or Deliver 1 Errand for **free** (0 Actions); can Pick Up/Deliver in `CLU` rooms.\n"
        "  - **Mekimi:** Every Move jumps to ANY room on the 3x3 board.\n"
        "- **Actions (1 AP each):** Move orthogonally (or jump for Mekimi); Tidy `CLU`->`CLR` (1 Helper) or Unblock `BLK`->`CLR` (2+ Helpers or Abba); "
        "Complete Team Chore (2+ Helpers in matching `CLR` room, or `CLU` with Nael); Pick Up / Deliver Errand (`CLR`, or `CLU` on Mommy's turn); "
        "Free Handoff (0 AP between teammates in same room); Use Toolbox Tool from any room (`IC`=Ice Coffee clears 1-2 `CLU`, `SN`=Snack pulls 1 teammate to you, `AV`=Cousin Aviel shields next Clock Flip).\n"
        "- **Events & Friday Crunch:** At end of every Helper turn, flip **1** Event card when 4+ Clock cards remain face-down, or **2** Event cards when **3 or fewer** remain. "
        "Slow-Downs scan matching Zone L->R, T->B: first `CLU` -> `BLK`, else first `CLR` -> `CLU`. *Time Flies* triggers 1 immediate Clock Flip + Kitchen hit, then leaves the game. "
        "After Mekimi's turn, flip 1 Clock card (absorbed by `AV` shield if present).\n"
        "- **Candidate Changes vs. Printed Rules:**\n"
        f"{_diff_bullets(coop_diff)}\n\n"
        "### Mode 2: Friday Balagan Gremlin (1-vs-3)\n"
        f"- **Goal:** Team Shabbat (3 Helpers) wins by finishing **{grem_cfg.get('total_chores', 10)} Missions**. "
        f"The Gremlin (1 excluded Helper) wins if *Shabbat Begins!* flips on the **{grem_cfg.get('clock_len', 6)}-card Clock** OR **{grem_cfg.get('balagan_limit', 5)} rooms become Red Blocked** (Total Balagan).\n"
        f"- **Round Order:** 3 Team Helpers take normal turns (no Event flips; finishing a Team Chore refills 1 Tool up to 3 in Toolbox). "
        f"Then Gremlin plays **{grem_cfg.get('grem_plays', 3)} Slow-Down cards** from a 3-card hand (drawing back to 3 after each play), choosing any non-Blocked room in the card's Zone (Double Trouble hits chosen Zone + auto-scans 2nd Zone). "
        "After the Gremlin's turn, flip 1 Clock card.\n"
        "- **Candidate Changes vs. Printed Gremlin Rules:**\n"
        f"{_diff_bullets(grem_diff)}\n\n"
        "## Required Playtest Games (8 Total)\n"
        "Play every game to completion (`GAME_OVER` / `TEAM_WIN` / `GREMLIN_WIN`) by invoking the CLI commands below (use stdin piping or `--session` + `--move`):\n"
        "### Part A — 4 Cooperative Games\n"
        + "\n".join(c_lines)
        + "\n\n### Part B — 4 Alternating Gremlin 1v3 Games (2 as Team, 2 as Gremlin)\n"
        + "\n".join(g_lines)
        + "\n\n## Required Deliverables\n"
        f"1. Save game summaries/transcripts to `{out_dir}/blind_transcripts.json` (`{{\"coop_games\": [...], \"gremlin_games\": [...]}}`).\n"
        f"2. Write your 1-page qualitative **Playtester Report** to `{out_dir}/playtester_report.json` AND `{out_dir}/playtester_report.md` containing:\n"
        "   - `candidate_id` (string)\n"
        "   - `coop_games` (list of 4 completed games with `seed`, `outcome`, `rounds`, `done_chores`, `moves_taken`)\n"
        "   - `gremlin_games` (list of 4 alternating games with `seed`, `side`, `outcome`, `rounds`, `moves_taken`)\n"
        "   - `rulebook_vs_engine_mismatches` (non-empty list of findings — or explicit verification if none observed)\n"
        "   - `claim_vs_reality` (non-empty list comparing gameplay feel to the advertised claim)\n"
        "   - `biggest_ai_disagreements` (non-empty list of key tactical divergences or surprising opponent/AI plays)\n"
        "   - `friction_flags` (non-empty list of confusing, tedious, or unfair moments)\n"
    )


def prepare_ring3_playtest(
    out_dir: Path,
    *,
    candidate_id: str = "wave10_finalist",
    coop_cfg: dict[str, Any] | None = None,
    grem_cfg: dict[str, Any] | None = None,
    coop_seed_range: tuple[int, int] = (7001, 7004),
    grem_seed_range: tuple[int, int] = (7001, 7004),
    coop_model: Path = DEFAULT_COOP_MODEL,
    grem_model: Path = DEFAULT_GREM_MODEL,
    backend: str = "cpp",
    threads: int = 4,
    advertised_feel: str | None = None,
) -> dict[str, Any]:
    """Create strictly blind Ring 3 playtest brief + sealed MAZ2 paired reference."""
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "sessions").mkdir(parents=True, exist_ok=True)
    ref_dir = out_dir / "reference_maz2"
    ref_dir.mkdir(parents=True, exist_ok=True)

    c_cfg = _normalize_config("coop_std", dict(coop_cfg) if coop_cfg is not None else _default_base_config("coop_std"))
    g_cfg = _normalize_config("1v3_gremlin", dict(grem_cfg) if grem_cfg is not None else _default_base_config("1v3_gremlin"))

    coop_cfg_path = out_dir / "candidate_coop.json"
    grem_cfg_path = out_dir / "candidate_grem.json"
    coop_cfg_path.write_text(json.dumps(c_cfg, indent=2) + "\n", encoding="utf-8")
    grem_cfg_path.write_text(json.dumps(g_cfg, indent=2) + "\n", encoding="utf-8")

    c0, c1 = coop_seed_range
    g0, g1 = grem_seed_range
    coop_seeds = list(range(c0, c1 + 1))
    grem_seeds = list(range(g0, g1 + 1))
    grem_games = [
        {"seed": s, "side": "team" if idx < (len(grem_seeds) + 1) // 2 else "gremlin"}
        for idx, s in enumerate(grem_seeds)
    ]

    ref_path = ref_dir / "coop_master_ref.json"
    if backend == "cpp":
        if not coop_model.is_file():
            raise ValueError(f"Co-op model not found: {coop_model}")
        proc = subprocess.run(
            [
                str(SHABBAT_LAB),
                "eval",
                "--ruleset-json", str(coop_cfg_path),
                "--policy", "master",
                "--model", str(coop_model),
                "--sims", "400",
                "--expectimax", "1",
                "--trace-metrics", "1",
                "--spare-tiebreak", "1",
                "--seed-start", str(c0),
                "--seed-end", str(c1),
                "--threads", str(threads),
                "--out", str(ref_path),
            ],
            cwd=str(REPO_ROOT),
            capture_output=True,
            text=True,
            check=False,
        )
        if proc.returncode != 0:
            raise RuntimeError(f"MAZ2 reference eval failed ({proc.returncode}): {proc.stderr}\n{proc.stdout}")
    else:
        mock_rows = [
            {
                "seed": s,
                "won": (idx != 2),
                "rounds_played": 6,
                "missions_done": int(c_cfg.get("total_chores", 15)) if idx != 2 else int(c_cfg.get("total_chores", 15)) - 2,
                "v_r": [0.75, 0.78, 0.80, 0.84, 0.88, 0.92] if idx != 2 else [0.55, 0.45, 0.35, 0.25, 0.15, 0.10],
            }
            for idx, s in enumerate(coop_seeds)
        ]
        ref_path.write_text(json.dumps({"mode": "coop_std", "rows": mock_rows}, indent=2) + "\n", encoding="utf-8")

    feel_text = advertised_feel or (
        "- Co-op Standard: Balanced family challenge (~80-95% experienced win rate, tense nail-biter final rounds under Friday Crunch).\n"
        "- Gremlin 1v3: Playful cat-and-mouse tug-of-war where both Team Shabbat and the Gremlin have meaningful tactical turns."
    )
    brief_md = _build_blind_brief_markdown(
        candidate_id=candidate_id,
        coop_cfg=c_cfg,
        grem_cfg=g_cfg,
        coop_cfg_path=coop_cfg_path,
        grem_cfg_path=grem_cfg_path,
        grem_model_path=grem_model,
        coop_seeds=coop_seeds,
        grem_games=grem_games,
        out_dir=out_dir,
        advertised_feel=feel_text,
    )
    # Belt-and-suspenders leak check on generated brief
    brief_lower = brief_md.lower()
    for pat in BLIND_LEAK_PATTERNS:
        if pat in brief_lower:
            raise RuntimeError(f"Internal error: blind brief accidentally included forbidden pattern {pat!r}")
    brief_path = out_dir / "blind_brief.md"
    brief_path.write_text(brief_md, encoding="utf-8")

    manifest = {
        "candidate_id": candidate_id,
        "coop_config": str(coop_cfg_path),
        "grem_config": str(grem_cfg_path),
        "coop_games": [{"seed": s} for s in coop_seeds],
        "gremlin_games": grem_games,
        "blind_brief": str(brief_path),
        "sealed_reference": str(ref_path),
    }
    (out_dir / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return manifest


def compare_ring3_playtest(prep_dir: Path, transcripts_path: Path, out_path: Path | None = None) -> dict[str, Any]:
    """Compare blind playtester Co-op games against sealed MAZ2 reference on exact same seeds."""
    ref_path = prep_dir / "reference_maz2" / "coop_master_ref.json"
    if not ref_path.is_file():
        raise FileNotFoundError(f"Sealed reference not found: {ref_path}")
    ref_data = json.loads(ref_path.read_text(encoding="utf-8"))
    ref_by_seed: dict[int, dict[str, Any]] = {int(r["seed"]): r for r in ref_data.get("rows", [])}

    tr_data = json.loads(transcripts_path.read_text(encoding="utf-8"))
    coop_games = tr_data.get("coop_games", [])
    grem_games = tr_data.get("gremlin_games", [])

    paired: list[dict[str, Any]] = []
    for g in coop_games:
        s = int(g["seed"])
        ref = ref_by_seed.get(s)
        if ref is None:
            continue
        blind_won = str(g.get("outcome", "")).upper() == "WON"
        ai_won = bool(ref.get("won", False))
        v_r = [float(x) for x in ref.get("v_r", [])] if isinstance(ref.get("v_r"), list) else []
        ai_v0 = v_r[0] if v_r else (1.0 if ai_won else 0.0)
        ai_min_v = min(v_r) if v_r else ai_v0
        max_swing = max((abs(v_r[i] - v_r[i - 1]) for i in range(1, len(v_r))), default=0.0)
        ai_rounds = int(ref.get("rounds_played", ref.get("rounds", 0)))
        ai_done = ref.get("missions_done", ref.get("done_chores"))
        # Divergence score: outcome flip dominates, weighted by AI confidence + round delta
        outcome_gap = 1.0 if blind_won != ai_won else 0.0
        conf_weight = abs(ai_v0 - (1.0 if blind_won else 0.0))
        round_delta = abs(int(g.get("rounds", 0)) - ai_rounds)
        div_score = round(outcome_gap * (1.0 + conf_weight) + 0.15 * round_delta + 0.25 * max_swing, 4)
        paired.append({
            "seed": s,
            "blind_outcome": "WON" if blind_won else "LOST",
            "maz2_outcome": "WON" if ai_won else "LOST",
            "outcome_disagreement": blind_won != ai_won,
            "blind_rounds": int(g.get("rounds", 0)),
            "maz2_rounds": ai_rounds,
            "blind_done_chores": g.get("done_chores"),
            "maz2_done_chores": ai_done,
            "maz2_v0": round(ai_v0, 4),
            "maz2_min_v": round(ai_min_v, 4),
            "maz2_max_round_swing": round(max_swing, 4),
            "divergence_score": div_score,
            "blind_notes": str(g.get("notes", "")),
        })

    paired.sort(key=lambda x: (-x["divergence_score"], x["seed"]))

    grem_summary = {
        "total": len(grem_games),
        "as_team": sum(1 for g in grem_games if g.get("side") == "team"),
        "as_gremlin": sum(1 for g in grem_games if g.get("side") == "gremlin"),
        "as_team_wins": sum(1 for g in grem_games if g.get("side") == "team" and g.get("outcome") == "TEAM_WIN"),
        "as_gremlin_wins": sum(1 for g in grem_games if g.get("side") == "gremlin" and g.get("outcome") == "GREMLIN_WIN"),
    }

    result = {
        "coop_paired_count": len(paired),
        "blind_coop_wins": sum(1 for p in paired if p["blind_outcome"] == "WON"),
        "maz2_coop_wins": sum(1 for p in paired if p["maz2_outcome"] == "WON"),
        "top_divergences": paired[:3],
        "all_paired_coop": paired,
        "gremlin_count": len(grem_games),
        "gremlin_summary": grem_summary,
    }
    if out_path is not None:
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    return result


def validate_playtester_report(
    report: Any,
    *,
    min_coop_games: int = 4,
    min_grem_games: int = 4,
) -> dict[str, Any]:
    """Validate Ring 3 Playtester Report structure, coverage, alternation, and blindness."""
    if not isinstance(report, dict):
        raise ValueError("Playtester report must be a JSON object")

    cid = report.get("candidate_id")
    if not isinstance(cid, str) or not cid.strip():
        raise ValueError("Playtester report missing non-empty 'candidate_id'")

    coop_games = report.get("coop_games")
    if not isinstance(coop_games, list) or len(coop_games) < min_coop_games:
        raise ValueError(f"Playtester report requires >= {min_coop_games} coop_games, got {len(coop_games) if isinstance(coop_games, list) else type(coop_games).__name__}")
    for i, g in enumerate(coop_games):
        if not isinstance(g, dict):
            raise ValueError(f"coop_games[{i}] must be an object")
        s = g.get("seed")
        if not isinstance(s, int) or isinstance(s, bool):
            raise ValueError(f"coop_games[{i}].seed must be int")
        if VAULT_SEED_MIN <= s <= VAULT_SEED_MAX:
            raise ValueError(f"coop_games[{i}] uses sealed Ombudsman vault seed {s}")
        if g.get("outcome") not in ("WON", "LOST"):
            raise ValueError(f"coop_games[{i}].outcome must be 'WON' or 'LOST', got {g.get('outcome')!r}")
        if not isinstance(g.get("rounds"), int) or isinstance(g.get("rounds"), bool) or g["rounds"] < 1:
            raise ValueError(f"coop_games[{i}].rounds must be int >= 1")
        if not isinstance(g.get("moves_taken"), int) or isinstance(g.get("moves_taken"), bool) or g["moves_taken"] < 1:
            raise ValueError(f"coop_games[{i}].moves_taken must be int >= 1")

    grem_games = report.get("gremlin_games")
    if not isinstance(grem_games, list) or len(grem_games) < min_grem_games:
        raise ValueError(f"Playtester report requires >= {min_grem_games} gremlin_games, got {len(grem_games) if isinstance(grem_games, list) else type(grem_games).__name__}")
    sides_seen: set[str] = set()
    for i, g in enumerate(grem_games):
        if not isinstance(g, dict):
            raise ValueError(f"gremlin_games[{i}] must be an object")
        s = g.get("seed")
        if not isinstance(s, int) or isinstance(s, bool):
            raise ValueError(f"gremlin_games[{i}].seed must be int")
        if VAULT_SEED_MIN <= s <= VAULT_SEED_MAX:
            raise ValueError(f"gremlin_games[{i}] uses sealed Ombudsman vault seed {s}")
        side = g.get("side")
        if side not in ("team", "gremlin"):
            raise ValueError(f"gremlin_games[{i}].side must be 'team' or 'gremlin', got {side!r}")
        sides_seen.add(side)
        if g.get("outcome") not in ("TEAM_WIN", "GREMLIN_WIN"):
            raise ValueError(f"gremlin_games[{i}].outcome must be 'TEAM_WIN' or 'GREMLIN_WIN', got {g.get('outcome')!r}")
        if not isinstance(g.get("moves_taken"), int) or isinstance(g.get("moves_taken"), bool) or g["moves_taken"] < 1:
            raise ValueError(f"gremlin_games[{i}].moves_taken must be int >= 1")

    if min_grem_games >= 2 and sides_seen != {"team", "gremlin"}:
        raise ValueError(f"gremlin_games must alternate both 'team' and 'gremlin' sides, saw only {sorted(sides_seen)}")

    for sec in REQUIRED_PLAYTEST_SECTIONS:
        val = report.get(sec)
        if not isinstance(val, list) or len(val) == 0 or not all(isinstance(x, str) and x.strip() for x in val):
            raise ValueError(f"Playtester report missing or empty required section '{sec}' (must be non-empty list of strings)")

    serialized_lower = json.dumps(report).lower()
    for pat in BLIND_LEAK_PATTERNS:
        if pat in serialized_lower:
            raise ValueError(f"Blindness violation: report leaks forbidden internal marker {pat!r}")

    return {
        "ok": True,
        "candidate_id": cid,
        "coop_games": len(coop_games),
        "gremlin_games": len(grem_games),
        "gremlin_sides": sorted(sides_seen),
        "sections_verified": list(REQUIRED_PLAYTEST_SECTIONS),
    }


# ---------------------------------------------------------------------------
# CLI Entrypoint
# ---------------------------------------------------------------------------

def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Tier 2 Stateless Game-Design Loop & Ring 3 Playtester Harness")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_prompt = sub.add_parser("build-prompt", help="Generate stateless < 4,000-token LLM prompt packet")
    p_prompt.add_argument("--mode", required=True, choices=sorted(ALLOWED_MODES))
    p_prompt.add_argument("--ledger", required=True, type=Path)
    p_prompt.add_argument("--history", type=Path)
    p_prompt.add_argument("--max-tokens", type=int, default=3800)
    p_prompt.add_argument("--out", type=Path)

    p_simp = sub.add_parser("simplicity-filter", help="Filter proposals through the Ages 6+ 1-sentence simplicity gate")
    p_simp.add_argument("--mode", required=True, choices=sorted(ALLOWED_MODES))
    p_simp.add_argument("--proposals", required=True, type=Path)
    p_simp.add_argument("--out", type=Path)
    p_simp.add_argument("--max-house-rules", type=int, default=1)
    p_simp.add_argument("--max-fiddliness", type=float, default=2.0)
    p_simp.add_argument("--max-teach-words", type=int, default=22)
    p_simp.add_argument("--strict", action="store_true", help="Exit 1 if any proposal fails the simplicity gate")

    p_val = sub.add_parser("validate-batch", help="Pre-C++ guardrail validation of LLM proposals JSON")
    p_val.add_argument("--mode", required=True, choices=sorted(ALLOWED_MODES))
    p_val.add_argument("--proposals", required=True, type=Path)
    p_val.add_argument("--ledger", type=Path)
    p_val.add_argument("--history", type=Path)
    p_val.add_argument("--allow-reprint", action="store_true")
    p_val.add_argument("--max-fiddliness", type=float, default=4.0)
    p_val.add_argument("--require-simple", action="store_true", help="Enforce Ages 6+ simplicity gate on all proposals")
    p_val.add_argument("--strict", action="store_true", help="Exit 1 if any proposal in batch is rejected")
    p_val.add_argument("--out", type=Path)

    p_run = sub.add_parser("run-batch", help="Validate & dispatch LLM proposals into tier1_opt.py")
    p_run.add_argument("--mode", required=True, choices=sorted(ALLOWED_MODES))
    p_run.add_argument("--proposals", required=True, type=Path)
    p_run.add_argument("--out-dir", required=True, type=Path)
    p_run.add_argument("--ledger", type=Path)
    p_run.add_argument("--history", type=Path)
    p_run.add_argument("--backend", default="cpp", choices=["cpp", "mock"])
    p_run.add_argument("--model")
    p_run.add_argument("--threads", type=int, default=4)
    p_run.add_argument("--seed", type=int, default=42)
    p_run.add_argument("--allow-reprint", action="store_true")
    p_run.add_argument("--max-fiddliness", type=float, default=4.0)
    p_run.add_argument("--require-simple", action="store_true", help="Enforce Ages 6+ simplicity gate before Tier 1")
    p_run.add_argument("--force-warmstart", action="store_true", help="Force Stage 4 warm-start fine-tuning for finalists")
    p_run.add_argument("--max-stage2", type=int, default=12)
    p_run.add_argument("--max-stage3", type=int, default=6)
    p_run.add_argument("--max-stage4", type=int, default=3)

    p_prep = sub.add_parser("playtest-prep", help="Prepare strictly blind Ring 3 brief + sealed MAZ2 reference")
    p_prep.add_argument("--out-dir", required=True, type=Path)
    p_prep.add_argument("--candidate-id", default="wave10_finalist")
    p_prep.add_argument("--coop-config", type=Path)
    p_prep.add_argument("--grem-config", type=Path)
    p_prep.add_argument("--coop-seeds", default="7001,7004")
    p_prep.add_argument("--grem-seeds", default="7001,7004")
    p_prep.add_argument("--coop-model", type=Path, default=DEFAULT_COOP_MODEL)
    p_prep.add_argument("--grem-model", type=Path, default=DEFAULT_GREM_MODEL)
    p_prep.add_argument("--backend", default="cpp", choices=["cpp", "mock"])
    p_prep.add_argument("--threads", type=int, default=4)
    p_prep.add_argument("--advertised-feel")

    p_cmp = sub.add_parser("playtest-compare", help="Compare blind playtester transcripts against sealed MAZ2 ref")
    p_cmp.add_argument("--prep-dir", required=True, type=Path)
    p_cmp.add_argument("--transcripts", required=True, type=Path)
    p_cmp.add_argument("--out", type=Path)

    p_pv = sub.add_parser("playtest-validate", help="Validate 1-page Ring 3 Playtester Report JSON")
    p_pv.add_argument("--report", required=True, type=Path)
    p_pv.add_argument("--min-coop-games", type=int, default=4)
    p_pv.add_argument("--min-grem-games", type=int, default=4)

    args = parser.parse_args(argv)
    try:
        if args.cmd == "build-prompt":
            packet = build_prompt_packet(
                args.mode,
                args.ledger,
                history_path=args.history,
                max_tokens=args.max_tokens,
            )
            if args.out:
                args.out.parent.mkdir(parents=True, exist_ok=True)
                args.out.write_text(packet, encoding="utf-8")
            else:
                sys.stdout.write(packet)
            return 0

        if args.cmd == "simplicity-filter":
            raw = json.loads(args.proposals.read_text(encoding="utf-8"))
            rep = filter_simple_proposals(
                args.mode,
                raw,
                max_house_rules=args.max_house_rules,
                max_fiddliness=args.max_fiddliness,
                max_teach_words=args.max_teach_words,
            )
            if args.out:
                args.out.parent.mkdir(parents=True, exist_ok=True)
                args.out.write_text(json.dumps({"proposals": rep["passed"]}, indent=2) + "\n", encoding="utf-8")
            sys.stdout.write(json.dumps(rep, indent=2) + "\n")
            if args.strict and rep["summary"]["rejected"] > 0:
                return 1
            return 0

        if args.cmd == "validate-batch":
            raw = json.loads(args.proposals.read_text(encoding="utf-8"))
            rep = validate_proposal_batch(
                args.mode,
                raw,
                ledger_path=args.ledger,
                history_path=args.history,
                allow_reprint=args.allow_reprint,
                max_fiddliness=args.max_fiddliness,
                require_simple=args.require_simple,
            )
            txt = json.dumps(rep, indent=2) + "\n"
            if args.out:
                args.out.parent.mkdir(parents=True, exist_ok=True)
                args.out.write_text(txt, encoding="utf-8")
            sys.stdout.write(txt)
            if args.strict and rep["summary"]["rejected"] > 0:
                return 1
            return 0

        if args.cmd == "run-batch":
            raw = json.loads(args.proposals.read_text(encoding="utf-8"))
            ledger_p = args.ledger or (args.out_dir / "ledger.jsonl")
            history_p = args.history or (args.out_dir / "proposal_history.jsonl")
            summary = run_proposal_batch(
                args.mode,
                raw,
                args.out_dir,
                ledger_path=ledger_p,
                history_path=history_p,
                backend=args.backend,
                model_path=args.model,
                threads=args.threads,
                seed=args.seed,
                allow_reprint=args.allow_reprint,
                max_fiddliness=args.max_fiddliness,
                require_simple=args.require_simple,
                force_warmstart=args.force_warmstart,
                max_stage2=args.max_stage2,
                max_stage3=args.max_stage3,
                max_stage4=args.max_stage4,
            )
            sys.stdout.write(json.dumps(summary, indent=2) + "\n")
            return 0

        if args.cmd == "playtest-prep":
            coop_cfg = json.loads(args.coop_config.read_text(encoding="utf-8")) if args.coop_config else None
            grem_cfg = json.loads(args.grem_config.read_text(encoding="utf-8")) if args.grem_config else None
            manifest = prepare_ring3_playtest(
                args.out_dir,
                candidate_id=args.candidate_id,
                coop_cfg=coop_cfg,
                grem_cfg=grem_cfg,
                coop_seed_range=_parse_seed_range(args.coop_seeds),
                grem_seed_range=_parse_seed_range(args.grem_seeds),
                coop_model=args.coop_model,
                grem_model=args.grem_model,
                backend=args.backend,
                threads=args.threads,
                advertised_feel=args.advertised_feel,
            )
            sys.stdout.write(json.dumps(manifest, indent=2) + "\n")
            return 0

        if args.cmd == "playtest-compare":
            res = compare_ring3_playtest(args.prep_dir, args.transcripts, out_path=args.out)
            sys.stdout.write(json.dumps(res, indent=2) + "\n")
            return 0

        if args.cmd == "playtest-validate":
            rep = json.loads(args.report.read_text(encoding="utf-8"))
            res = validate_playtester_report(
                rep,
                min_coop_games=args.min_coop_games,
                min_grem_games=args.min_grem_games,
            )
            sys.stdout.write(json.dumps(res, indent=2) + "\n")
            return 0

        raise ValueError(f"Unknown command: {args.cmd}")
    except (ValueError, json.JSONDecodeError, FileNotFoundError, RuntimeError) as exc:
        sys.stderr.write(f"ERROR: {exc}\n")
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
