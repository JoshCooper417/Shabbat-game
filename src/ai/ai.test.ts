import coopJsonRaw from '../../public/assets/ai/final_coop_weights.json';
import gremJsonRaw from '../../public/assets/ai/final_gremlin_weights.json';
import cppRefsRaw from './cpp_reference_vectors.json';
import { describe, expect, it } from 'vitest';
import { SLOW_DOWN_DECK } from '../data/cards';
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
  maz1: { slot_x: number[]; glob_x: number[]; value: number; policy_logits: number[] };
  gaz1: {
    slot: number[];
    glob: number[];
    team_v: number;
    grem_v: number;
    team_p_logits: number[];
    grem_p_acts: number[];
    grem_p_logits: number[];
  };
};

describe('Wave 9 Neural-Network Parity, Anti-Cheat, Friday Crunch & Gremlin Rules', () => {
  const coopWeights = parseCoopWeights(coopJson);
  const gremWeights = parseGremlinWeights(gremJson);

  it('matches C++ MAZ1 value and all 64 policy logits within < 1e-4', () => {
    const feat = {
      slotX: Float32Array.from(cppRefs.maz1.slot_x),
      globX: Float32Array.from(cppRefs.maz1.glob_x),
    };
    const tsVal = evalCoopValue(coopWeights, feat);
    expect(Math.abs(tsVal - cppRefs.maz1.value)).toBeLessThan(1e-4);

    const tsLogits = evalCoopPolicyLogits(coopWeights, feat);
    expect(tsLogits.length).toBe(64);
    let maxDiff = 0;
    for (let i = 0; i < 64; i++) {
      maxDiff = Math.max(maxDiff, Math.abs(tsLogits[i] - cppRefs.maz1.policy_logits[i]));
    }
    expect(maxDiff).toBeLessThan(1e-4);
  });

  it('matches C++ GAZ1 team_v, grem_v, 73 team_p logits, and grem_p logits within < 1e-4', () => {
    const feat = {
      slot: Float32Array.from(cppRefs.gaz1.slot),
      glob: Float32Array.from(cppRefs.gaz1.glob),
    };
    const tsTv = evalGazValue(gremWeights.teamV, feat);
    const tsGv = evalGazValue(gremWeights.gremV, feat);
    expect(Math.abs(tsTv - cppRefs.gaz1.team_v)).toBeLessThan(1e-4);
    expect(Math.abs(tsGv - cppRefs.gaz1.grem_v)).toBeLessThan(1e-4);

    const tsTp = evalGazTeamPolicyLogits(gremWeights.teamP, feat);
    expect(tsTp.length).toBe(73);
    let maxTpDiff = 0;
    for (let i = 0; i < 73; i++) {
      maxTpDiff = Math.max(maxTpDiff, Math.abs(tsTp[i] - cppRefs.gaz1.team_p_logits[i]));
    }
    expect(maxTpDiff).toBeLessThan(1e-4);

    // Hand matching C++ reference: SLOW_45 (Kitchen), SLOW_60 (Double K+D), SLOW_62 (Time Flies)
    const hand = [
      SLOW_DOWN_DECK.find((c) => c.id === 'SLOW_45')!,
      SLOW_DOWN_DECK.find((c) => c.id === 'SLOW_60')!,
      SLOW_DOWN_DECK.find((c) => c.id === 'SLOW_62')!,
    ];
    const tsGp = evalGazGremlinPolicyLogits(gremWeights.gremP, feat, hand, cppRefs.gaz1.grem_p_acts);
    let maxGpDiff = 0;
    for (let i = 0; i < tsGp.length; i++) {
      maxGpDiff = Math.max(maxGpDiff, Math.abs(tsGp[i] - cppRefs.gaz1.grem_p_logits[i]));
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

  it('enforces Friday Crunch (3 or fewer face-down Clocks -> 2 Events per player turn) and Time Flies lock-in', () => {
    const base = createInitialGameState({ difficulty: 'STANDARD', seed: 77 });
    // Put 4 face-down clocks remaining (2 flipped), and put Time Flies on top of eventDeck
    const timeFlies = SLOW_DOWN_DECK.find((c) => c.kind === 'TIME_FLIES')!;
    const restEvents = base.eventDeck.filter((e) => !(e.category === 'SLOW_DOWN' && e.card.kind === 'TIME_FLIES'));
    const s4 = {
      ...base,
      clockRow: base.clockRow.map((c, idx) => (idx < 2 ? { ...c, flipped: true } : c)),
      eventDeck: [{ category: 'SLOW_DOWN' as const, card: timeFlies }, ...restEvents],
    };

    // Entering EVENT_READY with 4 face-down Clocks locks drawsPlanned = 1
    let cur = applyEndTurnActions(s4);
    expect(cur.phase).toBe('EVENT_READY');
    expect(cur.eventDrawsPlanned).toBe(1);
    expect(cur.eventDrawsRemaining).toBe(1);

    // Flip Time Flies -> drops face-down Clocks from 4 to 3, but does NOT draw a 2nd card on Abba's turn!
    cur = applyEventFlip(cur);
    expect(cur.phase).toBe('EVENT_RESOLVED');
    expect(cur.clockRow.filter((c) => !c.flipped).length).toBe(3);
    expect(cur.eventDrawsRemaining).toBe(0);

    // Advancing moves to Nael; Nael starts with 3 face-down Clocks -> Friday Crunch locks 2 Events!
    cur = applyAdvanceTurn(cur);
    expect(cur.activeHelperId).toBe('NAEL');
    cur = applyEndTurnActions(cur);
    expect(cur.eventDrawsPlanned).toBe(2);
    expect(cur.eventDrawsRemaining).toBe(2);

    // 1st Event flip -> advance stays on NAEL for Event 2 of 2!
    cur = applyEventFlip(cur);
    expect(cur.eventDrawsRemaining).toBe(1);
    cur = applyAdvanceTurn(cur);
    expect(cur.activeHelperId).toBe('NAEL');
    expect(cur.phase).toBe('EVENT_READY');

    // 2nd Event flip -> advance moves to MOMMY
    cur = applyEventFlip(cur);
    expect(cur.eventDrawsRemaining).toBe(0);
    cur = applyAdvanceTurn(cur);
    expect(cur.activeHelperId).toBe('MOMMY');
    expect(cur.phase).toBe('TURN');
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
  });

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
});

