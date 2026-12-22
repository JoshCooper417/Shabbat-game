import { HELPER_DEFS, SEAT_ORDER } from '../data/cards';
import {
  GremlinGameState,
  applyGremlinPlay,
  applyGremlinTeamAction,
  applyGremlinTeamEndTurn,
  applyGremlinTeamMove,
  applyGremlinTeamSubstep,
  getGremlinLegalPlays,
  getGremlinTeamActions,
  getGremlinTeamLegalMoves,
} from '../engine/gremlin';
import { mulberry32, shuffleWithRng } from '../engine/helpers';
import { HelperId, SlowDownCardDef, ZoneId } from '../engine/types';

export interface GremlinWeightsJson {
  format: string;
  team_v: number[];
  team_p: number[];
  grem_v: number[];
  grem_p: number[];
}

export interface GremlinWeights {
  teamV: Float32Array;
  teamP: Float32Array;
  gremV: Float32Array;
  gremP: Float32Array;
}

export const GAZ_SLOT_DIM = 20;
export const GAZ_GLOB_DIM = 48;
export const GAZ_CFEAT_DIM = 10;
export const GAZ_SHID = 24;
export const GAZ_POOL_DIM = 48;
export const GAZ_TRUNK_IN = 96;
export const GAZ_HID1 = 64;
export const GAZ_HID2 = 32;
export const GAZ_TEAM_ACTS = 73;
export const GAZ_T_GLOB_ACTS = 55;
export const GAZ_T_POL_SHID = 16;
export const GAZ_G_POL_HID = 16;

const OFF_WS = 0;
const OFF_BS = GAZ_SLOT_DIM * GAZ_SHID; // 480
const OFF_W1 = OFF_BS + GAZ_SHID; // 504
const OFF_B1 = OFF_W1 + GAZ_TRUNK_IN * GAZ_HID1; // 6648
const OFF_W2 = OFF_B1 + GAZ_HID1; // 6712
const OFF_B2 = OFF_W2 + GAZ_HID1 * GAZ_HID2; // 8760
const OFF_HEAD = OFF_B2 + GAZ_HID2; // 8792

const ZONE_TO_IDX: Record<ZoneId, number> = {
  KITCHEN: 0,
  DOWNSTAIRS: 1,
  TABLE: 2,
  UPSTAIRS: 3,
};

const HELPER_TO_IDX: Record<HelperId, number> = {
  ABBA: 0,
  NAEL: 1,
  MOMMY: 2,
  MEKIMI: 3,
};

const TOOL_KIND_TO_IDX = {
  ICE_COFFEE: 0,
  SNACK_SUMMONS: 1,
  EARLY_PREP: 2,
} as const;

export function parseGremlinWeights(json: GremlinWeightsJson): GremlinWeights {
  if (json.format !== 'GAZ1') {
    throw new Error(`Expected GAZ1 weights, got ${json.format}`);
  }
  return {
    teamV: Float32Array.from(json.team_v),
    teamP: Float32Array.from(json.team_p),
    gremV: Float32Array.from(json.grem_v),
    gremP: Float32Array.from(json.grem_p),
  };
}

function manhattan(a: number, b: number): number {
  return Math.abs(Math.floor(a / 3) - Math.floor(b / 3)) + Math.abs((a % 3) - (b % 3));
}

function helperDist(hIdx: number, a: number, b: number): number {
  if (a === b) return 0;
  if (hIdx === 3) return 1; // Mekimi
  return manhattan(a, b);
}

export interface GazObsFeat {
  slot: Float32Array; // 9 * 20 = 180
  glob: Float32Array; // 48
}

function slowZones(card: SlowDownCardDef): { z1: number; z2: number; isDouble: boolean; isTf: boolean } {
  if (card.kind === 'DOUBLE_TROUBLE' && card.zones) {
    return {
      z1: ZONE_TO_IDX[card.zones[0]],
      z2: ZONE_TO_IDX[card.zones[1]],
      isDouble: true,
      isTf: false,
    };
  }
  if (card.kind === 'TIME_FLIES') {
    return { z1: 0, z2: -1, isDouble: false, isTf: true };
  }
  return { z1: ZONE_TO_IDX[card.zone!], z2: -1, isDouble: false, isTf: false };
}

/**
 * Strictly zero-cheating Team observation features (never reads gremlinHand, gremlinDeck, toolDeck, or choreDeck).
 */
export function extractGremlinTeamFeatures(state: GremlinGameState): GazObsFeat {
  const slot = new Float32Array(9 * GAZ_SLOT_DIM);
  const glob = new Float32Array(GAZ_GLOB_DIM);

  const gHelper = HELPER_TO_IDX[state.gremlinHelperId];
  const actHelper = HELPER_TO_IDX[state.activeHelperId];
  const actSl = state.helpers[state.activeHelperId].slotIndex;

  const zcnt = [0, 0, 0, 0];
  const zTc = [0, 0, 0, 0];
  const zEpu = [0, 0, 0, 0];
  const zDelAct = [0, 0, 0, 0];
  const zDelAll = [0, 0, 0, 0];

  for (let sl = 0; sl < 9; sl++) zcnt[ZONE_TO_IDX[state.rooms[sl].card.zone]]++;
  for (const c of state.choreRow) {
    if (c.type === 'ERRAND') zEpu[ZONE_TO_IDX[c.zone]]++;
    else zTc[ZONE_TO_IDX[c.zone]]++;
  }
  let carriedTot = 0;
  for (let h = 0; h < 4; h++) {
    if (h === gHelper) continue;
    const carried = state.helpers[SEAT_ORDER[h]].carriedErrands;
    carriedTot += carried.length;
    for (const c of carried) {
      const ez = ZONE_TO_IDX[c.endZone!];
      zDelAll[ez]++;
      if (h === actHelper) zDelAct[ez]++;
    }
  }

  let blkCnt = 0;
  let clutCnt = 0;
  for (let sl = 0; sl < 9; sl++) {
    const b = sl * GAZ_SLOT_DIM;
    const st =
      state.rooms[sl].state === 'CLEAR' ? 0 : state.rooms[sl].state === 'CLUTTERED' ? 1 : 2;
    if (st === 2) blkCnt++;
    else if (st === 1) clutCnt++;
    const z = ZONE_TO_IDX[state.rooms[sl].card.zone];
    slot[b + st] = 1.0;
    slot[b + 3 + z] = 1.0;
    let anyTeam = false;
    for (let h = 0; h < 4; h++) {
      if (state.helpers[SEAT_ORDER[h]].slotIndex === sl) {
        slot[b + 7 + h] = 1.0;
        if (h !== gHelper) anyTeam = true;
      }
    }
    slot[b + 11] = state.helpers[state.gremlinHelperId].slotIndex === sl ? 1.0 : 0.0;
    slot[b + 12] = actSl === sl ? 1.0 : 0.0;
    slot[b + 13] = anyTeam ? 1.0 : 0.0;
    slot[b + 14] = helperDist(actHelper, actSl, sl) * 0.25;
    slot[b + 15] = zTc[z] * 0.5;
    slot[b + 16] = zEpu[z] * 0.5;
    slot[b + 17] = zDelAct[z] * 0.5;
    slot[b + 18] = zDelAll[z] * 0.5;
    slot[b + 19] = zcnt[z] === 1 ? 1.0 : 0.0;
  }

  const tot = Math.max(1, state.totalMissionsTarget);
  const clen = Math.max(1, state.clockRow.length);
  const blim = 5;
  const clockRem = state.clockRow.filter((c) => !c.flipped).length;

  glob[0] = state.doneChores.length / tot;
  glob[1] = Math.max(0, tot - state.doneChores.length) * 0.1;
  glob[2] = tot * 0.1;
  glob[3] = clockRem / clen;
  glob[4] = clen / 7.0;
  glob[5] = state.clockShields.length / 3.0;
  glob[6] = blkCnt / blim;
  glob[7] = clutCnt / 6.0;
  glob[8] = blim / 5.0;
  glob[9] = state.stepInRound / 6.0;
  glob[10] = state.actionsRemaining * 0.5;
  glob[11] = actHelper === 2 && !state.mommyFreeErrandUsed ? 1.0 : 0.0;
  glob[12] =
    state.phase === 'TEAM_SUBSTEP' && state.pendingSubstep?.kind === 'ICE_COFFEE_PICK' ? 1.0 : 0.0;
  glob[13 + gHelper] = 1.0;
  glob[17 + actHelper] = 1.0;
  for (const t of state.readyTools) glob[21 + TOOL_KIND_TO_IDX[t.kind]] += 1.0 / 3.0;
  glob[24] = state.toolDeck.length * 0.1;
  glob[25] = state.boxedTools.length / 3.0;
  glob[26] = state.gremlinHand.length / 3.0;
  glob[27] = state.gremlinDeck.length / 18.0;
  glob[28] = state.boxedSlowDowns.length;
  for (const card of state.gremlinDiscard) {
    const info = slowZones(card);
    glob[29 + info.z1] += 0.25;
    if (info.isDouble && info.z2 >= 0) glob[29 + info.z2] += 0.25;
  }
  glob[33] = carriedTot / 6.0;
  glob[34] = 3.0 / 3.0; // rhythm = 3 (end3)
  glob[35] = 3.0 / 3.0; // grem_plays = 3
  glob[36] = 1.0; // tool_on_team_chore = true
  glob[37] = 2.0 / 3.0; // start_tools = 2

  return { slot, glob };
}

/**
 * Strictly zero-cheating Gremlin observation features (never reads toolDeck or choreDeck order; g[24] = 0).
 */
export function extractGremlinOwnFeatures(state: GremlinGameState): GazObsFeat {
  const slot = new Float32Array(9 * GAZ_SLOT_DIM);
  const glob = new Float32Array(GAZ_GLOB_DIM);

  const gHelper = HELPER_TO_IDX[state.gremlinHelperId];
  const zcnt = [0, 0, 0, 0];
  const zTc = [0, 0, 0, 0];
  const zEpu = [0, 0, 0, 0];
  const zDelAll = [0, 0, 0, 0];

  for (let sl = 0; sl < 9; sl++) zcnt[ZONE_TO_IDX[state.rooms[sl].card.zone]]++;
  for (const c of state.choreRow) {
    if (c.type === 'ERRAND') zEpu[ZONE_TO_IDX[c.zone]]++;
    else zTc[ZONE_TO_IDX[c.zone]]++;
  }
  let carriedTot = 0;
  for (let h = 0; h < 4; h++) {
    if (h === gHelper) continue;
    const carried = state.helpers[SEAT_ORDER[h]].carriedErrands;
    carriedTot += carried.length;
    for (const c of carried) zDelAll[ZONE_TO_IDX[c.endZone!]]++;
  }

  let blkCnt = 0;
  let clutCnt = 0;
  for (let sl = 0; sl < 9; sl++) {
    const b = sl * GAZ_SLOT_DIM;
    const st =
      state.rooms[sl].state === 'CLEAR' ? 0 : state.rooms[sl].state === 'CLUTTERED' ? 1 : 2;
    if (st === 2) blkCnt++;
    else if (st === 1) clutCnt++;
    const z = ZONE_TO_IDX[state.rooms[sl].card.zone];
    slot[b + st] = 1.0;
    slot[b + 3 + z] = 1.0;
    let anyTeam = false;
    for (let h = 0; h < 4; h++) {
      if (state.helpers[SEAT_ORDER[h]].slotIndex === sl) {
        slot[b + 7 + h] = 1.0;
        if (h !== gHelper) anyTeam = true;
      }
    }
    slot[b + 11] = state.helpers[state.gremlinHelperId].slotIndex === sl ? 1.0 : 0.0;
    slot[b + 12] = 0.0;
    slot[b + 13] = anyTeam ? 1.0 : 0.0;
    slot[b + 14] = 0.0;
    slot[b + 15] = zTc[z] * 0.5;
    slot[b + 16] = zEpu[z] * 0.5;
    slot[b + 17] = zDelAll[z] * 0.5;
    slot[b + 18] = zDelAll[z] * 0.5;
    slot[b + 19] = zcnt[z] === 1 ? 1.0 : 0.0;
  }

  const tot = Math.max(1, state.totalMissionsTarget);
  const clen = Math.max(1, state.clockRow.length);
  const blim = 5;
  const clockRem = state.clockRow.filter((c) => !c.flipped).length;

  glob[0] = state.doneChores.length / tot;
  glob[1] = Math.max(0, tot - state.doneChores.length) * 0.1;
  glob[2] = tot * 0.1;
  glob[3] = clockRem / clen;
  glob[4] = clen / 7.0;
  glob[5] = state.clockShields.length / 3.0;
  glob[6] = blkCnt / blim;
  glob[7] = clutCnt / 6.0;
  glob[8] = blim / 5.0;
  glob[9] = state.stepInRound / 6.0;
  glob[13 + gHelper] = 1.0;
  const rtCounts = [0, 0, 0];
  for (const t of state.readyTools) rtCounts[TOOL_KIND_TO_IDX[t.kind]]++;
  for (let k = 0; k < 3; k++) glob[21 + k] = rtCounts[k] / 3.0;
  glob[24] = 0.0; // hidden from Gremlin
  glob[25] = state.boxedTools.length / 3.0;
  glob[26] = state.gremlinHand.length / 3.0;
  glob[27] = state.gremlinDeck.length / 18.0;
  glob[28] = state.boxedSlowDowns.length;
  for (const card of state.gremlinDiscard) {
    const info = slowZones(card);
    glob[29 + info.z1] += 0.25;
    if (info.isDouble && info.z2 >= 0) glob[29 + info.z2] += 0.25;
  }
  glob[33] = carriedTot / 6.0;
  glob[34] = 3.0 / 3.0;
  glob[35] = 3.0 / 3.0;
  glob[36] = 1.0;
  glob[37] = 2.0 / 3.0;
  for (const card of state.gremlinHand) {
    const info = slowZones(card);
    glob[38 + info.z1] += 0.5;
    if (info.isDouble && info.z2 >= 0) {
      glob[38 + info.z2] += 0.5;
      glob[42] += 0.5;
    }
    if (info.isTf) glob[43] = 1.0;
  }

  return { slot, glob };
}

function fillCardFeat(card: SlowDownCardDef): Float32Array {
  const cf = new Float32Array(GAZ_CFEAT_DIM);
  const info = slowZones(card);
  cf[info.z1] = 1.0;
  if (info.isDouble && info.z2 >= 0) {
    cf[4 + info.z2] = 1.0;
    cf[8] = 1.0;
  }
  if (info.isTf) cf[9] = 1.0;
  return cf;
}

function gazTrunkForward(
  p: Float32Array,
  f: GazObsFeat,
): { se: Float32Array; h2: Float32Array } {
  const se = new Float32Array(9 * GAZ_SHID);
  for (let sl = 0; sl < 9; sl++) {
    const xOff = sl * GAZ_SLOT_DIM;
    const sOff = sl * GAZ_SHID;
    for (let j = 0; j < GAZ_SHID; j++) {
      let a = p[OFF_BS + j];
      const wOff = OFF_WS + j * GAZ_SLOT_DIM;
      for (let i = 0; i < GAZ_SLOT_DIM; i++) a += f.slot[xOff + i] * p[wOff + i];
      se[sOff + j] = a > 0 ? a : 0;
    }
  }
  const ti = new Float32Array(GAZ_TRUNK_IN);
  for (let j = 0; j < GAZ_SHID; j++) {
    let sum = 0;
    let mxv = se[j];
    for (let sl = 0; sl < 9; sl++) {
      const v = se[sl * GAZ_SHID + j];
      sum += v;
      if (v > mxv) mxv = v;
    }
    ti[j] = sum / 9.0;
    ti[GAZ_SHID + j] = mxv;
  }
  ti.set(f.glob, GAZ_POOL_DIM);

  const h1 = new Float32Array(GAZ_HID1);
  for (let j = 0; j < GAZ_HID1; j++) {
    let a = p[OFF_B1 + j];
    const wOff = OFF_W1 + j * GAZ_TRUNK_IN;
    for (let i = 0; i < GAZ_TRUNK_IN; i++) a += ti[i] * p[wOff + i];
    h1[j] = a > 0 ? a : 0;
  }
  const h2 = new Float32Array(GAZ_HID2);
  for (let j = 0; j < GAZ_HID2; j++) {
    let a = p[OFF_B2 + j];
    const wOff = OFF_W2 + j * GAZ_HID1;
    for (let i = 0; i < GAZ_HID1; i++) a += h1[i] * p[wOff + i];
    h2[j] = a > 0 ? a : 0;
  }
  return { se, h2 };
}

export function evalGazValue(params: Float32Array, f: GazObsFeat): number {
  const { h2 } = gazTrunkForward(params, f);
  let z = params[OFF_HEAD + GAZ_HID2];
  for (let i = 0; i < GAZ_HID2; i++) z += h2[i] * params[OFF_HEAD + i];
  const clamped = Math.max(-20, Math.min(20, z));
  return 1.0 / (1.0 + Math.exp(-clamped));
}

export function evalGazTeamPolicyLogits(params: Float32Array, f: GazObsFeat): Float32Array {
  const { se, h2 } = gazTrunkForward(params, f);
  const out = new Float32Array(GAZ_TEAM_ACTS);
  const SIN = GAZ_SHID + GAZ_HID2; // 56
  const offPs1 = OFF_HEAD;
  const offBs1 = offPs1 + SIN * GAZ_T_POL_SHID;
  const offPs2 = offBs1 + GAZ_T_POL_SHID;
  const offBs2 = offPs2 + GAZ_T_POL_SHID * 2;
  const offPg = offBs2 + 2;
  const offBg = offPg + GAZ_HID2 * GAZ_T_GLOB_ACTS;

  const sh = new Float32Array(GAZ_T_POL_SHID);
  for (let sl = 0; sl < 9; sl++) {
    const seOff = sl * GAZ_SHID;
    for (let j = 0; j < GAZ_T_POL_SHID; j++) {
      let a = params[offBs1 + j];
      const p1Row = offPs1 + j * SIN;
      for (let i = 0; i < GAZ_SHID; i++) a += se[seOff + i] * params[p1Row + i];
      for (let i = 0; i < GAZ_HID2; i++) a += h2[i] * params[p1Row + GAZ_SHID + i];
      sh[j] = a > 0 ? a : 0;
    }
    for (let k = 0; k < 2; k++) {
      let l = params[offBs2 + k];
      const p2Row = offPs2 + k * GAZ_T_POL_SHID;
      for (let j = 0; j < GAZ_T_POL_SHID; j++) l += sh[j] * params[p2Row + j];
      out[k * 9 + sl] = l;
    }
  }
  for (let a = 0; a < GAZ_T_GLOB_ACTS; a++) {
    let l = params[offBg + a];
    const pgRow = offPg + a * GAZ_HID2;
    for (let i = 0; i < GAZ_HID2; i++) l += h2[i] * params[pgRow + i];
    out[18 + a] = l;
  }
  return out;
}

export function evalGazGremlinPolicyLogits(
  params: Float32Array,
  f: GazObsFeat,
  hand: SlowDownCardDef[],
  actionCodes: number[],
): Float32Array {
  const out = new Float32Array(actionCodes.length);
  if (actionCodes.length === 0) return out;
  const { se, h2 } = gazTrunkForward(params, f);
  const cfeats = hand.map(fillCardFeat);
  const PIN = GAZ_SHID + GAZ_HID2 + GAZ_CFEAT_DIM; // 66
  const offP1 = OFF_HEAD;
  const offBp1 = offP1 + PIN * GAZ_G_POL_HID;
  const offP2 = offBp1 + GAZ_G_POL_HID;
  const offBp2 = offP2 + GAZ_G_POL_HID;

  for (let k = 0; k < actionCodes.length; k++) {
    const a = actionCodes[k];
    const ci = Math.floor(a / 9);
    const sl = a % 9;
    const seOff = sl * GAZ_SHID;
    const cf = cfeats[ci];
    let l = params[offBp2];
    for (let j = 0; j < GAZ_G_POL_HID; j++) {
      let z = params[offBp1 + j];
      const p1Row = offP1 + j * PIN;
      for (let i = 0; i < GAZ_SHID; i++) z += se[seOff + i] * params[p1Row + i];
      for (let i = 0; i < GAZ_HID2; i++) z += h2[i] * params[p1Row + GAZ_SHID + i];
      for (let i = 0; i < GAZ_CFEAT_DIM; i++) z += cf[i] * params[p1Row + GAZ_SHID + GAZ_HID2 + i];
      if (z > 0) l += z * params[offP2 + j];
    }
    out[k] = l;
  }
  return out;
}

interface GremlinTeamActionMapping {
  code: number; // 0..72
  label: string;
  apply: (s: GremlinGameState) => GremlinGameState;
}

function getGremlinTeamActionMappings(state: GremlinGameState): GremlinTeamActionMapping[] {
  const out: GremlinTeamActionMapping[] = [];
  const seen = new Set<number>();
  const add = (code: number, label: string, apply: (s: GremlinGameState) => GremlinGameState) => {
    if (seen.has(code)) return;
    seen.add(code);
    out.push({ code, label, apply });
  };

  if (state.phase === 'TEAM_SUBSTEP' && state.pendingSubstep) {
    const sub = state.pendingSubstep;
    if (sub.kind === 'ICE_COFFEE_PICK') {
      for (const sl of sub.eligibleSlots) {
        if (sub.selectedSlots.includes(sl)) continue;
        add(9 + sl, `Ice Coffee → ${state.rooms[sl].card.name}`, (s) => {
          const s1 = applyGremlinTeamSubstep(s, { type: 'TOGGLE_ICE_COFFEE_SLOT', slotIndex: sl });
          if (
            s1.phase === 'TEAM_SUBSTEP' &&
            s1.pendingSubstep?.kind === 'ICE_COFFEE_PICK' &&
            s1.pendingSubstep.selectedSlots.length >= 2
          ) {
            return applyGremlinTeamSubstep(s1, { type: 'CONFIRM_ICE_COFFEE' });
          }
          return s1;
        });
      }
      if (sub.selectedSlots.length > 0) {
        add(18, 'Confirm Ice Coffee', (s) =>
          applyGremlinTeamSubstep(s, { type: 'CONFIRM_ICE_COFFEE' }),
        );
      }
    } else if (sub.kind === 'SNACK_SUMMONS_PICK') {
      for (const hid of sub.eligibleHelpers) {
        add(26 + HELPER_TO_IDX[hid], `Summon ${HELPER_DEFS[hid].name}`, (s) =>
          applyGremlinTeamSubstep(s, { type: 'PICK_SNACK_HELPER', helperId: hid }),
        );
      }
    }
    return out;
  }

  if (state.phase !== 'TEAM_TURN') return out;

  // Prevent infinite Free Handoff ping-pong loops: each errand may be handed off at most once per helper's turn
  const handedOffTitlesThisTurn = new Set<string>();
  let handoffsThisTurn = 0;
  for (let i = state.log.length - 1; i >= 0; i--) {
    const entry = state.log[i];
    if (
      entry.round !== state.round ||
      entry.turn !== state.totalTurns ||
      entry.helperId !== state.activeHelperId
    ) {
      break;
    }
    if (entry.message.startsWith('Free Handoff:')) {
      handoffsThisTurn++;
      const m = entry.message.match(/"([^"]+)"/);
      if (m) handedOffTitlesThisTurn.add(m[1]);
    }
  }

  for (const m of getGremlinTeamLegalMoves(state)) {
    const roomName = state.rooms[m.targetSlot].card.name;
    const moveLabel =
      m.kind === 'TURBO_CRAWL'
        ? `Turbo Crawl to ${roomName} (1 Action)`
        : `Walk to ${roomName} (1 Action)`;
    add(m.targetSlot, moveLabel, (s) => applyGremlinTeamMove(s, m.targetSlot));
  }
  const { legal } = getGremlinTeamActions(state);
  for (const cand of legal) {
    if (cand.type === 'TIDY_CLUTTERED' || cand.type === 'TIDY_BLOCKED') {
      add(19, cand.label, (s) => applyGremlinTeamAction(s, cand.id));
    } else if (cand.type === 'TEAM_CHORE') {
      add(20, cand.label, (s) => applyGremlinTeamAction(s, cand.id));
    } else if (cand.type === 'PICK_UP_ERRAND') {
      const ch = state.choreRow.find((c) => c.id === cand.choreId);
      if (ch?.endZone) {
        add(21 + ZONE_TO_IDX[ch.endZone], cand.label, (s) => applyGremlinTeamAction(s, cand.id));
      }
    } else if (cand.type === 'DELIVER_ERRAND') {
      add(25, cand.label, (s) => applyGremlinTeamAction(s, cand.id));
    } else if (cand.type === 'USE_ICE_COFFEE') {
      const eligible = state.rooms.filter((r) => r.state === 'CLUTTERED').map((r) => r.slotIndex);
      for (const sl of eligible) {
        add(9 + sl, `Ice Coffee → ${state.rooms[sl].card.name}`, (s) => {
          const s1 = applyGremlinTeamAction(s, cand.id);
          const s2 = applyGremlinTeamSubstep(s1, { type: 'TOGGLE_ICE_COFFEE_SLOT', slotIndex: sl });
          if (eligible.length === 1) return applyGremlinTeamSubstep(s2, { type: 'CONFIRM_ICE_COFFEE' });
          return s2;
        });
      }
    } else if (cand.type === 'USE_SNACK_SUMMONS') {
      const slot = state.helpers[state.activeHelperId].slotIndex;
      for (const hid of state.teamOrder) {
        if (hid === state.activeHelperId || state.helpers[hid].slotIndex === slot) continue;
        add(26 + HELPER_TO_IDX[hid], `Summon ${HELPER_DEFS[hid].name}`, (s) => {
          const s1 = applyGremlinTeamAction(s, cand.id);
          return applyGremlinTeamSubstep(s1, { type: 'PICK_SNACK_HELPER', helperId: hid });
        });
      }
    } else if (cand.type === 'USE_EARLY_PREP') {
      add(30, cand.label, (s) => applyGremlinTeamAction(s, cand.id));
    } else if (cand.type === 'GIVE_ERRAND' && cand.targetHelperId && cand.choreId) {
      const ch = state.helpers[state.activeHelperId].carriedErrands.find((c) => c.id === cand.choreId);
      if (ch?.endZone && handoffsThisTurn < 2 && !handedOffTitlesThisTurn.has(ch.title)) {
        const code = 41 + HELPER_TO_IDX[cand.targetHelperId] * 4 + ZONE_TO_IDX[ch.endZone];
        add(code, cand.label, (s) => applyGremlinTeamAction(s, cand.id));
      }
    } else if (cand.type === 'TAKE_ERRAND' && cand.targetHelperId && cand.choreId) {
      const ch = state.helpers[cand.targetHelperId].carriedErrands.find((c) => c.id === cand.choreId);
      if (ch?.endZone && handoffsThisTurn < 2 && !handedOffTitlesThisTurn.has(ch.title)) {
        const code = 57 + HELPER_TO_IDX[cand.targetHelperId] * 4 + ZONE_TO_IDX[ch.endZone];
        add(code, cand.label, (s) => applyGremlinTeamAction(s, cand.id));
      }
    }
  }
  add(31, 'End Turn', (s) => applyGremlinTeamEndTurn(s));
  return out;
}

function determinizeForTeam(state: GremlinGameState, rng: () => number): GremlinGameState {
  const unseenMissions = shuffleWithRng([...state.choreDeck, ...state.boxedChores], rng);
  const unseenSlows = shuffleWithRng([...state.gremlinHand, ...state.gremlinDeck], rng);
  const toolDeck = shuffleWithRng([...state.toolDeck], rng);
  return {
    ...state,
    controlMode: 'TEAM_VS_AI',
    seed: Math.floor(rng() * 1_000_000) + 1,
    choreDeck: unseenMissions.slice(0, state.choreDeck.length),
    boxedChores: unseenMissions.slice(state.choreDeck.length),
    gremlinHand: unseenSlows.slice(0, state.gremlinHand.length),
    gremlinDeck: unseenSlows.slice(state.gremlinHand.length),
    toolDeck,
  };
}

function determinizeForGremlin(state: GremlinGameState, rng: () => number): GremlinGameState {
  const unseenMissions = shuffleWithRng([...state.choreDeck, ...state.boxedChores], rng);
  const gremlinDeck = shuffleWithRng([...state.gremlinDeck], rng);
  const toolDeck = shuffleWithRng([...state.toolDeck], rng);
  return {
    ...state,
    controlMode: 'GREMLIN_VS_AI',
    seed: Math.floor(rng() * 1_000_000) + 1,
    choreDeck: unseenMissions.slice(0, state.choreDeck.length),
    boxedChores: unseenMissions.slice(state.choreDeck.length),
    gremlinDeck,
    toolDeck,
  };
}

function stepRolloutGaz(cur: GremlinGameState, weights: GremlinWeights): GremlinGameState {
  if (cur.phase === 'TEAM_TURN' || cur.phase === 'TEAM_SUBSTEP') {
    const acts = getGremlinTeamActionMappings(cur);
    if (acts.length === 0) return cur;
    const logits = evalGazTeamPolicyLogits(weights.teamP, extractGremlinTeamFeatures(cur));
    let best = acts[0];
    let bestL = -1e30;
    for (const a of acts) {
      if (logits[a.code] > bestL) {
        bestL = logits[a.code];
        best = a;
      }
    }
    return best.apply(cur);
  }
  if (cur.phase === 'GREMLIN_TURN') {
    const plays = getGremlinLegalPlays(cur);
    if (plays.length === 0) return cur;
    const codes = plays.map((p) => p.actionCode);
    const logits = evalGazGremlinPolicyLogits(
      weights.gremP,
      extractGremlinOwnFeatures(cur),
      cur.gremlinHand,
      codes,
    );
    let bestIdx = 0;
    for (let i = 1; i < logits.length; i++) {
      if (logits[i] > logits[bestIdx]) bestIdx = i;
    }
    return applyGremlinPlay(cur, plays[bestIdx].cardIndex, plays[bestIdx].targetSlot);
  }
  return cur;
}

export interface GremlinTeamSearchResult {
  actionCode: number;
  label: string;
  teamWinProb: number;
  simulations: number;
}

export function searchGremlinTeamBestAction(
  state: GremlinGameState,
  weights: GremlinWeights,
  simulations = 100,
  seed = 54321,
): GremlinTeamSearchResult {
  const rng = mulberry32(seed);
  const acts = getGremlinTeamActionMappings(state);
  if (acts.length === 0) {
    return { actionCode: 31, label: 'End Turn', teamWinProb: 0.5, simulations: 0 };
  }
  const rootFeat = extractGremlinTeamFeatures(state);
  const rootVal = evalGazValue(weights.teamV, rootFeat);
  const rootLogits = evalGazTeamPolicyLogits(weights.teamP, rootFeat);

  let maxL = -1e30;
  for (const a of acts) if (rootLogits[a.code] > maxL) maxL = rootLogits[a.code];
  let sumE = 0;
  const edges = acts.map((a) => {
    const e = Math.exp(Math.max(-30, rootLogits[a.code] - maxL));
    sumE += e;
    return { code: a.code, label: a.label, prior: e, visits: 0, valueSum: 0 };
  });
  for (const e of edges) e.prior /= sumE || 1;

  for (let sim = 0; sim < simulations; sim++) {
    const sqrtN = Math.sqrt(sim + 1);
    let bestE = edges[0];
    let bestS = -1e30;
    for (const e of edges) {
      const q = e.visits > 0 ? e.valueSum / e.visits : rootVal;
      const u = 1.4 * e.prior * (sqrtN / (1 + e.visits));
      if (q + u > bestS) {
        bestS = q + u;
        bestE = e;
      }
    }
    let cur = determinizeForTeam(state, rng);
    const m = getGremlinTeamActionMappings(cur).find((x) => x.code === bestE.code);
    if (!m) {
      bestE.visits++;
      bestE.valueSum += rootVal;
      continue;
    }
    cur = m.apply(cur);
    for (let d = 0; d < 8; d++) {
      if (cur.phase === 'TEAM_WIN' || cur.phase === 'GREMLIN_WIN') break;
      cur = stepRolloutGaz(cur, weights);
    }
    let v: number;
    if (cur.phase === 'TEAM_WIN') v = 1.0;
    else if (cur.phase === 'GREMLIN_WIN') v = 0.0;
    else if (cur.phase === 'GREMLIN_TURN') v = 1.0 - evalGazValue(weights.gremV, extractGremlinOwnFeatures(cur));
    else v = evalGazValue(weights.teamV, extractGremlinTeamFeatures(cur));

    bestE.visits++;
    bestE.valueSum += v;
  }

  edges.sort((a, b) => b.visits - a.visits || b.valueSum / (b.visits || 1) - a.valueSum / (a.visits || 1));
  return {
    actionCode: edges[0].code,
    label: edges[0].label,
    teamWinProb: edges[0].visits > 0 ? edges[0].valueSum / edges[0].visits : rootVal,
    simulations,
  };
}

export interface GremlinPlaySearchResult {
  cardIndex: number;
  targetSlot: number;
  actionCode: number;
  gremlinWinProb: number;
  simulations: number;
}

export function searchGremlinBestPlay(
  state: GremlinGameState,
  weights: GremlinWeights,
  simulations = 100,
  seed = 98765,
): GremlinPlaySearchResult {
  const rng = mulberry32(seed);
  const plays = getGremlinLegalPlays(state);
  if (plays.length === 0) {
    return { cardIndex: 0, targetSlot: 0, actionCode: 0, gremlinWinProb: 0.5, simulations: 0 };
  }
  const rootFeat = extractGremlinOwnFeatures(state);
  const rootVal = evalGazValue(weights.gremV, rootFeat);
  const codes = plays.map((p) => p.actionCode);
  const rootLogits = evalGazGremlinPolicyLogits(weights.gremP, rootFeat, state.gremlinHand, codes);

  let maxL = -1e30;
  for (let i = 0; i < rootLogits.length; i++) if (rootLogits[i] > maxL) maxL = rootLogits[i];
  let sumE = 0;
  const edges = plays.map((p, i) => {
    const e = Math.exp(Math.max(-30, rootLogits[i] - maxL));
    sumE += e;
    return { play: p, prior: e, visits: 0, valueSum: 0 };
  });
  for (const e of edges) e.prior /= sumE || 1;

  for (let sim = 0; sim < simulations; sim++) {
    const sqrtN = Math.sqrt(sim + 1);
    let bestE = edges[0];
    let bestS = -1e30;
    for (const e of edges) {
      const q = e.visits > 0 ? e.valueSum / e.visits : rootVal;
      const u = 1.4 * e.prior * (sqrtN / (1 + e.visits));
      if (q + u > bestS) {
        bestS = q + u;
        bestE = e;
      }
    }
    let cur = determinizeForGremlin(state, rng);
    cur = applyGremlinPlay(cur, bestE.play.cardIndex, bestE.play.targetSlot);
    for (let d = 0; d < 8; d++) {
      if (cur.phase === 'TEAM_WIN' || cur.phase === 'GREMLIN_WIN') break;
      cur = stepRolloutGaz(cur, weights);
    }
    let v: number;
    if (cur.phase === 'GREMLIN_WIN') v = 1.0;
    else if (cur.phase === 'TEAM_WIN') v = 0.0;
    else if (cur.phase === 'GREMLIN_TURN') v = evalGazValue(weights.gremV, extractGremlinOwnFeatures(cur));
    else v = 1.0 - evalGazValue(weights.teamV, extractGremlinTeamFeatures(cur));

    bestE.visits++;
    bestE.valueSum += v;
  }

  edges.sort((a, b) => b.visits - a.visits || b.valueSum / (b.visits || 1) - a.valueSum / (a.visits || 1));
  return {
    cardIndex: edges[0].play.cardIndex,
    targetSlot: edges[0].play.targetSlot,
    actionCode: edges[0].play.actionCode,
    gremlinWinProb: edges[0].visits > 0 ? edges[0].valueSum / edges[0].visits : rootVal,
    simulations,
  };
}

export function applyGremlinTeamActionCode(state: GremlinGameState, code: number): GremlinGameState {
  const m = getGremlinTeamActionMappings(state).find((x) => x.code === code);
  return m ? m.apply(state) : applyGremlinTeamEndTurn(state);
}
