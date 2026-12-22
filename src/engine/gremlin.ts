import {
  CHORE_DECK,
  CLOCK_DECK,
  HELPER_DEFS,
  ROOM_DECK,
  SEAT_ORDER,
  SLOW_DOWN_DECK,
  TOOL_DECK,
  ZONE_META,
} from '../data/cards';
import { getOrthogonalNeighbors, mulberry32, shuffleWithRng } from './helpers';
import {
  ActionCandidate,
  ChoreCardDef,
  ClockCard,
  DisabledActionHint,
  EventEffectNote,
  HelperId,
  HelperState,
  LegalMove,
  LogEntry,
  PendingSubstep,
  RoomCardDef,
  RoomSlot,
  SlowDownCardDef,
  ToolCardDef,
  ToolKind,
  ZoneId,
} from './types';

const ALL_ZONES: readonly ZoneId[] = ['KITCHEN', 'DOWNSTAIRS', 'TABLE', 'UPSTAIRS'];

export type GremlinPhase =
  | 'TEAM_TURN'
  | 'TEAM_SUBSTEP'
  | 'GREMLIN_CURTAIN'
  | 'GREMLIN_TURN'
  | 'TEAM_CURTAIN'
  | 'TEAM_WIN'
  | 'GREMLIN_WIN';

export type GremlinLossReason = 'SHABBAT_CLOCK' | 'TOTAL_BALAGAN' | null;

export type GremlinControlMode = 'PASS_AND_PLAY' | 'TEAM_VS_AI' | 'GREMLIN_VS_AI';

export interface GremlinSetupOptions {
  seed?: number;
  totalMissions?: number; // Default 10 (dial 8 / 9 / 10 / 11, or 6..18)
  gremlinHelperId?: HelperId; // Optional manual override; random if omitted
  controlMode?: GremlinControlMode;
}

export interface GremlinPlayCandidate {
  cardIndex: number; // 0..2 in gremlinHand
  card: SlowDownCardDef;
  targetSlot: number; // 0..8
  roomName: string;
  actionCode: number; // cardIndex * 9 + targetSlot (matches GAZ1 0..26)
}

export interface GremlinGameState {
  seed: number;
  controlMode: GremlinControlMode;
  totalMissionsTarget: number;
  gremlinHelperId: HelperId;
  teamOrder: HelperId[]; // 3 Helpers in clockwise SEAT_ORDER skipping gremlinHelperId
  round: number;
  stepInRound: number; // 0..2 = Team helpers, 3..5 = Gremlin plays 1..3
  totalTurns: number;
  activeHelperId: HelperId; // Active Team helper during TEAM_TURN, or gremlinHelperId during GREMLIN_TURN
  actionsRemaining: number; // 2 per Team turn
  mommyFreeErrandUsed: boolean;
  gremlinPlaysRemaining: number; // 3 -> 2 -> 1 -> 0 during Gremlin turn
  phase: GremlinPhase;
  rooms: RoomSlot[]; // length 9
  boxedRooms: RoomCardDef[]; // length 3
  helpers: Record<HelperId, HelperState>; // Gremlin starts in Center (slot 4)
  choreRow: ChoreCardDef[]; // refills to 4
  choreDeck: ChoreCardDef[];
  doneChores: ChoreCardDef[];
  boxedChores: ChoreCardDef[];
  clockRow: ClockCard[]; // 6 cards (5 Friday Afternoon + Shabbat Begins!)
  boxedClockCards: ClockCard[]; // 4 boxed
  clockShields: ToolCardDef[];
  readyTools: ToolCardDef[]; // starts with 2, max 3 via Team Chore refills
  toolDeck: ToolCardDef[]; // starts with 8
  toolDiscard: ToolCardDef[];
  boxedTools: ToolCardDef[]; // spent Cousin Aviel shields
  gremlinHand: SlowDownCardDef[]; // 3 cards private hand
  gremlinDeck: SlowDownCardDef[]; // starts with 15
  gremlinDiscard: SlowDownCardDef[];
  boxedSlowDowns: SlowDownCardDef[]; // Time Flies after use
  pendingSubstep: PendingSubstep | null;
  lastNotes: EventEffectNote[];
  highlightedSlots: number[];
  lastActionNote: string | null;
  lossKind: GremlinLossReason;
  lossReason: string | null;
  log: LogEntry[];
  nextLogId: number;
}

function appendGremlinLog(
  state: GremlinGameState,
  kind: LogEntry['kind'],
  message: string,
  helperId?: HelperId,
): GremlinGameState {
  return {
    ...state,
    log: [
      ...state.log,
      { id: state.nextLogId, round: state.round, turn: state.totalTurns, helperId, kind, message },
    ],
    nextLogId: state.nextLogId + 1,
  };
}

function getHelperName(id: HelperId): string {
  return HELPER_DEFS[id].name;
}

function getTeamMatesInSlot(state: GremlinGameState, slotIndex: number, excludeId: HelperId): HelperId[] {
  return state.teamOrder.filter((id) => id !== excludeId && state.helpers[id].slotIndex === slotIndex);
}

function isAbbaGuardingSlot(state: GremlinGameState, slotIndex: number): boolean {
  if (state.gremlinHelperId === 'ABBA') return false;
  return state.helpers.ABBA.slotIndex === slotIndex && state.rooms[slotIndex].state === 'CLUTTERED';
}

function hasNaelClutteredBoost(state: GremlinGameState, slotIndex: number): boolean {
  if (state.gremlinHelperId === 'NAEL') return false;
  if (state.rooms[slotIndex].state !== 'CLUTTERED') return false;
  if (state.helpers.NAEL.slotIndex !== slotIndex) return false;
  const teamHere = state.teamOrder.filter((id) => state.helpers[id].slotIndex === slotIndex);
  return teamHere.length >= 2;
}

export function createGremlinGameState(options: GremlinSetupOptions = {}): GremlinGameState {
  const seed = options.seed ?? Math.floor(Math.random() * 1_000_000) + 1;
  const rng = mulberry32(seed);
  const totalMissions = Math.max(4, Math.min(CHORE_DECK.length, Math.round(options.totalMissions ?? 10)));
  const controlMode: GremlinControlMode = options.controlMode ?? 'PASS_AND_PLAY';

  // 1. Pick Gremlin randomly from all 4 Helpers (unless overridden)
  const gremlinHelperId: HelperId =
    options.gremlinHelperId ?? SEAT_ORDER[Math.floor(rng() * SEAT_ORDER.length)];
  const teamOrder = SEAT_ORDER.filter((id) => id !== gremlinHelperId);

  // 2. Build 3x3 House guaranteeing all 4 Zones, 2 starting Cluttered (Top-Center & Bottom-Center)
  const shuffledRooms = shuffleWithRng(ROOM_DECK, rng);
  const gridCards: RoomCardDef[] = shuffledRooms.slice(0, 9);
  const boxedRooms: RoomCardDef[] = shuffledRooms.slice(9);
  const presentZones = new Set(gridCards.map((c) => c.zone));
  const missingZone = ALL_ZONES.find((z) => !presentZones.has(z));
  if (missingZone) {
    const swapIdx = boxedRooms.findIndex((c) => c.zone === missingZone);
    if (swapIdx >= 0) {
      const displaced = gridCards[8];
      gridCards[8] = boxedRooms[swapIdx];
      boxedRooms[swapIdx] = displaced;
    }
  }
  const rooms: RoomSlot[] = gridCards.map((card, slotIndex) => ({
    slotIndex,
    card,
    state: slotIndex === 1 || slotIndex === 7 ? 'CLUTTERED' : 'CLEAR',
  }));

  // 3. Place Helpers: Gremlin in Center (slot 4), Team Shabbat in printed corners
  const helpers: Record<HelperId, HelperState> = {
    ABBA: {
      id: 'ABBA',
      slotIndex: gremlinHelperId === 'ABBA' ? 4 : HELPER_DEFS.ABBA.startSlot,
      carriedErrands: [],
    },
    NAEL: {
      id: 'NAEL',
      slotIndex: gremlinHelperId === 'NAEL' ? 4 : HELPER_DEFS.NAEL.startSlot,
      carriedErrands: [],
    },
    MOMMY: {
      id: 'MOMMY',
      slotIndex: gremlinHelperId === 'MOMMY' ? 4 : HELPER_DEFS.MOMMY.startSlot,
      carriedErrands: [],
    },
    MEKIMI: {
      id: 'MEKIMI',
      slotIndex: gremlinHelperId === 'MEKIMI' ? 4 : HELPER_DEFS.MEKIMI.startSlot,
      carriedErrands: [],
    },
  };

  // 4. Separate Tools (2 face-up, 8 in Tool Deck)
  const shuffledTools = shuffleWithRng(TOOL_DECK, rng);
  const readyTools = shuffledTools.slice(0, 2);
  const toolDeck = shuffledTools.slice(2);

  // 5. Separate Slow-Downs (all 18 in Gremlin Deck, draw 3 into private hand)
  const shuffledSlows = shuffleWithRng(SLOW_DOWN_DECK, rng);
  const gremlinHand = shuffledSlows.slice(0, 3);
  const gremlinDeck = shuffledSlows.slice(3);

  // 6. Deal Missions (default 10: 4 face-up, rest in Mission Deck, rest boxed)
  const shuffledChores = shuffleWithRng(CHORE_DECK, rng);
  const activeChores = shuffledChores.slice(0, totalMissions);
  const boxedChores = shuffledChores.slice(totalMissions);
  const choreRow = activeChores.slice(0, 4);
  const choreDeck = activeChores.slice(4);

  // 7. 6-card Shabbat Clock (5 Friday Afternoon + Shabbat Begins!, 4 boxed)
  const afternoonPool = CLOCK_DECK.filter((c) => !c.isShabbatBegins).map((c) => ({ ...c }));
  const shabbatBegins = CLOCK_DECK.find((c) => c.isShabbatBegins)!;
  const clockRow = [...afternoonPool.slice(0, 5), { ...shabbatBegins }];
  const boxedClockCards = afternoonPool.slice(5);

  const firstTeamHelper = teamOrder[0];
  return {
    seed,
    controlMode,
    totalMissionsTarget: totalMissions,
    gremlinHelperId,
    teamOrder,
    round: 1,
    stepInRound: 0,
    totalTurns: 1,
    activeHelperId: firstTeamHelper,
    actionsRemaining: 2,
    mommyFreeErrandUsed: false,
    gremlinPlaysRemaining: 0,
    phase: 'TEAM_TURN',
    rooms,
    boxedRooms,
    helpers,
    choreRow,
    choreDeck,
    doneChores: [],
    boxedChores,
    clockRow,
    boxedClockCards,
    clockShields: [],
    readyTools,
    toolDeck,
    toolDiscard: [],
    boxedTools: [],
    gremlinHand,
    gremlinDeck,
    gremlinDiscard: [],
    boxedSlowDowns: [],
    pendingSubstep: null,
    lastNotes: [],
    highlightedSlots: [],
    lastActionNote: `${getHelperName(gremlinHelperId)} is the Friday Balagan Gremlin! Team Shabbat (${teamOrder.map(getHelperName).join(', ')}) starts.`,
    lossKind: null,
    lossReason: null,
    log: [
      {
        id: 1,
        round: 1,
        turn: 1,
        kind: 'SETUP',
        message: `Balagan Gremlin game started (${totalMissions} Missions, 6 Clocks, 5-Blocked limit). Gremlin: ${getHelperName(gremlinHelperId)}.`,
      },
    ],
    nextLogId: 2,
  };
}

export function getGremlinTeamLegalMoves(state: GremlinGameState): LegalMove[] {
  if (state.phase !== 'TEAM_TURN' || state.actionsRemaining <= 0) return [];
  const activeId = state.activeHelperId;
  if (activeId === state.gremlinHelperId) return [];
  const currentSlot = state.helpers[activeId].slotIndex;

  if (activeId === 'MEKIMI') {
    return state.rooms
      .filter((r) => r.slotIndex !== currentSlot)
      .map((r) => ({
        targetSlot: r.slotIndex,
        kind: 'TURBO_CRAWL' as const,
        label: `Turbo Crawl → ${r.card.name}`,
        reason: 'Mekimi jumps straight into any room (1 Action).',
      }));
  }

  return getOrthogonalNeighbors(currentSlot).map((slot) => ({
    targetSlot: slot,
    kind: 'WALK' as const,
    label: `Walk → ${state.rooms[slot].card.name}`,
    reason: 'Move 1 room orthogonally (1 Action).',
  }));
}

export function getGremlinTeamActions(state: GremlinGameState): {
  legal: ActionCandidate[];
  disabledHints: DisabledActionHint[];
} {
  const legal: ActionCandidate[] = [];
  const disabledHints: DisabledActionHint[] = [];
  if (state.phase !== 'TEAM_TURN') return { legal, disabledHints };

  const activeId = state.activeHelperId;
  if (activeId === state.gremlinHelperId) return { legal, disabledHints };
  const activeHelper = state.helpers[activeId];
  const slot = activeHelper.slotIndex;
  const room = state.rooms[slot];
  const roomZone = room.card.zone;
  const matesHere = getTeamMatesInSlot(state, slot, activeId);
  const hasMateHere = matesHere.length > 0;
  const naelBoost = hasNaelClutteredBoost(state, slot);
  const isClear = room.state === 'CLEAR';
  const isCluttered = room.state === 'CLUTTERED';
  const isBlocked = room.state === 'BLOCKED';
  const canErrandHere = isClear || (isCluttered && activeId === 'MOMMY');
  const canTeamChoreHere = isClear || naelBoost;
  const hasAP = state.actionsRemaining > 0;
  const mommyHasFreeErrand = activeId === 'MOMMY' && !state.mommyFreeErrandUsed;

  // 1. Tidy / Unblock
  if (hasAP) {
    if (isCluttered) {
      legal.push({
        id: 'TIDY_CLUTTERED',
        type: 'TIDY_CLUTTERED',
        category: 'TIDY',
        label: `Tidy ${room.card.name}`,
        detail: 'Turn this Cluttered room upright to Clear (1 Action).',
      });
    } else if (isBlocked) {
      if (hasMateHere || activeId === 'ABBA') {
        legal.push({
          id: 'TIDY_BLOCKED',
          type: 'TIDY_BLOCKED',
          category: 'TIDY',
          label: `Unblock ${room.card.name}`,
          detail:
            activeId === 'ABBA' && !hasMateHere
              ? 'Abba Solo Cleanup flips this Blocked room to Clear alone.'
              : 'With 2+ Team Helpers here, flip this Blocked room to Clear.',
          bonusTag: activeId === 'ABBA' && !hasMateHere ? 'Solo Cleanup' : undefined,
        });
      } else {
        disabledHints.push({
          label: `Unblock ${room.card.name}`,
          reason: 'Needs 2+ Team Helpers here (or Abba alone).',
        });
      }
    }
  }

  // 2. Team Chores
  const toolboxFull = state.readyTools.length >= 3;
  const canRefillTool = !toolboxFull && (state.toolDeck.length > 0 || state.toolDiscard.length > 0);
  if (hasAP) {
    for (const chore of state.choreRow) {
      if (chore.type !== 'TEAM_CHORE' || chore.zone !== roomZone) continue;
      if (hasMateHere && canTeamChoreHere) {
        legal.push({
          id: `TEAM_${chore.id}`,
          type: 'TEAM_CHORE',
          category: 'CHORE',
          choreId: chore.id,
          cardImage: chore.frontImage,
          label: `Team Chore: ${chore.title}`,
          detail: canRefillTool
            ? '1 Action · Finish together and draw 1 Tool.'
            : toolboxFull
              ? '1 Action · Finish together (Toolbox full: 3/3).'
              : '1 Action · Finish together (no Tools left in deck).',
          bonusTag: naelBoost
            ? 'Learning Tower Power'
            : canRefillTool
              ? '+1 Tool Refill'
              : undefined,
        });
      } else {
        disabledHints.push({
          label: `Team Chore: ${chore.title}`,
          reason: !hasMateHere
            ? 'Needs a Team Shabbat teammate in this room.'
            : isBlocked
              ? 'Cannot finish Team Chores in a Blocked room.'
              : 'Tidy first (or team up with Nael here).',
        });
      }
    }
  }

  // 3. Errands
  if (hasAP || mommyHasFreeErrand) {
    const matchingPickups = state.choreRow.filter(
      (c) => c.type === 'ERRAND' && c.zone === roomZone,
    );
    const matchingDelivers = activeHelper.carriedErrands.filter((c) => c.endZone === roomZone);
    const mommyLegalErrandCount =
      mommyHasFreeErrand && canErrandHere ? matchingPickups.length + matchingDelivers.length : 0;
    const mommyBonusTag = mommyHasFreeErrand
      ? mommyLegalErrandCount > 1
        ? '1 FREE this turn · Errand Express'
        : 'FREE (1/turn) · Errand Express'
      : undefined;

    for (const errand of matchingPickups) {
      if (canErrandHere) {
        legal.push({
          id: `PICKUP_${errand.id}`,
          type: 'PICK_UP_ERRAND',
          category: 'ERRAND',
          isFree: mommyHasFreeErrand,
          choreId: errand.id,
          cardImage: errand.frontImage,
          label: `Pick Up: ${errand.title}`,
          detail: mommyHasFreeErrand
            ? mommyLegalErrandCount > 1
              ? `0 Actions for your 1st Errand this turn (any 2nd costs 1 Action) · Carry ${ZONE_META[errand.zone].shortName} → ${ZONE_META[errand.endZone!].shortName}.`
              : `0 Actions (1 free/turn) · Carry ${ZONE_META[errand.zone].shortName} → ${ZONE_META[errand.endZone!].shortName}.`
            : `1 Action · Carry ${ZONE_META[errand.zone].shortName} → ${ZONE_META[errand.endZone!].shortName}.`,
          bonusTag: mommyBonusTag,
        });
      } else if (hasAP) {
        disabledHints.push({
          label: `Pick Up: ${errand.title}`,
          reason: isBlocked
            ? 'Cannot Pick Up Errands in a Red Blocked room.'
            : 'Room is Cluttered — Tidy it first (or Mommy can Pick Up in Cluttered rooms).',
        });
      }
    }
    for (const carried of matchingDelivers) {
      if (canErrandHere) {
        legal.push({
          id: `DELIVER_${carried.id}`,
          type: 'DELIVER_ERRAND',
          category: 'ERRAND',
          isFree: mommyHasFreeErrand,
          choreId: carried.id,
          cardImage: carried.frontImage,
          label: `Deliver: ${carried.title}`,
          detail: mommyHasFreeErrand
            ? mommyLegalErrandCount > 1
              ? '0 Actions for your 1st Errand this turn (any 2nd costs 1 Action) · Move to Done Pile.'
              : '0 Actions (1 free/turn) · Move this carried Errand to the Done Pile.'
            : '1 Action · Move this carried Errand to the Done Pile.',
          bonusTag: mommyBonusTag,
        });
      } else if (hasAP) {
        disabledHints.push({
          label: `Deliver: ${carried.title}`,
          reason: isBlocked
            ? 'Cannot Deliver Errands in a Red Blocked room.'
            : 'Room is Cluttered — Tidy it first (or Mommy can Deliver in Cluttered rooms).',
        });
      }
    }
  }

  // 4. Free Handoff (Team Helpers only)
  if (hasMateHere) {
    for (const mateId of matesHere) {
      for (const carried of activeHelper.carriedErrands) {
        legal.push({
          id: `GIVE_${carried.id}_TO_${mateId}`,
          type: 'GIVE_ERRAND',
          category: 'HANDOFF',
          isFree: true,
          choreId: carried.id,
          targetHelperId: mateId,
          cardImage: carried.frontImage,
          label: `Give "${carried.title}" to ${getHelperName(mateId)}`,
          detail: 'Free Handoff (0 Actions).',
          bonusTag: 'FREE Handoff',
        });
      }
      for (const carried of state.helpers[mateId].carriedErrands) {
        legal.push({
          id: `TAKE_${carried.id}_FROM_${mateId}`,
          type: 'TAKE_ERRAND',
          category: 'HANDOFF',
          isFree: true,
          choreId: carried.id,
          targetHelperId: mateId,
          cardImage: carried.frontImage,
          label: `Take "${carried.title}" from ${getHelperName(mateId)}`,
          detail: 'Free Handoff (0 Actions).',
          bonusTag: 'FREE Handoff',
        });
      }
    }
  }

  // 5. Household Tools (Snack Summons pulls Team Helpers ONLY, never Gremlin)
  if (hasAP) {
    const seen = new Set<ToolKind>();
    const hasCluttered = state.rooms.some((r) => r.state === 'CLUTTERED');
    const unflippedClocks = state.clockRow.filter((c) => !c.flipped).length;
    const summonableTeam = state.teamOrder.filter(
      (id) => id !== activeId && state.helpers[id].slotIndex !== slot,
    );

    for (const tool of state.readyTools) {
      if (seen.has(tool.kind)) continue;
      seen.add(tool.kind);
      if (tool.kind === 'ICE_COFFEE') {
        if (hasCluttered) {
          legal.push({
            id: `USE_${tool.id}`,
            type: 'USE_ICE_COFFEE',
            category: 'TOOL',
            toolId: tool.id,
            cardImage: tool.frontImage,
            label: 'Use: Ice Coffee Boost',
            detail: '1 Action · Clear 1 or 2 Cluttered rooms anywhere.',
          });
        } else {
          disabledHints.push({
            label: 'Use: Ice Coffee Boost',
            reason: 'There are currently no Cluttered rooms on the board (does not fix Blocked).',
          });
        }
      } else if (tool.kind === 'SNACK_SUMMONS') {
        if (summonableTeam.length > 0) {
          legal.push({
            id: `USE_${tool.id}`,
            type: 'USE_SNACK_SUMMONS',
            category: 'TOOL',
            toolId: tool.id,
            cardImage: tool.frontImage,
            label: 'Use: Strategic Snack Summons',
            detail: '1 Action · Pull a teammate into your room.',
          });
        } else {
          disabledHints.push({
            label: 'Use: Strategic Snack Summons',
            reason: 'Every Team Helper is already in your room.',
          });
        }
      } else if (tool.kind === 'EARLY_PREP') {
        if (state.clockShields.length < unflippedClocks) {
          legal.push({
            id: `USE_${tool.id}`,
            type: 'USE_EARLY_PREP',
            category: 'TOOL',
            toolId: tool.id,
            cardImage: tool.frontImage,
            label: 'Use: Cousin Aviel Drops By!',
            detail: '1 Action · Blocks the next Clock flip.',
            bonusTag: 'One-Time Shield',
          });
        } else {
          disabledHints.push({
            label: 'Use: Cousin Aviel Drops By!',
            reason: 'Every remaining face-down Clock card is already shielded.',
          });
        }
      }
    }
  }

  return { legal, disabledHints };
}

function refillMissionRow(state: GremlinGameState): GremlinGameState {
  if (state.choreRow.length >= 4 || state.choreDeck.length === 0) return state;
  const needed = Math.min(4 - state.choreRow.length, state.choreDeck.length);
  return {
    ...state,
    choreRow: [...state.choreRow, ...state.choreDeck.slice(0, needed)],
    choreDeck: state.choreDeck.slice(needed),
  };
}

function refillOneToolOnTeamChore(state: GremlinGameState): GremlinGameState {
  if (state.readyTools.length >= 3) return state;
  let toolDeck = state.toolDeck;
  let toolDiscard = state.toolDiscard;
  if (toolDeck.length === 0) {
    if (toolDiscard.length === 0) return state;
    const rng = mulberry32(state.seed + state.totalTurns * 4099 + state.round * 257);
    toolDeck = shuffleWithRng(toolDiscard, rng);
    toolDiscard = [];
  }
  const [top, ...rest] = toolDeck;
  return {
    ...state,
    readyTools: [...state.readyTools, top],
    toolDeck: rest,
    toolDiscard,
  };
}

function isTeamWin(state: GremlinGameState): boolean {
  if (state.choreRow.length > 0 || state.choreDeck.length > 0) return false;
  return state.teamOrder.every((id) => state.helpers[id].carriedErrands.length === 0);
}

function advanceAfterTeamHelperTurn(state: GremlinGameState): GremlinGameState {
  const nextStep = state.stepInRound + 1;
  if (nextStep < 3) {
    const nextHelper = state.teamOrder[nextStep];
    return {
      ...state,
      stepInRound: nextStep,
      totalTurns: state.totalTurns + 1,
      activeHelperId: nextHelper,
      actionsRemaining: 2,
      mommyFreeErrandUsed: false,
      phase: 'TEAM_TURN',
      pendingSubstep: null,
    };
  }
  // All 3 Team Helpers finished -> Gremlin plays 3 Slow-Down cards!
  const needsCurtain = state.controlMode === 'PASS_AND_PLAY';
  return {
    ...state,
    stepInRound: 3,
    totalTurns: state.totalTurns + 1,
    activeHelperId: state.gremlinHelperId,
    actionsRemaining: 0,
    mommyFreeErrandUsed: false,
    gremlinPlaysRemaining: 3,
    phase: needsCurtain ? 'GREMLIN_CURTAIN' : 'GREMLIN_TURN',
    pendingSubstep: null,
    lastNotes: [],
    highlightedSlots: [],
  };
}

function finalizeTeamStep(state: GremlinGameState, note: string): GremlinGameState {
  let next = refillMissionRow(state);
  if (isTeamWin(next)) {
    next = appendGremlinLog(
      next,
      'END',
      `Team Shabbat completed all ${next.totalMissionsTarget} Missions and won!`,
      next.activeHelperId,
    );
    return { ...next, phase: 'TEAM_WIN', pendingSubstep: null, lastActionNote: note };
  }
  const cand: GremlinGameState = { ...next, phase: 'TEAM_TURN', pendingSubstep: null, lastActionNote: note };
  if (cand.actionsRemaining > 0) return cand;
  const { legal } = getGremlinTeamActions(cand);
  if (legal.some((a) => a.isFree)) return cand;
  return advanceAfterTeamHelperTurn(cand);
}

export function applyGremlinTeamMove(state: GremlinGameState, targetSlot: number): GremlinGameState {
  if (state.phase !== 'TEAM_TURN' || state.actionsRemaining <= 0) return state;
  const move = getGremlinTeamLegalMoves(state).find((m) => m.targetSlot === targetSlot);
  if (!move) return state;
  const activeId = state.activeHelperId;
  const note =
    move.kind === 'TURBO_CRAWL'
      ? `${getHelperName(activeId)} Turbo Crawled to ${state.rooms[targetSlot].card.name}.`
      : `${getHelperName(activeId)} walked to ${state.rooms[targetSlot].card.name}.`;
  let next: GremlinGameState = {
    ...state,
    helpers: {
      ...state.helpers,
      [activeId]: { ...state.helpers[activeId], slotIndex: targetSlot },
    },
    actionsRemaining: state.actionsRemaining - 1,
  };
  next = appendGremlinLog(next, 'MOVE', note, activeId);
  return finalizeTeamStep(next, note);
}

export function applyGremlinTeamEndTurn(state: GremlinGameState): GremlinGameState {
  if (state.phase !== 'TEAM_TURN') return state;
  const activeId = state.activeHelperId;
  const note = `${getHelperName(activeId)} ended their turn.`;
  const next = appendGremlinLog(state, 'ACTION', note, activeId);
  return advanceAfterTeamHelperTurn({ ...next, actionsRemaining: 0, lastActionNote: note });
}

export function applyGremlinTeamAction(state: GremlinGameState, actionId: string): GremlinGameState {
  if (state.phase !== 'TEAM_TURN') return state;
  const cand = getGremlinTeamActions(state).legal.find((a) => a.id === actionId);
  if (!cand) return state;
  const activeId = state.activeHelperId;
  const activeHelper = state.helpers[activeId];
  const slot = activeHelper.slotIndex;
  const room = state.rooms[slot];

  switch (cand.type) {
    case 'TIDY_CLUTTERED':
    case 'TIDY_BLOCKED': {
      const nextRooms = state.rooms.map((r) =>
        r.slotIndex === slot ? { ...r, state: 'CLEAR' as const } : r,
      );
      const note =
        cand.type === 'TIDY_CLUTTERED'
          ? `${getHelperName(activeId)} tidied ${room.card.name} to Clear.`
          : `${getHelperName(activeId)} unblocked ${room.card.name} to Clear.`;
      const next = appendGremlinLog(
        { ...state, rooms: nextRooms, actionsRemaining: state.actionsRemaining - 1 },
        'ACTION',
        note,
        activeId,
      );
      return finalizeTeamStep(next, note);
    }

    case 'TEAM_CHORE': {
      const chore = state.choreRow.find((c) => c.id === cand.choreId);
      if (!chore) return state;
      const beforeTools = state.readyTools.length;
      let next: GremlinGameState = {
        ...state,
        choreRow: state.choreRow.filter((c) => c.id !== chore.id),
        doneChores: [...state.doneChores, chore],
        actionsRemaining: state.actionsRemaining - 1,
      };
      next = refillOneToolOnTeamChore(next);
      const toolRefilled = next.readyTools.length > beforeTools;
      const drawnTitle = toolRefilled ? next.readyTools[next.readyTools.length - 1].title : '';
      const endPunct = /[.!?]$/.test(drawnTitle) ? '' : '.';
      const note = toolRefilled
        ? `${getHelperName(activeId)} completed Team Chore "${chore.title}" and drew ${drawnTitle}${endPunct}`
        : `${getHelperName(activeId)} completed Team Chore "${chore.title}".`;
      next = appendGremlinLog(next, 'ACTION', note, activeId);
      return finalizeTeamStep(next, note);
    }

    case 'PICK_UP_ERRAND': {
      const errand = state.choreRow.find((c) => c.id === cand.choreId);
      if (!errand) return state;
      const isFree = Boolean(cand.isFree);
      const note = `${getHelperName(activeId)} picked up Errand "${errand.title}"${isFree ? ' (free)' : ''}.`;
      const next = appendGremlinLog(
        {
          ...state,
          choreRow: state.choreRow.filter((c) => c.id !== errand.id),
          helpers: {
            ...state.helpers,
            [activeId]: {
              ...activeHelper,
              carriedErrands: [...activeHelper.carriedErrands, errand],
            },
          },
          actionsRemaining: isFree ? state.actionsRemaining : state.actionsRemaining - 1,
          mommyFreeErrandUsed: isFree ? true : state.mommyFreeErrandUsed,
        },
        'ACTION',
        note,
        activeId,
      );
      return finalizeTeamStep(next, note);
    }

    case 'DELIVER_ERRAND': {
      const errand = activeHelper.carriedErrands.find((c) => c.id === cand.choreId);
      if (!errand) return state;
      const isFree = Boolean(cand.isFree);
      const note = `${getHelperName(activeId)} delivered Errand "${errand.title}"${isFree ? ' (free)' : ''}.`;
      const next = appendGremlinLog(
        {
          ...state,
          helpers: {
            ...state.helpers,
            [activeId]: {
              ...activeHelper,
              carriedErrands: activeHelper.carriedErrands.filter((c) => c.id !== errand.id),
            },
          },
          doneChores: [...state.doneChores, errand],
          actionsRemaining: isFree ? state.actionsRemaining : state.actionsRemaining - 1,
          mommyFreeErrandUsed: isFree ? true : state.mommyFreeErrandUsed,
        },
        'ACTION',
        note,
        activeId,
      );
      return finalizeTeamStep(next, note);
    }

    case 'GIVE_ERRAND': {
      const targetId = cand.targetHelperId;
      if (!targetId) return state;
      const errand = activeHelper.carriedErrands.find((c) => c.id === cand.choreId);
      if (!errand) return state;
      const target = state.helpers[targetId];
      const note = `Free Handoff: ${getHelperName(activeId)} gave "${errand.title}" to ${getHelperName(targetId)}.`;
      const next = appendGremlinLog(
        {
          ...state,
          helpers: {
            ...state.helpers,
            [activeId]: {
              ...activeHelper,
              carriedErrands: activeHelper.carriedErrands.filter((c) => c.id !== errand.id),
            },
            [targetId]: { ...target, carriedErrands: [...target.carriedErrands, errand] },
          },
        },
        'ACTION',
        note,
        activeId,
      );
      return finalizeTeamStep(next, note);
    }

    case 'TAKE_ERRAND': {
      const targetId = cand.targetHelperId;
      if (!targetId) return state;
      const target = state.helpers[targetId];
      const errand = target.carriedErrands.find((c) => c.id === cand.choreId);
      if (!errand) return state;
      const note = `Free Handoff: ${getHelperName(activeId)} took "${errand.title}" from ${getHelperName(targetId)}.`;
      const next = appendGremlinLog(
        {
          ...state,
          helpers: {
            ...state.helpers,
            [targetId]: {
              ...target,
              carriedErrands: target.carriedErrands.filter((c) => c.id !== errand.id),
            },
            [activeId]: { ...activeHelper, carriedErrands: [...activeHelper.carriedErrands, errand] },
          },
        },
        'ACTION',
        note,
        activeId,
      );
      return finalizeTeamStep(next, note);
    }

    case 'USE_ICE_COFFEE': {
      if (!cand.toolId) return state;
      const eligibleSlots = state.rooms.filter((r) => r.state === 'CLUTTERED').map((r) => r.slotIndex);
      if (eligibleSlots.length === 0) return state;
      return {
        ...state,
        phase: 'TEAM_SUBSTEP',
        pendingSubstep: {
          kind: 'ICE_COFFEE_PICK',
          toolId: cand.toolId,
          selectedSlots: [],
          eligibleSlots,
        },
        lastActionNote: 'Ice Coffee Boost: pick 1 or 2 Cluttered rooms to Clear.',
      };
    }

    case 'USE_SNACK_SUMMONS': {
      if (!cand.toolId) return state;
      const eligibleHelpers = state.teamOrder.filter(
        (id) => id !== activeId && state.helpers[id].slotIndex !== slot,
      );
      if (eligibleHelpers.length === 0) return state;
      return {
        ...state,
        phase: 'TEAM_SUBSTEP',
        pendingSubstep: {
          kind: 'SNACK_SUMMONS_PICK',
          toolId: cand.toolId,
          eligibleHelpers,
        },
        lastActionNote: `Strategic Snack Summons: pick a Team Helper to summon into ${room.card.name}.`,
      };
    }

    case 'USE_EARLY_PREP': {
      const tool = state.readyTools.find((t) => t.id === cand.toolId);
      if (!tool) return state;
      const note = `${getHelperName(activeId)} placed Cousin Aviel Drops By! on the Clock.`;
      const next = appendGremlinLog(
        {
          ...state,
          readyTools: state.readyTools.filter((t) => t.id !== tool.id),
          clockShields: [...state.clockShields, tool],
          actionsRemaining: state.actionsRemaining - 1,
        },
        'ACTION',
        note,
        activeId,
      );
      return finalizeTeamStep(next, note);
    }

    default:
      return state;
  }
}

export function applyGremlinTeamSubstep(
  state: GremlinGameState,
  payload:
    | { type: 'TOGGLE_ICE_COFFEE_SLOT'; slotIndex: number }
    | { type: 'CONFIRM_ICE_COFFEE' }
    | { type: 'PICK_SNACK_HELPER'; helperId: HelperId }
    | { type: 'CANCEL_SUBSTEP' },
): GremlinGameState {
  if (state.phase !== 'TEAM_SUBSTEP' || !state.pendingSubstep) return state;
  const sub = state.pendingSubstep;
  const activeId = state.activeHelperId;

  if (payload.type === 'CANCEL_SUBSTEP') {
    return { ...state, phase: 'TEAM_TURN', pendingSubstep: null, lastActionNote: null };
  }

  if (sub.kind === 'ICE_COFFEE_PICK') {
    if (payload.type === 'TOGGLE_ICE_COFFEE_SLOT') {
      if (!sub.eligibleSlots.includes(payload.slotIndex)) return state;
      const already = sub.selectedSlots.includes(payload.slotIndex);
      let nextSel: number[];
      if (already) nextSel = sub.selectedSlots.filter((s) => s !== payload.slotIndex);
      else if (sub.selectedSlots.length < 2) nextSel = [...sub.selectedSlots, payload.slotIndex];
      else nextSel = [sub.selectedSlots[1], payload.slotIndex];
      return { ...state, pendingSubstep: { ...sub, selectedSlots: nextSel } };
    }
    if (payload.type === 'CONFIRM_ICE_COFFEE') {
      if (sub.selectedSlots.length === 0) return state;
      const tool = state.readyTools.find((t) => t.id === sub.toolId);
      if (!tool) return state;
      const selSet = new Set(sub.selectedSlots);
      const nextRooms = state.rooms.map((r) =>
        selSet.has(r.slotIndex) ? { ...r, state: 'CLEAR' as const } : r,
      );
      const note = `${getHelperName(activeId)} used Ice Coffee Boost on ${sub.selectedSlots.map((s) => state.rooms[s].card.name).join(' & ')}.`;
      const next = appendGremlinLog(
        {
          ...state,
          rooms: nextRooms,
          readyTools: state.readyTools.filter((t) => t.id !== tool.id),
          toolDiscard: [...state.toolDiscard, tool],
          actionsRemaining: state.actionsRemaining - 1,
        },
        'ACTION',
        note,
        activeId,
      );
      return finalizeTeamStep(next, note);
    }
  }

  if (sub.kind === 'SNACK_SUMMONS_PICK' && payload.type === 'PICK_SNACK_HELPER') {
    if (!sub.eligibleHelpers.includes(payload.helperId)) return state;
    const tool = state.readyTools.find((t) => t.id === sub.toolId);
    if (!tool) return state;
    const targetSlot = state.helpers[activeId].slotIndex;
    const note = `${getHelperName(activeId)} summoned ${getHelperName(payload.helperId)} into ${state.rooms[targetSlot].card.name}.`;
    const next = appendGremlinLog(
      {
        ...state,
        helpers: {
          ...state.helpers,
          [payload.helperId]: { ...state.helpers[payload.helperId], slotIndex: targetSlot },
        },
        readyTools: state.readyTools.filter((t) => t.id !== tool.id),
        toolDiscard: [...state.toolDiscard, tool],
        actionsRemaining: state.actionsRemaining - 1,
      },
      'ACTION',
      note,
      activeId,
    );
    return finalizeTeamStep(next, note);
  }

  return state;
}

export function acknowledgeGremlinPrivacyCurtain(state: GremlinGameState): GremlinGameState {
  if (state.phase === 'GREMLIN_CURTAIN') {
    return { ...state, phase: 'GREMLIN_TURN' };
  }
  if (state.phase === 'TEAM_CURTAIN') {
    return { ...state, phase: 'TEAM_TURN' };
  }
  return state;
}

export function getGremlinLegalPlays(state: GremlinGameState): GremlinPlayCandidate[] {
  if (state.phase !== 'GREMLIN_TURN' || state.gremlinPlaysRemaining <= 0) return [];
  const out: GremlinPlayCandidate[] = [];
  for (let ci = 0; ci < state.gremlinHand.length; ci++) {
    const card = state.gremlinHand[ci];
    const validZones: ZoneId[] =
      card.kind === 'SINGLE_ZONE' && card.zone
        ? [card.zone]
        : card.kind === 'DOUBLE_TROUBLE' && card.zones
          ? [card.zones[0], card.zones[1]]
          : ['KITCHEN']; // TIME_FLIES
    const zoneRooms = state.rooms.filter((r) => validZones.includes(r.card.zone));
    const nonBlocked = zoneRooms.filter((r) => r.state !== 'BLOCKED');
    const targetRooms = nonBlocked.length > 0 ? nonBlocked : zoneRooms.slice(0, 1);
    for (const room of targetRooms) {
      out.push({
        cardIndex: ci,
        card,
        targetSlot: room.slotIndex,
        roomName: room.card.name,
        actionCode: ci * 9 + room.slotIndex,
      });
    }
  }
  return out;
}

function autoScanZoneHit(
  state: GremlinGameState,
  zone: ZoneId,
): { state: GremlinGameState; note: EventEffectNote } {
  const nonBlocked = state.rooms.filter((r) => r.card.zone === zone && r.state !== 'BLOCKED');
  if (nonBlocked.length === 0) {
    return {
      state,
      note: {
        kind: 'ALL_BLOCKED',
        text: `All ${ZONE_META[zone].shortName} rooms are already Blocked.`,
      },
    };
  }
  const target = nonBlocked.find((r) => r.state === 'CLUTTERED') ?? nonBlocked[0];
  return applyGremlinSlotHit(state, target.slotIndex);
}

function applyGremlinSlotHit(
  state: GremlinGameState,
  slotIndex: number,
): { state: GremlinGameState; note: EventEffectNote } {
  const room = state.rooms[slotIndex];
  if (room.state === 'BLOCKED') {
    return {
      state,
      note: {
        kind: 'ALL_BLOCKED',
        text: `All ${ZONE_META[room.card.zone].shortName} rooms are already Blocked — nothing happens.`,
      },
    };
  }
  if (room.state === 'CLEAR') {
    const nextRooms = state.rooms.map((r) =>
      r.slotIndex === slotIndex ? { ...r, state: 'CLUTTERED' as const } : r,
    );
    return {
      state: { ...state, rooms: nextRooms },
      note: {
        slotIndex,
        roomName: room.card.name,
        kind: 'CLUTTERED',
        text: `${room.card.name} turned sideways (Cluttered).`,
      },
    };
  }
  // CLUTTERED -> check Abba's Clutter Guard
  if (isAbbaGuardingSlot(state, slotIndex)) {
    return {
      state,
      note: {
        slotIndex,
        roomName: room.card.name,
        kind: 'BARRIER',
        text: `Abba's Clutter Guard canceled the Blocked flip on ${room.card.name}.`,
      },
    };
  }
  const nextRooms = state.rooms.map((r) =>
    r.slotIndex === slotIndex ? { ...r, state: 'BLOCKED' as const } : r,
  );
  return {
    state: { ...state, rooms: nextRooms },
    note: {
      slotIndex,
      roomName: room.card.name,
      kind: 'BLOCKED',
      text: `${room.card.name} flipped Red Blocked!`,
    },
  };
}

function triggerGremlinClockFlip(
  state: GremlinGameState,
  sourceLabel: string,
): { state: GremlinGameState; note: EventEffectNote; lost: boolean } {
  if (state.clockShields.length > 0) {
    const [shield, ...rest] = state.clockShields;
    return {
      state: {
        ...state,
        clockShields: rest,
        boxedTools: [...state.boxedTools, shield],
      },
      note: {
        kind: 'CLOCK_SHIELDED',
        text: `Cousin Aviel Drops By! blocked ${sourceLabel} and returned to the box.`,
      },
      lost: false,
    };
  }
  const idx = state.clockRow.findIndex((c) => !c.flipped);
  if (idx < 0) {
    return { state, note: { kind: 'CLOCK_FLIP', text: 'Clock already finished.' }, lost: false };
  }
  const card = state.clockRow[idx];
  const nextClockRow = state.clockRow.map((c, i) => (i === idx ? { ...c, flipped: true } : c));
  if (card.isShabbatBegins) {
    return {
      state: {
        ...state,
        clockRow: nextClockRow,
        phase: 'GREMLIN_WIN',
        lossKind: 'SHABBAT_CLOCK',
        lossReason: `${sourceLabel} flipped Shabbat Begins!`,
      },
      note: { kind: 'CLOCK_FLIP', text: `Shabbat Begins! flipped from ${sourceLabel}.` },
      lost: true,
    };
  }
  return {
    state: { ...state, clockRow: nextClockRow },
    note: { kind: 'CLOCK_FLIP', text: `Friday Afternoon flipped (${sourceLabel}).` },
    lost: false,
  };
}

function refillGremlinHandTo3(state: GremlinGameState): GremlinGameState {
  let hand = [...state.gremlinHand];
  let deck = [...state.gremlinDeck];
  let discard = [...state.gremlinDiscard];
  while (hand.length < 3) {
    if (deck.length === 0) {
      if (discard.length === 0) break;
      const rng = mulberry32(state.seed + state.totalTurns * 6151 + state.round * 97 + hand.length);
      deck = shuffleWithRng(discard, rng);
      discard = [];
    }
    const [top, ...rest] = deck;
    hand.push(top);
    deck = rest;
  }
  return { ...state, gremlinHand: hand, gremlinDeck: deck, gremlinDiscard: discard };
}

export function applyGremlinPlay(
  state: GremlinGameState,
  cardIndex: number,
  targetSlot: number,
): GremlinGameState {
  if (state.phase !== 'GREMLIN_TURN' || state.gremlinPlaysRemaining <= 0) return state;
  const play = getGremlinLegalPlays(state).find(
    (p) => p.cardIndex === cardIndex && p.targetSlot === targetSlot,
  );
  if (!play) return state;

  const card = play.card;
  const notes: EventEffectNote[] = [];
  const highlighted: number[] = [targetSlot];

  // Remove played card from hand and move Gremlin figure straight into targetSlot
  let next: GremlinGameState = {
    ...state,
    gremlinHand: state.gremlinHand.filter((_, i) => i !== cardIndex),
    helpers: {
      ...state.helpers,
      [state.gremlinHelperId]: {
        ...state.helpers[state.gremlinHelperId],
        slotIndex: targetSlot,
      },
    },
  };

  if (card.kind === 'TIME_FLIES') {
    next = { ...next, boxedSlowDowns: [...next.boxedSlowDowns, card] };
    const clk = triggerGremlinClockFlip(next, 'Time Flies');
    next = clk.state;
    notes.push(clk.note);
    if (clk.lost) {
      next = refillGremlinHandTo3(next);
      next = appendGremlinLog(next, 'END', `Gremlin played Time Flies and won via Shabbat Begins!`, state.gremlinHelperId);
      return { ...next, lastNotes: notes, highlightedSlots: highlighted, lastActionNote: clk.note.text };
    }
    const hit = applyGremlinSlotHit(next, targetSlot);
    next = hit.state;
    notes.push(hit.note);
    if (hit.note.slotIndex !== undefined && !highlighted.includes(hit.note.slotIndex)) {
      highlighted.push(hit.note.slotIndex);
    }
  } else if (card.kind === 'SINGLE_ZONE') {
    next = { ...next, gremlinDiscard: [...next.gremlinDiscard, card] };
    const hit = applyGremlinSlotHit(next, targetSlot);
    next = hit.state;
    notes.push(hit.note);
    if (hit.note.slotIndex !== undefined && !highlighted.includes(hit.note.slotIndex)) {
      highlighted.push(hit.note.slotIndex);
    }
  } else if (card.kind === 'DOUBLE_TROUBLE' && card.zones) {
    next = { ...next, gremlinDiscard: [...next.gremlinDiscard, card] };
    const landedZone = next.rooms[targetSlot].card.zone;
    const hit1 = applyGremlinSlotHit(next, targetSlot);
    next = hit1.state;
    notes.push(hit1.note);
    if (hit1.note.slotIndex !== undefined && !highlighted.includes(hit1.note.slotIndex)) {
      highlighted.push(hit1.note.slotIndex);
    }
    const otherZone = card.zones[0] === landedZone ? card.zones[1] : card.zones[0];
    const hit2 = autoScanZoneHit(next, otherZone);
    next = hit2.state;
    notes.push(hit2.note);
    if (hit2.note.slotIndex !== undefined && !highlighted.includes(hit2.note.slotIndex)) {
      highlighted.push(hit2.note.slotIndex);
    }
  }

  // Immediately refill Gremlin hand back to 3 cards after EACH play
  next = refillGremlinHandTo3(next);
  const playsLeft = state.gremlinPlaysRemaining - 1;
  const playNum = 4 - state.gremlinPlaysRemaining;
  const summary = `Gremlin Play ${playNum}/3 (${card.title} at ${play.roomName}): ${notes.map((n) => n.text).join(' ')}`;
  next = appendGremlinLog(next, 'EVENT', summary, state.gremlinHelperId);

  // Instant Total Balagan check: the moment 5 rooms are Red Blocked, the Gremlin wins immediately
  const blockedNow = next.rooms.filter((r) => r.state === 'BLOCKED').length;
  if (blockedNow >= 5) {
    const msg = `Total Balagan! ${blockedNow} rooms are Red Blocked — Gremlin wins!`;
    next = appendGremlinLog(next, 'END', msg, state.gremlinHelperId);
    return {
      ...next,
      gremlinPlaysRemaining: 0,
      phase: 'GREMLIN_WIN',
      lossKind: 'TOTAL_BALAGAN',
      lossReason: msg,
      lastNotes: notes,
      highlightedSlots: highlighted,
      lastActionNote: msg,
    };
  }

  if (playsLeft > 0) {
    return {
      ...next,
      stepInRound: state.stepInRound + 1,
      totalTurns: state.totalTurns + 1,
      gremlinPlaysRemaining: playsLeft,
      lastNotes: notes,
      highlightedSlots: highlighted,
      lastActionNote: summary,
    };
  }

  // End of Round (after Gremlin's 3rd card): Clock Flip, then 5+ Red Blocked check
  const eorClk = triggerGremlinClockFlip(next, `End of Round ${next.round}`);
  next = eorClk.state;
  notes.push(eorClk.note);
  if (eorClk.lost) {
    next = appendGremlinLog(next, 'END', `End of Round ${next.round}: Shabbat Begins! flipped — Gremlin wins!`, state.gremlinHelperId);
    return { ...next, gremlinPlaysRemaining: 0, lastNotes: notes, highlightedSlots: highlighted, lastActionNote: eorClk.note.text };
  }

  const blockedCount = next.rooms.filter((r) => r.state === 'BLOCKED').length;
  if (blockedCount >= 5) {
    const msg = `Total Balagan! ${blockedCount} rooms are Red Blocked at End of Round ${next.round} — Gremlin wins!`;
    next = appendGremlinLog(next, 'END', msg, state.gremlinHelperId);
    return {
      ...next,
      gremlinPlaysRemaining: 0,
      phase: 'GREMLIN_WIN',
      lossKind: 'TOTAL_BALAGAN',
      lossReason: msg,
      lastNotes: notes,
      highlightedSlots: highlighted,
      lastActionNote: msg,
    };
  }

  const nextRound = next.round + 1;
  const firstTeam = next.teamOrder[0];
  const needsTeamCurtain = next.controlMode === 'PASS_AND_PLAY';
  next = appendGremlinLog(next, 'ROUND', eorClk.note.text);
  next = appendGremlinLog(next, 'ROUND', `Round ${nextRound} begins. ${getHelperName(firstTeam)} starts for Team Shabbat.`);
  return {
    ...next,
    round: nextRound,
    stepInRound: 0,
    totalTurns: next.totalTurns + 1,
    activeHelperId: firstTeam,
    actionsRemaining: 2,
    mommyFreeErrandUsed: false,
    gremlinPlaysRemaining: 0,
    phase: needsTeamCurtain ? 'TEAM_CURTAIN' : 'TEAM_TURN',
    lastNotes: notes,
    highlightedSlots: highlighted,
    lastActionNote: `${summary} ${eorClk.note.text} Round ${nextRound} begins (${blockedCount}/5 Blocked). ${getHelperName(firstTeam)} is up.`,
  };
}

export function countAllGremlinCards(state: GremlinGameState): number {
  const helpers = 4;
  const rooms = state.rooms.length + state.boxedRooms.length;
  const carried = SEAT_ORDER.reduce((acc, id) => acc + state.helpers[id].carriedErrands.length, 0);
  const chores = state.choreRow.length + state.choreDeck.length + state.doneChores.length + state.boxedChores.length + carried;
  const tools = state.readyTools.length + state.toolDeck.length + state.toolDiscard.length + state.clockShields.length + state.boxedTools.length;
  const slows = state.gremlinHand.length + state.gremlinDeck.length + state.gremlinDiscard.length + state.boxedSlowDowns.length;
  const clocks = state.clockRow.length + state.boxedClockCards.length;
  return helpers + rooms + chores + tools + slows + clocks;
}
