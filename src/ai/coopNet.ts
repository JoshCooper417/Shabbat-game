import { CHORE_DECK, HELPER_DEFS, SEAT_ORDER, SLOW_DOWN_DECK, TOOL_DECK, ZONE_META } from '../data/cards';
import { getActionEvaluation } from '../engine/actions';
import { advanceAfterEvent, resolveEventFlip } from '../engine/events';
import {
  countBlockedRooms,
  getOrthogonalNeighbors,
  isAllChoresDone,
  mulberry32,
  shuffleWithRng,
} from '../engine/helpers';
import { getLegalMoves } from '../engine/movement';
import { applyAction, applyEndTurnActions, applyMove, applySubstepChoice } from '../engine/reducer';
import { ChoreCardDef, EventCard, GameState, HelperId, ToolCardDef, ZoneId } from '../engine/types';

export interface CoopWeightsJson {
  format: string;
  dims?: {
    slot_feat: number;
    glob_feat: number;
    d: number;
    blocks: number;
    trunk_hid: number;
    slot_head_hid: number;
    val_out: number;
    glob_acts: number;
    total_params: number;
  };
  scales: number[];
  biases: number[];
  q_b64: string;
}

export interface CoopWeights {
  params: Float32Array;
}

export const MAZ_SLOT_FEAT = 32;
export const MAZ_GLOB_FEAT = 144;
export const MAZ2_D = 96;
export const MAZ2_BLOCKS = 4;
export const MAZ2_TRUNK_IN = MAZ2_D * 4; // 384
export const MAZ2_TRUNK_HID = 192;
export const MAZ2_VAL_OUT = 4;
export const MAZ2_SLOT_HEAD_IN = MAZ2_D + MAZ2_TRUNK_HID; // 288
export const MAZ2_SLOT_HEAD_HID = 64;
export const MAZ_NUM_ACTIONS = 64;
export const MAZ_GLOB_ACTIONS = 46;
const MAZ2_RMS_EPS = 1e-5;

// Block layout (74,208 params/block)
const BLK_W1_SZ = MAZ2_D * (3 * MAZ2_D);
const BLK_WG_SZ = MAZ2_D * MAZ2_D;
const BLK_B1_SZ = MAZ2_D;
const BLK_W2_SZ = MAZ2_D * MAZ2_D;
const BLK_B2_SZ = MAZ2_D;
const BLK_GS_SZ = MAZ2_D;
const BLK_WGU_SZ = MAZ2_D * (3 * MAZ2_D);
const BLK_BGU_SZ = MAZ2_D;
const BLK_GG_SZ = MAZ2_D;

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

// Global offsets (416,116 total params)
const OFF_W_SLOT = 0;
const OFF_B_SLOT = OFF_W_SLOT + MAZ2_D * MAZ_SLOT_FEAT;
const OFF_W_GLOB = OFF_B_SLOT + MAZ2_D;
const OFF_B_GLOB = OFF_W_GLOB + MAZ2_D * MAZ_GLOB_FEAT;
const OFF_BLOCKS = OFF_B_GLOB + MAZ2_D;
const OFF_W_TRUNK = OFF_BLOCKS + MAZ2_BLOCKS * BLOCK_SZ;
const OFF_B_TRUNK = OFF_W_TRUNK + MAZ2_TRUNK_HID * MAZ2_TRUNK_IN;
const OFF_W_VAL = OFF_B_TRUNK + MAZ2_TRUNK_HID;
const OFF_B_VAL = OFF_W_VAL + MAZ2_VAL_OUT * MAZ2_TRUNK_HID;
const OFF_W_PS1 = OFF_B_VAL + MAZ2_VAL_OUT;
const OFF_B_PS1 = OFF_W_PS1 + MAZ2_SLOT_HEAD_HID * MAZ2_SLOT_HEAD_IN;
const OFF_W_PS2 = OFF_B_PS1 + MAZ2_SLOT_HEAD_HID;
const OFF_B_PS2 = OFF_W_PS2 + 2 * MAZ2_SLOT_HEAD_HID;
const OFF_W_PG = OFF_B_PS2 + 2;
const OFF_B_PG = OFF_W_PG + MAZ_GLOB_ACTIONS * MAZ2_TRUNK_HID;
export const MAZ2_PARAM_COUNT = OFF_B_PG + MAZ_GLOB_ACTIONS;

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

const ORTHO_COUNT = [2, 3, 2, 3, 4, 3, 2, 3, 2];
const ORTHO_MASK = [
  (1 << 3) | (1 << 1),
  (1 << 4) | (1 << 0) | (1 << 2),
  (1 << 5) | (1 << 1),
  (1 << 0) | (1 << 6) | (1 << 4),
  (1 << 1) | (1 << 7) | (1 << 3) | (1 << 5),
  (1 << 2) | (1 << 8) | (1 << 4),
  (1 << 3) | (1 << 7),
  (1 << 4) | (1 << 6) | (1 << 8),
  (1 << 5) | (1 << 7),
];

function decodeBase64ToUint8(b64: string): Uint8Array {
  const bin = atob(b64);
  const out = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
  return out;
}

function maz2WeightMatrices(): Array<{ off: number; rows: number; cols: number }> {
  const m: Array<{ off: number; rows: number; cols: number }> = [
    { off: OFF_W_SLOT, rows: MAZ2_D, cols: MAZ_SLOT_FEAT },
    { off: OFF_W_GLOB, rows: MAZ2_D, cols: MAZ_GLOB_FEAT },
  ];
  for (let b = 0; b < MAZ2_BLOCKS; b++) {
    const bo = OFF_BLOCKS + b * BLOCK_SZ;
    m.push({ off: bo + BLK_OFF_W1, rows: MAZ2_D, cols: 3 * MAZ2_D });
    m.push({ off: bo + BLK_OFF_WG, rows: MAZ2_D, cols: MAZ2_D });
    m.push({ off: bo + BLK_OFF_W2, rows: MAZ2_D, cols: MAZ2_D });
    m.push({ off: bo + BLK_OFF_WGU, rows: MAZ2_D, cols: 3 * MAZ2_D });
  }
  m.push({ off: OFF_W_TRUNK, rows: MAZ2_TRUNK_HID, cols: MAZ2_TRUNK_IN });
  m.push({ off: OFF_W_VAL, rows: MAZ2_VAL_OUT, cols: MAZ2_TRUNK_HID });
  m.push({ off: OFF_W_PS1, rows: MAZ2_SLOT_HEAD_HID, cols: MAZ2_SLOT_HEAD_IN });
  m.push({ off: OFF_W_PS2, rows: 2, cols: MAZ2_SLOT_HEAD_HID });
  m.push({ off: OFF_W_PG, rows: MAZ_GLOB_ACTIONS, cols: MAZ2_TRUNK_HID });
  return m;
}

export function parseCoopWeights(json: CoopWeightsJson): CoopWeights {
  if (json.format !== 'MAZ2_INT8') {
    throw new Error(`Expected MAZ2_INT8 weights, got ${json.format}`);
  }
  const params = new Float32Array(MAZ2_PARAM_COUNT);
  const isMat = new Uint8Array(MAZ2_PARAM_COUNT);
  const qbytes = decodeBase64ToUint8(json.q_b64);
  const mats = maz2WeightMatrices();

  let si = 0;
  let qi = 0;
  for (const m of mats) {
    for (let r = 0; r < m.rows; r++) {
      const sc = json.scales[si++];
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
  for (let i = 0; i < MAZ2_PARAM_COUNT; i++) {
    if (!isMat[i]) params[i] = json.biases[bi++];
  }
  return { params };
}

function manhattan(a: number, b: number): number {
  return Math.abs(Math.floor(a / 3) - Math.floor(b / 3)) + Math.abs((a % 3) - (b % 3));
}

function helperDist(hIdx: number, a: number, b: number): number {
  if (a === b) return 0;
  if (hIdx === 3) return 1; // Mekimi Turbo Crawl
  return manhattan(a, b);
}

/**
 * Strictly observable projection of Cooperative GameState.
 * Contains ZERO hidden deck orderings (choreDeck, eventDeck, boxedChores, boxedTools, seed).
 */
export interface CoopObservable {
  roomZones: number[]; // length 9
  roomStates: number[]; // 0=CLEAR, 1=CLUTTERED, 2=BLOCKED
  helperPos: number[]; // length 4
  activeHelper: number;
  turnInRound: number;
  actionsRemaining: number;
  mommyFreeErrandUsed: boolean;
  isSubstep: boolean;
  icSelectedSlot0: number; // -1 if none
  clockRemaining: number;
  clockShieldsCount: number;
  choreRow: { isErrand: boolean; startZone: number; endZone: number }[];
  choreDeckCount: number;
  carriedEndZones: number[][]; // [4] -> list of endZone indices
  readyToolCounts: [number, number, number];
  discardedToolCounts: [number, number, number];
  eventDeckCount: number;
  eventDiscardTypes: number[]; // 0..9 event types
  reshuffleCount: number;
  timeFliesInDeck: boolean;
  everRevealedToolIds: string[];
  unknownToolCountInDeck: number;
  knownToolsInDeck: [number, number, number];
  remainingSlowdownCounts: number[]; // length 7 (EVT 3..9)
  crunchThreshold: number; // -1 for Zero Crunch (always 1 Event/turn)
  cleanHouseToWin: boolean; // true for Clean House (0 Red Blocked rooms required to win)
  seenMissionMask: number; // bitmask of CHORE_DECK indices seen in choreRow/doneChores/carriedErrands
  totalChores: number;
  clockLength: number;
}

const CHORE_ID_TO_IDX: Record<string, number> = Object.fromEntries(
  CHORE_DECK.map((c, idx) => [c.id, idx]),
);

function eventCardToType(ev: EventCard): number {
  if (ev.category === 'TOOL') return TOOL_KIND_TO_IDX[ev.card.kind];
  const s = ev.card;
  if (s.kind === 'SINGLE_ZONE') return 3 + ZONE_TO_IDX[s.zone!];
  if (s.kind === 'DOUBLE_TROUBLE') {
    return s.zones![0] === 'KITCHEN' ? 7 : 8;
  }
  return 9; // TIME_FLIES
}

export function extractCoopObservable(state: GameState): CoopObservable {
  const roomZones = state.rooms.map((r) => ZONE_TO_IDX[r.card.zone]);
  const roomStates = state.rooms.map((r) =>
    r.state === 'CLEAR' ? 0 : r.state === 'CLUTTERED' ? 1 : 2,
  );
  const helperPos = SEAT_ORDER.map((id) => state.helpers[id].slotIndex);
  const readyToolCounts: [number, number, number] = [0, 0, 0];
  for (const t of state.readyTools) readyToolCounts[TOOL_KIND_TO_IDX[t.kind]]++;
  const discardedToolCounts: [number, number, number] = [0, 0, 0];
  const eventDiscardTypes: number[] = [];
  const discardedSlowTypes = [0, 0, 0, 0, 0, 0, 0];
  for (const ev of state.eventDiscard) {
    const et = eventCardToType(ev);
    eventDiscardTypes.push(et);
    if (ev.category === 'TOOL') discardedToolCounts[et]++;
    else discardedSlowTypes[et - 3]++;
  }
  const boxedSlowTypes = [0, 0, 0, 0, 0, 0, 0];
  for (const s of state.boxedSlowDowns) {
    const et = eventCardToType({ category: 'SLOW_DOWN', card: s });
    boxedSlowTypes[et - 3]++;
  }
  // Exact total slow-downs in printed box: K=3, D=4, T=4, U=4, KD=1, TU=1, TF=1
  const totalSlows = [3, 4, 4, 4, 1, 1, 1];
  const remainingSlowdownCounts = totalSlows.map((tot, i) =>
    Math.max(0, tot - discardedSlowTypes[i] - boxedSlowTypes[i]),
  );
  const remSlowSum = remainingSlowdownCounts.reduce((a, b) => a + b, 0);
  const toolsRemainingInDeck = Math.max(0, state.eventDeck.length - remSlowSum);
  const reshuffleCount = state.reshuffleCount ?? 0;
  const knownToolsInDeck: [number, number, number] = [0, 0, 0];
  let unknownToolCountInDeck = toolsRemainingInDeck;
  if (reshuffleCount >= 1) {
    for (const ev of state.eventDeck) {
      if (ev.category === 'TOOL') knownToolsInDeck[TOOL_KIND_TO_IDX[ev.card.kind]]++;
    }
    unknownToolCountInDeck = 0;
  }

  const icSelectedSlot0 =
    state.phase === 'SUBSTEP' &&
    state.pendingSubstep?.kind === 'ICE_COFFEE_PICK' &&
    state.pendingSubstep.selectedSlots.length > 0
      ? state.pendingSubstep.selectedSlots[0]
      : -1;

  // Strictly zero-cheating: only face-up chores (choreRow, doneChores, carriedErrands)
  let seenMissionMask = 0;
  for (const c of state.choreRow) {
    const idx = CHORE_ID_TO_IDX[c.id];
    if (idx !== undefined) seenMissionMask |= 1 << idx;
  }
  for (const c of state.doneChores) {
    const idx = CHORE_ID_TO_IDX[c.id];
    if (idx !== undefined) seenMissionMask |= 1 << idx;
  }
  let carriedCount = 0;
  for (const id of SEAT_ORDER) {
    for (const e of state.helpers[id].carriedErrands) {
      carriedCount++;
      const idx = CHORE_ID_TO_IDX[e.id];
      if (idx !== undefined) seenMissionMask |= 1 << idx;
    }
  }
  const totalChores =
    state.doneChores.length + state.choreRow.length + state.choreDeck.length + carriedCount;

  return {
    roomZones,
    roomStates,
    helperPos,
    activeHelper: HELPER_TO_IDX[state.activeHelperId],
    turnInRound: state.turnInRound,
    actionsRemaining: state.actionsRemaining,
    mommyFreeErrandUsed: state.mommyFreeErrandUsed,
    isSubstep: state.phase === 'SUBSTEP',
    icSelectedSlot0,
    clockRemaining: state.clockRow.filter((c) => !c.flipped).length,
    clockShieldsCount: state.clockShields.length,
    choreRow: state.choreRow.map((c) => ({
      isErrand: c.type === 'ERRAND',
      startZone: ZONE_TO_IDX[c.zone],
      endZone: c.endZone ? ZONE_TO_IDX[c.endZone] : -1,
    })),
    choreDeckCount: state.choreDeck.length,
    carriedEndZones: SEAT_ORDER.map((id) =>
      state.helpers[id].carriedErrands.map((e) => ZONE_TO_IDX[e.endZone!]),
    ),
    readyToolCounts,
    discardedToolCounts,
    eventDeckCount: state.eventDeck.length,
    eventDiscardTypes,
    reshuffleCount,
    timeFliesInDeck: remainingSlowdownCounts[6] > 0,
    everRevealedToolIds: state.everRevealedToolIds ?? state.readyTools.map((t) => t.id),
    unknownToolCountInDeck,
    knownToolsInDeck,
    remainingSlowdownCounts,
    crunchThreshold: -1,
    cleanHouseToWin: true,
    seenMissionMask,
    totalChores,
    clockLength: state.clockRow.length,
  };
}

function computeNextEventTypeProbs(obs: CoopObservable): Float64Array {
  const probs = new Float64Array(10);
  if (obs.eventDeckCount === 0) {
    if (obs.eventDiscardTypes.length === 0) return probs;
    const inv = 1.0 / obs.eventDiscardTypes.length;
    for (const et of obs.eventDiscardTypes) probs[et] += inv;
    return probs;
  }
  const invN = 1.0 / obs.eventDeckCount;
  for (let i = 0; i < 7; i++) {
    if (obs.remainingSlowdownCounts[i] > 0) {
      probs[3 + i] = obs.remainingSlowdownCounts[i] * invN;
    }
  }
  probs[0] += obs.knownToolsInDeck[0] * invN;
  probs[1] += obs.knownToolsInDeck[1] * invN;
  probs[2] += obs.knownToolsInDeck[2] * invN;

  if (obs.unknownToolCountInDeck > 0) {
    const u = [4, 3, 3];
    const revealed = new Set(obs.everRevealedToolIds);
    for (const t of TOOL_DECK) {
      if (revealed.has(t.id)) u[TOOL_KIND_TO_IDX[t.kind]]--;
    }
    u[0] = Math.max(0, u[0]);
    u[1] = Math.max(0, u[1]);
    u[2] = Math.max(0, u[2]);
    const uTot = u[0] + u[1] + u[2];
    if (uTot > 0) {
      const scale = (obs.unknownToolCountInDeck * invN) / uTot;
      probs[0] += u[0] * scale;
      probs[1] += u[1] * scale;
      probs[2] += u[2] * scale;
    }
  }
  return probs;
}

export interface CoopFeatures {
  slotX: Float32Array; // 9 * 32 = 288
  globX: Float32Array; // 144
  roomZones: Uint8Array; // 9
  activeSlot: number; // 0..8
}

export function extractCoopFeatures(
  obs: CoopObservable,
  legalMask: bigint,
  avielLocked = false,
): CoopFeatures {
  const slotX = new Float32Array(9 * MAZ_SLOT_FEAT);
  const globX = new Float32Array(MAZ_GLOB_FEAT);

  const active = obs.activeHelper;
  const aslot = obs.helperPos[active];
  const evProbs = computeNextEventTypeProbs(obs);

  const zoneSdProb = [
    evProbs[3] + evProbs[7] + evProbs[9],
    evProbs[4] + evProbs[7],
    evProbs[5] + evProbs[8],
    evProbs[6] + evProbs[8],
  ];

  const zoneSlots: number[][] = [[], [], [], []];
  for (let sl = 0; sl < 9; sl++) zoneSlots[obs.roomZones[sl]].push(sl);

  const firstClut = [-1, -1, -1, -1];
  const firstClear = [-1, -1, -1, -1];
  const nextHit = [-1, -1, -1, -1];
  const zClear = [0, 0, 0, 0];
  const zClut = [0, 0, 0, 0];
  const zBlk = [0, 0, 0, 0];
  for (let z = 0; z < 4; z++) {
    for (const sl of zoneSlots[z]) {
      const st = obs.roomStates[sl];
      if (st === 0) {
        zClear[z]++;
        if (firstClear[z] < 0) firstClear[z] = sl;
      } else if (st === 1) {
        zClut[z]++;
        if (firstClut[z] < 0) firstClut[z] = sl;
      } else {
        zBlk[z]++;
      }
    }
    nextHit[z] = firstClut[z] >= 0 ? firstClut[z] : firstClear[z];
  }

  const tcInZ = [0, 0, 0, 0];
  const puInZ = [0, 0, 0, 0];
  const activeDelInZ = [0, 0, 0, 0];
  const anyDelInZ = [0, 0, 0, 0];
  const carriedEz = [
    [0, 0, 0, 0],
    [0, 0, 0, 0],
    [0, 0, 0, 0],
    [0, 0, 0, 0],
  ];
  let totalCarried = 0;

  for (const c of obs.choreRow) {
    if (c.isErrand) puInZ[c.startZone]++;
    else tcInZ[c.startZone]++;
  }
  for (let h = 0; h < 4; h++) {
    for (const ez of obs.carriedEndZones[h]) {
      carriedEz[h][ez]++;
      anyDelInZ[ez]++;
      if (h === active) activeDelInZ[ez]++;
      totalCarried++;
    }
  }

  // 1. Per-slot features (9 x 32)
  for (let sl = 0; sl < 9; sl++) {
    const base = sl * MAZ_SLOT_FEAT;
    const st = obs.roomStates[sl];
    const z = obs.roomZones[sl];
    let k = 0;
    slotX[base + k++] = st === 0 ? 1 : 0;
    slotX[base + k++] = st === 1 ? 1 : 0;
    slotX[base + k++] = st === 2 ? 1 : 0;
    slotX[base + k++] = z === 0 ? 1 : 0;
    slotX[base + k++] = z === 1 ? 1 : 0;
    slotX[base + k++] = z === 2 ? 1 : 0;
    slotX[base + k++] = z === 3 ? 1 : 0;
    slotX[base + k++] = sl === 4 ? 1 : 0;
    slotX[base + k++] = sl === 0 || sl === 2 || sl === 6 || sl === 8 ? 1 : 0;
    slotX[base + k++] = ORTHO_COUNT[sl] * 0.25;

    let hcnt = 0;
    for (let h = 0; h < 4; h++) {
      const here = obs.helperPos[h] === sl;
      slotX[base + k++] = here ? 1 : 0;
      if (here) hcnt++;
    }
    slotX[base + k++] = hcnt * 0.25;
    slotX[base + k++] = aslot === sl ? 1 : 0;

    const dAct = helperDist(active, aslot, sl);
    slotX[base + k++] = dAct * 0.25;
    slotX[base + k++] = (legalMask & (1n << BigInt(sl))) !== 0n ? 1 : 0;
    slotX[base + k++] = (ORTHO_MASK[aslot] & (1 << sl)) !== 0 ? 1 : 0;

    const isFc = firstClut[z] === sl;
    const isFcl = firstClear[z] === sl;
    const isNh = nextHit[z] === sl;
    const abbaGuard = isNh && st === 1 && obs.helperPos[0] === sl;
    const willBlock = isNh && st === 1 && obs.helperPos[0] !== sl;
    slotX[base + k++] = isFc ? 1 : 0;
    slotX[base + k++] = isFcl ? 1 : 0;
    slotX[base + k++] = isNh ? 1 : 0;
    slotX[base + k++] = abbaGuard ? 1 : 0;
    slotX[base + k++] = willBlock ? 1 : 0;
    slotX[base + k++] = zoneSdProb[z];

    slotX[base + k++] = tcInZ[z] * 0.333333;
    slotX[base + k++] = puInZ[z] * 0.333333;
    slotX[base + k++] = activeDelInZ[z] * 0.333333;
    slotX[base + k++] = anyDelInZ[z] * 0.25;
    slotX[base + k++] = 0; // z_locked

    slotX[base + k++] = obs.icSelectedSlot0 === sl ? 1 : 0;
    slotX[base + k++] = (legalMask & (1n << BigInt(9 + sl))) !== 0n ? 1 : 0;
  }

  // 2. Global features (112)
  let gi = 0;
  for (let h = 0; h < 4; h++) globX[gi++] = active === h ? 1 : 0;
  globX[gi++] = obs.turnInRound * 0.25;
  globX[gi++] = (5 - obs.turnInRound) * 0.25;
  globX[gi++] = obs.actionsRemaining * 0.5;
  globX[gi++] = active === 2 && !obs.mommyFreeErrandUsed ? 1 : 0;
  globX[gi++] = obs.isSubstep ? 1 : 0;
  globX[gi++] = avielLocked ? 1 : 0;

  const effClock = obs.clockRemaining + obs.clockShieldsCount;
  const inCrunch = obs.crunchThreshold >= 0 && obs.clockRemaining <= obs.crunchThreshold;
  const clockToCrunch =
    obs.crunchThreshold >= 0 ? Math.max(0, obs.clockRemaining - obs.crunchThreshold) : 6;
  const expectedEv = inCrunch ? 2.0 : 1.0;

  globX[gi++] = obs.clockRemaining * 0.1;
  globX[gi++] = obs.clockShieldsCount * 0.333333;
  globX[gi++] = effClock * 0.1;
  globX[gi++] = obs.clockRemaining <= 1 ? 1 : 0;
  globX[gi++] = obs.clockRemaining <= 2 ? 1 : 0;
  globX[gi++] = inCrunch ? 1 : 0;
  globX[gi++] = Math.min(1.0, clockToCrunch / 6.0);
  globX[gi++] = expectedEv * 0.5;

  const mLeft = obs.choreRow.length + obs.choreDeckCount + totalCarried;
  const pace = mLeft / Math.max(1, effClock);
  globX[gi++] = mLeft / 18.0;
  globX[gi++] = obs.choreDeckCount / 14.0;
  globX[gi++] = obs.choreRow.length * 0.25;
  globX[gi++] = totalCarried * 0.125;
  globX[gi++] = Math.min(1.0, pace * 0.2);
  globX[gi++] = obs.choreDeckCount === 0 ? 1 : 0;

  let blkCnt = 0;
  let clutCnt = 0;
  for (let sl = 0; sl < 9; sl++) {
    if (obs.roomStates[sl] === 2) blkCnt++;
    else if (obs.roomStates[sl] === 1) clutCnt++;
  }
  globX[gi++] = blkCnt / 9.0;
  globX[gi++] = clutCnt / 9.0;
  globX[gi++] = blkCnt >= 2 ? 1 : 0;
  globX[gi++] = blkCnt >= 3 ? 1 : 0;
  globX[gi++] = 0; // blk_vs_tax (no Sunset Tax)
  globX[gi++] = 0; // end_of_round_blocked_tax_threshold >= 0
  globX[gi++] = 0; // zone_blocked_lockout
  globX[gi++] = obs.cleanHouseToWin ? 1 : 0; // clean_house_to_win != NONE (NO_BLOCKED = 1.0)

  globX[gi++] = obs.readyToolCounts[0] * 0.25;
  globX[gi++] = obs.readyToolCounts[1] * 0.333333;
  globX[gi++] = obs.readyToolCounts[2] * 0.333333;
  globX[gi++] = obs.discardedToolCounts[0] * 0.25;
  globX[gi++] = obs.discardedToolCounts[1] * 0.333333;
  globX[gi++] = obs.discardedToolCounts[2] * 0.333333;

  const pTf = evProbs[9];
  const pTfTurn = expectedEv > 1.5 && obs.eventDeckCount > 1 ? Math.min(1.0, pTf * 2.0) : pTf;
  globX[gi++] = obs.eventDeckCount / 22.0;
  globX[gi++] = obs.reshuffleCount > 0 ? 1 : 0;
  globX[gi++] = obs.eventDeckCount <= 2 ? 1 : 0;
  globX[gi++] = obs.timeFliesInDeck ? 1 : 0;
  globX[gi++] = pTfTurn;
  globX[gi++] = 0; // top_event_type < 0
  for (let et = 0; et < 10; et++) globX[gi++] = evProbs[et];

  for (let z = 0; z < 4; z++) {
    globX[gi++] = zClear[z] * 0.333333;
    globX[gi++] = zClut[z] * 0.333333;
    globX[gi++] = zBlk[z] * 0.333333;
    globX[gi++] = 0;
    let min1 = 5;
    let min2 = 8;
    for (const sl of zoneSlots[z]) {
      const st = obs.roomStates[sl];
      if (st === 2) continue;
      const da = helperDist(active, aslot, sl);
      const tidyPen = st === 1 && active !== 2 ? 1 : 0;
      if (da + tidyPen < min1) min1 = da + tidyPen;
      const dAll = [
        helperDist(0, obs.helperPos[0], sl),
        helperDist(1, obs.helperPos[1], sl),
        helperDist(2, obs.helperPos[2], sl),
        helperDist(3, obs.helperPos[3], sl),
      ];
      for (let h1 = 0; h1 < 4; h1++) {
        for (let h2 = h1 + 1; h2 < 4; h2++) {
          const pen = st === 1 && h1 !== 1 && h2 !== 1 ? 1 : 0;
          const sum = dAll[h1] + dAll[h2] + pen;
          if (sum < min2) min2 = sum;
        }
      }
    }
    globX[gi++] = Math.min(min1, 5) * 0.2;
    globX[gi++] = Math.min(min2, 8) * 0.125;
  }

  for (let h = 0; h < 4; h++) {
    for (let ez = 0; ez < 4; ez++) {
      globX[gi++] = carriedEz[h][ez] * 0.333333;
    }
  }

  globX[gi++] = 0; // prio_in_row
  globX[gi++] = obs.choreDeckCount === 0 && mLeft <= 3 ? 1 : 0;

  // Active-room direct context (16) -> total 112
  const ast = obs.roomStates[aslot];
  const az = obs.roomZones[aslot];
  globX[gi++] = ast === 0 ? 1 : 0;
  globX[gi++] = ast === 1 ? 1 : 0;
  globX[gi++] = ast === 2 ? 1 : 0;
  for (let z = 0; z < 4; z++) globX[gi++] = az === z ? 1 : 0;
  for (let h = 0; h < 4; h++) globX[gi++] = h !== active && obs.helperPos[h] === aslot ? 1 : 0;
  globX[gi++] = tcInZ[az] > 0 ? 1 : 0;
  let errandEzHere = 0;
  for (const c of obs.choreRow) {
    if (c.isErrand && c.startZone === az) errandEzHere |= 1 << c.endZone;
  }
  for (let ez = 0; ez < 4; ez++) globX[gi++] = (errandEzHere & (1 << ez)) !== 0 ? 1 : 0;

  // 3. Exact Zero-Cheating Card-Counting & Relay/Tempo Features (32) -> 144
  for (let i = 0; i < 4; i++) globX[gi++] = obs.remainingSlowdownCounts[i] * 0.25;
  for (let i = 4; i < 7; i++) globX[gi++] = obs.remainingSlowdownCounts[i];
  globX[gi++] = obs.knownToolsInDeck[0] * 0.25;
  globX[gi++] = obs.knownToolsInDeck[1] * 0.333333;
  globX[gi++] = obs.knownToolsInDeck[2] * 0.333333;
  globX[gi++] = obs.unknownToolCountInDeck * 0.25;

  const unseenTp = [4, 3, 3];
  const revealedSet = new Set(obs.everRevealedToolIds);
  for (const t of TOOL_DECK) {
    if (revealedSet.has(t.id)) unseenTp[TOOL_KIND_TO_IDX[t.kind]]--;
  }
  globX[gi++] = Math.max(0, unseenTp[0]) * 0.25;
  globX[gi++] = Math.max(0, unseenTp[1]) * 0.333333;
  globX[gi++] = Math.max(0, unseenTp[2]) * 0.333333;

  globX[gi++] = obs.eventDiscardTypes.length / 22.0;
  const discTools =
    obs.discardedToolCounts[0] + obs.discardedToolCounts[1] + obs.discardedToolCounts[2];
  globX[gi++] = obs.eventDiscardTypes.length > 0 ? discTools / obs.eventDiscardTypes.length : 0;

  const unseenTc = [0, 0, 0, 0];
  const unseenErr = [0, 0, 0, 0];
  let totalUnseenM = 0;
  for (let c = 0; c < CHORE_DECK.length; c++) {
    if ((obs.seenMissionMask & (1 << c)) !== 0) continue;
    totalUnseenM++;
    const card = CHORE_DECK[c];
    const sz = ZONE_TO_IDX[card.zone];
    if (card.type === 'ERRAND') unseenErr[sz]++;
    else unseenTc[sz]++;
  }
  const mScale = totalUnseenM > 0 ? (obs.choreDeckCount / totalUnseenM) * 0.25 : 0;
  for (let z = 0; z < 4; z++) globX[gi++] = unseenTc[z] * mScale;
  for (let z = 0; z < 4; z++) globX[gi++] = unseenErr[z] * mScale;

  const actionsLeftRound = obs.actionsRemaining + (4 - obs.turnInRound) * 2;
  globX[gi++] = actionsLeftRound * 0.125;
  globX[gi++] = obs.turnInRound <= 3 ? 1 : 0;
  globX[gi++] = obs.turnInRound <= 4 ? 1 : 0;
  globX[gi++] = obs.roomStates[obs.helperPos[0]] === 1 ? 1 : 0;

  let canDelNow = false;
  const effAp = obs.actionsRemaining + (active === 2 && !obs.mommyFreeErrandUsed ? 1 : 0);
  for (const ez of obs.carriedEndZones[active]) {
    for (const sl of zoneSlots[ez]) {
      const st = obs.roomStates[sl];
      if (st === 2) continue;
      const cost = helperDist(active, aslot, sl) + (st === 1 && active !== 2 ? 1 : 0) + 1;
      if (cost <= effAp) {
        canDelNow = true;
        break;
      }
    }
    if (canDelNow) break;
  }
  globX[gi++] = canDelNow ? 1 : 0;

  let bestRelay = 6;
  for (let h = 0; h < 4; h++) {
    if (obs.carriedEndZones[h].length === 0) continue;
    for (const ez of obs.carriedEndZones[h]) {
      for (let m = 0; m < 4; m++) {
        if (m === h) continue;
        const meet = Math.min(
          helperDist(h, obs.helperPos[h], obs.helperPos[m]),
          helperDist(m, obs.helperPos[m], obs.helperPos[h]),
        );
        let bestDest = 5;
        for (const sl of zoneSlots[ez]) {
          if (obs.roomStates[sl] === 2) continue;
          const d = helperDist(m, obs.helperPos[m], sl);
          if (d < bestDest) bestDest = d;
        }
        const tot = meet + bestDest;
        if (tot < bestRelay) bestRelay = tot;
      }
    }
  }
  globX[gi++] = Math.min(bestRelay, 6) / 6.0;
  globX[gi++] = obs.totalChores / 18.0;
  globX[gi++] = obs.clockLength / 7.0;

  return {
    slotX,
    globX,
    roomZones: Uint8Array.from(obs.roomZones),
    activeSlot: aslot,
  };
}

function sigmoid(x: number): number {
  if (x >= 0) {
    const z = Math.exp(-x);
    return 1 / (1 + z);
  }
  const z = Math.exp(x);
  return z / (1 + z);
}

function rmsNormInto(
  x: Float32Array,
  xOff: number,
  params: Float32Array,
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
  const invRms = 1.0 / Math.sqrt(ss / D + MAZ2_RMS_EPS);
  for (let i = 0; i < D; i++) {
    out[outOff + i] = x[xOff + i] * invRms * params[gOff + i];
  }
}

function forwardTrunk(
  p: Float32Array,
  feat: CoopFeatures,
): { H: Float32Array; trunkH: Float32Array } {
  const D = MAZ2_D;
  const inv9 = 1 / 9;

  const zoneCounts = [0, 0, 0, 0];
  for (let sl = 0; sl < 9; sl++) zoneCounts[feat.roomZones[sl] & 3]++;

  let H = new Float32Array(9 * D);
  for (let sl = 0; sl < 9; sl++) {
    const xBase = sl * MAZ_SLOT_FEAT;
    const hBase = sl * D;
    for (let o = 0; o < D; o++) {
      let s = p[OFF_B_SLOT + o];
      const row = OFF_W_SLOT + o * MAZ_SLOT_FEAT;
      for (let i = 0; i < MAZ_SLOT_FEAT; i++) s += p[row + i] * feat.slotX[xBase + i];
      H[hBase + o] = s > 0 ? s : 0;
    }
  }

  let g = new Float32Array(D);
  for (let o = 0; o < D; o++) {
    let s = p[OFF_B_GLOB + o];
    const row = OFF_W_GLOB + o * MAZ_GLOB_FEAT;
    for (let i = 0; i < MAZ_GLOB_FEAT; i++) s += p[row + i] * feat.globX[i];
    g[o] = s > 0 ? s : 0;
  }

  let HNext = new Float32Array(9 * D);
  let gNext = new Float32Array(D);
  const zMean = new Float32Array(4 * D);
  const gProj = new Float32Array(D);
  const cat = new Float32Array(3 * D);
  const z1 = new Float32Array(D);
  const resS = new Float32Array(D);
  const gPool = new Float32Array(3 * D);
  const resG = new Float32Array(D);

  for (let b = 0; b < MAZ2_BLOCKS; b++) {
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
      const zOff = (feat.roomZones[sl] & 3) * D;
      const hOff = sl * D;
      for (let i = 0; i < D; i++) zMean[zOff + i] += H[hOff + i];
    }
    for (let z = 0; z < 4; z++) {
      if (zoneCounts[z] > 0) {
        const invZc = 1 / zoneCounts[z];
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
      const zOff = (feat.roomZones[sl] & 3) * D;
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

  const trunkIn = new Float32Array(MAZ2_TRUNK_IN);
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
  const asl = feat.activeSlot >= 0 && feat.activeSlot < 9 ? feat.activeSlot : 0;
  const aslOff = asl * D;
  for (let i = 0; i < D; i++) trunkIn[3 * D + i] = H[aslOff + i];

  const trunkH = new Float32Array(MAZ2_TRUNK_HID);
  for (let o = 0; o < MAZ2_TRUNK_HID; o++) {
    let s = p[OFF_B_TRUNK + o];
    const row = OFF_W_TRUNK + o * MAZ2_TRUNK_IN;
    for (let i = 0; i < MAZ2_TRUNK_IN; i++) s += p[row + i] * trunkIn[i];
    trunkH[o] = s > 0 ? s : 0;
  }

  return { H, trunkH };
}

export function evalCoopBoth(
  weights: CoopWeights,
  feat: CoopFeatures,
): { value: number; logits: Float32Array } {
  const p = weights.params;
  const { H, trunkH } = forwardTrunk(p, feat);

  let vLogit = p[OFF_B_VAL];
  for (let i = 0; i < MAZ2_TRUNK_HID; i++) vLogit += p[OFF_W_VAL + i] * trunkH[i];
  const value = sigmoid(vLogit);

  const logits = new Float32Array(MAZ_NUM_ACTIONS);
  const hPart = new Float32Array(MAZ2_SLOT_HEAD_HID);
  for (let k = 0; k < MAZ2_SLOT_HEAD_HID; k++) {
    let s = p[OFF_B_PS1 + k];
    const w1h = OFF_W_PS1 + k * MAZ2_SLOT_HEAD_IN + MAZ2_D;
    for (let i = 0; i < MAZ2_TRUNK_HID; i++) s += p[w1h + i] * trunkH[i];
    hPart[k] = s;
  }

  for (let sl = 0; sl < 9; sl++) {
    const esOff = sl * MAZ2_D;
    let s0 = p[OFF_B_PS2];
    let s1 = p[OFF_B_PS2 + 1];
    for (let k = 0; k < MAZ2_SLOT_HEAD_HID; k++) {
      let pre = hPart[k];
      const w1e = OFF_W_PS1 + k * MAZ2_SLOT_HEAD_IN;
      for (let i = 0; i < MAZ2_D; i++) pre += p[w1e + i] * H[esOff + i];
      const a = pre > 0 ? pre : 0;
      s0 += p[OFF_W_PS2 + k] * a;
      s1 += p[OFF_W_PS2 + MAZ2_SLOT_HEAD_HID + k] * a;
    }
    logits[sl] = s0;
    logits[9 + sl] = s1;
  }

  for (let a = 0; a < MAZ_GLOB_ACTIONS; a++) {
    let s = p[OFF_B_PG + a];
    const row = OFF_W_PG + a * MAZ2_TRUNK_HID;
    for (let i = 0; i < MAZ2_TRUNK_HID; i++) s += p[row + i] * trunkH[i];
    logits[18 + a] = s;
  }

  return { value, logits };
}

export function evalCoopValue(weights: CoopWeights, feat: CoopFeatures): number {
  const p = weights.params;
  const { trunkH } = forwardTrunk(p, feat);
  let vLogit = p[OFF_B_VAL];
  for (let i = 0; i < MAZ2_TRUNK_HID; i++) vLogit += p[OFF_W_VAL + i] * trunkH[i];
  return sigmoid(vLogit);
}

export function evalCoopPolicyLogits(weights: CoopWeights, feat: CoopFeatures): Float32Array {
  return evalCoopBoth(weights, feat).logits;
}

export interface CoopActionMapping {
  canonicalAction: number; // 0..63
  label: string;
  apply: (s: GameState) => GameState;
}

export function getCoopCanonicalActions(state: GameState): {
  actions: CoopActionMapping[];
  legalMask: bigint;
} {
  const actions: CoopActionMapping[] = [];
  let mask = 0n;
  const seen = new Set<number>();
  const add = (ca: number, label: string, apply: (s: GameState) => GameState) => {
    if (seen.has(ca)) return;
    seen.add(ca);
    mask |= 1n << BigInt(ca);
    actions.push({ canonicalAction: ca, label, apply });
  };

  if (state.phase === 'SUBSTEP' && state.pendingSubstep) {
    const sub = state.pendingSubstep;
    if (sub.kind === 'ICE_COFFEE_PICK') {
      for (const sl of sub.eligibleSlots) {
        if (sub.selectedSlots.includes(sl)) continue;
        add(9 + sl, `Ice Coffee: clear ${state.rooms[sl].card.name}`, (s) => {
          const s1 = applySubstepChoice(s, { type: 'TOGGLE_ICE_COFFEE_SLOT', slotIndex: sl });
          if (
            s1.phase === 'SUBSTEP' &&
            s1.pendingSubstep?.kind === 'ICE_COFFEE_PICK' &&
            s1.pendingSubstep.selectedSlots.length >= 2
          ) {
            return applySubstepChoice(s1, { type: 'CONFIRM_ICE_COFFEE' });
          }
          return s1;
        });
      }
      if (sub.selectedSlots.length > 0) {
        add(18, 'Confirm Ice Coffee Boost', (s) =>
          applySubstepChoice(s, { type: 'CONFIRM_ICE_COFFEE' }),
        );
      }
    } else if (sub.kind === 'SNACK_SUMMONS_PICK') {
      for (const hid of sub.eligibleHelpers) {
        add(26 + HELPER_TO_IDX[hid], `Summon ${HELPER_DEFS[hid].name}`, (s) =>
          applySubstepChoice(s, { type: 'PICK_SNACK_HELPER', helperId: hid }),
        );
      }
    }
    return { actions, legalMask: mask };
  }

  if (state.phase !== 'TURN') return { actions, legalMask: mask };

  for (const m of getLegalMoves(state)) {
    const roomName = state.rooms[m.targetSlot].card.name;
    const moveLabel =
      m.kind === 'TURBO_CRAWL'
        ? `Turbo Crawl to ${roomName} (1 Action)`
        : `Walk to ${roomName} (1 Action)`;
    add(m.targetSlot, moveLabel, (s) => applyMove(s, m.targetSlot));
  }

  const { legal } = getActionEvaluation(state);
  for (const cand of legal) {
    if (cand.type === 'TIDY_CLUTTERED' || cand.type === 'TIDY_BLOCKED') {
      add(19, cand.label, (s) => applyAction(s, cand.id));
    } else if (cand.type === 'TEAM_CHORE') {
      add(20, cand.label, (s) => applyAction(s, cand.id));
    } else if (cand.type === 'PICK_UP_ERRAND') {
      const ch = state.choreRow.find((c) => c.id === cand.choreId);
      if (ch?.endZone) add(21 + ZONE_TO_IDX[ch.endZone], cand.label, (s) => applyAction(s, cand.id));
    } else if (cand.type === 'DELIVER_ERRAND') {
      add(25, cand.label, (s) => applyAction(s, cand.id));
    } else if (cand.type === 'USE_ICE_COFFEE') {
      const eligible = state.rooms.filter((r) => r.state === 'CLUTTERED').map((r) => r.slotIndex);
      for (const sl of eligible) {
        add(9 + sl, `Ice Coffee → ${state.rooms[sl].card.name}`, (s) => {
          const s1 = applyAction(s, cand.id);
          const s2 = applySubstepChoice(s1, { type: 'TOGGLE_ICE_COFFEE_SLOT', slotIndex: sl });
          if (eligible.length === 1) {
            return applySubstepChoice(s2, { type: 'CONFIRM_ICE_COFFEE' });
          }
          return s2;
        });
      }
    } else if (cand.type === 'USE_SNACK_SUMMONS') {
      const slot = state.helpers[state.activeHelperId].slotIndex;
      for (const hid of SEAT_ORDER) {
        if (hid === state.activeHelperId || state.helpers[hid].slotIndex === slot) continue;
        add(26 + HELPER_TO_IDX[hid], `Snack Summons → ${HELPER_DEFS[hid].name}`, (s) => {
          const s1 = applyAction(s, cand.id);
          return applySubstepChoice(s1, { type: 'PICK_SNACK_HELPER', helperId: hid });
        });
      }
    } else if (cand.type === 'USE_EARLY_PREP') {
      add(30, cand.label, (s) => applyAction(s, cand.id));
    } else if (cand.type === 'GIVE_ERRAND' && cand.targetHelperId && cand.choreId) {
      const ch = state.helpers[state.activeHelperId].carriedErrands.find((c) => c.id === cand.choreId);
      if (ch?.endZone) {
        const ca = 32 + HELPER_TO_IDX[cand.targetHelperId] * 4 + ZONE_TO_IDX[ch.endZone];
        add(ca, cand.label, (s) => applyAction(s, cand.id));
      }
    } else if (cand.type === 'TAKE_ERRAND' && cand.targetHelperId && cand.choreId) {
      const ch = state.helpers[cand.targetHelperId].carriedErrands.find((c) => c.id === cand.choreId);
      if (ch?.endZone) {
        const ca = 48 + HELPER_TO_IDX[cand.targetHelperId] * 4 + ZONE_TO_IDX[ch.endZone];
        add(ca, cand.label, (s) => applyAction(s, cand.id));
      }
    }
  }

  add(31, 'End Turn Actions', (s) => applyEndTurnActions(s));
  return { actions, legalMask: mask };
}

/**
 * Determinize hidden decks strictly from observable state (zero-cheating!).
 */
function determinizeCoopState(state: GameState, rng: () => number): GameState {
  // 1. Unseen missions = choreDeck + boxedChores shuffled randomly
  const unseenMissions = shuffleWithRng([...state.choreDeck, ...state.boxedChores], rng);
  const choreDeck = unseenMissions.slice(0, state.choreDeck.length);
  const boxedChores = unseenMissions.slice(state.choreDeck.length);

  // 2. Unseen events = shuffle hidden eventDeck (and swap unseen tools randomly with boxedTools)
  const revealed = new Set(state.everRevealedToolIds ?? state.readyTools.map((t) => t.id));
  const unseenToolsPool: ToolCardDef[] = [];
  const deckSlows: EventCard[] = [];
  const deckKnownTools: EventCard[] = [];
  let unknownToolsInDeck = 0;

  for (const ev of state.eventDeck) {
    if (ev.category === 'SLOW_DOWN') deckSlows.push(ev);
    else if (revealed.has(ev.card.id)) deckKnownTools.push(ev);
    else {
      unseenToolsPool.push(ev.card);
      unknownToolsInDeck++;
    }
  }
  const knownBoxedTools: ToolCardDef[] = [];
  for (const t of state.boxedTools) {
    if (revealed.has(t.id)) knownBoxedTools.push(t);
    else unseenToolsPool.push(t);
  }
  const shuffledUnseenTools = shuffleWithRng(unseenToolsPool, rng);
  const detDeckTools = shuffledUnseenTools
    .slice(0, unknownToolsInDeck)
    .map((card): EventCard => ({ category: 'TOOL', card }));
  const detBoxedTools = [...knownBoxedTools, ...shuffledUnseenTools.slice(unknownToolsInDeck)];
  const eventDeck = shuffleWithRng([...deckSlows, ...deckKnownTools, ...detDeckTools], rng);

  return {
    ...state,
    seed: Math.floor(rng() * 1_000_000) + 1,
    choreDeck,
    boxedChores,
    eventDeck,
    boxedTools: detBoxedTools,
  };
}

function advanceCoopEventsIfNeeded(state: GameState): GameState {
  let cur = state;
  let guard = 0;
  while ((cur.phase === 'EVENT_READY' || cur.phase === 'EVENT_RESOLVED') && guard++ < 8) {
    cur = cur.phase === 'EVENT_READY' ? resolveEventFlip(cur) : advanceAfterEvent(cur);
  }
  return cur;
}

export interface CoopSearchResult {
  bestCanonicalAction: number;
  label: string;
  reason: string;
  winProb: number;
  simulations: number;
  topAlternatives: { canonicalAction: number; label: string; visits: number; q: number }[];
}

function formatMissionInRoom(chore: ChoreCardDef, roomName: string): string {
  const zoneName = ZONE_META[chore.zone].shortName;
  const normTitle = chore.title.toLowerCase();
  const normRoom = roomName.replace(/^The\s+/i, '').toLowerCase();
  return normTitle.includes(normRoom)
    ? `"${chore.title}"`
    : `the ${zoneName} Mission "${chore.title}" (any ${zoneName} room works)`;
}

function getPlannedFollowUpAction(
  afterMove: GameState,
  weights: CoopWeights,
): number | null {
  if (afterMove.phase !== 'TURN') return null;
  const cand = getCoopCanonicalActions(afterMove);
  const nonEnd = cand.actions.filter((a) => a.canonicalAction !== 31);
  if (nonEnd.length === 0) return null;
  const obs = extractCoopObservable(afterMove);
  const feat = extractCoopFeatures(obs, cand.legalMask);
  const logits = evalCoopPolicyLogits(weights, feat);
  let bestCa = 31;
  let bestL = -1e30;
  for (const a of cand.actions) {
    if (logits[a.canonicalAction] > bestL) {
      bestL = logits[a.canonicalAction];
      bestCa = a.canonicalAction;
    }
  }
  return bestCa;
}

export function explainCoopSuggestion(
  state: GameState,
  canonicalAction: number,
  plannedNextAction: number | null = null,
): string {
  const activeId = state.activeHelperId;
  const activeName = HELPER_DEFS[activeId].name;
  const curSlot = state.helpers[activeId].slotIndex;
  const curRoom = state.rooms[curSlot];

  if (canonicalAction >= 0 && canonicalAction <= 8) {
    const dst = state.rooms[canonicalAction];
    const dstZone = dst.card.zone;
    const dstZoneName = ZONE_META[dstZone].shortName;
    const dstMates = SEAT_ORDER.filter(
      (hid) => hid !== activeId && state.helpers[hid].slotIndex === canonicalAction,
    );
    const usableByActive =
      dst.state === 'CLEAR' || (dst.state === 'CLUTTERED' && activeId === 'MOMMY');
    const usableTeamChore =
      dst.state === 'CLEAR' ||
      (dst.state === 'CLUTTERED' && (activeId === 'NAEL' || dstMates.includes('NAEL')));

    const deliverErrand = state.helpers[activeId].carriedErrands.find((e) => e.endZone === dstZone);
    const teamChore = state.choreRow.find((c) => c.type === 'TEAM_CHORE' && c.zone === dstZone);
    const pickupErrand = state.choreRow.find((c) => c.type === 'ERRAND' && c.zone === dstZone);

    // 1. When the neural net plans an immediate same-turn follow-up action, explain THAT exact plan!
    if (plannedNextAction !== null && plannedNextAction !== 31) {
      if (plannedNextAction === 19) {
        if (dst.state === 'BLOCKED') {
          if (isAllChoresDone(state) && countBlockedRooms(state) === 1) {
            return activeId === 'ABBA'
              ? `uses Abba’s Solo Cleanup to clear the final Red Blocked room (${dst.card.name}) next for an instant Clean House win!`
              : `joins ${HELPER_DEFS[dstMates[0]].name} to clear the final Red Blocked room (${dst.card.name}) next for an instant Clean House win!`;
          }
          return activeId === 'ABBA'
            ? `uses Abba’s Solo Cleanup to unblock ${dst.card.name} next.`
            : `joins ${HELPER_DEFS[dstMates[0]].name} in ${dst.card.name} to unblock it together next.`;
        }
        return `steps into ${dst.card.name} to tidy it clear on the next action.`;
      }
      if (plannedNextAction === 20 && teamChore && dstMates.length > 0 && usableTeamChore) {
        return `joins ${HELPER_DEFS[dstMates[0]].name} in ${dst.card.name} to finish ${formatMissionInRoom(teamChore, dst.card.name)} next.`;
      }
      if (plannedNextAction >= 21 && plannedNextAction <= 24) {
        const endZone = (['KITCHEN', 'DOWNSTAIRS', 'TABLE', 'UPSTAIRS'] as ZoneId[])[
          plannedNextAction - 21
        ];
        const exactErr =
          state.choreRow.find(
            (c) => c.type === 'ERRAND' && c.zone === dstZone && c.endZone === endZone,
          ) ?? pickupErrand;
        if (exactErr) {
          return `steps into ${dst.card.name} to pick up ${formatMissionInRoom(exactErr, dst.card.name)} (for ${ZONE_META[endZone].shortName}) next.`;
        }
      }
      if (plannedNextAction === 25 && deliverErrand) {
        return `steps into ${dst.card.name} (${dstZoneName}) to deliver "${deliverErrand.title}" next.`;
      }
      if (plannedNextAction >= 0 && plannedNextAction <= 8 && plannedNextAction !== canonicalAction) {
        const dst2 = state.rooms[plannedNextAction];
        const dst2Zone = dst2.card.zone;
        const dst2ZoneName = ZONE_META[dst2Zone].shortName;
        const dst2Mates = SEAT_ORDER.filter(
          (hid) => hid !== activeId && state.helpers[hid].slotIndex === plannedNextAction,
        );
        const dst2UsableActive =
          dst2.state === 'CLEAR' || (dst2.state === 'CLUTTERED' && activeId === 'MOMMY');
        const dst2UsableTeam =
          dst2.state === 'CLEAR' ||
          (dst2.state === 'CLUTTERED' && (activeId === 'NAEL' || dst2Mates.includes('NAEL')));
        const dst2Deliver = state.helpers[activeId].carriedErrands.find(
          (e) => e.endZone === dst2Zone,
        );
        const dst2TeamChore = state.choreRow.find(
          (c) => c.type === 'TEAM_CHORE' && c.zone === dst2Zone,
        );
        const dst2Pickup = state.choreRow.find((c) => c.type === 'ERRAND' && c.zone === dst2Zone);

        if (dst2.state === 'BLOCKED' && (activeId === 'ABBA' || dst2Mates.length > 0)) {
          return `walks through ${dst.card.name} on the way to Red Blocked ${dst2.card.name}.`;
        }
        if (dst2Deliver && dst2UsableActive) {
          return `walks through ${dst.card.name} toward ${dst2.card.name} (${dst2ZoneName}) to deliver "${dst2Deliver.title}".`;
        }
        if (dst2TeamChore && dst2Mates.length > 0 && dst2UsableTeam) {
          return `walks through ${dst.card.name} to join ${HELPER_DEFS[dst2Mates[0]].name} in ${dst2.card.name} for ${formatMissionInRoom(dst2TeamChore, dst2.card.name)}.`;
        }
        if (dst2Pickup && dst2UsableActive) {
          return `walks through ${dst.card.name} toward ${dst2.card.name} (${dst2ZoneName}) to pick up ${formatMissionInRoom(dst2Pickup, dst2.card.name)}.`;
        }
        if (dst2.state === 'CLUTTERED' && activeId === 'ABBA') {
          return `walks through ${dst.card.name} to reach Cluttered ${dst2.card.name} (for Clutter Guard or tidying).`;
        }
        return `walks through ${dst.card.name} on the way to ${dst2.card.name} (${dst2ZoneName}).`;
      }
      if (plannedNextAction >= 26 && plannedNextAction <= 29) {
        const mateName = HELPER_DEFS[SEAT_ORDER[plannedNextAction - 26]].name;
        return `steps into ${dst.card.name} so you can pull ${mateName} here with Snack Summons next.`;
      }
      if (plannedNextAction >= 9 && plannedNextAction <= 17) {
        const icRoom = state.rooms[plannedNextAction - 9].card.name;
        return `positions ${activeName} in ${dst.card.name} before playing Ice Coffee Boost on ${icRoom}.`;
      }
      if (plannedNextAction === 30) {
        return `positions ${activeName} in ${dst.card.name} before placing Cousin Aviel on the Clock.`;
      }
      if (plannedNextAction >= 32 && plannedNextAction < 64) {
        const idx = plannedNextAction >= 48 ? plannedNextAction - 48 : plannedNextAction - 32;
        const mateName = HELPER_DEFS[SEAT_ORDER[Math.floor(idx / 4)]].name;
        return `joins ${mateName} in ${dst.card.name} for a free Errand handoff next.`;
      }
    }

    // 2. Turn-ending or setup move: state only strictly verified facts about dst (never guess unrelated rooms!).
    if (dst.state === 'CLUTTERED' && activeId === 'ABBA') {
      return `parks Abba in Cluttered ${dst.card.name} so Clutter Guard stops Slow-Downs from flipping it Blocked.`;
    }
    if (dst.state === 'BLOCKED' && (activeId === 'ABBA' || dstMates.length > 0)) {
      return `positions ${activeName} in Red Blocked ${dst.card.name} to help unblock it on an upcoming turn.`;
    }
    if (teamChore && dstMates.length > 0 && usableTeamChore) {
      return `joins ${HELPER_DEFS[dstMates[0]].name} in ${dst.card.name} so ${formatMissionInRoom(teamChore, dst.card.name)} is ready for the next turn.`;
    }
    if (deliverErrand && usableByActive) {
      return `positions ${activeName} in ${dst.card.name} (${dstZoneName}) to deliver "${deliverErrand.title}" on the next turn.`;
    }
    if (pickupErrand && usableByActive) {
      return `positions ${activeName} in ${dst.card.name} (${dstZoneName}) to pick up ${formatMissionInRoom(pickupErrand, dst.card.name)} next turn.`;
    }
    if (teamChore && dst.state !== 'BLOCKED') {
      return `positions ${activeName} in ${dst.card.name} (${dstZoneName}) so a teammate can join for ${formatMissionInRoom(teamChore, dst.card.name)}.`;
    }
    if (isAllChoresDone(state)) {
      return dst.state === 'BLOCKED'
        ? `positions ${activeName} in Red Blocked ${dst.card.name} to clear it for a Clean House win.`
        : `positions ${activeName} in ${dst.card.name} to move toward the remaining Red Blocked room(s) for a Clean House win.`;
    }
    return `positions ${activeName} in ${dst.card.name} (${dstZoneName}) — the AI’s lookahead sees stronger odds from here on upcoming turns.`;
  }

  if (canonicalAction >= 9 && canonicalAction <= 17) {
    const icRoom = state.rooms[canonicalAction - 9].card.name;
    return `uses Ice Coffee Boost to clear Cluttered ${icRoom} before a Slow-Down can flip it Red Blocked.`;
  }
  if (canonicalAction === 18) {
    return 'confirms Ice Coffee Boost to clear the selected Cluttered room(s).';
  }
  if (canonicalAction === 19) {
    if (curRoom.state === 'BLOCKED') {
      if (isAllChoresDone(state)) {
        return countBlockedRooms(state) === 1
          ? `clears the final Red Blocked room (${curRoom.card.name}) for an instant Clean House win!`
          : `unblocks ${curRoom.card.name} toward a Clean House (0 Red Blocked rooms).`;
      }
      return `reopens ${curRoom.card.name} and keeps the house closer to 0 Red Blocked rooms.`;
    }
    return `clears ${curRoom.card.name} so Slow-Downs cannot flip it Blocked next.`;
  }
  if (canonicalAction === 20) {
    const ch = state.choreRow.find((c) => c.type === 'TEAM_CHORE' && c.zone === curRoom.card.zone);
    return ch
      ? `completes ${formatMissionInRoom(ch, curRoom.card.name)} right now toward winning.`
      : 'completes a Team Chore right now toward winning.';
  }
  if (canonicalAction >= 21 && canonicalAction <= 24) {
    const endZone = (['KITCHEN', 'DOWNSTAIRS', 'TABLE', 'UPSTAIRS'] as ZoneId[])[canonicalAction - 21];
    const ch = state.choreRow.find(
      (c) => c.type === 'ERRAND' && c.zone === curRoom.card.zone && c.endZone === endZone,
    );
    return ch
      ? `picks up ${formatMissionInRoom(ch, curRoom.card.name)} so it can be delivered to ${ZONE_META[endZone].shortName}.`
      : `picks up an Errand to deliver to ${ZONE_META[endZone].shortName}.`;
  }
  if (canonicalAction === 25) {
    const err = state.helpers[activeId].carriedErrands.find((e) => e.endZone === curRoom.card.zone);
    return err
      ? `delivers "${err.title}" straight to the Done Pile.`
      : 'delivers a carried Errand straight to the Done Pile.';
  }
  if (canonicalAction >= 26 && canonicalAction <= 29) {
    const mateId = SEAT_ORDER[canonicalAction - 26];
    const mateName = HELPER_DEFS[mateId].name;
    const ch = state.choreRow.find((c) => c.type === 'TEAM_CHORE' && c.zone === curRoom.card.zone);
    if (ch && curRoom.state !== 'BLOCKED') {
      return `pulls ${mateName} into ${curRoom.card.name} so you can finish ${formatMissionInRoom(ch, curRoom.card.name)} together.`;
    }
    if (curRoom.state === 'BLOCKED') {
      return `pulls ${mateName} here so two Helpers can unblock ${curRoom.card.name}.`;
    }
    return `brings ${mateName} directly into ${curRoom.card.name} to save walking actions.`;
  }
  if (canonicalAction === 30) {
    return 'places Cousin Aviel on the Shabbat Clock to absorb the next Clock flip.';
  }
  if (canonicalAction === 31) {
    return state.actionsRemaining === 0
      ? 'wraps up the turn cleanly and moves to the Event flip.'
      : 'holds position and moves on to the Event flip.';
  }
  if (canonicalAction >= 32 && canonicalAction < 48) {
    const idx = canonicalAction - 32;
    const mateName = HELPER_DEFS[SEAT_ORDER[Math.floor(idx / 4)]].name;
    const endZone = (['KITCHEN', 'DOWNSTAIRS', 'TABLE', 'UPSTAIRS'] as ZoneId[])[idx % 4];
    return `hands off the ${ZONE_META[endZone].shortName} Errand to ${mateName} for free to speed up delivery.`;
  }
  if (canonicalAction >= 48 && canonicalAction < 64) {
    const idx = canonicalAction - 48;
    const mateName = HELPER_DEFS[SEAT_ORDER[Math.floor(idx / 4)]].name;
    const endZone = (['KITCHEN', 'DOWNSTAIRS', 'TABLE', 'UPSTAIRS'] as ZoneId[])[idx % 4];
    return `takes the ${ZONE_META[endZone].shortName} Errand from ${mateName} for free so ${activeName} can deliver it faster.`;
  }
  return 'gives the family the strongest odds on the next few turns.';
}

interface MctsEdge {
  action: number;
  prior: number;
  visits: number;
  valueSum: number;
}

/**
 * Zero-cheating determinized IS-MCTS powered by MAZ1 neural networks.
 */
export function searchCoopBestAction(
  state: GameState,
  weights: CoopWeights,
  simulations = 150,
  seed = 12345,
): CoopSearchResult {
  const rng = mulberry32(seed);
  const rawRootCand = getCoopCanonicalActions(state);
  // Prevent Free Handoff (32..63) ping-pong loops on the same turn when the previous action was already a Free Handoff
  const lastLog = state.log[state.log.length - 1];
  const justDidHandoff =
    Boolean(lastLog) &&
    lastLog.round === state.round &&
    lastLog.turn === state.totalTurns &&
    lastLog.helperId === state.activeHelperId &&
    lastLog.message.startsWith('Free Handoff:');
  const filteredActions = justDidHandoff
    ? rawRootCand.actions.filter((a) => a.canonicalAction < 32)
    : rawRootCand.actions;
  const rootCand = {
    actions: filteredActions.length > 0 ? filteredActions : rawRootCand.actions,
    legalMask: rawRootCand.legalMask,
  };
  if (rootCand.actions.length === 0) {
    return {
      bestCanonicalAction: 31,
      label: 'End Turn Actions',
      reason: explainCoopSuggestion(state, 31),
      winProb: 0.5,
      simulations: 0,
      topAlternatives: [],
    };
  }

  const rootObs = extractCoopObservable(state);
  const rootFeat = extractCoopFeatures(rootObs, rootCand.legalMask);
  const { value: rootVal, logits: rootLogits } = evalCoopBoth(weights, rootFeat);

  // Softmax over legal root actions
  let maxL = -1e30;
  for (const a of rootCand.actions) {
    if (rootLogits[a.canonicalAction] > maxL) maxL = rootLogits[a.canonicalAction];
  }
  let sumE = 0;
  const edges: MctsEdge[] = rootCand.actions.map((a) => {
    const e = Math.exp(Math.max(-30, rootLogits[a.canonicalAction] - maxL));
    sumE += e;
    return { action: a.canonicalAction, prior: e, visits: 0, valueSum: 0 };
  });
  for (const e of edges) e.prior /= sumE || 1;

  const cPuct = 1.4;
  const maxRolloutSteps = 3;

  for (let sim = 0; sim < simulations; sim++) {
    // Select root edge via PUCT
    const totalN = sim + 1;
    const sqrtN = Math.sqrt(totalN);
    let bestEdge = edges[0];
    let bestScore = -1e30;
    for (const e of edges) {
      const q = e.visits > 0 ? e.valueSum / e.visits : rootVal;
      const u = cPuct * e.prior * (sqrtN / (1 + e.visits));
      if (q + u > bestScore) {
        bestScore = q + u;
        bestEdge = e;
      }
    }

    // Determinize hidden world and apply chosen root action
    let cur = determinizeCoopState(state, rng);
    const actMap = getCoopCanonicalActions(cur).actions.find(
      (a) => a.canonicalAction === bestEdge.action,
    );
    if (!actMap) {
      bestEdge.visits++;
      bestEdge.valueSum += rootVal;
      continue;
    }
    cur = advanceCoopEventsIfNeeded(actMap.apply(cur));

    // Short policy-guided rollout then NN value leaf evaluation
    for (let d = 0; d < maxRolloutSteps; d++) {
      if (cur.phase === 'WON' || cur.phase === 'LOST') break;
      const stepCand = getCoopCanonicalActions(cur);
      if (stepCand.actions.length === 0) break;
      const obs = extractCoopObservable(cur);
      const feat = extractCoopFeatures(obs, stepCand.legalMask);
      const logits = evalCoopPolicyLogits(weights, feat);
      let chosen = stepCand.actions[0];
      let bestL = -1e30;
      for (const a of stepCand.actions) {
        if (logits[a.canonicalAction] > bestL) {
          bestL = logits[a.canonicalAction];
          chosen = a;
        }
      }
      cur = advanceCoopEventsIfNeeded(chosen.apply(cur));
    }

    let leafV: number;
    if (cur.phase === 'WON') leafV = 1.0;
    else if (cur.phase === 'LOST') leafV = 0.0;
    else {
      const leafCand = getCoopCanonicalActions(cur);
      const leafFeat = extractCoopFeatures(extractCoopObservable(cur), leafCand.legalMask);
      leafV = evalCoopValue(weights, leafFeat);
    }

    bestEdge.visits++;
    bestEdge.valueSum += leafV;
  }

  edges.sort((a, b) => b.visits - a.visits || b.valueSum / (b.visits || 1) - a.valueSum / (a.visits || 1));
  const best = edges[0];
  const labelMap = new Map(rootCand.actions.map((a) => [a.canonicalAction, a.label]));
  let plannedNextAction: number | null = null;
  if (best.action >= 0 && best.action <= 8) {
    const bestAct = rootCand.actions.find((a) => a.canonicalAction === best.action);
    if (bestAct) {
      plannedNextAction = getPlannedFollowUpAction(bestAct.apply(state), weights);
    }
  }
  return {
    bestCanonicalAction: best.action,
    label: labelMap.get(best.action) ?? 'End Turn Actions',
    reason: explainCoopSuggestion(state, best.action, plannedNextAction),
    winProb: best.visits > 0 ? best.valueSum / best.visits : rootVal,
    simulations,
    topAlternatives: edges.slice(0, 3).map((e) => ({
      canonicalAction: e.action,
      label: labelMap.get(e.action) ?? `Action ${e.action}`,
      visits: e.visits,
      q: e.visits > 0 ? e.valueSum / e.visits : rootVal,
    })),
  };
}

export { CHORE_DECK, SLOW_DOWN_DECK, getOrthogonalNeighbors };
