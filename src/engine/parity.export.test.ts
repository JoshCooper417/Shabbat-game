import { describe, expect, it } from 'vitest';
import { getActionEvaluation } from './actions';
import { countAllPhysicalCards } from './helpers';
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

type TraceCommand =
  | { kind: 'MOVE'; targetSlot: number }
  | { kind: 'ACTION'; actionId: string }
  | { kind: 'USE_ICE_COFFEE'; actionId: string; toolId: string; slots: number[] }
  | { kind: 'USE_SNACK_SUMMONS'; actionId: string; toolId: string; targetHelperId: HelperId }
  | { kind: 'END_TURN_ACTIONS' }
  | { kind: 'EVENT_FLIP' }
  | { kind: 'ADVANCE_TURN' };

interface TraceStep {
  step: number;
  tag: string;
  mechanics: string[];
  pre_state: StateSnapshot;
  legal_moves: Array<{ targetSlot: number; kind: 'WALK' | 'TURBO_CRAWL' }>;
  legal_action_ids: string[];
  command: TraceCommand;
  post_state: StateSnapshot;
}

interface TraceBundle {
  name: string;
  description: string;
  difficulty: DifficultyId;
  seed: number;
  fork_from_trace?: string;
  fork_from_step?: number;
  initial_state: StateSnapshot;
  steps: TraceStep[];
  final_phase: GamePhase;
  mechanics_covered: string[];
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

class TraceRecorder {
  public state: GameState;
  public readonly initialSnapshot: StateSnapshot;
  public readonly steps: TraceStep[] = [];
  private readonly mechanicsSet = new Set<string>();

  constructor(initialState: GameState) {
    this.state = initialState;
    this.initialSnapshot = snapshotState(initialState);
  }

  private record(command: TraceCommand, tag: string, mechanics: string[]): GameState {
    const preSnapshot = snapshotState(this.state);
    const legalMoves =
      this.state.phase === 'TURN'
        ? getLegalMoves(this.state).map((m) => ({ targetSlot: m.targetSlot, kind: m.kind }))
        : [];
    const legalActionIds =
      this.state.phase === 'TURN' ? getActionEvaluation(this.state).legal.map((a) => a.id) : [];

    let next: GameState;
    switch (command.kind) {
      case 'MOVE': {
        expect(legalMoves.some((m) => m.targetSlot === command.targetSlot)).toBe(true);
        next = applyMove(this.state, command.targetSlot);
        break;
      }
      case 'ACTION': {
        expect(legalActionIds).toContain(command.actionId);
        next = applyAction(this.state, command.actionId);
        break;
      }
      case 'USE_ICE_COFFEE': {
        expect(legalActionIds).toContain(command.actionId);
        let sub = applyAction(this.state, command.actionId);
        expect(sub.phase).toBe('SUBSTEP');
        expect(sub.pendingSubstep?.kind).toBe('ICE_COFFEE_PICK');
        for (const slot of command.slots) {
          sub = applySubstepChoice(sub, { type: 'TOGGLE_ICE_COFFEE_SLOT', slotIndex: slot });
        }
        expect(
          sub.pendingSubstep?.kind === 'ICE_COFFEE_PICK'
            ? sub.pendingSubstep.selectedSlots
            : [],
        ).toEqual(command.slots);
        next = applySubstepChoice(sub, { type: 'CONFIRM_ICE_COFFEE' });
        break;
      }
      case 'USE_SNACK_SUMMONS': {
        expect(legalActionIds).toContain(command.actionId);
        const sub = applyAction(this.state, command.actionId);
        expect(sub.phase).toBe('SUBSTEP');
        expect(sub.pendingSubstep?.kind).toBe('SNACK_SUMMONS_PICK');
        next = applySubstepChoice(sub, {
          type: 'PICK_SNACK_HELPER',
          helperId: command.targetHelperId,
        });
        break;
      }
      case 'END_TURN_ACTIONS': {
        expect(this.state.phase).toBe('TURN');
        next = applyEndTurnActions(this.state);
        break;
      }
      case 'EVENT_FLIP': {
        expect(this.state.phase).toBe('EVENT_READY');
        next = applyEventFlip(this.state);
        break;
      }
      case 'ADVANCE_TURN': {
        expect(this.state.phase).toBe('EVENT_RESOLVED');
        next = applyAdvanceTurn({ ...this.state, eventDrawsRemaining: 0 });
        break;
      }
    }

    expect(next).not.toBe(this.state);
    const postSnapshot = snapshotState(next);
    for (const m of mechanics) this.mechanicsSet.add(m);

    this.steps.push({
      step: this.steps.length,
      tag,
      mechanics,
      pre_state: preSnapshot,
      legal_moves: legalMoves,
      legal_action_ids: legalActionIds,
      command,
      post_state: postSnapshot,
    });

    this.state = next;
    return next;
  }

  public move(targetSlot: number, tag: string, mechanics: string[] = ['WALK']): GameState {
    return this.record({ kind: 'MOVE', targetSlot }, tag, mechanics);
  }

  public action(actionId: string, tag: string, mechanics: string[] = []): GameState {
    return this.record({ kind: 'ACTION', actionId }, tag, mechanics);
  }

  public iceCoffee(
    toolId: string,
    slots: number[],
    tag: string,
    mechanics: string[] = ['ICE_COFFEE_2_ROOMS'],
  ): GameState {
    return this.record(
      { kind: 'USE_ICE_COFFEE', actionId: `USE_${toolId}`, toolId, slots },
      tag,
      mechanics,
    );
  }

  public snackSummons(
    toolId: string,
    targetHelperId: HelperId,
    tag: string,
    mechanics: string[] = ['STRATEGIC_SNACK_SUMMONS'],
  ): GameState {
    return this.record(
      { kind: 'USE_SNACK_SUMMONS', actionId: `USE_${toolId}`, toolId, targetHelperId },
      tag,
      mechanics,
    );
  }

  public endTurn(tag: string, mechanics: string[] = ['END_TURN_ACTIONS']): GameState {
    return this.record({ kind: 'END_TURN_ACTIONS' }, tag, mechanics);
  }

  public eventFlip(tag: string, mechanics: string[] = []): GameState {
    return this.record({ kind: 'EVENT_FLIP' }, tag, mechanics);
  }

  public advanceTurn(tag: string, mechanics: string[] = []): GameState {
    return this.record({ kind: 'ADVANCE_TURN' }, tag, mechanics);
  }

  public toBundle(meta: {
    name: string;
    description: string;
    fork_from_trace?: string;
    fork_from_step?: number;
  }): TraceBundle {
    return {
      name: meta.name,
      description: meta.description,
      difficulty: this.state.difficulty,
      seed: this.state.seed,
      ...(meta.fork_from_trace !== undefined ? { fork_from_trace: meta.fork_from_trace } : {}),
      ...(meta.fork_from_step !== undefined ? { fork_from_step: meta.fork_from_step } : {}),
      initial_state: this.initialSnapshot,
      steps: this.steps,
      final_phase: this.state.phase,
      mechanics_covered: Array.from(this.mechanicsSet).sort(),
    };
  }
}

async function writeGoldenJson(payload: unknown): Promise<string> {
  const fsMod = 'node:fs';
  const pathMod = 'node:path';
  const urlMod = 'node:url';
  const fs = (await import(/* @vite-ignore */ fsMod)) as {
    mkdirSync(path: string, options: { recursive: boolean }): void;
    writeFileSync(path: string, content: string, encoding: string): void;
  };
  const path = (await import(/* @vite-ignore */ pathMod)) as {
    dirname(p: string): string;
    resolve(...segments: string[]): string;
  };
  const url = (await import(/* @vite-ignore */ urlMod)) as {
    fileURLToPath(u: string): string;
  };

  const here = path.dirname(url.fileURLToPath(import.meta.url));
  const outPath = path.resolve(here, '../../sim/tests/ts_parity_golden.json');
  fs.mkdirSync(path.dirname(outPath), { recursive: true });
  fs.writeFileSync(outPath, `${JSON.stringify(payload)}\n`, 'utf8');
  return outPath;
}

describe('TS -> Python Parity Golden Fixture Export', () => {
  it('exports 10 deterministic initial setups and comprehensive golden trace + edge branches', async () => {
    // -------------------------------------------------------------------------
    // 1. Exact Initial Setups across 10 seeds (BEGINNER 1..3, STANDARD 10..13, HARD 20..22)
    // -------------------------------------------------------------------------
    const setupSpecs: Array<{ difficulty: DifficultyId; seed: number }> = [
      { difficulty: 'BEGINNER', seed: 1 },
      { difficulty: 'BEGINNER', seed: 2 },
      { difficulty: 'BEGINNER', seed: 3 },
      { difficulty: 'STANDARD', seed: 10 },
      { difficulty: 'STANDARD', seed: 11 },
      { difficulty: 'STANDARD', seed: 12 },
      { difficulty: 'STANDARD', seed: 13 },
      { difficulty: 'HARD', seed: 20 },
      { difficulty: 'HARD', seed: 21 },
      { difficulty: 'HARD', seed: 22 },
    ];

    const setups = setupSpecs.map(({ difficulty, seed }) => {
      const state = createInitialGameState({ difficulty, seed });
      return {
        difficulty,
        seed,
        state: snapshotState(state),
      };
    });

    // -------------------------------------------------------------------------
    // 2. Comprehensive Main Golden Trace (STANDARD seed 3 — unmutated real setup -> WON)
    // -------------------------------------------------------------------------
    const mainInit = createInitialGameState({ difficulty: 'STANDARD', seed: 3, customMissionCount: 13 });
    const rec = new TraceRecorder(mainInit);

    // === ROUND 1 ===
    // Turn 1 (ABBA @ 0 DOWNSTAIRS): Walk to Cluttered slot 1 (UPSTAIRS) to arm Clutter Guard
    rec.move(1, 'r1_t1_abba_walk_cluttered_upstairs', ['WALK']);
    rec.endTurn('r1_t1_abba_end_early_hold_guard', ['END_TURN_ACTIONS']);
    rec.eventFlip('r1_t1_event_tool_aviel_42', ['EVENT_TOOL']);
    expect(rec.state.lastEvent?.drawnCard?.card.id).toBe('TOOL_42');
    rec.advanceTurn('r1_t1_advance_to_nael');

    // Turn 2 (NAEL @ 2 TABLE): Normal Pick Up Errand + Walk -> Double Trouble + Abba Clutter Guard!
    rec.action('PICKUP_CHORE_24', 'r1_t2_nael_pickup_errand_24', ['PICK_UP_ERRAND_NORMAL']);
    rec.move(5, 'r1_t2_nael_walk_kitchen_5', ['WALK']);
    expect(rec.state.phase).toBe('EVENT_READY');
    rec.eventFlip('r1_t2_event_double_trouble_abba_guard', [
      'DOUBLE_TROUBLE',
      'ABBA_CLUTTER_GUARD',
    ]);
    expect(rec.state.lastEvent?.drawnCard?.card.id).toBe('SLOW_61');
    expect(rec.state.rooms[7].state).toBe('BLOCKED'); // TABLE resolved to Blocked
    expect(rec.state.rooms[1].state).toBe('CLUTTERED'); // UPSTAIRS canceled by Abba Clutter Guard!
    expect(rec.state.lastEvent?.notes.map((n) => n.kind)).toEqual(['BLOCKED', 'BARRIER']);
    rec.advanceTurn('r1_t2_advance_to_mommy');

    // Turn 3 (MOMMY @ 8 UPSTAIRS): Walk -> Walk -> 0-AP Free Errand Pick Up!
    rec.move(5, 'r1_t3_mommy_walk_5', ['WALK']);
    rec.move(2, 'r1_t3_mommy_walk_2_enter_0ap_free_window', ['WALK']);
    expect(rec.state.phase).toBe('TURN');
    expect(rec.state.actionsRemaining).toBe(0);
    expect(rec.state.mommyFreeErrandUsed).toBe(false);
    rec.action('PICKUP_CHORE_19', 'r1_t3_mommy_0ap_free_pickup_19', ['MOMMY_0AP_FREE_ERRAND']);
    expect(rec.state.mommyFreeErrandUsed).toBe(true);
    expect(rec.state.phase).toBe('EVENT_READY');
    rec.eventFlip('r1_t3_event_upstairs_guarded_by_abba', [
      'SINGLE_ZONE_SLOW_DOWN',
      'ABBA_CLUTTER_GUARD',
    ]);
    expect(rec.state.rooms[1].state).toBe('CLUTTERED');
    rec.advanceTurn('r1_t3_advance_to_mekimi');

    // Turn 4 (MEKIMI @ 6 DOWNSTAIRS): Turbo Crawl -> Team Chore (Clear) -> 0-AP Free Handoff window (Mommy carries CHORE_19) -> End Turn -> Single-Zone -> EOR Clock flip
    rec.move(2, 'r1_t4_mekimi_turbo_crawl_to_2', ['MEKIMI_TURBO_CRAWL']);
    rec.action('TEAM_CHORE_20', 'r1_t4_mekimi_team_chore_clear_20', ['TEAM_CHORE_CLEAR']);
    expect(rec.state.phase).toBe('TURN');
    expect(rec.state.actionsRemaining).toBe(0);
    rec.endTurn('r1_t4_mekimi_end_0ap_free_handoff_window', [
      'ZERO_AP_FREE_HANDOFF_WINDOW',
      'END_TURN_ACTIONS',
    ]);
    expect(rec.state.phase).toBe('EVENT_READY');
    rec.eventFlip('r1_t4_event_single_zone_downstairs_clutter', ['SINGLE_ZONE_SLOW_DOWN']);
    expect(rec.state.rooms[0].state).toBe('CLUTTERED');
    rec.advanceTurn('r1_t4_eor_clock_flip_1', ['END_OF_ROUND_CLOCK_FLIP']);
    expect(rec.state.round).toBe(2);
    expect(rec.state.clockRow[0].flipped).toBe(true);

    // === ROUND 2 ===
    // Turn 5 (ABBA @ 1): Walk 1 -> 4 -> 7 (Blocked TABLE)
    rec.move(4, 'r2_t5_abba_walk_4', ['WALK']);
    rec.move(7, 'r2_t5_abba_walk_blocked_7', ['WALK']);
    expect(rec.state.phase).toBe('EVENT_READY');
    rec.eventFlip('r2_t5_event_tool_aviel_44', ['EVENT_TOOL']);
    rec.advanceTurn('r2_t5_advance_to_nael');

    // Turn 6 (NAEL @ 5 KITCHEN): Deliver Errand (normal) + Ice Coffee Boost (2 rooms: slots 0 & 1)
    rec.action('DELIVER_CHORE_24', 'r2_t6_nael_deliver_errand_24', ['DELIVER_ERRAND_NORMAL']);
    rec.iceCoffee('TOOL_38', [0, 1], 'r2_t6_nael_ice_coffee_2_rooms', ['ICE_COFFEE_2_ROOMS']);
    expect(rec.state.rooms[0].state).toBe('CLEAR');
    expect(rec.state.rooms[1].state).toBe('CLEAR');
    expect(rec.state.eventDiscard.some((e) => e.card.id === 'TOOL_38')).toBe(true);
    expect(rec.state.phase).toBe('EVENT_READY');
    rec.eventFlip('r2_t6_event_tool_ice_coffee_35', ['EVENT_TOOL']);
    rec.advanceTurn('r2_t6_advance_to_mommy');

    // Turn 7 (MOMMY @ 2 TABLE, with Mekimi): Free Handoff (Give & Take) + Cousin Aviel Shield + Walk + 0-AP Free Pickup
    rec.action('GIVE_CHORE_19_TO_MEKIMI', 'r2_t7_mommy_free_handoff_give_19', [
      'FREE_HANDOFF_GIVE',
    ]);
    expect(rec.state.actionsRemaining).toBe(2);
    rec.action('TAKE_CHORE_19_FROM_MEKIMI', 'r2_t7_mommy_free_handoff_take_19', [
      'FREE_HANDOFF_TAKE',
    ]);
    expect(rec.state.actionsRemaining).toBe(2);
    rec.action('USE_TOOL_43', 'r2_t7_mommy_play_aviel_43_shield', ['COUSIN_AVIEL_PLAY']);
    expect(rec.state.clockShields.map((t) => t.id)).toEqual(['TOOL_43']);
    rec.move(5, 'r2_t7_mommy_walk_5_kitchen', ['WALK']);
    expect(rec.state.phase).toBe('TURN');
    expect(rec.state.actionsRemaining).toBe(0);
    rec.action('PICKUP_CHORE_17', 'r2_t7_mommy_0ap_free_pickup_17', ['MOMMY_0AP_FREE_ERRAND']);
    // Mommy is at slot 5 with Nael and carries errands -> stays in TURN for optional Free Handoff
    expect(rec.state.phase).toBe('TURN');
    rec.endTurn('r2_t7_mommy_end_0ap_free_handoff_window', [
      'ZERO_AP_FREE_HANDOFF_WINDOW',
      'END_TURN_ACTIONS',
    ]);
    expect(rec.state.phase).toBe('EVENT_READY');
    rec.eventFlip('r2_t7_event_kitchen_clutter_slot_3', ['SINGLE_ZONE_SLOW_DOWN']);
    expect(rec.state.rooms[3].state).toBe('CLUTTERED');
    rec.advanceTurn('r2_t7_advance_to_mekimi');

    // Turn 8 (MEKIMI @ 2): Walk 2 -> 5 + Team Chore KITCHEN + EOR blocked by Cousin Aviel!
    rec.move(5, 'r2_t8_mekimi_walk_5', ['WALK']);
    rec.action('TEAM_CHORE_31', 'r2_t8_mekimi_team_chore_31', ['TEAM_CHORE_CLEAR']);
    expect(rec.state.phase).toBe('TURN'); // Mommy at slot 5 carries errands -> Free Handoff legal
    rec.endTurn('r2_t8_mekimi_end_0ap_free_handoff_window', ['END_TURN_ACTIONS']);
    rec.eventFlip('r2_t8_event_downstairs_clutter_slot_0', ['SINGLE_ZONE_SLOW_DOWN']);
    expect(rec.state.rooms[0].state).toBe('CLUTTERED');
    rec.advanceTurn('r2_t8_eor_blocked_by_aviel_43', ['COUSIN_AVIEL_BLOCKS_EOR_CLOCK']);
    expect(rec.state.round).toBe(3);
    expect(rec.state.clockRow.filter((c) => c.flipped)).toHaveLength(1); // Still only 1 flipped!
    expect(rec.state.clockShields).toHaveLength(0);
    expect(rec.state.boxedTools.some((t) => t.id === 'TOOL_43')).toBe(true);

    // === ROUND 3 ===
    // Turn 9 (ABBA @ 7 BLOCKED, ALONE): Abba Solo Cleanup! + Walk 4 -> Kitchen Cluttered->Blocked
    rec.action('TIDY_BLOCKED', 'r3_t9_abba_solo_unblock_7', ['UNBLOCK_BLOCKED_ABBA_SOLO']);
    expect(rec.state.rooms[7].state).toBe('CLEAR');
    rec.move(4, 'r3_t9_abba_walk_4', ['WALK']);
    rec.eventFlip('r3_t9_event_kitchen_slot_3_flips_blocked', ['SINGLE_ZONE_SLOW_DOWN']);
    expect(rec.state.rooms[3].state).toBe('BLOCKED');
    rec.advanceTurn('r3_t9_advance_to_nael');

    // Turn 10 (NAEL @ 5): Team Chore KITCHEN + Walk 4
    rec.action('TEAM_CHORE_18', 'r3_t10_nael_team_chore_18', ['TEAM_CHORE_CLEAR']);
    rec.move(4, 'r3_t10_nael_walk_4', ['WALK']);
    rec.eventFlip('r3_t10_event_upstairs_slot_1_cluttered', ['SINGLE_ZONE_SLOW_DOWN']);
    expect(rec.state.rooms[1].state).toBe('CLUTTERED');
    rec.advanceTurn('r3_t10_advance_to_mommy');

    // --- FORK POINT A: Before Turn 11 (SLOW_62 Time Flies is on top of eventDeck!) ---
    const forkBeforeTimeFliesStep = rec.steps.length;
    const forkBeforeTimeFliesState = rec.state;
    expect(forkBeforeTimeFliesState.eventDeck[0].card.id).toBe('SLOW_62');

    // Turn 11 (MOMMY @ 5): Play Aviel TOOL_42 + Walk 2 + 0-AP Free Deliver 17 -> Time Flies WITH Aviel shield!
    rec.action('USE_TOOL_42', 'r3_t11_mommy_play_aviel_42_for_time_flies', ['COUSIN_AVIEL_PLAY']);
    rec.move(2, 'r3_t11_mommy_walk_2_table', ['WALK']);
    rec.action('DELIVER_CHORE_17', 'r3_t11_mommy_0ap_free_deliver_17', ['MOMMY_0AP_FREE_ERRAND']);
    expect(rec.state.phase).toBe('EVENT_READY');
    rec.eventFlip('r3_t11_event_time_flies_shielded', ['TIME_FLIES_SHIELDED']);
    expect(rec.state.lastEvent?.drawnCard?.card.id).toBe('SLOW_62');
    expect(rec.state.clockRow.filter((c) => c.flipped)).toHaveLength(1); // Shield blocked Clock flip!
    expect(rec.state.rooms[5].state).toBe('CLUTTERED'); // Kitchen Slow-Down still resolved!
    expect(rec.state.boxedSlowDowns.some((sd) => sd.id === 'SLOW_62')).toBe(true);
    expect(rec.state.boxedTools.some((t) => t.id === 'TOOL_42')).toBe(true);
    rec.advanceTurn('r3_t11_advance_to_mekimi');

    // Turn 12 (MEKIMI @ 5 CLUTTERED): Tidy Cluttered! + Turbo Crawl to Blocked 3 -> EOR Clock flip 2
    rec.action('TIDY_CLUTTERED', 'r3_t12_mekimi_tidy_cluttered_5', ['TIDY_CLUTTERED']);
    expect(rec.state.rooms[5].state).toBe('CLEAR');
    rec.move(3, 'r3_t12_mekimi_turbo_crawl_blocked_3', ['MEKIMI_TURBO_CRAWL']);
    rec.eventFlip('r3_t12_event_table_slot_2_cluttered', ['SINGLE_ZONE_SLOW_DOWN']);
    expect(rec.state.rooms[2].state).toBe('CLUTTERED');
    rec.advanceTurn('r3_t12_eor_clock_flip_2', ['END_OF_ROUND_CLOCK_FLIP']);
    expect(rec.state.round).toBe(4);
    expect(rec.state.clockRow.filter((c) => c.flipped)).toHaveLength(2);

    // === ROUND 4 ===
    // Turn 13 (ABBA @ 4): Walk to Cluttered slot 1 (UPSTAIRS) to arm Clutter Guard + prep Nael Cluttered Chore
    rec.move(1, 'r4_t13_abba_walk_cluttered_1', ['WALK']);
    rec.endTurn('r4_t13_abba_end_early_hold_1', ['END_TURN_ACTIONS']);
    rec.eventFlip('r4_t13_event_double_trouble_kitchen_downstairs', ['DOUBLE_TROUBLE']);
    expect(rec.state.rooms[5].state).toBe('CLUTTERED');
    expect(rec.state.rooms[0].state).toBe('BLOCKED');
    rec.advanceTurn('r4_t13_advance_to_nael');

    // Turn 14 (NAEL @ 4): Walk to Cluttered slot 1 + Team Chore (Nael Cluttered — Nael's turn!)
    rec.move(1, 'r4_t14_nael_walk_cluttered_1', ['WALK']);
    rec.action('TEAM_CHORE_30', 'r4_t14_nael_team_chore_cluttered_30', [
      'TEAM_CHORE_NAEL_CLUTTERED',
    ]);
    expect(rec.state.rooms[1].state).toBe('CLUTTERED');
    rec.eventFlip('r4_t14_event_upstairs_guarded_by_abba', [
      'SINGLE_ZONE_SLOW_DOWN',
      'ABBA_CLUTTER_GUARD',
    ]);
    rec.advanceTurn('r4_t14_advance_to_mommy');

    // Turn 15 (MOMMY @ 2 CLUTTERED): Walk to Cluttered slot 1 -> Mommy Free Errand in Cluttered room! -> Walk back to 2
    rec.move(1, 'r4_t15_mommy_walk_cluttered_1', ['WALK']);
    rec.action('PICKUP_CHORE_34', 'r4_t15_mommy_free_pickup_in_cluttered_1', [
      'MOMMY_FREE_ERRAND_CLUTTERED',
    ]);
    expect(rec.state.actionsRemaining).toBe(1); // Free!
    expect(rec.state.mommyFreeErrandUsed).toBe(true);
    rec.move(2, 'r4_t15_mommy_walk_cluttered_2', ['WALK']);
    expect(rec.state.phase).toBe('EVENT_READY');
    rec.eventFlip('r4_t15_event_downstairs_slot_6_cluttered', ['SINGLE_ZONE_SLOW_DOWN']);
    expect(rec.state.rooms[6].state).toBe('CLUTTERED');
    rec.advanceTurn('r4_t15_advance_to_mekimi');

    // Turn 16 (MEKIMI @ 3 BLOCKED, ALONE): Verify solo non-Abba cannot unblock, then Turbo Crawl to Cluttered 1 + Team Chore via Nael on teammate's turn!
    expect(getActionEvaluation(rec.state).legal.some((a) => a.id === 'TIDY_BLOCKED')).toBe(false);
    rec.move(1, 'r4_t16_mekimi_turbo_crawl_cluttered_1', ['MEKIMI_TURBO_CRAWL']);
    rec.action('TEAM_CHORE_21', 'r4_t16_mekimi_team_chore_cluttered_via_nael_21', [
      'TEAM_CHORE_NAEL_CLUTTERED',
    ]);
    expect(rec.state.choreDeck).toHaveLength(0);
    rec.eventFlip('r4_t16_event_kitchen_slot_5_blocked', ['SINGLE_ZONE_SLOW_DOWN']);
    expect(rec.state.rooms[5].state).toBe('BLOCKED');
    rec.advanceTurn('r4_t16_eor_clock_flip_3', ['END_OF_ROUND_CLOCK_FLIP']);
    expect(rec.state.round).toBe(5);
    expect(rec.state.clockRow.filter((c) => c.flipped)).toHaveLength(3);

    // === ROUND 5 ===
    // Turn 17 (ABBA @ 1): Walk to Blocked slot 0 + Solo Unblock -> draws TOOL_40 (Snack Summons!)
    rec.move(0, 'r5_t17_abba_walk_blocked_0', ['WALK']);
    rec.action('TIDY_BLOCKED', 'r5_t17_abba_solo_unblock_0', ['UNBLOCK_BLOCKED_ABBA_SOLO']);
    expect(rec.state.rooms[0].state).toBe('CLEAR');
    rec.eventFlip('r5_t17_event_tool_snack_summons_40', ['EVENT_TOOL']);
    expect(rec.state.lastEvent?.drawnCard?.card.id).toBe('TOOL_40');
    rec.advanceTurn('r5_t17_advance_to_nael');

    // Turn 18 (NAEL @ 1): Walk 0 + Strategic Snack Summons (pulls Mommy + 2 carried Errands from slot 2 -> slot 0!)
    rec.move(0, 'r5_t18_nael_walk_0', ['WALK']);
    rec.snackSummons('TOOL_40', 'MOMMY', 'r5_t18_nael_snack_summons_mommy', [
      'STRATEGIC_SNACK_SUMMONS',
    ]);
    expect(rec.state.helpers.MOMMY.slotIndex).toBe(0);
    expect(rec.state.helpers.MOMMY.carriedErrands.map((c) => c.id)).toEqual([
      'CHORE_19',
      'CHORE_34',
    ]);
    expect(rec.state.eventDiscard.some((e) => e.card.id === 'TOOL_40')).toBe(true);
    expect(rec.state.phase).toBe('TURN'); // Mommy in slot 0 carries errands -> Free Handoff legal
    rec.endTurn('r5_t18_nael_end_0ap_free_handoff_window', ['END_TURN_ACTIONS']);
    rec.eventFlip('r5_t18_event_downstairs_slot_6_blocked', ['SINGLE_ZONE_SLOW_DOWN']);
    expect(rec.state.rooms[6].state).toBe('BLOCKED');
    rec.advanceTurn('r5_t18_advance_to_mommy');

    // Turn 19 (MOMMY @ 0 DOWNSTAIRS CLEAR): Free Deliver 19 + Pick Up 25 + Team Chore 28
    rec.action('DELIVER_CHORE_19', 'r5_t19_mommy_free_deliver_19', ['MOMMY_FREE_ERRAND']);
    rec.action('PICKUP_CHORE_25', 'r5_t19_mommy_paid_pickup_25', ['PICK_UP_ERRAND_NORMAL']);
    rec.action('TEAM_CHORE_28', 'r5_t19_mommy_team_chore_28', ['TEAM_CHORE_CLEAR']);
    expect(rec.state.phase).toBe('TURN'); // Mommy at slot 0 with Abba & Nael still carries errands
    rec.endTurn('r5_t19_mommy_end_0ap_free_handoff_window', ['END_TURN_ACTIONS']);
    rec.eventFlip('r5_t19_event_table_slot_2_blocked', ['SINGLE_ZONE_SLOW_DOWN']);
    expect(rec.state.rooms[2].state).toBe('BLOCKED');
    rec.advanceTurn('r5_t19_advance_to_mekimi');

    // Turn 20 (MEKIMI @ 1): Turbo Crawl to Blocked slot 3 (wait for Nael for 2-Helper Unblock!)
    rec.move(3, 'r5_t20_mekimi_turbo_crawl_blocked_3', ['MEKIMI_TURBO_CRAWL']);
    rec.endTurn('r5_t20_mekimi_wait_at_blocked_3', ['END_TURN_ACTIONS']);
    rec.eventFlip('r5_t20_event_upstairs_slot_1_blocked', ['SINGLE_ZONE_SLOW_DOWN']);
    expect(rec.state.rooms[1].state).toBe('BLOCKED');
    rec.advanceTurn('r5_t20_eor_clock_flip_4', ['END_OF_ROUND_CLOCK_FLIP']);
    expect(rec.state.round).toBe(6);
    expect(rec.state.clockRow.filter((c) => c.flipped)).toHaveLength(4);

    // === ROUND 6 ===
    // Turn 21 (ABBA @ 0): Team Chore 32 + Walk 1
    rec.action('TEAM_CHORE_32', 'r6_t21_abba_team_chore_32', ['TEAM_CHORE_CLEAR']);
    rec.move(1, 'r6_t21_abba_walk_1', ['WALK']);
    rec.eventFlip('r6_t21_event_table_slot_7_cluttered', ['SINGLE_ZONE_SLOW_DOWN']);
    expect(rec.state.rooms[7].state).toBe('CLUTTERED');
    rec.advanceTurn('r6_t21_advance_to_nael');

    // Turn 22 (NAEL @ 0): Walk to Blocked slot 3 (joining Mekimi, NO Abba!) -> 2-Helper Unblock Blocked!
    rec.move(3, 'r6_t22_nael_walk_blocked_3', ['WALK']);
    rec.action('TIDY_BLOCKED', 'r6_t22_nael_mekimi_2helper_unblock_3', [
      'UNBLOCK_BLOCKED_2_HELPER',
    ]);
    expect(rec.state.rooms[3].state).toBe('CLEAR');
    rec.eventFlip('r6_t22_event_table_slot_7_blocked_deck_empties', ['SINGLE_ZONE_SLOW_DOWN']);
    expect(rec.state.rooms[7].state).toBe('BLOCKED');
    expect(rec.state.eventDeck).toHaveLength(0); // Event Deck is now EMPTY!
    rec.advanceTurn('r6_t22_advance_to_mommy');

    // Turn 23 (MOMMY @ 0): Walk 3 -> Walk 4 -> 0-AP Free Deliver 25 -> EVENT DISCARD RESHUFFLE!
    rec.move(3, 'r6_t23_mommy_walk_3', ['WALK']);
    rec.move(4, 'r6_t23_mommy_walk_4_upstairs', ['WALK']);
    expect(rec.state.phase).toBe('TURN');
    expect(rec.state.actionsRemaining).toBe(0);
    rec.action('DELIVER_CHORE_25', 'r6_t23_mommy_0ap_free_deliver_25', ['MOMMY_0AP_FREE_ERRAND']);
    expect(rec.state.phase).toBe('EVENT_READY');
    expect(rec.state.eventDeck).toHaveLength(0);
    expect(rec.state.eventDiscard).toHaveLength(19);
    rec.eventFlip('r6_t23_event_discard_reshuffle', ['EVENT_DISCARD_RESHUFFLE']);
    expect(rec.state.lastEvent?.reshuffledDiscard).toBe(true);
    expect(rec.state.eventDeck).toHaveLength(18);
    rec.advanceTurn('r6_t23_advance_to_mekimi');

    // Turn 24 (MEKIMI @ 3): Turbo Crawl to Blocked slot 2 (TABLE) to prep final round win
    rec.move(2, 'r6_t24_mekimi_turbo_crawl_blocked_2', ['MEKIMI_TURBO_CRAWL']);
    rec.endTurn('r6_t24_mekimi_end_early', ['END_TURN_ACTIONS']);
    rec.eventFlip('r6_t24_event_post_reshuffle_card_2', ['POST_RESHUFFLE_EVENT']);
    rec.advanceTurn('r6_t24_eor_clock_flip_5_final_round', ['END_OF_ROUND_CLOCK_FLIP']);
    expect(rec.state.round).toBe(7);
    expect(rec.state.clockRow.filter((c) => c.flipped)).toHaveLength(5); // Only Shabbat Begins! left!

    // --- FORK POINT B: Start of Final Round (Round 7, Turn 25) -> WON vs LOST (EOR) ---
    const forkFinalRoundStep = rec.steps.length;
    const forkFinalRoundState = rec.state;

    // === ROUND 7 (Main Trace -> WON!) ===
    // Remaining chores: CHORE_29 (TEAM:TABLE) in choreRow + CHORE_34 (ERR:U->T) carried by Mommy @ 4.
    // Turn 25 (ABBA @ 1): Walk 2 (Blocked TABLE with Mekimi) -> Unblock 2 -> CLEAR!
    rec.move(2, 'r7_t25_abba_walk_blocked_2', ['WALK']);
    rec.action('TIDY_BLOCKED', 'r7_t25_abba_unblock_2', ['UNBLOCK_BLOCKED_2_HELPER']);
    expect(rec.state.rooms[2].state).toBe('CLEAR');
    rec.eventFlip('r7_t25_event', ['POST_RESHUFFLE_EVENT']);
    rec.advanceTurn('r7_t25_advance_to_nael');

    // Turn 26 (NAEL @ 3): If slot 2 was cluttered by Turn 25 event, clear it with Ice Coffee TOOL_35; otherwise walk/end!
    if (rec.state.rooms[2].state === 'CLUTTERED') {
      rec.iceCoffee('TOOL_35', [2], 'r7_t26_nael_ice_coffee_clear_slot_2', ['ICE_COFFEE_1_ROOM']);
    }
    if (rec.state.phase === 'TURN') {
      rec.endTurn('r7_t26_nael_end_turn', ['END_TURN_ACTIONS']);
    }
    rec.eventFlip('r7_t26_event', ['POST_RESHUFFLE_EVENT']);
    rec.advanceTurn('r7_t26_advance_to_mommy');

    // Turn 27 (MOMMY @ 4, carrying CHORE_34 -> TABLE):
    // Walk 4 -> 5 -> 2 (TABLE), Free Deliver CHORE_34 (works in Clear OR Cluttered!)
    // First make sure slot 2 is not BLOCKED (if Turn 26 flipped it Blocked, wait — Turn 26 cleared or left Clear so max Cluttered!)
    expect(rec.state.rooms[2].state).not.toBe('BLOCKED');
    rec.move(5, 'r7_t27_mommy_walk_5', ['WALK']);
    rec.move(2, 'r7_t27_mommy_walk_2_table', ['WALK']);
    expect(rec.state.phase).toBe('TURN');
    expect(rec.state.actionsRemaining).toBe(0);
    rec.action('DELIVER_CHORE_34', 'r7_t27_mommy_0ap_free_deliver_34', ['MOMMY_0AP_FREE_ERRAND']);
    expect(rec.state.phase).toBe('EVENT_READY');
    rec.eventFlip('r7_t27_event', ['POST_RESHUFFLE_EVENT']);
    rec.advanceTurn('r7_t27_advance_to_mekimi');

    // Turn 28 (MEKIMI @ 2, with Abba & Mommy): Tidy if Cluttered, then finish final Chore CHORE_29 -> WON!
    if (rec.state.rooms[2].state === 'CLUTTERED') {
      rec.action('TIDY_CLUTTERED', 'r7_t28_mekimi_tidy_2_before_win', ['TIDY_CLUTTERED']);
    } else if (rec.state.rooms[2].state === 'BLOCKED') {
      rec.action('TIDY_BLOCKED', 'r7_t28_mekimi_unblock_2_before_win', ['UNBLOCK_BLOCKED_2_HELPER']);
    }
    rec.action('TEAM_CHORE_29', 'r7_t28_mekimi_final_chore_win', ['TEAM_CHORE_CLEAR', 'WON_TERMINAL']);
    expect(rec.state.phase).toBe('WON');
    expect(rec.state.doneChores).toHaveLength(13);

    const mainTrace = rec.toBundle({
      name: 'golden_trace_standard_seed_3_won',
      description:
        'Full unmutated STANDARD seed 3 game across 7 rounds (28 turns) exercising Walk, Mekimi Turbo Crawl, Tidy Cluttered, Unblock Blocked (Abba solo & 2-Helper), Team Chore (Clear & Nael Cluttered on Nael and teammate turns), Pick Up & Deliver Errand (normal, Mommy Free in Cluttered, Mommy 0-AP Free), Free Handoff (Give & Take), Ice Coffee Boost (2 rooms), Strategic Snack Summons, Cousin Aviel blocking EOR and Time Flies, Single-Zone Slow-Down, Double Trouble + Abba Clutter Guard, Event Discard reshuffle (mulberry32(seed + totalTurns*7919 + round*131)), End-of-Round Clock flips, and WON terminal transition.',
    });

    // -------------------------------------------------------------------------
    // 3. Branch A: Time Flies WITHOUT Aviel Shield (forked from mainTrace before Turn 11)
    // -------------------------------------------------------------------------
    const tfUnshieldedRec = new TraceRecorder(forkBeforeTimeFliesState);
    tfUnshieldedRec.move(2, 'branch_tf_mommy_walk_2', ['WALK']);
    tfUnshieldedRec.action('DELIVER_CHORE_17', 'branch_tf_mommy_free_deliver_17', [
      'MOMMY_FREE_ERRAND',
    ]);
    tfUnshieldedRec.endTurn('branch_tf_mommy_end_without_aviel', ['END_TURN_ACTIONS']);
    tfUnshieldedRec.eventFlip('branch_tf_event_time_flies_unshielded', ['TIME_FLIES_UNSHIELDED']);
    expect(tfUnshieldedRec.state.lastEvent?.drawnCard?.card.id).toBe('SLOW_62');
    expect(tfUnshieldedRec.state.clockRow.filter((c) => c.flipped)).toHaveLength(2); // Clock flipped!
    expect(tfUnshieldedRec.state.rooms[5].state).toBe('CLUTTERED'); // Kitchen Slow-Down resolved!
    expect(tfUnshieldedRec.state.boxedSlowDowns.some((sd) => sd.id === 'SLOW_62')).toBe(true);
    tfUnshieldedRec.advanceTurn('branch_tf_advance_after_unshielded_time_flies');
    expect(tfUnshieldedRec.state.phase).toBe('TURN');
    expect(tfUnshieldedRec.state.activeHelperId).toBe('MEKIMI'); // Kept playing current round!

    const branchTimeFliesUnshielded = tfUnshieldedRec.toBundle({
      name: 'branch_time_flies_unshielded',
      description:
        'Forked from main golden trace at Turn 11 before playing Cousin Aviel: exercises Time Flies WITHOUT Aviel shield (flips Friday Afternoon Clock card, hits Kitchen, boxes SLOW_62, continues current round).',
      fork_from_trace: mainTrace.name,
      fork_from_step: forkBeforeTimeFliesStep,
    });

    // -------------------------------------------------------------------------
    // 4. Branch B: LOST via End-of-Round Clock Flip (forked from mainTrace at Round 7)
    // -------------------------------------------------------------------------
    const lostEorRec = new TraceRecorder(forkFinalRoundState);
    for (let i = 0; i < 4; i += 1) {
      const h = lostEorRec.state.activeHelperId.toLowerCase();
      lostEorRec.endTurn(`branch_lost_eor_r7_${h}_end`, ['END_TURN_ACTIONS']);
      lostEorRec.eventFlip(`branch_lost_eor_r7_${h}_event`, ['POST_RESHUFFLE_EVENT']);
      lostEorRec.advanceTurn(
        `branch_lost_eor_r7_${h}_advance`,
        i === 3 ? ['END_OF_ROUND_CLOCK_FLIP', 'LOST_END_OF_ROUND'] : [],
      );
    }
    expect(lostEorRec.state.phase).toBe('LOST');
    expect(lostEorRec.state.clockRow[5].flipped).toBe(true);
    expect(lostEorRec.state.clockRow[5].isShabbatBegins).toBe(true);

    const branchLostEor = lostEorRec.toBundle({
      name: 'branch_lost_end_of_round',
      description:
        'Forked from main golden trace at start of Final Round (Round 7, Turn 25): all 4 helpers pass without finishing remaining chores -> End-of-Round flips Shabbat Begins! -> LOST.',
      fork_from_trace: mainTrace.name,
      fork_from_step: forkFinalRoundStep,
    });

    // -------------------------------------------------------------------------
    // 5. Branch C: LOST via Time Flies flipping Shabbat Begins! (STANDARD seed 6)
    // -------------------------------------------------------------------------
    const seed6Init = createInitialGameState({ difficulty: 'STANDARD', seed: 6 });
    const lostTfRec = new TraceRecorder(seed6Init);
    for (let t = 1; t <= 20; t += 1) {
      const h = lostTfRec.state.activeHelperId.toLowerCase();
      lostTfRec.endTurn(`seed6_t${t}_${h}_end`, ['END_TURN_ACTIONS']);
      lostTfRec.eventFlip(`seed6_t${t}_${h}_event`, []);
      lostTfRec.advanceTurn(`seed6_t${t}_${h}_advance`, []);
    }
    expect(lostTfRec.state.round).toBe(6);
    expect(lostTfRec.state.clockRow.filter((c) => c.flipped)).toHaveLength(5);
    expect(lostTfRec.state.eventDeck[0].card.id).toBe('SLOW_62');
    const preTimeFliesRooms = lostTfRec.state.rooms.map((r) => r.state);
    lostTfRec.endTurn('seed6_t21_abba_end', ['END_TURN_ACTIONS']);
    lostTfRec.eventFlip('seed6_t21_time_flies_flips_shabbat_begins_lost', [
      'TIME_FLIES_UNSHIELDED',
      'LOST_TIME_FLIES',
    ]);
    expect(lostTfRec.state.phase).toBe('LOST');
    expect(lostTfRec.state.clockRow[5].flipped).toBe(true);
    // Verify Kitchen Slow-Down was skipped when Time Flies flipped Shabbat Begins!
    expect(lostTfRec.state.rooms.map((r) => r.state)).toEqual(preTimeFliesRooms);

    const branchLostTimeFlies = lostTfRec.toBundle({
      name: 'branch_lost_time_flies',
      description:
        'Unmutated STANDARD seed 6: advances through 5 rounds so only Shabbat Begins! remains unflipped, then Turn 21 flips SLOW_62 (Time Flies) -> immediate LOST (Kitchen Slow-Down skipped).',
    });

    // Verify all required mechanics are covered across main trace + branches
    const allCovered = new Set([
      ...mainTrace.mechanics_covered,
      ...branchTimeFliesUnshielded.mechanics_covered,
      ...branchLostEor.mechanics_covered,
      ...branchLostTimeFlies.mechanics_covered,
    ]);
    const requiredMechanics = [
      'WALK',
      'MEKIMI_TURBO_CRAWL',
      'TIDY_CLUTTERED',
      'UNBLOCK_BLOCKED_ABBA_SOLO',
      'UNBLOCK_BLOCKED_2_HELPER',
      'TEAM_CHORE_CLEAR',
      'TEAM_CHORE_NAEL_CLUTTERED',
      'PICK_UP_ERRAND_NORMAL',
      'DELIVER_ERRAND_NORMAL',
      'MOMMY_FREE_ERRAND_CLUTTERED',
      'MOMMY_0AP_FREE_ERRAND',
      'FREE_HANDOFF_GIVE',
      'FREE_HANDOFF_TAKE',
      'ICE_COFFEE_2_ROOMS',
      'STRATEGIC_SNACK_SUMMONS',
      'COUSIN_AVIEL_PLAY',
      'COUSIN_AVIEL_BLOCKS_EOR_CLOCK',
      'SINGLE_ZONE_SLOW_DOWN',
      'DOUBLE_TROUBLE',
      'ABBA_CLUTTER_GUARD',
      'TIME_FLIES_SHIELDED',
      'TIME_FLIES_UNSHIELDED',
      'EVENT_DISCARD_RESHUFFLE',
      'END_OF_ROUND_CLOCK_FLIP',
      'WON_TERMINAL',
      'LOST_END_OF_ROUND',
      'LOST_TIME_FLIES',
    ];
    for (const req of requiredMechanics) {
      expect(allCovered.has(req)).toBe(true);
    }

    // Extra edge-case setup: STANDARD seed 61 triggers the missing-zone slot-8 swap in setup.ts:50-59
    const extraSetups = [
      {
        difficulty: 'STANDARD' as DifficultyId,
        seed: 61,
        note: 'triggers missing-zone slot-8 swap in setup.ts:50-59',
        state: snapshotState(createInitialGameState({ difficulty: 'STANDARD', seed: 61 })),
      },
    ];

    const goldenPayload = {
      schema_version: 1,
      generator: 'src/engine/parity.export.test.ts',
      setups,
      extra_setups: extraSetups,
      golden_trace: mainTrace,
      edge_branches: [branchTimeFliesUnshielded, branchLostEor, branchLostTimeFlies],
    };

    const outPath = await writeGoldenJson(goldenPayload);
    expect(outPath).toContain('sim/tests/ts_parity_golden.json');
  });
});
