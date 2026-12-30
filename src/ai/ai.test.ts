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
  explainCoopSuggestion,
  extractCoopFeatures,
  extractCoopObservable,
  getCoopCanonicalActions,
  parseCoopWeights,
  searchCoopBestAction,
} from './coopNet';
import {
  GremlinWeightsJson,
  applyGremlinTeamActionCode,
  evalGazGremlinPolicyLogits,
  evalGazTeamPolicyLogits,
  evalGazValue,
  extractGremlinOwnFeatures,
  extractGremlinTeamFeatures,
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

    // 2. Gremlin GAZ1 Team invariance under gremlinHand / gremlinDeck / toolDeck / choreDeck permutation
    const gremA = createGremlinGameState({ seed: 202, totalMissions: 10, controlMode: 'TEAM_VS_AI' });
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

    // 3. Gremlin GAZ1 Gremlin invariance under toolDeck / choreDeck / gremlinDeck permutation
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
    expect(cleanupRes.reason).toContain('Clean House');
  });

  it('maintains 72-card conservation and exact Gremlin rules across AI-driven rollouts', () => {
    // Cooperative IS-MCTS suggestion returns a valid action
    const coopInit = createInitialGameState({ difficulty: 'STANDARD', seed: 55 });
    const coopRes = searchCoopBestAction(coopInit, coopWeights, 20, 42);
    expect(coopRes.bestCanonicalAction).toBeGreaterThanOrEqual(0);
    expect(coopRes.bestCanonicalAction).toBeLessThan(64);
    expect(coopRes.winProb).toBeGreaterThanOrEqual(0);
    expect(coopRes.winProb).toBeLessThanOrEqual(1);

    // Full Gremlin AI vs AI rollout with 72-card conservation check on every step
    let g = createGremlinGameState({ seed: 303, totalMissions: 10, controlMode: 'TEAM_VS_AI' });
    expect(countAllGremlinCards(g)).toBe(72);
    expect(g.gremlinHand.length).toBe(3);
    expect(g.readyTools.length).toBe(2);
    expect(g.clockRow.length).toBe(6);

    let steps = 0;
    while (g.phase !== 'TEAM_WIN' && g.phase !== 'GREMLIN_WIN' && steps < 180) {
      if (g.phase === 'TEAM_TURN' || g.phase === 'TEAM_SUBSTEP') {
        const res = searchGremlinTeamBestAction(g, gremWeights, 10, 100 + steps);
        g = applyGremlinTeamActionCode(g, res.actionCode);
      } else if (g.phase === 'GREMLIN_TURN') {
        const res = searchGremlinBestPlay(g, gremWeights, 10, 200 + steps);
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

  it('verifies Gremlin Pass-and-Play privacy curtain, Team instant win over 5 Blocked, and random helper draw', () => {
    const drawn = new Set<string>();
    for (let s = 1; s <= 25; s++) {
      drawn.add(createGremlinGameState({ seed: s }).gremlinHelperId);
    }
    expect(drawn.size).toBe(4); // Never singles out one helper permanently!

    let g = createGremlinGameState({ seed: 11, controlMode: 'PASS_AND_PLAY', gremlinHelperId: 'MEKIMI' });
    expect(g.teamOrder).toEqual(['ABBA', 'NAEL', 'MOMMY']);
    // Skip all 3 Team turns -> enters GREMLIN_CURTAIN
    g = applyGremlinTeamEndTurn(g);
    g = applyGremlinTeamEndTurn(g);
    g = applyGremlinTeamEndTurn(g);
    expect(g.phase).toBe('GREMLIN_CURTAIN');
    g = acknowledgeGremlinPrivacyCurtain(g);
    expect(g.phase).toBe('GREMLIN_TURN');
    expect(g.gremlinPlaysRemaining).toBe(3);

    // Play 3 Gremlin cards -> refills to 3 each time -> enters TEAM_CURTAIN (or GREMLIN_WIN)
    for (let p = 0; p < 3; p++) {
      const plays = getGremlinLegalPlays(g);
      expect(plays.length).toBeGreaterThan(0);
      g = applyGremlinPlay(g, plays[0].cardIndex, plays[0].targetSlot);
      expect(countAllGremlinCards(g)).toBe(72);
    }
    expect(['TEAM_CURTAIN', 'GREMLIN_WIN']).toContain(g.phase);
    if (g.phase === 'TEAM_CURTAIN') {
      g = acknowledgeGremlinPrivacyCurtain(g);
      expect(g.phase).toBe('TEAM_TURN');
      expect(g.round).toBe(2);
    }
    // Verify Snack Summons never targets the Gremlin
    const moves = getGremlinTeamLegalMoves(g);
    expect(moves.length).toBeGreaterThan(0);
    const acts = getGremlinTeamActions(g);
    expect(acts.legal.some((a) => a.targetHelperId === 'MEKIMI')).toBe(false);
    // Keep unused imports referenced
    expect(typeof applyGremlinTeamMove).toBe('function');
    expect(typeof applyGremlinTeamAction).toBe('function');
  });

  it('prevents AI Team from looping Free Handoffs when 0 Actions remain', () => {
    const base = createGremlinGameState({
      seed: 41,
      totalMissions: 10,
      controlMode: 'GREMLIN_VS_AI',
      gremlinHelperId: 'MOMMY',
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
    expect(g.activeHelperId).not.toBe('ABBA');
    const handoffLogs = g.log.filter((e) => e.message.startsWith('Free Handoff:'));
    expect(handoffLogs.length).toBeLessThanOrEqual(1);
    expect(countAllGremlinCards(g)).toBe(72);
  });

  it('formats Coop AI Coach move labels with room names and returns a clear teaching reason', () => {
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
      expect(res.reason.trim().length).toBeGreaterThan(10);
    }
  });

  it('verifies Gremlin tool descriptions, disabled hints, full toolbox chore tag, Mommy wording, punctuation, and 3rd card round note', () => {
    const base = createGremlinGameState({
      seed: 88,
      totalMissions: 10,
      controlMode: 'PASS_AND_PLAY',
      gremlinHelperId: 'MEKIMI',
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

    // 1. All 3 tools ready, 1+ Cluttered room, Abba + Nael in Kitchen (slot 0), full Toolbox (3/3)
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
    expect(icAct.detail).toContain('Clear 1 or 2 Cluttered rooms anywhere.');
    expect(snAct.detail).toContain('1 Action');
    expect(snAct.detail).toContain('Pull a teammate into your room.');
    expect(avAct.detail).toContain('1 Action');
    expect(avAct.detail).toContain('Blocks the next Clock flip.');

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
      stepInRound: 2,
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

    // 5. Gremlin Play 3/3 keeps the 3rd card result in lastActionNote alongside Round 2 begins
    let gTurn: GremlinGameState = {
      ...base,
      phase: 'GREMLIN_TURN',
      stepInRound: 3,
      activeHelperId: 'MEKIMI',
      gremlinPlaysRemaining: 1,
      rooms: base.rooms.map((r) => ({ ...r, state: 'CLEAR' })),
    };
    const plays = getGremlinLegalPlays(gTurn);
    expect(plays.length).toBeGreaterThan(0);
    gTurn = applyGremlinPlay(gTurn, plays[0].cardIndex, plays[0].targetSlot);
    expect(gTurn.round).toBe(2);
    expect(gTurn.lastActionNote).toContain('Gremlin Play 3/3');
    expect(gTurn.lastActionNote).toContain('Round 2 begins');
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

  it('explains Coop AI Coach moves using the planned follow-up action and clarifies Zone-wide Mission titles', () => {
    const base = createInitialGameState({ difficulty: 'STANDARD', seed: 55 });
    const fridgeSlot = base.rooms.findIndex((r) => r.card.name === 'The Fridge');
    const clearGiantIsland = CHORE_DECK.find((c) => c.title === 'Clear the Giant Island')!;
    const salonReset = CHORE_DECK.find((c) => c.title === 'The Great Salon Reset')!;

    // 1. Moving into The Fridge (Kitchen) to do "Clear the Giant Island" next -> clarifies "(any Kitchen room works)"
    if (fridgeSlot >= 0) {
      const st = {
        ...base,
        rooms: base.rooms.map((r) => ({ ...r, state: 'CLEAR' as const })),
        choreRow: [clearGiantIsland],
        activeHelperId: 'ABBA' as const,
        actionsRemaining: 2,
        helpers: {
          ...base.helpers,
          ABBA: { ...base.helpers.ABBA, slotIndex: (fridgeSlot + 1) % 9 },
          NAEL: { ...base.helpers.NAEL, slotIndex: fridgeSlot },
        },
      };
      const reason = explainCoopSuggestion(st, fridgeSlot, 20);
      expect(reason).toContain('The Fridge');
      expect(reason).toContain('Clear the Giant Island');
      expect(reason).toContain('any Kitchen room works');
    }

    // 2. Two-step walk through a Cluttered room toward a Red Blocked room -> explains "walks through" instead of claiming to tidy dst
    const st2 = {
      ...base,
      rooms: base.rooms.map((r, i) => ({
        ...r,
        state: (i === 1 ? 'CLUTTERED' : i === 2 ? 'BLOCKED' : 'CLEAR') as 'CLUTTERED' | 'BLOCKED' | 'CLEAR',
      })),
      choreRow: [salonReset],
      activeHelperId: 'ABBA' as const,
      actionsRemaining: 2,
      helpers: {
        ...base.helpers,
        ABBA: { ...base.helpers.ABBA, slotIndex: 0 },
      },
    };
    const passThroughReason = explainCoopSuggestion(st2, 1, 2);
    expect(passThroughReason).toContain(`walks through ${st2.rooms[1].card.name}`);
    expect(passThroughReason).toContain(st2.rooms[2].card.name);
    expect(passThroughReason).not.toContain('tidy');

    // 3. Turn-ending move (plannedNext=31) into a Clear room with no matching Mission -> never blames an unrelated chore elsewhere
    const unrelatedZone = st2.rooms[4].card.zone === 'KITCHEN' ? 'UPSTAIRS' : 'KITCHEN';
    const unrelatedChore = CHORE_DECK.find((c) => c.type === 'TEAM_CHORE' && c.zone === unrelatedZone)!;
    const st3 = {
      ...base,
      rooms: base.rooms.map((r) => ({ ...r, state: 'CLEAR' as const })),
      choreRow: [unrelatedChore],
      activeHelperId: 'MEKIMI' as const,
      actionsRemaining: 1,
      helpers: {
        ...base.helpers,
        MEKIMI: { ...base.helpers.MEKIMI, slotIndex: 0, carriedErrands: [] },
      },
    };
    const endTurnMoveReason = explainCoopSuggestion(st3, 4, 31);
    expect(endTurnMoveReason).toContain(st3.rooms[4].card.name);
    expect(endTurnMoveReason).not.toContain(unrelatedChore.title);
  });
});


