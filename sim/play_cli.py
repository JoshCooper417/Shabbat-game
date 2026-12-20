#!/usr/bin/env python3
"""Stateful JSON-session CLI playtest harness for Preparing for Shabbat.

Strictly enforces 100% of legal actions and renders ONLY leak-free ObservableState
(never peeking hidden Event Deck, boxed Tools, Chore Deck, or boxed Chores).

Subcommands:
  new          Start a new game session and write session JSON
  status       Display current ObservableState board & numbered legal actions
  act          Execute one or more commands (--seq "move 4; team CHORE_18; end")
  save-debrief Write replayable action trace + outcome + debrief JSON
"""

from __future__ import annotations

import argparse
import itertools
import json
import os
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any

# Allow direct invocation via `python3 sim/play_cli.py` from repo root
_REPO_ROOT = str(Path(__file__).resolve().parent.parent)
if _REPO_ROOT not in sys.path:
    sys.path.insert(0, _REPO_ROOT)

from sim.cards import (
    CHORE_DECK,
    CHORE_ID_TO_IDX,
    CHORE_IS_ERRAND,
    EVENT_CARD_CATEGORY,
    EVENT_CARD_ID,
    EVENT_CARD_TITLE,
    HELPER_ID_TO_IDX,
    HELPER_NAMES,
    ROOM_CLUTTERED,
    ROOM_DECK,
    ROOM_STATE_SHORT,
    SEAT_ORDER,
    SLOW_DOWN_DECK,
    TOOL_DECK,
    TOOL_EARLY_PREP,
    TOOL_ICE_COFFEE,
    TOOL_KIND_BY_IDX,
    TOOL_SNACK_SUMMONS,
    ZONE_SHORT_NAMES,
)
from sim.engine import (
    GameState,
    ObservableState,
    apply_action,
    apply_advance_turn,
    apply_end_turn_actions,
    apply_event_flip,
    apply_ice_coffee,
    apply_move,
    apply_snack_summons,
    create_initial_game_state,
    get_action_evaluation,
    get_legal_moves,
    get_room_state,
    get_turn_event_draw_count,
    to_observable,
)
from sim.rulesets import RuleSet, get_ruleset


# ---------------------------------------------------------------------------
# Unified Numbered Menu Builder (Built strictly from legal engine outputs)
# ---------------------------------------------------------------------------


@dataclass(frozen=True, slots=True)
class CliMenuItem:
    cmd: str
    description: str
    kind: str  # MOVE | ACTION | COFFEE | SNACK | END
    payload: dict[str, Any]


def build_legal_menu(state: GameState) -> tuple[list[CliMenuItem], list[str]]:
    """Build deterministic numbered legal menu for current TURN state."""
    if state.phase != "TURN":
        return [], []

    items: list[CliMenuItem] = []
    # 1. Moves
    for mv in get_legal_moves(state):
        rid = state.layout.room_ids[mv.target_slot]
        rcard = ROOM_DECK[rid]
        rst = ROOM_STATE_SHORT[get_room_state(state.rooms_mask, mv.target_slot)]
        tag = "Walk" if mv.kind == "WALK" else "Turbo Crawl!"
        items.append(
            CliMenuItem(
                cmd=f"move {mv.target_slot}",
                description=f"{tag} -> [{mv.target_slot}] {rcard.name} ({ZONE_SHORT_NAMES[rcard.zone]}, {rst})",
                kind="MOVE",
                payload={"target_slot": mv.target_slot},
            )
        )

    # 2. Actions
    ev = get_action_evaluation(state)
    for act in ev.legal:
        if act.type == "TIDY_CLUTTERED":
            items.append(CliMenuItem("tidy", act.label, "ACTION", {"action_id": act.id}))
        elif act.type == "TIDY_BLOCKED":
            extra = f" [{act.bonus_tag}]" if act.bonus_tag else ""
            items.append(CliMenuItem("unblock", f"{act.label}{extra}", "ACTION", {"action_id": act.id}))
        elif act.type == "TEAM_CHORE" and act.chore_id:
            extra = f" [{act.bonus_tag}]" if act.bonus_tag else ""
            items.append(
                CliMenuItem(
                    f"team {act.chore_id}",
                    f"{act.label}{extra}",
                    "ACTION",
                    {"action_id": act.id, "chore_id": act.chore_id},
                )
            )
        elif act.type == "PICK_UP_ERRAND" and act.chore_id:
            extra = f" [{act.bonus_tag}]" if act.bonus_tag else ""
            items.append(
                CliMenuItem(
                    f"pickup {act.chore_id}",
                    f"{act.label}{extra}",
                    "ACTION",
                    {"action_id": act.id, "chore_id": act.chore_id},
                )
            )
        elif act.type == "DELIVER_ERRAND" and act.chore_id:
            extra = f" [{act.bonus_tag}]" if act.bonus_tag else ""
            items.append(
                CliMenuItem(
                    f"deliver {act.chore_id}",
                    f"{act.label}{extra}",
                    "ACTION",
                    {"action_id": act.id, "chore_id": act.chore_id},
                )
            )
        elif act.type == "GIVE_ERRAND" and act.chore_id and act.target_helper_id:
            items.append(
                CliMenuItem(
                    f"give {act.chore_id} {act.target_helper_id}",
                    f"{act.label} [FREE]",
                    "ACTION",
                    {"action_id": act.id},
                )
            )
        elif act.type == "TAKE_ERRAND" and act.chore_id and act.target_helper_id:
            items.append(
                CliMenuItem(
                    f"take {act.chore_id} {act.target_helper_id}",
                    f"{act.label} [FREE]",
                    "ACTION",
                    {"action_id": act.id},
                )
            )
        elif act.type == "USE_EARLY_PREP":
            items.append(
                CliMenuItem(
                    "aviel",
                    "Use Cousin Aviel Drops By! (+1 Clock Shield)",
                    "ACTION",
                    {"action_id": act.id},
                )
            )
        elif act.type == "USE_SNACK_SUMMONS":
            active = state.active_helper
            cur_slot = state.helper_pos[active]
            for h in range(4):
                if h != active and state.helper_pos[h] != cur_slot:
                    hid = SEAT_ORDER[h]
                    items.append(
                        CliMenuItem(
                            f"snack {hid}",
                            f"Use Snack Summons -> pull {HELPER_NAMES[h]} from [{state.helper_pos[h]}] to [{cur_slot}]",
                            "SNACK",
                            {"target_helper": h, "tool_id": act.tool_id},
                        )
                    )
        elif act.type == "USE_ICE_COFFEE":
            cluttered = [
                s for s in range(9) if get_room_state(state.rooms_mask, s) == ROOM_CLUTTERED
            ]
            if len(cluttered) == 1:
                s0 = cluttered[0]
                r0 = ROOM_DECK[state.layout.room_ids[s0]].name
                items.append(
                    CliMenuItem(
                        f"coffee {s0}",
                        f"Use Ice Coffee -> Clear [{s0}] {r0}",
                        "COFFEE",
                        {"slots": [s0], "tool_id": act.tool_id},
                    )
                )
            else:
                pairs = list(itertools.combinations(cluttered, 2))
                for s0, s1 in pairs[:10]:
                    r0 = ROOM_DECK[state.layout.room_ids[s0]].name
                    r1 = ROOM_DECK[state.layout.room_ids[s1]].name
                    items.append(
                        CliMenuItem(
                            f"coffee {s0} {s1}",
                            f"Use Ice Coffee -> Clear [{s0}] {r0} & [{s1}] {r1}",
                            "COFFEE",
                            {"slots": [s0, s1], "tool_id": act.tool_id},
                        )
                    )
                if len(pairs) > 10:
                    items.append(
                        CliMenuItem(
                            f"coffee {cluttered[0]} {cluttered[1]}",
                            f"(+{len(pairs) - 10} more pairs; run `coffee <s1> <s2>` for any cluttered slots {cluttered})",
                            "COFFEE",
                            {"slots": [cluttered[0], cluttered[1]], "tool_id": act.tool_id},
                        )
                    )

    # 3. End turn actions
    end_desc = (
        f"End actions early ({state.actions_remaining} AP unused) -> flip Event"
        if state.actions_remaining > 0
        else "Finish turn (skip remaining free actions) -> flip Event"
    )
    items.append(CliMenuItem("end", end_desc, "END", {}))

    hints = [f"{h.label}: {h.reason}" for h in ev.disabled_hints]
    return items, hints


# ---------------------------------------------------------------------------
# Strict ObservableState ASCII Renderer
# ---------------------------------------------------------------------------


def _truncate(text: str, width: int) -> str:
    if len(text) <= width:
        return text
    return text[: width - 1] + "…"


def _format_event_card_public(card_int: int) -> str:
    cat = EVENT_CARD_CATEGORY[card_int]
    cid = EVENT_CARD_ID[card_int]
    title = EVENT_CARD_TITLE[card_int]
    if cat == "TOOL":
        return f"[TOOL] {cid}: {title}"
    sd = SLOW_DOWN_DECK[card_int - 10]
    if sd.zone is not None:
        zinfo = ZONE_SHORT_NAMES[sd.zone]
    elif sd.zones is not None:
        zinfo = f"{ZONE_SHORT_NAMES[sd.zones[0]]}+{ZONE_SHORT_NAMES[sd.zones[1]]}"
    else:
        zinfo = "CLOCK+Kitchen"
    return f"[SLOW] {cid}: {title} ({zinfo})"


def render_observable(
    obs: ObservableState,
    state_for_menu: GameState | None = None,
    *,
    banner_lines: list[str] | None = None,
) -> str:
    """Render strictly ObservableState into a compact ASCII view."""
    lines: list[str] = []
    rs = obs.ruleset

    if banner_lines:
        for b in banner_lines:
            lines.append(b)
        lines.append("")

    # Header
    draws_this_turn = (
        get_turn_event_draw_count(state_for_menu)
        if state_for_menu is not None
        else (
            2
            if (
                (rs.event_draw_on_clock_remaining is not None and obs.clock_remaining <= rs.event_draw_on_clock_remaining)
                or (rs.extra_event_on_mekimi_turn and obs.active_helper == 3)
            )
            else 1
        )
    )
    header = (
        f"=== PREPARING FOR SHABBAT | {rs.name} ({obs.difficulty}) | "
        f"Round {obs.round_num} Turn {obs.turn_in_round}/4 (Total #{obs.total_turns}) | Phase: {obs.phase} ==="
    )
    lines.append(header)

    if obs.phase == "WON":
        lines.append(f"*** VICTORY! SHABBAT SHALOM! All {rs.total_chores} Missions complete in Round {obs.round_num}! ***")
    elif obs.phase == "LOST":
        lines.append(f"*** DEFEAT: {obs.loss_reason or 'Shabbat began before the house was ready.'} ***")
    else:
        mommy_tag = ""
        if obs.active_helper == 2:
            mommy_tag = " | Free Errand: AVAILABLE" if not obs.mommy_free_errand_used else " | Free Errand: used"
        lines.append(
            f"Active: {HELPER_NAMES[obs.active_helper]} (slot {obs.helper_pos[obs.active_helper]}) | "
            f"Actions: {obs.actions_remaining}/2{mommy_tag} | Events at turn end: {draws_this_turn}"
        )

    # Active House Rules bullets
    bullets = rs.active_house_rule_bullets
    if bullets:
        lines.append("House Rules:")
        for b in bullets:
            lines.append(f"  * {b}")

    # 3x3 ASCII Board
    col_w = 27
    sep = "+" + "+".join("-" * col_w for _ in range(3)) + "+"
    lines.append(sep)
    for row in range(3):
        l1: list[str] = []
        l2: list[str] = []
        l3: list[str] = []
        for col in range(3):
            slot = row * 3 + col
            rcard = ROOM_DECK[obs.layout.room_ids[slot]]
            rst = ROOM_STATE_SHORT[get_room_state(obs.rooms_mask, slot)]
            zshort = ZONE_SHORT_NAMES[rcard.zone]
            here = [HELPER_NAMES[h] for h in range(4) if obs.helper_pos[h] == slot]
            here_str = f"@{','.join(here)}" if here else ""
            l1.append(f" {_truncate(f'[{slot}] {rcard.name}', col_w - 2):<{col_w - 1}}")
            l2.append(f" {_truncate(f'    {zshort} | {rst}', col_w - 2):<{col_w - 1}}")
            l3.append(f" {_truncate(f'    {here_str}', col_w - 2):<{col_w - 1}}")
        lines.append("|" + "|".join(l1) + "|")
        lines.append("|" + "|".join(l2) + "|")
        lines.append("|" + "|".join(l3) + "|")
        lines.append(sep)

    # Clock + Shields
    clock_tokens: list[str] = []
    for i in range(obs.clock_length):
        is_shabbat = i == obs.clock_length - 1
        if i < obs.clock_flipped_count:
            clock_tokens.append("[X:SHABBAT]" if is_shabbat else "[X]")
        else:
            unflipped_offset = i - obs.clock_flipped_count
            shielded = unflipped_offset < obs.clock_shields_count
            if is_shabbat:
                clock_tokens.append("[S:SHABBAT]" if shielded else "[SHABBAT]")
            else:
                clock_tokens.append("[S]" if shielded else "[ ]")
    lines.append(
        f"Clock: {' '.join(clock_tokens)} ({obs.clock_remaining} unflipped, {obs.clock_shields_count} Aviel shield(s))"
    )

    # Missions & Carried Errands
    carried_total = sum(len(c) for c in obs.carried_errands)
    lines.append(
        f"Missions: {len(obs.done_chores)}/{rs.total_chores} done | "
        f"Row: {len(obs.chore_row)} | Carried: {carried_total} | Deck: {obs.chore_deck_count} face-down"
    )
    for cid in obs.chore_row:
        c = CHORE_DECK[cid]
        prio = " [PRIORITY!]" if obs.priority_chore_id == cid else ""
        if CHORE_IS_ERRAND[cid]:
            ztxt = f"{ZONE_SHORT_NAMES[c.zone]} -> {ZONE_SHORT_NAMES[c.end_zone]}"  # type: ignore[index]
            lines.append(f"  - {c.id} [ERRAND] {c.title} ({ztxt}){prio}")
        else:
            lines.append(f"  - {c.id} [TEAM]   {c.title} ({ZONE_SHORT_NAMES[c.zone]}){prio}")

    carried_parts: list[str] = []
    for h in range(4):
        if obs.carried_errands[h]:
            ctext = ", ".join(
                f"{CHORE_DECK[cid].id}({ZONE_SHORT_NAMES[CHORE_DECK[cid].zone]}->{ZONE_SHORT_NAMES[CHORE_DECK[cid].end_zone]})"  # type: ignore[index]
                for cid in obs.carried_errands[h]
            )
            carried_parts.append(f"{HELPER_NAMES[h]}: {ctext}")
    if carried_parts:
        lines.append("Carried Errands: " + " | ".join(carried_parts))
    else:
        lines.append("Carried Errands: none")

    # Toolbox
    ic, ss, av = obs.ready_tool_counts
    cap_txt = f"/{rs.toolbox_cap}" if rs.toolbox_cap is not None else ""
    tool_parts: list[str] = []
    if ic:
        tool_parts.append(f"Ice Coffee x{ic}")
    if ss:
        tool_parts.append(f"Snack Summons x{ss}")
    if av:
        tool_parts.append(f"Cousin Aviel x{av}")
    lines.append(f"Toolbox ({len(obs.ready_tools)}{cap_txt}): {', '.join(tool_parts) if tool_parts else 'empty'}")

    # Event Deck (strictly public counts + telegraphed top card if rule active)
    sd = obs.remaining_slowdown_counts
    sd_str = f"K:{sd[0]} D:{sd[1]} T:{sd[2]} U:{sd[3]} DT(KD):{sd[4]} DT(TU):{sd[5]} TF:{sd[6]}"
    if obs.reshuffle_count >= 1:
        kic, kss, kav = obs.known_tools_in_deck
        tool_deck_str = f"Known Tools: IC:{kic} SS:{kss} Av:{kav}"
    else:
        kic, kss, kav = obs.known_tools_in_deck
        known_extra = f" + Known top Tool: IC:{kic} SS:{kss} Av:{kav}" if (kic + kss + kav) > 0 else ""
        tool_deck_str = f"Unknown Tools: {obs.unknown_tool_count_in_deck}{known_extra}"
    lines.append(
        f"Event Deck: {obs.event_deck_count} card(s) ({sd_str} | {tool_deck_str}) | "
        f"Discard: {len(obs.event_discard)} | Reshuffles: {obs.reshuffle_count}"
    )
    if rs.telegraphed_next_event:
        if obs.top_event_card is not None:
            lines.append(f"FRIDAY FORECAST (Top Event Face-Up): {_format_event_card_public(obs.top_event_card)}")
        else:
            lines.append("FRIDAY FORECAST: Event Deck empty (will reshuffle Event Discard on next flip)")

    if obs.last_action_note:
        lines.append(f"Note: {obs.last_action_note}")

    # Numbered Legal Actions
    if obs.phase == "TURN" and state_for_menu is not None:
        menu, hints = build_legal_menu(state_for_menu)
        lines.append("")
        lines.append("Legal Actions:")
        for idx, item in enumerate(menu):
            lines.append(f"  [{idx}] {item.cmd:<22} {item.description}")
        if hints:
            lines.append("Blocked/Unavailable:")
            for h in hints:
                lines.append(f"  (x) {h}")

    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Command Parser & Compound Turn Executor
# ---------------------------------------------------------------------------


def _normalize_chore_id(token: str) -> str:
    t = token.strip().upper()
    if t.startswith("CHORE_"):
        return t
    if t.isdigit():
        return f"CHORE_{t}"
    return t


def _normalize_helper_id(token: str) -> str | None:
    t = token.strip().upper()
    if t in HELPER_ID_TO_IDX:
        return t
    return None


def _execute_single_command(
    state: GameState,
    raw_cmd: str,
) -> tuple[GameState | None, str, str, bool]:
    """Parse and execute one command on `state`.

    Returns (new_state_or_None_on_error, canonical_cmd, summary_or_error, triggered_mission_removal).
    """
    if state.phase != "TURN":
        return None, raw_cmd, f"Cannot execute '{raw_cmd}': game phase is {state.phase}.", False

    cmd = raw_cmd.strip()
    if not cmd:
        return None, raw_cmd, "Empty command.", False

    menu, _ = build_legal_menu(state)

    # 1. Numeric index into current menu
    if cmd.isdigit():
        idx = int(cmd)
        if not (0 <= idx < len(menu)):
            return None, cmd, f"Action index {idx} out of range (0..{len(menu) - 1}).", False
        chosen = menu[idx]
        return _apply_menu_item(state, chosen)

    parts = cmd.split()
    head = parts[0].lower()

    # 2. Exact TS action ID support (e.g. TEAM_CHORE_18, PICKUP_CHORE_17, TIDY_CLUTTERED, USE_TOOL_42)
    upper_whole = cmd.upper()
    ev = get_action_evaluation(state)
    for act in ev.legal:
        if act.id == upper_whole:
            if act.type in ("USE_ICE_COFFEE", "USE_SNACK_SUMMONS"):
                return (
                    None,
                    cmd,
                    f"Use atomic command `coffee <s1> [s2]` or `snack <HELPER>` instead of bare '{act.id}'.",
                    False,
                )
            ns = apply_action(state, act.id)
            removed = act.type in ("TEAM_CHORE", "PICK_UP_ERRAND")
            return ns, act.id, ns.last_action_note or act.label, removed

    # 3. Symbolic commands
    if head in ("end", "pass", "done"):
        ns = apply_end_turn_actions(state)
        return ns, "end", ns.last_action_note or "Ended turn actions.", False

    if head in ("move", "walk", "crawl", "m"):
        if len(parts) != 2 or not parts[1].isdigit():
            return None, cmd, "Usage: move <slot 0..8>", False
        target = int(parts[1])
        ns = apply_move(state, target)
        if ns is state:
            legal_slots = [mv.target_slot for mv in get_legal_moves(state)]
            return None, cmd, f"Illegal move to slot {target}. Legal move slots: {legal_slots}", False
        return ns, f"move {target}", ns.last_action_note or f"Moved to {target}", False

    if head in ("tidy", "unblock", "clean"):
        for aid in ("TIDY_CLUTTERED", "TIDY_BLOCKED"):
            if any(a.id == aid for a in ev.legal):
                ns = apply_action(state, aid)
                return ns, head, ns.last_action_note or aid, False
        return None, cmd, "Cannot tidy/unblock the current room right now.", False

    if head in ("team", "chore"):
        if len(parts) != 2:
            return None, cmd, "Usage: team <CHORE_ID>", False
        cid = _normalize_chore_id(parts[1])
        aid = f"TEAM_{cid}"
        if not any(a.id == aid for a in ev.legal):
            legal_teams = [a.chore_id for a in ev.legal if a.type == "TEAM_CHORE"]
            return None, cmd, f"Illegal Team Chore '{cid}'. Legal: {legal_teams}", False
        ns = apply_action(state, aid)
        return ns, f"team {cid}", ns.last_action_note or aid, True

    if head in ("pickup", "pick"):
        if len(parts) != 2:
            return None, cmd, "Usage: pickup <CHORE_ID>", False
        cid = _normalize_chore_id(parts[1])
        aid = f"PICKUP_{cid}"
        if not any(a.id == aid for a in ev.legal):
            legal_p = [a.chore_id for a in ev.legal if a.type == "PICK_UP_ERRAND"]
            return None, cmd, f"Illegal Pick Up '{cid}'. Legal: {legal_p}", False
        ns = apply_action(state, aid)
        return ns, f"pickup {cid}", ns.last_action_note or aid, True

    if head == "deliver":
        if len(parts) != 2:
            return None, cmd, "Usage: deliver <CHORE_ID>", False
        cid = _normalize_chore_id(parts[1])
        aid = f"DELIVER_{cid}"
        if not any(a.id == aid for a in ev.legal):
            legal_d = [a.chore_id for a in ev.legal if a.type == "DELIVER_ERRAND"]
            return None, cmd, f"Illegal Deliver '{cid}'. Legal: {legal_d}", False
        ns = apply_action(state, aid)
        return ns, f"deliver {cid}", ns.last_action_note or aid, False

    if head == "give":
        # `give CHORE_17 MOMMY` or `give CHORE_17 to MOMMY`
        args = [p for p in parts[1:] if p.lower() != "to"]
        if len(args) != 2:
            return None, cmd, "Usage: give <CHORE_ID> <HELPER>", False
        cid = _normalize_chore_id(args[0])
        hid = _normalize_helper_id(args[1])
        if hid is None:
            return None, cmd, f"Unknown helper '{args[1]}'.", False
        aid = f"GIVE_{cid}_TO_{hid}"
        if not any(a.id == aid for a in ev.legal):
            return None, cmd, f"Illegal handoff '{aid}'.", False
        ns = apply_action(state, aid)
        return ns, f"give {cid} {hid}", ns.last_action_note or aid, False

    if head == "take":
        # `take CHORE_17 ABBA` or `take CHORE_17 from ABBA`
        args = [p for p in parts[1:] if p.lower() != "from"]
        if len(args) != 2:
            return None, cmd, "Usage: take <CHORE_ID> <HELPER>", False
        cid = _normalize_chore_id(args[0])
        hid = _normalize_helper_id(args[1])
        if hid is None:
            return None, cmd, f"Unknown helper '{args[1]}'.", False
        aid = f"TAKE_{cid}_FROM_{hid}"
        if not any(a.id == aid for a in ev.legal):
            return None, cmd, f"Illegal handoff '{aid}'.", False
        ns = apply_action(state, aid)
        return ns, f"take {cid} {hid}", ns.last_action_note or aid, False

    if head == "tool" and len(parts) >= 2:
        # Delegate `tool coffee ...`, `tool snack ...`, `tool aviel`
        return _execute_single_command(state, " ".join(parts[1:]))

    if head in ("coffee", "ice_coffee", "icecoffee"):
        raw_slots = parts[1:]
        if not (1 <= len(raw_slots) <= 2) or not all(s.isdigit() for s in raw_slots):
            return None, cmd, "Usage: coffee <slot1> [slot2]", False
        slots = [int(s) for s in raw_slots]
        ns = apply_ice_coffee(state, slots)
        if ns is state:
            cluttered = [s for s in range(9) if get_room_state(state.rooms_mask, s) == ROOM_CLUTTERED]
            return (
                None,
                cmd,
                f"Illegal Ice Coffee on slots {slots}. Need Ice Coffee in Toolbox, >=1 AP, and Cluttered slots from {cluttered}.",
                False,
            )
        slot_str = " ".join(str(s) for s in slots)
        return ns, f"coffee {slot_str}", ns.last_action_note or f"Ice Coffee cleared {slots}", False

    if head in ("snack", "snack_summons", "summon"):
        if len(parts) != 2:
            return None, cmd, "Usage: snack <HELPER>", False
        hid = _normalize_helper_id(parts[1])
        if hid is None:
            return None, cmd, f"Unknown helper '{parts[1]}'.", False
        ns = apply_snack_summons(state, hid)
        if ns is state:
            return None, cmd, f"Illegal Snack Summons for {hid}.", False
        return ns, f"snack {hid}", ns.last_action_note or f"Summoned {hid}", False

    if head in ("aviel", "shield", "early_prep"):
        av_act = next((a for a in ev.legal if a.type == "USE_EARLY_PREP"), None)
        if av_act is None:
            return None, cmd, "Cousin Aviel Drops By! is not currently legal.", False
        ns = apply_action(state, av_act.id)
        return ns, "aviel", ns.last_action_note or "Played Cousin Aviel Drops By!", False

    return None, cmd, f"Unrecognized command '{cmd}'. Use a numbered index or move/tidy/unblock/team/pickup/deliver/give/take/coffee/snack/aviel/end.", False


def _apply_menu_item(state: GameState, item: CliMenuItem) -> tuple[GameState | None, str, str, bool]:
    if item.kind == "MOVE":
        ns = apply_move(state, item.payload["target_slot"])
        return ns, item.cmd, ns.last_action_note or item.description, False
    if item.kind == "END":
        ns = apply_end_turn_actions(state)
        return ns, "end", ns.last_action_note or "Ended turn actions.", False
    if item.kind == "COFFEE":
        ns = apply_ice_coffee(state, item.payload["slots"], tool_id=item.payload.get("tool_id"))
        return ns, item.cmd, ns.last_action_note or item.description, False
    if item.kind == "SNACK":
        ns = apply_snack_summons(state, item.payload["target_helper"], tool_id=item.payload.get("tool_id"))
        return ns, item.cmd, ns.last_action_note or item.description, False
    aid = item.payload["action_id"]
    ns = apply_action(state, aid)
    removed = aid.startswith("TEAM_") or aid.startswith("PICKUP_")
    return ns, item.cmd, ns.last_action_note or item.description, removed


def run_command_sequence(
    state: GameState,
    seq_str: str,
    history: list[dict[str, Any]],
) -> tuple[GameState, list[str], bool]:
    """Execute compound semicolon-separated sequence on `state`.

    Returns (updated_state, banner_lines, had_error).
    """
    steps = [seg.strip() for seg in seq_str.split(";") if seg.strip()]
    if not steps:
        return state, ["ERROR: Empty command sequence."], True

    banners: list[str] = []
    cur = state
    turn_advanced = False
    had_error = False

    for i, raw_cmd in enumerate(steps):
        if cur.phase in ("WON", "LOST"):
            banners.append(f"Game already ended ({cur.phase}); ignoring remaining command '{raw_cmd}'.")
            break

        if turn_advanced:
            if raw_cmd.lower() in ("end", "pass", "done"):
                banners.append("(Ignored trailing 'end' — turn already auto-advanced after Event.)")
                continue
            rem = "; ".join(steps[i:])
            banners.append(
                f"PAUSED before '{rem}': turn already auto-advanced after Event resolution (inspect new board first)."
            )
            break

        prev_deck_len = len(cur.chore_deck)
        prev_row = cur.chore_row
        prev_turn = cur.total_turns
        prev_round = cur.round_num
        prev_helper = cur.active_helper_id

        nxt, canonical_cmd, msg, removed_mission = _execute_single_command(cur, raw_cmd)
        if nxt is None:
            banners.append(f"ERROR on step '{raw_cmd}': {msg}")
            if i + 1 < len(steps):
                banners.append(f"Skipped remaining commands: {'; '.join(steps[i + 1:])}")
            had_error = True
            break

        history.append(
            {
                "kind": "COMMAND",
                "round": prev_round,
                "turn": prev_turn,
                "helper": prev_helper,
                "raw_cmd": raw_cmd,
                "cmd": canonical_cmd,
                "note": msg,
            }
        )
        banners.append(f"> [{prev_helper}] {canonical_cmd} -> {msg}")
        cur = nxt

        if cur.phase in ("WON", "LOST"):
            break

        # Auto-flip Event(s) & advance turn if EVENT_READY reached
        if cur.phase == "EVENT_READY":
            ev_round = cur.round_num
            ev_turn = cur.total_turns
            ev_helper = cur.active_helper_id
            cur = apply_event_flip(cur)
            if cur.last_event is not None:
                drawn_desc = (
                    ", ".join(_format_event_card_public(c) for c in cur.last_event.drawn_cards)
                    if cur.last_event.drawn_cards
                    else "(no card)"
                )
                reshuf_tag = " [RESHUFFLED EVENT DISCARD!]" if cur.last_event.reshuffled_discard else ""
                note_txt = " | ".join(n.text for n in cur.last_event.notes)
                banners.append(f"  EVENT{reshuf_tag}: {drawn_desc} => {note_txt}")
                history.append(
                    {
                        "kind": "EVENT",
                        "round": ev_round,
                        "turn": ev_turn,
                        "helper": ev_helper,
                        "drawn_cards": [EVENT_CARD_ID[c] for c in cur.last_event.drawn_cards],
                        "reshuffled": cur.last_event.reshuffled_discard,
                        "notes": [n.text for n in cur.last_event.notes],
                    }
                )
            if cur.phase == "EVENT_RESOLVED":
                was_eor = cur.turn_in_round == 4
                cur = apply_advance_turn(cur)
                if was_eor:
                    eor_msg = cur.loss_reason if cur.phase == "LOST" else (cur.last_action_note or "Next round.")
                    banners.append(f"  END OF ROUND: {eor_msg}")
                    history.append(
                        {
                            "kind": "END_OF_ROUND",
                            "round": ev_round,
                            "note": eor_msg,
                            "phase_after": cur.phase,
                        }
                    )
            turn_advanced = True
            continue

        # Check IMMEDIATE refill mid-sequence pause condition
        remaining_steps = steps[i + 1 :]
        if (
            removed_mission
            and remaining_steps
            and cur.phase == "TURN"
            and len(cur.chore_deck) < prev_deck_len
        ):
            new_cards = [c for c in cur.chore_row if c not in prev_row]
            revealed_desc = ", ".join(
                f"{CHORE_DECK[c].id} ({CHORE_DECK[c].title})" for c in new_cards
            )
            banners.append(
                f"PAUSED mid-sequence: IMMEDIATE refill revealed {revealed_desc} "
                f"with actions/free actions still remaining. Skipped: {'; '.join(remaining_steps)}"
            )
            break

    return cur, banners, had_error


# ---------------------------------------------------------------------------
# Session File Persistence & CLI Entrypoints
# ---------------------------------------------------------------------------


def save_session(path: str, state: GameState, history: list[dict[str, Any]]) -> None:
    p = Path(path)
    p.parent.mkdir(parents=True, exist_ok=True)
    payload = {
        "schema_version": 1,
        "state": state.to_dict(),
        "history": history,
    }
    tmp = str(p) + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(payload, f, indent=2)
    os.replace(tmp, p)


def load_session(path: str) -> tuple[GameState, list[dict[str, Any]]]:
    with open(path, "r", encoding="utf-8") as f:
        data = json.load(f)
    return GameState.from_dict(data["state"]), list(data.get("history", []))


def _resolve_cli_ruleset(args: argparse.Namespace) -> RuleSet:
    if getattr(args, "ruleset_json", None):
        return RuleSet.from_dict(json.loads(args.ruleset_json))
    if getattr(args, "ruleset_file", None):
        with open(args.ruleset_file, "r", encoding="utf-8") as f:
            return RuleSet.from_dict(json.load(f))
    return get_ruleset(args.ruleset, args.difficulty)


def cmd_new(args: argparse.Namespace) -> int:
    rs = _resolve_cli_ruleset(args)
    state = create_initial_game_state(
        difficulty=args.difficulty,
        seed=args.seed,
        ruleset=rs,
        track_log=True,
    )
    history: list[dict[str, Any]] = []
    save_session(args.session, state, history)
    obs = to_observable(state)
    print(render_observable(obs, state))
    return 0


def cmd_status(args: argparse.Namespace) -> int:
    state, _ = load_session(args.session)
    obs = to_observable(state)
    if args.json:
        menu, hints = build_legal_menu(state)
        out = {
            "ruleset_name": obs.ruleset.name,
            "difficulty": obs.difficulty,
            "round": obs.round_num,
            "turn_in_round": obs.turn_in_round,
            "total_turns": obs.total_turns,
            "active_helper": obs.active_helper_id,
            "actions_remaining": obs.actions_remaining,
            "mommy_free_errand_used": obs.mommy_free_errand_used,
            "phase": obs.phase,
            "rooms": [
                {
                    "slot": s,
                    "id": ROOM_DECK[obs.layout.room_ids[s]].id,
                    "name": ROOM_DECK[obs.layout.room_ids[s]].name,
                    "zone": ROOM_DECK[obs.layout.room_ids[s]].zone_id,
                    "state": ROOM_STATE_SHORT[get_room_state(obs.rooms_mask, s)],
                }
                for s in range(9)
            ],
            "helpers": {
                SEAT_ORDER[h]: {
                    "slot": obs.helper_pos[h],
                    "carried_errands": [CHORE_DECK[c].id for c in obs.carried_errands[h]],
                }
                for h in range(4)
            },
            "chore_row": [CHORE_DECK[c].id for c in obs.chore_row],
            "chore_deck_count": obs.chore_deck_count,
            "done_chores": [CHORE_DECK[c].id for c in obs.done_chores],
            "seen_mission_ids": [CHORE_DECK[c].id for c in obs.seen_mission_ids],
            "clock_length": obs.clock_length,
            "clock_flipped_count": obs.clock_flipped_count,
            "clock_remaining": obs.clock_remaining,
            "clock_shields_count": obs.clock_shields_count,
            "ready_tools": [TOOL_DECK[t].id for t in obs.ready_tools],
            "event_deck_count": obs.event_deck_count,
            "event_discard": [EVENT_CARD_ID[c] for c in obs.event_discard],
            "reshuffle_count": obs.reshuffle_count,
            "unknown_tool_count_in_deck": obs.unknown_tool_count_in_deck,
            "known_tools_in_deck": list(obs.known_tools_in_deck),
            "remaining_slowdown_counts": list(obs.remaining_slowdown_counts),
            "top_event_card": EVENT_CARD_ID[obs.top_event_card] if obs.top_event_card is not None else None,
            "priority_chore_id": CHORE_DECK[obs.priority_chore_id].id if obs.priority_chore_id is not None else None,
            "legal_actions": [{"index": i, "cmd": m.cmd, "description": m.description} for i, m in enumerate(menu)],
            "disabled_hints": hints,
            "loss_reason": obs.loss_reason,
        }
        print(json.dumps(out, indent=2))
    else:
        print(render_observable(obs, state))
    return 0


def cmd_act(args: argparse.Namespace) -> int:
    state, history = load_session(args.session)
    seq = args.seq if args.seq is not None else args.cmd
    if not seq:
        print("ERROR: Provide --seq or --cmd.", file=sys.stderr)
        return 1
    new_state, banners, had_error = run_command_sequence(state, seq, history)
    save_session(args.session, new_state, history)
    obs = to_observable(new_state)
    print(render_observable(obs, new_state, banner_lines=banners))
    return 1 if had_error else 0


def cmd_save_debrief(args: argparse.Namespace) -> int:
    state, history = load_session(args.session)
    if args.debrief_json is not None:
        debrief = json.loads(args.debrief_json)
    elif args.debrief_file is not None:
        with open(args.debrief_file, "r", encoding="utf-8") as f:
            debrief = json.load(f)
    else:
        print("ERROR: Provide --debrief-json or --debrief-file.", file=sys.stderr)
        return 1

    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    command_trace = [h["cmd"] for h in history if h.get("kind") == "COMMAND"]
    artifact = {
        "schema_version": 1,
        "ruleset_name": state.ruleset.name,
        "difficulty": state.difficulty,
        "seed": state.seed,
        "ruleset": state.ruleset.to_dict(),
        "outcome": {
            "phase": state.phase,
            "won": state.phase == "WON",
            "round": state.round_num,
            "total_turns": state.total_turns,
            "missions_done": len(state.done_chores),
            "missions_total": state.ruleset.total_chores,
            "clock_remaining": state.clock_remaining,
            "clock_length": len(state.clock_row),
            "clock_shields_left": len(state.clock_shields),
            "loss_reason": state.loss_reason,
        },
        "command_trace": command_trace,
        "history": history,
        "debrief": debrief,
    }
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(artifact, f, indent=2)
    print(f"Saved replayable transcript + debrief ({state.phase}, {len(command_trace)} commands) to {out_path}")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Preparing for Shabbat CLI Playtest Harness")
    sub = parser.add_subparsers(dest="subcmd", required=True)

    p_new = sub.add_parser("new", help="Start a new game session")
    p_new.add_argument("--session", required=True, help="Path to session JSON file")
    p_new.add_argument("--ruleset", default="v3_official", help="Registered ruleset name")
    p_new.add_argument("--ruleset-json", default=None, help="Inline RuleSet JSON override")
    p_new.add_argument("--ruleset-file", default=None, help="Path to RuleSet JSON override")
    p_new.add_argument(
        "--difficulty",
        default="STANDARD",
        choices=["BEGINNER", "STANDARD", "HARD"],
        help="Difficulty mode",
    )
    p_new.add_argument("--seed", type=int, default=1, help="Deterministic RNG seed")
    p_new.set_defaults(func=cmd_new)

    p_status = sub.add_parser("status", help="Render current ObservableState")
    p_status.add_argument("--session", required=True, help="Path to session JSON file")
    p_status.add_argument("--json", action="store_true", help="Emit strictly ObservableState JSON")
    p_status.set_defaults(func=cmd_status)

    p_act = sub.add_parser("act", help="Execute command(s) on session")
    p_act.add_argument("--session", required=True, help="Path to session JSON file")
    p_act.add_argument("--seq", default=None, help="Semicolon-separated command sequence")
    p_act.add_argument("--cmd", default=None, help="Single command alias for --seq")
    p_act.set_defaults(func=cmd_act)

    p_deb = sub.add_parser("save-debrief", help="Save full replayable trace + debrief JSON")
    p_deb.add_argument("--session", required=True, help="Path to session JSON file")
    p_deb.add_argument("--out", required=True, help="Output transcript JSON path")
    p_deb.add_argument("--debrief-json", default=None, help="Inline JSON debrief string")
    p_deb.add_argument("--debrief-file", default=None, help="Path to JSON debrief file")
    p_deb.set_defaults(func=cmd_save_debrief)

    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    return int(args.func(args))


if __name__ == "__main__":
    sys.exit(main())
