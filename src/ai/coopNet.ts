import { CHORE_DECK, HELPER_DEFS, SEAT_ORDER, SLOW_DOWN_DECK, TOOL_DECK, ZONE_META } from '../data/cards';
import { getActionEvaluation } from '../engine/actions';
import { advanceAfterEvent, resolveEventFlip } from '../engine/events';
import { getOrthogonalNeighbors, mulberry32, shuffleWithRng } from '../engine/helpers';
import { getLegalMoves } from '../engine/movement';
import { applyAction, applyEndTurnActions, applyMove, applySubstepChoice } from '../engine/reducer';
import { EventCard, GameState, HelperId, ToolCardDef, ZoneId } from '../engine/types';

export interface CoopWeightsJson {
  format: string;
  value: number[];
  policy: number[];
}

export interface CoopWeights {
  value: Float32Array;
  policy: Float32Array;
}

export const MAZ_SLOT_FEAT = 32;
export const MAZ_GLOB_FEAT = 112;
export const MAZ_SLOT_HID = 24;
export const MAZ_POOL_DIM = 48;
export const MAZ_TRUNK_IN = 160;
export const MAZ_HID1 = 64;
export const MAZ_HID2 = 32;
export const MAZ_SLOT_HEAD_IN = 56;
export const MAZ_SLOT_HEAD_HID = 16;
export const MAZ_NUM_ACTIONS = 64;
export const MAZ_GLOB_ACTIONS = 46;

const OFF_W_SLOT = 0;
const OFF_B_SLOT = 768;
const OFF_W_FC1 = 792;
const OFF_B_FC1 = 11032;
const OFF_W_FC2 = 11096;
const OFF_B_FC2 = 13144;
const OFF_HEAD = 13176;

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

export function parseCoopWeights(json: CoopWeightsJson): CoopWeights {
  if (json.format !== 'MAZ1') {
    throw new Error(`Expected MAZ1 weights, got ${json.format}`);
  }
  return {
    value: Float32Array.from(json.value),
    policy: Float32Array.from(json.policy),
  };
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
  crunchThreshold: number; // 3 for Friday Crunch Only
}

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
  // Before any reshuffle, all tools in deck are unknown from the unseen pool.
  // After a reshuffle, we know exact tool types from everRevealedToolIds vs ready/discard/shields/boxed,
  // or conservatively treat toolsRemainingInDeck as unknown when reshuffleCount === 0.
  const reshuffleCount = state.reshuffleCount ?? 0;
  const knownToolsInDeck: [number, number, number] = [0, 0, 0];
  let unknownToolCountInDeck = toolsRemainingInDeck;
  if (reshuffleCount > 0) {
    // Every tool that was ever in the event deck is now in everRevealedToolIds or still unknown
    unknownToolCountInDeck = toolsRemainingInDeck;
  }

  const icSelectedSlot0 =
    state.phase === 'SUBSTEP' &&
    state.pendingSubstep?.kind === 'ICE_COFFEE_PICK' &&
    state.pendingSubstep.selectedSlots.length > 0
      ? state.pendingSubstep.selectedSlots[0]
      : -1;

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
    crunchThreshold: 3,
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
  globX: Float32Array; // 112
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
  globX[gi++] = 0;
  globX[gi++] = 0;
  globX[gi++] = 0;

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

  return { slotX, globX };
}

function forwardTrunk(
  params: Float32Array,
  feat: CoopFeatures,
): { slotAct: Float32Array; h2: Float32Array } {
  const slotAct = new Float32Array(9 * MAZ_SLOT_HID);
  const meanPool = new Float32Array(MAZ_SLOT_HID);
  const maxPool = new Float32Array(MAZ_SLOT_HID);
  maxPool.fill(-1e30);

  for (let sl = 0; sl < 9; sl++) {
    const xBase = sl * MAZ_SLOT_FEAT;
    const sBase = sl * MAZ_SLOT_HID;
    for (let o = 0; o < MAZ_SLOT_HID; o++) {
      let sum = params[OFF_B_SLOT + o];
      const wOff = OFF_W_SLOT + o * MAZ_SLOT_FEAT;
      for (let i = 0; i < MAZ_SLOT_FEAT; i++) sum += params[wOff + i] * feat.slotX[xBase + i];
      const a = sum > 0 ? sum : 0;
      slotAct[sBase + o] = a;
      meanPool[o] += a;
      if (a > maxPool[o]) maxPool[o] = a;
    }
  }

  const trunkIn = new Float32Array(MAZ_TRUNK_IN);
  const inv9 = 1 / 9;
  for (let o = 0; o < MAZ_SLOT_HID; o++) {
    trunkIn[o] = meanPool[o] * inv9;
    trunkIn[MAZ_SLOT_HID + o] = maxPool[o];
  }
  trunkIn.set(feat.globX, MAZ_POOL_DIM);

  const h1 = new Float32Array(MAZ_HID1);
  for (let o = 0; o < MAZ_HID1; o++) {
    let sum = params[OFF_B_FC1 + o];
    const wOff = OFF_W_FC1 + o * MAZ_TRUNK_IN;
    for (let i = 0; i < MAZ_TRUNK_IN; i++) sum += params[wOff + i] * trunkIn[i];
    h1[o] = sum > 0 ? sum : 0;
  }

  const h2 = new Float32Array(MAZ_HID2);
  for (let o = 0; o < MAZ_HID2; o++) {
    let sum = params[OFF_B_FC2 + o];
    const wOff = OFF_W_FC2 + o * MAZ_HID1;
    for (let i = 0; i < MAZ_HID1; i++) sum += params[wOff + i] * h1[i];
    h2[o] = sum > 0 ? sum : 0;
  }

  return { slotAct, h2 };
}

export function evalCoopValue(weights: CoopWeights, feat: CoopFeatures): number {
  const { h2 } = forwardTrunk(weights.value, feat);
  let sum = weights.value[OFF_HEAD + MAZ_HID2];
  for (let i = 0; i < MAZ_HID2; i++) sum += weights.value[OFF_HEAD + i] * h2[i];
  if (sum >= 0) {
    const z = Math.exp(-sum);
    return 1 / (1 + z);
  }
  const z = Math.exp(sum);
  return z / (1 + z);
}

export function evalCoopPolicyLogits(weights: CoopWeights, feat: CoopFeatures): Float32Array {
  const p = weights.policy;
  const { slotAct, h2 } = forwardTrunk(p, feat);
  const logits = new Float32Array(MAZ_NUM_ACTIONS);

  const offWps1 = OFF_HEAD;
  const offBps1 = offWps1 + 896;
  const offWps2 = offBps1 + 16;
  const offBps2 = offWps2 + 32;
  const offWpg = offBps2 + 2;
  const offBpg = offWpg + 1472;

  const hPart = new Float32Array(MAZ_SLOT_HEAD_HID);
  for (let k = 0; k < MAZ_SLOT_HEAD_HID; k++) {
    let s = p[offBps1 + k];
    const w1h = offWps1 + k * MAZ_SLOT_HEAD_IN + MAZ_SLOT_HID;
    for (let i = 0; i < MAZ_HID2; i++) s += p[w1h + i] * h2[i];
    hPart[k] = s;
  }

  for (let sl = 0; sl < 9; sl++) {
    const esOff = sl * MAZ_SLOT_HID;
    let s0 = p[offBps2];
    let s1 = p[offBps2 + 1];
    for (let k = 0; k < MAZ_SLOT_HEAD_HID; k++) {
      let pre = hPart[k];
      const w1e = offWps1 + k * MAZ_SLOT_HEAD_IN;
      for (let i = 0; i < MAZ_SLOT_HID; i++) pre += p[w1e + i] * slotAct[esOff + i];
      const a = pre > 0 ? pre : 0;
      s0 += p[offWps2 + k] * a;
      s1 += p[offWps2 + MAZ_SLOT_HEAD_HID + k] * a;
    }
    logits[sl] = s0;
    logits[9 + sl] = s1;
  }

  for (let a = 0; a < MAZ_GLOB_ACTIONS; a++) {
    let sum = p[offBpg + a];
    const row = offWpg + a * MAZ_HID2;
    for (let i = 0; i < MAZ_HID2; i++) sum += p[row + i] * h2[i];
    logits[18 + a] = sum;
  }
  return logits;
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

function explainCoopSuggestion(state: GameState, canonicalAction: number): string {
  const activeId = state.activeHelperId;
  const activeName = HELPER_DEFS[activeId].name;
  const curSlot = state.helpers[activeId].slotIndex;
  const curRoom = state.rooms[curSlot];

  const manhattan = (a: number, b: number) =>
    Math.abs(Math.floor(a / 3) - Math.floor(b / 3)) + Math.abs((a % 3) - (b % 3));

  if (canonicalAction >= 0 && canonicalAction <= 8) {
    const dst = state.rooms[canonicalAction];
    const dstZone = dst.card.zone;
    const dstMates = SEAT_ORDER.filter(
      (hid) => hid !== activeId && state.helpers[hid].slotIndex === canonicalAction,
    );
    const usableByActive =
      dst.state === 'CLEAR' || (dst.state === 'CLUTTERED' && activeId === 'MOMMY');
    const usableTeamChore =
      dst.state === 'CLEAR' ||
      (dst.state === 'CLUTTERED' && (activeId === 'NAEL' || dstMates.includes('NAEL')));

    const deliverErrand = state.helpers[activeId].carriedErrands.find((e) => e.endZone === dstZone);
    if (deliverErrand && usableByActive) {
      return `puts ${activeName} in ${dst.card.name} to deliver "${deliverErrand.title}" next.`;
    }
    const teamChore = state.choreRow.find((c) => c.type === 'TEAM_CHORE' && c.zone === dstZone);
    if (teamChore && dstMates.length > 0 && usableTeamChore) {
      return `joins ${HELPER_DEFS[dstMates[0]].name} so you can finish "${teamChore.title}" together.`;
    }
    const pickupErrand = state.choreRow.find((c) => c.type === 'ERRAND' && c.zone === dstZone);
    if (pickupErrand && usableByActive) {
      return `gets ${activeName} in position to pick up "${pickupErrand.title}" (for ${ZONE_META[pickupErrand.endZone!].shortName}).`;
    }
    if (dst.state === 'BLOCKED' && (activeId === 'ABBA' || dstMates.length > 0)) {
      return activeId === 'ABBA'
        ? `uses Abba’s Solo Cleanup to unblock ${dst.card.name} next.`
        : `joins ${HELPER_DEFS[dstMates[0]].name} to unblock ${dst.card.name} together.`;
    }
    if (dst.state === 'CLUTTERED' && activeId === 'ABBA') {
      return `protects ${dst.card.name} with Abba’s Clutter Guard (or tidies it next).`;
    }
    if (
      dst.state === 'CLUTTERED' &&
      (state.choreRow.some((c) => c.zone === dstZone) ||
        SEAT_ORDER.some((h) => state.helpers[h].carriedErrands.some((e) => e.endZone === dstZone)))
    ) {
      return `moves to tidy ${dst.card.name} so an active ${ZONE_META[dstZone].shortName} Mission can be finished.`;
    }
    if (teamChore && dst.state !== 'BLOCKED') {
      return `moves into ${ZONE_META[dstZone].shortName} so a teammate can join for "${teamChore.title}".`;
    }
    for (const err of state.helpers[activeId].carriedErrands) {
      const targetSlots = state.rooms
        .filter((r) => r.card.zone === err.endZone && r.state !== 'BLOCKED')
        .map((r) => r.slotIndex);
      if (targetSlots.length > 0) {
        const curMin = Math.min(...targetSlots.map((s) => manhattan(curSlot, s)));
        const dstMin = Math.min(...targetSlots.map((s) => manhattan(canonicalAction, s)));
        if (dstMin < curMin) {
          return `moves ${activeName} closer to ${ZONE_META[err.endZone!].shortName} to deliver "${err.title}".`;
        }
      }
    }
    for (const ch of state.choreRow) {
      const targetSlots = state.rooms
        .filter((r) => r.card.zone === ch.zone && r.state !== 'BLOCKED')
        .map((r) => r.slotIndex);
      if (targetSlots.length > 0) {
        const curMin = Math.min(...targetSlots.map((s) => manhattan(curSlot, s)));
        const dstMin = Math.min(...targetSlots.map((s) => manhattan(canonicalAction, s)));
        if (dstMin < curMin) {
          return `moves ${activeName} closer to ${ZONE_META[ch.zone].shortName} for "${ch.title}".`;
        }
      }
    }
    return `improves ${activeName}’s position on the board for upcoming Missions.`;
  }

  if (canonicalAction >= 9 && canonicalAction <= 18) {
    return 'clears Cluttered rooms before Slow-Downs can flip them Red Blocked.';
  }
  if (canonicalAction === 19) {
    return curRoom.state === 'BLOCKED'
      ? `reopens ${curRoom.card.name} so Missions work there again.`
      : `clears ${curRoom.card.name} so Slow-Downs cannot flip it Blocked next.`;
  }
  if (canonicalAction === 20) {
    const ch = state.choreRow.find((c) => c.type === 'TEAM_CHORE' && c.zone === curRoom.card.zone);
    return ch
      ? `completes "${ch.title}" right now toward winning.`
      : 'completes a Team Chore right now toward winning.';
  }
  if (canonicalAction >= 21 && canonicalAction <= 24) {
    const endZone = (['KITCHEN', 'DOWNSTAIRS', 'TABLE', 'UPSTAIRS'] as ZoneId[])[canonicalAction - 21];
    const ch = state.choreRow.find(
      (c) => c.type === 'ERRAND' && c.zone === curRoom.card.zone && c.endZone === endZone,
    );
    return ch
      ? `picks up "${ch.title}" so it can be delivered to ${ZONE_META[endZone].shortName}.`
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
      return `pulls ${mateName} into ${curRoom.card.name} so you can finish "${ch.title}" together.`;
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
  const rootLogits = evalCoopPolicyLogits(weights, rootFeat);
  const rootVal = evalCoopValue(weights, rootFeat);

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
  const maxRolloutSteps = 10;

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
  return {
    bestCanonicalAction: best.action,
    label: labelMap.get(best.action) ?? 'End Turn Actions',
    reason: explainCoopSuggestion(state, best.action),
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
