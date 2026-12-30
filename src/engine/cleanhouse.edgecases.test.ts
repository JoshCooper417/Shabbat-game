import { describe, expect, it } from 'vitest';
import {
  CHORE_DECK,
  CLOCK_DECK,
  DIFFICULTY_CONFIGS,
  ROOM_DECK,
  SEAT_ORDER,
  SLOW_DOWN_DECK,
  TOOL_DECK,
} from '../data/cards';
import { getActionEvaluation } from './actions';
import {
  countAllPhysicalCards,
  countBlockedRooms,
  countRemainingChores,
  isAllChoresDone,
  isCleanHouseCleanupPhase,
  isWinConditionMet,
} from './helpers';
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
import { DifficultyId, EventCard, GameState, RoomSlot } from './types';

function collectAllUniqueCardIds(state: GameState): string[] {
  const ids: string[] = [];
  ids.push(...SEAT_ORDER.map((h) => `HELPER_${h}`));
  ids.push(...state.rooms.map((r) => r.card.id));
  ids.push(...state.boxedRooms.map((r) => r.id));
  ids.push(...state.choreRow.map((c) => c.id));
  ids.push(...state.choreDeck.map((c) => c.id));
  ids.push(...state.doneChores.map((c) => c.id));
  ids.push(...state.boxedChores.map((c) => c.id));
  for (const h of SEAT_ORDER) {
    ids.push(...state.helpers[h].carriedErrands.map((e) => e.id));
  }
  ids.push(...state.clockRow.map((c) => c.id));
  ids.push(...state.boxedClockCards.map((c) => c.id));
  ids.push(...state.readyTools.map((t) => t.id));
  ids.push(...state.boxedTools.map((t) => t.id));
  ids.push(...state.clockShields.map((t) => t.id));
  ids.push(...state.eventDeck.map((e) => e.card.id));
  ids.push(...state.eventDiscard.map((e) => e.card.id));
  ids.push(...state.boxedSlowDowns.map((s) => s.id));
  return ids;
}

function assertExact72UniqueCards(state: GameState) {
  const counts = countAllPhysicalCards(state);
  expect(counts).toEqual({
    rooms: 12,
    helpers: 4,
    chores: 18,
    clock: 10,
    tools: 10,
    slowDowns: 18,
    total: 72,
  });
  const ids = collectAllUniqueCardIds(state);
  expect(ids).toHaveLength(72);
  expect(new Set(ids).size).toBe(72);
}

describe('Clean House, Zero Crunch — Exhaustive Edge-Case Audit Suite', () => {
  // =========================================================================
  // 1. 72-Card Conservation, Printed Deck Integrity & Setup / customMissionCount
  // =========================================================================
  describe('1. 72-Card Conservation, Printed Deck & Setup', () => {
    it('preserves printed 72-card deck counts and Ice Coffee Cluttered-only text', () => {
      expect(SEAT_ORDER).toEqual(['ABBA', 'NAEL', 'MOMMY', 'MEKIMI']);
      expect(ROOM_DECK).toHaveLength(12);
      expect(CHORE_DECK).toHaveLength(18);
      expect(CHORE_DECK.filter((c) => c.type === 'TEAM_CHORE')).toHaveLength(10);
      expect(CHORE_DECK.filter((c) => c.type === 'ERRAND')).toHaveLength(8);
      expect(TOOL_DECK).toHaveLength(10);
      const iceCoffees = TOOL_DECK.filter((t) => t.kind === 'ICE_COFFEE');
      expect(iceCoffees).toHaveLength(4);
      for (const ic of iceCoffees) {
        expect(ic.rulesText).toContain("doesn't work on Blocked rooms");
      }
      expect(TOOL_DECK.filter((t) => t.kind === 'SNACK_SUMMONS')).toHaveLength(3);
      expect(TOOL_DECK.filter((t) => t.kind === 'EARLY_PREP')).toHaveLength(3);
      expect(SLOW_DOWN_DECK).toHaveLength(18);
      expect(SLOW_DOWN_DECK.filter((s) => s.kind === 'SINGLE_ZONE')).toHaveLength(15);
      expect(SLOW_DOWN_DECK.filter((s) => s.kind === 'DOUBLE_TROUBLE')).toHaveLength(2);
      expect(SLOW_DOWN_DECK.filter((s) => s.kind === 'TIME_FLIES')).toHaveLength(1);
      expect(CLOCK_DECK).toHaveLength(10);
      expect(CLOCK_DECK.filter((c) => c.isShabbatBegins)).toHaveLength(1);
    });

    it('guarantees 72 unique card IDs, 4 zones on board (incl. seed 61 swap), and exact difficulty configs across 90 seeds', () => {
      const specs: {
        diff: DifficultyId;
        missions: number;
        clock: number;
        clutter: number[];
      }[] = [
        { diff: 'BEGINNER', missions: 10, clock: 7, clutter: [4] },
        { diff: 'STANDARD', missions: 14, clock: 6, clutter: [1, 7] },
        { diff: 'HARD', missions: 16, clock: 6, clutter: [1, 7] },
      ];

      const seeds = [
        ...Array.from({ length: 29 }, (_, i) => i + 1),
        61, // Known missing-zone swap seed
      ];
      for (const spec of specs) {
        for (const seed of seeds) {
          const s = createInitialGameState({ difficulty: spec.diff, seed });
          assertExact72UniqueCards(s);
          expect(s.totalMissionsTarget).toBe(spec.missions);
          expect(s.choreRow).toHaveLength(4);
          expect(s.choreDeck).toHaveLength(spec.missions - 4);
          expect(s.boxedChores).toHaveLength(18 - spec.missions);
          expect(s.clockRow).toHaveLength(spec.clock);
          expect(s.boxedClockCards).toHaveLength(10 - spec.clock);
          expect(s.clockRow[spec.clock - 1].isShabbatBegins).toBe(true);
          expect(s.rooms.filter((r) => r.state === 'CLUTTERED').map((r) => r.slotIndex)).toEqual(
            spec.clutter,
          );
          expect(new Set(s.rooms.map((r) => r.card.zone)).size).toBe(4);
          expect(s.readyTools).toHaveLength(2);
          expect(s.eventDeck.filter((e) => e.category === 'TOOL')).toHaveLength(5);
          expect(s.boxedTools).toHaveLength(3);
          expect(s.eventDeck.filter((e) => e.category === 'SLOW_DOWN')).toHaveLength(17);
          expect(s.boxedSlowDowns.map((sd) => sd.id)).toEqual(['SLOW_62']);
          expect(s.eventDeck).toHaveLength(22);
          // Corners are always Clear and hold the 4 Helpers
          for (const corner of [0, 2, 6, 8]) {
            expect(s.rooms[corner].state).toBe('CLEAR');
          }
          expect(s.helpers.ABBA.slotIndex).toBe(0);
          expect(s.helpers.NAEL.slotIndex).toBe(2);
          expect(s.helpers.MEKIMI.slotIndex).toBe(6);
          expect(s.helpers.MOMMY.slotIndex).toBe(8);
        }
      }
    });

    it('clamps customMissionCount cleanly (0, negative, <4, floats, >18, NaN, Infinity) while conserving 72 unique cards', () => {
      const cases: Array<{ input: number | undefined; expected: number }> = [
        { input: undefined, expected: DIFFICULTY_CONFIGS.STANDARD.totalChores },
        { input: 0, expected: 4 },
        { input: -5, expected: 4 },
        { input: 2, expected: 4 },
        { input: 3.4, expected: 4 },
        { input: 4, expected: 4 },
        { input: 12.6, expected: 13 },
        { input: 15.2, expected: 15 },
        { input: 18, expected: 18 },
        { input: 25, expected: 18 },
        { input: Number.NaN, expected: DIFFICULTY_CONFIGS.STANDARD.totalChores },
        { input: Number.POSITIVE_INFINITY, expected: DIFFICULTY_CONFIGS.STANDARD.totalChores },
      ];

      for (const tc of cases) {
        const s = createInitialGameState({
          difficulty: 'STANDARD',
          seed: 42,
          customMissionCount: tc.input,
        });
        assertExact72UniqueCards(s);
        expect(s.totalMissionsTarget).toBe(tc.expected);
        expect(s.choreRow).toHaveLength(4);
        expect(s.choreDeck).toHaveLength(tc.expected - 4);
        expect(s.boxedChores).toHaveLength(18 - tc.expected);
        expect(s.log[0].message).toContain(`${tc.expected} Missions`);
      }
    });
  });

  // =========================================================================
  // 2. Win Condition & Cleanup Phase Transitions
  // =========================================================================
  describe('2. Win Condition & Cleanup Phase', () => {
    it('triggers instant WIN mid-turn with AP left, via Mommy AP:0 Free Deliver, and via Nael Learning Tower in Cluttered room when 0 Red Blocked', () => {
      const base = createInitialGameState({ difficulty: 'STANDARD', seed: 15 });
      const clearRooms: RoomSlot[] = base.rooms.map((r) => ({ ...r, state: 'CLEAR' }));

      // (a) Mid-turn Team Chore with 2 AP -> 1 AP left
      const z0 = clearRooms[0].card.zone;
      const teamChore = CHORE_DECK.find((c) => c.type === 'TEAM_CHORE' && c.zone === z0)!;
      const restA = CHORE_DECK.filter((c) => c.id !== teamChore.id);
      const midTurnState: GameState = {
        ...base,
        rooms: clearRooms,
        choreRow: [teamChore],
        choreDeck: [],
        doneChores: restA.slice(0, 13),
        boxedChores: restA.slice(13),
        activeHelperId: 'ABBA',
        actionsRemaining: 2,
        phase: 'TURN',
        helpers: {
          ABBA: { id: 'ABBA', slotIndex: 0, carriedErrands: [] },
          NAEL: { id: 'NAEL', slotIndex: 0, carriedErrands: [] },
          MOMMY: { id: 'MOMMY', slotIndex: 8, carriedErrands: [] },
          MEKIMI: { id: 'MEKIMI', slotIndex: 6, carriedErrands: [] },
        },
      };
      assertExact72UniqueCards(midTurnState);
      const wonA = applyAction(midTurnState, `TEAM_${teamChore.id}`);
      expect(wonA.phase).toBe('WON');
      expect(wonA.actionsRemaining).toBe(1); // Won mid-turn without needing Action 2 or Event flip!
      assertExact72UniqueCards(wonA);

      // (b) Mommy Free Deliver at AP:0 in a Cluttered room (0 Red Blocked -> instant WIN!)
      const errand = CHORE_DECK.find((c) => c.type === 'ERRAND')!;
      const endSlot = clearRooms.findIndex((r) => r.card.zone === errand.endZone);
      const restB = CHORE_DECK.filter((c) => c.id !== errand.id);
      const mommyZeroApState: GameState = {
        ...base,
        rooms: clearRooms.map((r, i) => (i === endSlot ? { ...r, state: 'CLUTTERED' } : r)),
        choreRow: [],
        choreDeck: [],
        doneChores: restB.slice(0, 13),
        boxedChores: restB.slice(13),
        activeHelperId: 'MOMMY',
        actionsRemaining: 0,
        mommyFreeErrandUsed: false,
        phase: 'TURN',
        helpers: {
          ABBA: { id: 'ABBA', slotIndex: 0, carriedErrands: [] },
          NAEL: { id: 'NAEL', slotIndex: 2, carriedErrands: [] },
          MOMMY: { id: 'MOMMY', slotIndex: endSlot, carriedErrands: [errand] },
          MEKIMI: { id: 'MEKIMI', slotIndex: 6, carriedErrands: [] },
        },
      };
      assertExact72UniqueCards(mommyZeroApState);
      const wonB = applyAction(mommyZeroApState, `DELIVER_${errand.id}`);
      expect(wonB.phase).toBe('WON');
      expect(wonB.mommyFreeErrandUsed).toBe(true);
      assertExact72UniqueCards(wonB);

      // (c) Nael Learning Tower in a Cluttered room on Mommy's turn -> instant WIN!
      const naelTowerState: GameState = {
        ...midTurnState,
        rooms: clearRooms.map((r, i) => (i === 0 ? { ...r, state: 'CLUTTERED' } : r)),
        activeHelperId: 'MOMMY',
        helpers: {
          ABBA: { id: 'ABBA', slotIndex: 1, carriedErrands: [] },
          NAEL: { id: 'NAEL', slotIndex: 0, carriedErrands: [] },
          MOMMY: { id: 'MOMMY', slotIndex: 0, carriedErrands: [] },
          MEKIMI: { id: 'MEKIMI', slotIndex: 6, carriedErrands: [] },
        },
      };
      const wonC = applyAction(naelTowerState, `TEAM_${teamChore.id}`);
      expect(wonC.phase).toBe('WON');
      assertExact72UniqueCards(wonC);
    });

    it('enters Cleanup Phase when final chore finishes with >=1 Red Blocked, continues cleanly with empty choreRow/choreDeck, and wins on final unblock (Abba solo, 2+ teammates, or Mekimi Turbo Crawl)', () => {
      const base = createInitialGameState({ difficulty: 'STANDARD', seed: 19 });
      const z0 = base.rooms[0].card.zone;
      const teamChore = CHORE_DECK.find((c) => c.type === 'TEAM_CHORE' && c.zone === z0)!;
      const rest = CHORE_DECK.filter((c) => c.id !== teamChore.id);

      const preCleanup: GameState = {
        ...base,
        rooms: base.rooms.map((r, i) => ({
          ...r,
          state: i === 4 || i === 8 ? 'BLOCKED' : 'CLEAR',
        })),
        choreRow: [teamChore],
        choreDeck: [],
        doneChores: rest.slice(0, 13),
        boxedChores: rest.slice(13),
        activeHelperId: 'ABBA',
        turnInRound: 1,
        actionsRemaining: 1,
        phase: 'TURN',
        helpers: {
          ABBA: { id: 'ABBA', slotIndex: 0, carriedErrands: [] },
          NAEL: { id: 'NAEL', slotIndex: 0, carriedErrands: [] },
          MOMMY: { id: 'MOMMY', slotIndex: 8, carriedErrands: [] },
          MEKIMI: { id: 'MEKIMI', slotIndex: 6, carriedErrands: [] },
        },
      };
      assertExact72UniqueCards(preCleanup);

      // Finish final chore with 2 Red Blocked rooms -> does NOT win, enters Cleanup Phase!
      let s = applyAction(preCleanup, `TEAM_${teamChore.id}`);
      expect(s.phase).toBe('EVENT_READY');
      expect(s.choreRow).toHaveLength(0);
      expect(s.choreDeck).toHaveLength(0);
      expect(isAllChoresDone(s)).toBe(true);
      expect(isCleanHouseCleanupPhase(s)).toBe(true);
      expect(isWinConditionMet(s)).toBe(false);
      expect(countBlockedRooms(s)).toBe(2);

      // Play through an Event flip and advance to Nael during Cleanup Phase with empty choreRow/choreDeck
      s = applyEventFlip(s);
      expect(s.phase).toBe('EVENT_RESOLVED');
      s = applyAdvanceTurn(s);
      expect(s.phase).toBe('TURN');
      expect(s.activeHelperId).toBe('NAEL');
      expect(isCleanHouseCleanupPhase(s)).toBe(true);
      assertExact72UniqueCards(s);

      // Reset to exact 2-blocked state for clean fork tests
      const twoBlockedCleanup: GameState = {
        ...s,
        rooms: s.rooms.map((r, i) => ({
          ...r,
          state: i === 4 || i === 8 ? 'BLOCKED' : 'CLEAR',
        })),
        activeHelperId: 'ABBA',
        actionsRemaining: 2,
        phase: 'TURN',
        helpers: {
          ABBA: { id: 'ABBA', slotIndex: 4, carriedErrands: [] },
          NAEL: { id: 'NAEL', slotIndex: 8, carriedErrands: [] },
          MOMMY: { id: 'MOMMY', slotIndex: 8, carriedErrands: [] },
          MEKIMI: { id: 'MEKIMI', slotIndex: 0, carriedErrands: [] },
        },
      };

      // Clearing 1 of 2 Red Blocked rooms does NOT win yet
      const oneBlockedLeft = applyAction(twoBlockedCleanup, 'TIDY_BLOCKED');
      expect(oneBlockedLeft.phase).toBe('TURN');
      expect(countBlockedRooms(oneBlockedLeft)).toBe(1);
      expect(isCleanHouseCleanupPhase(oneBlockedLeft)).toBe(true);

      // Fork A: Abba solo unblocks final Red room (slot 8) -> instant WIN!
      const abbaWin = applyAction(
        {
          ...oneBlockedLeft,
          helpers: {
            ...oneBlockedLeft.helpers,
            ABBA: { id: 'ABBA', slotIndex: 8, carriedErrands: [] },
            NAEL: { id: 'NAEL', slotIndex: 0, carriedErrands: [] },
            MOMMY: { id: 'MOMMY', slotIndex: 2, carriedErrands: [] },
          },
        },
        'TIDY_BLOCKED',
      );
      expect(abbaWin.phase).toBe('WON');
      expect(countBlockedRooms(abbaWin)).toBe(0);

      // Fork B: 2 non-Abba Helpers (Nael + Mommy) unblock final Red room -> instant WIN!
      const duoWin = applyAction(
        {
          ...oneBlockedLeft,
          activeHelperId: 'NAEL',
          actionsRemaining: 2,
        },
        'TIDY_BLOCKED',
      );
      expect(duoWin.phase).toBe('WON');
      expect(countBlockedRooms(duoWin)).toBe(0);

      // Fork C: Mekimi Turbo Crawls from slot 0 straight into Blocked slot 8 (with Mommy) -> Unblocks -> instant WIN!
      let mekimiCleanup: GameState = {
        ...oneBlockedLeft,
        activeHelperId: 'MEKIMI',
        actionsRemaining: 2,
        helpers: {
          ABBA: { id: 'ABBA', slotIndex: 4, carriedErrands: [] },
          NAEL: { id: 'NAEL', slotIndex: 2, carriedErrands: [] },
          MOMMY: { id: 'MOMMY', slotIndex: 8, carriedErrands: [] },
          MEKIMI: { id: 'MEKIMI', slotIndex: 0, carriedErrands: [] },
        },
      };
      expect(getLegalMoves(mekimiCleanup).some((m) => m.targetSlot === 8 && m.kind === 'TURBO_CRAWL')).toBe(
        true,
      );
      mekimiCleanup = applyMove(mekimiCleanup, 8);
      expect(mekimiCleanup.phase).toBe('TURN');
      expect(mekimiCleanup.actionsRemaining).toBe(1);
      const mekimiWin = applyAction(mekimiCleanup, 'TIDY_BLOCKED');
      expect(mekimiWin.phase).toBe('WON');
      expect(countBlockedRooms(mekimiWin)).toBe(0);
      assertExact72UniqueCards(mekimiWin);
    });

    it('does NOT win when clearing all Red Blocked rooms before all chores are done, and does NOT enter Cleanup Phase while carried errands remain', () => {
      const base = createInitialGameState({ difficulty: 'STANDARD', seed: 25 });
      const errand = CHORE_DECK.find((c) => c.type === 'ERRAND')!;
      const startSlot = base.rooms.findIndex((r) => r.card.zone === errand.zone);
      const blockedSlot = (startSlot + 1) % 9;
      const rest = CHORE_DECK.filter((c) => c.id !== errand.id);

      // 1. Clearing last Red Blocked room while 1 chore remains -> does NOT win
      const unblockEarlyState: GameState = {
        ...base,
        rooms: base.rooms.map((r, i) => ({
          ...r,
          state: i === blockedSlot ? 'BLOCKED' : 'CLEAR',
        })),
        choreRow: [errand],
        choreDeck: [],
        doneChores: rest.slice(0, 13),
        boxedChores: rest.slice(13),
        activeHelperId: 'ABBA',
        actionsRemaining: 2,
        phase: 'TURN',
        helpers: {
          ...base.helpers,
          ABBA: { id: 'ABBA', slotIndex: blockedSlot, carriedErrands: [] },
        },
      };
      const afterEarlyUnblock = applyAction(unblockEarlyState, 'TIDY_BLOCKED');
      expect(afterEarlyUnblock.phase).toBe('TURN');
      expect(countBlockedRooms(afterEarlyUnblock)).toBe(0);
      expect(isWinConditionMet(afterEarlyUnblock)).toBe(false);

      // 2. Picking up final errand (choreRow & choreDeck become empty!) while 1 room is Blocked -> NOT Cleanup Phase yet!
      const pickupState: GameState = {
        ...unblockEarlyState,
        helpers: {
          ...base.helpers,
          ABBA: { id: 'ABBA', slotIndex: startSlot, carriedErrands: [] },
        },
      };
      const afterPickup = applyAction(pickupState, `PICKUP_${errand.id}`);
      expect(afterPickup.choreRow).toHaveLength(0);
      expect(afterPickup.choreDeck).toHaveLength(0);
      expect(afterPickup.helpers.ABBA.carriedErrands).toHaveLength(1);
      expect(countRemainingChores(afterPickup)).toBe(1);
      expect(isAllChoresDone(afterPickup)).toBe(false);
      expect(isCleanHouseCleanupPhase(afterPickup)).toBe(false);
      expect(afterPickup.phase).toBe('TURN');

      // 3. Even with 0 Blocked rooms, carrying an errand with empty choreRow/choreDeck is NOT a win until delivered!
      const zeroBlockedCarrying: GameState = {
        ...afterPickup,
        rooms: afterPickup.rooms.map((r) => ({ ...r, state: 'CLEAR' })),
      };
      expect(countBlockedRooms(zeroBlockedCarrying)).toBe(0);
      expect(isWinConditionMet(zeroBlockedCarrying)).toBe(false);
      expect(isCleanHouseCleanupPhase(zeroBlockedCarrying)).toBe(false);
    });

    it('produces distinct, accurate loss messages for Cleanup Phase loss (1 vs multiple Red rooms), chores-only loss, and chores+Red loss', () => {
      const base = createInitialGameState({ difficulty: 'STANDARD', seed: 33 });
      const endOfRoundFinalClock = (overrides: Partial<GameState>): GameState => ({
        ...base,
        activeHelperId: 'MEKIMI',
        turnInRound: 4,
        round: 6,
        clockRow: base.clockRow.map((c, idx) => (idx < 5 ? { ...c, flipped: true } : c)),
        clockShields: [],
        phase: 'EVENT_RESOLVED',
        eventDrawsRemaining: 0,
        ...overrides,
      });

      // (a) Cleanup Phase loss: 0 chores left, 1 Red Blocked room
      const lostCleanup1 = applyAdvanceTurn(
        endOfRoundFinalClock({
          choreRow: [],
          choreDeck: [],
          doneChores: CHORE_DECK.slice(0, 14),
          boxedChores: CHORE_DECK.slice(14),
          rooms: base.rooms.map((r, i) => ({ ...r, state: i === 0 ? 'BLOCKED' : 'CLEAR' })),
        }),
      );
      expect(lostCleanup1.phase).toBe('LOST');
      expect(lostCleanup1.lossReason).toContain('All Missions done');
      expect(lostCleanup1.lossReason).toContain('1 Red Blocked room ');

      // (b) Cleanup Phase loss: 0 chores left, 3 Red Blocked rooms (plural)
      const lostCleanup3 = applyAdvanceTurn(
        endOfRoundFinalClock({
          choreRow: [],
          choreDeck: [],
          doneChores: CHORE_DECK.slice(0, 14),
          boxedChores: CHORE_DECK.slice(14),
          rooms: base.rooms.map((r, i) => ({ ...r, state: i < 3 ? 'BLOCKED' : 'CLEAR' })),
        }),
      );
      expect(lostCleanup3.phase).toBe('LOST');
      expect(lostCleanup3.lossReason).toContain('All Missions done');
      expect(lostCleanup3.lossReason).toContain('3 Red Blocked rooms');

      // (c) Chores-only loss: >0 chores left, 0 Red Blocked rooms
      const lostChoresOnly = applyAdvanceTurn(
        endOfRoundFinalClock({
          rooms: base.rooms.map((r) => ({ ...r, state: 'CLEAR' })),
        }),
      );
      expect(lostChoresOnly.phase).toBe('LOST');
      expect(lostChoresOnly.lossReason).toContain('14 Missions left');
      expect(lostChoresOnly.lossReason).not.toContain('All Missions done');
      expect(lostChoresOnly.lossReason).not.toContain('Red Blocked');

      // (d) Chores + Red Blocked rooms loss
      const lostBoth = applyAdvanceTurn(
        endOfRoundFinalClock({
          rooms: base.rooms.map((r, i) => ({ ...r, state: i < 2 ? 'BLOCKED' : 'CLEAR' })),
        }),
      );
      expect(lostBoth.phase).toBe('LOST');
      expect(lostBoth.lossReason).toContain('14 Missions left');
      expect(lostBoth.lossReason).toContain('2 Red Blocked rooms');
    });
  });

  // =========================================================================
  // 3. Zero Friday Crunch & Boxed Time Flies Invariants
  // =========================================================================
  describe('3. Zero Friday Crunch & Boxed Time Flies Invariants', () => {
    it('flips strictly 1 Event card on EVERY player turn at every Clock count (7/7..1/6) and during Cleanup Phase across all 3 difficulties', () => {
      const expectedTotalEvents: Record<DifficultyId, number> = {
        BEGINNER: 7 * 4, // 28
        STANDARD: 6 * 4, // 24
        HARD: 6 * 4, // 24
      };

      for (const diff of ['BEGINNER', 'STANDARD', 'HARD'] as const) {
        let s = createInitialGameState({ difficulty: diff, seed: 77 });
        let eventsFlipped = 0;
        while (s.phase !== 'WON' && s.phase !== 'LOST') {
          if (s.phase === 'TURN') {
            s = applyEndTurnActions(s);
            expect(s.eventDrawsPlanned).toBe(1);
            expect(s.eventDrawsRemaining).toBe(1);
          } else if (s.phase === 'EVENT_READY') {
            s = applyEventFlip(s);
            eventsFlipped += 1;
            expect(s.phase).toBe('EVENT_RESOLVED');
            expect(s.eventDrawsPlanned).toBe(1);
            expect(s.eventDrawsRemaining).toBe(0);
            expect(s.lastEvent?.drawnCard?.card.id).not.toBe('SLOW_62'); // Never Time Flies!
          } else if (s.phase === 'EVENT_RESOLVED') {
            const prevHelper = s.activeHelperId;
            s = applyAdvanceTurn(s);
            if (s.phase === 'TURN') {
              // Always moves on to the NEXT helper (never loops back to EVENT_READY for a 2nd draw!)
              expect(s.activeHelperId).not.toBe(prevHelper);
            }
          }
          assertExact72UniqueCards(s);
        }
        expect(s.phase).toBe('LOST');
        expect(eventsFlipped).toBe(expectedTotalEvents[diff]);
        expect(s.boxedSlowDowns.map((sd) => sd.id)).toEqual(['SLOW_62']);
      }

      // Also verify Zero Crunch inside Cleanup Phase at Clock 1/6 (0 chores left, 1 Red room)
      const base = createInitialGameState({ difficulty: 'STANDARD', seed: 12 });
      let cleanup1Clock: GameState = {
        ...base,
        rooms: base.rooms.map((r, i) => ({ ...r, state: i === 0 ? 'BLOCKED' : 'CLEAR' })),
        choreRow: [],
        choreDeck: [],
        doneChores: CHORE_DECK.slice(0, 14),
        boxedChores: CHORE_DECK.slice(14),
        clockRow: base.clockRow.map((c, idx) => (idx < 5 ? { ...c, flipped: true } : c)),
        activeHelperId: 'ABBA',
        turnInRound: 1,
        phase: 'TURN',
      };
      expect(isCleanHouseCleanupPhase(cleanup1Clock)).toBe(true);
      cleanup1Clock = applyEndTurnActions(cleanup1Clock);
      expect(cleanup1Clock.eventDrawsPlanned).toBe(1);
      cleanup1Clock = applyEventFlip(cleanup1Clock);
      expect(cleanup1Clock.phase).toBe('EVENT_RESOLVED');
      expect(cleanup1Clock.eventDrawsRemaining).toBe(0);
      cleanup1Clock = applyAdvanceTurn(cleanup1Clock);
      expect(cleanup1Clock.phase).toBe('TURN');
      expect(cleanup1Clock.activeHelperId).toBe('NAEL');
    });

    it('never leaks Time Flies into the Co-op Event Deck even after 3+ Event Deck reshuffles', () => {
      const base = createInitialGameState({ difficulty: 'BEGINNER', seed: 88 });
      // Give 3 Cousin Aviel shields so the game runs 10 rounds = 40 Event draws -> 2+ reshuffles!
      const allAviels = TOOL_DECK.filter((t) => t.kind === 'EARLY_PREP');
      const nonAviels = TOOL_DECK.filter((t) => t.kind !== 'EARLY_PREP');
      const activeSlows = SLOW_DOWN_DECK.filter((sd) => sd.kind !== 'TIME_FLIES');
      const timeFlies = SLOW_DOWN_DECK.find((sd) => sd.kind === 'TIME_FLIES')!;

      let s: GameState = {
        ...base,
        clockShields: allAviels,
        readyTools: nonAviels.slice(0, 4),
        boxedTools: nonAviels.slice(4),
        eventDeck: activeSlows.map((card): EventCard => ({ category: 'SLOW_DOWN', card })),
        eventDiscard: [],
        boxedSlowDowns: [timeFlies],
      };
      assertExact72UniqueCards(s);

      let flips = 0;
      while (s.phase !== 'LOST' && s.phase !== 'WON') {
        if (s.phase === 'TURN') s = applyEndTurnActions(s);
        else if (s.phase === 'EVENT_READY') {
          s = applyEventFlip(s);
          flips += 1;
          expect(s.lastEvent?.drawnCard?.card.id).not.toBe('SLOW_62');
        } else if (s.phase === 'EVENT_RESOLVED') {
          s = applyAdvanceTurn(s);
        }
        expect(s.boxedSlowDowns.map((sd) => sd.id)).toEqual(['SLOW_62']);
        expect(s.eventDeck.some((e) => e.card.id === 'SLOW_62')).toBe(false);
        expect(s.eventDiscard.some((e) => e.card.id === 'SLOW_62')).toBe(false);
        assertExact72UniqueCards(s);
      }
      expect(flips).toBe(40); // (7 clocks + 3 Aviel shields) * 4 turns = 40 draws
      expect(s.reshuffleCount).toBeGreaterThanOrEqual(2);
    });
  });

  // =========================================================================
  // 4. Helper Powers, Tools, Reshuffle & Undo Edge Cases
  // =========================================================================
  describe('4. Helper Powers, Tools, Event Reshuffle & Undo Edge Cases', () => {
    it('Ice Coffee Boost: clears 1 or 2 Cluttered rooms, refuses Red Blocked rooms, rotates 3rd pick, disables at 0 Cluttered (even with 5 Blocked in Cleanup Phase), and cancels cleanly', () => {
      const base = createInitialGameState({ difficulty: 'STANDARD', seed: 44 });
      const ic = TOOL_DECK.find((t) => t.kind === 'ICE_COFFEE')!;
      const restTools = TOOL_DECK.filter((t) => t.id !== ic.id);

      // (a) 3 Cluttered rooms (0, 1, 2) + 2 Red Blocked rooms (3, 4) + 4 Clear rooms
      const state: GameState = {
        ...base,
        rooms: base.rooms.map((r, i) => ({
          ...r,
          state: i < 3 ? 'CLUTTERED' : i < 5 ? 'BLOCKED' : 'CLEAR',
        })),
        readyTools: [ic],
        boxedTools: restTools.slice(5),
        eventDeck: [
          ...restTools.slice(0, 5).map((card): EventCard => ({ category: 'TOOL', card })),
          ...SLOW_DOWN_DECK.filter((sd) => sd.kind !== 'TIME_FLIES').map(
            (card): EventCard => ({ category: 'SLOW_DOWN', card }),
          ),
        ],
        eventDiscard: [],
        activeHelperId: 'ABBA',
        actionsRemaining: 2,
        phase: 'TURN',
      };
      assertExact72UniqueCards(state);

      // Enter substep: eligibleSlots has ONLY Cluttered [0, 1, 2] — NEVER Blocked [3, 4] or Clear [5..8]
      let sub = applyAction(state, `USE_${ic.id}`);
      expect(sub.phase).toBe('SUBSTEP');
      expect(sub.pendingSubstep?.kind).toBe('ICE_COFFEE_PICK');
      if (sub.pendingSubstep?.kind !== 'ICE_COFFEE_PICK') throw new Error('expected IC substep');
      expect(sub.pendingSubstep.eligibleSlots).toEqual([0, 1, 2]);

      // Toggling a Red Blocked slot (3) or Clear slot (5) is strictly ignored!
      expect(applySubstepChoice(sub, { type: 'TOGGLE_ICE_COFFEE_SLOT', slotIndex: 3 })).toBe(sub);
      expect(applySubstepChoice(sub, { type: 'TOGGLE_ICE_COFFEE_SLOT', slotIndex: 5 })).toBe(sub);
      // Confirming with 0 selected is strictly ignored!
      expect(applySubstepChoice(sub, { type: 'CONFIRM_ICE_COFFEE' })).toBe(sub);

      // Toggle 0 -> [0], toggle 1 -> [0, 1], toggle 2 -> rotates to [1, 2], toggle 1 -> deselects to [2]
      sub = applySubstepChoice(sub, { type: 'TOGGLE_ICE_COFFEE_SLOT', slotIndex: 0 });
      sub = applySubstepChoice(sub, { type: 'TOGGLE_ICE_COFFEE_SLOT', slotIndex: 1 });
      sub = applySubstepChoice(sub, { type: 'TOGGLE_ICE_COFFEE_SLOT', slotIndex: 2 });
      if (sub.pendingSubstep?.kind === 'ICE_COFFEE_PICK') {
        expect(sub.pendingSubstep.selectedSlots).toEqual([1, 2]);
      }

      // Cancel substep -> restores TURN without spending AP, discarding tool, or changing any room!
      const canceled = applySubstepChoice(sub, { type: 'CANCEL_SUBSTEP' });
      expect(canceled.phase).toBe('TURN');
      expect(canceled.pendingSubstep).toBeNull();
      expect(canceled.actionsRemaining).toBe(2);
      expect(canceled.readyTools).toEqual([ic]);
      expect(canceled.eventDiscard).toHaveLength(0);
      expect(canceled.rooms.map((r) => r.state)).toEqual(state.rooms.map((r) => r.state));
      assertExact72UniqueCards(canceled);

      // Confirm clearing 2 Cluttered rooms [1, 2] -> both Clear, Blocked [3, 4] untouched, tool in eventDiscard!
      const confirmed2 = applySubstepChoice(sub, { type: 'CONFIRM_ICE_COFFEE' });
      expect(confirmed2.rooms[0].state).toBe('CLUTTERED');
      expect(confirmed2.rooms[1].state).toBe('CLEAR');
      expect(confirmed2.rooms[2].state).toBe('CLEAR');
      expect(confirmed2.rooms[3].state).toBe('BLOCKED');
      expect(confirmed2.rooms[4].state).toBe('BLOCKED');
      expect(confirmed2.actionsRemaining).toBe(1);
      expect(confirmed2.readyTools).toHaveLength(0);
      expect(confirmed2.eventDiscard).toEqual([{ category: 'TOOL', card: ic }]);
      assertExact72UniqueCards(confirmed2);

      // (b) Cleanup Phase with 5 Red Blocked rooms and 0 Cluttered rooms -> Ice Coffee strictly disabled!
      const cleanup5Blocked: GameState = {
        ...state,
        rooms: state.rooms.map((r, i) => ({ ...r, state: i < 5 ? 'BLOCKED' : 'CLEAR' })),
        choreRow: [],
        choreDeck: [],
        doneChores: CHORE_DECK.slice(0, 14),
        boxedChores: CHORE_DECK.slice(14),
      };
      expect(isCleanHouseCleanupPhase(cleanup5Blocked)).toBe(true);
      const evalNoClutter = getActionEvaluation(cleanup5Blocked);
      expect(evalNoClutter.legal.some((a) => a.type === 'USE_ICE_COFFEE')).toBe(false);
      expect(
        evalNoClutter.disabledHints.some(
          (h) => h.label === 'Use: Ice Coffee Boost' && h.reason.includes('does not fix Blocked'),
        ),
      ).toBe(true);
      // Direct applyAction call is also rejected!
      expect(applyAction(cleanup5Blocked, `USE_${ic.id}`)).toBe(cleanup5Blocked);
    });

    it('Cousin Aviel: shields Shabbat Begins! at Clock 1/6, blocks stacking 2 shields on same Clock card, disables when all face-down Clocks shielded, and boxes spent shield (never Event Discard)', () => {
      const base = createInitialGameState({ difficulty: 'STANDARD', seed: 51 });
      const aviels = TOOL_DECK.filter((t) => t.kind === 'EARLY_PREP'); // 3 copies
      const nonAviels = TOOL_DECK.filter((t) => t.kind !== 'EARLY_PREP');

      // Only 1 face-down Clock left (Shabbat Begins! at index 5) and 2 Aviels in Toolbox
      let s: GameState = {
        ...base,
        clockRow: base.clockRow.map((c, idx) => (idx < 5 ? { ...c, flipped: true } : c)),
        clockShields: [],
        readyTools: aviels.slice(0, 2),
        boxedTools: [aviels[2], ...nonAviels.slice(5)],
        eventDeck: [
          ...nonAviels.slice(0, 5).map((card): EventCard => ({ category: 'TOOL', card })),
          ...SLOW_DOWN_DECK.filter((sd) => sd.kind !== 'TIME_FLIES').map(
            (card): EventCard => ({ category: 'SLOW_DOWN', card }),
          ),
        ],
        eventDiscard: [],
        activeHelperId: 'MEKIMI',
        turnInRound: 4,
        actionsRemaining: 2,
        phase: 'TURN',
      };
      assertExact72UniqueCards(s);

      // 1st Aviel shield succeeds on Shabbat Begins!
      s = applyAction(s, `USE_${aviels[0].id}`);
      expect(s.clockShields).toHaveLength(1);
      expect(s.actionsRemaining).toBe(1);

      // 2nd Aviel shield MUST be disabled (cannot stack 2 shields on the 1 remaining Clock card!)
      const evalFullShield = getActionEvaluation(s);
      expect(evalFullShield.legal.some((a) => a.type === 'USE_EARLY_PREP')).toBe(false);
      expect(
        evalFullShield.disabledHints.some(
          (h) =>
            h.label === 'Use: Cousin Aviel Drops By!' &&
            h.reason.includes('already shielded'),
        ),
      ).toBe(true);
      expect(applyAction(s, `USE_${aviels[1].id}`)).toBe(s);

      // Finish Mekimi's turn -> End of Round consumes Aviel shield -> Shabbat Begins! stays face-down & game survives!
      s = applyEndTurnActions(s);
      s = applyEventFlip(s);
      s = applyAdvanceTurn(s);
      expect(s.phase).toBe('TURN');
      expect(s.round).toBe(2);
      expect(s.activeHelperId).toBe('ABBA');
      expect(s.clockRow[5].flipped).toBe(false); // Shabbat Begins! protected!
      expect(s.clockShields).toHaveLength(0);
      expect(s.boxedTools.some((t) => t.id === aviels[0].id)).toBe(true); // Boxed!
      expect(s.eventDiscard.some((e) => e.card.id === aviels[0].id)).toBe(false); // NEVER in Event Discard!
      assertExact72UniqueCards(s);
    });

    it('Abba Clutter Guard cancels Single-Zone AND Double Trouble (while other Double Trouble zone still hits), including during Cleanup Phase, without deflecting to 2nd Cluttered room or guarding Clear rooms', () => {
      const base = createInitialGameState({ difficulty: 'STANDARD', seed: 30 });
      const dtKD = SLOW_DOWN_DECK.find((s) => s.kind === 'DOUBLE_TROUBLE' && s.zones?.[0] === 'KITCHEN')!;
      const kitchenSlots = base.rooms.filter((r) => r.card.zone === 'KITCHEN').map((r) => r.slotIndex);
      const downSlots = base.rooms.filter((r) => r.card.zone === 'DOWNSTAIRS').map((r) => r.slotIndex);
      expect(kitchenSlots.length).toBeGreaterThanOrEqual(2);
      expect(downSlots.length).toBeGreaterThanOrEqual(1);

      const k1 = kitchenSlots[0];
      const k2 = kitchenSlots[1];
      const d1 = downSlots[0];

      // Put BOTH k1 and k2 CLUTTERED with Abba in k1, and d1 CLUTTERED (no Abba) during Cleanup Phase!
      const rooms: RoomSlot[] = base.rooms.map((r) => {
        if (r.slotIndex === k1 || r.slotIndex === k2 || r.slotIndex === d1) {
          return { ...r, state: 'CLUTTERED' };
        }
        return { ...r, state: 'CLEAR' };
      });
      // Make one other non-K/D room BLOCKED so we are genuinely in Cleanup Phase
      const blockedOther = base.rooms.find(
        (r) => r.card.zone !== 'KITCHEN' && r.card.zone !== 'DOWNSTAIRS',
      )!.slotIndex;
      rooms[blockedOther] = { ...rooms[blockedOther], state: 'BLOCKED' };

      const dtState: GameState = {
        ...base,
        rooms,
        choreRow: [],
        choreDeck: [],
        doneChores: CHORE_DECK.slice(0, 14),
        boxedChores: CHORE_DECK.slice(14),
        activeHelperId: 'NAEL',
        phase: 'EVENT_READY',
        helpers: {
          ...base.helpers,
          ABBA: { id: 'ABBA', slotIndex: k1, carriedErrands: [] },
        },
        eventDeck: [{ category: 'SLOW_DOWN', card: dtKD }],
      };
      expect(isCleanHouseCleanupPhase(dtState)).toBe(true);

      const afterDt = applyEventFlip(dtState);
      expect(afterDt.rooms[k1].state).toBe('CLUTTERED'); // Protected by Abba!
      expect(afterDt.rooms[k2].state).toBe('CLUTTERED'); // Hit was canceled, NOT deflected to k2!
      expect(afterDt.rooms[d1].state).toBe('BLOCKED'); // Other Double Trouble zone STILL resolved!
      expect(afterDt.lastEvent?.notes.map((n) => n.kind)).toEqual(['BARRIER', 'BLOCKED']);

      // Abba in a CLEAR room does NOT block CLEAR -> CLUTTERED
      const kitchenSlow = SLOW_DOWN_DECK.find((s) => s.kind === 'SINGLE_ZONE' && s.zone === 'KITCHEN')!;
      const clearGuardTest: GameState = {
        ...base,
        rooms: base.rooms.map((r) => ({ ...r, state: 'CLEAR' })),
        phase: 'EVENT_READY',
        helpers: { ...base.helpers, ABBA: { id: 'ABBA', slotIndex: k1, carriedErrands: [] } },
        eventDeck: [{ category: 'SLOW_DOWN', card: kitchenSlow }],
      };
      const afterClearHit = applyEventFlip(clearGuardTest);
      expect(afterClearHit.rooms[k1].state).toBe('CLUTTERED');
    });

    it('Nael Learning Tower works on both Nael and teammate turns in Cluttered rooms, never solo, never in Blocked, and never for non-Mommy Errands', () => {
      const base = createInitialGameState({ difficulty: 'STANDARD', seed: 18 });
      const kSlot = base.rooms.findIndex((r) => r.card.zone === 'KITCHEN');
      const kTeam = CHORE_DECK.find((c) => c.type === 'TEAM_CHORE' && c.zone === 'KITCHEN')!;
      const kErrand = CHORE_DECK.find((c) => c.type === 'ERRAND' && c.zone === 'KITCHEN')!;

      const mkState = (
        roomState: 'CLUTTERED' | 'BLOCKED',
        active: 'NAEL' | 'ABBA',
        abbaSlot: number,
      ): GameState => ({
        ...base,
        rooms: base.rooms.map((r, i) => ({
          ...r,
          state: i === kSlot ? roomState : 'CLEAR',
        })),
        choreRow: [kTeam, kErrand],
        activeHelperId: active,
        actionsRemaining: 2,
        phase: 'TURN',
        helpers: {
          ABBA: { id: 'ABBA', slotIndex: abbaSlot, carriedErrands: [] },
          NAEL: { id: 'NAEL', slotIndex: kSlot, carriedErrands: [] },
          MOMMY: { id: 'MOMMY', slotIndex: (kSlot + 1) % 9, carriedErrands: [] },
          MEKIMI: { id: 'MEKIMI', slotIndex: (kSlot + 2) % 9, carriedErrands: [] },
        },
      });

      // Nael's own turn with Abba in Cluttered Kitchen -> Team Chore OK, Errand NOT OK
      const evalNaelTurn = getActionEvaluation(mkState('CLUTTERED', 'NAEL', kSlot));
      expect(evalNaelTurn.legal.some((a) => a.type === 'TEAM_CHORE' && a.choreId === kTeam.id)).toBe(true);
      expect(evalNaelTurn.legal.some((a) => a.type === 'PICK_UP_ERRAND')).toBe(false);

      // Abba's turn with Nael in Cluttered Kitchen -> Team Chore OK, Errand NOT OK
      const evalAbbaTurn = getActionEvaluation(mkState('CLUTTERED', 'ABBA', kSlot));
      expect(evalAbbaTurn.legal.some((a) => a.type === 'TEAM_CHORE' && a.choreId === kTeam.id)).toBe(true);
      expect(evalAbbaTurn.legal.some((a) => a.type === 'PICK_UP_ERRAND')).toBe(false);

      // Nael ALONE in Cluttered Kitchen -> Team Chore NOT OK
      const evalNaelSolo = getActionEvaluation(mkState('CLUTTERED', 'NAEL', (kSlot + 1) % 9));
      expect(evalNaelSolo.legal.some((a) => a.type === 'TEAM_CHORE')).toBe(false);

      // Nael + Abba in BLOCKED Kitchen -> Team Chore NOT OK
      const evalBlocked = getActionEvaluation(mkState('BLOCKED', 'NAEL', kSlot));
      expect(evalBlocked.legal.some((a) => a.type === 'TEAM_CHORE')).toBe(false);
    });

    it('Mommy Errand Express: 1 free/turn cap, works in Clear & Cluttered (never Blocked, even at AP:0 with hint), and resets next round', () => {
      const base = createInitialGameState({ difficulty: 'STANDARD', seed: 22 });
      const kSlot = base.rooms.findIndex((r) => r.card.zone === 'KITCHEN');
      const kErrands = CHORE_DECK.filter((c) => c.type === 'ERRAND' && c.zone === 'KITCHEN');
      expect(kErrands.length).toBeGreaterThanOrEqual(2);

      // Blocked room at AP:0 -> Mommy CANNOT pick up or deliver even with free errand unused, and gets Blocked hint!
      const otherSlot = (kSlot + 1) % 9;
      const mommyBlocked0AP: GameState = {
        ...base,
        rooms: base.rooms.map((r, i) => ({ ...r, state: i === kSlot ? 'BLOCKED' : 'CLEAR' })),
        choreRow: [kErrands[0]],
        activeHelperId: 'MOMMY',
        actionsRemaining: 0,
        mommyFreeErrandUsed: false,
        phase: 'TURN',
        helpers: {
          ABBA: { id: 'ABBA', slotIndex: otherSlot, carriedErrands: [] },
          NAEL: { id: 'NAEL', slotIndex: otherSlot, carriedErrands: [] },
          MOMMY: { id: 'MOMMY', slotIndex: kSlot, carriedErrands: [] },
          MEKIMI: { id: 'MEKIMI', slotIndex: otherSlot, carriedErrands: [] },
        },
      };
      const evalBlocked = getActionEvaluation(mommyBlocked0AP);
      expect(evalBlocked.legal.some((a) => a.type === 'PICK_UP_ERRAND')).toBe(false);
      expect(evalBlocked.disabledHints.some((h) => h.reason.includes('Red Blocked'))).toBe(true);

      // Cluttered room at AP:0 -> 1st pickup is FREE, 2nd pickup cannot happen at AP:0 (strictly 1 free/turn!)
      const mommyClut0AP: GameState = {
        ...mommyBlocked0AP,
        rooms: base.rooms.map((r, i) => ({ ...r, state: i === kSlot ? 'CLUTTERED' : 'CLEAR' })),
        choreRow: [kErrands[0], kErrands[1]],
      };
      const after1Free = applyAction(mommyClut0AP, `PICKUP_${kErrands[0].id}`);
      expect(after1Free.mommyFreeErrandUsed).toBe(true);
      expect(after1Free.helpers.MOMMY.carriedErrands).toHaveLength(1);
      // No free actions remain -> smoothly transitions to EVENT_READY!
      expect(after1Free.phase).toBe('EVENT_READY');

      // Advance full round back to Mommy -> mommyFreeErrandUsed resets to false!
      let cur = { ...after1Free, turnInRound: 3 };
      for (let i = 0; i < 4; i++) {
        if (cur.phase === 'TURN') cur = applyEndTurnActions(cur);
        if (cur.phase === 'EVENT_READY') cur = applyEventFlip(cur);
        if (cur.phase === 'EVENT_RESOLVED') cur = applyAdvanceTurn(cur);
      }
      expect(cur.activeHelperId).toBe('MOMMY');
      expect(cur.mommyFreeErrandUsed).toBe(false);
    });

    it('Free Handoffs work at AP:2, AP:1, and AP:0 in any order when sharing a room (incl. Blocked) and fail across different rooms', () => {
      const base = createInitialGameState({ difficulty: 'STANDARD', seed: 91 });
      const err1 = CHORE_DECK.find((c) => c.type === 'ERRAND')!;
      const err2 = CHORE_DECK.find((c) => c.type === 'ERRAND' && c.id !== err1.id)!;

      // Different rooms -> no handoffs
      const apartState: GameState = {
        ...base,
        activeHelperId: 'ABBA',
        actionsRemaining: 2,
        helpers: {
          ...base.helpers,
          ABBA: { id: 'ABBA', slotIndex: 0, carriedErrands: [err1] },
          NAEL: { id: 'NAEL', slotIndex: 2, carriedErrands: [err2] },
        },
      };
      expect(
        getActionEvaluation(apartState).legal.some(
          (a) => a.type === 'GIVE_ERRAND' || a.type === 'TAKE_ERRAND',
        ),
      ).toBe(false);

      // Same Blocked room: test GIVE at AP:2, WALK-in / TAKE at AP:1, and GIVE+TAKE at AP:0!
      let s: GameState = {
        ...base,
        rooms: base.rooms.map((r, i) => ({ ...r, state: i === 1 ? 'BLOCKED' : 'CLEAR' })),
        activeHelperId: 'ABBA',
        actionsRemaining: 2,
        phase: 'TURN',
        helpers: {
          ABBA: { id: 'ABBA', slotIndex: 1, carriedErrands: [err1] },
          NAEL: { id: 'NAEL', slotIndex: 1, carriedErrands: [err2] },
          MOMMY: { id: 'MOMMY', slotIndex: 8, carriedErrands: [] },
          MEKIMI: { id: 'MEKIMI', slotIndex: 6, carriedErrands: [] },
        },
      };

      // AP:2 -> GIVE err1 to Nael (stays AP:2)
      s = applyAction(s, `GIVE_${err1.id}_TO_NAEL`);
      expect(s.actionsRemaining).toBe(2);
      expect(s.phase).toBe('TURN');

      // Spend 1 AP to Unblock slot 1 -> AP:1 -> TAKE err2 from Nael (stays AP:1)
      s = applyAction(s, 'TIDY_BLOCKED');
      expect(s.actionsRemaining).toBe(1);
      s = applyAction(s, `TAKE_${err2.id}_FROM_NAEL`);
      expect(s.actionsRemaining).toBe(1);

      // Spend 2nd AP walking to slot 0, then test AP:0 handoff staying in TURN!
      const zeroApShared: GameState = {
        ...s,
        actionsRemaining: 0,
        phase: 'TURN',
      };
      expect(getActionEvaluation(zeroApShared).legal.some((a) => a.type === 'GIVE_ERRAND')).toBe(true);
      expect(getActionEvaluation(zeroApShared).legal.some((a) => a.type === 'TAKE_ERRAND')).toBe(true);
      const afterZeroGive = applyAction(zeroApShared, `GIVE_${err2.id}_TO_NAEL`);
      expect(afterZeroGive.phase).toBe('TURN'); // Still has free TAKE available at AP:0!
      expect(afterZeroGive.actionsRemaining).toBe(0);
      const ended = applyEndTurnActions(afterZeroGive);
      expect(ended.phase).toBe('EVENT_READY');
    });

    it('handles Event Deck empty reshuffle (conserving all 72 unique cards, zero boxed Aviel / Time Flies leaks), Double Trouble all-Blocked zone, and both-empty Event piles gracefully', () => {
      const base = createInitialGameState({ difficulty: 'STANDARD', seed: 73 });
      const ic = TOOL_DECK.find((t) => t.kind === 'ICE_COFFEE')!;
      const snack = TOOL_DECK.find((t) => t.kind === 'SNACK_SUMMONS')!;
      const aviel = TOOL_DECK.find((t) => t.kind === 'EARLY_PREP')!;
      const otherTools = TOOL_DECK.filter(
        (t) => t.id !== ic.id && t.id !== snack.id && t.id !== aviel.id,
      );
      const activeSlows = SLOW_DOWN_DECK.filter((sd) => sd.kind !== 'TIME_FLIES');
      const timeFlies = SLOW_DOWN_DECK.find((sd) => sd.kind === 'TIME_FLIES')!;

      // Empty eventDeck; eventDiscard holds 17 Slow-Downs + spent Ice Coffee + spent Snack Summons; Aviel is in boxedTools!
      const preReshuffle: GameState = {
        ...base,
        readyTools: otherTools.slice(0, 4),
        boxedTools: [aviel, ...otherTools.slice(4)],
        eventDeck: [],
        eventDiscard: [
          { category: 'TOOL', card: ic },
          { category: 'TOOL', card: snack },
          ...activeSlows.map((card): EventCard => ({ category: 'SLOW_DOWN', card })),
        ],
        boxedSlowDowns: [timeFlies],
        phase: 'EVENT_READY',
        reshuffleCount: 0,
      };
      assertExact72UniqueCards(preReshuffle);

      const postReshuffle = applyEventFlip(preReshuffle);
      expect(postReshuffle.lastEvent?.reshuffledDiscard).toBe(true);
      expect(postReshuffle.reshuffleCount).toBe(1);
      expect(postReshuffle.boxedTools.some((t) => t.id === aviel.id)).toBe(true);
      expect(postReshuffle.boxedSlowDowns.map((sd) => sd.id)).toEqual(['SLOW_62']);
      assertExact72UniqueCards(postReshuffle);

      // Double Trouble where Zone 1 (Kitchen) is ALL BLOCKED and Zone 2 (Downstairs) is CLEAR -> ALL_BLOCKED + CLUTTERED
      const dtKD = SLOW_DOWN_DECK.find((s) => s.kind === 'DOUBLE_TROUBLE' && s.zones?.[0] === 'KITCHEN')!;
      const dtAllBlockedZ1: GameState = {
        ...base,
        rooms: base.rooms.map((r) => ({
          ...r,
          state: r.card.zone === 'KITCHEN' ? 'BLOCKED' : 'CLEAR',
        })),
        phase: 'EVENT_READY',
        eventDeck: [{ category: 'SLOW_DOWN', card: dtKD }],
      };
      const afterDtAllBlk = applyEventFlip(dtAllBlockedZ1);
      expect(afterDtAllBlk.lastEvent?.notes.map((n) => n.kind)).toEqual(['ALL_BLOCKED', 'CLUTTERED']);
      expect(afterDtAllBlk.rooms.some((r) => r.card.zone === 'DOWNSTAIRS' && r.state === 'CLUTTERED')).toBe(
        true,
      );

      // Both eventDeck AND eventDiscard empty -> graceful DECK_EMPTY without crash
      const emptyBoth: GameState = {
        ...base,
        eventDeck: [],
        eventDiscard: [],
        phase: 'EVENT_READY',
      };
      const afterEmpty = applyEventFlip(emptyBoth);
      expect(afterEmpty.phase).toBe('EVENT_RESOLVED');
      expect(afterEmpty.lastEvent?.drawnCard).toBeNull();
      expect(afterEmpty.lastEvent?.notes[0].kind).toBe('DECK_EMPTY');
    });

    it('preserves pure state immutability for exact Undo across turn boundaries, round Clock flips, Cleanup Phase, mid-substep, and post-WON/LOST', () => {
      const base = createInitialGameState({ difficulty: 'STANDARD', seed: 99 });
      const ic = TOOL_DECK.find((t) => t.kind === 'ICE_COFFEE')!;
      const aviel = TOOL_DECK.find((t) => t.kind === 'EARLY_PREP')!;
      const restTools = TOOL_DECK.filter((t) => t.id !== ic.id && t.id !== aviel.id);
      const z0 = base.rooms[0].card.zone;
      const lastChore = CHORE_DECK.find((c) => c.type === 'TEAM_CHORE' && c.zone === z0)!;
      const restChores = CHORE_DECK.filter((c) => c.id !== lastChore.id);

      let cur: GameState = {
        ...base,
        rooms: base.rooms.map((r, i) => ({
          ...r,
          state: i === 1 ? 'CLUTTERED' : i === 2 ? 'BLOCKED' : 'CLEAR',
        })),
        choreRow: [lastChore],
        choreDeck: [],
        doneChores: restChores.slice(0, 13),
        boxedChores: restChores.slice(13),
        readyTools: [ic, aviel],
        boxedTools: restTools.slice(5),
        eventDeck: [
          ...restTools.slice(0, 5).map((card): EventCard => ({ category: 'TOOL', card })),
          ...SLOW_DOWN_DECK.filter((sd) => sd.kind !== 'TIME_FLIES').map(
            (card): EventCard => ({ category: 'SLOW_DOWN', card }),
          ),
        ],
        eventDiscard: [],
        activeHelperId: 'MEKIMI',
        turnInRound: 4,
        actionsRemaining: 2,
        phase: 'TURN',
        helpers: {
          ABBA: { id: 'ABBA', slotIndex: 0, carriedErrands: [] },
          NAEL: { id: 'NAEL', slotIndex: 0, carriedErrands: [] },
          MOMMY: { id: 'MOMMY', slotIndex: 8, carriedErrands: [] },
          MEKIMI: { id: 'MEKIMI', slotIndex: 0, carriedErrands: [] },
        },
      };

      const history: { state: GameState; json: string }[] = [];
      const pushAndStep = (next: GameState) => {
        history.push({ state: cur, json: JSON.stringify(cur) });
        cur = next;
      };

      // Step 1: Enter Ice Coffee substep and toggle slot 1
      pushAndStep(applyAction(cur, `USE_${ic.id}`));
      pushAndStep(applySubstepChoice(cur, { type: 'TOGGLE_ICE_COFFEE_SLOT', slotIndex: 1 }));
      // Step 2: Confirm Ice Coffee (clears slot 1, 1 AP left)
      pushAndStep(applySubstepChoice(cur, { type: 'CONFIRM_ICE_COFFEE' }));
      // Step 3: Finish final Team Chore while slot 2 is Blocked -> enters Cleanup Phase!
      pushAndStep(applyAction(cur, `TEAM_${lastChore.id}`));
      expect(isCleanHouseCleanupPhase(cur)).toBe(true);
      // Step 4: Flip Event & advance across Round 1 -> Round 2 Clock flip boundary!
      pushAndStep(applyEventFlip(cur));
      pushAndStep(applyAdvanceTurn(cur));
      expect(cur.round).toBe(2);
      expect(cur.activeHelperId).toBe('ABBA');
      expect(cur.clockRow.filter((c) => c.flipped)).toHaveLength(1);
      // Step 5: Move Abba toward Blocked slot 2 and unblock -> WON!
      pushAndStep(applyMove(cur, 1));
      pushAndStep(applyMove(cur, 2));
      pushAndStep(applyEventFlip(cur));
      pushAndStep(applyAdvanceTurn(cur));
      // Jump straight to Abba unblocking slot 2 for post-WON undo verification
      const preWin: GameState = { ...cur, activeHelperId: 'ABBA', actionsRemaining: 1, phase: 'TURN' };
      cur = preWin;
      pushAndStep(applyAction(cur, 'TIDY_BLOCKED'));
      expect(cur.phase).toBe('WON');

      // Pop EVERY snapshot in reverse and verify ZERO mutation occurred anywhere in the undo chain!
      for (let i = history.length - 1; i >= 0; i--) {
        const snap = history[i];
        expect(JSON.stringify(snap.state)).toBe(snap.json);
        assertExact72UniqueCards(snap.state);
      }
    });
  });
});
