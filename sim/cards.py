"""Exact 1:1 data mirror of all 72 printed cards from src/data/cards.ts.

Provides both compact integer ID tables (for bitmask engine speed) and full
string metadata lookup tables (for TS parity, CLI rendering, and serialization).
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import Literal

# ---------------------------------------------------------------------------
# Compact Integer Constants
# ---------------------------------------------------------------------------

# Zones (0..3) — exact order matching ALL_ZONES in setup.ts
ZONE_KITCHEN = 0
ZONE_DOWNSTAIRS = 1
ZONE_TABLE = 2
ZONE_UPSTAIRS = 3

ZONE_IDS: tuple[str, ...] = ("KITCHEN", "DOWNSTAIRS", "TABLE", "UPSTAIRS")
ZONE_ID_TO_IDX: dict[str, int] = {z: i for i, z in enumerate(ZONE_IDS)}

ZONE_NAMES: tuple[str, ...] = (
    "Kitchen",
    "Downstairs Balagan",
    "Table",
    "Upstairs",
)
ZONE_SHORT_NAMES: tuple[str, ...] = ("Kitchen", "Downstairs", "Table", "Upstairs")

# Helpers (0..3) — exact order matching SEAT_ORDER in cards.ts
HELPER_ABBA = 0
HELPER_NAEL = 1
HELPER_MOMMY = 2
HELPER_MEKIMI = 3

SEAT_ORDER: tuple[str, ...] = ("ABBA", "NAEL", "MOMMY", "MEKIMI")
HELPER_ID_TO_IDX: dict[str, int] = {h: i for i, h in enumerate(SEAT_ORDER)}
HELPER_NAMES: tuple[str, ...] = ("Abba", "Nael", "Mommy", "Mekimi")
HELPER_START_SLOTS: tuple[int, ...] = (0, 2, 8, 6)  # TL, TR, BR, BL

# Room States (2-bit encoding in 18-bit rooms_mask)
ROOM_CLEAR = 0
ROOM_CLUTTERED = 1
ROOM_BLOCKED = 2

ROOM_STATE_NAMES: tuple[str, ...] = ("CLEAR", "CLUTTERED", "BLOCKED")
ROOM_STATE_SHORT: tuple[str, ...] = ("CLEAR", "CLUT", "BLKD")
ROOM_STATE_TO_IDX: dict[str, int] = {s: i for i, s in enumerate(ROOM_STATE_NAMES)}

# Chore Types (0..1)
CHORE_TEAM = 0
CHORE_ERRAND = 1
CHORE_TYPE_NAMES: tuple[str, ...] = ("TEAM_CHORE", "ERRAND")

# Tool Kinds (0..2)
TOOL_ICE_COFFEE = 0
TOOL_SNACK_SUMMONS = 1
TOOL_EARLY_PREP = 2
TOOL_KIND_NAMES: tuple[str, ...] = ("ICE_COFFEE", "SNACK_SUMMONS", "EARLY_PREP")
TOOL_KIND_TO_IDX: dict[str, int] = {k: i for i, k in enumerate(TOOL_KIND_NAMES)}

# Slow-Down Kinds (0..2)
SLOW_SINGLE_ZONE = 0
SLOW_DOUBLE_TROUBLE = 1
SLOW_TIME_FLIES = 2
SLOW_KIND_NAMES: tuple[str, ...] = ("SINGLE_ZONE", "DOUBLE_TROUBLE", "TIME_FLIES")

# Event Types (0..9) — 10 functional event categories for analytical expectation
EVT_TOOL_ICE_COFFEE = 0
EVT_TOOL_SNACK_SUMMONS = 1
EVT_TOOL_EARLY_PREP = 2
EVT_SLOW_KITCHEN = 3
EVT_SLOW_DOWNSTAIRS = 4
EVT_SLOW_TABLE = 5
EVT_SLOW_UPSTAIRS = 6
EVT_DOUBLE_KITCHEN_DOWNSTAIRS = 7
EVT_DOUBLE_TABLE_UPSTAIRS = 8
EVT_TIME_FLIES = 9

EVENT_TYPE_NAMES: tuple[str, ...] = (
    "TOOL_ICE_COFFEE",
    "TOOL_SNACK_SUMMONS",
    "TOOL_EARLY_PREP",
    "SLOW_KITCHEN",
    "SLOW_DOWNSTAIRS",
    "SLOW_TABLE",
    "SLOW_UPSTAIRS",
    "DOUBLE_KITCHEN_DOWNSTAIRS",
    "DOUBLE_TABLE_UPSTAIRS",
    "TIME_FLIES",
)

DifficultyId = Literal["BEGINNER", "STANDARD", "HARD"]

# ---------------------------------------------------------------------------
# Precomputed 3x3 Grid Geometry (exact order of helpers.ts getOrthogonalNeighbors)
# dirs = [[-1, 0], [1, 0], [0, -1], [0, 1]] (up, down, left, right)
# ---------------------------------------------------------------------------


def _build_ortho_neighbors() -> tuple[tuple[int, ...], ...]:
    table: list[tuple[int, ...]] = []
    for slot in range(9):
        row, col = divmod(slot, 3)
        nbrs: list[int] = []
        for dr, dc in ((-1, 0), (1, 0), (0, -1), (0, 1)):
            r, c = row + dr, col + dc
            if 0 <= r < 3 and 0 <= c < 3:
                nbrs.append(r * 3 + c)
        table.append(tuple(nbrs))
    return tuple(table)


ORTHO_NEIGHBORS: tuple[tuple[int, ...], ...] = _build_ortho_neighbors()
ORTHO_NEIGHBOR_MASKS: tuple[int, ...] = tuple(
    sum(1 << n for n in nbrs) for nbrs in ORTHO_NEIGHBORS
)
MANHATTAN_DIST: tuple[tuple[int, ...], ...] = tuple(
    tuple(abs(a // 3 - b // 3) + abs(a % 3 - b % 3) for b in range(9))
    for a in range(9)
)

# ---------------------------------------------------------------------------
# Card Metadata Dataclasses
# ---------------------------------------------------------------------------


@dataclass(frozen=True, slots=True)
class HelperDef:
    idx: int
    id: str
    name: str
    start_slot: int


@dataclass(frozen=True, slots=True)
class RoomCardDef:
    idx: int
    id: str
    number: int
    name: str
    zone: int
    zone_id: str
    subtitle: str | None = None

    @property
    def full_name(self) -> str:
        return f"{self.name} ({self.subtitle})" if self.subtitle else self.name


@dataclass(frozen=True, slots=True)
class ChoreCardDef:
    idx: int
    id: str
    number: int
    chore_type: int  # CHORE_TEAM or CHORE_ERRAND
    type_id: str  # "TEAM_CHORE" or "ERRAND"
    title: str
    zone: int
    zone_id: str
    end_zone: int | None  # Only for ERRAND
    end_zone_id: str | None


@dataclass(frozen=True, slots=True)
class ToolCardDef:
    idx: int
    id: str
    kind: int  # TOOL_ICE_COFFEE, TOOL_SNACK_SUMMONS, TOOL_EARLY_PREP
    kind_id: str
    title: str
    reusable: bool


@dataclass(frozen=True, slots=True)
class SlowDownCardDef:
    idx: int
    id: str
    number: int
    kind: int  # SLOW_SINGLE_ZONE, SLOW_DOUBLE_TROUBLE, SLOW_TIME_FLIES
    kind_id: str
    title: str
    zone: int | None
    zone_id: str | None
    zones: tuple[int, int] | None
    zone_ids: tuple[str, str] | None
    event_type: int


@dataclass(frozen=True, slots=True)
class ClockCardDef:
    idx: int
    id: str
    is_shabbat_begins: bool
    title: str


@dataclass(frozen=True, slots=True)
class DifficultyConfig:
    id: DifficultyId
    name: str
    tagline: str
    clock_length: int
    afternoon_cards: int
    total_chores: int
    chore_row_target: int
    chore_deck_start: int
    slow_down_count: int
    box_time_flies: bool
    starting_clutter_slots: tuple[int, ...]


# ---------------------------------------------------------------------------
# 4 Helpers (cards 1..4)
# ---------------------------------------------------------------------------

HELPER_DEFS: tuple[HelperDef, ...] = (
    HelperDef(0, "ABBA", "Abba", 0),
    HelperDef(1, "NAEL", "Nael", 2),
    HelperDef(2, "MOMMY", "Mommy", 8),
    HelperDef(3, "MEKIMI", "Mekimi", 6),
)
HELPER_BY_ID: dict[str, HelperDef] = {h.id: h for h in HELPER_DEFS}

# ---------------------------------------------------------------------------
# Difficulty Configs (exact mirror of DIFFICULTY_CONFIGS in cards.ts)
# ---------------------------------------------------------------------------

DIFFICULTY_CONFIGS: dict[DifficultyId, DifficultyConfig] = {
    "BEGINNER": DifficultyConfig(
        id="BEGINNER",
        name="Beginner",
        tagline="First Game · 6+",
        clock_length=7,
        afternoon_cards=6,
        total_chores=10,
        chore_row_target=4,
        chore_deck_start=6,
        slow_down_count=17,
        box_time_flies=True,
        starting_clutter_slots=(4,),
    ),
    "STANDARD": DifficultyConfig(
        id="STANDARD",
        name="Standard",
        tagline="Family Balance",
        clock_length=6,
        afternoon_cards=5,
        total_chores=13,
        chore_row_target=4,
        chore_deck_start=9,
        slow_down_count=18,
        box_time_flies=False,
        starting_clutter_slots=(1, 7),
    ),
    "HARD": DifficultyConfig(
        id="HARD",
        name="Hard",
        tagline="Friday Rush",
        clock_length=6,
        afternoon_cards=5,
        total_chores=15,
        chore_row_target=4,
        chore_deck_start=11,
        slow_down_count=18,
        box_time_flies=False,
        starting_clutter_slots=(1, 7),
    ),
}

# ---------------------------------------------------------------------------
# 12 Rooms (cards 5..16) — exact order matching ROOM_DECK in cards.ts
# ---------------------------------------------------------------------------

ROOM_DECK: tuple[RoomCardDef, ...] = (
    RoomCardDef(0, "ROOM_05", 5, "The Giant Island", ZONE_KITCHEN, "KITCHEN"),
    RoomCardDef(1, "ROOM_06", 6, "Mixer Counter", ZONE_KITCHEN, "KITCHEN", "Plata & Kumkum"),
    RoomCardDef(2, "ROOM_07", 7, "The Fridge", ZONE_KITCHEN, "KITCHEN"),
    RoomCardDef(3, "ROOM_08", 8, "The Mamad", ZONE_DOWNSTAIRS, "DOWNSTAIRS", "Playroom"),
    RoomCardDef(4, "ROOM_09", 9, "The Salon", ZONE_DOWNSTAIRS, "DOWNSTAIRS"),
    RoomCardDef(5, "ROOM_10", 10, "Sink & Dishwasher", ZONE_DOWNSTAIRS, "DOWNSTAIRS"),
    RoomCardDef(6, "ROOM_11", 11, "The Dining Table", ZONE_TABLE, "TABLE"),
    RoomCardDef(7, "ROOM_12", 12, "Shabbat Candles Cabinet", ZONE_TABLE, "TABLE"),
    RoomCardDef(8, "ROOM_13", 13, "Chairs", ZONE_TABLE, "TABLE"),
    RoomCardDef(9, "ROOM_14", 14, "The Bathtub", ZONE_UPSTAIRS, "UPSTAIRS"),
    RoomCardDef(10, "ROOM_15", 15, "The Shower", ZONE_UPSTAIRS, "UPSTAIRS"),
    RoomCardDef(11, "ROOM_16", 16, "The Bedrooms", ZONE_UPSTAIRS, "UPSTAIRS"),
)
ROOM_ID_TO_IDX: dict[str, int] = {r.id: r.idx for r in ROOM_DECK}
ROOM_ZONES_BY_IDX: tuple[int, ...] = tuple(r.zone for r in ROOM_DECK)

# ---------------------------------------------------------------------------
# 18 Chores / Missions (cards 17..34) — exact order matching CHORE_DECK in cards.ts
# ---------------------------------------------------------------------------

CHORE_DECK: tuple[ChoreCardDef, ...] = (
    # 10 Team Chores (indices 0..9)
    ChoreCardDef(0, "CHORE_18", 18, CHORE_TEAM, "TEAM_CHORE", "Fill Kumkum & Set Plata Timer", ZONE_KITCHEN, "KITCHEN", None, None),
    ChoreCardDef(1, "CHORE_27", 27, CHORE_TEAM, "TEAM_CHORE", "Learning Tower Bake-Off", ZONE_KITCHEN, "KITCHEN", None, None),
    ChoreCardDef(2, "CHORE_31", 31, CHORE_TEAM, "TEAM_CHORE", "Clear the Giant Island", ZONE_KITCHEN, "KITCHEN", None, None),
    ChoreCardDef(3, "CHORE_28", 28, CHORE_TEAM, "TEAM_CHORE", "Mamad Toy Avalanche", ZONE_DOWNSTAIRS, "DOWNSTAIRS", None, None),
    ChoreCardDef(4, "CHORE_32", 32, CHORE_TEAM, "TEAM_CHORE", "The Great Salon Reset", ZONE_DOWNSTAIRS, "DOWNSTAIRS", None, None),
    ChoreCardDef(5, "CHORE_20", 20, CHORE_TEAM, "TEAM_CHORE", "High Chair & Chair Stack", ZONE_TABLE, "TABLE", None, None),
    ChoreCardDef(6, "CHORE_29", 29, CHORE_TEAM, "TEAM_CHORE", "Set the Shabbat Table", ZONE_TABLE, "TABLE", None, None),
    ChoreCardDef(7, "CHORE_33", 33, CHORE_TEAM, "TEAM_CHORE", "Shabbat Candles Ready", ZONE_TABLE, "TABLE", None, None),
    ChoreCardDef(8, "CHORE_21", 21, CHORE_TEAM, "TEAM_CHORE", "Lay Out the Shabbat Outfits", ZONE_UPSTAIRS, "UPSTAIRS", None, None),
    ChoreCardDef(9, "CHORE_30", 30, CHORE_TEAM, "TEAM_CHORE", "Bath Time Splash Squad", ZONE_UPSTAIRS, "UPSTAIRS", None, None),
    # 8 Errands (indices 10..17)
    ChoreCardDef(10, "CHORE_17", 17, CHORE_ERRAND, "ERRAND", "Challah: Mixer to Oven", ZONE_KITCHEN, "KITCHEN", ZONE_TABLE, "TABLE"),
    ChoreCardDef(11, "CHORE_22", 22, CHORE_ERRAND, "ERRAND", "Half Baked Harvest Showstopper", ZONE_KITCHEN, "KITCHEN", ZONE_TABLE, "TABLE"),
    ChoreCardDef(12, "CHORE_23", 23, CHORE_ERRAND, "ERRAND", "Shabbat Flowers to the Center", ZONE_DOWNSTAIRS, "DOWNSTAIRS", ZONE_TABLE, "TABLE"),
    ChoreCardDef(13, "CHORE_25", 25, CHORE_ERRAND, "ERRAND", "Herd the Kids Upstairs for Baths", ZONE_DOWNSTAIRS, "DOWNSTAIRS", ZONE_UPSTAIRS, "UPSTAIRS"),
    ChoreCardDef(14, "CHORE_19", 19, CHORE_ERRAND, "ERRAND", "Dishwasher Round #3", ZONE_TABLE, "TABLE", ZONE_DOWNSTAIRS, "DOWNSTAIRS"),
    ChoreCardDef(15, "CHORE_24", 24, CHORE_ERRAND, "ERRAND", "Mystery Table Pile", ZONE_TABLE, "TABLE", ZONE_KITCHEN, "KITCHEN"),
    ChoreCardDef(16, "CHORE_26", 26, CHORE_ERRAND, "ERRAND", "Dressed Kids Downstairs—Keep 'Em Clean!", ZONE_UPSTAIRS, "UPSTAIRS", ZONE_DOWNSTAIRS, "DOWNSTAIRS"),
    ChoreCardDef(17, "CHORE_34", 34, CHORE_ERRAND, "ERRAND", "Everyone in Shabbat Clothes!", ZONE_UPSTAIRS, "UPSTAIRS", ZONE_TABLE, "TABLE"),
)
CHORE_ID_TO_IDX: dict[str, int] = {c.id: c.idx for c in CHORE_DECK}
CHORE_IS_ERRAND: tuple[bool, ...] = tuple(c.chore_type == CHORE_ERRAND for c in CHORE_DECK)
CHORE_START_ZONE: tuple[int, ...] = tuple(c.zone for c in CHORE_DECK)
CHORE_END_ZONE: tuple[int, ...] = tuple(c.end_zone if c.end_zone is not None else -1 for c in CHORE_DECK)

# ---------------------------------------------------------------------------
# 10 Tools (cards 35..44) — exact order matching TOOL_DECK in cards.ts
# ---------------------------------------------------------------------------

TOOL_DECK: tuple[ToolCardDef, ...] = (
    ToolCardDef(0, "TOOL_35", TOOL_ICE_COFFEE, "ICE_COFFEE", "Ice Coffee Boost", True),
    ToolCardDef(1, "TOOL_36", TOOL_ICE_COFFEE, "ICE_COFFEE", "Ice Coffee Boost", True),
    ToolCardDef(2, "TOOL_37", TOOL_ICE_COFFEE, "ICE_COFFEE", "Ice Coffee Boost", True),
    ToolCardDef(3, "TOOL_38", TOOL_ICE_COFFEE, "ICE_COFFEE", "Ice Coffee Boost", True),
    ToolCardDef(4, "TOOL_39", TOOL_SNACK_SUMMONS, "SNACK_SUMMONS", "Strategic Snack Summons", True),
    ToolCardDef(5, "TOOL_40", TOOL_SNACK_SUMMONS, "SNACK_SUMMONS", "Strategic Snack Summons", True),
    ToolCardDef(6, "TOOL_41", TOOL_SNACK_SUMMONS, "SNACK_SUMMONS", "Strategic Snack Summons", True),
    ToolCardDef(7, "TOOL_42", TOOL_EARLY_PREP, "EARLY_PREP", "Cousin Aviel Drops By!", False),
    ToolCardDef(8, "TOOL_43", TOOL_EARLY_PREP, "EARLY_PREP", "Cousin Aviel Drops By!", False),
    ToolCardDef(9, "TOOL_44", TOOL_EARLY_PREP, "EARLY_PREP", "Cousin Aviel Drops By!", False),
)
TOOL_ID_TO_IDX: dict[str, int] = {t.id: t.idx for t in TOOL_DECK}
TOOL_KIND_BY_IDX: tuple[int, ...] = tuple(t.kind for t in TOOL_DECK)

# ---------------------------------------------------------------------------
# 18 Slow-Downs (cards 45..62) — exact order matching SLOW_DOWN_DECK in cards.ts
# ---------------------------------------------------------------------------

SLOW_DOWN_DECK: tuple[SlowDownCardDef, ...] = (
    # Kitchen (3)
    SlowDownCardDef(0, "SLOW_45", 45, SLOW_SINGLE_ZONE, "SINGLE_ZONE", "Wait—Where's That Ingredient?!", ZONE_KITCHEN, "KITCHEN", None, None, EVT_SLOW_KITCHEN),
    SlowDownCardDef(1, "SLOW_46", 46, SLOW_SINGLE_ZONE, "SINGLE_ZONE", "Sticky Counter Situation", ZONE_KITCHEN, "KITCHEN", None, None, EVT_SLOW_KITCHEN),
    SlowDownCardDef(2, "SLOW_47", 47, SLOW_SINGLE_ZONE, "SINGLE_ZONE", "Fridge Tetris Crisis", ZONE_KITCHEN, "KITCHEN", None, None, EVT_SLOW_KITCHEN),
    # Downstairs (4)
    SlowDownCardDef(3, "SLOW_48", 48, SLOW_SINGLE_ZONE, "SINGLE_ZONE", "Fresh Toy Dump!", ZONE_DOWNSTAIRS, "DOWNSTAIRS", None, None, EVT_SLOW_DOWNSTAIRS),
    SlowDownCardDef(4, "SLOW_49", 49, SLOW_SINGLE_ZONE, "SINGLE_ZONE", "Mekimi Found Something!", ZONE_DOWNSTAIRS, "DOWNSTAIRS", None, None, EVT_SLOW_DOWNSTAIRS),
    SlowDownCardDef(5, "SLOW_50", 50, SLOW_SINGLE_ZONE, "SINGLE_ZONE", "Surprise Sink Stack", ZONE_DOWNSTAIRS, "DOWNSTAIRS", None, None, EVT_SLOW_DOWNSTAIRS),
    SlowDownCardDef(6, "SLOW_51", 51, SLOW_SINGLE_ZONE, "SINGLE_ZONE", "Dishwasher Still Running!", ZONE_DOWNSTAIRS, "DOWNSTAIRS", None, None, EVT_SLOW_DOWNSTAIRS),
    # Table (4)
    SlowDownCardDef(7, "SLOW_52", 52, SLOW_SINGLE_ZONE, "SINGLE_ZONE", "The Table Magnet Effect", ZONE_TABLE, "TABLE", None, None, EVT_SLOW_TABLE),
    SlowDownCardDef(8, "SLOW_53", 53, SLOW_SINGLE_ZONE, "SINGLE_ZONE", "Kiddush Cup Takeover!", ZONE_TABLE, "TABLE", None, None, EVT_SLOW_TABLE),
    SlowDownCardDef(9, "SLOW_54", 54, SLOW_SINGLE_ZONE, "SINGLE_ZONE", "Out of Shabbat Candles!", ZONE_TABLE, "TABLE", None, None, EVT_SLOW_TABLE),
    SlowDownCardDef(10, "SLOW_55", 55, SLOW_SINGLE_ZONE, "SINGLE_ZONE", "Wrong Tablecloth Size!", ZONE_TABLE, "TABLE", None, None, EVT_SLOW_TABLE),
    # Upstairs (4)
    SlowDownCardDef(11, "SLOW_56", 56, SLOW_SINGLE_ZONE, "SINGLE_ZONE", "Diaper Detour!", ZONE_UPSTAIRS, "UPSTAIRS", None, None, EVT_SLOW_UPSTAIRS),
    SlowDownCardDef(12, "SLOW_57", 57, SLOW_SINGLE_ZONE, "SINGLE_ZONE", "Bath-Time Escape Artist!", ZONE_UPSTAIRS, "UPSTAIRS", None, None, EVT_SLOW_UPSTAIRS),
    SlowDownCardDef(13, "SLOW_58", 58, SLOW_SINGLE_ZONE, "SINGLE_ZONE", "“Not THAT Shirt!”", ZONE_UPSTAIRS, "UPSTAIRS", None, None, EVT_SLOW_UPSTAIRS),
    SlowDownCardDef(14, "SLOW_59", 59, SLOW_SINGLE_ZONE, "SINGLE_ZONE", "Surprise Book Pile", ZONE_UPSTAIRS, "UPSTAIRS", None, None, EVT_SLOW_UPSTAIRS),
    # Double Trouble (2)
    SlowDownCardDef(15, "SLOW_60", 60, SLOW_DOUBLE_TROUBLE, "DOUBLE_TROUBLE", "Challah Flour Trail!", None, None, (ZONE_KITCHEN, ZONE_DOWNSTAIRS), ("KITCHEN", "DOWNSTAIRS"), EVT_DOUBLE_KITCHEN_DOWNSTAIRS),
    SlowDownCardDef(16, "SLOW_61", 61, SLOW_DOUBLE_TROUBLE, "DOUBLE_TROUBLE", "Table-to-Upstairs Whirlwind!", None, None, (ZONE_TABLE, ZONE_UPSTAIRS), ("TABLE", "UPSTAIRS"), EVT_DOUBLE_TABLE_UPSTAIRS),
    # Time Flies (1)
    SlowDownCardDef(17, "SLOW_62", 62, SLOW_TIME_FLIES, "TIME_FLIES", "“Wait—Shabbat Is at WHAT Time?!”", None, None, None, None, EVT_TIME_FLIES),
)
SLOW_ID_TO_IDX: dict[str, int] = {s.id: s.idx for s in SLOW_DOWN_DECK}
TIME_FLIES_SLOW_IDX = 17

# ---------------------------------------------------------------------------
# 10 Clock Cards (cards 63..72) — exact order matching CLOCK_DECK in cards.ts
# ---------------------------------------------------------------------------

CLOCK_DECK: tuple[ClockCardDef, ...] = (
    ClockCardDef(0, "CLOCK_63", False, "Friday Afternoon"),
    ClockCardDef(1, "CLOCK_64", False, "Friday Afternoon"),
    ClockCardDef(2, "CLOCK_65", False, "Friday Afternoon"),
    ClockCardDef(3, "CLOCK_66", False, "Friday Afternoon"),
    ClockCardDef(4, "CLOCK_67", False, "Friday Afternoon"),
    ClockCardDef(5, "CLOCK_68", False, "Friday Afternoon"),
    ClockCardDef(6, "CLOCK_69", False, "Friday Afternoon"),
    ClockCardDef(7, "CLOCK_70", False, "Friday Afternoon"),
    ClockCardDef(8, "CLOCK_71", False, "Friday Afternoon"),
    ClockCardDef(9, "CLOCK_72", True, "Shabbat Begins!"),
)
CLOCK_ID_TO_IDX: dict[str, int] = {c.id: c.idx for c in CLOCK_DECK}
SHABBAT_BEGINS_CLOCK_IDX = 9

# ---------------------------------------------------------------------------
# Unified Physical Event Card Encoding (0..27)
#   0..9   -> TOOL_DECK[0..9]
#   10..27 -> SLOW_DOWN_DECK[0..17]
# ---------------------------------------------------------------------------

EVENT_CARD_COUNT = 28
TIME_FLIES_EVENT_CARD = 10 + TIME_FLIES_SLOW_IDX  # 27

EVENT_CARD_CATEGORY: tuple[str, ...] = tuple(
    "TOOL" if c < 10 else "SLOW_DOWN" for c in range(EVENT_CARD_COUNT)
)
EVENT_CARD_ID: tuple[str, ...] = tuple(
    TOOL_DECK[c].id if c < 10 else SLOW_DOWN_DECK[c - 10].id
    for c in range(EVENT_CARD_COUNT)
)
EVENT_CARD_TITLE: tuple[str, ...] = tuple(
    TOOL_DECK[c].title if c < 10 else SLOW_DOWN_DECK[c - 10].title
    for c in range(EVENT_CARD_COUNT)
)
EVENT_CARD_TYPE: tuple[int, ...] = tuple(
    TOOL_DECK[c].kind if c < 10 else SLOW_DOWN_DECK[c - 10].event_type
    for c in range(EVENT_CARD_COUNT)
)
EVENT_CARD_ID_TO_INT: dict[str, int] = {cid: i for i, cid in enumerate(EVENT_CARD_ID)}

# Verify total physical deck is exactly 72 printed cards
TOTAL_PRINTED_CARDS = (
    len(HELPER_DEFS)
    + len(ROOM_DECK)
    + len(CHORE_DECK)
    + len(TOOL_DECK)
    + len(SLOW_DOWN_DECK)
    + len(CLOCK_DECK)
)
assert TOTAL_PRINTED_CARDS == 72, f"Expected 72 printed cards, got {TOTAL_PRINTED_CARDS}"
