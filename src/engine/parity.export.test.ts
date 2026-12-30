import { describe, expect, it } from 'vitest';
import { CHORE_DECK, SLOW_DOWN_DECK, TOOL_DECK } from '../data/cards';
import { getActionEvaluation } from './actions';
import { countAllPhysicalCards, countBlockedRooms, isCleanHouseCleanupPhase } from './helpers';
import { getLegalMoves } from './movement';
import {
  applyAction,
  applyAdvanceTurn,
  applyEndTurnActions,
  applyEventFlip,
  applyMove,
  applySubstepChoice,
} from './reducer';
import { createInitialGameState } from './setup';
import { DifficultyId, GamePhase, GameState, HelperId, RoomState, ZoneId } from './types';

interface EventCardSnapshot {
  category: 'TOOL' | 'SLOW_DOWN';
  cardId: string;
}

interface StateSnapshot {
  seed: number;
  difficulty: DifficultyId;
  round: number;
  turnInRound: number;
  totalTurns: number;
  activeHelperId: HelperId;
  actionsRemaining: number;
  mommyFreeErrandUsed: boolean;
  phase: GamePhase;
  rooms: Array<{
    slotIndex: number;
    cardId: string;
    zone: ZoneId;
    state: RoomState;
  }>;
  boxedRooms: string[];
  helpers: Record<
    HelperId,
    {
      slotIndex: number;
      carriedErrands: string[];
    }
  >;
  choreRow: string[];
  choreDeck: string[];
  doneChores: string[];
  boxedChores: string[];
  clockRow: Array<{
    id: string;
    isShabbatBegins: boolean;
    flipped: boolean;
  }>;
  clockRowLength: number;
  boxedClockCards: string[];
  clockShields: string[];
  boxedTools: string[];
  readyTools: string[];
  eventDeck: EventCardSnapshot[];
  eventDiscard: EventCardSnapshot[];
  boxedSlowDowns: string[];
  lastEvent: {
    drawnCard: EventCardSnapshot | null;
    reshuffledDiscard: boolean;
    noteKinds: string[];
    highlightedSlots: number[];
  } | null;
  cardCounts: {
    rooms: number;
    helpers: number;
    chores: number;
    clock: number;
    tools: number;
    slowDowns: number;
    total: number;
  };
}

function assert72Cards(state: GameState): void {
  const c = countAllPhysicalCards(state);
  expect(c.rooms).toBe(12);
  expect(c.helpers).toBe(4);
  expect(c.chores).toBe(18);
  expect(c.clock).toBe(10);
  expect(c.tools).toBe(10);
  expect(c.slowDowns).toBe(18);
  expect(c.total).toBe(72);
}

function snapshotState(state: GameState): StateSnapshot {
  assert72Cards(state);
  const c = countAllPhysicalCards(state);
  return {
    seed: state.seed,
    difficulty: state.difficulty,
    round: state.round,
    turnInRound: state.turnInRound,
    totalTurns: state.totalTurns,
    activeHelperId: state.activeHelperId,
    actionsRemaining: state.actionsRemaining,
    mommyFreeErrandUsed: state.mommyFreeErrandUsed,
    phase: state.phase,
    rooms: state.rooms.map((r) => ({
      slotIndex: r.slotIndex,
      cardId: r.card.id,
      zone: r.card.zone,
      state: r.state,
    })),
    boxedRooms: state.boxedRooms.map((r) => r.id),
    helpers: {
      ABBA: {
        slotIndex: state.helpers.ABBA.slotIndex,
        carriedErrands: state.helpers.ABBA.carriedErrands.map((ch) => ch.id),
      },
      NAEL: {
        slotIndex: state.helpers.NAEL.slotIndex,
        carriedErrands: state.helpers.NAEL.carriedErrands.map((ch) => ch.id),
      },
      MOMMY: {
        slotIndex: state.helpers.MOMMY.slotIndex,
        carriedErrands: state.helpers.MOMMY.carriedErrands.map((ch) => ch.id),
      },
      MEKIMI: {
        slotIndex: state.helpers.MEKIMI.slotIndex,
        carriedErrands: state.helpers.MEKIMI.carriedErrands.map((ch) => ch.id),
      },
    },
    choreRow: state.choreRow.map((ch) => ch.id),
    choreDeck: state.choreDeck.map((ch) => ch.id),
    doneChores: state.doneChores.map((ch) => ch.id),
    boxedChores: state.boxedChores.map((ch) => ch.id),
    clockRow: state.clockRow.map((cl) => ({
      id: cl.id,
      isShabbatBegins: cl.isShabbatBegins,
      flipped: cl.flipped,
    })),
    clockRowLength: state.clockRow.length,
    boxedClockCards: state.boxedClockCards.map((cl) => cl.id),
    clockShields: state.clockShields.map((t) => t.id),
    boxedTools: state.boxedTools.map((t) => t.id),
    readyTools: state.readyTools.map((t) => t.id),
    eventDeck: state.eventDeck.map((e) => ({ category: e.category, cardId: e.card.id })),
    eventDiscard: state.eventDiscard.map((e) => ({ category: e.category, cardId: e.card.id })),
    boxedSlowDowns: state.boxedSlowDowns.map((sd) => sd.id),
    lastEvent: state.lastEvent
      ? {
          drawnCard: state.lastEvent.drawnCard
            ? {
                category: state.lastEvent.drawnCard.category,
                cardId: state.lastEvent.drawnCard.card.id,
              }
            : null,
          reshuffledDiscard: state.lastEvent.reshuffledDiscard,
          noteKinds: state.lastEvent.notes.map((n) => n.kind),
          highlightedSlots: [...state.lastEvent.highlightedSlots],
        }
      : null,
    cardCounts: c,
  };
}

describe('Clean House, Zero Crunch Parity & Deterministic Trace Verification', () => {
  it('verifies 11 deterministic setups across Beginner/Standard/Hard (including missing-zone swap seed 61)', () => {
    const setupSpecs: Array<{
      difficulty: DifficultyId;
      seed: number;
      expectedChores: number;
      expectedClocks: number;
    }> = [
      { difficulty: 'BEGINNER', seed: 1, expectedChores: 10, expectedClocks: 7 },
      { difficulty: 'BEGINNER', seed: 2, expectedChores: 10, expectedClocks: 7 },
      { difficulty: 'BEGINNER', seed: 3, expectedChores: 10, expectedClocks: 7 },
      { difficulty: 'STANDARD', seed: 10, expectedChores: 14, expectedClocks: 6 },
      { difficulty: 'STANDARD', seed: 11, expectedChores: 14, expectedClocks: 6 },
      { difficulty: 'STANDARD', seed: 12, expectedChores: 14, expectedClocks: 6 },
      { difficulty: 'STANDARD', seed: 13, expectedChores: 14, expectedClocks: 6 },
      { difficulty: 'HARD', seed: 20, expectedChores: 16, expectedClocks: 6 },
      { difficulty: 'HARD', seed: 21, expectedChores: 16, expectedClocks: 6 },
      { difficulty: 'HARD', seed: 22, expectedChores: 16, expectedClocks: 6 },
      { difficulty: 'STANDARD', seed: 61, expectedChores: 14, expectedClocks: 6 },
    ];

    for (const spec of setupSpecs) {
      const state = createInitialGameState({ difficulty: spec.difficulty, seed: spec.seed });
      const snap = snapshotState(state);
      expect(snap.choreRow.length + snap.choreDeck.length).toBe(spec.expectedChores);
      expect(snap.clockRowLength).toBe(spec.expectedClocks);
      expect(snap.readyTools).toHaveLength(2);
      expect(snap.boxedTools).toHaveLength(3);
      expect(snap.eventDeck).toHaveLength(22);
      expect(snap.eventDeck.filter((e) => e.category === 'TOOL')).toHaveLength(5);
      expect(snap.eventDeck.filter((e) => e.category === 'SLOW_DOWN')).toHaveLength(17);
      expect(snap.boxedSlowDowns).toEqual(['SLOW_62']);
      expect(new Set(snap.rooms.map((r) => r.zone)).size).toBe(4);
    }
  });

  it('verifies full Clean House, Zero Crunch trace: Zero Crunch 1-Event/turn through Final Round, Event Discard reshuffle, Cleanup Phase unblock win, and distinct Cleanup vs Chores-Left losses', () => {
    // 1. Full 6-round passive trace: verifies Zero Crunch (strictly 1 Event/turn even at <=3 Clocks),
    //    Event Discard reshuffle (at turn 23 on 22-card Event Deck), and End-of-Round loss on Round 6!
    let s = createInitialGameState({ difficulty: 'STANDARD', seed: 101 });
    let eventsFlipped = 0;
    let sawReshuffle = false;
    while (s.phase !== 'WON' && s.phase !== 'LOST') {
      assert72Cards(s);
      if (s.phase === 'TURN') {
        s = applyEndTurnActions(s);
        expect(s.eventDrawsPlanned).toBe(1);
        expect(s.eventDrawsRemaining).toBe(1);
      } else if (s.phase === 'EVENT_READY') {
        s = applyEventFlip(s);
        eventsFlipped += 1;
        if (s.lastEvent?.reshuffledDiscard) sawReshuffle = true;
        expect(s.eventDrawsRemaining).toBe(0);
      } else if (s.phase === 'EVENT_RESOLVED') {
        s = applyAdvanceTurn(s);
      }
    }
    expect(s.phase).toBe('LOST');
    expect(eventsFlipped).toBe(24); // Exactly 6 rounds * 4 helpers * 1 event/turn = 24 events (Zero Crunch!)
    expect(sawReshuffle).toBe(true);
    expect(s.lossReason).toContain('14 Missions left');

    // 2. Cleanup Phase -> Abba Solo Unblock Win + Ice Coffee & Snack Summons substeps (72-card conserved)
    const base = createInitialGameState({ difficulty: 'STANDARD', seed: 3 });
    const teamChore = CHORE_DECK.find((c) => c.type === 'TEAM_CHORE' && c.zone === base.rooms[0].card.zone)!;
    const restChores = CHORE_DECK.filter((c) => c.id !== teamChore.id);
    const iceCoffee = TOOL_DECK.find((t) => t.kind === 'ICE_COFFEE')!;
    const snack = TOOL_DECK.find((t) => t.kind === 'SNACK_SUMMONS')!;
    const remainingTools = TOOL_DECK.filter((t) => t.id !== iceCoffee.id && t.id !== snack.id);
    const activeSlows = SLOW_DOWN_DECK.filter((sd) => sd.kind !== 'TIME_FLIES');
    const timeFlies = SLOW_DOWN_DECK.find((sd) => sd.kind === 'TIME_FLIES')!;

    let st: GameState = {
      ...base,
      rooms: base.rooms.map((r, i) => ({
        ...r,
        state: i === 0 ? 'CLEAR' : i === 1 ? 'BLOCKED' : i === 2 ? 'CLUTTERED' : 'CLEAR',
      })),
      choreRow: [teamChore],
      choreDeck: [],
      doneChores: restChores.slice(0, 13),
      boxedChores: restChores.slice(13),
      readyTools: [iceCoffee, snack],
      boxedTools: remainingTools.slice(5),
      eventDeck: [
        ...remainingTools.slice(0, 5).map((card) => ({ category: 'TOOL' as const, card })),
        ...activeSlows.map((card) => ({ category: 'SLOW_DOWN' as const, card })),
      ],
      eventDiscard: [],
      boxedSlowDowns: [timeFlies],
      clockShields: [],
      activeHelperId: 'ABBA',
      actionsRemaining: 2,
      phase: 'TURN',
      helpers: {
        ABBA: { id: 'ABBA', slotIndex: 0, carriedErrands: [] },
        NAEL: { id: 'NAEL', slotIndex: 2, carriedErrands: [] },
        MOMMY: { id: 'MOMMY', slotIndex: 8, carriedErrands: [] },
        MEKIMI: { id: 'MEKIMI', slotIndex: 6, carriedErrands: [] },
      },
    };
    assert72Cards(st);

    // Action 1: Snack Summons pulls Nael into slot 0
    st = applyAction(st, `USE_${snack.id}`);
    expect(st.phase).toBe('SUBSTEP');
    st = applySubstepChoice(st, { type: 'PICK_SNACK_HELPER', helperId: 'NAEL' });
    expect(st.helpers.NAEL.slotIndex).toBe(0);
    assert72Cards(st);

    // Action 2: Finish final Team Chore while slot 1 is Red Blocked -> enters Cleanup Phase (NOT WON!)
    st = applyAction(st, `TEAM_${teamChore.id}`);
    expect(st.phase).toBe('EVENT_READY');
    expect(isCleanHouseCleanupPhase(st)).toBe(true);
    expect(countBlockedRooms(st)).toBe(1);
    assert72Cards(st);

    // Fork A: Cleanup Phase Loss when Shabbat Begins! flips with 0 chores left and 1 Red Blocked room
    const forkLoss: GameState = {
      ...st,
      phase: 'EVENT_RESOLVED',
      turnInRound: 4,
      activeHelperId: 'MEKIMI',
      clockRow: st.clockRow.map((c, i) => (i < 5 ? { ...c, flipped: true } : c)),
    };
    const lostCleanup = applyAdvanceTurn(forkLoss);
    expect(lostCleanup.phase).toBe('LOST');
    expect(lostCleanup.lossReason).toContain('All Missions done');
    expect(lostCleanup.lossReason).toContain('1 Red Blocked room');

    // Fork B: Next turn Abba moves to Blocked slot 1 and uses Solo Cleanup -> IMMEDIATE WIN!
    const forkWin: GameState = {
      ...st,
      phase: 'TURN',
      activeHelperId: 'ABBA',
      actionsRemaining: 2,
    };
    expect(getLegalMoves(forkWin).some((m) => m.targetSlot === 1)).toBe(true);
    const moved = applyMove(forkWin, 1);
    expect(getActionEvaluation(moved).legal.some((a) => a.id === 'TIDY_BLOCKED')).toBe(true);
    const wonCleanup = applyAction(moved, 'TIDY_BLOCKED');
    expect(wonCleanup.phase).toBe('WON');
    expect(countBlockedRooms(wonCleanup)).toBe(0);
    assert72Cards(wonCleanup);
  });
});
