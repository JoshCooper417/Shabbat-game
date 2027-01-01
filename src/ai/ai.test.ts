import coopJsonRaw from '../../public/assets/ai/final_coop_weights.json';
import gremJsonRaw from '../../public/assets/ai/final_gremlin_weights.json';
import cppRefsRaw from './cpp_reference_vectors.json';
import { describe, expect, it } from 'vitest';
import { CHORE_DECK, SLOW_DOWN_DECK, TOOL_DECK } from '../data/cards';
import {
  GremlinGameState,
  acknowledgeGremlinPrivacyCurtain,
  applyGremlinPlay,
  applyGremlinTeamAction,
  applyGremlinTeamEndTurn,
  applyGremlinTeamMove,
  countAllGremlinCards,
  createGremlinGameState,
  getGremlinLegalPlays,
  getGremlinTeamActions,
  getGremlinTeamLegalMoves,
} from '../engine/gremlin';
import { applyAdvanceTurn, applyEndTurnActions, applyEventFlip } from '../engine/reducer';
import { createInitialGameState } from '../engine/setup';
import {
  CoopWeightsJson,
  evalCoopPolicyLogits,
  evalCoopValue,
  extractCoopFeatures,
  extractCoopObservable,
  getCoopCanonicalActions,
  parseCoopWeights,
  searchCoopBestAction,
} from './coopNet';
import {
  GremlinWeightsJson,
  applyGremlinTeamActionCode,
  applyGremlinTeamActionCodeWithCanon,
  emptyGremlinTeamCanon,
  evalGazGremlinPolicyLogits,
  evalGazTeamPolicyLogits,
  evalGazValue,
  extractGremlinOwnFeatures,
  extractGremlinTeamFeatures,
  getGremlinTeamActionMappings,
  parseGremlinWeights,
  searchGremlinBestPlay,
  searchGremlinTeamBestAction,
} from './gremlinNet';

const coopJson = coopJsonRaw as unknown as CoopWeightsJson;
const gremJson = gremJsonRaw as unknown as GremlinWeightsJson;
const cppRefs = cppRefsRaw as {
  maz2: {
    slot_x: number[];
    glob_x: number[];
    room_zones: number[];
    active_slot: number;
    value: number;
    policy_logits: number[];
  };
  gaz2: {
    team_slot: number[];
    team_glob: number[];
    team_zones: number[];
    team_active_slot: number;
    team_v: number;
    team_p_logits: number[];
    grem_slot: number[];
    grem_glob: number[];
    grem_zones: number[];
    grem_active_slot: number;
    grem_hand_ids: string[];
    grem_v: number;
    grem_p_acts: number[];
    grem_p_logits: number[];
  };
};

describe('Clean House Zero Crunch Neural-Network Parity, Anti-Cheat & Gremlin Rules', () => {
  const coopWeights = parseCoopWeights(coopJson);
  const gremWeights = parseGremlinWeights(gremJson);

  it('matches C++ MAZ2_INT8 value and all 64 policy logits within < 1e-4', () => {
    const feat = {
      slotX: Float32Array.from(cppRefs.maz2.slot_x),
      globX: Float32Array.from(cppRefs.maz2.glob_x),
      roomZones: Uint8Array.from(cppRefs.maz2.room_zones),
      activeSlot: cppRefs.maz2.active_slot,
    };
    const tsVal = evalCoopValue(coopWeights, feat);
    expect(Math.abs(tsVal - cppRefs.maz2.value)).toBeLessThan(1e-4);

    const tsLogits = evalCoopPolicyLogits(coopWeights, feat);
    expect(tsLogits.length).toBe(64);
    let maxDiff = 0;
    for (let i = 0; i < 64; i++) {
      maxDiff = Math.max(maxDiff, Math.abs(tsLogits[i] - cppRefs.maz2.policy_logits[i]));
    }
    expect(maxDiff).toBeLessThan(1e-4);
  });

  it('matches C++ GAZ2_INT8 team_v, grem_v, 73 team_p logits, and grem_p logits within < 1e-4', () => {
    const teamFeat = {
      slot: Float32Array.from(cppRefs.gaz2.team_slot),
      glob: Float32Array.from(cppRefs.gaz2.team_glob),
      roomZones: Uint8Array.from(cppRefs.gaz2.team_zones),
      activeSlot: cppRefs.gaz2.team_active_slot,
    };
    const tsTv = evalGazValue(gremWeights.team, teamFeat);
    expect(Math.abs(tsTv - cppRefs.gaz2.team_v)).toBeLessThan(1e-4);

    const tsTp = evalGazTeamPolicyLogits(gremWeights.team, teamFeat);
    expect(tsTp.length).toBe(73);
    let maxTpDiff = 0;
    for (let i = 0; i < 73; i++) {
      maxTpDiff = Math.max(maxTpDiff, Math.abs(tsTp[i] - cppRefs.gaz2.team_p_logits[i]));
    }
    expect(maxTpDiff).toBeLessThan(1e-4);

    const gremFeat = {
      slot: Float32Array.from(cppRefs.gaz2.grem_slot),
      glob: Float32Array.from(cppRefs.gaz2.grem_glob),
      roomZones: Uint8Array.from(cppRefs.gaz2.grem_zones),
      activeSlot: cppRefs.gaz2.grem_active_slot,
    };
    const tsGv = evalGazValue(gremWeights.grem, gremFeat);
    expect(Math.abs(tsGv - cppRefs.gaz2.grem_v)).toBeLessThan(1e-4);

    const hand = cppRefs.gaz2.grem_hand_ids.map(
      (id) => SLOW_DOWN_DECK.find((c) => c.id === id)!,
    );
    const tsGp = evalGazGremlinPolicyLogits(
      gremWeights.grem,
      gremFeat,
      hand,
      cppRefs.gaz2.grem_p_acts,
    );
    let maxGpDiff = 0;
    for (let i = 0; i < tsGp.length; i++) {
      maxGpDiff = Math.max(maxGpDiff, Math.abs(tsGp[i] - cppRefs.gaz2.grem_p_logits[i]));
    }
    expect(maxGpDiff).toBeLessThan(1e-4);
  });

  it('enforces zero-cheating invariance when hidden decks or hands are permuted', () => {
    // 1. Cooperative MAZ1 invariance under choreDeck / eventDeck / boxedChores permutation
    const coopA = createInitialGameState({ difficulty: 'STANDARD', seed: 101 });
    const coopB = {
      ...coopA,
      choreDeck: [...coopA.choreDeck].reverse(),
      eventDeck: [...coopA.eventDeck].reverse(),
      boxedChores: [...coopA.boxedChores].reverse(),
      boxedTools: [...coopA.boxedTools].reverse(),
    };
    const candA = getCoopCanonicalActions(coopA);
    const candB = getCoopCanonicalActions(coopB);
    const featA = extractCoopFeatures(extractCoopObservable(coopA), candA.legalMask);
    const featB = extractCoopFeatures(extractCoopObservable(coopB), candB.legalMask);
    expect(Array.from(featA.slotX)).toEqual(Array.from(featB.slotX));
    expect(Array.from(featA.globX)).toEqual(Array.from(featB.globX));

    // 2. Gremlin GAZ2 (1v4 l7_b6_c7_cl9_14m) Team & Gremlin invariance (STANDARD active R1 + FAMILY_EASY Head Start)
    const gremStdA = createGremlinGameState({ seed: 202, presetId: 'STANDARD', controlMode: 'TEAM_VS_AI' });
    expect(gremStdA.gremlinHand.length).toBe(3);
    expect(gremStdA.clockRow.length).toBe(7);
    expect(gremStdA.balaganLimit).toBe(6);
    expect(gremStdA.helpers.NAEL.slotIndex).toBe(8);
    expect(gremStdA.helpers.MOMMY.slotIndex).toBe(8);
    const gremStdB = {
      ...gremStdA,
      gremlinHand: [...gremStdA.gremlinHand].reverse(),
      gremlinDeck: [...gremStdA.gremlinDeck].reverse(),
      toolDeck: [...gremStdA.toolDeck].reverse(),
      choreDeck: [...gremStdA.choreDeck].reverse(),
    };
    expect(Array.from(extractGremlinTeamFeatures(gremStdA).slot)).toEqual(Array.from(extractGremlinTeamFeatures(gremStdB).slot));
    expect(Array.from(extractGremlinTeamFeatures(gremStdA).glob)).toEqual(Array.from(extractGremlinTeamFeatures(gremStdB).glob));
    expect(Array.from(extractGremlinOwnFeatures(gremStdA).slot)).toEqual(Array.from(extractGremlinOwnFeatures(gremStdB).slot));
    expect(Array.from(extractGremlinOwnFeatures(gremStdA).glob)).toEqual(Array.from(extractGremlinOwnFeatures(gremStdB).glob));

    // FAMILY_EASY (Round-1 Head Start: empty hand in R1 -> wakes up in R2 with 3 private cards)
    let gremA = createGremlinGameState({ seed: 202, presetId: 'FAMILY_EASY', controlMode: 'TEAM_VS_AI' });
    expect(gremA.gremlinHand.length).toBe(0);
    for (let t = 0; t < 5; t++) gremA = applyGremlinTeamEndTurn(gremA);
    expect(gremA.round).toBe(2);
    expect(gremA.gremlinHand.length).toBe(3);
    const gremB = {
      ...gremA,
      gremlinHand: [...gremA.gremlinHand].reverse(),
      gremlinDeck: [...gremA.gremlinDeck].reverse(),
      toolDeck: [...gremA.toolDeck].reverse(),
      choreDeck: [...gremA.choreDeck].reverse(),
    };
    const tFeatA = extractGremlinTeamFeatures(gremA);
    const tFeatB = extractGremlinTeamFeatures(gremB);
    expect(Array.from(tFeatA.slot)).toEqual(Array.from(tFeatB.slot));
    expect(Array.from(tFeatA.glob)).toEqual(Array.from(tFeatB.glob));
    const gFeatA = extractGremlinOwnFeatures(gremA);
    const gFeatB = extractGremlinOwnFeatures(gremB);
    expect(Array.from(gFeatA.slot)).toEqual(Array.from(gFeatB.slot));
    expect(Array.from(gFeatA.glob)).toEqual(Array.from(gFeatB.glob));
  });

  it('enforces Zero Crunch (always 1 Event/turn even at <=3 Clocks) and exact Clean House, Zero Crunch AI features & Cleanup Phase win', () => {
    const base = createInitialGameState({ difficulty: 'STANDARD', seed: 101 });
    // Verify setup & Zero Crunch with 3 face-down clocks remaining
    const s3 = {
      ...base,
      clockRow: base.clockRow.map((c, idx) => (idx < 3 ? { ...c, flipped: true } : c)),
    };

    // Verify Clean House, Zero Crunch feature slots match sim_cpp/src/features.cpp bit-for-bit
    const obs3 = extractCoopObservable(s3);
    expect(obs3.crunchThreshold).toBe(-1);
    expect(obs3.cleanHouseToWin).toBe(true);
    expect(obs3.totalChores).toBe(14);
    const feat3 = extractCoopFeatures(obs3, getCoopCanonicalActions(s3).legalMask);
    expect(feat3.globX[15]).toBe(0); // in_crunch = 0 even at 3 face-down Clocks!
    expect(feat3.globX[16]).toBe(1); // clock_to_crunch / 6 = 6/6 = 1.0
    expect(feat3.globX[17]).toBe(0.5); // expected_ev * 0.5 = 1.0 * 0.5 = 0.5
    expect(feat3.globX[31]).toBe(1); // clean_house_to_win != NONE (NO_BLOCKED)
    expect(feat3.globX[41]).toBe(0); // time_flies_in_deck = 0 (boxed)
    expect(feat3.globX[118]).toBe(0); // remaining_slowdown_counts[TIME_FLIES] = 0
    expect(feat3.globX[122]).toBe(1.25); // 5 unknown tools in Event Deck * 0.25 = 1.25
    expect(Math.abs(feat3.globX[142] - 14 / 18)).toBeLessThan(1e-6); // total_chores / 18
    expect(Math.abs(feat3.globX[143] - 6 / 7)).toBeLessThan(1e-6); // clock_length / 7

    // Entering EVENT_READY with 3 face-down Clocks still locks drawsPlanned = 1 (Zero Crunch!)
    let cur = applyEndTurnActions(s3);
    expect(cur.phase).toBe('EVENT_READY');
    expect(cur.eventDrawsPlanned).toBe(1);
    expect(cur.eventDrawsRemaining).toBe(1);

    cur = applyEventFlip(cur);
    expect(cur.phase).toBe('EVENT_RESOLVED');
    expect(cur.eventDrawsRemaining).toBe(0);

    // Advancing moves immediately to NAEL (no 2nd Event draw!)
    cur = applyAdvanceTurn(cur);
    expect(cur.activeHelperId).toBe('NAEL');
    expect(cur.phase).toBe('TURN');

    // Cleanup Phase AI sanity: all chores done, 1 Red Blocked room with Abba inside -> AI picks Unblock (19) to win immediately!
    const cleanupWinState = {
      ...base,
      rooms: base.rooms.map((r, i) => ({ ...r, state: (i === 0 ? 'BLOCKED' : 'CLEAR') as 'BLOCKED' | 'CLEAR' })),
      choreRow: [],
      choreDeck: [],
      doneChores: CHORE_DECK.slice(0, 14),
      boxedChores: CHORE_DECK.slice(14),
      activeHelperId: 'ABBA' as const,
      actionsRemaining: 1,
      helpers: {
        ...base.helpers,
        ABBA: { id: 'ABBA' as const, slotIndex: 0, carriedErrands: [] },
      },
    };
    const cleanupRes = searchCoopBestAction(cleanupWinState, coopWeights, 30, 42);
    expect(cleanupRes.bestCanonicalAction).toBe(19); // Unblock -> immediate Clean House win!
    expect(cleanupRes.winProb).toBeGreaterThan(0.95);
    expect('reason' in cleanupRes).toBe(false);
  });

  it('maintains 72-card conservation and exact Gremlin rules across AI-driven rollouts', () => {
    // Cooperative IS-MCTS suggestion returns a valid action
    const coopInit = createInitialGameState({ difficulty: 'STANDARD', seed: 55 });
    const coopRes = searchCoopBestAction(coopInit, coopWeights, 20, 42);
    expect(coopRes.bestCanonicalAction).toBeGreaterThanOrEqual(0);
    expect(coopRes.bestCanonicalAction).toBeLessThan(64);
    expect(coopRes.winProb).toBeGreaterThanOrEqual(0);
    expect(coopRes.winProb).toBeLessThanOrEqual(1);

    // Full Mode 2 (1v4 l7_b6_c7_cl9_14m) AI vs AI rollout with 72-card conservation check on every step
    let g = createGremlinGameState({ seed: 303, presetId: 'STANDARD', controlMode: 'TEAM_VS_AI' });
    expect(countAllGremlinCards(g)).toBe(72);
    expect(g.teamOrder).toEqual(['ABBA', 'NAEL', 'MOMMY', 'MEKIMI']);
    expect(g.rooms.every((r) => r.state === 'CLUTTERED')).toBe(true);
    expect(g.gremlinHand.length).toBe(3); // Active from Round 1!
    expect(g.readyTools.length).toBe(2);
    expect(g.clockRow.length).toBe(7);
    expect(g.balaganLimit).toBe(6);
    expect(g.totalMissionsTarget).toBe(14);
    expect(g.helpers.NAEL.slotIndex).toBe(8);
    expect(g.helpers.MOMMY.slotIndex).toBe(8);

    // Casual (0-sim) softmax sampling smoke check
    const casualTeam = searchGremlinTeamBestAction(g, gremWeights, 0, 555);
    expect(casualTeam.simulations).toBe(0);
    expect(Number.isFinite(casualTeam.teamWinProb)).toBe(true);

    let steps = 0;
    while (g.phase !== 'TEAM_WIN' && g.phase !== 'GREMLIN_WIN' && steps < 260) {
      if (g.phase === 'TEAM_TURN' || g.phase === 'TEAM_SUBSTEP') {
        const res = searchGremlinTeamBestAction(g, gremWeights, 12, 100 + steps);
        g = applyGremlinTeamActionCode(g, res.actionCode);
      } else if (g.phase === 'GREMLIN_TURN') {
        const res = searchGremlinBestPlay(g, gremWeights, 12, 200 + steps);
        g = applyGremlinPlay(g, res.cardIndex, res.targetSlot);
      } else {
        g = acknowledgeGremlinPrivacyCurtain(g);
      }
      expect(countAllGremlinCards(g)).toBe(72);
      if (g.phase === 'GREMLIN_TURN') {
        expect(g.gremlinHand.length).toBe(3);
      }
      steps++;
    }
    expect(['TEAM_WIN', 'GREMLIN_WIN']).toContain(g.phase);
    expect(countAllGremlinCards(g)).toBe(72);
  }, 30000);

  it('verifies Round-1 Head Start (FAMILY_EASY), Round-2 wake-up, interleaved Pass-and-Play privacy curtains, and all 5 family matchup dials', () => {
    let g = createGremlinGameState({ seed: 11, controlMode: 'PASS_AND_PLAY', presetId: 'FAMILY_EASY' });
    expect(g.teamOrder).toEqual(['ABBA', 'NAEL', 'MOMMY', 'MEKIMI']);
    expect(g.gremlinHand.length).toBe(0);
    // Round 1 Head Start: all 4 Helpers act with ZERO privacy curtains!
    for (let i = 0; i < 4; i++) {
      expect(g.phase).toBe('TEAM_TURN');
      g = applyGremlinTeamEndTurn(g);
    }
    // Clock #1 flipped, Round 2 begins, Gremlin wakes up with 3 cards, Abba goes first!
    expect(g.round).toBe(2);
    expect(g.clockRow.filter((c) => c.flipped).length).toBe(1);
    expect(g.gremlinHand.length).toBe(3);
    expect(g.phase).toBe('TEAM_TURN');
    expect(g.activeHelperId).toBe('ABBA');

    // Abba ends turn -> interleaved GREMLIN_CURTAIN for Play 1/4!
    g = applyGremlinTeamEndTurn(g);
    expect(g.phase).toBe('GREMLIN_CURTAIN');
    expect(g.gremlinPlayInRound).toBe(1);
    g = acknowledgeGremlinPrivacyCurtain(g);
    expect(g.phase).toBe('GREMLIN_TURN');
    const plays = getGremlinLegalPlays(g);
    expect(plays.length).toBeGreaterThan(0);
    g = applyGremlinPlay(g, plays[0].cardIndex, plays[0].targetSlot);
    expect(g.lastGremlinCard?.id).toBe(plays[0].card.id);
    expect(countAllGremlinCards(g)).toBe(72);
    expect(g.gremlinHand.length).toBe(3);
    if (g.phase === 'TEAM_CURTAIN') {
      expect(g.activeHelperId).toBe('NAEL');
      g = acknowledgeGremlinPrivacyCurtain(g);
      expect(g.phase).toBe('TEAM_TURN');
    }

    // Verify Snack Summons / Team order includes all 4 Helpers
    const moves = getGremlinTeamLegalMoves(g);
    expect(moves.length).toBeGreaterThan(0);
    expect(typeof applyGremlinTeamMove).toBe('function');
    expect(typeof applyGremlinTeamAction).toBe('function');

    // Verify all 5 family matchup presets initialize cleanly with 72 cards
    for (const presetId of ['STANDARD', 'GENTLE_FAMILY', 'FAMILY_EASY', 'KIDS_MODE', 'KID_GREMLIN'] as const) {
      const ps = createGremlinGameState({ seed: 19, presetId, controlMode: 'PASS_AND_PLAY' });
      expect(countAllGremlinCards(ps)).toBe(72);
      expect(ps.rooms.every((r) => r.state === 'CLUTTERED')).toBe(true);
      expect(ps.clockRow.length).toBe(7);
      expect(ps.balaganLimit).toBe(6);
      expect(ps.helpers.NAEL.slotIndex).toBe(8);
      expect(ps.helpers.MOMMY.slotIndex).toBe(8);
      expect(ps.gremlinHand.length).toBe(presetId === 'FAMILY_EASY' ? 0 : 3);
    }
    const stdGrem = createGremlinGameState({ seed: 19, presetId: 'STANDARD', controlMode: 'PASS_AND_PLAY' });
    expect(applyGremlinTeamEndTurn(stdGrem).phase).toBe('GREMLIN_CURTAIN');
  });

  it('prevents AI Team from looping Free Handoffs when 0 Actions remain', () => {
    const base = createGremlinGameState({
      seed: 41,
      presetId: 'STANDARD',
      controlMode: 'GREMLIN_VS_AI',
    });
    const errandIdx = base.choreRow.findIndex((c) => c.type === 'ERRAND');
    const errand =
      errandIdx >= 0 ? base.choreRow[errandIdx] : base.choreDeck.find((c) => c.type === 'ERRAND')!;
    const choreRow =
      errandIdx >= 0 ? base.choreRow.filter((c) => c.id !== errand.id) : base.choreRow;
    const choreDeck =
      errandIdx >= 0 ? base.choreDeck : base.choreDeck.filter((c) => c.id !== errand.id);

    let g: GremlinGameState = {
      ...base,
      choreRow,
      choreDeck,
      actionsRemaining: 0,
      helpers: {
        ...base.helpers,
        ABBA: { ...base.helpers.ABBA, slotIndex: 4, carriedErrands: [errand] },
        MEKIMI: { ...base.helpers.MEKIMI, slotIndex: 4, carriedErrands: [] },
      },
    };
    expect(countAllGremlinCards(g)).toBe(72);

    let steps = 0;
    while (g.phase === 'TEAM_TURN' && g.activeHelperId === 'ABBA' && steps < 6) {
      const res = searchGremlinTeamBestAction(g, gremWeights, 12, 700 + steps);
      g = applyGremlinTeamActionCode(g, res.actionCode);
      steps++;
    }
    expect(steps).toBeLessThanOrEqual(2);
    expect(g.phase === 'GREMLIN_TURN' || g.activeHelperId !== 'ABBA').toBe(true);
    const handoffLogs = g.log.filter((e) => e.message.startsWith('Free Handoff:'));
    expect(handoffLogs.length).toBeLessThanOrEqual(1);
    expect(countAllGremlinCards(g)).toBe(72);
  });

  it('formats Coop AI Coach move labels with room names without speculative reasoning', () => {
    for (const seed of [12, 55, 77]) {
      const s = createInitialGameState({ difficulty: 'STANDARD', seed });
      const { actions } = getCoopCanonicalActions(s);
      for (const act of actions) {
        if (act.canonicalAction <= 8) {
          expect(act.label).toContain(s.rooms[act.canonicalAction].card.name);
          expect(act.label).not.toBe('Walk (1 Action)');
          expect(act.label).not.toBe('Turbo Crawl (1 Action)');
        }
      }
      const res = searchCoopBestAction(s, coopWeights, 15, 100 + seed);
      expect(res.label).not.toBe('Walk (1 Action)');
      expect(res.label).not.toBe('Turbo Crawl (1 Action)');
      if (res.bestCanonicalAction <= 8) {
        expect(res.label).toContain(s.rooms[res.bestCanonicalAction].card.name);
      }
      expect('reason' in res).toBe(false);
    }
  });

  it('verifies Gremlin tool descriptions, disabled hints, full toolbox chore tag, Mommy wording, punctuation, and 4th card round note', () => {
    const base = createGremlinGameState({
      seed: 88,
      presetId: 'STANDARD',
      controlMode: 'PASS_AND_PLAY',
    });

    const iceCoffee = TOOL_DECK.find((t) => t.kind === 'ICE_COFFEE')!;
    const snack = TOOL_DECK.find((t) => t.kind === 'SNACK_SUMMONS')!;
    const aviel = TOOL_DECK.find((t) => t.kind === 'EARLY_PREP')!;
    const otherTools = TOOL_DECK.filter(
      (t) => t.id !== iceCoffee.id && t.id !== snack.id && t.id !== aviel.id,
    );

    const kitchenChore = CHORE_DECK.find((c) => c.type === 'TEAM_CHORE' && c.zone === 'KITCHEN')!;
    const kitchenErrand = CHORE_DECK.find((c) => c.type === 'ERRAND' && c.zone === 'KITCHEN')!;
    const deliverKitchenErrand = CHORE_DECK.find(
      (c) => c.type === 'ERRAND' && c.endZone === 'KITCHEN' && c.id !== kitchenErrand.id,
    )!;
    const fillerChore = CHORE_DECK.find(
      (c) =>
        c.id !== kitchenChore.id &&
        c.id !== kitchenErrand.id &&
        c.id !== deliverKitchenErrand.id,
    )!;

    // 1. All 3 tools ready, 1+ Cluttered room, Abba + Nael in Kitchen, full Toolbox (3/3)
    const kitchenSlot = base.rooms.findIndex((r) => r.card.zone === 'KITCHEN');
    const otherSlot = base.rooms.findIndex((r) => r.slotIndex !== kitchenSlot);
    const sFullTools: GremlinGameState = {
      ...base,
      rooms: base.rooms.map((r, i) => ({
        ...r,
        state: i === kitchenSlot ? 'CLEAR' : i === otherSlot ? 'CLUTTERED' : 'CLEAR',
      })),
      readyTools: [iceCoffee, snack, aviel],
      toolDeck: otherTools,
      toolDiscard: [],
      choreRow: [kitchenChore, kitchenErrand, fillerChore],
      activeHelperId: 'ABBA',
      helpers: {
        ...base.helpers,
        ABBA: { ...base.helpers.ABBA, slotIndex: kitchenSlot, carriedErrands: [] },
        NAEL: { ...base.helpers.NAEL, slotIndex: kitchenSlot, carriedErrands: [] },
        MOMMY: {
          ...base.helpers.MOMMY,
          slotIndex: otherSlot,
          carriedErrands: [deliverKitchenErrand],
        },
      },
    };
    const actsFull = getGremlinTeamActions(sFullTools);
    const icAct = actsFull.legal.find((a) => a.type === 'USE_ICE_COFFEE')!;
    const snAct = actsFull.legal.find((a) => a.type === 'USE_SNACK_SUMMONS')!;
    const avAct = actsFull.legal.find((a) => a.type === 'USE_EARLY_PREP')!;
    expect(icAct.detail).toContain('1 Action');
    expect(icAct.detail).toContain('Clear 1 or 2 Cluttered rooms anywhere (doesn’t work on Blocked rooms).');
    expect(snAct.detail).toContain('1 Action');
    expect(snAct.detail).toContain('Pull a teammate into your room.');
    expect(avAct.detail).toContain('1 Action');
    expect(avAct.detail).toContain('Blocks the next Clock flip');

    const choreAct = actsFull.legal.find((a) => a.type === 'TEAM_CHORE')!;
    expect(choreAct.bonusTag).toBeUndefined();
    expect(choreAct.detail).toContain('Toolbox full: 3/3');

    // 2. When 0 rooms are Cluttered, Ice Coffee appears under disabledHints
    const sNoClutter: GremlinGameState = {
      ...sFullTools,
      rooms: sFullTools.rooms.map((r) => ({ ...r, state: 'CLEAR' })),
    };
    const actsNoClutter = getGremlinTeamActions(sNoClutter);
    expect(actsNoClutter.legal.some((a) => a.type === 'USE_ICE_COFFEE')).toBe(false);
    expect(
      actsNoClutter.disabledHints.some(
        (h) => h.label === 'Use: Ice Coffee Boost' && h.reason.includes('no Cluttered rooms'),
      ),
    ).toBe(true);

    // 3. When Mommy has 2 legal Errands in the same room, both clarify only 1 is free this turn
    const sMommyTwo: GremlinGameState = {
      ...sNoClutter,
      activeHelperId: 'MOMMY',
      stepInRound: 4,
      mommyFreeErrandUsed: false,
      helpers: {
        ...sNoClutter.helpers,
        MOMMY: { ...sNoClutter.helpers.MOMMY, slotIndex: kitchenSlot },
      },
    };
    const mommyActs = getGremlinTeamActions(sMommyTwo).legal.filter(
      (a) => a.type === 'PICK_UP_ERRAND' || a.type === 'DELIVER_ERRAND',
    );
    expect(mommyActs.length).toBeGreaterThanOrEqual(2);
    for (const ma of mommyActs) {
      expect(ma.bonusTag).toContain('1 FREE this turn');
      expect(ma.detail).toContain('any 2nd costs 1 Action');
    }

    // 4. Drawing Cousin Aviel Drops By! on a Team Chore never produces double punctuation (!.)
    const sDrawAviel: GremlinGameState = {
      ...sFullTools,
      readyTools: [iceCoffee, snack],
      toolDeck: [aviel, ...otherTools],
    };
    const afterChore = applyGremlinTeamAction(sDrawAviel, `TEAM_${kitchenChore.id}`);
    expect(afterChore.lastActionNote).toContain('Cousin Aviel Drops By!');
    expect(afterChore.lastActionNote).not.toContain('!.');
    expect(afterChore.log.some((e) => e.message.includes('!.'))).toBe(false);

    // 5. Gremlin Play 4/4 (Round 2 stepInRound 7) keeps result in lastActionNote alongside Round 3 begins
    let gTurn: GremlinGameState = {
      ...base,
      round: 2,
      phase: 'GREMLIN_TURN',
      stepInRound: 7,
      gremlinPlaysRemaining: 1,
      gremlinPlayInRound: 4,
      gremlinHand: base.gremlinDeck.slice(0, 3),
      gremlinDeck: base.gremlinDeck.slice(3),
      rooms: base.rooms.map((r) => ({ ...r, state: 'CLEAR' })),
    };
    const plays = getGremlinLegalPlays(gTurn);
    expect(plays.length).toBeGreaterThan(0);
    gTurn = applyGremlinPlay(gTurn, plays[0].cardIndex, plays[0].targetSlot);
    expect(gTurn.round).toBe(3);
    expect(gTurn.lastActionNote).toContain('Gremlin Play 4/4');
    expect(gTurn.lastActionNote).toContain('Round 3 begins');
  });

  it('extractCoopFeatures handles Beginner (7C/10M), Hard (6C/16M), customMissionCount (incl. 18/18 all-seen), Cleanup Phase, reshuffled deck, and empty event piles without NaN/OOB', () => {
    const assertAllFinite = (arr: Float32Array) => {
      for (let i = 0; i < arr.length; i++) {
        expect(Number.isFinite(arr[i])).toBe(true);
      }
    };

    const configs = [
      { difficulty: 'BEGINNER' as const, customMissionCount: undefined, expectedM: 10, expectedC: 7 },
      { difficulty: 'STANDARD' as const, customMissionCount: undefined, expectedM: 14, expectedC: 6 },
      { difficulty: 'HARD' as const, customMissionCount: undefined, expectedM: 16, expectedC: 6 },
      { difficulty: 'STANDARD' as const, customMissionCount: 4, expectedM: 4, expectedC: 6 },
      { difficulty: 'STANDARD' as const, customMissionCount: 12, expectedM: 12, expectedC: 6 },
      { difficulty: 'HARD' as const, customMissionCount: 18, expectedM: 18, expectedC: 6 },
    ];

    for (const cfg of configs) {
      const s = createInitialGameState({
        difficulty: cfg.difficulty,
        seed: 77,
        customMissionCount: cfg.customMissionCount,
      });
      const obs = extractCoopObservable(s);
      const { legalMask } = getCoopCanonicalActions(s);
      const feat = extractCoopFeatures(obs, legalMask);
      assertAllFinite(feat.slotX);
      assertAllFinite(feat.globX);
      expect(feat.slotX.length).toBe(9 * 32);
      expect(feat.globX.length).toBe(144);
      expect(feat.globX[15]).toBe(0); // Zero Crunch (in_crunch = 0)
      expect(feat.globX[17]).toBe(0.5); // expected_ev = 1.0 * 0.5
      expect(feat.globX[31]).toBe(1); // cleanHouseToWin = true
      expect(feat.globX[122]).toBe(1.25); // 5 unknown tools in Event Deck * 0.25
      expect(Math.abs(feat.globX[142] - cfg.expectedM / 18)).toBeLessThan(1e-6);
      expect(Math.abs(feat.globX[143] - cfg.expectedC / 7)).toBeLessThan(1e-6);
      const v = evalCoopValue(coopWeights, feat);
      expect(Number.isFinite(v)).toBe(true);
      expect(v).toBeGreaterThanOrEqual(0);
      expect(v).toBeLessThanOrEqual(1);
    }

    // All 18 missions completed (totalUnseenM === 0!) + Cleanup Phase + post-reshuffle + empty eventDeck
    const base18 = createInitialGameState({ difficulty: 'HARD', seed: 11, customMissionCount: 18 });
    const ic = TOOL_DECK.find((t) => t.kind === 'ICE_COFFEE')!;
    const activeSlows = SLOW_DOWN_DECK.filter((sd) => sd.kind !== 'TIME_FLIES');
    const cleanupAll18Reshuffled = {
      ...base18,
      rooms: base18.rooms.map((r, i) => ({
        ...r,
        state: (i < 4 ? 'BLOCKED' : 'CLEAR') as 'BLOCKED' | 'CLEAR',
      })),
      choreRow: [],
      choreDeck: [],
      doneChores: [...CHORE_DECK],
      boxedChores: [],
      reshuffleCount: 1,
      eventDeck: [
        { category: 'TOOL' as const, card: ic },
        ...activeSlows.slice(0, 10).map((card) => ({ category: 'SLOW_DOWN' as const, card })),
      ],
      eventDiscard: activeSlows.slice(10).map((card) => ({ category: 'SLOW_DOWN' as const, card })),
    };
    const obsPostReshuf = extractCoopObservable(cleanupAll18Reshuffled);
    expect(obsPostReshuf.unknownToolCountInDeck).toBe(0);
    expect(obsPostReshuf.knownToolsInDeck[0]).toBe(1);
    const featPostReshuf = extractCoopFeatures(
      obsPostReshuf,
      getCoopCanonicalActions(cleanupAll18Reshuffled).legalMask,
    );
    assertAllFinite(featPostReshuf.slotX);
    assertAllFinite(featPostReshuf.globX);
    expect(featPostReshuf.globX[18]).toBe(0); // mLeft = 0
    expect(featPostReshuf.globX[39]).toBe(1); // reshuffleCount > 0

    // Empty eventDeck AND empty eventDiscard edge case -> zero NaN
    const emptyEvents = { ...cleanupAll18Reshuffled, eventDeck: [], eventDiscard: [] };
    const featEmpty = extractCoopFeatures(
      extractCoopObservable(emptyEvents),
      getCoopCanonicalActions(emptyEvents).legalMask,
    );
    assertAllFinite(featEmpty.slotX);
    assertAllFinite(featEmpty.globX);
    expect(Number.isFinite(evalCoopValue(coopWeights, featEmpty))).toBe(true);
  });

  it('searchCoopBestAction never crashes or returns illegal actions in Cleanup Phase (incl. all-9-Blocked + Ice Coffee), substeps, Beginner, Hard, and custom missions', () => {
    const ic = TOOL_DECK.find((t) => t.kind === 'ICE_COFFEE')!;
    const snack = TOOL_DECK.find((t) => t.kind === 'SNACK_SUMMONS')!;
    const base = createInitialGameState({ difficulty: 'STANDARD', seed: 64 });

    // 1. All 9 rooms Red Blocked + Ice Coffee in Toolbox + empty choreRow (Cleanup Phase!)
    const all9BlockedCleanup = {
      ...base,
      rooms: base.rooms.map((r) => ({ ...r, state: 'BLOCKED' as const })),
      choreRow: [],
      choreDeck: [],
      doneChores: CHORE_DECK.slice(0, 14),
      boxedChores: CHORE_DECK.slice(14),
      readyTools: [ic],
      activeHelperId: 'ABBA' as const,
      actionsRemaining: 2,
      phase: 'TURN' as const,
    };
    const legalAll9 = getCoopCanonicalActions(all9BlockedCleanup);
    // Ice Coffee (9..18) and Chores/Errands (20..25) MUST NOT be legal!
    for (const a of legalAll9.actions) {
      expect(a.canonicalAction < 9 || a.canonicalAction > 18).toBe(true);
      expect(a.canonicalAction < 20 || a.canonicalAction > 25).toBe(true);
    }
    const resAll9 = searchCoopBestAction(all9BlockedCleanup, coopWeights, 20, 77);
    expect(legalAll9.actions.some((a) => a.canonicalAction === resAll9.bestCanonicalAction)).toBe(true);
    expect(Number.isFinite(resAll9.winProb)).toBe(true);

    // 2. Non-Abba helper (Nael alone) in Cleanup Phase with 1 Blocked room + Ice Coffee in Toolbox
    const naelCleanup = {
      ...all9BlockedCleanup,
      rooms: base.rooms.map((r, i) => ({ ...r, state: (i === 4 ? 'BLOCKED' : 'CLEAR') as 'BLOCKED' | 'CLEAR' })),
      activeHelperId: 'NAEL' as const,
      helpers: {
        ...base.helpers,
        NAEL: { id: 'NAEL' as const, slotIndex: 2, carriedErrands: [] },
        ABBA: { id: 'ABBA' as const, slotIndex: 0, carriedErrands: [] },
        MOMMY: { id: 'MOMMY' as const, slotIndex: 8, carriedErrands: [] },
        MEKIMI: { id: 'MEKIMI' as const, slotIndex: 6, carriedErrands: [] },
      },
    };
    const legalNael = getCoopCanonicalActions(naelCleanup);
    const resNael = searchCoopBestAction(naelCleanup, coopWeights, 20, 88);
    expect(legalNael.actions.some((a) => a.canonicalAction === resNael.bestCanonicalAction)).toBe(true);
    expect(resNael.bestCanonicalAction < 9 || resNael.bestCanonicalAction > 18).toBe(true);

    // 3. Mid-substep search: ICE_COFFEE_PICK (0 selected & 1 selected) and SNACK_SUMMONS_PICK
    const icSub0 = {
      ...base,
      rooms: base.rooms.map((r, i) => ({
        ...r,
        state: (i === 1 || i === 7 ? 'CLUTTERED' : 'CLEAR') as 'CLUTTERED' | 'CLEAR',
      })),
      readyTools: [ic],
      phase: 'SUBSTEP' as const,
      pendingSubstep: {
        kind: 'ICE_COFFEE_PICK' as const,
        toolId: ic.id,
        selectedSlots: [] as number[],
        eligibleSlots: [1, 7],
      },
    };
    const resIc0 = searchCoopBestAction(icSub0, coopWeights, 15, 91);
    expect([10, 16]).toContain(resIc0.bestCanonicalAction); // 9+1 or 9+7

    const icSub1 = {
      ...icSub0,
      pendingSubstep: { ...icSub0.pendingSubstep, selectedSlots: [1] },
    };
    const resIc1 = searchCoopBestAction(icSub1, coopWeights, 15, 92);
    expect([16, 18]).toContain(resIc1.bestCanonicalAction); // 9+7 or 18 (Confirm)

    const snackSub = {
      ...base,
      readyTools: [snack],
      phase: 'SUBSTEP' as const,
      pendingSubstep: {
        kind: 'SNACK_SUMMONS_PICK' as const,
        toolId: snack.id,
        eligibleHelpers: ['NAEL' as const, 'MOMMY' as const, 'MEKIMI' as const],
      },
    };
    const resSnack = searchCoopBestAction(snackSub, coopWeights, 15, 93);
    expect([27, 28, 29]).toContain(resSnack.bestCanonicalAction);

    // 4. Beginner (7C/10M), Hard (6C/16M), and customMissionCount=12 search sanity
    for (const opts of [
      { difficulty: 'BEGINNER' as const, seed: 10 },
      { difficulty: 'HARD' as const, seed: 20 },
      { difficulty: 'STANDARD' as const, seed: 30, customMissionCount: 12 },
    ]) {
      const st = createInitialGameState(opts);
      const legal = getCoopCanonicalActions(st);
      const res = searchCoopBestAction(st, coopWeights, 15, opts.seed);
      expect(legal.actions.some((a) => a.canonicalAction === res.bestCanonicalAction)).toBe(true);
      expect(res.winProb).toBeGreaterThanOrEqual(0);
      expect(res.winProb).toBeLessThanOrEqual(1);
    }
  });

  it('enforces Gremlin TeamCanon pruning, AP=0 auto-end parity, 2-step tactical win check, and Total Balagan message grammar', () => {
    const base = createGremlinGameState({ seed: 303, presetId: 'STANDARD', controlMode: 'GREMLIN_VS_AI' });
    const errCard = CHORE_DECK.find((c) => c.type === 'ERRAND')!;
    const otherErr = CHORE_DECK.find((c) => c.type === 'ERRAND' && c.id !== errCard.id)!;
    const teamChore = CHORE_DECK.find((c) => c.type === 'TEAM_CHORE' && c.zone === base.rooms[0].card.zone);
    const ic = TOOL_DECK.find((t) => t.kind === 'ICE_COFFEE')!;
    const destSlot = base.rooms.find((r) => r.card.zone === errCard.endZone)!.slotIndex;
    const adjSlot = [1, 3, 4, 5, 7, 0, 2, 6, 8].find((sl) => {
      const r1 = Math.floor(sl / 3), c1 = sl % 3;
      const r2 = Math.floor(destSlot / 3), c2 = destSlot % 3;
      return Math.abs(r1 - r2) + Math.abs(c1 - c2) === 1;
    })!;

    // 1. AP=0 auto-ends for non-Mommy even when a teammate in the same room carries an errand
    const ap0NonMommy: GremlinGameState = {
      ...base,
      activeHelperId: 'ABBA',
      actionsRemaining: 1,
      rooms: base.rooms.map((r, i) => ({ ...r, state: i === 0 ? 'CLUTTERED' : 'CLEAR' })),
      helpers: {
        ...base.helpers,
        ABBA: { ...base.helpers.ABBA, slotIndex: 0, carriedErrands: [errCard] },
        NAEL: { ...base.helpers.NAEL, slotIndex: 0, carriedErrands: [otherErr] },
      },
    };
    const afterTidy = applyGremlinTeamActionCodeWithCanon(ap0NonMommy, 19, emptyGremlinTeamCanon(), true);
    expect(afterTidy.state.phase).toBe('GREMLIN_TURN'); // auto-ended straight to Gremlin turn!
    expect(afterTidy.canon).toEqual(emptyGremlinTeamCanon());

    // ...and searchGremlinTeamBestAction immediately returns End Turn (31) if already at AP=0 for non-Mommy
    const alreadyAp0 = { ...ap0NonMommy, actionsRemaining: 0 };
    const ap0Search = searchGremlinTeamBestAction(alreadyAp0, gremWeights, 40, 12);
    expect(ap0Search.actionCode).toBe(31);
    expect(ap0Search.simulations).toBe(0);

    // ...but Mommy stays open at AP=0 when she has a legal free Errand delivery/pickup
    const mommyFree: GremlinGameState = {
      ...base,
      activeHelperId: 'MOMMY',
      actionsRemaining: 1,
      mommyFreeErrandUsed: false,
      rooms: base.rooms.map((r, i) => ({ ...r, state: i === adjSlot || i === destSlot ? 'CLEAR' : 'CLUTTERED' })),
      helpers: {
        ...base.helpers,
        MOMMY: { ...base.helpers.MOMMY, slotIndex: adjSlot, carriedErrands: [errCard] },
      },
    };
    const mommyMoved = applyGremlinTeamActionCodeWithCanon(mommyFree, destSlot, emptyGremlinTeamCanon(), true);
    expect(mommyMoved.state.phase).toBe('TEAM_TURN');
    expect(mommyMoved.state.activeHelperId).toBe('MOMMY');
    expect(mommyMoved.state.actionsRemaining).toBe(0);
    expect(mommyMoved.canon.prevMove).toBe(adjSlot);

    // 2. TeamCanon forbids walking back to prevMove, blocks non-move/non-deliver/non-handoff after didHo, and orders handoffs
    const hoState: GremlinGameState = {
      ...base,
      activeHelperId: 'ABBA',
      actionsRemaining: 2,
      readyTools: [ic],
      choreRow: teamChore ? [teamChore, ...base.choreRow.slice(0, 3)] : base.choreRow,
      rooms: base.rooms.map((r, i) => ({ ...r, state: i === 0 ? 'CLUTTERED' : 'CLEAR' })),
      helpers: {
        ...base.helpers,
        ABBA: { ...base.helpers.ABBA, slotIndex: 0, carriedErrands: [errCard] },
        NAEL: { ...base.helpers.NAEL, slotIndex: 0, carriedErrands: [otherErr] },
        MOMMY: { ...base.helpers.MOMMY, slotIndex: 8, carriedErrands: [] },
        MEKIMI: { ...base.helpers.MEKIMI, slotIndex: 6, carriedErrands: [] },
      },
    };
    const backMoveCodes = getGremlinTeamActionMappings(hoState, { prevMove: 1, didHo: false, lastHo: -1 }).map((m) => m.code);
    expect(backMoveCodes).not.toContain(1);
    expect(backMoveCodes).toContain(3);

    const afterGiveActs = getGremlinTeamActionMappings(hoState, { prevMove: -1, didHo: true, lastHo: 20 }).map((m) => m.code);
    expect(afterGiveActs).not.toContain(19); // tidy blocked after handoff
    expect(afterGiveActs).not.toContain(20); // team chore blocked after handoff
    expect(afterGiveActs).not.toContain(9); // ice coffee blocked after handoff
    expect(afterGiveActs.every((c) => c < 41 || c >= 41 + 4)).toBe(true); // GIVE code < 20 blocked
    expect(afterGiveActs.some((c) => c >= 57)).toBe(false); // TAKE (0..15) blocked after GIVE (lastHo=20)

    // 3. Ordered ICE_COFFEE_PICK 2nd picks (only sl > pick1)
    const icSub: GremlinGameState = {
      ...base,
      phase: 'TEAM_SUBSTEP',
      rooms: base.rooms.map((r, i) => ({ ...r, state: i === 1 || i === 3 || i === 7 ? 'CLUTTERED' : 'CLEAR' })),
      pendingSubstep: {
        kind: 'ICE_COFFEE_PICK',
        toolId: ic.id,
        selectedSlots: [3],
        eligibleSlots: [1, 3, 7],
      },
    };
    const icCodes = getGremlinTeamActionMappings(icSub, emptyGremlinTeamCanon()).map((m) => m.code);
    expect(icCodes).toEqual([18, 9 + 7]); // Confirm + slot 7 only (slot 1 < pick1 excluded)

    // 4. 2-step tactical Team win check (Move -> Deliver) returns immediately with 0 sims
    const twoStepWin: GremlinGameState = {
      ...base,
      activeHelperId: 'ABBA',
      actionsRemaining: 2,
      doneChores: CHORE_DECK.slice(0, 13),
      totalMissionsTarget: 14,
      choreRow: [],
      choreDeck: [],
      boxedChores: CHORE_DECK.slice(13),
      rooms: base.rooms.map((r) => ({ ...r, state: 'CLEAR' })),
      helpers: {
        ...base.helpers,
        ABBA: { ...base.helpers.ABBA, slotIndex: adjSlot, carriedErrands: [errCard] },
        NAEL: { ...base.helpers.NAEL, slotIndex: 0, carriedErrands: [] },
        MOMMY: { ...base.helpers.MOMMY, slotIndex: 8, carriedErrands: [] },
        MEKIMI: { ...base.helpers.MEKIMI, slotIndex: 6, carriedErrands: [] },
      },
    };
    const fastWin = searchGremlinTeamBestAction(twoStepWin, gremWeights, 120, 77);
    expect(fastWin.actionCode).toBe(destSlot);
    expect(fastWin.teamWinProb).toBe(1.0);
    expect(fastWin.simulations).toBe(0);

    // 5. Total Balagan win message says "pushed the house to" instead of "flipped N rooms"
    const kCard = SLOW_DOWN_DECK.find((c) => c.kind === 'SINGLE_ZONE' && c.zone === 'KITCHEN')!;
    const kSlot = base.rooms.find((r) => r.card.zone === 'KITCHEN')!.slotIndex;
    const preBalagan: GremlinGameState = {
      ...base,
      phase: 'GREMLIN_TURN',
      gremlinPlaysRemaining: 1,
      balaganLimit: 6,
      rooms: base.rooms.map((r, i) => ({
        ...r,
        state: i === kSlot ? 'CLUTTERED' : i < 5 || (kSlot < 5 && i === 5) ? 'BLOCKED' : 'CLEAR',
      })),
      helpers: {
        ...base.helpers,
        ABBA: { ...base.helpers.ABBA, slotIndex: (kSlot + 1) % 9 },
      },
      gremlinHand: [kCard],
    };
    const postBalagan = applyGremlinPlay(preBalagan, 0, kSlot);
    expect(postBalagan.phase).toBe('GREMLIN_WIN');
    expect(postBalagan.lossKind).toBe('TOTAL_BALAGAN');
    expect(postBalagan.lossReason).toContain('pushed the house to 6 Red Blocked rooms');
    expect(postBalagan.lossReason).not.toContain('flipped 6 rooms');
  });
});



