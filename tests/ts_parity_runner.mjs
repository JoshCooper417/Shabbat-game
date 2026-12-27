#!/usr/bin/env node
// Live zero-dependency C++ <-> TypeScript parity runner (Node 22 native TS + registerHooks).
// Verifies:
//   1. 16-state MAZ2_INT8 & GAZ2_INT8 feature + logit parity (< 1e-4) against live C++ ref-vec --multi 1
//   2. Live crunch3_only_final setups & multi-round Friday Crunch 2-event trace against shabbat_test --verify-crunch-parity
//   3. Zero-cheating hidden-deck/hand permutation invariance in TS feature extractors

import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import { registerHooks } from 'node:module';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);
const REPO_ROOT = path.resolve(__dirname, '..');

registerHooks({
  resolve(specifier, context, nextResolve) {
    if ((specifier.startsWith('./') || specifier.startsWith('../')) && !path.extname(specifier) && context.parentURL) {
      const base = path.resolve(path.dirname(fileURLToPath(context.parentURL)), specifier);
      for (const ext of ['.ts', '.tsx', '/index.ts']) {
        if (fs.existsSync(base + ext)) {
          return nextResolve(pathToFileURL(base + ext).href, context);
        }
      }
    }
    return nextResolve(specifier, context);
  },
  load(url, context, nextLoad) {
    if (url.endsWith('.ts')) {
      const src = fs.readFileSync(fileURLToPath(url), 'utf8');
      const names = [...src.matchAll(/^\s*export\s+(?:interface|type)\s+([A-Za-z0-9_]+)/gm)].map((m) => m[1]);
      const res = nextLoad(url, context);
      if (names.length > 0 && (typeof res.source === 'string' || res.source instanceof Uint8Array)) {
        const text = typeof res.source === 'string' ? res.source : Buffer.from(res.source).toString('utf8');
        const stub = '\n' + [...new Set(names)].map((n) => `export const ${n} = undefined;`).join('\n') + '\n';
        return { ...res, source: text + stub };
      }
      return res;
    }
    return nextLoad(url, context);
  },
});

const { SEAT_ORDER, SLOW_DOWN_DECK } = await import(pathToFileURL(path.join(REPO_ROOT, 'src/data/cards.ts')).href);
const { getActionEvaluation } = await import(pathToFileURL(path.join(REPO_ROOT, 'src/engine/actions.ts')).href);
const { countAllPhysicalCards } = await import(pathToFileURL(path.join(REPO_ROOT, 'src/engine/helpers.ts')).href);
const { getLegalMoves } = await import(pathToFileURL(path.join(REPO_ROOT, 'src/engine/movement.ts')).href);
const { applyAction, applyAdvanceTurn, applyEndTurnActions, applyEventFlip } = await import(pathToFileURL(path.join(REPO_ROOT, 'src/engine/reducer.ts')).href);
const { createInitialGameState } = await import(pathToFileURL(path.join(REPO_ROOT, 'src/engine/setup.ts')).href);
const { applyGremlinTeamEndTurn, createGremlinGameState } = await import(pathToFileURL(path.join(REPO_ROOT, 'src/engine/gremlin.ts')).href);
const {
  evalCoopPolicyLogits,
  evalCoopValue,
  extractCoopFeatures,
  extractCoopObservable,
  getCoopCanonicalActions,
  parseCoopWeights,
} = await import(pathToFileURL(path.join(REPO_ROOT, 'src/ai/coopNet.ts')).href);
const {
  evalGazGremlinPolicyLogits,
  evalGazTeamPolicyLogits,
  evalGazValue,
  extractGremlinOwnFeatures,
  extractGremlinTeamFeatures,
  parseGremlinWeights,
} = await import(pathToFileURL(path.join(REPO_ROOT, 'src/ai/gremlinNet.ts')).href);

const SHABBAT_LAB = path.join(REPO_ROOT, 'sim_cpp/build/shabbat_lab');
const SHABBAT_TEST = path.join(REPO_ROOT, 'sim_cpp/build/shabbat_test');
const GREMLIN_AZ = path.join(REPO_ROOT, 'sim_cpp/build/shabbat_gremlin_az');
const COOP_MODEL = path.join(REPO_ROOT, 'sim/runs/wave10/maz2_gen4_coop.bin');
const GREM_MODEL = path.join(REPO_ROOT, 'sim/runs/wave10/gaz2_gen22_gremlin.bin');

function snapshotState(state) {
  const c = countAllPhysicalCards(state);
  assert.equal(c.total, 72, `72-card violation: ${JSON.stringify(c)}`);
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
      ABBA: { slotIndex: state.helpers.ABBA.slotIndex, carriedErrands: state.helpers.ABBA.carriedErrands.map((ch) => ch.id) },
      NAEL: { slotIndex: state.helpers.NAEL.slotIndex, carriedErrands: state.helpers.NAEL.carriedErrands.map((ch) => ch.id) },
      MOMMY: { slotIndex: state.helpers.MOMMY.slotIndex, carriedErrands: state.helpers.MOMMY.carriedErrands.map((ch) => ch.id) },
      MEKIMI: { slotIndex: state.helpers.MEKIMI.slotIndex, carriedErrands: state.helpers.MEKIMI.carriedErrands.map((ch) => ch.id) },
    },
    choreRow: state.choreRow.map((ch) => ch.id),
    choreDeck: state.choreDeck.map((ch) => ch.id),
    doneChores: state.doneChores.map((ch) => ch.id),
    boxedChores: state.boxedChores.map((ch) => ch.id),
    clockRow: state.clockRow.map((cl) => ({ id: cl.id, isShabbatBegins: cl.isShabbatBegins, flipped: cl.flipped })),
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
            ? { category: state.lastEvent.drawnCard.category, cardId: state.lastEvent.drawnCard.card.id }
            : null,
          reshuffledDiscard: state.lastEvent.reshuffledDiscard,
          noteKinds: state.lastEvent.notes.map((n) => n.kind),
          highlightedSlots: [...state.lastEvent.highlightedSlots],
        }
      : null,
    cardCounts: c,
  };
}

function getLegalActionIds(state) {
  return getActionEvaluation(state).legal.map((a) => a.id);
}

const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), 'shabbat_ts_parity_'));
try {
  // 1. 16-state Int8 feature + logit parity (8 Co-op + 4 Gremlin Team + 4 Gremlin Own)
  const coopRefPath = path.join(tmpDir, 'coop_multi.json');
  const gremRefPath = path.join(tmpDir, 'grem_multi.json');
  execFileSync(SHABBAT_LAB, ['ref-vec', '--model', COOP_MODEL, '--quant', '1', '--multi', '1', '--out', coopRefPath], { stdio: 'pipe' });
  execFileSync(GREMLIN_AZ, ['--ref-vec', '--model', GREM_MODEL, '--multi', '1', '--out', gremRefPath], { stdio: 'pipe' });

  const coopW = parseCoopWeights(JSON.parse(fs.readFileSync(path.join(REPO_ROOT, 'public/assets/ai/final_coop_weights.json'), 'utf8')));
  const gremW = parseGremlinWeights(JSON.parse(fs.readFileSync(path.join(REPO_ROOT, 'public/assets/ai/final_gremlin_weights.json'), 'utf8')));
  const coopRefs = JSON.parse(fs.readFileSync(coopRefPath, 'utf8'));
  const gremRefs = JSON.parse(fs.readFileSync(gremRefPath, 'utf8'));

  assert.equal(coopRefs.states.length, 8, 'Expected 8 Co-op multi-state vectors');
  assert.equal(gremRefs.team_states.length, 4, 'Expected 4 Gremlin team vectors');
  assert.equal(gremRefs.grem_states.length, 4, 'Expected 4 Gremlin own vectors');

  let maxValDiff = 0;
  let maxLogitDiff = 0;

  for (const st of coopRefs.states) {
    const feat = {
      slotX: Float32Array.from(st.slot_x),
      globX: Float32Array.from(st.glob_x),
      roomZones: Uint8Array.from(st.room_zones),
      activeSlot: st.active_slot,
    };
    const v = evalCoopValue(coopW, feat);
    const dv = Math.abs(v - st.value);
    maxValDiff = Math.max(maxValDiff, dv);
    assert.ok(dv < 1e-4, `MAZ2 value mismatch on ${st.tag}: ${dv}`);

    const logits = evalCoopPolicyLogits(coopW, feat);
    assert.equal(logits.length, 64);
    for (let i = 0; i < 64; i++) {
      const dl = Math.abs(logits[i] - st.policy_logits[i]);
      maxLogitDiff = Math.max(maxLogitDiff, dl);
      assert.ok(dl < 1e-4, `MAZ2 logit[${i}] mismatch on ${st.tag}: ${dl}`);
    }
  }

  for (const st of gremRefs.team_states) {
    const feat = {
      slot: Float32Array.from(st.slot),
      glob: Float32Array.from(st.glob),
      roomZones: Uint8Array.from(st.zones),
      activeSlot: st.active_slot,
    };
    const v = evalGazValue(gremW.team, feat);
    const dv = Math.abs(v - st.v);
    maxValDiff = Math.max(maxValDiff, dv);
    assert.ok(dv < 1e-4, `GAZ2 team value mismatch on ${st.tag}: ${dv}`);

    const logits = evalGazTeamPolicyLogits(gremW.team, feat);
    assert.equal(logits.length, 73);
    for (let i = 0; i < 73; i++) {
      const dl = Math.abs(logits[i] - st.p_logits[i]);
      maxLogitDiff = Math.max(maxLogitDiff, dl);
      assert.ok(dl < 1e-4, `GAZ2 team logit[${i}] mismatch on ${st.tag}: ${dl}`);
    }
  }

  for (const st of gremRefs.grem_states) {
    const feat = {
      slot: Float32Array.from(st.slot),
      glob: Float32Array.from(st.glob),
      roomZones: Uint8Array.from(st.zones),
      activeSlot: st.active_slot,
    };
    const v = evalGazValue(gremW.grem, feat);
    const dv = Math.abs(v - st.v);
    maxValDiff = Math.max(maxValDiff, dv);
    assert.ok(dv < 1e-4, `GAZ2 grem value mismatch on ${st.tag}: ${dv}`);

    const hand = st.hand_ids.map((id) => {
      const found = SLOW_DOWN_DECK.find((c) => c.id === id);
      assert.ok(found, `Unknown slow down card id: ${id}`);
      return found;
    });
    const logits = evalGazGremlinPolicyLogits(gremW.grem, feat, hand, st.p_acts);
    assert.equal(logits.length, st.p_logits.length);
    for (let i = 0; i < logits.length; i++) {
      const dl = Math.abs(logits[i] - st.p_logits[i]);
      maxLogitDiff = Math.max(maxLogitDiff, dl);
      assert.ok(dl < 1e-4, `GAZ2 grem logit[${i}] mismatch on ${st.tag}: ${dl}`);
    }
  }
  console.log(`[PASS] 16-state Int8 parity (8 Co-op + 4 Team + 4 Grem): maxValDiff=${maxValDiff.toExponential(3)} maxLogitDiff=${maxLogitDiff.toExponential(3)}`);

  // 2. Live crunch3_only_final setups + multi-round Friday Crunch 2-event trace + live extractCoopFeatures parity
  const serializeCoopFeat = (st) => {
    const f = extractCoopFeatures(extractCoopObservable(st), getCoopCanonicalActions(st).legalMask);
    return {
      slot_x: Array.from(f.slotX),
      glob_x: Array.from(f.globX),
      room_zones: Array.from(f.roomZones),
      active_slot: f.activeSlot,
    };
  };

  const setups = [
    { difficulty: 'STANDARD', seed: 101 },
    { difficulty: 'STANDARD', seed: 102 },
    { difficulty: 'HARD', seed: 201 },
    { difficulty: 'HARD', seed: 202 },
  ].map(({ difficulty, seed }) => {
    const st = createInitialGameState({ difficulty, seed });
    return {
      difficulty,
      seed,
      state: snapshotState(st),
      ts_feat: serializeCoopFeat(st),
    };
  });

  // Pick a deterministic seed starting with Cousin Aviel (USE_EARLY_PREP) so clockShieldsCount > 0 is exercised live
  let traceSeed = 101;
  for (let cand = 101; cand <= 140; cand++) {
    const probe = createInitialGameState({ difficulty: 'STANDARD', seed: cand });
    if (getActionEvaluation(probe).legal.some((a) => a.type === 'USE_EARLY_PREP')) {
      traceSeed = cand;
      break;
    }
  }

  let cur = createInitialGameState({ difficulty: 'STANDARD', seed: traceSeed });
  const initial_state = snapshotState(cur);
  const steps = [];
  let stepIdx = 0;
  let sawCrunch = false;
  let usedShield = false;

  const pushStep = (tag, command, fn) => {
    const pre_state = snapshotState(cur);
    const legal_moves = getLegalMoves(cur).map((m) => ({ targetSlot: m.targetSlot, kind: m.kind }));
    const legal_action_ids = getLegalActionIds(cur);
    const ts_feat = cur.phase === 'TURN' ? serializeCoopFeat(cur) : undefined;
    cur = fn(cur);
    const post_state = snapshotState(cur);
    const rec = { step: stepIdx++, tag, mechanics: [], pre_state, legal_moves, legal_action_ids, command, post_state };
    if (ts_feat) rec.ts_feat = ts_feat;
    steps.push(rec);
  };

  for (let guard = 0; guard < 160 && cur.phase !== 'WON' && cur.phase !== 'LOST'; guard++) {
    const remClocks = cur.clockRow.filter((c) => !c.flipped).length;
    if (cur.phase === 'TURN') {
      const avielAct = !usedShield ? getActionEvaluation(cur).legal.find((a) => a.type === 'USE_EARLY_PREP') : null;
      if (avielAct) {
        usedShield = true;
        pushStep(`aviel_r${cur.round}_t${cur.turnInRound}`, { kind: 'ACTION', actionId: avielAct.id }, (s) => applyAction(s, avielAct.id));
      } else {
        pushStep(`end_r${cur.round}_t${cur.turnInRound}`, { kind: 'END_TURN_ACTIONS' }, (s) => applyEndTurnActions(s));
      }
    } else if (cur.phase === 'EVENT_READY') {
      if (remClocks <= 3 && cur.eventDrawsPlanned === 2) {
        sawCrunch = true;
        pushStep(`flip_crunch_r${cur.round}_t${cur.turnInRound}`, { kind: 'EVENT_FLIP' }, (s) => {
          let st = applyEventFlip(s);
          const mergedNotes = [...(st.lastEvent?.notes ?? [])];
          const mergedSlots = [...(st.lastEvent?.highlightedSlots ?? [])];
          let anyReshuffled = Boolean(st.lastEvent?.reshuffledDiscard);
          while (st.phase === 'EVENT_RESOLVED' && (st.eventDrawsRemaining ?? 0) > 0) {
            st = applyAdvanceTurn(st);
            if (st.phase === 'EVENT_READY') {
              st = applyEventFlip(st);
              mergedNotes.push(...(st.lastEvent?.notes ?? []));
              for (const sl of st.lastEvent?.highlightedSlots ?? []) {
                if (!mergedSlots.includes(sl)) mergedSlots.push(sl);
              }
              anyReshuffled = anyReshuffled || Boolean(st.lastEvent?.reshuffledDiscard);
            }
          }
          if (st.lastEvent) {
            st = {
              ...st,
              lastEvent: {
                ...st.lastEvent,
                reshuffledDiscard: anyReshuffled,
                notes: mergedNotes,
                highlightedSlots: mergedSlots,
              },
            };
          }
          return st;
        });
      } else {
        pushStep(`flip_r${cur.round}_t${cur.turnInRound}`, { kind: 'EVENT_FLIP' }, (s) => applyEventFlip(s));
      }
    } else if (cur.phase === 'EVENT_RESOLVED') {
      pushStep(`adv_r${cur.round}_t${cur.turnInRound}`, { kind: 'ADVANCE_TURN' }, (s) => applyAdvanceTurn(s));
      if (sawCrunch && cur.phase === 'TURN' && cur.clockRow.filter((c) => !c.flipped).length <= 3) break;
    } else {
      break;
    }
  }
  assert.ok(sawCrunch, 'TS crunch trace never entered clock_remaining<=3 2-event Friday Crunch');
  assert.ok(usedShield, 'TS crunch trace never exercised USE_EARLY_PREP (clockShieldsCount > 0)');

  const crunchJsonPath = path.join(tmpDir, 'crunch_parity.json');
  fs.writeFileSync(
    crunchJsonPath,
    JSON.stringify({
      setups,
      golden_trace: {
        name: `crunch3_live_s${traceSeed}`,
        difficulty: 'STANDARD',
        seed: traceSeed,
        initial_state,
        steps,
        final_phase: cur.phase,
      },
    }),
    'utf8',
  );
  const out = execFileSync(SHABBAT_TEST, ['--verify-crunch-parity', crunchJsonPath], { encoding: 'utf8' });
  process.stdout.write(out);

  // 2b. Live TS <-> C++ Gremlin feature extraction parity (4 Team + 4 Gremlin Own states across gh=0..3)
  const teamFeatStates = [];
  const gremFeatStates = [];
  for (let gh = 0; gh < 4; gh++) {
    const seed = 202 + gh * 7;
    let gs = createGremlinGameState({ seed, totalMissions: 10, gremlinHelperId: SEAT_ORDER[gh], controlMode: 'TEAM_VS_AI' });
    const tf = extractGremlinTeamFeatures(gs);
    teamFeatStates.push({
      seed,
      gh,
      slot: Array.from(tf.slot),
      glob: Array.from(tf.glob),
      zones: Array.from(tf.roomZones),
      active_slot: tf.activeSlot,
    });
    for (let t = 0; t < 3; t++) gs = applyGremlinTeamEndTurn(gs);
    assert.equal(gs.phase, 'GREMLIN_TURN', `Expected GREMLIN_TURN after 3 team end turns for gh=${gh}`);
    const gf = extractGremlinOwnFeatures(gs);
    gremFeatStates.push({
      seed,
      gh,
      end_turns: 3,
      slot: Array.from(gf.slot),
      glob: Array.from(gf.glob),
      zones: Array.from(gf.roomZones),
      active_slot: gf.activeSlot,
    });
  }
  const gremFeatPath = path.join(tmpDir, 'grem_feat_parity.json');
  fs.writeFileSync(gremFeatPath, JSON.stringify({ team_states: teamFeatStates, grem_states: gremFeatStates }), 'utf8');
  const gout = execFileSync(GREMLIN_AZ, ['--verify-feat-parity', gremFeatPath], { encoding: 'utf8' });
  process.stdout.write(gout);

  // 3. Zero-cheating hidden-deck/hand permutation invariance in TS extractors
  const coopA = createInitialGameState({ difficulty: 'STANDARD', seed: 101 });
  const coopB = {
    ...coopA,
    choreDeck: [...coopA.choreDeck].reverse(),
    eventDeck: [...coopA.eventDeck].reverse(),
    boxedChores: [...coopA.boxedChores].reverse(),
    boxedTools: [...coopA.boxedTools].reverse(),
  };
  const fA = extractCoopFeatures(extractCoopObservable(coopA), getCoopCanonicalActions(coopA).legalMask);
  const fB = extractCoopFeatures(extractCoopObservable(coopB), getCoopCanonicalActions(coopB).legalMask);
  assert.deepEqual(Array.from(fA.slotX), Array.from(fB.slotX));
  assert.deepEqual(Array.from(fA.globX), Array.from(fB.globX));

  const gremA = createGremlinGameState({ seed: 202, totalMissions: 10, controlMode: 'TEAM_VS_AI' });
  const gremB = {
    ...gremA,
    gremlinHand: [...gremA.gremlinHand].reverse(),
    gremlinDeck: [...gremA.gremlinDeck].reverse(),
    toolDeck: [...gremA.toolDeck].reverse(),
    choreDeck: [...gremA.choreDeck].reverse(),
  };
  assert.deepEqual(Array.from(extractGremlinTeamFeatures(gremA).slot), Array.from(extractGremlinTeamFeatures(gremB).slot));
  assert.deepEqual(Array.from(extractGremlinTeamFeatures(gremA).glob), Array.from(extractGremlinTeamFeatures(gremB).glob));
  assert.deepEqual(Array.from(extractGremlinOwnFeatures(gremA).slot), Array.from(extractGremlinOwnFeatures(gremB).slot));
  assert.deepEqual(Array.from(extractGremlinOwnFeatures(gremA).glob), Array.from(extractGremlinOwnFeatures(gremB).glob));
  console.log('[PASS] TS zero-cheating hidden-deck/hand permutation invariance (Co-op, Team, Gremlin)');
} finally {
  fs.rmSync(tmpDir, { recursive: true, force: true });
}
