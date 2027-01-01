import { CHORE_DECK, HELPER_DEFS, SEAT_ORDER, SLOW_DOWN_DECK } from '../data/cards';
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
  gremlinRhythmIndex,
  remGremPlaysFrom,
  remTeamHelpersAfter,
  stepsPerRoundFor,
} from '../engine/gremlin';
import { mulberry32, shuffleWithRng } from '../engine/helpers';
import { HelperId, SlowDownCardDef, ZoneId } from '../engine/types';

export interface GremlinWeightsJson {
  format: string;
  dims?: Record<string, number>;
  team_scales: number[];
  team_biases: number[];
  team_q_b64: string;
  grem_scales: number[];
  grem_biases: number[];
  grem_q_b64: string;
}

export interface GremlinWeights {
  team: Float32Array;
  grem: Float32Array;
}

// GAZ2_ALL4_MODE dimensions: 36 slot features, 112 global features, 63 global Team policy slots (55 active)
export const GAZ_SLOT_DIM = 36;
export const GAZ_GLOB_DIM = 112;
export const GAZ_CFEAT_DIM = 16;
export const GAZ2_D = 80;
export const GAZ2_BLOCKS = 3;
export const GAZ2_TRUNK_IN = GAZ2_D * 4; // 320
export const GAZ2_TRUNK_HID = 128;
export const GAZ2_VAL_OUT = 4;
export const GAZ_TEAM_ACTS = 73;
export const GAZ_T_ACTIVE_GLOB_ACTS = 55;
export const GAZ_T_GLOB_ACTS = 63; // 55 active + 8 spare
export const GAZ2_T_SLOT_IN = GAZ2_D + GAZ2_TRUNK_HID; // 208
export const GAZ_T_POL_SHID = 48;
export const GAZ2_G_POL_IN = GAZ2_D + GAZ2_TRUNK_HID + GAZ_CFEAT_DIM; // 224
export const GAZ_G_POL_HID = 48;
const GAZ2_RMS_EPS = 1e-5;

// Shared trunk layout
const BLK_W1_SZ = GAZ2_D * (3 * GAZ2_D);
const BLK_WG_SZ = GAZ2_D * GAZ2_D;
const BLK_B1_SZ = GAZ2_D;
const BLK_W2_SZ = GAZ2_D * GAZ2_D;
const BLK_B2_SZ = GAZ2_D;
const BLK_GS_SZ = GAZ2_D;
const BLK_WGU_SZ = GAZ2_D * (3 * GAZ2_D);
const BLK_BGU_SZ = GAZ2_D;
const BLK_GG_SZ = GAZ2_D;

const BLK_OFF_W1 = 0;
const BLK_OFF_WG = BLK_OFF_W1 + BLK_W1_SZ;
const BLK_OFF_B1 = BLK_OFF_WG + BLK_WG_SZ;
const BLK_OFF_W2 = BLK_OFF_B1 + BLK_B1_SZ;
const BLK_OFF_B2 = BLK_OFF_W2 + BLK_W2_SZ;
const BLK_OFF_GS = BLK_OFF_B2 + BLK_B2_SZ;
const BLK_OFF_WGU = BLK_OFF_GS + BLK_GS_SZ;
const BLK_OFF_BGU = BLK_OFF_WGU + BLK_WGU_SZ;
const BLK_OFF_GG = BLK_OFF_BGU + BLK_BGU_SZ;
const BLOCK_SZ = BLK_OFF_GG + BLK_GG_SZ;

const OFF_W_SLOT = 0;
const OFF_B_SLOT = OFF_W_SLOT + GAZ2_D * GAZ_SLOT_DIM;
const OFF_W_GLOB = OFF_B_SLOT + GAZ2_D;
const OFF_B_GLOB = OFF_W_GLOB + GAZ2_D * GAZ_GLOB_DIM;
const OFF_BLOCKS = OFF_B_GLOB + GAZ2_D;
const OFF_W_TRUNK = OFF_BLOCKS + GAZ2_BLOCKS * BLOCK_SZ;
const OFF_B_TRUNK = OFF_W_TRUNK + GAZ2_TRUNK_HID * GAZ2_TRUNK_IN;
const OFF_W_VAL = OFF_B_TRUNK + GAZ2_TRUNK_HID;
const OFF_B_VAL = OFF_W_VAL + GAZ2_VAL_OUT * GAZ2_TRUNK_HID;
const OFF_POL_HEAD = OFF_B_VAL + GAZ2_VAL_OUT;

// Team policy head offsets (226,661 total params)
const OFF_T_PS1 = OFF_POL_HEAD;
const OFF_T_BS1 = OFF_T_PS1 + GAZ_T_POL_SHID * GAZ2_T_SLOT_IN;
const OFF_T_PS2 = OFF_T_BS1 + GAZ_T_POL_SHID;
const OFF_T_BS2 = OFF_T_PS2 + 2 * GAZ_T_POL_SHID;
const OFF_T_PG = OFF_T_BS2 + 2;
const OFF_T_BG = OFF_T_PG + GAZ_T_GLOB_ACTS * GAZ2_TRUNK_HID;
export const GAZ2_TEAM_PARAM_COUNT = OFF_T_BG + GAZ_T_GLOB_ACTS;

// Gremlin policy head offsets (219,253 total params)
const OFF_G_P1 = OFF_POL_HEAD;
const OFF_G_BP1 = OFF_G_P1 + GAZ_G_POL_HID * GAZ2_G_POL_IN;
const OFF_G_P2 = OFF_G_BP1 + GAZ_G_POL_HID;
const OFF_G_BP2 = OFF_G_P2 + GAZ_G_POL_HID;
export const GAZ2_GREM_PARAM_COUNT = OFF_G_BP2 + 1;

const ORTHO_NEIGHBORS: readonly (readonly number[])[] = [
  [1, 3],
  [0, 2, 4],
  [1, 5],
  [0, 4, 6],
  [1, 3, 5, 7],
  [2, 4, 8],
  [3, 7],
  [4, 6, 8],
  [5, 7],
];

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

const CHORE_ID_TO_IDX: Record<string, number> = Object.fromEntries(
  CHORE_DECK.map((c, idx) => [c.id, idx]),
);

const SLOW_ID_TO_IDX: Record<string, number> = Object.fromEntries(
  SLOW_DOWN_DECK.map((c, idx) => [c.id, idx]),
);

const TIME_FLIES_SLOW_IDX = SLOW_DOWN_DECK.findIndex((c) => c.kind === 'TIME_FLIES');

function decodeBase64ToUint8(b64: string): Uint8Array {
  const bin = atob(b64);
  const out = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
  return out;
}

function appendTrunkMats(m: Array<{ off: number; rows: number; cols: number }>): void {
  m.push({ off: OFF_W_SLOT, rows: GAZ2_D, cols: GAZ_SLOT_DIM });
  m.push({ off: OFF_W_GLOB, rows: GAZ2_D, cols: GAZ_GLOB_DIM });
  for (let b = 0; b < GAZ2_BLOCKS; b++) {
    const bo = OFF_BLOCKS + b * BLOCK_SZ;
    m.push({ off: bo + BLK_OFF_W1, rows: GAZ2_D, cols: 3 * GAZ2_D });
    m.push({ off: bo + BLK_OFF_WG, rows: GAZ2_D, cols: GAZ2_D });
    m.push({ off: bo + BLK_OFF_W2, rows: GAZ2_D, cols: GAZ2_D });
    m.push({ off: bo + BLK_OFF_WGU, rows: GAZ2_D, cols: 3 * GAZ2_D });
  }
  m.push({ off: OFF_W_TRUNK, rows: GAZ2_TRUNK_HID, cols: GAZ2_TRUNK_IN });
  m.push({ off: OFF_W_VAL, rows: GAZ2_VAL_OUT, cols: GAZ2_TRUNK_HID });
}

function dequantizeNet(
  paramCount: number,
  mats: Array<{ off: number; rows: number; cols: number }>,
  scales: number[],
  biases: number[],
  qB64: string,
): Float32Array {
  const params = new Float32Array(paramCount);
  const isMat = new Uint8Array(paramCount);
  const qbytes = decodeBase64ToUint8(qB64);
  let si = 0;
  let qi = 0;
  for (const m of mats) {
    for (let r = 0; r < m.rows; r++) {
      const sc = scales[si++];
      const rowOff = m.off + r * m.cols;
      for (let c = 0; c < m.cols; c++) {
        const b = qbytes[qi++];
        const q = b >= 128 ? b - 256 : b;
        params[rowOff + c] = q * sc;
        isMat[rowOff + c] = 1;
      }
    }
  }
  let bi = 0;
  for (let i = 0; i < paramCount; i++) {
    if (!isMat[i]) params[i] = biases[bi++];
  }
  return params;
}

export function parseGremlinWeights(json: GremlinWeightsJson): GremlinWeights {
  if (json.format !== 'GAZ2_INT8') {
    throw new Error(`Expected GAZ2_INT8 weights, got ${json.format}`);
  }
  if (
    json.dims &&
    (json.dims.slot !== GAZ_SLOT_DIM ||
      json.dims.glob !== GAZ_GLOB_DIM ||
      json.dims.t_glob_acts !== GAZ_T_GLOB_ACTS)
  ) {
    throw new Error(
      `Unexpected GAZ2 dims: got slot=${json.dims.slot} glob=${json.dims.glob} t_glob_acts=${json.dims.t_glob_acts}`,
    );
  }
  const teamMats: Array<{ off: number; rows: number; cols: number }> = [];
  appendTrunkMats(teamMats);
  teamMats.push({ off: OFF_T_PS1, rows: GAZ_T_POL_SHID, cols: GAZ2_T_SLOT_IN });
  teamMats.push({ off: OFF_T_PS2, rows: 2, cols: GAZ_T_POL_SHID });
  teamMats.push({ off: OFF_T_PG, rows: GAZ_T_GLOB_ACTS, cols: GAZ2_TRUNK_HID });

  const gremMats: Array<{ off: number; rows: number; cols: number }> = [];
  appendTrunkMats(gremMats);
  gremMats.push({ off: OFF_G_P1, rows: GAZ_G_POL_HID, cols: GAZ2_G_POL_IN });
  gremMats.push({ off: OFF_G_P2, rows: 1, cols: GAZ_G_POL_HID });

  return {
    team: dequantizeNet(
      GAZ2_TEAM_PARAM_COUNT,
      teamMats,
      json.team_scales,
      json.team_biases,
      json.team_q_b64,
    ),
    grem: dequantizeNet(
      GAZ2_GREM_PARAM_COUNT,
      gremMats,
      json.grem_scales,
      json.grem_biases,
      json.grem_q_b64,
    ),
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
  slot: Float32Array; // 9 * 36 = 324
  glob: Float32Array; // 112
  roomZones: Uint8Array; // 9
  activeSlot: number; // 0..8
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
 * Strictly zero-cheating Team observation features matching sim_cpp/src/gremlin_az.cpp (GAZ2_ALL4_MODE 36x112).
 * Never reads gremlinHand, gremlinDeck, toolDeck, or choreDeck.
 */
export function extractGremlinTeamFeatures(state: GremlinGameState): GazObsFeat {
  const slot = new Float32Array(9 * GAZ_SLOT_DIM);
  const glob = new Float32Array(GAZ_GLOB_DIM);
  const roomZones = new Uint8Array(9);

  const actHelper = HELPER_TO_IDX[state.activeHelperId];
  const actSl = state.helpers[state.activeHelperId].slotIndex;

  const zcnt = [0, 0, 0, 0];
  const zClr = [0, 0, 0, 0];
  const zClut = [0, 0, 0, 0];
  const zBlk = [0, 0, 0, 0];
  const fcZ = [-1, -1, -1, -1];
  const fclrZ = [-1, -1, -1, -1];
  const roomStates = [0, 0, 0, 0, 0, 0, 0, 0, 0];

  for (let sl = 0; sl < 9; sl++) {
    const z = ZONE_TO_IDX[state.rooms[sl].card.zone];
    roomZones[sl] = z;
    zcnt[z]++;
    const st =
      state.rooms[sl].state === 'CLEAR' ? 0 : state.rooms[sl].state === 'CLUTTERED' ? 1 : 2;
    roomStates[sl] = st;
    if (st === 0) {
      zClr[z]++;
      if (fclrZ[z] < 0) fclrZ[z] = sl;
    } else if (st === 1) {
      zClut[z]++;
      if (fcZ[z] < 0) fcZ[z] = sl;
    } else {
      zBlk[z]++;
    }
  }

  const zTc = [0, 0, 0, 0];
  const zEpu = [0, 0, 0, 0];
  const zDelAct = [0, 0, 0, 0];
  const zDelAll = [0, 0, 0, 0];
  const carriedEz = [
    [0, 0, 0, 0],
    [0, 0, 0, 0],
    [0, 0, 0, 0],
    [0, 0, 0, 0],
  ];

  let seenMissionMask = 0;
  for (const c of state.choreRow) {
    const idx = CHORE_ID_TO_IDX[c.id];
    if (idx !== undefined) seenMissionMask |= 1 << idx;
    if (c.type === 'ERRAND') zEpu[ZONE_TO_IDX[c.zone]]++;
    else zTc[ZONE_TO_IDX[c.zone]]++;
  }
  for (const c of state.doneChores) {
    const idx = CHORE_ID_TO_IDX[c.id];
    if (idx !== undefined) seenMissionMask |= 1 << idx;
  }

  let carriedTot = 0;
  for (let h = 0; h < 4; h++) {
    const carried = state.helpers[SEAT_ORDER[h]].carriedErrands;
    carriedTot += carried.length;
    for (const c of carried) {
      const idx = CHORE_ID_TO_IDX[c.id];
      if (idx !== undefined) seenMissionMask |= 1 << idx;
      const ez = ZONE_TO_IDX[c.endZone!];
      carriedEz[h][ez]++;
      zDelAll[ez]++;
      if (h === actHelper) zDelAct[ez]++;
    }
  }

  let blkCnt = 0;
  let clutCnt = 0;
  let clutUnguarded = 0;
  for (let sl = 0; sl < 9; sl++) {
    const b = sl * GAZ_SLOT_DIM;
    const st = roomStates[sl];
    if (st === 2) blkCnt++;
    else if (st === 1) clutCnt++;
    const z = roomZones[sl];
    slot[b + st] = 1.0;
    slot[b + 3 + z] = 1.0;
    let teamHere = 0;
    for (let h = 0; h < 4; h++) {
      if (state.helpers[SEAT_ORDER[h]].slotIndex === sl) {
        slot[b + 7 + h] = 1.0;
        teamHere++;
      }
    }
    slot[b + 11] = state.gremlinPos === sl ? 1.0 : 0.0;
    slot[b + 12] = actSl === sl ? 1.0 : 0.0;
    slot[b + 13] = teamHere > 0 ? 1.0 : 0.0;
    slot[b + 14] = helperDist(actHelper, actSl, sl) * 0.25;
    slot[b + 15] = zTc[z] * 0.5;
    slot[b + 16] = zEpu[z] * 0.5;
    slot[b + 17] = zDelAct[z] * 0.5;
    slot[b + 18] = zDelAll[z] * 0.5;
    slot[b + 19] = zcnt[z] === 1 ? 1.0 : 0.0;
    slot[b + 20] = sl === 4 ? 1.0 : 0.0;
    slot[b + 21] = sl === 0 || sl === 2 || sl === 6 || sl === 8 ? 1.0 : 0.0;
    slot[b + 22] = ORTHO_NEIGHBORS[sl].length * 0.25;
    const abbaG = state.helpers.ABBA.slotIndex === sl && st === 1;
    const willB = st === 1 && !abbaG;
    if (willB) clutUnguarded++;
    const naelB = state.helpers.NAEL.slotIndex === sl && st === 1 && teamHere >= 2;
    slot[b + 23] = abbaG ? 1.0 : 0.0;
    slot[b + 24] = willB ? 1.0 : 0.0;
    slot[b + 25] = naelB ? 1.0 : 0.0;
    slot[b + 26] = fcZ[z] === sl ? 1.0 : 0.0;
    slot[b + 27] = fclrZ[z] === sl ? 1.0 : 0.0;
    let minTd = 4;
    for (let h = 0; h < 4; h++) {
      const d = helperDist(h, state.helpers[SEAT_ORDER[h]].slotIndex, sl);
      if (d < minTd) minTd = d;
    }
    slot[b + 28] = minTd * 0.25;
    slot[b + 29] = zBlk[z] * 0.333333;
    slot[b + 30] = zClut[z] * 0.333333;
    slot[b + 31] = zClr[z] * 0.333333;
    // slots 32..35 remain 0.0 matching C++
  }

  const tot = Math.max(1, state.totalMissionsTarget);
  const clen = Math.max(1, state.clockRow.length);
  const blim = Math.max(1, state.balaganLimit);
  const spr = Math.max(1, stepsPerRoundFor(state.rhythm, state.gremPlays, state.r1GremSkip, state.round));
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
  glob[9] = state.stepInRound / spr;
  glob[10] = state.actionsRemaining * 0.5;
  glob[11] = actHelper === 2 && !state.mommyFreeErrandUsed ? 1.0 : 0.0;
  glob[12] =
    state.phase === 'TEAM_SUBSTEP' && state.pendingSubstep?.kind === 'ICE_COFFEE_PICK' ? 1.0 : 0.0;
  // g[13..16] = 0 for BALAGAN_GREMLIN (gremlin_helper == 4)
  glob[17 + actHelper] = 1.0;
  for (const t of state.readyTools) glob[21 + TOOL_KIND_TO_IDX[t.kind]] += 1.0 / 3.0;
  glob[24] = state.toolDeck.length * 0.1;
  glob[25] = state.boxedTools.length / 3.0;
  glob[26] = state.gremlinHand.length / 3.0;
  glob[27] = state.gremlinDeck.length / 18.0;
  glob[28] = state.boxedSlowDowns.length;

  let discMask = 0;
  for (const card of state.gremlinDiscard) {
    const si = SLOW_ID_TO_IDX[card.id];
    if (si !== undefined) discMask |= 1 << si;
    const info = slowZones(card);
    glob[29 + info.z1] += 0.25;
    if (info.isDouble && info.z2 >= 0) glob[29 + info.z2] += 0.25;
  }
  if (state.boxedSlowDowns.length > 0 && TIME_FLIES_SLOW_IDX >= 0) {
    discMask |= 1 << TIME_FLIES_SLOW_IDX;
  }
  glob[33] = carriedTot / 6.0;
  glob[34] = 0.0; // rhythm >= 4 && rhythm < 8
  glob[35] = state.gremPlays / 3.0;
  glob[36] = 1.0; // tool_on_team_chore = true
  glob[37] = 2.0 / 3.0; // start_tools = 2

  // 38..49: Exact Zero-Cheating Gremlin Unseen Slow-Down Card Counting
  const unseenSz = [0, 0, 0, 0];
  const unseenHits = [0, 0, 0, 0];
  let unseenTot = 0;
  let unseenDt0 = 0;
  let unseenDt1 = 0;
  let unseenTf = 0;
  for (let si = 0; si < SLOW_DOWN_DECK.length; si++) {
    if ((discMask & (1 << si)) !== 0) continue;
    unseenTot++;
    const info = slowZones(SLOW_DOWN_DECK[si]);
    if (info.isTf) {
      unseenHits[0]++;
      unseenTf = 1;
    } else if (info.isDouble) {
      unseenHits[info.z1]++;
      unseenHits[info.z2]++;
      if (info.z1 === 0) unseenDt0 = 1;
      else unseenDt1 = 1;
    } else {
      unseenSz[info.z1]++;
      unseenHits[info.z1]++;
    }
  }
  for (let z = 0; z < 4; z++) glob[38 + z] = unseenSz[z] * 0.25;
  glob[42] = unseenDt0;
  glob[43] = unseenDt1;
  glob[44] = unseenTf;
  const hScale = unseenTot > 0 ? state.gremlinHand.length / unseenTot : 0;
  for (let z = 0; z < 4; z++) glob[45 + z] = Math.min(1.0, unseenHits[z] * hScale);
  glob[49] = unseenTot / 18.0;

  // 50..57: Exact Unseen Mission Deck Zone Demand (all_team_chores = false)
  const uTc = [0, 0, 0, 0];
  const uErr = [0, 0, 0, 0];
  let uM = 0;
  for (let c = 0; c < CHORE_DECK.length; c++) {
    if ((seenMissionMask & (1 << c)) !== 0) continue;
    uM++;
    const card = CHORE_DECK[c];
    const sz = ZONE_TO_IDX[card.zone];
    if (card.type === 'ERRAND') uErr[sz]++;
    else uTc[sz]++;
  }
  const ms = uM > 0 ? (state.choreDeck.length / uM) * 0.25 : 0;
  for (let z = 0; z < 4; z++) glob[50 + z] = uTc[z] * ms;
  for (let z = 0; z < 4; z++) glob[54 + z] = uErr[z] * ms;

  // 58..73: Per-Helper Carried Destination Counts (4x4)
  for (let h = 0; h < 4; h++) {
    for (let ez = 0; ez < 4; ez++) glob[58 + h * 4 + ez] = carriedEz[h][ez] * 0.333333;
  }

  // 74..85: Per-Zone Geometry & Rendezvous Summary (4x3)
  for (let z = 0; z < 4; z++) {
    let m1 = 5;
    let m2 = 8;
    for (let sl = 0; sl < 9; sl++) {
      if (roomZones[sl] !== z) continue;
      const st = roomStates[sl];
      if (st === 2) continue;
      const da = helperDist(actHelper, actSl, sl) + (st === 1 && actHelper !== 2 ? 1 : 0);
      if (da < m1) m1 = da;
      for (let h1 = 0; h1 < 4; h1++) {
        for (let h2 = h1 + 1; h2 < 4; h2++) {
          const pen = st === 1 && h1 !== 1 && h2 !== 1 ? 1 : 0;
          const d =
            helperDist(h1, state.helpers[SEAT_ORDER[h1]].slotIndex, sl) +
            helperDist(h2, state.helpers[SEAT_ORDER[h2]].slotIndex, sl) +
            pen;
          if (d < m2) m2 = d;
        }
      }
    }
    glob[74 + z * 3 + 0] = Math.min(m1, 5) * 0.2;
    glob[74 + z * 3 + 1] = Math.min(m2, 8) * 0.125;
    glob[74 + z * 3 + 2] = zBlk[z] === zcnt[z] && zcnt[z] > 0 ? 1.0 : 0.0;
  }

  // 86..95: Tempo & Tactical Flags
  const remTeam = remTeamHelpersAfter(
    state.rhythm,
    state.gremPlays,
    state.r1GremSkip,
    state.stepInRound,
    state.round,
  );
  const remGrem = remGremPlaysFrom(
    state.rhythm,
    state.gremPlays,
    state.r1GremSkip,
    state.stepInRound,
    state.round,
  );
  const remTeamAp = state.actionsRemaining + remTeam * 2;
  glob[86] = remTeamAp / 8.0;
  glob[87] = Math.max(0, blim - blkCnt) / 5.0;
  glob[88] = clutUnguarded / 6.0;
  for (let h = 0; h < 4; h++) glob[89 + h] = 1.0; // all 4 Helpers on Team
  glob[93] = clockRem <= 1 ? 1.0 : 0.0;
  glob[94] = clockRem <= 2 ? 1.0 : 0.0;
  glob[95] = state.choreDeck.length === 0 ? 1.0 : 0.0;

  // 96..111: GAZ2_ALL4_MODE spare global features
  glob[96] = 1.0; // gremlin_helper == 4
  glob[97] = state.stepInRound / spr;
  glob[98] = state.gremPlays / 5.0;
  glob[99] = remTeam / 4.0;
  glob[100] = remGrem / 5.0;
  const rIdx = gremlinRhythmIndex(state.rhythm);
  if (rIdx >= 4 && rIdx <= 7) glob[101 + (rIdx - 4)] = 1.0;
  glob[106] = 0.0; // (chore_row_size - 4) * 0.5
  glob[107] = (state.startClutter - 2) * 0.25;
  glob[108] = state.naelWithMommy ? -0.5 : 0.0;
  glob[109] = 0.0; // all_team_chores = false
  glob[110] = 0.0; // grem_hand_size - 3
  glob[111] = 0.0; // dt_choose_both = false

  return { slot, glob, roomZones, activeSlot: actSl };
}

/**
 * Strictly zero-cheating Gremlin observation features matching sim_cpp/src/gremlin_az.cpp (GAZ2_ALL4_MODE 36x112).
 * Never reads toolDeck or choreDeck order; g[24] = 0.
 */
export function extractGremlinOwnFeatures(state: GremlinGameState): GazObsFeat {
  const slot = new Float32Array(9 * GAZ_SLOT_DIM);
  const glob = new Float32Array(GAZ_GLOB_DIM);
  const roomZones = new Uint8Array(9);

  const zcnt = [0, 0, 0, 0];
  const zClr = [0, 0, 0, 0];
  const zClut = [0, 0, 0, 0];
  const zBlk = [0, 0, 0, 0];
  const fcZ = [-1, -1, -1, -1];
  const fclrZ = [-1, -1, -1, -1];
  const roomStates = [0, 0, 0, 0, 0, 0, 0, 0, 0];

  for (let sl = 0; sl < 9; sl++) {
    const z = ZONE_TO_IDX[state.rooms[sl].card.zone];
    roomZones[sl] = z;
    zcnt[z]++;
    const st =
      state.rooms[sl].state === 'CLEAR' ? 0 : state.rooms[sl].state === 'CLUTTERED' ? 1 : 2;
    roomStates[sl] = st;
    if (st === 0) {
      zClr[z]++;
      if (fclrZ[z] < 0) fclrZ[z] = sl;
    } else if (st === 1) {
      zClut[z]++;
      if (fcZ[z] < 0) fcZ[z] = sl;
    } else {
      zBlk[z]++;
    }
  }

  const zTc = [0, 0, 0, 0];
  const zEpu = [0, 0, 0, 0];
  const zDelAll = [0, 0, 0, 0];
  const carriedEz = [
    [0, 0, 0, 0],
    [0, 0, 0, 0],
    [0, 0, 0, 0],
    [0, 0, 0, 0],
  ];

  for (const c of state.choreRow) {
    if (c.type === 'ERRAND') zEpu[ZONE_TO_IDX[c.zone]]++;
    else zTc[ZONE_TO_IDX[c.zone]]++;
  }
  let carriedTot = 0;
  for (let h = 0; h < 4; h++) {
    const carried = state.helpers[SEAT_ORDER[h]].carriedErrands;
    carriedTot += carried.length;
    for (const c of carried) {
      const ez = ZONE_TO_IDX[c.endZone!];
      carriedEz[h][ez]++;
      zDelAll[ez]++;
    }
  }

  let blkCnt = 0;
  let clutCnt = 0;
  let clutUnguarded = 0;
  for (let sl = 0; sl < 9; sl++) {
    const b = sl * GAZ_SLOT_DIM;
    const st = roomStates[sl];
    if (st === 2) blkCnt++;
    else if (st === 1) clutCnt++;
    const z = roomZones[sl];
    slot[b + st] = 1.0;
    slot[b + 3 + z] = 1.0;
    let teamHere = 0;
    for (let h = 0; h < 4; h++) {
      if (state.helpers[SEAT_ORDER[h]].slotIndex === sl) {
        slot[b + 7 + h] = 1.0;
        teamHere++;
      }
    }
    slot[b + 11] = state.gremlinPos === sl ? 1.0 : 0.0;
    slot[b + 12] = 0.0;
    slot[b + 13] = teamHere > 0 ? 1.0 : 0.0;
    slot[b + 14] = 0.0;
    slot[b + 15] = zTc[z] * 0.5;
    slot[b + 16] = zEpu[z] * 0.5;
    slot[b + 17] = zDelAll[z] * 0.5;
    slot[b + 18] = zDelAll[z] * 0.5;
    slot[b + 19] = zcnt[z] === 1 ? 1.0 : 0.0;
    slot[b + 20] = sl === 4 ? 1.0 : 0.0;
    slot[b + 21] = sl === 0 || sl === 2 || sl === 6 || sl === 8 ? 1.0 : 0.0;
    slot[b + 22] = ORTHO_NEIGHBORS[sl].length * 0.25;
    const abbaG = state.helpers.ABBA.slotIndex === sl && st === 1;
    const willB = st === 1 && !abbaG;
    if (willB) clutUnguarded++;
    const naelB = state.helpers.NAEL.slotIndex === sl && st === 1 && teamHere >= 2;
    slot[b + 23] = abbaG ? 1.0 : 0.0;
    slot[b + 24] = willB ? 1.0 : 0.0;
    slot[b + 25] = naelB ? 1.0 : 0.0;
    slot[b + 26] = fcZ[z] === sl ? 1.0 : 0.0;
    slot[b + 27] = fclrZ[z] === sl ? 1.0 : 0.0;
    let minTd = 4;
    for (let h = 0; h < 4; h++) {
      const d = helperDist(h, state.helpers[SEAT_ORDER[h]].slotIndex, sl);
      if (d < minTd) minTd = d;
    }
    slot[b + 28] = minTd * 0.25;
    slot[b + 29] = zBlk[z] * 0.333333;
    slot[b + 30] = zClut[z] * 0.333333;
    slot[b + 31] = zClr[z] * 0.333333;
    // slots 32..35 remain 0.0 matching C++
  }

  const tot = Math.max(1, state.totalMissionsTarget);
  const clen = Math.max(1, state.clockRow.length);
  const blim = Math.max(1, state.balaganLimit);
  const spr = Math.max(1, stepsPerRoundFor(state.rhythm, state.gremPlays, state.r1GremSkip, state.round));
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
  glob[9] = state.stepInRound / spr;
  // g[13..16] = 0 for BALAGAN_GREMLIN
  const rtCounts = [0, 0, 0];
  for (const t of state.readyTools) rtCounts[TOOL_KIND_TO_IDX[t.kind]]++;
  for (let k = 0; k < 3; k++) glob[21 + k] = rtCounts[k] / 3.0;
  glob[24] = 0.0; // tool deck hidden from Gremlin
  glob[25] = state.boxedTools.length / 3.0;
  glob[26] = state.gremlinHand.length / 3.0;
  glob[27] = state.gremlinDeck.length / 18.0;
  glob[28] = state.boxedSlowDowns.length;

  let knownOut = 0;
  for (const card of state.gremlinDiscard) {
    const si = SLOW_ID_TO_IDX[card.id];
    if (si !== undefined) knownOut |= 1 << si;
    const info = slowZones(card);
    glob[29 + info.z1] += 0.25;
    if (info.isDouble && info.z2 >= 0) glob[29 + info.z2] += 0.25;
  }
  if (state.boxedSlowDowns.length > 0 && TIME_FLIES_SLOW_IDX >= 0) {
    knownOut |= 1 << TIME_FLIES_SLOW_IDX;
  }
  glob[33] = carriedTot / 6.0;
  glob[34] = 0.0;
  glob[35] = state.gremPlays / 3.0;
  glob[36] = 1.0;
  glob[37] = 2.0 / 3.0;

  for (const card of state.gremlinHand) {
    const si = SLOW_ID_TO_IDX[card.id];
    if (si !== undefined) knownOut |= 1 << si;
    const info = slowZones(card);
    glob[38 + info.z1] += 0.5;
    if (info.isDouble && info.z2 >= 0) {
      glob[38 + info.z2] += 0.5;
      glob[42] += 0.5;
    }
    if (info.isTf) glob[43] = 1.0;
  }

  // 44..50: Exact remaining cards in Gremlin Deck
  const dkSz = [0, 0, 0, 0];
  let dkDt0 = 0;
  let dkDt1 = 0;
  let dkTf = 0;
  for (let si = 0; si < SLOW_DOWN_DECK.length; si++) {
    if ((knownOut & (1 << si)) !== 0) continue;
    const info = slowZones(SLOW_DOWN_DECK[si]);
    if (info.isTf) dkTf = 1;
    else if (info.isDouble) {
      if (info.z1 === 0) dkDt0 = 1;
      else dkDt1 = 1;
    } else dkSz[info.z1]++;
  }
  for (let z = 0; z < 4; z++) glob[44 + z] = dkSz[z] * 0.25;
  glob[48] = dkDt0;
  glob[49] = dkDt1;
  glob[50] = dkTf;

  // 58..73: Per-Helper Carried Destination Counts
  for (let h = 0; h < 4; h++) {
    for (let ez = 0; ez < 4; ez++) glob[58 + h * 4 + ez] = carriedEz[h][ez] * 0.333333;
  }

  // 74..85: Per-Zone Team Danger Summary
  for (let z = 0; z < 4; z++) {
    let m2 = 8;
    for (let sl = 0; sl < 9; sl++) {
      if (roomZones[sl] !== z || roomStates[sl] === 2) continue;
      const st = roomStates[sl];
      for (let h1 = 0; h1 < 4; h1++) {
        for (let h2 = h1 + 1; h2 < 4; h2++) {
          const pen = st === 1 && h1 !== 1 && h2 !== 1 ? 1 : 0;
          const d =
            helperDist(h1, state.helpers[SEAT_ORDER[h1]].slotIndex, sl) +
            helperDist(h2, state.helpers[SEAT_ORDER[h2]].slotIndex, sl) +
            pen;
          if (d < m2) m2 = d;
        }
      }
    }
    glob[74 + z * 3 + 0] = zClut[z] * 0.333333;
    glob[74 + z * 3 + 1] = Math.min(m2, 8) * 0.125;
    glob[74 + z * 3 + 2] = zBlk[z] === zcnt[z] && zcnt[z] > 0 ? 1.0 : 0.0;
  }

  // 86..95: Gremlin Tempo & Tactical Flags
  const remTeam = remTeamHelpersAfter(
    state.rhythm,
    state.gremPlays,
    state.r1GremSkip,
    state.stepInRound,
    state.round,
  );
  const remGrem = remGremPlaysFrom(
    state.rhythm,
    state.gremPlays,
    state.r1GremSkip,
    state.stepInRound,
    state.round,
  );
  const playsRem = Math.max(1, remGrem);
  glob[86] = playsRem / 4.0;
  glob[87] = Math.max(0, blim - blkCnt) / 5.0;
  glob[88] = clutUnguarded / 6.0;
  for (let h = 0; h < 4; h++) glob[89 + h] = 1.0;
  glob[93] = clockRem <= 1 ? 1.0 : 0.0;
  glob[94] = clockRem <= 2 ? 1.0 : 0.0;
  glob[95] = state.doneChores.length + state.choreRow.length + carriedTot >= tot ? 1.0 : 0.0;

  // 96..111: GAZ2_ALL4_MODE spare global features
  glob[96] = 1.0;
  glob[97] = state.stepInRound / spr;
  glob[98] = state.gremPlays / 5.0;
  glob[99] = remTeam / 4.0;
  glob[100] = remGrem / 5.0;
  const rIdx = gremlinRhythmIndex(state.rhythm);
  if (rIdx >= 4 && rIdx <= 7) glob[101 + (rIdx - 4)] = 1.0;
  glob[106] = 0.0;
  glob[107] = (state.startClutter - 2) * 0.25;
  glob[108] = state.naelWithMommy ? -0.5 : 0.0;
  glob[109] = 0.0;
  glob[110] = 0.0;
  glob[111] = 0.0;

  return {
    slot,
    glob,
    roomZones,
    activeSlot: state.gremlinPos,
  };
}

function fillCardFeat(card: SlowDownCardDef): Float32Array {
  const cf = new Float32Array(GAZ_CFEAT_DIM);
  const info = slowZones(card);
  cf[info.z1] = 1.0;
  cf[10 + info.z1] = 1.0;
  if (info.isDouble && info.z2 >= 0) {
    cf[4 + info.z2] = 1.0;
    cf[10 + info.z2] = 1.0;
    cf[8] = 1.0;
  } else if (info.isTf) {
    cf[9] = 1.0;
  } else {
    cf[14] = 1.0;
  }
  cf[15] = 1.0;
  return cf;
}

function sigmoid(x: number): number {
  const clamped = Math.max(-20, Math.min(20, x));
  return 1.0 / (1.0 + Math.exp(-clamped));
}

function rmsNormInto(
  x: Float32Array,
  xOff: number,
  p: Float32Array,
  gOff: number,
  out: Float32Array,
  outOff: number,
  D: number,
): void {
  let ss = 0;
  for (let i = 0; i < D; i++) {
    const v = x[xOff + i];
    ss += v * v;
  }
  const invRms = 1.0 / Math.sqrt(ss / D + GAZ2_RMS_EPS);
  for (let i = 0; i < D; i++) out[outOff + i] = x[xOff + i] * invRms * p[gOff + i];
}

// Module-level scratch buffers (single-threaded per JS/Worker call; eliminates GC churn in IS-MCTS)
const _zoneCountsBuf = new Int32Array(4);
const _hBufA = new Float32Array(9 * GAZ2_D);
const _hBufB = new Float32Array(9 * GAZ2_D);
const _gBufA = new Float32Array(GAZ2_D);
const _gBufB = new Float32Array(GAZ2_D);
const _zMeanBuf = new Float32Array(4 * GAZ2_D);
const _gProjBuf = new Float32Array(GAZ2_D);
const _catBuf = new Float32Array(3 * GAZ2_D);
const _z1Buf = new Float32Array(GAZ2_D);
const _resSBuf = new Float32Array(GAZ2_D);
const _gPoolBuf = new Float32Array(3 * GAZ2_D);
const _resGBuf = new Float32Array(GAZ2_D);
const _trunkInBuf = new Float32Array(GAZ2_TRUNK_IN);
const _trunkHBuf = new Float32Array(GAZ2_TRUNK_HID);
const _hPartTBuf = new Float32Array(GAZ_T_POL_SHID);
const _hPartGBuf = new Float32Array(GAZ_G_POL_HID);

function gazTrunkForward(
  p: Float32Array,
  f: GazObsFeat,
): { H: Float32Array; trunkH: Float32Array } {
  const D = GAZ2_D;
  const inv9 = 1 / 9;

  _zoneCountsBuf[0] = 0;
  _zoneCountsBuf[1] = 0;
  _zoneCountsBuf[2] = 0;
  _zoneCountsBuf[3] = 0;
  for (let sl = 0; sl < 9; sl++) _zoneCountsBuf[f.roomZones[sl] & 3]++;

  let H = _hBufA;
  for (let sl = 0; sl < 9; sl++) {
    const xOff = sl * GAZ_SLOT_DIM;
    const hOff = sl * D;
    for (let o = 0; o < D; o++) {
      let s = p[OFF_B_SLOT + o];
      const row = OFF_W_SLOT + o * GAZ_SLOT_DIM;
      for (let i = 0; i < GAZ_SLOT_DIM; i++) s += p[row + i] * f.slot[xOff + i];
      H[hOff + o] = s > 0 ? s : 0;
    }
  }

  let g = _gBufA;
  for (let o = 0; o < D; o++) {
    let s = p[OFF_B_GLOB + o];
    const row = OFF_W_GLOB + o * GAZ_GLOB_DIM;
    for (let i = 0; i < GAZ_GLOB_DIM; i++) s += p[row + i] * f.glob[i];
    g[o] = s > 0 ? s : 0;
  }

  let HNext = _hBufB;
  let gNext = _gBufB;
  const zMean = _zMeanBuf;
  const gProj = _gProjBuf;
  const cat = _catBuf;
  const z1 = _z1Buf;
  const resS = _resSBuf;
  const gPool = _gPoolBuf;
  const resG = _resGBuf;

  for (let b = 0; b < GAZ2_BLOCKS; b++) {
    const bo = OFF_BLOCKS + b * BLOCK_SZ;
    const w1Off = bo + BLK_OFF_W1;
    const wgOff = bo + BLK_OFF_WG;
    const b1Off = bo + BLK_OFF_B1;
    const w2Off = bo + BLK_OFF_W2;
    const b2Off = bo + BLK_OFF_B2;
    const gsOff = bo + BLK_OFF_GS;
    const wguOff = bo + BLK_OFF_WGU;
    const bguOff = bo + BLK_OFF_BGU;
    const ggOff = bo + BLK_OFF_GG;

    zMean.fill(0);
    for (let sl = 0; sl < 9; sl++) {
      const zOff = (f.roomZones[sl] & 3) * D;
      const hOff = sl * D;
      for (let i = 0; i < D; i++) zMean[zOff + i] += H[hOff + i];
    }
    for (let z = 0; z < 4; z++) {
      if (_zoneCountsBuf[z] > 0) {
        const invZc = 1 / _zoneCountsBuf[z];
        const zOff = z * D;
        for (let i = 0; i < D; i++) zMean[zOff + i] *= invZc;
      }
    }

    for (let o = 0; o < D; o++) {
      let s = 0;
      const row = wgOff + o * D;
      for (let i = 0; i < D; i++) s += p[row + i] * g[i];
      gProj[o] = s;
    }

    for (let sl = 0; sl < 9; sl++) {
      const hOff = sl * D;
      for (let i = 0; i < D; i++) cat[i] = H[hOff + i];
      const nbs = ORTHO_NEIGHBORS[sl];
      const invNb = 1 / nbs.length;
      for (let i = 0; i < D; i++) cat[D + i] = 0;
      for (let ni = 0; ni < nbs.length; ni++) {
        const nOff = nbs[ni] * D;
        for (let i = 0; i < D; i++) cat[D + i] += H[nOff + i];
      }
      for (let i = 0; i < D; i++) cat[D + i] *= invNb;
      const zOff = (f.roomZones[sl] & 3) * D;
      for (let i = 0; i < D; i++) cat[2 * D + i] = zMean[zOff + i];

      for (let o = 0; o < D; o++) {
        let s = p[b1Off + o] + gProj[o];
        const row = w1Off + o * (3 * D);
        for (let i = 0; i < 3 * D; i++) s += p[row + i] * cat[i];
        z1[o] = s > 0 ? s : 0;
      }

      for (let o = 0; o < D; o++) {
        let s = p[b2Off + o];
        const row = w2Off + o * D;
        for (let i = 0; i < D; i++) s += p[row + i] * z1[i];
        resS[o] = H[hOff + o] + s;
      }
      rmsNormInto(resS, 0, p, gsOff, HNext, hOff, D);
    }

    for (let i = 0; i < D; i++) {
      gPool[i] = g[i];
      let sum = 0;
      let mx = -1e30;
      for (let sl = 0; sl < 9; sl++) {
        const v = HNext[sl * D + i];
        sum += v;
        if (v > mx) mx = v;
      }
      gPool[D + i] = sum * inv9;
      gPool[2 * D + i] = mx;
    }

    for (let o = 0; o < D; o++) {
      let s = p[bguOff + o];
      const row = wguOff + o * (3 * D);
      for (let i = 0; i < 3 * D; i++) s += p[row + i] * gPool[i];
      resG[o] = g[o] + (s > 0 ? s : 0);
    }
    rmsNormInto(resG, 0, p, ggOff, gNext, 0, D);

    const tmpH = H;
    H = HNext;
    HNext = tmpH;
    const tmpG = g;
    g = gNext;
    gNext = tmpG;
  }

  const trunkIn = _trunkInBuf;
  for (let i = 0; i < D; i++) {
    let sum = 0;
    let mx = -1e30;
    for (let sl = 0; sl < 9; sl++) {
      const v = H[sl * D + i];
      sum += v;
      if (v > mx) mx = v;
    }
    trunkIn[i] = sum * inv9;
    trunkIn[D + i] = mx;
    trunkIn[2 * D + i] = g[i];
  }
  const asl = f.activeSlot >= 0 && f.activeSlot < 9 ? f.activeSlot : 0;
  const aslOff = asl * D;
  for (let i = 0; i < D; i++) trunkIn[3 * D + i] = H[aslOff + i];

  const trunkH = _trunkHBuf;
  for (let o = 0; o < GAZ2_TRUNK_HID; o++) {
    let s = p[OFF_B_TRUNK + o];
    const row = OFF_W_TRUNK + o * GAZ2_TRUNK_IN;
    for (let i = 0; i < GAZ2_TRUNK_IN; i++) s += p[row + i] * trunkIn[i];
    trunkH[o] = s > 0 ? s : 0;
  }
  return { H, trunkH };
}

export function evalGazValue(params: Float32Array, f: GazObsFeat): number {
  const { trunkH } = gazTrunkForward(params, f);
  let z = params[OFF_B_VAL];
  for (let i = 0; i < GAZ2_TRUNK_HID; i++) z += trunkH[i] * params[OFF_W_VAL + i];
  return sigmoid(z);
}

export function evalGazTeamBoth(
  params: Float32Array,
  f: GazObsFeat,
): { value: number; logits: Float32Array } {
  const { H, trunkH } = gazTrunkForward(params, f);
  let vz = params[OFF_B_VAL];
  for (let i = 0; i < GAZ2_TRUNK_HID; i++) vz += trunkH[i] * params[OFF_W_VAL + i];
  const value = sigmoid(vz);

  const logits = new Float32Array(GAZ_TEAM_ACTS);
  const hPart = _hPartTBuf;
  for (let j = 0; j < GAZ_T_POL_SHID; j++) {
    let s = params[OFF_T_BS1 + j];
    const rowH = OFF_T_PS1 + j * GAZ2_T_SLOT_IN + GAZ2_D;
    for (let i = 0; i < GAZ2_TRUNK_HID; i++) s += params[rowH + i] * trunkH[i];
    hPart[j] = s;
  }

  for (let sl = 0; sl < 9; sl++) {
    const esOff = sl * GAZ2_D;
    let s0 = params[OFF_T_BS2];
    let s1 = params[OFF_T_BS2 + 1];
    for (let j = 0; j < GAZ_T_POL_SHID; j++) {
      let pre = hPart[j];
      const rowE = OFF_T_PS1 + j * GAZ2_T_SLOT_IN;
      for (let i = 0; i < GAZ2_D; i++) pre += params[rowE + i] * H[esOff + i];
      const a = pre > 0 ? pre : 0;
      s0 += params[OFF_T_PS2 + j] * a;
      s1 += params[OFF_T_PS2 + GAZ_T_POL_SHID + j] * a;
    }
    logits[sl] = s0;
    logits[9 + sl] = s1;
  }

  // Only first 55 global policy rows are active (remaining 8 are spare capacity)
  for (let a = 0; a < GAZ_T_ACTIVE_GLOB_ACTS; a++) {
    let l = params[OFF_T_BG + a];
    const row = OFF_T_PG + a * GAZ2_TRUNK_HID;
    for (let i = 0; i < GAZ2_TRUNK_HID; i++) l += trunkH[i] * params[row + i];
    logits[18 + a] = l;
  }
  return { value, logits };
}

export function evalGazTeamPolicyLogits(params: Float32Array, f: GazObsFeat): Float32Array {
  return evalGazTeamBoth(params, f).logits;
}

export function evalGazGremlinBoth(
  params: Float32Array,
  f: GazObsFeat,
  hand: SlowDownCardDef[],
  actionCodes: number[],
): { value: number; logits: Float32Array } {
  const { H, trunkH } = gazTrunkForward(params, f);
  let vz = params[OFF_B_VAL];
  for (let i = 0; i < GAZ2_TRUNK_HID; i++) vz += trunkH[i] * params[OFF_W_VAL + i];
  const value = sigmoid(vz);

  const logits = new Float32Array(actionCodes.length);
  if (actionCodes.length === 0) return { value, logits };

  const cfeats = hand.map(fillCardFeat);
  const hPart = _hPartGBuf;
  for (let j = 0; j < GAZ_G_POL_HID; j++) {
    let s = params[OFF_G_BP1 + j];
    const rowH = OFF_G_P1 + j * GAZ2_G_POL_IN + GAZ2_D;
    for (let i = 0; i < GAZ2_TRUNK_HID; i++) s += params[rowH + i] * trunkH[i];
    hPart[j] = s;
  }

  for (let k = 0; k < actionCodes.length; k++) {
    const a = actionCodes[k];
    const ci = Math.floor(a / 9);
    const sl = a % 9;
    const esOff = sl * GAZ2_D;
    const cf = cfeats[ci];
    let l = params[OFF_G_BP2];
    for (let j = 0; j < GAZ_G_POL_HID; j++) {
      let z = hPart[j];
      const row = OFF_G_P1 + j * GAZ2_G_POL_IN;
      for (let i = 0; i < GAZ2_D; i++) z += H[esOff + i] * params[row + i];
      const cOff = row + GAZ2_D + GAZ2_TRUNK_HID;
      for (let i = 0; i < GAZ_CFEAT_DIM; i++) z += cf[i] * params[cOff + i];
      if (z > 0) l += z * params[OFF_G_P2 + j];
    }
    logits[k] = l;
  }
  return { value, logits };
}

export function evalGazGremlinPolicyLogits(
  params: Float32Array,
  f: GazObsFeat,
  hand: SlowDownCardDef[],
  actionCodes: number[],
): Float32Array {
  return evalGazGremlinBoth(params, f, hand, actionCodes).logits;
}

export interface GremlinTeamCanon {
  prevMove: number; // -1 if none
  didHo: boolean;
  lastHo: number; // -1 if none (0..15 TAKE, 16..31 GIVE)
}

export function emptyGremlinTeamCanon(): GremlinTeamCanon {
  return { prevMove: -1, didHo: false, lastHo: -1 };
}

function hasMommyFreeErrand(state: GremlinGameState): boolean {
  if (state.phase !== 'TEAM_TURN' || state.activeHelperId !== 'MOMMY' || state.mommyFreeErrandUsed) {
    return false;
  }
  const slot = state.helpers.MOMMY.slotIndex;
  const room = state.rooms[slot];
  if (room.state === 'BLOCKED') return false;
  const rz = room.card.zone;
  if (state.choreRow.some((c) => c.type === 'ERRAND' && c.zone === rz)) return true;
  return state.helpers.MOMMY.carriedErrands.some((c) => c.endZone === rz);
}

interface GremlinTeamActionMapping {
  code: number; // 0..72
  label: string;
  apply: (s: GremlinGameState) => GremlinGameState;
}

export function getGremlinTeamActionMappings(
  state: GremlinGameState,
  canon: GremlinTeamCanon = emptyGremlinTeamCanon(),
): GremlinTeamActionMapping[] {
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
      const pick1 = sub.selectedSlots.length > 0 ? sub.selectedSlots[0] : -1;
      if (sub.selectedSlots.length > 0) {
        add(18, 'Confirm Ice Coffee', (s) =>
          applyGremlinTeamSubstep(s, { type: 'CONFIRM_ICE_COFFEE' }),
        );
      }
      for (const sl of sub.eligibleSlots) {
        if (sl <= pick1 || sub.selectedSlots.includes(sl)) continue;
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

  for (const m of getGremlinTeamLegalMoves(state)) {
    if (m.targetSlot === canon.prevMove) continue;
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
      if (!canon.didHo) add(19, cand.label, (s) => applyGremlinTeamAction(s, cand.id));
    } else if (cand.type === 'TEAM_CHORE') {
      if (!canon.didHo) add(20, cand.label, (s) => applyGremlinTeamAction(s, cand.id));
    } else if (cand.type === 'PICK_UP_ERRAND') {
      if (!canon.didHo) {
        const ch = state.choreRow.find((c) => c.id === cand.choreId);
        if (ch?.endZone) {
          add(21 + ZONE_TO_IDX[ch.endZone], cand.label, (s) => applyGremlinTeamAction(s, cand.id));
        }
      }
    } else if (cand.type === 'DELIVER_ERRAND') {
      add(25, cand.label, (s) => applyGremlinTeamAction(s, cand.id));
    } else if (cand.type === 'USE_ICE_COFFEE') {
      if (!canon.didHo) {
        const eligible = state.rooms.filter((r) => r.state === 'CLUTTERED').map((r) => r.slotIndex);
        for (const sl of eligible) {
          const hasHigher = eligible.some((r2) => r2 > sl);
          add(9 + sl, `Ice Coffee → ${state.rooms[sl].card.name}`, (s) => {
            const s1 = applyGremlinTeamAction(s, cand.id);
            const s2 = applyGremlinTeamSubstep(s1, { type: 'TOGGLE_ICE_COFFEE_SLOT', slotIndex: sl });
            if (!hasHigher) return applyGremlinTeamSubstep(s2, { type: 'CONFIRM_ICE_COFFEE' });
            return s2;
          });
        }
      }
    } else if (cand.type === 'USE_SNACK_SUMMONS') {
      if (!canon.didHo) {
        const slot = state.helpers[state.activeHelperId].slotIndex;
        for (const hid of state.teamOrder) {
          if (hid === state.activeHelperId || state.helpers[hid].slotIndex === slot) continue;
          add(26 + HELPER_TO_IDX[hid], `Summon ${HELPER_DEFS[hid].name}`, (s) => {
            const s1 = applyGremlinTeamAction(s, cand.id);
            return applyGremlinTeamSubstep(s1, { type: 'PICK_SNACK_HELPER', helperId: hid });
          });
        }
      }
    } else if (cand.type === 'USE_EARLY_PREP') {
      if (!canon.didHo) add(30, cand.label, (s) => applyGremlinTeamAction(s, cand.id));
    } else if (cand.type === 'TAKE_ERRAND' && cand.targetHelperId && cand.choreId) {
      const ch = state.helpers[cand.targetHelperId].carriedErrands.find((c) => c.id === cand.choreId);
      if (ch?.endZone) {
        const c16 = HELPER_TO_IDX[cand.targetHelperId] * 4 + ZONE_TO_IDX[ch.endZone];
        if (c16 >= canon.lastHo) {
          add(57 + c16, cand.label, (s) => applyGremlinTeamAction(s, cand.id));
        }
      }
    } else if (cand.type === 'GIVE_ERRAND' && cand.targetHelperId && cand.choreId) {
      const ch = state.helpers[state.activeHelperId].carriedErrands.find((c) => c.id === cand.choreId);
      if (ch?.endZone) {
        const c16 = HELPER_TO_IDX[cand.targetHelperId] * 4 + ZONE_TO_IDX[ch.endZone];
        if ((16 | c16) >= canon.lastHo) {
          add(41 + c16, cand.label, (s) => applyGremlinTeamAction(s, cand.id));
        }
      }
    }
  }
  add(31, 'End Turn', (s) => applyGremlinTeamEndTurn(s));
  return out;
}

function advanceTeamCanonAndAutoEnd(
  prev: GremlinGameState,
  next: GremlinGameState,
  code: number,
  canon: GremlinTeamCanon,
  autoEndAp0: boolean,
): { state: GremlinGameState; canon: GremlinTeamCanon } {
  if ((next.phase !== 'TEAM_TURN' && next.phase !== 'TEAM_SUBSTEP') || next.totalTurns !== prev.totalTurns) {
    return { state: next, canon: emptyGremlinTeamCanon() };
  }
  if (next.phase === 'TEAM_SUBSTEP') {
    return { state: next, canon: { ...canon } };
  }
  let nextCanon: GremlinTeamCanon;
  if (code < 9) {
    nextCanon = {
      prevMove: prev.helpers[prev.activeHelperId].slotIndex,
      didHo: false,
      lastHo: -1,
    };
  } else if (code >= 26 && code <= 29) {
    nextCanon = emptyGremlinTeamCanon();
  } else if (code >= 41 && code <= 56) {
    nextCanon = { prevMove: -1, didHo: true, lastHo: 16 | (code - 41) };
  } else if (code >= 57 && code <= 72) {
    nextCanon = { prevMove: -1, didHo: true, lastHo: code - 57 };
  } else if (code === 31) {
    nextCanon = emptyGremlinTeamCanon();
  } else {
    nextCanon = { prevMove: -1, didHo: canon.didHo, lastHo: canon.lastHo };
  }

  if (autoEndAp0 && next.phase === 'TEAM_TURN' && next.actionsRemaining === 0 && !hasMommyFreeErrand(next)) {
    return { state: applyGremlinTeamEndTurn(next), canon: emptyGremlinTeamCanon() };
  }
  return { state: next, canon: nextCanon };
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

const GAZ_C_PUCT = 0.85;
const GAZ_FPU_RED = 0.10;
const GAZ_MAX_DEPTH = 40;

interface GremTreeEdge {
  code: number;
  label: string;
  prior: number;
  visits: number;
  valueSum: number;
  avail: number;
}

interface GremTreeNode {
  isTeam: boolean;
  vPrior: number;
  expanded: boolean;
  visits: number;
  valueSum: number;
  edges: GremTreeEdge[];
  children: Map<number, Map<string, GremTreeNode>>;
}

function makeGremTreeNode(isTeam: boolean): GremTreeNode {
  return {
    isTeam,
    vPrior: 0.5,
    expanded: false,
    visits: 0,
    valueSum: 0,
    edges: [],
    children: new Map(),
  };
}

function obsKeyTeam(s: GremlinGameState, canon: GremlinTeamCanon): string {
  const rooms = s.rooms.map((r) => r.state[0]).join('');
  let helpers = '';
  for (let h = 0; h < 4; h++) {
    const hs = s.helpers[SEAT_ORDER[h]];
    helpers += `${hs.slotIndex}:${hs.carriedErrands.map((e) => e.id).sort().join(',')}|`;
  }
  const row = s.choreRow.map((c) => c.id).sort().join(',');
  const tools = s.readyTools.map((t) => t.kind[0]).sort().join('');
  const clkF = s.clockRow.reduce((acc, c) => acc + (c.flipped ? 1 : 0), 0);
  const sub =
    s.phase === 'TEAM_SUBSTEP' && s.pendingSubstep
      ? s.pendingSubstep.kind === 'ICE_COFFEE_PICK'
        ? `IC:${s.pendingSubstep.selectedSlots.join(',')}`
        : 'SN'
      : '';
  return `T|${s.round}|${s.stepInRound}|${s.activeHelperId}|${s.actionsRemaining}|${s.mommyFreeErrandUsed ? 1 : 0}|${rooms}|${helpers}|${s.doneChores.length}|${row}|${tools}|${s.clockShields.length}|${clkF}|${s.gremlinDiscard.length}|${s.boxedSlowDowns.length}|${sub}|${canon.prevMove},${canon.didHo ? 1 : 0},${canon.lastHo}`;
}

function obsKeyGrem(s: GremlinGameState): string {
  const rooms = s.rooms.map((r) => r.state[0]).join('');
  let helpers = '';
  for (let h = 0; h < 4; h++) {
    const hs = s.helpers[SEAT_ORDER[h]];
    helpers += `${hs.slotIndex}:${hs.carriedErrands.map((e) => e.id).sort().join(',')}|`;
  }
  const row = s.choreRow.map((c) => c.id).sort().join(',');
  const tools = s.readyTools.map((t) => t.kind[0]).sort().join('');
  const clkF = s.clockRow.reduce((acc, c) => acc + (c.flipped ? 1 : 0), 0);
  const hand = s.gremlinHand.map((c) => c.id).sort().join(',');
  return `G|${s.round}|${s.stepInRound}|${s.gremlinPlaysRemaining}|${rooms}|${helpers}|${s.doneChores.length}|${row}|${tools}|${s.clockShields.length}|${clkF}|${s.gremlinDiscard.length}|${s.boxedSlowDowns.length}|${hand}`;
}

function findTeamImmediateWin(
  root: GremlinGameState,
  canon: GremlinTeamCanon,
): GremlinTeamActionMapping | null {
  if (root.phase !== 'TEAM_TURN') return null;
  if (root.doneChores.length + 2 < root.totalMissionsTarget) return null;
  const a1 = getGremlinTeamActionMappings(root, canon);
  for (const act of a1) {
    const s1 = advanceTeamCanonAndAutoEnd(root, act.apply(root), act.code, canon, true);
    if (s1.state.phase === 'TEAM_WIN') return act;
  }
  if (
    root.doneChores.length + 1 >= root.totalMissionsTarget &&
    (root.actionsRemaining >= 2 ||
      (root.activeHelperId === 'MOMMY' && !root.mommyFreeErrandUsed))
  ) {
    const actH = root.activeHelperId;
    for (const act of a1) {
      if (act.code === 31 || act.code === 30) continue;
      const s1 = advanceTeamCanonAndAutoEnd(root, act.apply(root), act.code, canon, true);
      if (s1.state.phase !== 'TEAM_TURN' || s1.state.activeHelperId !== actH) continue;
      const a2 = getGremlinTeamActionMappings(s1.state, s1.canon);
      for (const act2 of a2) {
        const s2 = advanceTeamCanonAndAutoEnd(s1.state, act2.apply(s1.state), act2.code, s1.canon, true);
        if (s2.state.phase === 'TEAM_WIN') return act;
      }
    }
  }
  return null;
}

function expandTeamNode(
  node: GremTreeNode,
  s: GremlinGameState,
  canon: GremlinTeamCanon,
  weights: GremlinWeights,
): number {
  const acts = getGremlinTeamActionMappings(s, canon);
  if (acts.length === 0) {
    node.expanded = true;
    node.vPrior = 0.0;
    return 0.0;
  }
  const { value, logits } = evalGazTeamBoth(weights.team, extractGremlinTeamFeatures(s));
  let maxL = -1e30;
  for (const a of acts) if (logits[a.code] > maxL) maxL = logits[a.code];
  let sumE = 0;
  const edges: GremTreeEdge[] = acts.map((a) => {
    const e = Math.exp(Math.max(-30, logits[a.code] - maxL));
    sumE += e;
    return { code: a.code, label: a.label, prior: e, visits: 0, valueSum: 0, avail: 0 };
  });
  const inv = sumE > 0 ? 1 / sumE : 1 / edges.length;
  for (const e of edges) e.prior *= inv;
  node.edges = edges;
  node.vPrior = value;
  node.expanded = true;
  return value;
}

function expandGremNode(
  node: GremTreeNode,
  s: GremlinGameState,
  weights: GremlinWeights,
): number {
  const plays = getGremlinLegalPlays(s);
  if (plays.length === 0) {
    node.expanded = true;
    node.vPrior = 0.0;
    return 1.0;
  }
  const codes = plays.map((p) => p.actionCode);
  const { value, logits } = evalGazGremlinBoth(
    weights.grem,
    extractGremlinOwnFeatures(s),
    s.gremlinHand,
    codes,
  );
  let maxL = -1e30;
  for (let i = 0; i < logits.length; i++) if (logits[i] > maxL) maxL = logits[i];
  let sumE = 0;
  const edges: GremTreeEdge[] = plays.map((p, i) => {
    const e = Math.exp(Math.max(-30, logits[i] - maxL));
    sumE += e;
    return { code: p.actionCode, label: p.roomName, prior: e, visits: 0, valueSum: 0, avail: 0 };
  });
  const inv = sumE > 0 ? 1 / sumE : 1 / edges.length;
  for (const e of edges) e.prior *= inv;
  node.edges = edges;
  node.vPrior = value;
  node.expanded = true;
  return 1.0 - value;
}

function findOrCreateChild(
  parent: GremTreeNode,
  edgeCode: number,
  isTeam: boolean,
  key: string,
): GremTreeNode {
  let bucket = parent.children.get(edgeCode);
  if (!bucket) {
    bucket = new Map();
    parent.children.set(edgeCode, bucket);
  }
  let child = bucket.get(key);
  if (!child) {
    child = makeGremTreeNode(isTeam);
    bucket.set(key, child);
  }
  return child;
}

function runMultiPlySim(
  root: GremTreeNode,
  startState: GremlinGameState,
  startCanon: GremlinTeamCanon,
  weights: GremlinWeights,
): void {
  let curState = startState;
  let curCanon: GremlinTeamCanon = { ...startCanon };
  let curNode = root;
  const path: Array<{ node: GremTreeNode; edge: GremTreeEdge }> = [];
  let leafVTeam = 0.5;

  for (let depth = 0; depth < GAZ_MAX_DEPTH; depth++) {
    if (curState.phase === 'TEAM_WIN') {
      leafVTeam = 1.0;
      break;
    }
    if (curState.phase === 'GREMLIN_WIN') {
      leafVTeam = 0.0;
      break;
    }
    const isTeam = curState.phase !== 'GREMLIN_TURN';
    if (!curNode.expanded) {
      leafVTeam = isTeam
        ? expandTeamNode(curNode, curState, curCanon, weights)
        : expandGremNode(curNode, curState, weights);
      break;
    }

    let chosenEdge: GremTreeEdge | null = null;
    const fpu = Math.max(0, curNode.vPrior - (curNode === root ? 0 : GAZ_FPU_RED));

    if (isTeam) {
      const legalActs = getGremlinTeamActionMappings(curState, curCanon);
      if (legalActs.length === 0) {
        leafVTeam = 0.0;
        break;
      }
      const legalMap = new Map<number, GremlinTeamActionMapping>();
      for (const a of legalActs) legalMap.set(a.code, a);
      let availN = 0;
      for (const e of curNode.edges) {
        if (legalMap.has(e.code)) {
          e.avail++;
          availN += e.visits;
        }
      }
      const sqn = Math.sqrt(availN + 1);
      let bestScore = -1e30;
      for (const e of curNode.edges) {
        if (!legalMap.has(e.code)) continue;
        const q = e.visits > 0 ? e.valueSum / e.visits : fpu;
        const u = (GAZ_C_PUCT * e.prior * sqn) / (1 + e.visits);
        if (q + u > bestScore) {
          bestScore = q + u;
          chosenEdge = e;
        }
      }
      if (!chosenEdge) {
        leafVTeam = curNode.vPrior;
        break;
      }
      const mappedNext = legalMap.get(chosenEdge.code)!.apply(curState);
      const advanced = advanceTeamCanonAndAutoEnd(
        curState,
        mappedNext,
        chosenEdge.code,
        curCanon,
        true,
      );
      curState = advanced.state;
      curCanon = advanced.canon;
    } else {
      const legalPlays = getGremlinLegalPlays(curState);
      if (legalPlays.length === 0) {
        leafVTeam = 1.0;
        break;
      }
      const playMap = new Map<number, { cardIndex: number; targetSlot: number }>();
      for (const p of legalPlays) playMap.set(p.actionCode, p);
      let availN = 0;
      for (const e of curNode.edges) {
        if (playMap.has(e.code)) {
          e.avail++;
          availN += e.visits;
        }
      }
      const sqn = Math.sqrt(availN + 1);
      let bestScore = -1e30;
      for (const e of curNode.edges) {
        if (!playMap.has(e.code)) continue;
        const q = e.visits > 0 ? e.valueSum / e.visits : fpu;
        const u = (GAZ_C_PUCT * e.prior * sqn) / (1 + e.visits);
        if (q + u > bestScore) {
          bestScore = q + u;
          chosenEdge = e;
        }
      }
      if (!chosenEdge) {
        leafVTeam = 1.0 - curNode.vPrior;
        break;
      }
      const chosenPlay = playMap.get(chosenEdge.code)!;
      curState = applyGremlinPlay(curState, chosenPlay.cardIndex, chosenPlay.targetSlot);
      curCanon = emptyGremlinTeamCanon();
    }

    path.push({ node: curNode, edge: chosenEdge });
    if (curState.phase === 'TEAM_WIN') {
      leafVTeam = 1.0;
      break;
    }
    if (curState.phase === 'GREMLIN_WIN') {
      leafVTeam = 0.0;
      break;
    }
    if (depth + 1 >= GAZ_MAX_DEPTH) {
      leafVTeam =
        curState.phase === 'GREMLIN_TURN'
          ? 1.0 - evalGazValue(weights.grem, extractGremlinOwnFeatures(curState))
          : evalGazValue(weights.team, extractGremlinTeamFeatures(curState));
      break;
    }
    const nxtTeam = curState.phase !== 'GREMLIN_TURN';
    const key = nxtTeam ? obsKeyTeam(curState, curCanon) : obsKeyGrem(curState);
    curNode = findOrCreateChild(curNode, chosenEdge.code, nxtTeam, key);
  }

  for (let i = 0; i < path.length; i++) {
    const step = path[i];
    const v = step.node.isTeam ? leafVTeam : 1.0 - leafVTeam;
    step.node.visits++;
    step.node.valueSum += v;
    step.edge.visits++;
    step.edge.valueSum += v;
  }
  if (path.length === 0) {
    const v = root.isTeam ? leafVTeam : 1.0 - leafVTeam;
    root.visits++;
    root.valueSum += v;
  }
}

function sampleSoftmaxIndex(logits: number[], temp: number, rng: () => number): number {
  let maxL = -1e30;
  for (let i = 0; i < logits.length; i++) if (logits[i] > maxL) maxL = logits[i];
  const invT = 1.0 / Math.max(0.05, temp);
  let sum = 0;
  const probs = new Array<number>(logits.length);
  for (let i = 0; i < logits.length; i++) {
    const w = Math.exp(Math.max(-30, (logits[i] - maxL) * invT));
    probs[i] = w;
    sum += w;
  }
  let r = rng() * (sum || 1);
  for (let i = 0; i < probs.length; i++) {
    r -= probs[i];
    if (r <= 0) return i;
  }
  return probs.length - 1;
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
  simulations = 120,
  seed = 54321,
  rootCanon: GremlinTeamCanon = emptyGremlinTeamCanon(),
): GremlinTeamSearchResult {
  if (state.phase === 'TEAM_TURN' && state.actionsRemaining === 0 && !hasMommyFreeErrand(state)) {
    const v = evalGazValue(weights.team, extractGremlinTeamFeatures(state));
    return { actionCode: 31, label: 'End Turn', teamWinProb: v, simulations: 0 };
  }

  const rng = mulberry32(seed);
  const acts = getGremlinTeamActionMappings(state, rootCanon);
  if (acts.length === 0) {
    return { actionCode: 31, label: 'End Turn', teamWinProb: 0.5, simulations: 0 };
  }

  // Immediate 1-step or 2-step same-helper win check (matches C++ find_team_immediate_win)
  const fastWin = findTeamImmediateWin(state, rootCanon);
  if (fastWin) {
    return { actionCode: fastWin.code, label: fastWin.label, teamWinProb: 1.0, simulations: 0 };
  }
  if (acts.length === 1) {
    const v = evalGazValue(weights.team, extractGremlinTeamFeatures(state));
    return { actionCode: acts[0].code, label: acts[0].label, teamWinProb: v, simulations: 0 };
  }

  // Casual mode: root policy softmax sampling (T = 1.15)
  if (simulations <= 0) {
    const { value, logits } = evalGazTeamBoth(weights.team, extractGremlinTeamFeatures(state));
    const idx = sampleSoftmaxIndex(acts.map((a) => logits[a.code]), 1.15, rng);
    return { actionCode: acts[idx].code, label: acts[idx].label, teamWinProb: value, simulations: 0 };
  }

  const root = makeGremTreeNode(true);
  expandTeamNode(root, state, rootCanon, weights);
  for (let sim = 0; sim < simulations; sim++) {
    runMultiPlySim(root, determinizeForTeam(state, rng), rootCanon, weights);
  }

  root.edges.sort(
    (a, b) => b.visits - a.visits || b.valueSum / (b.visits || 1) - a.valueSum / (a.visits || 1),
  );
  const best = root.edges[0];
  return {
    actionCode: best.code,
    label: best.label,
    teamWinProb: best.visits > 0 ? best.valueSum / best.visits : root.vPrior,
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
  simulations = 120,
  seed = 98765,
): GremlinPlaySearchResult {
  const rng = mulberry32(seed);
  const plays = getGremlinLegalPlays(state);
  if (plays.length === 0) {
    return { cardIndex: 0, targetSlot: 0, actionCode: 0, gremlinWinProb: 0.5, simulations: 0 };
  }

  // Immediate 1-step win check
  for (const p of plays) {
    if (applyGremlinPlay(state, p.cardIndex, p.targetSlot).phase === 'GREMLIN_WIN') {
      return {
        cardIndex: p.cardIndex,
        targetSlot: p.targetSlot,
        actionCode: p.actionCode,
        gremlinWinProb: 1.0,
        simulations: 0,
      };
    }
  }
  if (plays.length === 1) {
    const v = evalGazValue(weights.grem, extractGremlinOwnFeatures(state));
    return {
      cardIndex: plays[0].cardIndex,
      targetSlot: plays[0].targetSlot,
      actionCode: plays[0].actionCode,
      gremlinWinProb: v,
      simulations: 0,
    };
  }

  // Casual mode: root policy softmax sampling (T = 1.25)
  if (simulations <= 0) {
    const codes = plays.map((p) => p.actionCode);
    const { value, logits } = evalGazGremlinBoth(
      weights.grem,
      extractGremlinOwnFeatures(state),
      state.gremlinHand,
      codes,
    );
    const idx = sampleSoftmaxIndex(Array.from(logits), 1.25, rng);
    const p = plays[idx];
    return {
      cardIndex: p.cardIndex,
      targetSlot: p.targetSlot,
      actionCode: p.actionCode,
      gremlinWinProb: value,
      simulations: 0,
    };
  }

  const root = makeGremTreeNode(false);
  expandGremNode(root, state, weights);
  const emptyCanon = emptyGremlinTeamCanon();
  for (let sim = 0; sim < simulations; sim++) {
    runMultiPlySim(root, determinizeForGremlin(state, rng), emptyCanon, weights);
  }

  root.edges.sort(
    (a, b) => b.visits - a.visits || b.valueSum / (b.visits || 1) - a.valueSum / (a.visits || 1),
  );
  const best = root.edges[0];
  const play = plays.find((p) => p.actionCode === best.code) ?? plays[0];
  return {
    cardIndex: play.cardIndex,
    targetSlot: play.targetSlot,
    actionCode: play.actionCode,
    gremlinWinProb: best.visits > 0 ? best.valueSum / best.visits : root.vPrior,
    simulations,
  };
}

export function applyGremlinTeamActionCodeWithCanon(
  state: GremlinGameState,
  code: number,
  canon: GremlinTeamCanon = emptyGremlinTeamCanon(),
  autoEndAp0 = true,
): { state: GremlinGameState; canon: GremlinTeamCanon } {
  const m =
    getGremlinTeamActionMappings(state, canon).find((x) => x.code === code) ??
    getGremlinTeamActionMappings(state, emptyGremlinTeamCanon()).find((x) => x.code === code);
  if (!m) {
    return { state: applyGremlinTeamEndTurn(state), canon: emptyGremlinTeamCanon() };
  }
  return advanceTeamCanonAndAutoEnd(state, m.apply(state), code, canon, autoEndAp0);
}

export function applyGremlinTeamActionCode(state: GremlinGameState, code: number): GremlinGameState {
  return applyGremlinTeamActionCodeWithCanon(state, code, emptyGremlinTeamCanon(), true).state;
}
