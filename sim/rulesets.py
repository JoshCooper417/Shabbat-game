"""Declarative RuleSet & House Rules presets for Preparing for Shabbat.

Cleanly separates shared Core House Rules (identical across Beginner, Standard,
and Hard) from per-difficulty setup parameters, while compiling into a single
flat frozen RuleSet dataclass for O(1) engine attribute access.
"""

from __future__ import annotations

from dataclasses import asdict, dataclass, replace
from typing import Any, Literal

from sim.cards import DIFFICULTY_CONFIGS, DifficultyId

FrictionTier = Literal["TIER_0", "TIER_0_5", "TIER_1"]
RefillTiming = Literal["IMMEDIATE", "END_OF_TURN"]
ZoneOverflowRule = Literal["NONE", "CLOCK_FLIP", "EXTRA_EVENT", "NEXT_CLEAR_SCAN"]
CleanHouseWin = Literal["NONE", "NO_BLOCKED", "MAX_1_BLOCKED"]
ReshufflePenalty = Literal["NONE", "CLOCK_FLIP", "BONUS_SLOWDOWN"]
PriorityLeftmostRule = Literal["NONE", "EOR_EXTRA_EVENT", "EOR_CLOCK_FLIP"]

FRICTION_TIER_SCORE: dict[FrictionTier, float] = {
    "TIER_0": 0.0,
    "TIER_0_5": 0.5,
    "TIER_1": 1.0,
}


@dataclass(frozen=True, slots=True)
class DifficultySetup:
    """Per-difficulty numeric setup parameters (Tier 0)."""

    total_chores: int
    clock_length: int
    starting_clutter_slots: tuple[int, ...]
    starting_blocked_slots: tuple[int, ...] = ()
    setup_slowdown_flips: int = 0
    box_time_flies: bool = False
    chore_row_target: int = 4
    starting_toolbox_count: int = 2
    event_deck_tool_count: int = 4
    max_aviel_in_play: int = 3


@dataclass(frozen=True, slots=True)
class CoreHouseRules:
    """Shared House Rules applied uniformly across Beginner, Standard, and Hard."""

    name: str
    summary_bullets: tuple[str, ...] = ()
    friction_tier: FrictionTier = "TIER_0"
    card_divergence_note: str | None = None

    # Shared structural setup/flow modifiers
    refill_timing: RefillTiming = "IMMEDIATE"
    toolbox_cap: int | None = None
    helpers_start_together_slot: int | None = None

    # Threat & Pacing Mechanics (Tier 0 / Tier 0.5)
    zone_blocked_lockout: bool = False
    max_blocked_meltdown: int | None = None
    zone_overflow_rule: ZoneOverflowRule = "NONE"
    clean_house_to_win: CleanHouseWin = "NONE"
    errand_carry_limit: int | None = None
    event_draw_on_clock_remaining: int | None = None
    extra_event_on_mekimi_turn: bool = False
    end_of_round_blocked_tax_threshold: int | None = None
    reshuffle_penalty: ReshufflePenalty = "NONE"

    # Fun-Amplifying / Positive-Agency Mechanics (Tier 0 — zero tokens!)
    telegraphed_next_event: bool = False
    priority_leftmost_mission: PriorityLeftmostRule = "NONE"

    # Unlock-Gated Minor Card Override (Tier 1)
    blocked_stops_movement: bool = False


@dataclass(frozen=True, slots=True)
class RuleSet:
    """Resolved, flat frozen RuleSet consumed directly by the engine & solver."""

    name: str = "v3_official"
    difficulty: DifficultyId = "STANDARD"
    summary_bullets: tuple[str, ...] = ()
    friction_tier: FrictionTier = "TIER_0"
    card_divergence_note: str | None = None

    # Setup & Numeric Scaling (Tier 0 — per difficulty mode)
    total_chores: int = 13
    chore_row_target: int = 4
    refill_timing: RefillTiming = "IMMEDIATE"
    clock_length: int = 6
    starting_clutter_slots: tuple[int, ...] = (1, 7)
    starting_blocked_slots: tuple[int, ...] = ()
    setup_slowdown_flips: int = 0
    starting_toolbox_count: int = 2
    event_deck_tool_count: int = 4
    max_aviel_in_play: int = 3
    toolbox_cap: int | None = None
    box_time_flies: bool = False
    helpers_start_together_slot: int | None = None

    # Threat & Pacing Mechanics (Tier 0 / Tier 0.5)
    zone_blocked_lockout: bool = False
    max_blocked_meltdown: int | None = None
    zone_overflow_rule: ZoneOverflowRule = "NONE"
    clean_house_to_win: CleanHouseWin = "NONE"
    errand_carry_limit: int | None = None
    event_draw_on_clock_remaining: int | None = None
    extra_event_on_mekimi_turn: bool = False
    end_of_round_blocked_tax_threshold: int | None = None
    reshuffle_penalty: ReshufflePenalty = "NONE"

    # Fun-Amplifying / Positive-Agency Mechanics (Tier 0 — zero tokens!)
    telegraphed_next_event: bool = False
    priority_leftmost_mission: PriorityLeftmostRule = "NONE"

    # Unlock-Gated Minor Card Override (Tier 1)
    blocked_stops_movement: bool = False

    def __post_init__(self) -> None:
        if not (1 <= self.total_chores <= 18):
            raise ValueError(f"total_chores must be in 1..18, got {self.total_chores}")
        if not (1 <= self.chore_row_target <= 18):
            raise ValueError(f"chore_row_target must be in 1..18, got {self.chore_row_target}")
        if not (1 <= self.clock_length <= 10):
            raise ValueError(f"clock_length must be in 1..10, got {self.clock_length}")
        if not (0 <= self.max_aviel_in_play <= 3):
            raise ValueError(f"max_aviel_in_play must be in 0..3, got {self.max_aviel_in_play}")
        available_tools = 7 + self.max_aviel_in_play
        if self.starting_toolbox_count < 0 or self.event_deck_tool_count < 0:
            raise ValueError("Tool counts must be non-negative")
        if self.starting_toolbox_count + self.event_deck_tool_count > available_tools:
            raise ValueError(
                f"starting_toolbox_count ({self.starting_toolbox_count}) + "
                f"event_deck_tool_count ({self.event_deck_tool_count}) exceeds "
                f"available tools ({available_tools} with max_aviel_in_play={self.max_aviel_in_play})"
            )
        if self.toolbox_cap is not None and self.toolbox_cap < self.starting_toolbox_count:
            raise ValueError(
                f"toolbox_cap ({self.toolbox_cap}) < starting_toolbox_count ({self.starting_toolbox_count})"
            )
        if self.setup_slowdown_flips < 0:
            raise ValueError("setup_slowdown_flips must be >= 0")
        if self.errand_carry_limit is not None and self.errand_carry_limit < 1:
            raise ValueError("errand_carry_limit must be >= 1 or None")
        if self.max_blocked_meltdown is not None and not (1 <= self.max_blocked_meltdown <= 9):
            raise ValueError("max_blocked_meltdown must be in 1..9 or None")
        if self.helpers_start_together_slot is not None and not (0 <= self.helpers_start_together_slot <= 8):
            raise ValueError("helpers_start_together_slot must be in 0..8 or None")
        for s in self.starting_clutter_slots:
            if not (0 <= s <= 8):
                raise ValueError(f"Invalid starting_clutter_slot: {s}")
        for s in self.starting_blocked_slots:
            if not (0 <= s <= 8):
                raise ValueError(f"Invalid starting_blocked_slot: {s}")

    @property
    def tier_friction_score(self) -> float:
        return FRICTION_TIER_SCORE[self.friction_tier]

    @property
    def initial_tool_pool(self) -> tuple[int, int, int]:
        """Initial eligible Tool pool (Ice Coffee, Snack Summons, Cousin Aviel)."""
        return (4, 3, self.max_aviel_in_play)

    @property
    def active_house_rule_bullets(self) -> tuple[str, ...]:
        """Human-readable active House Rules bullets (uses summary_bullets if provided, else auto-describes)."""
        if self.summary_bullets:
            return self.summary_bullets
        bullets: list[str] = []
        if self.zone_blocked_lockout:
            bullets.append("Zone Lockout: A Zone is closed for all Missions while ANY room of that Zone is Red Blocked.")
        if self.max_blocked_meltdown is not None:
            bullets.append(f"Balagan Meltdown: Lose immediately if {self.max_blocked_meltdown}+ rooms are simultaneously Red Blocked.")
        if self.zone_overflow_rule == "CLOCK_FLIP":
            bullets.append("Zone Overflow: If all rooms in a Slow-Down's Zone are already Blocked, flip 1 Clock card.")
        elif self.zone_overflow_rule == "EXTRA_EVENT":
            bullets.append("Zone Overflow: If all rooms in a Slow-Down's Zone are already Blocked, flip 1 extra Event card.")
        elif self.zone_overflow_rule == "NEXT_CLEAR_SCAN":
            bullets.append("Zone Overflow: If all rooms in a Slow-Down's Zone are already Blocked, hit the next non-Blocked room on the board.")
        if self.clean_house_to_win == "NO_BLOCKED":
            bullets.append("Clean-House Finish: Must have 0 Red Blocked rooms (plus all Missions done) to win.")
        elif self.clean_house_to_win == "MAX_1_BLOCKED":
            bullets.append("Clean-House Finish: Must have at most 1 Red Blocked room (plus all Missions done) to win.")
        if self.errand_carry_limit is not None:
            bullets.append(f"Carry Limit: Each Helper can carry at most {self.errand_carry_limit} Errand at a time.")
        if self.event_draw_on_clock_remaining is not None:
            bullets.append(f"Friday Crunch: Draw 2 Events per turn when <= {self.event_draw_on_clock_remaining} Clock cards remain unflipped.")
        if self.extra_event_on_mekimi_turn:
            bullets.append("Mekimi Double-Event: Draw 2 Event cards at the end of Mekimi's turn.")
        if self.end_of_round_blocked_tax_threshold is not None:
            bullets.append(f"Blocked Tax: At End of Round, if {self.end_of_round_blocked_tax_threshold}+ rooms are Blocked, flip 1 extra Clock card.")
        if self.reshuffle_penalty == "CLOCK_FLIP":
            bullets.append("Reshuffle Penalty: Whenever the Event Deck reshuffles, flip 1 Clock card (keep playing the round).")
        elif self.reshuffle_penalty == "BONUS_SLOWDOWN":
            bullets.append("Reshuffle Penalty: Whenever the Event Deck reshuffles, draw 1 bonus Event card.")
        if self.telegraphed_next_event:
            bullets.append("Friday Forecast: Keep the top card of the Event Deck face-up.")
        if self.priority_leftmost_mission == "EOR_CLOCK_FLIP":
            bullets.append("Priority Mission: Push the leftmost Mission forward each round; if still untouched at End of Round, flip 1 extra Clock card.")
        elif self.priority_leftmost_mission == "EOR_EXTRA_EVENT":
            bullets.append("Priority Mission: Push the leftmost Mission forward each round; if still untouched at End of Round, draw 1 extra Event.")
        if self.refill_timing == "END_OF_TURN":
            bullets.append("End-of-Turn Refill: Refill the Mission Row only at the end of each Helper's turn.")
        if self.toolbox_cap is not None:
            bullets.append(f"Toolbox Cap: Family Toolbox holds at most {self.toolbox_cap} Tools (overflow goes to Event Discard).")
        if self.blocked_stops_movement:
            bullets.append("Blocked Traps Movement: You cannot Walk or Crawl out of a Red Blocked room until it is unblocked.")
        if self.starting_blocked_slots:
            bullets.append(f"Active Starting Mess: Slots {list(self.starting_blocked_slots)} start Red Blocked.")
        if self.setup_slowdown_flips > 0:
            bullets.append(f"Setup Mess: Flip {self.setup_slowdown_flips} Slow-Down card(s) onto the house during setup.")
        if self.max_aviel_in_play < 3:
            bullets.append(f"Cousin Aviel Cap: Only {self.max_aviel_in_play} Cousin Aviel card(s) in the Tool pool.")
        if self.helpers_start_together_slot is not None:
            bullets.append(f"Family Huddle: All 4 Helpers start together in slot {self.helpers_start_together_slot}.")
        return tuple(bullets)

    @classmethod
    def from_core_and_setup(
        cls,
        core: CoreHouseRules,
        setup: DifficultySetup,
        difficulty: DifficultyId,
    ) -> RuleSet:
        return cls(
            name=core.name,
            difficulty=difficulty,
            summary_bullets=core.summary_bullets,
            friction_tier=core.friction_tier,
            card_divergence_note=core.card_divergence_note,
            total_chores=setup.total_chores,
            chore_row_target=setup.chore_row_target,
            refill_timing=core.refill_timing,
            clock_length=setup.clock_length,
            starting_clutter_slots=setup.starting_clutter_slots,
            starting_blocked_slots=setup.starting_blocked_slots,
            setup_slowdown_flips=setup.setup_slowdown_flips,
            starting_toolbox_count=setup.starting_toolbox_count,
            event_deck_tool_count=setup.event_deck_tool_count,
            max_aviel_in_play=setup.max_aviel_in_play,
            toolbox_cap=core.toolbox_cap,
            box_time_flies=setup.box_time_flies,
            helpers_start_together_slot=core.helpers_start_together_slot,
            zone_blocked_lockout=core.zone_blocked_lockout,
            max_blocked_meltdown=core.max_blocked_meltdown,
            zone_overflow_rule=core.zone_overflow_rule,
            clean_house_to_win=core.clean_house_to_win,
            errand_carry_limit=core.errand_carry_limit,
            event_draw_on_clock_remaining=core.event_draw_on_clock_remaining,
            extra_event_on_mekimi_turn=core.extra_event_on_mekimi_turn,
            end_of_round_blocked_tax_threshold=core.end_of_round_blocked_tax_threshold,
            reshuffle_penalty=core.reshuffle_penalty,
            telegraphed_next_event=core.telegraphed_next_event,
            priority_leftmost_mission=core.priority_leftmost_mission,
            blocked_stops_movement=core.blocked_stops_movement,
        )

    def with_overrides(self, **kwargs: Any) -> RuleSet:
        return replace(self, **kwargs)

    def to_dict(self) -> dict[str, Any]:
        d = asdict(self)
        d["summary_bullets"] = list(self.summary_bullets)
        d["starting_clutter_slots"] = list(self.starting_clutter_slots)
        d["starting_blocked_slots"] = list(self.starting_blocked_slots)
        return d

    @classmethod
    def from_dict(cls, data: dict[str, Any]) -> RuleSet:
        d = dict(data)
        if "summary_bullets" in d and d["summary_bullets"] is not None:
            d["summary_bullets"] = tuple(d["summary_bullets"])
        if "starting_clutter_slots" in d and d["starting_clutter_slots"] is not None:
            d["starting_clutter_slots"] = tuple(int(x) for x in d["starting_clutter_slots"])
        if "starting_blocked_slots" in d and d["starting_blocked_slots"] is not None:
            d["starting_blocked_slots"] = tuple(int(x) for x in d["starting_blocked_slots"])
        return cls(**d)


@dataclass(frozen=True, slots=True)
class RuleSetFamily:
    """Pairs shared CoreHouseRules with Beginner / Standard / Hard DifficultySetups."""

    core: CoreHouseRules
    beginner: DifficultySetup
    standard: DifficultySetup
    hard: DifficultySetup

    def for_difficulty(self, difficulty: DifficultyId) -> RuleSet:
        if difficulty == "BEGINNER":
            return RuleSet.from_core_and_setup(self.core, self.beginner, "BEGINNER")
        if difficulty == "STANDARD":
            return RuleSet.from_core_and_setup(self.core, self.standard, "STANDARD")
        if difficulty == "HARD":
            return RuleSet.from_core_and_setup(self.core, self.hard, "HARD")
        raise ValueError(f"Unknown difficulty: {difficulty}")


def _setup_from_official_config(difficulty: DifficultyId) -> DifficultySetup:
    cfg = DIFFICULTY_CONFIGS[difficulty]
    return DifficultySetup(
        total_chores=cfg.total_chores,
        clock_length=cfg.clock_length,
        starting_clutter_slots=cfg.starting_clutter_slots,
        starting_blocked_slots=(),
        setup_slowdown_flips=0,
        box_time_flies=cfg.box_time_flies,
        chore_row_target=cfg.chore_row_target,
        starting_toolbox_count=2,
        event_deck_tool_count=4,
        max_aviel_in_play=3,
    )


V3_OFFICIAL_CORE = CoreHouseRules(
    name="v3_official",
    summary_bullets=(),
    friction_tier="TIER_0",
    card_divergence_note=None,
)

V3_OFFICIAL_FAMILY = RuleSetFamily(
    core=V3_OFFICIAL_CORE,
    beginner=_setup_from_official_config("BEGINNER"),
    standard=_setup_from_official_config("STANDARD"),
    hard=_setup_from_official_config("HARD"),
)

V3_OFFICIAL_BEGINNER: RuleSet = V3_OFFICIAL_FAMILY.for_difficulty("BEGINNER")
V3_OFFICIAL_STANDARD: RuleSet = V3_OFFICIAL_FAMILY.for_difficulty("STANDARD")
V3_OFFICIAL_HARD: RuleSet = V3_OFFICIAL_FAMILY.for_difficulty("HARD")

# ---------------------------------------------------------------------------
# Wave-1 Approved Candidate RuleSet Families (sim/runs/wave1/proposals.json)
# ---------------------------------------------------------------------------

FORECAST_ZONE_LOCKOUT_FAMILY = RuleSetFamily(
    core=CoreHouseRules(
        name="forecast_zone_lockout",
        summary_bullets=(
            "Zone Lockout: While any room in a Zone is Red Blocked, no Missions (Team Chores, Pick Ups, or Deliveries) can be done in that Zone.",
            "Friday Forecast: Keep the top card of the Event Deck face-up so everyone can see the next Event coming.",
        ),
        friction_tier="TIER_0_5",
        card_divergence_note=(
            "Adds one table-wide Zone readiness gate beyond room/mission reminder text "
            "(printed cards describe the room you stand in; Zone Lockout requires 0 Red Blocked rooms "
            "in that Zone to do Missions there—walking, Free Handoffs, and Tools still work normally)."
        ),
        zone_blocked_lockout=True,
        telegraphed_next_event=True,
    ),
    beginner=DifficultySetup(
        total_chores=10,
        clock_length=7,
        starting_clutter_slots=(4,),
        box_time_flies=True,
    ),
    standard=DifficultySetup(
        total_chores=12,
        clock_length=6,
        starting_clutter_slots=(1, 7),
        box_time_flies=False,
    ),
    hard=DifficultySetup(
        total_chores=14,
        clock_length=6,
        starting_clutter_slots=(1, 7),
        box_time_flies=False,
    ),
)

SHABBAT_READY_HOUSE_FAMILY = RuleSetFamily(
    core=CoreHouseRules(
        name="shabbat_ready_house",
        summary_bullets=(
            "Shabbat-Ready House: You only win once all Missions are done AND 0 Red Blocked rooms remain (keep playing until the house is clear!).",
            "Balagan Spillover: If all rooms in a Slow-Down's Zone are already Red Blocked, apply that Slow-Down to the whole board instead.",
            "One Errand at a Time: Each Helper can carry at most 1 Errand card at a time.",
        ),
        friction_tier="TIER_0",
        card_divergence_note=None,
        zone_overflow_rule="NEXT_CLEAR_SCAN",
        clean_house_to_win="NO_BLOCKED",
        errand_carry_limit=1,
    ),
    beginner=DifficultySetup(
        total_chores=10,
        clock_length=8,
        starting_clutter_slots=(4,),
        box_time_flies=True,
    ),
    standard=DifficultySetup(
        total_chores=13,
        clock_length=7,
        starting_clutter_slots=(1, 7),
        box_time_flies=False,
    ),
    hard=DifficultySetup(
        total_chores=15,
        clock_length=7,
        starting_clutter_slots=(1, 7),
        box_time_flies=False,
    ),
)

PRIORITY_FRIDAY_RUSH_FAMILY = RuleSetFamily(
    core=CoreHouseRules(
        name="priority_friday_rush",
        summary_bullets=(
            "Priority Mission: At the start of each round, push the leftmost Mission card slightly forward; if it is still in the Mission Row at End of Round, flip 1 extra Clock card.",
            "Friday Crunch: While 2 or fewer face-down Clock cards remain, draw 2 Event cards at the end of every Helper's turn.",
            "Zone Overflow: If all rooms in a Slow-Down's Zone are already Red Blocked, flip 1 Clock card instead (keep playing the current round).",
        ),
        friction_tier="TIER_0",
        card_divergence_note=None,
        zone_overflow_rule="CLOCK_FLIP",
        event_draw_on_clock_remaining=2,
        priority_leftmost_mission="EOR_CLOCK_FLIP",
    ),
    beginner=DifficultySetup(
        total_chores=10,
        clock_length=7,
        starting_clutter_slots=(4,),
        box_time_flies=True,
    ),
    standard=DifficultySetup(
        total_chores=13,
        clock_length=6,
        starting_clutter_slots=(1, 7),
        box_time_flies=False,
    ),
    hard=DifficultySetup(
        total_chores=15,
        clock_length=6,
        starting_clutter_slots=(1, 7),
        box_time_flies=False,
    ),
)

BALAGAN_SUNSET_TAX_FAMILY = RuleSetFamily(
    core=CoreHouseRules(
        name="balagan_sunset_tax",
        summary_bullets=(
            "Balagan Tax: At the end of each round, if 3 or more rooms are Red Blocked, flip 1 extra Clock card.",
            "3-Card Mission Row: Keep only 3 face-up cards in the Mission Row instead of 4.",
        ),
        friction_tier="TIER_0",
        card_divergence_note=None,
        end_of_round_blocked_tax_threshold=3,
    ),
    beginner=DifficultySetup(
        total_chores=10,
        clock_length=8,
        starting_clutter_slots=(4,),
        box_time_flies=True,
        chore_row_target=3,
    ),
    standard=DifficultySetup(
        total_chores=13,
        clock_length=7,
        starting_clutter_slots=(1, 7),
        box_time_flies=False,
        chore_row_target=3,
    ),
    hard=DifficultySetup(
        total_chores=15,
        clock_length=7,
        starting_clutter_slots=(1, 7),
        box_time_flies=False,
        chore_row_target=3,
    ),
)

# ---------------------------------------------------------------------------
# Wave-2 Approved Finalist RuleSet Families (sim/runs/wave2/proposals.json)
# ---------------------------------------------------------------------------

FORECAST_BALAGAN_TAX_FAMILY = RuleSetFamily(
    core=CoreHouseRules(
        name="forecast_balagan_tax",
        summary_bullets=(
            "Friday Forecast: Keep the top card of the Event Deck face-up so the whole family can see what's coming next.",
            "Balagan Sunset Tax: At the end of each round, if 3 or more rooms are Red Blocked, flip 1 extra Clock card.",
        ),
        friction_tier="TIER_0",
        card_divergence_note=None,
        end_of_round_blocked_tax_threshold=3,
        telegraphed_next_event=True,
    ),
    beginner=DifficultySetup(
        total_chores=10,
        clock_length=7,
        starting_clutter_slots=(4,),
        box_time_flies=True,
    ),
    standard=DifficultySetup(
        total_chores=13,
        clock_length=6,
        starting_clutter_slots=(1, 7),
        box_time_flies=False,
    ),
    hard=DifficultySetup(
        total_chores=15,
        clock_length=6,
        starting_clutter_slots=(1, 7),
        box_time_flies=False,
    ),
)

FORECAST_ZONE_LOCKOUT_V2_FAMILY = RuleSetFamily(
    core=CoreHouseRules(
        name="forecast_zone_lockout_v2",
        summary_bullets=(
            "Zone Lockout: While any room in a Zone is Red Blocked, nobody can do Missions (Team Chores, Pick Ups, or Deliveries) in that Zone.",
            "Friday Forecast: Keep the top card of the Event Deck face-up so the whole family can see what's coming next.",
        ),
        friction_tier="TIER_0_5",
        card_divergence_note=(
            "Adds one table-wide Zone readiness gate beyond room/mission reminder text "
            "(printed cards describe the room you stand in; Zone Lockout requires 0 Red Blocked rooms "
            "in that Zone to do Missions there—walking, Free Handoffs, and Tools still work normally)."
        ),
        zone_blocked_lockout=True,
        telegraphed_next_event=True,
    ),
    beginner=DifficultySetup(
        total_chores=10,
        clock_length=8,
        starting_clutter_slots=(4,),
        box_time_flies=True,
    ),
    standard=DifficultySetup(
        total_chores=14,
        clock_length=6,
        starting_clutter_slots=(1, 7),
        box_time_flies=False,
    ),
    hard=DifficultySetup(
        total_chores=15,
        clock_length=6,
        starting_clutter_slots=(1, 7),
        box_time_flies=False,
    ),
)

CRUNCH_BALAGAN_TAX_FAMILY = RuleSetFamily(
    core=CoreHouseRules(
        name="crunch_balagan_tax",
        summary_bullets=(
            "Balagan Sunset Tax: At the end of each round, if 3 or more rooms are Red Blocked, flip 1 extra Clock card.",
            "Friday Crunch: Once 2 or fewer face-down Clock cards remain, flip 2 Event cards at the end of every Helper's turn.",
        ),
        friction_tier="TIER_0",
        card_divergence_note=None,
        event_draw_on_clock_remaining=2,
        end_of_round_blocked_tax_threshold=3,
    ),
    beginner=DifficultySetup(
        total_chores=10,
        clock_length=8,
        starting_clutter_slots=(4,),
        box_time_flies=True,
    ),
    standard=DifficultySetup(
        total_chores=13,
        clock_length=7,
        starting_clutter_slots=(1, 7),
        box_time_flies=False,
    ),
    hard=DifficultySetup(
        total_chores=15,
        clock_length=7,
        starting_clutter_slots=(1, 7),
        box_time_flies=False,
    ),
)

# ---------------------------------------------------------------------------
# Wave-2 Finalist Verification Candidates (exact printed 10M/7C · 13M/6C · 15M/6C)
# ---------------------------------------------------------------------------

BALAGAN_TAX_1RULE_FAMILY = RuleSetFamily(
    core=CoreHouseRules(
        name="balagan_tax_1rule",
        summary_bullets=(
            "Balagan Sunset Tax: At the end of each round, if 3 or more rooms are Red Blocked, flip 1 extra Clock card.",
        ),
        friction_tier="TIER_0",
        card_divergence_note=None,
        end_of_round_blocked_tax_threshold=3,
    ),
    beginner=_setup_from_official_config("BEGINNER"),
    standard=_setup_from_official_config("STANDARD"),
    hard=_setup_from_official_config("HARD"),
)

ZONE_LOCKOUT_1RULE_FAMILY = RuleSetFamily(
    core=CoreHouseRules(
        name="zone_lockout_1rule",
        summary_bullets=(
            "Zone Lockout: While any room in a Zone is Red Blocked, nobody can do Missions (Team Chores, Pick Ups, or Deliveries) in that Zone.",
        ),
        friction_tier="TIER_0_5",
        card_divergence_note=(
            "Adds one table-wide Zone readiness gate beyond room/mission reminder text "
            "(printed cards describe the room you stand in; Zone Lockout requires 0 Red Blocked rooms "
            "in that Zone to do Missions there—walking, Free Handoffs, and Tools still work normally)."
        ),
        zone_blocked_lockout=True,
    ),
    beginner=_setup_from_official_config("BEGINNER"),
    standard=_setup_from_official_config("STANDARD"),
    hard=_setup_from_official_config("HARD"),
)

CRUNCH_BALAGAN_TAX_PRINTED_FAMILY = RuleSetFamily(
    core=CoreHouseRules(
        name="crunch_balagan_tax_printed",
        summary_bullets=(
            "Balagan Sunset Tax: At the end of each round, if 3 or more rooms are Red Blocked, flip 1 extra Clock card.",
            "Friday Crunch: Once 2 or fewer face-down Clock cards remain, flip 2 Event cards at the end of every Helper's turn.",
        ),
        friction_tier="TIER_0",
        card_divergence_note=None,
        event_draw_on_clock_remaining=2,
        end_of_round_blocked_tax_threshold=3,
    ),
    beginner=_setup_from_official_config("BEGINNER"),
    standard=_setup_from_official_config("STANDARD"),
    hard=_setup_from_official_config("HARD"),
)

FORECAST_LOCKOUT_TAX_FAMILY = RuleSetFamily(
    core=CoreHouseRules(
        name="forecast_lockout_tax",
        summary_bullets=(
            "Friday Forecast: Keep the top card of the Event Deck face-up so the whole family can see what's coming next.",
            "Zone Lockout: While any room in a Zone is Red Blocked, nobody can do Missions (Team Chores, Pick Ups, or Deliveries) in that Zone.",
            "Balagan Sunset Tax: At the end of each round, if 3 or more rooms are Red Blocked, flip 1 extra Clock card.",
        ),
        friction_tier="TIER_0_5",
        card_divergence_note=(
            "Adds one table-wide Zone readiness gate beyond room/mission reminder text "
            "(printed cards describe the room you stand in; Zone Lockout requires 0 Red Blocked rooms "
            "in that Zone to do Missions there—walking, Free Handoffs, and Tools still work normally)."
        ),
        zone_blocked_lockout=True,
        end_of_round_blocked_tax_threshold=3,
        telegraphed_next_event=True,
    ),
    beginner=_setup_from_official_config("BEGINNER"),
    standard=_setup_from_official_config("STANDARD"),
    hard=_setup_from_official_config("HARD"),
)

RULESET_REGISTRY: dict[str, RuleSetFamily] = {
    "v3_official": V3_OFFICIAL_FAMILY,
    "forecast_zone_lockout": FORECAST_ZONE_LOCKOUT_FAMILY,
    "shabbat_ready_house": SHABBAT_READY_HOUSE_FAMILY,
    "priority_friday_rush": PRIORITY_FRIDAY_RUSH_FAMILY,
    "balagan_sunset_tax": BALAGAN_SUNSET_TAX_FAMILY,
    "forecast_balagan_tax": FORECAST_BALAGAN_TAX_FAMILY,
    "forecast_zone_lockout_v2": FORECAST_ZONE_LOCKOUT_V2_FAMILY,
    "crunch_balagan_tax": CRUNCH_BALAGAN_TAX_FAMILY,
    "balagan_tax_1rule": BALAGAN_TAX_1RULE_FAMILY,
    "zone_lockout_1rule": ZONE_LOCKOUT_1RULE_FAMILY,
    "crunch_balagan_tax_printed": CRUNCH_BALAGAN_TAX_PRINTED_FAMILY,
    "forecast_lockout_tax": FORECAST_LOCKOUT_TAX_FAMILY,
}


def register_ruleset(family: RuleSetFamily) -> None:
    """Register a named RuleSetFamily for CLI and simulation lookups."""
    RULESET_REGISTRY[family.core.name] = family


def get_ruleset(name: str = "v3_official", difficulty: DifficultyId = "STANDARD") -> RuleSet:
    """Resolve a registered ruleset name + difficulty into a flat RuleSet."""
    if name not in RULESET_REGISTRY:
        available = ", ".join(sorted(RULESET_REGISTRY))
        raise KeyError(f"Unknown ruleset '{name}'. Registered: {available}")
    return RULESET_REGISTRY[name].for_difficulty(difficulty)


def list_rulesets() -> list[str]:
    return sorted(RULESET_REGISTRY)
