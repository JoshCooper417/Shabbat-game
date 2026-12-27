#!/usr/bin/env python3
"""Physical Card & Rulebook Diff Checklist generator for candidate rulesets.

Pure Python 3.12 stdlib (zero external dependencies).
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import Any

SCRIPTS_DIR = Path(__file__).resolve().parent
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

from support_gate import COOP_BASELINE, GREM_BASELINE, TIER_0_FIELDS  # noqa: E402

CARD_CONFLICT_CHECKS = {
    "blocked_stops_movement": lambda v: bool(v),
    "max_aviel_in_play": lambda v: isinstance(v, int) and not isinstance(v, bool) and v < 3,
    "box_aviel": lambda v: v is False,
    "allow_lure": lambda v: bool(v),
}


def build_diff_checklist(mode: str, cfg: dict[str, Any]) -> dict[str, Any]:
    """Classify every changed field against the shipped Wave 10 printed baseline."""
    is_1v3 = mode == "1v3_gremlin"
    base = GREM_BASELINE if is_1v3 else COOP_BASELINE

    setup_only: list[dict[str, Any]] = []
    house_rules: list[dict[str, Any]] = []
    card_conflicts: list[dict[str, Any]] = []

    for k in sorted(set(base) | set(cfg)):
        if k in ("name", "difficulty"):
            continue
        bv = base.get(k)
        cv = cfg.get(k, bv)
        if cv == bv:
            continue
        entry: dict[str, Any] = {"field": k, "baseline": bv, "candidate": cv}
        if k in CARD_CONFLICT_CHECKS and CARD_CONFLICT_CHECKS[k](cv):
            entry["category"] = "CARD_TEXT_CONFLICT"
            entry["affected"] = ["RULES.md", "print-pack/01_Cards_Fronts/", "src/engine/"]
            card_conflicts.append(entry)
        elif k in TIER_0_FIELDS:
            entry["category"] = "ZERO_REPRINT_SETUP_ONLY"
            entry["affected"] = ["RULES.md (Setup page)", "src/engine/"]
            setup_only.append(entry)
        else:
            entry["category"] = "HOUSE_RULE_ADDENDUM"
            entry["affected"] = ["RULES.md (1-line insert)", "src/engine/"]
            house_rules.append(entry)

    reprint_required = len(card_conflicts) > 0
    return {
        "mode": mode,
        "reprint_required": reprint_required,
        "total_changes": len(setup_only) + len(house_rules) + len(card_conflicts),
        "setup_only": setup_only,
        "house_rules": house_rules,
        "card_conflicts": card_conflicts,
    }


def format_markdown(checklist: dict[str, Any]) -> str:
    lines = [
        f"# Ruleset Diff Checklist (`{checklist['mode']}`)",
        "",
        f"- **Total changes:** {checklist['total_changes']}",
        f"- **Physical reprint required:** {'YES' if checklist['reprint_required'] else 'NO'}",
        "",
    ]
    for title, key in [
        ("Card Text Conflicts (Reprint / Errata Required)", "card_conflicts"),
        ("House-Rule Addenda (1-Line Rulebook Insert)", "house_rules"),
        ("Zero-Reprint Setup Changes", "setup_only"),
    ]:
        items = checklist[key]
        lines.append(f"## {title} ({len(items)})")
        if not items:
            lines.append("- None")
        else:
            for it in items:
                aff = ", ".join(it["affected"])
                lines.append(f"- `{it['field']}`: `{it['baseline']}` -> `{it['candidate']}` *(affects: {aff})*")
        lines.append("")
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Classify candidate ruleset changes for print/rulebook/TS impact")
    ap.add_argument("--mode", required=True, choices=["coop_std", "coop_hard", "1v3_gremlin"])
    ap.add_argument("--config", required=True, type=Path)
    ap.add_argument("--format", choices=["json", "md"], default="json")
    args = ap.parse_args(argv)

    cfg = json.loads(args.config.read_text(encoding="utf-8"))
    cl = build_diff_checklist(args.mode, cfg)
    if args.format == "md":
        sys.stdout.write(format_markdown(cl))
    else:
        sys.stdout.write(json.dumps(cl, indent=2) + "\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
