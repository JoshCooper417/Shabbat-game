"""Fast bitmask-backed rules engine for Preparing for Shabbat (v3 Official + House Rules).

Provides:
- Exact 32-bit JS-compatible mulberry32 PRNG and Fisher-Yates shuffle (1:1 TS parity)
- Full 72-card physical GameState (__slots__, 18-bit rooms_mask, 72-card conservation)
- Leak-free Bayesian ObservableState projection (to_observable)
- Sub-microsecond FastState (__slots__) hypothetical transitions for solver lookahead
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import Any, Callable, Sequence, TypeVar

from sim.cards import (
    CHORE_DECK,
    CHORE_END_ZONE,
    CHORE_ID_TO_IDX,
    CHORE_IS_ERRAND,
    CHORE_START_ZONE,
    CLOCK_DECK,
    EVENT_CARD_CATEGORY,
    EVENT_CARD_ID,
    EVENT_CARD_TITLE,
    EVENT_CARD_TYPE,
    EVT_DOUBLE_KITCHEN_DOWNSTAIRS,
    EVT_DOUBLE_TABLE_UPSTAIRS,
    EVT_SLOW_DOWNSTAIRS,
    EVT_SLOW_KITCHEN,
    EVT_SLOW_TABLE,
    EVT_SLOW_UPSTAIRS,
    EVT_TIME_FLIES,
    EVT_TOOL_EARLY_PREP,
    EVT_TOOL_ICE_COFFEE,
    EVT_TOOL_SNACK_SUMMONS,
    HELPER_ABBA,
    HELPER_ID_TO_IDX,
    HELPER_MEKIMI,
    HELPER_MOMMY,
    HELPER_NAEL,
    HELPER_NAMES,
    HELPER_START_SLOTS,
    ORTHO_NEIGHBORS,
    ORTHO_NEIGHBOR_MASKS,
    ROOM_BLOCKED,
    ROOM_CLEAR,
    ROOM_CLUTTERED,
    ROOM_DECK,
    ROOM_STATE_NAMES,
    ROOM_ZONES_BY_IDX,
    SEAT_ORDER,
    SHABBAT_BEGINS_CLOCK_IDX,
    SLOW_DOUBLE_TROUBLE,
    SLOW_DOWN_DECK,
    SLOW_SINGLE_ZONE,
    SLOW_TIME_FLIES,
    TIME_FLIES_EVENT_CARD,
    TIME_FLIES_SLOW_IDX,
    TOOL_DECK,
    TOOL_EARLY_PREP,
    TOOL_ICE_COFFEE,
    TOOL_KIND_BY_IDX,
    TOOL_SNACK_SUMMONS,
    ZONE_DOWNSTAIRS,
    ZONE_KITCHEN,
    ZONE_SHORT_NAMES,
    ZONE_TABLE,
    ZONE_UPSTAIRS,
    DifficultyId,
)
from sim.rulesets import RuleSet, get_ruleset

T = TypeVar("T")

# ---------------------------------------------------------------------------
# Bitmask Constants & Helpers (18-bit rooms_mask: 2 bits per slot 0..8)
#   00 (0) = CLEAR, 01 (1) = CLUTTERED, 10 (2) = BLOCKED
# ---------------------------------------------------------------------------

CLUTTERED_BITS_MASK = 0x15555  # even bits: 0, 2, 4, 6, 8, 10, 12, 14, 16
BLOCKED_BITS_MASK = 0x2AAAA    # odd bits:  1, 3, 5, 7, 9, 11, 13, 15, 17
ALL_BOARD_SLOTS: tuple[int, ...] = (0, 1, 2, 3, 4, 5, 6, 7, 8)
MAX_OVERFLOW_DEPTH = 1


def get_room_state(rooms_mask: int, slot: int) -> int:
    return (rooms_mask >> (slot << 1)) & 3


def set_room_state(rooms_mask: int, slot: int, state_val: int) -> int:
    shift = slot << 1
    return (rooms_mask & ~(3 << shift)) | (state_val << shift)


def count_blocked_rooms(rooms_mask: int) -> int:
    return (rooms_mask & BLOCKED_BITS_MASK).bit_count()


def count_cluttered_rooms(rooms_mask: int) -> int:
    return (rooms_mask & CLUTTERED_BITS_MASK).bit_count()


def has_any_cluttered(rooms_mask: int) -> bool:
    return bool(rooms_mask & CLUTTERED_BITS_MASK)


def all_rooms_blocked(rooms_mask: int) -> bool:
    return (rooms_mask & BLOCKED_BITS_MASK) == BLOCKED_BITS_MASK


def pick_cluttered_first_in_slots(rooms_mask: int, slots: tuple[int, ...]) -> int | None:
    """Universal Cluttered-First targeting: 1st Cluttered in L->R T->B order, else 1st Clear, else None."""
    first_clear = -1
    for s in slots:
        st = (rooms_mask >> (s << 1)) & 3
        if st == ROOM_CLUTTERED:
            return s
        if st == ROOM_CLEAR and first_clear < 0:
            first_clear = s
    return first_clear if first_clear >= 0 else None


def _apply_room_hit_mask(rooms_mask: int, abba_slot: int, target_slot: int) -> tuple[int, str]:
    """Apply a single Slow-Down hit to target_slot on rooms_mask.

    Returns (new_rooms_mask, outcome_kind) where outcome_kind in {'CLUTTERED', 'BARRIER', 'BLOCKED'}.
    """
    shift = target_slot << 1
    cur = (rooms_mask >> shift) & 3
    if cur == ROOM_CLEAR:
        return (rooms_mask & ~(3 << shift)) | (ROOM_CLUTTERED << shift), "CLUTTERED"
    # cur == ROOM_CLUTTERED -> Abba's Always-On Clutter Guard
    if abba_slot == target_slot:
        return rooms_mask, "BARRIER"
    return (rooms_mask & ~(3 << shift)) | (ROOM_BLOCKED << shift), "BLOCKED"


def _compute_ready_tool_counts(ready_tools: tuple[int, ...]) -> tuple[int, int, int]:
    ic = 0
    ss = 0
    av = 0
    for tid in ready_tools:
        k = TOOL_KIND_BY_IDX[tid]
        if k == TOOL_ICE_COFFEE:
            ic += 1
        elif k == TOOL_SNACK_SUMMONS:
            ss += 1
        else:
            av += 1
    return (ic, ss, av)


def _compute_done_mask(done_chores: tuple[int, ...]) -> int:
    mask = 0
    for cid in done_chores:
        mask |= 1 << cid
    return mask


# ---------------------------------------------------------------------------
# Exact 32-bit JS-Compatible mulberry32 PRNG & Fisher-Yates Shuffle
# ---------------------------------------------------------------------------


def mulberry32(seed: int) -> Callable[[], float]:
    """Exact bit-for-bit match of src/engine/helpers.ts mulberry32."""
    a = seed & 0xFFFFFFFF

    def rng() -> float:
        nonlocal a
        a = (a + 0x6D2B79F5) & 0xFFFFFFFF
        t = ((a ^ (a >> 15)) * (1 | a)) & 0xFFFFFFFF
        t = ((t + ((t ^ (t >> 7)) * (61 | t))) ^ t) & 0xFFFFFFFF
        return (t ^ (t >> 14)) / 4294967296.0

    return rng


def shuffle_with_rng(items: Sequence[T], rng: Callable[[], float]) -> list[T]:
    """Exact bit-for-bit match of src/engine/helpers.ts shuffleWithRng."""
    arr = list(items)
    for i in range(len(arr) - 1, 0, -1):
        j = int(rng() * (i + 1))
        arr[i], arr[j] = arr[j], arr[i]
    return arr


def reshuffle_rng(seed: int, total_turns: int, round_num: int) -> Callable[[], float]:
    """Exact Event Discard reshuffle re-seed from src/engine/events.ts:101."""
    return mulberry32(seed + total_turns * 7919 + round_num * 131)


# ---------------------------------------------------------------------------
# Immutable Per-Game Board Layout & Structured Engine Types
# ---------------------------------------------------------------------------


@dataclass(frozen=True, slots=True)
class BoardLayout:
    room_ids: tuple[int, ...]                 # length 9, indices into ROOM_DECK (0..11)
    room_zones: tuple[int, ...]               # length 9, zone indices (0..3)
    zone_slots: tuple[tuple[int, ...], ...]   # length 4, slots per zone in L->R T->B order
    zone_blocked_masks: tuple[int, int, int, int]
    ruleset: RuleSet


def make_board_layout(room_ids: tuple[int, ...], ruleset: RuleSet) -> BoardLayout:
    room_zones = tuple(ROOM_ZONES_BY_IDX[rid] for rid in room_ids)
    z_lists: list[list[int]] = [[], [], [], []]
    z_bmasks = [0, 0, 0, 0]
    for slot, z in enumerate(room_zones):
        z_lists[z].append(slot)
        z_bmasks[z] |= ROOM_BLOCKED << (slot << 1)
    return BoardLayout(
        room_ids=room_ids,
        room_zones=room_zones,
        zone_slots=(tuple(z_lists[0]), tuple(z_lists[1]), tuple(z_lists[2]), tuple(z_lists[3])),
        zone_blocked_masks=(z_bmasks[0], z_bmasks[1], z_bmasks[2], z_bmasks[3]),
        ruleset=ruleset,
    )


@dataclass(frozen=True, slots=True)
class LegalMove:
    target_slot: int
    kind: str  # "WALK" | "TURBO_CRAWL"
    label: str
    reason: str


@dataclass(frozen=True, slots=True)
class ActionCandidate:
    id: str
    type: str
    label: str
    detail: str
    category: str  # "TIDY" | "CHORE" | "ERRAND" | "HANDOFF" | "TOOL"
    is_free: bool = False
    chore_id: str | None = None
    chore_idx: int | None = None
    tool_id: str | None = None
    tool_idx: int | None = None
    target_helper_id: str | None = None
    target_helper_idx: int | None = None
    bonus_tag: str | None = None


@dataclass(frozen=True, slots=True)
class DisabledActionHint:
    label: str
    reason: str


@dataclass(frozen=True, slots=True)
class ActionEvaluation:
    legal: list[ActionCandidate]
    disabled_hints: list[DisabledActionHint]


@dataclass(frozen=True, slots=True)
class PendingSubstep:
    kind: str  # "ICE_COFFEE_PICK" | "SNACK_SUMMONS_PICK"
    tool_id: str
    tool_idx: int
    selected_slots: tuple[int, ...] = ()
    eligible_slots: tuple[int, ...] = ()
    eligible_helpers: tuple[int, ...] = ()


@dataclass(frozen=True, slots=True)
class EventEffectNote:
    kind: str
    text: str
    slot_index: int | None = None
    room_name: str | None = None


@dataclass(frozen=True, slots=True)
class EventResolutionSummary:
    drawn_card: int | None  # 0..27 or None
    reshuffled_discard: bool
    notes: tuple[EventEffectNote, ...]
    highlighted_slots: tuple[int, ...]
    drawn_cards: tuple[int, ...] = ()

    @property
    def drawn_card_id(self) -> str | None:
        return EVENT_CARD_ID[self.drawn_card] if self.drawn_card is not None else None

    @property
    def drawn_card_category(self) -> str | None:
        return EVENT_CARD_CATEGORY[self.drawn_card] if self.drawn_card is not None else None


@dataclass(frozen=True, slots=True)
class LogEntry:
    id: int
    round_num: int
    turn: int
    kind: str  # "SETUP" | "MOVE" | "ACTION" | "EVENT" | "ROUND" | "END"
    message: str
    helper_id: str | None = None


# ---------------------------------------------------------------------------
# Full 72-Card Physical GameState (__slots__)
# ---------------------------------------------------------------------------


class GameState:
    """Compact __slots__ physical 72-card game state with exact TS parity."""

    __slots__ = (
        "seed",
        "difficulty",
        "layout",
        "ruleset",
        "round_num",
        "turn_in_round",
        "total_turns",
        "active_helper",
        "actions_remaining",
        "mommy_free_errand_used",
        "phase",
        "rooms_mask",
        "boxed_rooms",
        "helper_pos",
        "carried_errands",
        "chore_row",
        "chore_deck",
        "done_chores",
        "done_mask",
        "boxed_chores",
        "clock_row",
        "clock_flipped_count",
        "boxed_clock_cards",
        "clock_shields",
        "ready_tools",
        "ready_tool_counts",
        "boxed_tools",
        "event_deck",
        "event_discard",
        "boxed_slow_downs",
        "priority_chore_id",
        "reshuffle_count",
        "ever_revealed_tool_mask",
        "pending_substep",
        "last_event",
        "last_action_note",
        "loss_reason",
        "track_log",
        "log",
        "next_log_id",
    )

    def __init__(
        self,
        *,
        seed: int,
        difficulty: DifficultyId,
        layout: BoardLayout,
        round_num: int,
        turn_in_round: int,
        total_turns: int,
        active_helper: int,
        actions_remaining: int,
        mommy_free_errand_used: bool,
        phase: str,
        rooms_mask: int,
        boxed_rooms: tuple[int, ...],
        helper_pos: tuple[int, int, int, int],
        carried_errands: tuple[tuple[int, ...], tuple[int, ...], tuple[int, ...], tuple[int, ...]],
        chore_row: tuple[int, ...],
        chore_deck: tuple[int, ...],
        done_chores: tuple[int, ...],
        done_mask: int,
        boxed_chores: tuple[int, ...],
        clock_row: tuple[int, ...],
        clock_flipped_count: int,
        boxed_clock_cards: tuple[int, ...],
        clock_shields: tuple[int, ...],
        ready_tools: tuple[int, ...],
        ready_tool_counts: tuple[int, int, int],
        boxed_tools: tuple[int, ...],
        event_deck: tuple[int, ...],
        event_discard: tuple[int, ...],
        boxed_slow_downs: tuple[int, ...],
        priority_chore_id: int | None,
        reshuffle_count: int,
        ever_revealed_tool_mask: int,
        pending_substep: PendingSubstep | None = None,
        last_event: EventResolutionSummary | None = None,
        last_action_note: str | None = None,
        loss_reason: str | None = None,
        track_log: bool = False,
        log: tuple[LogEntry, ...] = (),
        next_log_id: int = 1,
    ) -> None:
        self.seed = seed
        self.difficulty = difficulty
        self.layout = layout
        self.ruleset = layout.ruleset
        self.round_num = round_num
        self.turn_in_round = turn_in_round
        self.total_turns = total_turns
        self.active_helper = active_helper
        self.actions_remaining = actions_remaining
        self.mommy_free_errand_used = mommy_free_errand_used
        self.phase = phase
        self.rooms_mask = rooms_mask
        self.boxed_rooms = boxed_rooms
        self.helper_pos = helper_pos
        self.carried_errands = carried_errands
        self.chore_row = chore_row
        self.chore_deck = chore_deck
        self.done_chores = done_chores
        self.done_mask = done_mask
        self.boxed_chores = boxed_chores
        self.clock_row = clock_row
        self.clock_flipped_count = clock_flipped_count
        self.boxed_clock_cards = boxed_clock_cards
        self.clock_shields = clock_shields
        self.ready_tools = ready_tools
        self.ready_tool_counts = ready_tool_counts
        self.boxed_tools = boxed_tools
        self.event_deck = event_deck
        self.event_discard = event_discard
        self.boxed_slow_downs = boxed_slow_downs
        self.priority_chore_id = priority_chore_id
        self.reshuffle_count = reshuffle_count
        self.ever_revealed_tool_mask = ever_revealed_tool_mask
        self.pending_substep = pending_substep
        self.last_event = last_event
        self.last_action_note = last_action_note
        self.loss_reason = loss_reason
        self.track_log = track_log
        self.log = log
        self.next_log_id = next_log_id

    @property
    def active_helper_id(self) -> str:
        return SEAT_ORDER[self.active_helper]

    @property
    def clock_remaining(self) -> int:
        return len(self.clock_row) - self.clock_flipped_count

    @property
    def room_ids(self) -> tuple[int, ...]:
        return self.layout.room_ids

    @property
    def room_zones(self) -> tuple[int, ...]:
        return self.layout.room_zones

    def room_state(self, slot: int) -> int:
        return (self.rooms_mask >> (slot << 1)) & 3

    def room_state_name(self, slot: int) -> str:
        return ROOM_STATE_NAMES[(self.rooms_mask >> (slot << 1)) & 3]

    def _copy(self) -> GameState:
        ns = GameState.__new__(GameState)
        ns.seed = self.seed
        ns.difficulty = self.difficulty
        ns.layout = self.layout
        ns.ruleset = self.ruleset
        ns.round_num = self.round_num
        ns.turn_in_round = self.turn_in_round
        ns.total_turns = self.total_turns
        ns.active_helper = self.active_helper
        ns.actions_remaining = self.actions_remaining
        ns.mommy_free_errand_used = self.mommy_free_errand_used
        ns.phase = self.phase
        ns.rooms_mask = self.rooms_mask
        ns.boxed_rooms = self.boxed_rooms
        ns.helper_pos = self.helper_pos
        ns.carried_errands = self.carried_errands
        ns.chore_row = self.chore_row
        ns.chore_deck = self.chore_deck
        ns.done_chores = self.done_chores
        ns.done_mask = self.done_mask
        ns.boxed_chores = self.boxed_chores
        ns.clock_row = self.clock_row
        ns.clock_flipped_count = self.clock_flipped_count
        ns.boxed_clock_cards = self.boxed_clock_cards
        ns.clock_shields = self.clock_shields
        ns.ready_tools = self.ready_tools
        ns.ready_tool_counts = self.ready_tool_counts
        ns.boxed_tools = self.boxed_tools
        ns.event_deck = self.event_deck
        ns.event_discard = self.event_discard
        ns.boxed_slow_downs = self.boxed_slow_downs
        ns.priority_chore_id = self.priority_chore_id
        ns.reshuffle_count = self.reshuffle_count
        ns.ever_revealed_tool_mask = self.ever_revealed_tool_mask
        ns.pending_substep = self.pending_substep
        ns.last_event = self.last_event
        ns.last_action_note = self.last_action_note
        ns.loss_reason = self.loss_reason
        ns.track_log = self.track_log
        ns.log = self.log
        ns.next_log_id = self.next_log_id
        return ns

    def to_dict(self) -> dict[str, Any]:
        """Serialize full GameState to JSON-compatible dict (for CLI sessions/debugging)."""
        sub = None
        if self.pending_substep is not None:
            sub = {
                "kind": self.pending_substep.kind,
                "tool_id": self.pending_substep.tool_id,
                "tool_idx": self.pending_substep.tool_idx,
                "selected_slots": list(self.pending_substep.selected_slots),
                "eligible_slots": list(self.pending_substep.eligible_slots),
                "eligible_helpers": list(self.pending_substep.eligible_helpers),
            }
        last_ev = None
        if self.last_event is not None:
            last_ev = {
                "drawn_card": self.last_event.drawn_card,
                "reshuffled_discard": self.last_event.reshuffled_discard,
                "notes": [
                    {
                        "kind": n.kind,
                        "text": n.text,
                        "slot_index": n.slot_index,
                        "room_name": n.room_name,
                    }
                    for n in self.last_event.notes
                ],
                "highlighted_slots": list(self.last_event.highlighted_slots),
                "drawn_cards": list(self.last_event.drawn_cards),
            }
        return {
            "seed": self.seed,
            "difficulty": self.difficulty,
            "ruleset": self.ruleset.to_dict(),
            "room_ids": list(self.layout.room_ids),
            "boxed_rooms": list(self.boxed_rooms),
            "round_num": self.round_num,
            "turn_in_round": self.turn_in_round,
            "total_turns": self.total_turns,
            "active_helper": self.active_helper,
            "actions_remaining": self.actions_remaining,
            "mommy_free_errand_used": self.mommy_free_errand_used,
            "phase": self.phase,
            "rooms_mask": self.rooms_mask,
            "helper_pos": list(self.helper_pos),
            "carried_errands": [list(c) for c in self.carried_errands],
            "chore_row": list(self.chore_row),
            "chore_deck": list(self.chore_deck),
            "done_chores": list(self.done_chores),
            "boxed_chores": list(self.boxed_chores),
            "clock_row": list(self.clock_row),
            "clock_flipped_count": self.clock_flipped_count,
            "boxed_clock_cards": list(self.boxed_clock_cards),
            "clock_shields": list(self.clock_shields),
            "ready_tools": list(self.ready_tools),
            "boxed_tools": list(self.boxed_tools),
            "event_deck": list(self.event_deck),
            "event_discard": list(self.event_discard),
            "boxed_slow_downs": list(self.boxed_slow_downs),
            "priority_chore_id": self.priority_chore_id,
            "reshuffle_count": self.reshuffle_count,
            "ever_revealed_tool_mask": self.ever_revealed_tool_mask,
            "pending_substep": sub,
            "last_event": last_ev,
            "last_action_note": self.last_action_note,
            "loss_reason": self.loss_reason,
            "track_log": self.track_log,
            "log": [
                {
                    "id": e.id,
                    "round_num": e.round_num,
                    "turn": e.turn,
                    "kind": e.kind,
                    "message": e.message,
                    "helper_id": e.helper_id,
                }
                for e in self.log
            ],
            "next_log_id": self.next_log_id,
        }

    @classmethod
    def from_dict(cls, data: dict[str, Any]) -> GameState:
        rs = RuleSet.from_dict(data["ruleset"])
        layout = make_board_layout(tuple(int(x) for x in data["room_ids"]), rs)
        done_chores = tuple(int(x) for x in data["done_chores"])
        ready_tools = tuple(int(x) for x in data["ready_tools"])
        sub_raw = data.get("pending_substep")
        sub = (
            PendingSubstep(
                kind=sub_raw["kind"],
                tool_id=sub_raw["tool_id"],
                tool_idx=int(sub_raw["tool_idx"]),
                selected_slots=tuple(int(x) for x in sub_raw.get("selected_slots", ())),
                eligible_slots=tuple(int(x) for x in sub_raw.get("eligible_slots", ())),
                eligible_helpers=tuple(int(x) for x in sub_raw.get("eligible_helpers", ())),
            )
            if sub_raw is not None
            else None
        )
        ev_raw = data.get("last_event")
        last_ev = (
            EventResolutionSummary(
                drawn_card=ev_raw["drawn_card"],
                reshuffled_discard=bool(ev_raw["reshuffled_discard"]),
                notes=tuple(
                    EventEffectNote(
                        kind=n["kind"],
                        text=n["text"],
                        slot_index=n.get("slot_index"),
                        room_name=n.get("room_name"),
                    )
                    for n in ev_raw.get("notes", ())
                ),
                highlighted_slots=tuple(int(x) for x in ev_raw.get("highlighted_slots", ())),
                drawn_cards=tuple(int(x) for x in ev_raw.get("drawn_cards", ())),
            )
            if ev_raw is not None
            else None
        )
        log = tuple(
            LogEntry(
                id=int(e["id"]),
                round_num=int(e["round_num"]),
                turn=int(e["turn"]),
                kind=e["kind"],
                message=e["message"],
                helper_id=e.get("helper_id"),
            )
            for e in data.get("log", ())
        )
        hp = data["helper_pos"]
        ce = data["carried_errands"]
        return cls(
            seed=int(data["seed"]),
            difficulty=data["difficulty"],
            layout=layout,
            round_num=int(data["round_num"]),
            turn_in_round=int(data["turn_in_round"]),
            total_turns=int(data["total_turns"]),
            active_helper=int(data["active_helper"]),
            actions_remaining=int(data["actions_remaining"]),
            mommy_free_errand_used=bool(data["mommy_free_errand_used"]),
            phase=data["phase"],
            rooms_mask=int(data["rooms_mask"]),
            boxed_rooms=tuple(int(x) for x in data["boxed_rooms"]),
            helper_pos=(int(hp[0]), int(hp[1]), int(hp[2]), int(hp[3])),
            carried_errands=(
                tuple(int(x) for x in ce[0]),
                tuple(int(x) for x in ce[1]),
                tuple(int(x) for x in ce[2]),
                tuple(int(x) for x in ce[3]),
            ),
            chore_row=tuple(int(x) for x in data["chore_row"]),
            chore_deck=tuple(int(x) for x in data["chore_deck"]),
            done_chores=done_chores,
            done_mask=_compute_done_mask(done_chores),
            boxed_chores=tuple(int(x) for x in data["boxed_chores"]),
            clock_row=tuple(int(x) for x in data["clock_row"]),
            clock_flipped_count=int(data["clock_flipped_count"]),
            boxed_clock_cards=tuple(int(x) for x in data["boxed_clock_cards"]),
            clock_shields=tuple(int(x) for x in data["clock_shields"]),
            ready_tools=ready_tools,
            ready_tool_counts=_compute_ready_tool_counts(ready_tools),
            boxed_tools=tuple(int(x) for x in data["boxed_tools"]),
            event_deck=tuple(int(x) for x in data["event_deck"]),
            event_discard=tuple(int(x) for x in data["event_discard"]),
            boxed_slow_downs=tuple(int(x) for x in data["boxed_slow_downs"]),
            priority_chore_id=data.get("priority_chore_id"),
            reshuffle_count=int(data.get("reshuffle_count", 0)),
            ever_revealed_tool_mask=int(data.get("ever_revealed_tool_mask", 0)),
            pending_substep=sub,
            last_event=last_ev,
            last_action_note=data.get("last_action_note"),
            loss_reason=data.get("loss_reason"),
            track_log=bool(data.get("track_log", False)),
            log=log,
            next_log_id=int(data.get("next_log_id", 1)),
        )


def clone_state(state: GameState, **overrides: Any) -> GameState:
    """Create a modified copy of GameState, keeping derived masks/counts synced."""
    ns = state._copy()
    if "room_ids" in overrides or "ruleset" in overrides:
        new_rids = tuple(overrides.pop("room_ids", state.layout.room_ids))
        new_rs = overrides.pop("ruleset", state.ruleset)
        ns.layout = make_board_layout(new_rids, new_rs)
        ns.ruleset = new_rs
    for k, v in overrides.items():
        setattr(ns, k, v)
    if "done_chores" in overrides and "done_mask" not in overrides:
        ns.done_mask = _compute_done_mask(ns.done_chores)
    if "ready_tools" in overrides and "ready_tool_counts" not in overrides:
        ns.ready_tool_counts = _compute_ready_tool_counts(ns.ready_tools)
    return ns


def _append_log(
    state: GameState,
    kind: str,
    message: str,
    helper_id: str | None = None,
) -> None:
    """Mutates newly-cloned `state` in place to append a log entry when track_log is True."""
    if not state.track_log:
        return
    entry = LogEntry(
        id=state.next_log_id,
        round_num=state.round_num,
        turn=state.total_turns,
        kind=kind,
        message=message,
        helper_id=helper_id,
    )
    state.log = state.log + (entry,)
    state.next_log_id += 1


# ---------------------------------------------------------------------------
# 72-Card Conservation Audit
# ---------------------------------------------------------------------------


def count_all_physical_cards(state: GameState) -> dict[str, int]:
    """Count all physical cards across every pile (must always total 72)."""
    rooms = len(state.layout.room_ids) + len(state.boxed_rooms)
    helpers = len(state.helper_pos)
    carried = (
        len(state.carried_errands[0])
        + len(state.carried_errands[1])
        + len(state.carried_errands[2])
        + len(state.carried_errands[3])
    )
    chores = (
        len(state.chore_row)
        + len(state.chore_deck)
        + len(state.done_chores)
        + len(state.boxed_chores)
        + carried
    )
    clock = len(state.clock_row) + len(state.boxed_clock_cards)
    event_tools = sum(1 for c in state.event_deck if c < 10)
    discard_tools = sum(1 for c in state.event_discard if c < 10)
    tools = (
        len(state.ready_tools)
        + len(state.boxed_tools)
        + len(state.clock_shields)
        + event_tools
        + discard_tools
    )
    event_slow = sum(1 for c in state.event_deck if c >= 10)
    discard_slow = sum(1 for c in state.event_discard if c >= 10)
    slow_downs = event_slow + discard_slow + len(state.boxed_slow_downs)
    total = rooms + helpers + chores + clock + tools + slow_downs
    return {
        "rooms": rooms,
        "helpers": helpers,
        "chores": chores,
        "clock": clock,
        "tools": tools,
        "slow_downs": slow_downs,
        "total": total,
    }


def assert_72_cards(state: GameState) -> None:
    """Assert exact 72-card conservation AND zero duplicate/missing card IDs."""
    c = count_all_physical_cards(state)
    assert c["rooms"] == 12, f"rooms={c['rooms']}"
    assert c["helpers"] == 4, f"helpers={c['helpers']}"
    assert c["chores"] == 18, f"chores={c['chores']}"
    assert c["clock"] == 10, f"clock={c['clock']}"
    assert c["tools"] == 10, f"tools={c['tools']}"
    assert c["slow_downs"] == 18, f"slow_downs={c['slow_downs']}"
    assert c["total"] == 72, f"total={c['total']}"

    # Verify exact set of IDs per deck (catches duplicate or corrupted cards)
    all_rooms = list(state.layout.room_ids) + list(state.boxed_rooms)
    assert sorted(all_rooms) == list(range(12)), f"corrupted rooms: {all_rooms}"

    all_chores = (
        list(state.chore_row)
        + list(state.chore_deck)
        + list(state.done_chores)
        + list(state.boxed_chores)
        + [cid for h_err in state.carried_errands for cid in h_err]
    )
    assert sorted(all_chores) == list(range(18)), f"corrupted chores: {all_chores}"

    all_clock = list(state.clock_row) + list(state.boxed_clock_cards)
    assert sorted(all_clock) == list(range(10)), f"corrupted clock: {all_clock}"

    all_tools = (
        list(state.ready_tools)
        + list(state.boxed_tools)
        + list(state.clock_shields)
        + [x for x in state.event_deck if x < 10]
        + [x for x in state.event_discard if x < 10]
    )
    assert sorted(all_tools) == list(range(10)), f"corrupted tools: {all_tools}"

    all_slows = (
        [x - 10 for x in state.event_deck if x >= 10]
        + [x - 10 for x in state.event_discard if x >= 10]
        + list(state.boxed_slow_downs)
    )
    assert sorted(all_slows) == list(range(18)), f"corrupted slow_downs: {all_slows}"


# ---------------------------------------------------------------------------
# Game Setup (100% TS Parity for v3_official + Full RuleSet Support)
# ---------------------------------------------------------------------------


def create_initial_game_state(
    difficulty: DifficultyId = "STANDARD",
    seed: int = 1,
    ruleset: RuleSet | None = None,
    track_log: bool = False,
) -> GameState:
    """Create initial GameState matching src/engine/setup.ts bit-for-bit for v3_official."""
    rs = ruleset if ruleset is not None else get_ruleset("v3_official", difficulty)
    diff: DifficultyId = rs.difficulty if ruleset is not None else difficulty
    rng = mulberry32(seed)

    # 1. Build 3x3 House (exact ROOM_DECK order & missing-zone bottom-right swap)
    shuffled_rooms = shuffle_with_rng(range(12), rng)
    grid_cards = shuffled_rooms[:9]
    boxed_rooms = shuffled_rooms[9:]

    present_zones = {ROOM_ZONES_BY_IDX[r] for r in grid_cards}
    for z in range(4):  # KITCHEN, DOWNSTAIRS, TABLE, UPSTAIRS
        if z not in present_zones:
            for swap_idx, r in enumerate(boxed_rooms):
                if ROOM_ZONES_BY_IDX[r] == z:
                    displaced = grid_cards[8]
                    grid_cards[8] = r
                    boxed_rooms[swap_idx] = displaced
                    break
            break

    layout = make_board_layout(tuple(grid_cards), rs)

    # 2. Starting Clutter & Blocked slots
    rooms_mask = 0
    for s in rs.starting_clutter_slots:
        rooms_mask = set_room_state(rooms_mask, s, ROOM_CLUTTERED)
    for s in rs.starting_blocked_slots:
        rooms_mask = set_room_state(rooms_mask, s, ROOM_BLOCKED)

    # 3. Place 4 Helpers
    if rs.helpers_start_together_slot is not None:
        h = rs.helpers_start_together_slot
        helper_pos = (h, h, h, h)
    else:
        helper_pos = HELPER_START_SLOTS

    # 4. Single-shuffle Chore deal
    shuffled_chores = shuffle_with_rng(range(18), rng)
    active_chores = shuffled_chores[: rs.total_chores]
    boxed_chores = tuple(shuffled_chores[rs.total_chores :])
    row_len = min(rs.chore_row_target, len(active_chores))
    chore_row = tuple(active_chores[:row_len])
    chore_deck = tuple(active_chores[row_len:])

    # 5. Shabbat Clock (clock_length - 1 Friday Afternoon + Shabbat Begins! on far right)
    afternoon_count = rs.clock_length - 1
    clock_row = tuple(range(afternoon_count)) + (SHABBAT_BEGINS_CLOCK_IDX,)
    boxed_clock_cards = tuple(range(afternoon_count, 9))

    # 6. Tools & Slow-Downs
    if rs.max_aviel_in_play == 3:
        shuffled_tools = shuffle_with_rng(range(10), rng)
        pre_boxed_aviels: list[int] = []
    else:
        # Filter excess Cousin Aviel cards (indices 7, 8, 9) into box before dealing
        eligible_tools = list(range(7)) + list(range(7, 7 + rs.max_aviel_in_play))
        pre_boxed_aviels = list(range(7 + rs.max_aviel_in_play, 10))
        shuffled_tools = shuffle_with_rng(eligible_tools, rng)

    n_ready = rs.starting_toolbox_count
    n_event_tools = rs.event_deck_tool_count
    ready_tools = tuple(shuffled_tools[:n_ready])
    event_tools = shuffled_tools[n_ready : n_ready + n_event_tools]
    boxed_tools = tuple(shuffled_tools[n_ready + n_event_tools :] + pre_boxed_aviels)

    if rs.box_time_flies:
        active_slows = [10 + i for i in range(17)]
        boxed_slow_downs = (TIME_FLIES_SLOW_IDX,)
    else:
        active_slows = [10 + i for i in range(18)]
        boxed_slow_downs = ()

    event_deck_list = shuffle_with_rng(event_tools + active_slows, rng)
    event_discard_list: list[int] = []

    # Optional setup_slowdown_flips (flips non-Time-Flies Slow-Downs during setup -> Event Discard)
    if rs.setup_slowdown_flips > 0:
        flips_left = rs.setup_slowdown_flips
        remaining_deck: list[int] = []
        for card in event_deck_list:
            if flips_left > 0 and card >= 10 and card != TIME_FLIES_EVENT_CARD:
                slow = SLOW_DOWN_DECK[card - 10]
                zones_to_hit = (
                    (slow.zone,) if slow.kind == SLOW_SINGLE_ZONE and slow.zone is not None
                    else (slow.zones if slow.zones is not None else ())
                )
                for z in zones_to_hit:
                    slot = pick_cluttered_first_in_slots(rooms_mask, layout.zone_slots[z])
                    if slot is not None:
                        # During setup, helpers are not defending with Clutter Guard
                        shift = slot << 1
                        cur = (rooms_mask >> shift) & 3
                        nxt = ROOM_CLUTTERED if cur == ROOM_CLEAR else ROOM_BLOCKED
                        rooms_mask = (rooms_mask & ~(3 << shift)) | (nxt << shift)
                event_discard_list.append(card)
                flips_left -= 1
            else:
                remaining_deck.append(card)
        event_deck_list = remaining_deck

    event_deck = tuple(event_deck_list)
    event_discard = tuple(event_discard_list)

    # Track publicly revealed Tools (initial Toolbox + face-up top card if telegraphed)
    ever_revealed_tool_mask = 0
    for tid in ready_tools:
        ever_revealed_tool_mask |= 1 << tid
    if rs.telegraphed_next_event and event_deck and event_deck[0] < 10:
        ever_revealed_tool_mask |= 1 << event_deck[0]

    # Priority leftmost mission (physical push-forward)
    priority_chore_id: int | None = None
    if rs.priority_leftmost_mission != "NONE" and chore_row:
        priority_chore_id = chore_row[0]

    log: tuple[LogEntry, ...] = ()
    next_log_id = 1
    if track_log:
        cluttered_names = " & ".join(
            ROOM_DECK[layout.room_ids[s]].name
            for s in range(9)
            if get_room_state(rooms_mask, s) == ROOM_CLUTTERED
        )
        log = (
            LogEntry(
                id=1,
                round_num=1,
                turn=1,
                kind="SETUP",
                message=(
                    f"{diff.title()} game started ({rs.total_chores} Missions, "
                    f"{rs.clock_length} Clock cards). Starting clutter: {cluttered_names}."
                ),
            ),
        )
        next_log_id = 2

    return GameState(
        seed=seed,
        difficulty=diff,
        layout=layout,
        round_num=1,
        turn_in_round=1,
        total_turns=1,
        active_helper=HELPER_ABBA,
        actions_remaining=2,
        mommy_free_errand_used=False,
        phase="TURN",
        rooms_mask=rooms_mask,
        boxed_rooms=tuple(boxed_rooms),
        helper_pos=helper_pos,
        carried_errands=((), (), (), ()),
        chore_row=chore_row,
        chore_deck=chore_deck,
        done_chores=(),
        done_mask=0,
        boxed_chores=boxed_chores,
        clock_row=clock_row,
        clock_flipped_count=0,
        boxed_clock_cards=boxed_clock_cards,
        clock_shields=(),
        ready_tools=ready_tools,
        ready_tool_counts=_compute_ready_tool_counts(ready_tools),
        boxed_tools=boxed_tools,
        event_deck=event_deck,
        event_discard=event_discard,
        boxed_slow_downs=boxed_slow_downs,
        priority_chore_id=priority_chore_id,
        reshuffle_count=0,
        ever_revealed_tool_mask=ever_revealed_tool_mask,
        pending_substep=None,
        last_event=None,
        last_action_note=None,
        loss_reason=None,
        track_log=track_log,
        log=log,
        next_log_id=next_log_id,
    )


# ---------------------------------------------------------------------------
# Helper Queries & Rules Evaluation (Full TS Parity + House Rules)
# ---------------------------------------------------------------------------


def get_helpers_in_slot(state: GameState, slot: int) -> list[int]:
    hp = state.helper_pos
    return [h for h in range(4) if hp[h] == slot]


def get_teammates_in_slot(state: GameState, slot: int, exclude_helper: int) -> list[int]:
    hp = state.helper_pos
    return [h for h in range(4) if h != exclude_helper and hp[h] == slot]


def has_nael_cluttered_boost(rooms_mask: int, helper_pos: tuple[int, int, int, int], slot: int) -> bool:
    if ((rooms_mask >> (slot << 1)) & 3) != ROOM_CLUTTERED:
        return False
    if helper_pos[HELPER_NAEL] != slot:
        return False
    return (
        helper_pos[HELPER_ABBA] == slot
        or helper_pos[HELPER_MOMMY] == slot
        or helper_pos[HELPER_MEKIMI] == slot
    )


def get_legal_moves(state: GameState) -> list[LegalMove]:
    """Exact match of src/engine/movement.ts (+ Tier 1 blocked_stops_movement toggle)."""
    if state.phase != "TURN" or state.actions_remaining <= 0:
        return []

    active = state.active_helper
    start_slot = state.helper_pos[active]

    if state.ruleset.blocked_stops_movement and get_room_state(state.rooms_mask, start_slot) == ROOM_BLOCKED:
        return []

    ortho_mask = ORTHO_NEIGHBOR_MASKS[start_slot]
    room_ids = state.layout.room_ids
    moves: list[LegalMove] = []

    if active == HELPER_MEKIMI:
        for slot in range(9):
            if slot == start_slot:
                continue
            is_ortho = bool(ortho_mask & (1 << slot))
            rname = ROOM_DECK[room_ids[slot]].name
            moves.append(
                LegalMove(
                    target_slot=slot,
                    kind="WALK" if is_ortho else "TURBO_CRAWL",
                    label="Walk (1 Action)" if is_ortho else "Turbo Crawl! (1 Action)",
                    reason=(
                        f"Walk into {rname}"
                        if is_ortho
                        else f"Mekimi crawls straight across to {rname}!"
                    ),
                )
            )
        return moves

    for nbr in ORTHO_NEIGHBORS[start_slot]:
        rname = ROOM_DECK[room_ids[nbr]].name
        moves.append(
            LegalMove(
                target_slot=nbr,
                kind="WALK",
                label="Walk (1 Action)",
                reason=f"Walk 1 room into {rname}",
            )
        )
    return moves


def get_action_evaluation(state: GameState) -> ActionEvaluation:
    """Exact match of src/engine/actions.ts (+ zone_blocked_lockout & errand_carry_limit)."""
    legal: list[ActionCandidate] = []
    disabled_hints: list[DisabledActionHint] = []

    rs = state.ruleset
    active = state.active_helper
    slot = state.helper_pos[active]
    room_state = get_room_state(state.rooms_mask, slot)
    room_card = ROOM_DECK[state.layout.room_ids[slot]]
    room_zone = state.layout.room_zones[slot]
    teammates_here = get_teammates_in_slot(state, slot, active)
    has_teammate_here = len(teammates_here) > 0
    nael_boost = has_nael_cluttered_boost(state.rooms_mask, state.helper_pos, slot)
    is_clear = room_state == ROOM_CLEAR
    is_cluttered = room_state == ROOM_CLUTTERED
    is_blocked = room_state == ROOM_BLOCKED
    can_errand_here = is_clear or (is_cluttered and active == HELPER_MOMMY)
    can_team_chore_here = is_clear or nael_boost
    zone_locked_out = rs.zone_blocked_lockout and bool(
        state.rooms_mask & state.layout.zone_blocked_masks[room_zone]
    )
    has_ap = state.actions_remaining > 0
    mommy_has_free = active == HELPER_MOMMY and not state.mommy_free_errand_used
    carry_limit = rs.errand_carry_limit

    # 1. Tidy Room (1 Action)
    if has_ap:
        if is_cluttered:
            legal.append(
                ActionCandidate(
                    id="TIDY_CLUTTERED",
                    type="TIDY_CLUTTERED",
                    category="TIDY",
                    label=f"Tidy {room_card.name}",
                    detail="Turn this Cluttered room upright (Clear) — 1 Action.",
                )
            )
        elif is_blocked:
            if has_teammate_here or active == HELPER_ABBA:
                solo = active == HELPER_ABBA and not has_teammate_here
                legal.append(
                    ActionCandidate(
                        id="TIDY_BLOCKED",
                        type="TIDY_BLOCKED",
                        category="TIDY",
                        label=f"Unblock {room_card.name}",
                        detail=(
                            "Abba’s Solo Cleanup flips this Red Blocked room straight back to Clear alone!"
                            if solo
                            else "With 2+ Helpers here, flip this Red Blocked room straight back to Clear."
                        ),
                        bonus_tag="Solo Cleanup" if solo else None,
                    )
                )
            else:
                disabled_hints.append(
                    DisabledActionHint(
                        label=f"Unblock {room_card.name}",
                        reason="Needs 2+ Helpers in this room (or Abba alone with Solo Cleanup).",
                    )
                )

    # 2. Team Chores (1 Action)
    if has_ap:
        for cid in state.chore_row:
            if CHORE_IS_ERRAND[cid] or CHORE_START_ZONE[cid] != room_zone:
                continue
            chore = CHORE_DECK[cid]
            if zone_locked_out:
                disabled_hints.append(
                    DisabledActionHint(
                        label=f"Team Chore: {chore.title}",
                        reason=f"{ZONE_SHORT_NAMES[room_zone]} Zone is locked out while a room in it is Red Blocked!",
                    )
                )
            elif has_teammate_here and can_team_chore_here:
                legal.append(
                    ActionCandidate(
                        id=f"TEAM_{chore.id}",
                        type="TEAM_CHORE",
                        category="CHORE",
                        chore_id=chore.id,
                        chore_idx=cid,
                        label=f"Team Chore: {chore.title}",
                        detail=(
                            "Nael’s Learning Tower Power! lets you finish this Team Chore even while Cluttered!"
                            if nael_boost
                            else "Finish this Team Chore together with your teammate (1 Action)!"
                        ),
                        bonus_tag="Learning Tower Power!" if nael_boost else None,
                    )
                )
            elif not has_teammate_here:
                disabled_hints.append(
                    DisabledActionHint(
                        label=f"Team Chore: {chore.title}",
                        reason="Needs at least 1 teammate in this room.",
                    )
                )
            else:
                disabled_hints.append(
                    DisabledActionHint(
                        label=f"Team Chore: {chore.title}",
                        reason=(
                            "Cannot finish Team Chores in a Red Blocked room — Unblock it first!"
                            if is_blocked
                            else "Room is Cluttered — Tidy it first, or team up with Nael here."
                        ),
                    )
                )

    # 3. Errands: Pick Up & Deliver (1 Action, or FREE once/turn for Mommy!)
    active_carried = state.carried_errands[active]
    if has_ap or mommy_has_free:
        # Pick Up
        under_carry_cap = carry_limit is None or len(active_carried) < carry_limit
        for cid in state.chore_row:
            if not CHORE_IS_ERRAND[cid] or CHORE_START_ZONE[cid] != room_zone:
                continue
            errand = CHORE_DECK[cid]
            end_name = ZONE_SHORT_NAMES[CHORE_END_ZONE[cid]]
            if zone_locked_out:
                if has_ap:
                    disabled_hints.append(
                        DisabledActionHint(
                            label=f"Pick Up: {errand.title}",
                            reason=f"{ZONE_SHORT_NAMES[room_zone]} Zone is locked out while a room in it is Red Blocked!",
                        )
                    )
            elif not under_carry_cap:
                if has_ap:
                    disabled_hints.append(
                        DisabledActionHint(
                            label=f"Pick Up: {errand.title}",
                            reason=f"Carry Limit reached (max {carry_limit} Errand per Helper).",
                        )
                    )
            elif can_errand_here:
                legal.append(
                    ActionCandidate(
                        id=f"PICKUP_{errand.id}",
                        type="PICK_UP_ERRAND",
                        category="ERRAND",
                        is_free=mommy_has_free,
                        chore_id=errand.id,
                        chore_idx=cid,
                        label=f"Pick Up: {errand.title}",
                        detail=(
                            f"FREE via Errand Express! Carry from {ZONE_SHORT_NAMES[errand.zone]} → deliver to {end_name}."
                            if mommy_has_free
                            else f"Carry from {ZONE_SHORT_NAMES[errand.zone]} → deliver to {end_name} (1 Action)."
                        ),
                        bonus_tag=(
                            "FREE · Errand Express!"
                            if mommy_has_free
                            else ("Errand Express" if is_cluttered and active == HELPER_MOMMY else None)
                        ),
                    )
                )
            elif has_ap:
                disabled_hints.append(
                    DisabledActionHint(
                        label=f"Pick Up: {errand.title}",
                        reason=(
                            "Cannot Pick Up Errands in a Red Blocked room."
                            if is_blocked
                            else "Room is Cluttered — Tidy it first (or Mommy can Pick Up in Cluttered rooms!)."
                        ),
                    )
                )

        # Deliver
        for cid in active_carried:
            if CHORE_END_ZONE[cid] != room_zone:
                continue
            errand = CHORE_DECK[cid]
            if zone_locked_out:
                if has_ap:
                    disabled_hints.append(
                        DisabledActionHint(
                            label=f"Deliver: {errand.title}",
                            reason=f"{ZONE_SHORT_NAMES[room_zone]} Zone is locked out while a room in it is Red Blocked!",
                        )
                    )
            elif can_errand_here:
                legal.append(
                    ActionCandidate(
                        id=f"DELIVER_{errand.id}",
                        type="DELIVER_ERRAND",
                        category="ERRAND",
                        is_free=mommy_has_free,
                        chore_id=errand.id,
                        chore_idx=cid,
                        label=f"Deliver: {errand.title}",
                        detail=(
                            "FREE via Errand Express! Move this Errand straight to the Done Pile!"
                            if mommy_has_free
                            else "Move this Errand to the Done Pile (1 Action)!"
                        ),
                        bonus_tag=(
                            "FREE · Errand Express!"
                            if mommy_has_free
                            else ("Errand Express" if is_cluttered and active == HELPER_MOMMY else None)
                        ),
                    )
                )
            elif has_ap:
                disabled_hints.append(
                    DisabledActionHint(
                        label=f"Deliver: {errand.title}",
                        reason=(
                            "Cannot Deliver Errands in a Red Blocked room."
                            if is_blocked
                            else "Room is Cluttered — Tidy it first (or Mommy can Deliver in Cluttered rooms!)."
                        ),
                    )
                )

    # 4. Free Handoff (0 Actions — Anytime on Your Turn, Any Room!)
    if has_teammate_here:
        for mate in teammates_here:
            mate_id = SEAT_ORDER[mate]
            mate_name = HELPER_NAMES[mate]
            mate_carried = state.carried_errands[mate]
            # Give
            if carry_limit is None or len(mate_carried) < carry_limit:
                for cid in active_carried:
                    errand = CHORE_DECK[cid]
                    end_name = ZONE_SHORT_NAMES[CHORE_END_ZONE[cid]]
                    legal.append(
                        ActionCandidate(
                            id=f"GIVE_{errand.id}_TO_{mate_id}",
                            type="GIVE_ERRAND",
                            category="HANDOFF",
                            is_free=True,
                            chore_id=errand.id,
                            chore_idx=cid,
                            target_helper_id=mate_id,
                            target_helper_idx=mate,
                            label=f"Give “{errand.title}” → {mate_name}",
                            detail=f"Free Handoff (0 Actions, works in any room). Deliver to {end_name}.",
                            bonus_tag="FREE Handoff",
                        )
                    )
            # Take
            if carry_limit is None or len(active_carried) < carry_limit:
                for cid in mate_carried:
                    errand = CHORE_DECK[cid]
                    end_name = ZONE_SHORT_NAMES[CHORE_END_ZONE[cid]]
                    legal.append(
                        ActionCandidate(
                            id=f"TAKE_{errand.id}_FROM_{mate_id}",
                            type="TAKE_ERRAND",
                            category="HANDOFF",
                            is_free=True,
                            chore_id=errand.id,
                            chore_idx=cid,
                            target_helper_id=mate_id,
                            target_helper_idx=mate,
                            label=f"Take “{errand.title}” ← {mate_name}",
                            detail=f"Free Handoff (0 Actions, works in any room). Deliver to {end_name}.",
                            bonus_tag="FREE Handoff",
                        )
                    )

    # 5. Use Household Tool from Family Toolbox (1 Action — Any Room!)
    if has_ap:
        seen_kinds = 0
        any_cluttered = has_any_cluttered(state.rooms_mask)
        unflipped_clock = state.clock_remaining
        has_summonable = any(h != active and state.helper_pos[h] != slot for h in range(4))

        for tid in state.ready_tools:
            tool = TOOL_DECK[tid]
            kbit = 1 << tool.kind
            if seen_kinds & kbit:
                continue
            seen_kinds |= kbit

            if tool.kind == TOOL_ICE_COFFEE:
                if any_cluttered:
                    legal.append(
                        ActionCandidate(
                            id=f"USE_{tool.id}",
                            type="USE_ICE_COFFEE",
                            category="TOOL",
                            tool_id=tool.id,
                            tool_idx=tid,
                            label="Use: Ice Coffee Boost",
                            detail="Turn 1 or 2 Cluttered rooms anywhere back to Clear, then put in Event Discard.",
                        )
                    )
                else:
                    disabled_hints.append(
                        DisabledActionHint(
                            label="Use: Ice Coffee Boost",
                            reason="There are currently no Cluttered rooms on the board (does not fix Blocked).",
                        )
                    )
            elif tool.kind == TOOL_SNACK_SUMMONS:
                if has_summonable:
                    legal.append(
                        ActionCandidate(
                            id=f"USE_{tool.id}",
                            type="USE_SNACK_SUMMONS",
                            category="TOOL",
                            tool_id=tool.id,
                            tool_idx=tid,
                            label="Use: Strategic Snack Summons",
                            detail="Pull any teammate from anywhere straight into your room, then put in Event Discard.",
                        )
                    )
                else:
                    disabled_hints.append(
                        DisabledActionHint(
                            label="Use: Strategic Snack Summons",
                            reason="Every teammate is already in your room!",
                        )
                    )
            elif tool.kind == TOOL_EARLY_PREP:
                if len(state.clock_shields) < unflipped_clock:
                    legal.append(
                        ActionCandidate(
                            id=f"USE_{tool.id}",
                            type="USE_EARLY_PREP",
                            category="TOOL",
                            tool_id=tool.id,
                            tool_idx=tid,
                            label="Use: Cousin Aviel Drops By!",
                            detail="Place shield on the next unshielded Clock card (blocks 1 Clock flip, then boxed).",
                            bonus_tag="+1 Round Shield",
                        )
                    )
                else:
                    disabled_hints.append(
                        DisabledActionHint(
                            label="Use: Cousin Aviel Drops By!",
                            reason="Every remaining face-down Clock card is already shielded!",
                        )
                    )

    return ActionEvaluation(legal=legal, disabled_hints=disabled_hints)


# ---------------------------------------------------------------------------
# Internal Helpers for Refill, Win Check, Free-Action Check, Clock Flip
# ---------------------------------------------------------------------------


def _refill_chore_row_inplace(state: GameState) -> None:
    target = state.ruleset.chore_row_target
    cur_len = len(state.chore_row)
    if cur_len >= target or not state.chore_deck:
        return
    needed = min(target - cur_len, len(state.chore_deck))
    state.chore_row = state.chore_row + state.chore_deck[:needed]
    state.chore_deck = state.chore_deck[needed:]


def is_all_chores_done(state: GameState) -> bool:
    if state.chore_row or state.chore_deck:
        return False
    ce = state.carried_errands
    return not (ce[0] or ce[1] or ce[2] or ce[3])


def is_win_condition_met(state: GameState) -> bool:
    if not is_all_chores_done(state):
        return False
    clean_req = state.ruleset.clean_house_to_win
    if clean_req == "NONE":
        return True
    blocked = count_blocked_rooms(state.rooms_mask)
    if clean_req == "NO_BLOCKED":
        return blocked == 0
    if clean_req == "MAX_1_BLOCKED":
        return blocked <= 1
    return True


def _has_any_free_action_fast(state: GameState) -> bool:
    """Fast O(1) check matching `getActionEvaluation(s).legal.some(a => a.isFree)`."""
    active = state.active_helper
    slot = state.helper_pos[active]
    rs = state.ruleset
    carry_limit = rs.errand_carry_limit
    active_carried = state.carried_errands[active]

    # Check Free Handoff (same room as teammate, someone carries an Errand, receiver under carry_limit)
    for h in range(4):
        if h != active and state.helper_pos[h] == slot:
            mate_carried = state.carried_errands[h]
            if active_carried and (carry_limit is None or len(mate_carried) < carry_limit):
                return True
            if mate_carried and (carry_limit is None or len(active_carried) < carry_limit):
                return True

    # Check Mommy's unused Free Errand
    if active == HELPER_MOMMY and not state.mommy_free_errand_used:
        room_st = get_room_state(state.rooms_mask, slot)
        if room_st != ROOM_BLOCKED:
            room_zone = state.layout.room_zones[slot]
            zone_locked = rs.zone_blocked_lockout and bool(
                state.rooms_mask & state.layout.zone_blocked_masks[room_zone]
            )
            if not zone_locked:
                if carry_limit is None or len(active_carried) < carry_limit:
                    for cid in state.chore_row:
                        if CHORE_IS_ERRAND[cid] and CHORE_START_ZONE[cid] == room_zone:
                            return True
                for cid in active_carried:
                    if CHORE_END_ZONE[cid] == room_zone:
                        return True

    return False


def _finalize_action_step_inplace(state: GameState, action_note: str) -> GameState:
    if state.ruleset.refill_timing == "IMMEDIATE":
        _refill_chore_row_inplace(state)

    if is_win_condition_met(state):
        _append_log(
            state,
            "END",
            f"ALL MISSIONS COMPLETE! {HELPER_NAMES[state.active_helper]} finished the final Mission — Shabbat Shalom!",
            SEAT_ORDER[state.active_helper],
        )
        state.phase = "WON"
        state.pending_substep = None
        state.last_action_note = action_note
        return state

    state.phase = "TURN"
    state.pending_substep = None
    state.last_action_note = action_note

    if state.actions_remaining > 0:
        return state

    if _has_any_free_action_fast(state):
        return state

    if state.ruleset.refill_timing == "END_OF_TURN":
        _refill_chore_row_inplace(state)
    state.phase = "EVENT_READY"
    return state


def _trigger_clock_flip_inplace(
    state: GameState,
    *,
    reason_prefix: str,
    loss_reason_on_shabbat: str,
    shield_text: str,
    flip_text: str,
    shabbat_text: str,
) -> tuple[bool, EventEffectNote | None]:
    """Trigger 1 Clock flip (or consume 1 Cousin Aviel shield).

    Returns (lost_now, note). Mutates cloned `state` in place.
    """
    if state.clock_shields:
        spent = state.clock_shields[0]
        state.clock_shields = state.clock_shields[1:]
        state.boxed_tools = state.boxed_tools + (spent,)
        return False, EventEffectNote(kind="CLOCK_SHIELDED", text=shield_text)

    if state.clock_flipped_count < len(state.clock_row):
        flipped_card_idx = state.clock_row[state.clock_flipped_count]
        state.clock_flipped_count += 1
        if CLOCK_DECK[flipped_card_idx].is_shabbat_begins:
            _append_log(
                state,
                "END",
                f"{reason_prefix}: Shabbat Begins! flipped — Shabbat has begun before the house is ready.",
                SEAT_ORDER[state.active_helper],
            )
            state.phase = "LOST"
            state.loss_reason = loss_reason_on_shabbat
            return True, EventEffectNote(kind="CLOCK_FLIP", text=shabbat_text)
        return False, EventEffectNote(kind="CLOCK_FLIP", text=flip_text)

    return False, None


# ---------------------------------------------------------------------------
# Action & Move Reducers (Full 72-Card GameState)
# ---------------------------------------------------------------------------


def apply_move(state: GameState, target_slot: int) -> GameState:
    if state.phase != "TURN" or state.actions_remaining <= 0:
        return state
    active = state.active_helper
    start_slot = state.helper_pos[active]
    if target_slot == start_slot or not (0 <= target_slot <= 8):
        return state
    if state.ruleset.blocked_stops_movement and get_room_state(state.rooms_mask, start_slot) == ROOM_BLOCKED:
        return state
    is_ortho = bool(ORTHO_NEIGHBOR_MASKS[start_slot] & (1 << target_slot))
    if active != HELPER_MEKIMI and not is_ortho:
        return state

    ns = state._copy()
    hp = list(ns.helper_pos)
    hp[active] = target_slot
    ns.helper_pos = (hp[0], hp[1], hp[2], hp[3])
    ns.actions_remaining -= 1

    rname = ROOM_DECK[ns.layout.room_ids[target_slot]].name
    hname = HELPER_NAMES[active]
    note = (
        f"{hname} walked to {rname}."
        if is_ortho
        else f"{hname} Turbo Crawled to {rname}!"
    )
    _append_log(ns, "MOVE", note, SEAT_ORDER[active])
    return _finalize_action_step_inplace(ns, note)


def apply_end_turn_actions(state: GameState) -> GameState:
    if state.phase != "TURN":
        return state
    ns = state._copy()
    active = ns.active_helper
    hname = HELPER_NAMES[active]
    note = (
        f"{hname} ended actions early ({ns.actions_remaining} unused) — ready to flip Event."
        if ns.actions_remaining > 0
        else f"{hname} finished turn actions — ready to flip Event."
    )
    _append_log(ns, "ACTION", note, SEAT_ORDER[active])
    if ns.ruleset.refill_timing == "END_OF_TURN":
        _refill_chore_row_inplace(ns)
    ns.actions_remaining = 0
    ns.phase = "EVENT_READY"
    ns.last_action_note = note
    return ns


def apply_action(state: GameState, action_id: str) -> GameState:
    """Execute any legal non-Move action by exact TS action_id."""
    if state.phase != "TURN":
        return state
    ev = get_action_evaluation(state)
    candidate: ActionCandidate | None = None
    for a in ev.legal:
        if a.id == action_id:
            candidate = a
            break
    if candidate is None:
        return state

    active = state.active_helper
    slot = state.helper_pos[active]
    hname = HELPER_NAMES[active]
    hid = SEAT_ORDER[active]
    room_card = ROOM_DECK[state.layout.room_ids[slot]]

    if candidate.type == "TIDY_CLUTTERED":
        ns = state._copy()
        ns.rooms_mask = set_room_state(ns.rooms_mask, slot, ROOM_CLEAR)
        ns.actions_remaining -= 1
        note = f"{hname} tidied {room_card.name} → Clear!"
        _append_log(ns, "ACTION", note, hid)
        return _finalize_action_step_inplace(ns, note)

    if candidate.type == "TIDY_BLOCKED":
        ns = state._copy()
        ns.rooms_mask = set_room_state(ns.rooms_mask, slot, ROOM_CLEAR)
        ns.actions_remaining -= 1
        note = f"{hname} unblocked {room_card.name} → Clear!"
        _append_log(ns, "ACTION", note, hid)
        return _finalize_action_step_inplace(ns, note)

    if candidate.type == "TEAM_CHORE":
        cid = candidate.chore_idx
        if cid is None or cid not in state.chore_row:
            return state
        ns = state._copy()
        ns.chore_row = tuple(c for c in ns.chore_row if c != cid)
        if ns.priority_chore_id == cid:
            ns.priority_chore_id = None
        ns.done_chores = ns.done_chores + (cid,)
        ns.done_mask |= 1 << cid
        ns.actions_remaining -= 1
        note = f"{hname} & teammate finished Team Chore “{CHORE_DECK[cid].title}”!"
        _append_log(ns, "ACTION", note, hid)
        return _finalize_action_step_inplace(ns, note)

    if candidate.type == "PICK_UP_ERRAND":
        cid = candidate.chore_idx
        if cid is None or cid not in state.chore_row:
            return state
        is_free = candidate.is_free
        ns = state._copy()
        ns.chore_row = tuple(c for c in ns.chore_row if c != cid)
        if ns.priority_chore_id == cid:
            ns.priority_chore_id = None
        ce = list(ns.carried_errands)
        ce[active] = ce[active] + (cid,)
        ns.carried_errands = (ce[0], ce[1], ce[2], ce[3])
        if is_free:
            ns.mommy_free_errand_used = True
        else:
            ns.actions_remaining -= 1
        note = (
            f"{hname} picked up Errand “{CHORE_DECK[cid].title}” for FREE (Errand Express)!"
            if is_free
            else f"{hname} picked up Errand “{CHORE_DECK[cid].title}”."
        )
        _append_log(ns, "ACTION", note, hid)
        return _finalize_action_step_inplace(ns, note)

    if candidate.type == "DELIVER_ERRAND":
        cid = candidate.chore_idx
        if cid is None or cid not in state.carried_errands[active]:
            return state
        is_free = candidate.is_free
        ns = state._copy()
        ce = list(ns.carried_errands)
        ce[active] = tuple(c for c in ce[active] if c != cid)
        ns.carried_errands = (ce[0], ce[1], ce[2], ce[3])
        ns.done_chores = ns.done_chores + (cid,)
        ns.done_mask |= 1 << cid
        if is_free:
            ns.mommy_free_errand_used = True
        else:
            ns.actions_remaining -= 1
        note = (
            f"{hname} delivered Errand “{CHORE_DECK[cid].title}” for FREE (Errand Express)!"
            if is_free
            else f"{hname} delivered Errand “{CHORE_DECK[cid].title}”!"
        )
        _append_log(ns, "ACTION", note, hid)
        return _finalize_action_step_inplace(ns, note)

    if candidate.type == "GIVE_ERRAND":
        cid = candidate.chore_idx
        target = candidate.target_helper_idx
        if cid is None or target is None or cid not in state.carried_errands[active]:
            return state
        ns = state._copy()
        ce = list(ns.carried_errands)
        ce[active] = tuple(c for c in ce[active] if c != cid)
        ce[target] = ce[target] + (cid,)
        ns.carried_errands = (ce[0], ce[1], ce[2], ce[3])
        note = f"Free Handoff: {hname} gave “{CHORE_DECK[cid].title}” to {HELPER_NAMES[target]}."
        _append_log(ns, "ACTION", note, hid)
        return _finalize_action_step_inplace(ns, note)

    if candidate.type == "TAKE_ERRAND":
        cid = candidate.chore_idx
        target = candidate.target_helper_idx
        if cid is None or target is None or cid not in state.carried_errands[target]:
            return state
        ns = state._copy()
        ce = list(ns.carried_errands)
        ce[target] = tuple(c for c in ce[target] if c != cid)
        ce[active] = ce[active] + (cid,)
        ns.carried_errands = (ce[0], ce[1], ce[2], ce[3])
        note = f"Free Handoff: {hname} took “{CHORE_DECK[cid].title}” from {HELPER_NAMES[target]}."
        _append_log(ns, "ACTION", note, hid)
        return _finalize_action_step_inplace(ns, note)

    if candidate.type == "USE_ICE_COFFEE":
        tid = candidate.tool_idx
        if tid is None or candidate.tool_id is None:
            return state
        eligible = tuple(s for s in range(9) if get_room_state(state.rooms_mask, s) == ROOM_CLUTTERED)
        if not eligible:
            return state
        ns = state._copy()
        ns.phase = "SUBSTEP"
        ns.pending_substep = PendingSubstep(
            kind="ICE_COFFEE_PICK",
            tool_id=candidate.tool_id,
            tool_idx=tid,
            selected_slots=(),
            eligible_slots=eligible,
        )
        ns.last_action_note = "Ice Coffee Boost: Click 1 or 2 Cluttered rooms to Clear!"
        return ns

    if candidate.type == "USE_SNACK_SUMMONS":
        tid = candidate.tool_idx
        if tid is None or candidate.tool_id is None:
            return state
        eligible_h = tuple(h for h in range(4) if h != active and state.helper_pos[h] != slot)
        if not eligible_h:
            return state
        ns = state._copy()
        ns.phase = "SUBSTEP"
        ns.pending_substep = PendingSubstep(
            kind="SNACK_SUMMONS_PICK",
            tool_id=candidate.tool_id,
            tool_idx=tid,
            eligible_helpers=eligible_h,
        )
        ns.last_action_note = f"Strategic Snack Summons: Choose a teammate to summon into {room_card.name}!"
        return ns

    if candidate.type == "USE_EARLY_PREP":
        tid = candidate.tool_idx
        if tid is None or tid not in state.ready_tools:
            return state
        ns = state._copy()
        ns.ready_tools = tuple(t for t in ns.ready_tools if t != tid)
        ic, ss, av = ns.ready_tool_counts
        ns.ready_tool_counts = (ic, ss, av - 1)
        ns.clock_shields = ns.clock_shields + (tid,)
        ns.actions_remaining -= 1
        note = f"{hname} played Cousin Aviel Drops By! — Clock flip shielded!"
        _append_log(ns, "ACTION", note, hid)
        return _finalize_action_step_inplace(ns, note)

    return state


def apply_substep_choice(state: GameState, payload: dict[str, Any]) -> GameState:
    """Exact match of src/engine/reducer.ts applySubstepChoice."""
    if state.phase != "SUBSTEP" or state.pending_substep is None:
        return state
    sub = state.pending_substep
    ptype = payload.get("type")
    active = state.active_helper
    hname = HELPER_NAMES[active]
    hid = SEAT_ORDER[active]

    if ptype == "CANCEL_SUBSTEP":
        ns = state._copy()
        ns.phase = "TURN"
        ns.pending_substep = None
        ns.last_action_note = None
        return ns

    if sub.kind == "ICE_COFFEE_PICK":
        if ptype == "TOGGLE_ICE_COFFEE_SLOT":
            slot_idx = int(payload["slotIndex" if "slotIndex" in payload else "slot_index"])
            if slot_idx not in sub.eligible_slots:
                return state
            if slot_idx in sub.selected_slots:
                next_sel = tuple(s for s in sub.selected_slots if s != slot_idx)
            elif len(sub.selected_slots) < 2:
                next_sel = sub.selected_slots + (slot_idx,)
            else:
                next_sel = (sub.selected_slots[1], slot_idx)
            ns = state._copy()
            ns.pending_substep = PendingSubstep(
                kind=sub.kind,
                tool_id=sub.tool_id,
                tool_idx=sub.tool_idx,
                selected_slots=next_sel,
                eligible_slots=sub.eligible_slots,
            )
            return ns

        if ptype == "CONFIRM_ICE_COFFEE":
            if not sub.selected_slots or sub.tool_idx not in state.ready_tools:
                return state
            ns = state._copy()
            mask = ns.rooms_mask
            cleared_names: list[str] = []
            for s in sub.selected_slots:
                mask = set_room_state(mask, s, ROOM_CLEAR)
                cleared_names.append(ROOM_DECK[ns.layout.room_ids[s]].name)
            ns.rooms_mask = mask
            ns.ready_tools = tuple(t for t in ns.ready_tools if t != sub.tool_idx)
            ic, ss, av = ns.ready_tool_counts
            ns.ready_tool_counts = (ic - 1, ss, av)
            ns.event_discard = ns.event_discard + (sub.tool_idx,)
            ns.actions_remaining -= 1
            note = f"{hname} used Ice Coffee Boost → cleared {' & '.join(cleared_names)}!"
            _append_log(ns, "ACTION", note, hid)
            return _finalize_action_step_inplace(ns, note)

    if sub.kind == "SNACK_SUMMONS_PICK" and ptype == "PICK_SNACK_HELPER":
        raw_h = payload["helperId" if "helperId" in payload else "helper_id"]
        target_h = HELPER_ID_TO_IDX[raw_h] if isinstance(raw_h, str) else int(raw_h)
        if target_h not in sub.eligible_helpers or sub.tool_idx not in state.ready_tools:
            return state
        ns = state._copy()
        target_slot = ns.helper_pos[active]
        hp = list(ns.helper_pos)
        hp[target_h] = target_slot
        ns.helper_pos = (hp[0], hp[1], hp[2], hp[3])
        ns.ready_tools = tuple(t for t in ns.ready_tools if t != sub.tool_idx)
        ic, ss, av = ns.ready_tool_counts
        ns.ready_tool_counts = (ic, ss - 1, av)
        ns.event_discard = ns.event_discard + (sub.tool_idx,)
        ns.actions_remaining -= 1
        rname = ROOM_DECK[ns.layout.room_ids[target_slot]].name
        note = f"{hname} used Strategic Snack Summons → {HELPER_NAMES[target_h]} joined {rname}!"
        _append_log(ns, "ACTION", note, hid)
        return _finalize_action_step_inplace(ns, note)

    return state


def apply_ice_coffee(
    state: GameState,
    slots: Sequence[int],
    tool_id: str | None = None,
) -> GameState:
    """Atomic convenience wrapper for Ice Coffee Boost (1-2 Cluttered slots)."""
    if state.phase != "TURN" or state.actions_remaining <= 0:
        return state
    unique_slots = tuple(dict.fromkeys(int(s) for s in slots))
    if not (1 <= len(unique_slots) <= 2):
        return state
    for s in unique_slots:
        if not (0 <= s <= 8) or get_room_state(state.rooms_mask, s) != ROOM_CLUTTERED:
            return state
    # Pick matching tool (first ICE_COFFEE in ready_tools if tool_id not specified)
    chosen_tid: int | None = None
    for tid in state.ready_tools:
        if TOOL_KIND_BY_IDX[tid] == TOOL_ICE_COFFEE:
            if tool_id is None or TOOL_DECK[tid].id == tool_id:
                chosen_tid = tid
                break
    if chosen_tid is None:
        return state
    s = apply_action(state, f"USE_{TOOL_DECK[chosen_tid].id}")
    if s.phase != "SUBSTEP":
        return state
    for sl in unique_slots:
        s = apply_substep_choice(s, {"type": "TOGGLE_ICE_COFFEE_SLOT", "slotIndex": sl})
    return apply_substep_choice(s, {"type": "CONFIRM_ICE_COFFEE"})


def apply_snack_summons(
    state: GameState,
    target_helper: int | str,
    tool_id: str | None = None,
) -> GameState:
    """Atomic convenience wrapper for Strategic Snack Summons."""
    if state.phase != "TURN" or state.actions_remaining <= 0:
        return state
    target_h = HELPER_ID_TO_IDX[target_helper] if isinstance(target_helper, str) else int(target_helper)
    if target_h == state.active_helper or state.helper_pos[target_h] == state.helper_pos[state.active_helper]:
        return state
    chosen_tid: int | None = None
    for tid in state.ready_tools:
        if TOOL_KIND_BY_IDX[tid] == TOOL_SNACK_SUMMONS:
            if tool_id is None or TOOL_DECK[tid].id == tool_id:
                chosen_tid = tid
                break
    if chosen_tid is None:
        return state
    s = apply_action(state, f"USE_{TOOL_DECK[chosen_tid].id}")
    if s.phase != "SUBSTEP":
        return state
    return apply_substep_choice(s, {"type": "PICK_SNACK_HELPER", "helperId": SEAT_ORDER[target_h]})


# ---------------------------------------------------------------------------
# Event Flip & End-of-Round Resolution (Exact TS Parity + All House Rules)
# ---------------------------------------------------------------------------


def get_turn_event_draw_count(state: GameState) -> int:
    """How many Event cards are drawn during Step 2 of the current Helper's turn."""
    rs = state.ruleset
    crunch = (
        rs.event_draw_on_clock_remaining is not None
        and state.clock_remaining <= rs.event_draw_on_clock_remaining
    )
    mekimi_extra = rs.extra_event_on_mekimi_turn and state.active_helper == HELPER_MEKIMI
    return 2 if (crunch or mekimi_extra) else 1


def _resolve_zone_slowdown_inplace(
    state: GameState,
    zone: int,
    notes: list[EventEffectNote],
    highlighted: list[int],
    overflow_depth: int,
) -> tuple[bool, bool]:
    """Resolve 1 Slow-Down hit on `zone`.

    Returns (lost_now, trigger_overflow_extra_event).
    Mutates cloned `state` in place.
    """
    rs = state.ruleset
    target_slot = pick_cluttered_first_in_slots(state.rooms_mask, state.layout.zone_slots[zone])

    if target_slot is not None:
        new_mask, kind = _apply_room_hit_mask(
            state.rooms_mask, state.helper_pos[HELPER_ABBA], target_slot
        )
        state.rooms_mask = new_mask
        rname = ROOM_DECK[state.layout.room_ids[target_slot]].name
        if target_slot not in highlighted:
            highlighted.append(target_slot)
        if kind == "CLUTTERED":
            notes.append(
                EventEffectNote(
                    kind="CLUTTERED",
                    slot_index=target_slot,
                    room_name=rname,
                    text=f"{rname} turned sideways (Cluttered)!",
                )
            )
            return False, False
        if kind == "BARRIER":
            notes.append(
                EventEffectNote(
                    kind="BARRIER",
                    slot_index=target_slot,
                    room_name=rname,
                    text=f"Abba’s Clutter Guard protected {rname} — flip to Blocked canceled!",
                )
            )
            return False, False
        # kind == "BLOCKED"
        notes.append(
            EventEffectNote(
                kind="BLOCKED",
                slot_index=target_slot,
                room_name=rname,
                text=f"{rname} flipped RED BLOCKED!",
            )
        )
        if (
            rs.max_blocked_meltdown is not None
            and count_blocked_rooms(state.rooms_mask) >= rs.max_blocked_meltdown
        ):
            blocked_n = count_blocked_rooms(state.rooms_mask)
            reason = (
                f"Balagan Meltdown! {blocked_n} rooms are simultaneously Red Blocked "
                f"(limit: {rs.max_blocked_meltdown})."
            )
            _append_log(state, "END", reason, SEAT_ORDER[state.active_helper])
            state.phase = "LOST"
            state.loss_reason = reason
            return True, False
        return False, False

    # All rooms in `zone` are already Blocked -> Zone Overflow Rule!
    ov = rs.zone_overflow_rule
    zname = ZONE_SHORT_NAMES[zone]
    if ov == "NONE":
        notes.append(
            EventEffectNote(
                kind="ALL_BLOCKED",
                text=f"All {zname} rooms are already Blocked — nothing happens!",
            )
        )
        return False, False

    if ov == "CLOCK_FLIP":
        lost, note = _trigger_clock_flip_inplace(
            state,
            reason_prefix=f"Zone Overflow ({zname})",
            loss_reason_on_shabbat=f"Zone Overflow ({zname}) flipped Shabbat Begins!",
            shield_text=f"Zone Overflow ({zname}) — Cousin Aviel blocked the Clock flip and returned to the box!",
            flip_text=f"Zone Overflow ({zname}) flipped Friday Afternoon early! (Keep playing the current round.)",
            shabbat_text=f"Zone Overflow ({zname}) flipped Shabbat Begins! — stop right away!",
        )
        if note is not None:
            notes.append(note)
        return lost, False

    if ov == "NEXT_CLEAR_SCAN":
        fallback_slot = pick_cluttered_first_in_slots(state.rooms_mask, ALL_BOARD_SLOTS)
        if fallback_slot is None:
            notes.append(
                EventEffectNote(
                    kind="ALL_BLOCKED",
                    text=f"Zone Overflow ({zname}): all 9 rooms on the board are already Blocked!",
                )
            )
            return False, False
        new_mask, kind = _apply_room_hit_mask(
            state.rooms_mask, state.helper_pos[HELPER_ABBA], fallback_slot
        )
        state.rooms_mask = new_mask
        rname = ROOM_DECK[state.layout.room_ids[fallback_slot]].name
        if fallback_slot not in highlighted:
            highlighted.append(fallback_slot)
        if kind == "CLUTTERED":
            notes.append(
                EventEffectNote(
                    kind="CLUTTERED",
                    slot_index=fallback_slot,
                    room_name=rname,
                    text=f"Zone Overflow ({zname}) → {rname} turned sideways (Cluttered)!",
                )
            )
            return False, False
        if kind == "BARRIER":
            notes.append(
                EventEffectNote(
                    kind="BARRIER",
                    slot_index=fallback_slot,
                    room_name=rname,
                    text=f"Zone Overflow ({zname}) → Abba’s Clutter Guard protected {rname}!",
                )
            )
            return False, False
        notes.append(
            EventEffectNote(
                kind="BLOCKED",
                slot_index=fallback_slot,
                room_name=rname,
                text=f"Zone Overflow ({zname}) → {rname} flipped RED BLOCKED!",
            )
        )
        if (
            rs.max_blocked_meltdown is not None
            and count_blocked_rooms(state.rooms_mask) >= rs.max_blocked_meltdown
        ):
            blocked_n = count_blocked_rooms(state.rooms_mask)
            reason = (
                f"Balagan Meltdown! {blocked_n} rooms are simultaneously Red Blocked "
                f"(limit: {rs.max_blocked_meltdown})."
            )
            _append_log(state, "END", reason, SEAT_ORDER[state.active_helper])
            state.phase = "LOST"
            state.loss_reason = reason
            return True, False
        return False, False

    if ov == "EXTRA_EVENT":
        if all_rooms_blocked(state.rooms_mask):
            reason = f"Total Balagan! All 9 rooms are Blocked during Zone Overflow ({zname})."
            _append_log(state, "END", reason, SEAT_ORDER[state.active_helper])
            state.phase = "LOST"
            state.loss_reason = reason
            notes.append(EventEffectNote(kind="ALL_BLOCKED", text=reason))
            return True, False
        if overflow_depth < MAX_OVERFLOW_DEPTH:
            notes.append(
                EventEffectNote(
                    kind="ALL_BLOCKED",
                    text=f"Zone Overflow ({zname}) — drawing 1 extra Event card!",
                )
            )
            return False, True
        notes.append(
            EventEffectNote(
                kind="ALL_BLOCKED",
                text=f"Zone Overflow ({zname}) — overflow chain cap reached (no further draw).",
            )
        )
        return False, False

    return False, False


def _draw_and_resolve_one_event_inplace(
    state: GameState,
    notes: list[EventEffectNote],
    highlighted: list[int],
    drawn_cards: list[int],
    overflow_depth: int,
    allow_reshuffle_bonus: bool,
) -> tuple[bool, bool, bool, bool]:
    """Draw & resolve 1 Event card on cloned `state`.

    Returns (lost_now, reshuffled_discard, trigger_overflow_extra, trigger_reshuffle_bonus).
    """
    rs = state.ruleset
    hid = SEAT_ORDER[state.active_helper]
    reshuffled = False
    trigger_reshuffle_bonus = False

    # Empty Event Deck -> reshuffle Event Discard
    if not state.event_deck:
        if state.event_discard:
            rng = reshuffle_rng(state.seed, state.total_turns, state.round_num)
            state.event_deck = tuple(shuffle_with_rng(state.event_discard, rng))
            state.event_discard = ()
            state.reshuffle_count += 1
            reshuffled = True
            if rs.telegraphed_next_event and state.event_deck and state.event_deck[0] < 10:
                state.ever_revealed_tool_mask |= 1 << state.event_deck[0]
            if rs.reshuffle_penalty == "CLOCK_FLIP":
                lost, cnote = _trigger_clock_flip_inplace(
                    state,
                    reason_prefix="Event Deck Reshuffle",
                    loss_reason_on_shabbat="Event Deck Reshuffle flipped Shabbat Begins!",
                    shield_text="Reshuffle Penalty — Cousin Aviel blocked the Clock flip and returned to the box!",
                    flip_text="Reshuffle Penalty flipped Friday Afternoon early! (Keep playing the current round.)",
                    shabbat_text="Reshuffle Penalty flipped Shabbat Begins! — stop right away!",
                )
                if cnote is not None:
                    notes.append(cnote)
                if lost:
                    return True, reshuffled, False, False
            elif rs.reshuffle_penalty == "BONUS_SLOWDOWN" and allow_reshuffle_bonus:
                trigger_reshuffle_bonus = True
        else:
            _append_log(
                state,
                "EVENT",
                "Event Deck and Event Discard are both empty — Event flip skipped.",
                hid,
            )
            notes.append(
                EventEffectNote(
                    kind="DECK_EMPTY",
                    text="Both Event Deck and Event Discard are empty — no Event flipped!",
                )
            )
            return False, False, False, False

    drawn = state.event_deck[0]
    state.event_deck = state.event_deck[1:]
    drawn_cards.append(drawn)

    # Reveal tracking (drawn Tool + newly exposed top card if telegraphed)
    if drawn < 10:
        state.ever_revealed_tool_mask |= 1 << drawn
    if rs.telegraphed_next_event and state.event_deck and state.event_deck[0] < 10:
        state.ever_revealed_tool_mask |= 1 << state.event_deck[0]

    # Case A: Tool
    if drawn < 10:
        tool = TOOL_DECK[drawn]
        if rs.toolbox_cap is not None and len(state.ready_tools) >= rs.toolbox_cap:
            state.event_discard = state.event_discard + (drawn,)
            notes.append(
                EventEffectNote(
                    kind="TOOL_READY",
                    text=f"Toolbox full (cap {rs.toolbox_cap}) — {tool.title} discarded to Event Discard.",
                )
            )
            _append_log(
                state,
                "EVENT",
                f"Event flipped Tool: {tool.title} → Toolbox full, sent to Event Discard.",
                hid,
            )
        else:
            state.ready_tools = state.ready_tools + (drawn,)
            ic, ss, av = state.ready_tool_counts
            if tool.kind == TOOL_ICE_COFFEE:
                state.ready_tool_counts = (ic + 1, ss, av)
            elif tool.kind == TOOL_SNACK_SUMMONS:
                state.ready_tool_counts = (ic, ss + 1, av)
            else:
                state.ready_tool_counts = (ic, ss, av + 1)
            notes.append(
                EventEffectNote(
                    kind="TOOL_READY",
                    text=f"Good news! {tool.title} added to the Family Toolbox.",
                )
            )
            _append_log(
                state,
                "EVENT",
                f"Event flipped Tool: {tool.title} → added to Family Toolbox.",
                hid,
            )
        return False, reshuffled, False, trigger_reshuffle_bonus

    # Case B: Slow-Down
    slow_idx = drawn - 10
    slow = SLOW_DOWN_DECK[slow_idx]

    if slow.kind == SLOW_SINGLE_ZONE and slow.zone is not None:
        # Place in Event Discard first so 72-card conservation holds even if meltdown/overflow loses
        state.event_discard = state.event_discard + (drawn,)
        start_note_idx = len(notes)
        lost, trig_extra = _resolve_zone_slowdown_inplace(
            state, slow.zone, notes, highlighted, overflow_depth
        )
        if not lost:
            summary_txt = " ".join(n.text for n in notes[start_note_idx:])
            _append_log(state, "EVENT", f"Slow-Down “{slow.title}”: {summary_txt}", hid)
        return lost, reshuffled, trig_extra, trigger_reshuffle_bonus

    if slow.kind == SLOW_DOUBLE_TROUBLE and slow.zones is not None:
        state.event_discard = state.event_discard + (drawn,)
        start_note_idx = len(notes)
        trig_extra_any = False
        for z in slow.zones:
            lost, trig_extra = _resolve_zone_slowdown_inplace(
                state, z, notes, highlighted, overflow_depth
            )
            if trig_extra:
                trig_extra_any = True
            if lost:
                return True, reshuffled, False, False
        summary_txt = " ".join(n.text for n in notes[start_note_idx:])
        _append_log(state, "EVENT", f"Double Trouble “{slow.title}”: {summary_txt}", hid)
        return False, reshuffled, trig_extra_any, trigger_reshuffle_bonus

    if slow.kind == SLOW_TIME_FLIES:
        # Always box Time Flies first (matches events.ts:210)
        state.boxed_slow_downs = state.boxed_slow_downs + (slow_idx,)
        start_note_idx = len(notes)

        # 1) Clock flip (or Aviel shield)
        lost, cnote = _trigger_clock_flip_inplace(
            state,
            reason_prefix="Time Flies",
            loss_reason_on_shabbat="“Wait—Shabbat Is at WHAT Time?!” flipped Shabbat Begins!",
            shield_text="Cousin Aviel Drops By! blocked the Time Flies Clock flip and returned to the box!",
            flip_text="Friday Afternoon flipped early! (Keep playing the current round.)",
            shabbat_text="Shabbat Begins! flipped from Time Flies — stop right away!",
        )
        if cnote is not None:
            notes.append(cnote)
        if lost:
            return True, reshuffled, False, False

        # 2) Kitchen Slow-Down
        lost_k, trig_extra = _resolve_zone_slowdown_inplace(
            state, ZONE_KITCHEN, notes, highlighted, overflow_depth
        )
        if not lost_k:
            summary_txt = " ".join(n.text for n in notes[start_note_idx:])
            _append_log(
                state,
                "EVENT",
                f"Time Flies “{slow.title}” (returned to box): {summary_txt}",
                hid,
            )
        return lost_k, reshuffled, trig_extra, trigger_reshuffle_bonus

    return False, reshuffled, False, trigger_reshuffle_bonus


def resolve_event_flip(state: GameState) -> GameState:
    """Step 2: Flip Event card(s) and resolve effects (100% TS parity on v3_official)."""
    if state.phase != "EVENT_READY":
        return state

    ns = state._copy()
    draws_remaining = get_turn_event_draw_count(ns)
    notes: list[EventEffectNote] = []
    highlighted: list[int] = []
    drawn_cards: list[int] = []
    any_reshuffled = False
    reshuffle_bonus_used = False

    while draws_remaining > 0:
        draws_remaining -= 1
        lost, reshuf, trig_ov_extra, trig_reshuf_bonus = _draw_and_resolve_one_event_inplace(
            ns,
            notes,
            highlighted,
            drawn_cards,
            overflow_depth=0,
            allow_reshuffle_bonus=not reshuffle_bonus_used,
        )
        if reshuf:
            any_reshuffled = True
        if lost:
            ns.last_event = EventResolutionSummary(
                drawn_card=drawn_cards[-1] if drawn_cards else None,
                reshuffled_discard=any_reshuffled,
                notes=tuple(notes),
                highlighted_slots=tuple(highlighted),
                drawn_cards=tuple(drawn_cards),
            )
            return ns
        if trig_reshuf_bonus:
            reshuffle_bonus_used = True
            draws_remaining += 1
        if trig_ov_extra:
            # Capped at MAX_OVERFLOW_DEPTH = 1
            lost2, reshuf2, _, trig_rb2 = _draw_and_resolve_one_event_inplace(
                ns,
                notes,
                highlighted,
                drawn_cards,
                overflow_depth=MAX_OVERFLOW_DEPTH,
                allow_reshuffle_bonus=not reshuffle_bonus_used,
            )
            if reshuf2:
                any_reshuffled = True
            if lost2:
                ns.last_event = EventResolutionSummary(
                    drawn_card=drawn_cards[-1] if drawn_cards else None,
                    reshuffled_discard=any_reshuffled,
                    notes=tuple(notes),
                    highlighted_slots=tuple(highlighted),
                    drawn_cards=tuple(drawn_cards),
                )
                return ns
            if trig_rb2:
                reshuffle_bonus_used = True
                draws_remaining += 1

    ns.phase = "EVENT_RESOLVED"
    ns.last_event = EventResolutionSummary(
        drawn_card=drawn_cards[-1] if drawn_cards else None,
        reshuffled_discard=any_reshuffled,
        notes=tuple(notes),
        highlighted_slots=tuple(highlighted),
        drawn_cards=tuple(drawn_cards),
    )
    return ns


def advance_after_event(state: GameState) -> GameState:
    """Advance clockwise (Abba -> Nael -> Mommy -> Mekimi) and resolve End-of-Round."""
    if state.phase != "EVENT_RESOLVED":
        return state

    ns = state._copy()
    ns.last_action_note = None

    if ns.turn_in_round < 4:
        ns.active_helper = ns.turn_in_round  # 1->NAEL(1), 2->MOMMY(2), 3->MEKIMI(3)
        ns.turn_in_round += 1
        ns.total_turns += 1
        ns.actions_remaining = 2
        ns.mommy_free_errand_used = False
        ns.phase = "TURN"
        ns.last_event = None
        return ns

    # End of Round (after Mekimi's turn)
    rs = ns.ruleset
    clock_notes: list[str] = []

    # 1) Normal End-of-Round Clock flip (or Cousin Aviel shield)
    if ns.clock_shields:
        shield = ns.clock_shields[0]
        ns.clock_shields = ns.clock_shields[1:]
        ns.boxed_tools = ns.boxed_tools + (shield,)
        clock_notes.append("Cousin Aviel blocked the Clock flip!")
        _append_log(
            ns,
            "ROUND",
            f"End of Round {ns.round_num}: Cousin Aviel Drops By! blocked the Clock flip and returned to the box!",
        )
    elif ns.clock_flipped_count < len(ns.clock_row):
        flipped_idx = ns.clock_row[ns.clock_flipped_count]
        ns.clock_flipped_count += 1
        if CLOCK_DECK[flipped_idx].is_shabbat_begins:
            _append_log(
                ns,
                "END",
                f"End of Round {ns.round_num}: Shabbat Begins! flipped — candles are lit before all Missions finished.",
            )
            ns.phase = "LOST"
            ns.loss_reason = f"Shabbat Begins! flipped at the end of Round {ns.round_num}."
            ns.last_event = None
            return ns
        remaining_safe = ns.clock_remaining - 1
        clock_notes.append(
            "Clock flipped (FINAL ROUND!)"
            if remaining_safe <= 0
            else f"Clock flipped ({remaining_safe} safe flip{'s' if remaining_safe != 1 else ''} left)"
        )
        _append_log(
            ns,
            "ROUND",
            f"End of Round {ns.round_num}: Friday Afternoon flipped on the Shabbat Clock.",
        )

    # 2) End-of-Round Blocked Tax Threshold
    if (
        rs.end_of_round_blocked_tax_threshold is not None
        and count_blocked_rooms(ns.rooms_mask) >= rs.end_of_round_blocked_tax_threshold
    ):
        blocked_n = count_blocked_rooms(ns.rooms_mask)
        lost, note = _trigger_clock_flip_inplace(
            ns,
            reason_prefix=f"End of Round {ns.round_num} Blocked Tax ({blocked_n} Blocked)",
            loss_reason_on_shabbat=(
                f"Blocked Tax ({blocked_n} Blocked rooms) flipped Shabbat Begins! "
                f"at the end of Round {ns.round_num}."
            ),
            shield_text="Blocked Tax — Cousin Aviel blocked the extra Clock flip!",
            flip_text=f"Blocked Tax ({blocked_n} Blocked) flipped an extra Clock card!",
            shabbat_text="Blocked Tax flipped Shabbat Begins!",
        )
        if lost:
            ns.last_event = None
            return ns
        if note is not None:
            clock_notes.append(note.text)
            _append_log(ns, "ROUND", f"End of Round {ns.round_num}: {note.text}")

    # 3) Priority Leftmost Mission Penalty (physical push-forward check)
    if (
        rs.priority_leftmost_mission != "NONE"
        and ns.priority_chore_id is not None
        and ns.priority_chore_id in ns.chore_row
    ):
        ptitle = CHORE_DECK[ns.priority_chore_id].title
        if rs.priority_leftmost_mission == "EOR_CLOCK_FLIP":
            lost, note = _trigger_clock_flip_inplace(
                ns,
                reason_prefix=f"Priority Mission ignored (“{ptitle}”)",
                loss_reason_on_shabbat=(
                    f"Priority Mission “{ptitle}” was ignored — flipped Shabbat Begins! "
                    f"at the end of Round {ns.round_num}."
                ),
                shield_text=f"Priority Mission ignored (“{ptitle}”) — Cousin Aviel blocked the extra Clock flip!",
                flip_text=f"Priority Mission ignored (“{ptitle}”) — flipped an extra Clock card!",
                shabbat_text=f"Priority Mission ignored (“{ptitle}”) — flipped Shabbat Begins!",
            )
            if lost:
                ns.last_event = None
                return ns
            if note is not None:
                clock_notes.append(note.text)
                _append_log(ns, "ROUND", f"End of Round {ns.round_num}: {note.text}")
        elif rs.priority_leftmost_mission == "EOR_EXTRA_EVENT":
            eor_notes: list[EventEffectNote] = []
            eor_hl: list[int] = []
            eor_drawn: list[int] = []
            lost, reshuf, trig_ov, _ = _draw_and_resolve_one_event_inplace(
                ns,
                eor_notes,
                eor_hl,
                eor_drawn,
                overflow_depth=0,
                allow_reshuffle_bonus=False,
            )
            if lost:
                ns.last_event = EventResolutionSummary(
                    drawn_card=eor_drawn[-1] if eor_drawn else None,
                    reshuffled_discard=reshuf,
                    notes=tuple(eor_notes),
                    highlighted_slots=tuple(eor_hl),
                    drawn_cards=tuple(eor_drawn),
                )
                return ns
            if trig_ov:
                lost2, reshuf2, _, _ = _draw_and_resolve_one_event_inplace(
                    ns,
                    eor_notes,
                    eor_hl,
                    eor_drawn,
                    overflow_depth=MAX_OVERFLOW_DEPTH,
                    allow_reshuffle_bonus=False,
                )
                if lost2:
                    ns.last_event = EventResolutionSummary(
                        drawn_card=eor_drawn[-1] if eor_drawn else None,
                        reshuffled_discard=reshuf or reshuf2,
                        notes=tuple(eor_notes),
                        highlighted_slots=tuple(eor_hl),
                        drawn_cards=tuple(eor_drawn),
                    )
                    return ns
            ev_summary = " ".join(n.text for n in eor_notes)
            clock_notes.append(f"Priority Mission ignored (“{ptitle}”) → Extra Event: {ev_summary}")
            _append_log(ns, "ROUND", f"End of Round {ns.round_num}: Priority Mission Extra Event — {ev_summary}")

    # Start next round with Abba
    next_round = ns.round_num + 1
    ns.round_num = next_round
    ns.turn_in_round = 1
    ns.total_turns += 1
    ns.active_helper = HELPER_ABBA
    ns.actions_remaining = 2
    ns.mommy_free_errand_used = False
    ns.phase = "TURN"
    ns.last_event = None
    if rs.priority_leftmost_mission != "NONE":
        ns.priority_chore_id = ns.chore_row[0] if ns.chore_row else None
    clock_str = " ".join(clock_notes)
    ns.last_action_note = f"Round {next_round} begins — {clock_str} {HELPER_NAMES[HELPER_ABBA]} starts with 2 Actions."
    return ns


# Aliases matching src/engine/reducer.ts exports
apply_event_flip = resolve_event_flip
apply_advance_turn = advance_after_event


# ---------------------------------------------------------------------------
# Leak-Free Bayesian ObservableState Projection
# ---------------------------------------------------------------------------


@dataclass(frozen=True, slots=True)
class ObservableState:
    """Strictly public table state — ZERO hidden deck or boxed-card leakage."""

    difficulty: DifficultyId
    layout: BoardLayout
    ruleset: RuleSet
    round_num: int
    turn_in_round: int
    total_turns: int
    active_helper: int
    actions_remaining: int
    mommy_free_errand_used: bool
    phase: str
    rooms_mask: int
    helper_pos: tuple[int, int, int, int]
    carried_errands: tuple[tuple[int, ...], tuple[int, ...], tuple[int, ...], tuple[int, ...]]
    chore_row: tuple[int, ...]
    chore_deck_count: int
    done_chores: tuple[int, ...]
    done_mask: int
    seen_mission_ids: tuple[int, ...]
    seen_mission_mask: int
    clock_length: int
    clock_flipped_count: int
    clock_remaining: int
    clock_shields_count: int
    ready_tools: tuple[int, ...]
    ready_tool_counts: tuple[int, int, int]
    event_deck_count: int
    event_discard: tuple[int, ...]
    boxed_slow_downs_count: int
    time_flies_in_deck: bool
    reshuffle_count: int
    initial_tool_pool: tuple[int, int, int]
    ever_revealed_tool_ids: tuple[int, ...]
    ever_revealed_tool_mask: int
    unknown_tool_count_in_deck: int
    known_tools_in_deck: tuple[int, int, int]
    remaining_slowdown_counts: tuple[int, int, int, int, int, int, int]  # EVT 3..9
    top_event_card: int | None
    top_event_type: int | None
    priority_chore_id: int | None
    pending_substep: PendingSubstep | None
    last_event: EventResolutionSummary | None
    last_action_note: str | None
    loss_reason: str | None

    @property
    def active_helper_id(self) -> str:
        return SEAT_ORDER[self.active_helper]

    def unseen_tool_pool_counts(self) -> tuple[int, int, int]:
        """Remaining unseen Tool pool (ic, ss, av) split across hidden event_deck + boxed_tools."""
        ic, ss, av = self.initial_tool_pool
        mask = self.ever_revealed_tool_mask
        for tid in range(10):
            if mask & (1 << tid):
                k = TOOL_KIND_BY_IDX[tid]
                if k == TOOL_ICE_COFFEE:
                    ic -= 1
                elif k == TOOL_SNACK_SUMMONS:
                    ss -= 1
                else:
                    av -= 1
        return (max(0, ic), max(0, ss), max(0, av))

    def next_event_type_probs(self) -> tuple[float, ...]:
        """Exact Bayesian probability distribution over Event Types 0..9 for the next draw."""
        probs = [0.0] * 10

        if self.top_event_type is not None:
            probs[self.top_event_type] = 1.0
            return tuple(probs)

        if self.event_deck_count == 0:
            n_disc = len(self.event_discard)
            if n_disc == 0:
                return tuple(probs)
            inv = 1.0 / n_disc
            for c in self.event_discard:
                probs[EVENT_CARD_TYPE[c]] += inv
            return tuple(probs)

        inv_n = 1.0 / self.event_deck_count
        # Exact Slow-Downs (types 3..9)
        for i, cnt in enumerate(self.remaining_slowdown_counts):
            if cnt:
                probs[3 + i] = cnt * inv_n

        # Known Tools in deck
        k_ic, k_ss, k_av = self.known_tools_in_deck
        probs[EVT_TOOL_ICE_COFFEE] += k_ic * inv_n
        probs[EVT_TOOL_SNACK_SUMMONS] += k_ss * inv_n
        probs[EVT_TOOL_EARLY_PREP] += k_av * inv_n

        # Unknown Tools in deck (exact hypergeometric marginal = unseen pool proportions)
        unk = self.unknown_tool_count_in_deck
        if unk > 0:
            u_ic, u_ss, u_av = self.unseen_tool_pool_counts()
            u_tot = u_ic + u_ss + u_av
            if u_tot > 0:
                scale = (unk * inv_n) / u_tot
                probs[EVT_TOOL_ICE_COFFEE] += u_ic * scale
                probs[EVT_TOOL_SNACK_SUMMONS] += u_ss * scale
                probs[EVT_TOOL_EARLY_PREP] += u_av * scale

        return tuple(probs)


def to_observable(state: GameState) -> ObservableState:
    """Project full GameState -> strictly leak-free Bayesian ObservableState."""
    rs = state.ruleset

    # Seen missions = chore_row U carried_errands U done_chores (never leaks chore_deck vs boxed_chores!)
    seen_mask = state.done_mask
    for cid in state.chore_row:
        seen_mask |= 1 << cid
    for h_err in state.carried_errands:
        for cid in h_err:
            seen_mask |= 1 << cid
    seen_ids = tuple(cid for cid in range(18) if seen_mask & (1 << cid))

    # Telegraphed top card (ONLY if telegraphed_next_event is active and deck non-empty!)
    top_card: int | None = None
    top_type: int | None = None
    if rs.telegraphed_next_event and state.event_deck:
        top_card = state.event_deck[0]
        top_type = EVENT_CARD_TYPE[top_card]

    # Exact remaining Slow-Down counts in event_deck (types 3..9; 100% public via subtraction!)
    sd_counts = [0, 0, 0, 0, 0, 0, 0]
    tools_in_deck_total = 0
    k_ic = 0
    k_ss = 0
    k_av = 0
    for c in state.event_deck:
        if c >= 10:
            sd_counts[EVENT_CARD_TYPE[c] - 3] += 1
        else:
            tools_in_deck_total += 1
            if state.reshuffle_count >= 1:
                k = TOOL_KIND_BY_IDX[c]
                if k == TOOL_ICE_COFFEE:
                    k_ic += 1
                elif k == TOOL_SNACK_SUMMONS:
                    k_ss += 1
                else:
                    k_av += 1

    if state.reshuffle_count >= 1:
        unknown_tool_count = 0
        known_tools = (k_ic, k_ss, k_av)
    else:
        # Before first reshuffle: NEVER expose hidden tool identities in event_deck!
        # Only a telegraphed face-up top card that is a Tool is known.
        if top_card is not None and top_card < 10:
            tk = TOOL_KIND_BY_IDX[top_card]
            known_tools = (
                1 if tk == TOOL_ICE_COFFEE else 0,
                1 if tk == TOOL_SNACK_SUMMONS else 0,
                1 if tk == TOOL_EARLY_PREP else 0,
            )
            unknown_tool_count = tools_in_deck_total - 1
        else:
            known_tools = (0, 0, 0)
            unknown_tool_count = tools_in_deck_total

    rev_mask = state.ever_revealed_tool_mask
    if top_card is not None and top_card < 10:
        rev_mask |= 1 << top_card
    rev_ids = tuple(tid for tid in range(10) if rev_mask & (1 << tid))

    return ObservableState(
        difficulty=state.difficulty,
        layout=state.layout,
        ruleset=rs,
        round_num=state.round_num,
        turn_in_round=state.turn_in_round,
        total_turns=state.total_turns,
        active_helper=state.active_helper,
        actions_remaining=state.actions_remaining,
        mommy_free_errand_used=state.mommy_free_errand_used,
        phase=state.phase,
        rooms_mask=state.rooms_mask,
        helper_pos=state.helper_pos,
        carried_errands=state.carried_errands,
        chore_row=state.chore_row,
        chore_deck_count=len(state.chore_deck),
        done_chores=state.done_chores,
        done_mask=state.done_mask,
        seen_mission_ids=seen_ids,
        seen_mission_mask=seen_mask,
        clock_length=len(state.clock_row),
        clock_flipped_count=state.clock_flipped_count,
        clock_remaining=state.clock_remaining,
        clock_shields_count=len(state.clock_shields),
        ready_tools=state.ready_tools,
        ready_tool_counts=state.ready_tool_counts,
        event_deck_count=len(state.event_deck),
        event_discard=state.event_discard,
        boxed_slow_downs_count=len(state.boxed_slow_downs),
        time_flies_in_deck=sd_counts[EVT_TIME_FLIES - 3] > 0,
        reshuffle_count=state.reshuffle_count,
        initial_tool_pool=rs.initial_tool_pool,
        ever_revealed_tool_ids=rev_ids,
        ever_revealed_tool_mask=rev_mask,
        unknown_tool_count_in_deck=unknown_tool_count,
        known_tools_in_deck=known_tools,
        remaining_slowdown_counts=(
            sd_counts[0],
            sd_counts[1],
            sd_counts[2],
            sd_counts[3],
            sd_counts[4],
            sd_counts[5],
            sd_counts[6],
        ),
        top_event_card=top_card,
        top_event_type=top_type,
        priority_chore_id=state.priority_chore_id,
        pending_substep=state.pending_substep,
        last_event=state.last_event,
        last_action_note=state.last_action_note,
        loss_reason=state.loss_reason,
    )


# ---------------------------------------------------------------------------
# Ultra-Fast Hypothetical FastState (__slots__, <1 us transitions, Zero-Leak)
# ---------------------------------------------------------------------------


class FastState:
    """Observable-only compact __slots__ state designed for <2 us solver lookahead."""

    __slots__ = (
        "layout",
        "ruleset",
        "round_num",
        "turn_in_round",
        "active_helper",
        "actions_remaining",
        "mommy_free_errand_used",
        "phase",
        "rooms_mask",
        "helper_pos",
        "carried_errands",
        "chore_row",
        "chore_deck_count",
        "pending_refills",
        "done_mask",
        "clock_remaining",
        "clock_shields_count",
        "ready_tools",
        "priority_chore_id",
        "event_deck_count",
        "event_discard_count",
        "discarded_reusable_tools",
        "reshuffle_count",
        "top_event_type",
        "pending_overflow_events",
    )

    def __init__(
        self,
        layout: BoardLayout,
        round_num: int,
        turn_in_round: int,
        active_helper: int,
        actions_remaining: int,
        mommy_free_errand_used: bool,
        phase: str,
        rooms_mask: int,
        helper_pos: tuple[int, int, int, int],
        carried_errands: tuple[tuple[int, ...], tuple[int, ...], tuple[int, ...], tuple[int, ...]],
        chore_row: tuple[int, ...],
        chore_deck_count: int,
        pending_refills: int,
        done_mask: int,
        clock_remaining: int,
        clock_shields_count: int,
        ready_tools: tuple[int, int, int],
        priority_chore_id: int | None,
        event_deck_count: int,
        event_discard_count: int,
        discarded_reusable_tools: tuple[int, int],
        reshuffle_count: int,
        top_event_type: int | None,
        pending_overflow_events: int = 0,
    ) -> None:
        self.layout = layout
        self.ruleset = layout.ruleset
        self.round_num = round_num
        self.turn_in_round = turn_in_round
        self.active_helper = active_helper
        self.actions_remaining = actions_remaining
        self.mommy_free_errand_used = mommy_free_errand_used
        self.phase = phase
        self.rooms_mask = rooms_mask
        self.helper_pos = helper_pos
        self.carried_errands = carried_errands
        self.chore_row = chore_row
        self.chore_deck_count = chore_deck_count
        self.pending_refills = pending_refills
        self.done_mask = done_mask
        self.clock_remaining = clock_remaining
        self.clock_shields_count = clock_shields_count
        self.ready_tools = ready_tools
        self.priority_chore_id = priority_chore_id
        self.event_deck_count = event_deck_count
        self.event_discard_count = event_discard_count
        self.discarded_reusable_tools = discarded_reusable_tools
        self.reshuffle_count = reshuffle_count
        self.top_event_type = top_event_type
        self.pending_overflow_events = pending_overflow_events

    def clone(self) -> FastState:
        fs = FastState.__new__(FastState)
        fs.layout = self.layout
        fs.ruleset = self.ruleset
        fs.round_num = self.round_num
        fs.turn_in_round = self.turn_in_round
        fs.active_helper = self.active_helper
        fs.actions_remaining = self.actions_remaining
        fs.mommy_free_errand_used = self.mommy_free_errand_used
        fs.phase = self.phase
        fs.rooms_mask = self.rooms_mask
        fs.helper_pos = self.helper_pos
        fs.carried_errands = self.carried_errands
        fs.chore_row = self.chore_row
        fs.chore_deck_count = self.chore_deck_count
        fs.pending_refills = self.pending_refills
        fs.done_mask = self.done_mask
        fs.clock_remaining = self.clock_remaining
        fs.clock_shields_count = self.clock_shields_count
        fs.ready_tools = self.ready_tools
        fs.priority_chore_id = self.priority_chore_id
        fs.event_deck_count = self.event_deck_count
        fs.event_discard_count = self.event_discard_count
        fs.discarded_reusable_tools = self.discarded_reusable_tools
        fs.reshuffle_count = self.reshuffle_count
        fs.top_event_type = self.top_event_type
        fs.pending_overflow_events = self.pending_overflow_events
        return fs

    def board_key(self) -> tuple[Any, ...]:
        """O(1) hashable key for turn-expansion deduplication."""
        return (
            self.rooms_mask,
            self.helper_pos,
            self.carried_errands,
            self.chore_row,
            self.chore_deck_count,
            self.pending_refills,
            self.done_mask,
            self.clock_remaining,
            self.clock_shields_count,
            self.ready_tools,
            self.actions_remaining,
            self.mommy_free_errand_used,
            self.priority_chore_id,
            self.phase,
        )


def fast_from_observable(obs: ObservableState) -> FastState:
    disc_ic = 0
    disc_ss = 0
    for c in obs.event_discard:
        if c < 10:
            k = TOOL_KIND_BY_IDX[c]
            if k == TOOL_ICE_COFFEE:
                disc_ic += 1
            elif k == TOOL_SNACK_SUMMONS:
                disc_ss += 1
    return FastState(
        layout=obs.layout,
        round_num=obs.round_num,
        turn_in_round=obs.turn_in_round,
        active_helper=obs.active_helper,
        actions_remaining=obs.actions_remaining,
        mommy_free_errand_used=obs.mommy_free_errand_used,
        phase=obs.phase,
        rooms_mask=obs.rooms_mask,
        helper_pos=obs.helper_pos,
        carried_errands=obs.carried_errands,
        chore_row=obs.chore_row,
        chore_deck_count=obs.chore_deck_count,
        pending_refills=0,
        done_mask=obs.done_mask,
        clock_remaining=obs.clock_remaining,
        clock_shields_count=obs.clock_shields_count,
        ready_tools=obs.ready_tool_counts,
        priority_chore_id=obs.priority_chore_id,
        event_deck_count=obs.event_deck_count,
        event_discard_count=len(obs.event_discard),
        discarded_reusable_tools=(disc_ic, disc_ss),
        reshuffle_count=obs.reshuffle_count,
        top_event_type=obs.top_event_type,
        pending_overflow_events=0,
    )


def fast_from_state(state: GameState) -> FastState:
    """Convert GameState -> FastState strictly via to_observable (zero-leak guarantee)."""
    return fast_from_observable(to_observable(state))


def _fast_is_won(fs: FastState) -> bool:
    if fs.chore_row or fs.chore_deck_count or fs.pending_refills:
        return False
    ce = fs.carried_errands
    if ce[0] or ce[1] or ce[2] or ce[3]:
        return False
    clean_req = fs.ruleset.clean_house_to_win
    if clean_req == "NONE":
        return True
    blocked = (fs.rooms_mask & BLOCKED_BITS_MASK).bit_count()
    return blocked == 0 if clean_req == "NO_BLOCKED" else blocked <= 1


def _fast_has_free_action(fs: FastState) -> bool:
    active = fs.active_helper
    slot = fs.helper_pos[active]
    rs = fs.ruleset
    carry_limit = rs.errand_carry_limit
    ac = fs.carried_errands[active]

    hp = fs.helper_pos
    ce = fs.carried_errands
    for h in range(4):
        if h != active and hp[h] == slot:
            mc = ce[h]
            if ac and (carry_limit is None or len(mc) < carry_limit):
                return True
            if mc and (carry_limit is None or len(ac) < carry_limit):
                return True

    if active == HELPER_MOMMY and not fs.mommy_free_errand_used:
        if ((fs.rooms_mask >> (slot << 1)) & 3) != ROOM_BLOCKED:
            rz = fs.layout.room_zones[slot]
            if not (rs.zone_blocked_lockout and (fs.rooms_mask & fs.layout.zone_blocked_masks[rz])):
                if carry_limit is None or len(ac) < carry_limit:
                    for cid in fs.chore_row:
                        if CHORE_IS_ERRAND[cid] and CHORE_START_ZONE[cid] == rz:
                            return True
                for cid in ac:
                    if CHORE_END_ZONE[cid] == rz:
                        return True
    return False


def _fast_finalize_inplace(fs: FastState) -> FastState:
    if _fast_is_won(fs):
        fs.phase = "WON"
        return fs
    if fs.actions_remaining > 0 or _fast_has_free_action(fs):
        fs.phase = "TURN"
        return fs
    fs.phase = "EVENT_READY"
    return fs


def fast_get_turn_event_draw_count(fs: FastState) -> int:
    rs = fs.ruleset
    crunch = (
        rs.event_draw_on_clock_remaining is not None
        and fs.clock_remaining <= rs.event_draw_on_clock_remaining
    )
    mekimi_extra = rs.extra_event_on_mekimi_turn and fs.active_helper == HELPER_MEKIMI
    return 2 if (crunch or mekimi_extra) else 1


def fast_legal_moves(fs: FastState) -> tuple[int, ...]:
    if fs.phase != "TURN" or fs.actions_remaining <= 0:
        return ()
    active = fs.active_helper
    slot = fs.helper_pos[active]
    if fs.ruleset.blocked_stops_movement and ((fs.rooms_mask >> (slot << 1)) & 3) == ROOM_BLOCKED:
        return ()
    if active == HELPER_MEKIMI:
        return tuple(s for s in range(9) if s != slot)
    return ORTHO_NEIGHBORS[slot]


def fast_apply_move(fs: FastState, target_slot: int) -> FastState:
    nf = fs.clone()
    active = nf.active_helper
    h0, h1, h2, h3 = nf.helper_pos
    if active == 0:
        nf.helper_pos = (target_slot, h1, h2, h3)
    elif active == 1:
        nf.helper_pos = (h0, target_slot, h2, h3)
    elif active == 2:
        nf.helper_pos = (h0, h1, target_slot, h3)
    else:
        nf.helper_pos = (h0, h1, h2, target_slot)
    ap = nf.actions_remaining - 1
    nf.actions_remaining = ap
    if ap > 0:
        return nf
    if not _fast_has_free_action(nf):
        nf.phase = "EVENT_READY"
    return nf


def fast_apply_tidy(fs: FastState) -> FastState:
    nf = fs.clone()
    slot = nf.helper_pos[nf.active_helper]
    nf.rooms_mask &= ~(3 << (slot << 1))
    ap = nf.actions_remaining - 1
    nf.actions_remaining = ap
    # Only check clean-house win when all missions are already gone
    if not nf.chore_row and not nf.chore_deck_count and not nf.pending_refills and _fast_is_won(nf):
        nf.phase = "WON"
        return nf
    if ap > 0:
        return nf
    if not _fast_has_free_action(nf):
        nf.phase = "EVENT_READY"
    return nf


def fast_apply_team_chore(fs: FastState, chore_idx: int) -> FastState:
    nf = fs.clone()
    nf.chore_row = tuple(c for c in nf.chore_row if c != chore_idx)
    if nf.priority_chore_id == chore_idx:
        nf.priority_chore_id = None
    nf.done_mask |= 1 << chore_idx
    if nf.chore_deck_count > 0:
        nf.chore_deck_count -= 1
        nf.pending_refills += 1
    nf.actions_remaining -= 1
    return _fast_finalize_inplace(nf)


def fast_apply_pickup_errand(fs: FastState, chore_idx: int) -> FastState:
    nf = fs.clone()
    active = nf.active_helper
    nf.chore_row = tuple(c for c in nf.chore_row if c != chore_idx)
    if nf.priority_chore_id == chore_idx:
        nf.priority_chore_id = None
    c0, c1, c2, c3 = nf.carried_errands
    if active == 0:
        nf.carried_errands = (c0 + (chore_idx,), c1, c2, c3)
    elif active == 1:
        nf.carried_errands = (c0, c1 + (chore_idx,), c2, c3)
    elif active == 2:
        nf.carried_errands = (c0, c1, c2 + (chore_idx,), c3)
    else:
        nf.carried_errands = (c0, c1, c2, c3 + (chore_idx,))
    if nf.chore_deck_count > 0:
        nf.chore_deck_count -= 1
        nf.pending_refills += 1
    if active == HELPER_MOMMY and not nf.mommy_free_errand_used:
        nf.mommy_free_errand_used = True
    else:
        nf.actions_remaining -= 1
    if nf.actions_remaining > 0:
        return nf
    if not _fast_has_free_action(nf):
        nf.phase = "EVENT_READY"
    return nf


def fast_apply_deliver_errand(fs: FastState, chore_idx: int) -> FastState:
    nf = fs.clone()
    active = nf.active_helper
    c0, c1, c2, c3 = nf.carried_errands
    if active == 0:
        nf.carried_errands = (tuple(c for c in c0 if c != chore_idx), c1, c2, c3)
    elif active == 1:
        nf.carried_errands = (c0, tuple(c for c in c1 if c != chore_idx), c2, c3)
    elif active == 2:
        nf.carried_errands = (c0, c1, tuple(c for c in c2 if c != chore_idx), c3)
    else:
        nf.carried_errands = (c0, c1, c2, tuple(c for c in c3 if c != chore_idx))
    nf.done_mask |= 1 << chore_idx
    if active == HELPER_MOMMY and not nf.mommy_free_errand_used:
        nf.mommy_free_errand_used = True
    else:
        nf.actions_remaining -= 1
    return _fast_finalize_inplace(nf)


def fast_apply_handoff(fs: FastState, chore_idx: int, from_h: int, to_h: int) -> FastState:
    nf = fs.clone()
    ce = list(nf.carried_errands)
    ce[from_h] = tuple(c for c in ce[from_h] if c != chore_idx)
    ce[to_h] = ce[to_h] + (chore_idx,)
    nf.carried_errands = (ce[0], ce[1], ce[2], ce[3])
    return nf


def fast_apply_ice_coffee(fs: FastState, slots: tuple[int, ...]) -> FastState:
    nf = fs.clone()
    mask = nf.rooms_mask
    for s in slots:
        mask &= ~(3 << (s << 1))
    nf.rooms_mask = mask
    ic, ss, av = nf.ready_tools
    nf.ready_tools = (ic - 1, ss, av)
    nf.event_discard_count += 1
    dic, dss = nf.discarded_reusable_tools
    nf.discarded_reusable_tools = (dic + 1, dss)
    ap = nf.actions_remaining - 1
    nf.actions_remaining = ap
    if ap > 0:
        return nf
    if not _fast_has_free_action(nf):
        nf.phase = "EVENT_READY"
    return nf


def fast_apply_snack_summons(fs: FastState, target_helper: int) -> FastState:
    nf = fs.clone()
    target_slot = nf.helper_pos[nf.active_helper]
    h0, h1, h2, h3 = nf.helper_pos
    if target_helper == 0:
        nf.helper_pos = (target_slot, h1, h2, h3)
    elif target_helper == 1:
        nf.helper_pos = (h0, target_slot, h2, h3)
    elif target_helper == 2:
        nf.helper_pos = (h0, h1, target_slot, h3)
    else:
        nf.helper_pos = (h0, h1, h2, target_slot)
    ic, ss, av = nf.ready_tools
    nf.ready_tools = (ic, ss - 1, av)
    nf.event_discard_count += 1
    dic, dss = nf.discarded_reusable_tools
    nf.discarded_reusable_tools = (dic, dss + 1)
    ap = nf.actions_remaining - 1
    nf.actions_remaining = ap
    if ap > 0:
        return nf
    if not _fast_has_free_action(nf):
        nf.phase = "EVENT_READY"
    return nf


def fast_apply_early_prep(fs: FastState) -> FastState:
    nf = fs.clone()
    ic, ss, av = nf.ready_tools
    nf.ready_tools = (ic, ss, av - 1)
    nf.clock_shields_count += 1
    ap = nf.actions_remaining - 1
    nf.actions_remaining = ap
    if ap > 0:
        return nf
    if not _fast_has_free_action(nf):
        nf.phase = "EVENT_READY"
    return nf


def fast_apply_end_turn(fs: FastState) -> FastState:
    nf = fs.clone()
    nf.actions_remaining = 0
    nf.phase = "EVENT_READY"
    return nf


def _fast_clock_flip_inplace(nf: FastState) -> bool:
    """Apply 1 Clock flip (or Aviel shield) on FastState. Returns True if LOST."""
    if nf.clock_shields_count > 0:
        nf.clock_shields_count -= 1
        return False
    cr = nf.clock_remaining
    if cr > 0:
        cr -= 1
        nf.clock_remaining = cr
        if cr == 0:
            nf.phase = "LOST"
            return True
    return False


def _fast_zone_hit_inplace(nf: FastState, zone: int, overflow_depth: int) -> bool:
    """Resolve 1 Slow-Down zone hit on FastState (inlined hot path). Returns True if LOST."""
    mask = nf.rooms_mask
    target = -1
    first_clear = -1
    for s in nf.layout.zone_slots[zone]:
        st = (mask >> (s << 1)) & 3
        if st == 1:  # ROOM_CLUTTERED
            target = s
            break
        if st == 0 and first_clear < 0:  # ROOM_CLEAR
            first_clear = s
    if target < 0:
        target = first_clear

    rs = nf.ruleset
    if target >= 0:
        shift = target << 1
        if ((mask >> shift) & 3) == 0:
            nf.rooms_mask = mask | (1 << shift)
            return False
        # CLUTTERED -> Abba Clutter Guard check
        if nf.helper_pos[0] == target:
            return False
        new_mask = (mask & ~(3 << shift)) | (2 << shift)
        nf.rooms_mask = new_mask
        md = rs.max_blocked_meltdown
        if md is not None and (new_mask & BLOCKED_BITS_MASK).bit_count() >= md:
            nf.phase = "LOST"
            return True
        return False

    ov = rs.zone_overflow_rule
    if ov == "NONE":
        return False
    if ov == "CLOCK_FLIP":
        return _fast_clock_flip_inplace(nf)
    if ov == "NEXT_CLEAR_SCAN":
        fb = -1
        fc = -1
        for s in ALL_BOARD_SLOTS:
            st = (mask >> (s << 1)) & 3
            if st == 1:
                fb = s
                break
            if st == 0 and fc < 0:
                fc = s
        if fb < 0:
            fb = fc
        if fb < 0:
            return False
        shift = fb << 1
        if ((mask >> shift) & 3) == 0:
            nf.rooms_mask = mask | (1 << shift)
            return False
        if nf.helper_pos[0] == fb:
            return False
        new_mask = (mask & ~(3 << shift)) | (2 << shift)
        nf.rooms_mask = new_mask
        md = rs.max_blocked_meltdown
        if md is not None and (new_mask & BLOCKED_BITS_MASK).bit_count() >= md:
            nf.phase = "LOST"
            return True
        return False
    if ov == "EXTRA_EVENT":
        if (mask & BLOCKED_BITS_MASK) == BLOCKED_BITS_MASK:
            nf.phase = "LOST"
            return True
        if overflow_depth < MAX_OVERFLOW_DEPTH:
            nf.pending_overflow_events += 1
        return False
    return False


def fast_apply_zone_hit_mask(
    rooms_mask: int,
    abba_slot: int,
    zone_slots: tuple[int, ...],
) -> tuple[int, int]:
    """Zero-allocation bitmask zone hit for <0.3 us Stage-1 analytical expectation.

    Returns (new_rooms_mask, outcome): 0=ALL_BLOCKED_OVERFLOW, 1=CLUTTERED, 2=BLOCKED, 3=ABBA_BARRIER.
    """
    target = -1
    first_clear = -1
    for s in zone_slots:
        st = (rooms_mask >> (s << 1)) & 3
        if st == 1:
            target = s
            break
        if st == 0 and first_clear < 0:
            first_clear = s
    if target < 0:
        target = first_clear
        if target < 0:
            return rooms_mask, 0
        return rooms_mask | (1 << (target << 1)), 1
    if abba_slot == target:
        return rooms_mask, 3
    shift = target << 1
    return (rooms_mask & ~(3 << shift)) | (2 << shift), 2


def fast_apply_event_type(
    fs: FastState,
    event_type: int,
    overflow_event_type: int | None = None,
    overflow_depth: int = 0,
) -> FastState:
    """Apply 1 hypothetical Event of type `0..9` directly to FastState (zero peeking!)."""
    nf = fs.clone()
    rs = nf.ruleset

    # Simulate reshuffle boundary if deck is empty
    edc = nf.event_deck_count
    if edc == 0:
        if nf.event_discard_count > 0:
            edc = nf.event_discard_count
            nf.event_discard_count = 0
            nf.discarded_reusable_tools = (0, 0)
            nf.reshuffle_count += 1
            rp = rs.reshuffle_penalty
            if rp == "CLOCK_FLIP":
                nf.event_deck_count = edc
                if _fast_clock_flip_inplace(nf):
                    return nf
            elif rp == "BONUS_SLOWDOWN" and overflow_depth == 0:
                nf.pending_overflow_events += 1
        else:
            nf.phase = "EVENT_RESOLVED"
            return nf

    nf.event_deck_count = edc - 1
    nf.top_event_type = None

    # Single-zone Slow-Downs (3..6) — inlined hottest path (<1.6 us!)
    if 3 <= event_type <= 6:
        nf.event_discard_count += 1
        mask = nf.rooms_mask
        target = -1
        first_clear = -1
        for s in nf.layout.zone_slots[event_type - 3]:
            st = (mask >> (s << 1)) & 3
            if st == 1:
                target = s
                break
            if st == 0 and first_clear < 0:
                first_clear = s
        if target >= 0:
            if nf.helper_pos[0] != target:
                shift = target << 1
                new_mask = (mask & ~(3 << shift)) | (2 << shift)
                nf.rooms_mask = new_mask
                md = rs.max_blocked_meltdown
                if md is not None and (new_mask & BLOCKED_BITS_MASK).bit_count() >= md:
                    nf.phase = "LOST"
                    return nf
            nf.phase = "EVENT_RESOLVED"
            return nf
        if first_clear >= 0:
            nf.rooms_mask = mask | (1 << (first_clear << 1))
            nf.phase = "EVENT_RESOLVED"
            return nf
        # Rare overflow case -> delegate to overflow handler
        prev_ov = nf.pending_overflow_events
        if _fast_zone_hit_inplace(nf, event_type - 3, overflow_depth):
            return nf
        if nf.pending_overflow_events > prev_ov and overflow_event_type is not None:
            nf.pending_overflow_events -= 1
            return fast_apply_event_type(nf, overflow_event_type, None, overflow_depth + 1)
        nf.phase = "EVENT_RESOLVED"
        return nf

    # Tools (0..2)
    if event_type <= 2:
        ic, ss, av = nf.ready_tools
        tcap = rs.toolbox_cap
        if tcap is not None and (ic + ss + av) >= tcap:
            nf.event_discard_count += 1
            if event_type == 0:
                dic, dss = nf.discarded_reusable_tools
                nf.discarded_reusable_tools = (dic + 1, dss)
            elif event_type == 1:
                dic, dss = nf.discarded_reusable_tools
                nf.discarded_reusable_tools = (dic, dss + 1)
        else:
            if event_type == 0:
                nf.ready_tools = (ic + 1, ss, av)
            elif event_type == 1:
                nf.ready_tools = (ic, ss + 1, av)
            else:
                nf.ready_tools = (ic, ss, av + 1)
        nf.phase = "EVENT_RESOLVED"
        return nf

    # Double Trouble (7..8)
    if event_type == 7:
        nf.event_discard_count += 1
        prev_ov = nf.pending_overflow_events
        if _fast_zone_hit_inplace(nf, 0, overflow_depth):
            return nf
        if _fast_zone_hit_inplace(nf, 1, overflow_depth):
            return nf
        if nf.pending_overflow_events > prev_ov + 1:
            nf.pending_overflow_events = prev_ov + 1
        if nf.pending_overflow_events > prev_ov and overflow_event_type is not None:
            nf.pending_overflow_events -= 1
            return fast_apply_event_type(nf, overflow_event_type, None, overflow_depth + 1)
        nf.phase = "EVENT_RESOLVED"
        return nf

    if event_type == 8:
        nf.event_discard_count += 1
        prev_ov = nf.pending_overflow_events
        if _fast_zone_hit_inplace(nf, 2, overflow_depth):
            return nf
        if _fast_zone_hit_inplace(nf, 3, overflow_depth):
            return nf
        if nf.pending_overflow_events > prev_ov + 1:
            nf.pending_overflow_events = prev_ov + 1
        if nf.pending_overflow_events > prev_ov and overflow_event_type is not None:
            nf.pending_overflow_events -= 1
            return fast_apply_event_type(nf, overflow_event_type, None, overflow_depth + 1)
        nf.phase = "EVENT_RESOLVED"
        return nf

    # Time Flies (9) — boxed (NOT added to event_discard_count!)
    if event_type == 9:
        if _fast_clock_flip_inplace(nf):
            return nf
        prev_ov = nf.pending_overflow_events
        if _fast_zone_hit_inplace(nf, 0, overflow_depth):
            return nf
        if nf.pending_overflow_events > prev_ov and overflow_event_type is not None:
            nf.pending_overflow_events -= 1
            return fast_apply_event_type(nf, overflow_event_type, None, overflow_depth + 1)
        nf.phase = "EVENT_RESOLVED"
        return nf

    nf.phase = "EVENT_RESOLVED"
    return nf


def fast_apply_advance_turn(
    fs: FastState,
    *,
    eor_extra_event_type: int | None = None,
) -> FastState:
    """Advance turn & resolve full End-of-Round (Clock, Blocked Tax, Priority Mission) on FastState."""
    if fs.phase in ("WON", "LOST"):
        return fs
    nf = fs.clone()
    if nf.turn_in_round < 4:
        nf.active_helper = nf.turn_in_round
        nf.turn_in_round += 1
        nf.actions_remaining = 2
        nf.mommy_free_errand_used = False
        nf.phase = "TURN"
        return nf

    rs = nf.ruleset
    # 1) Normal End-of-Round Clock flip
    if _fast_clock_flip_inplace(nf):
        return nf

    # 2) Blocked Tax Threshold
    if (
        rs.end_of_round_blocked_tax_threshold is not None
        and (nf.rooms_mask & BLOCKED_BITS_MASK).bit_count() >= rs.end_of_round_blocked_tax_threshold
    ):
        if _fast_clock_flip_inplace(nf):
            return nf

    # 3) Priority Leftmost Mission Penalty
    if (
        rs.priority_leftmost_mission != "NONE"
        and nf.priority_chore_id is not None
        and nf.priority_chore_id in nf.chore_row
    ):
        if rs.priority_leftmost_mission == "EOR_CLOCK_FLIP":
            if _fast_clock_flip_inplace(nf):
                return nf
        elif rs.priority_leftmost_mission == "EOR_EXTRA_EVENT":
            if eor_extra_event_type is not None:
                nf = fast_apply_event_type(nf, eor_extra_event_type)
                if nf.phase == "LOST":
                    return nf
            else:
                nf.pending_overflow_events += 1

    nf.round_num += 1
    nf.turn_in_round = 1
    nf.active_helper = HELPER_ABBA
    nf.actions_remaining = 2
    nf.mommy_free_errand_used = False
    nf.phase = "TURN"
    if rs.priority_leftmost_mission != "NONE":
        nf.priority_chore_id = nf.chore_row[0] if nf.chore_row else None
    return nf
