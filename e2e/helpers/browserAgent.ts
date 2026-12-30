import { expect, Locator, Page } from '@playwright/test';
import {
  CHORE_DECK,
  CLOCK_DECK,
  ROOM_DECK,
  SEAT_ORDER,
  SLOW_DOWN_DECK,
  TOOL_DECK,
} from '../../src/data/cards';
import { getActionEvaluation } from '../../src/engine/actions';
import { countAllPhysicalCards } from '../../src/engine/helpers';
import { getLegalMoves } from '../../src/engine/movement';
import { createInitialGameState } from '../../src/engine/setup';
import {
  ChoreCardDef,
  DifficultyId,
  EventCard,
  GamePhase,
  GameState,
  HelperId,
  RoomCardDef,
  RoomState,
  SlowDownCardDef,
  ToolCardDef,
  ZoneId,
} from '../../src/engine/types';

export interface HealthTracker {
  errors: string[];
}

export function attachHealthMonitors(page: Page): HealthTracker {
  const tracker: HealthTracker = { errors: [] };
  page.on('pageerror', (err) => {
    tracker.errors.push(`pageerror: ${err.message}`);
  });
  page.on('console', (msg) => {
    if (msg.type() === 'error') {
      tracker.errors.push(`console.error: ${msg.text()}`);
    }
  });
  page.on('response', (res) => {
    if (res.status() >= 400 && !res.url().includes('favicon')) {
      tracker.errors.push(`HTTP ${res.status()}: ${res.url()}`);
    }
  });
  return tracker;
}

export async function getState(page: Page): Promise<GameState> {
  const state = await page.evaluate(() => window.__SHABBAT_E2E__?.getState() ?? null);
  expect(state, 'Expected active GameState on window.__SHABBAT_E2E__').not.toBeNull();
  return state as GameState;
}

export async function getUndoDepth(page: Page): Promise<number> {
  return page.evaluate(() => window.__SHABBAT_E2E__?.getUndoDepth() ?? 0);
}

export async function loadScenario(page: Page, state: GameState): Promise<void> {
  // Always assert our constructed scenario obeys exact 72-card conservation before injecting!
  const counts = countAllPhysicalCards(state);
  expect(counts, `Invalid test scenario card counts: ${JSON.stringify(counts)}`).toEqual({
    rooms: 12,
    helpers: 4,
    chores: 18,
    clock: 10,
    tools: 10,
    slowDowns: 18,
    total: 72,
  });

  await page.evaluate((s) => {
    if (!window.__SHABBAT_E2E__) {
      throw new Error('window.__SHABBAT_E2E__ hook is missing');
    }
    window.__SHABBAT_E2E__.loadScenario(s);
  }, state);

  // Wait for React to commit the scenario state
  await page.waitForTimeout(60);
}

export async function assertGameInvariants(
  page: Page,
  tracker: HealthTracker,
  opts: { checkOverflow?: boolean; expectInGame?: boolean } = {},
): Promise<void> {
  const { checkOverflow = true, expectInGame = true } = opts;

  expect(tracker.errors, `Unexpected browser errors:\n${tracker.errors.join('\n')}`).toEqual([]);

  // Wait briefly for freshly swapped images (e.g. Clear -> Red Blocked .webp) to finish loading, while still failing any broken/404 image!
  await expect
    .poll(
      async () =>
        page.evaluate(() =>
          Array.from(document.querySelectorAll('img'))
            .filter((img) => {
              const rect = img.getBoundingClientRect();
              return rect.width > 0 && rect.height > 0 && (!img.complete || img.naturalWidth === 0);
            })
            .map((img) => img.getAttribute('alt') || img.getAttribute('src') || 'img'),
        ),
      { timeout: 3000, message: 'Expected all visible images to load without errors' },
    )
    .toEqual([]);

  // Check no horizontal page overflow (critical for 390px mobile!)
  if (checkOverflow) {
    const overflow = await page.evaluate(() => ({
      scrollWidth: document.documentElement.scrollWidth,
      innerWidth: window.innerWidth,
    }));
    expect(
      overflow.scrollWidth,
      `Horizontal overflow detected: scrollWidth=${overflow.scrollWidth} > innerWidth=${overflow.innerWidth}`,
    ).toBeLessThanOrEqual(overflow.innerWidth + 2);
  }

  // Exact 72 physical card conservation
  if (expectInGame) {
    const counts = await page.evaluate(() => window.__SHABBAT_E2E__?.countCards() ?? null);
    expect(counts).toEqual({
      rooms: 12,
      helpers: 4,
      chores: 18,
      clock: 10,
      tools: 10,
      slowDowns: 18,
      total: 72,
    });
  }
}

/**
 * Verifies that a critical interactive element (like the Strategic Snack Summons picker)
 * is genuinely visible INSIDE the browser's active viewport — not hidden off-screen!
 */
export async function assertInViewport(page: Page, locator: Locator): Promise<void> {
  await expect(locator).toBeVisible();
  // Allow smooth scroll animation to settle if triggered
  await page.waitForTimeout(350);
  const metrics = await locator.evaluate((el) => {
    const rect = el.getBoundingClientRect();
    return {
      top: rect.top,
      bottom: rect.bottom,
      height: rect.height,
      innerHeight: window.innerHeight,
    };
  });
  const visibleTop = Math.max(0, metrics.top);
  const visibleBottom = Math.min(metrics.innerHeight, metrics.bottom);
  const visibleHeight = Math.max(0, visibleBottom - visibleTop);
  expect(
    visibleHeight,
    `Element is outside the visible viewport: rect=[${Math.round(metrics.top)}..${Math.round(metrics.bottom)}], innerHeight=${metrics.innerHeight}`,
  ).toBeGreaterThanOrEqual(Math.min(60, metrics.height * 0.5));
}

export async function clickUndo(page: Page): Promise<void> {
  const mobileUndo = page.getByTestId('undo-btn-mobile');
  if (await mobileUndo.isVisible()) {
    await mobileUndo.click();
  } else {
    await page.getByTestId('undo-btn-desktop').click();
  }
}

export async function openNavMenuIfMobile(page: Page): Promise<void> {
  const toggle = page.getByTestId('mobile-menu-toggle');
  if (await toggle.isVisible()) {
    const expanded = await toggle.getAttribute('aria-expanded');
    if (expanded !== 'true') {
      await toggle.click();
    }
  }
}

/**
 * Deterministic 72-card-conserving scenario builder.
 * Uses real cards from src/data/cards.ts and automatically balances all boxed piles
 * so every scenario obeys exact 72-card physical deck conservation.
 */
export interface ScenarioSpec {
  difficulty?: DifficultyId;
  seed?: number;
  round?: number;
  turnInRound?: number;
  activeHelperId?: HelperId;
  actionsRemaining?: number;
  mommyFreeErrandUsed?: boolean;
  phase?: GamePhase;
  /** Optional explicit 9 room specs (cards chosen by zone or explicit card id) */
  roomSpecs?: { zone?: ZoneId; state?: RoomState; cardId?: string }[];
  /** Override states by slot index */
  roomStates?: Partial<Record<number, RoomState>>;
  /** Override helper slotIndex & carried errand card IDs */
  helpers?: Partial<Record<HelperId, { slotIndex?: number; carriedIds?: string[] }>>;
  /** Explicit Chore IDs in choreRow (0..4) */
  choreRowIds?: string[];
  /** Explicit Chore IDs in choreDeck */
  choreDeckIds?: string[];
  /** Explicit Chore IDs in doneChores */
  doneChoreIds?: string[];
  /** How many leftmost Clock cards are already flipped */
  clockFlippedCount?: number;
  /** Total clock cards in row (default from difficulty: 7 Beg / 6 Std & Hard) */
  clockLength?: number;
  /** Explicit Tool kinds/IDs placed in Family Toolbox (readyTools) */
  readyToolKinds?: ToolCardDef['kind'][];
  /** Explicit Tool kinds placed as active Cousin Aviel shields on Clock */
  clockShieldCount?: number;
  /** Explicit Event cards on top of eventDeck (in exact draw order) */
  eventDeckSpec?: ({ category: 'TOOL'; kind: ToolCardDef['kind'] } | { category: 'SLOW_DOWN'; id?: string; kind?: SlowDownCardDef['kind']; zone?: ZoneId })[];
  /** Explicit Event cards in eventDiscard */
  eventDiscardSpec?: ({ category: 'TOOL'; kind: ToolCardDef['kind'] } | { category: 'SLOW_DOWN'; id?: string; kind?: SlowDownCardDef['kind']; zone?: ZoneId })[];
  /** Keep eventDeck strictly to eventDeckSpec (do NOT auto-pad remaining Slow-Downs into eventDeck; put extras into boxedSlowDowns) */
  exactEventDeck?: boolean;
}

export function buildScenario(spec: ScenarioSpec = {}): GameState {
  const difficulty = spec.difficulty ?? 'STANDARD';
  const base = createInitialGameState({ difficulty, seed: spec.seed ?? 42 });

  // 1. Rooms (9 on board + 3 boxed = 12)
  let gridCards: RoomCardDef[];
  if (spec.roomSpecs && spec.roomSpecs.length === 9) {
    const remaining = [...ROOM_DECK];
    gridCards = spec.roomSpecs.map((rs) => {
      let idx = -1;
      if (rs.cardId) idx = remaining.findIndex((r) => r.id === rs.cardId);
      else if (rs.zone) idx = remaining.findIndex((r) => r.zone === rs.zone);
      else idx = 0;
      if (idx < 0) throw new Error(`Could not find room for spec ${JSON.stringify(rs)}`);
      return remaining.splice(idx, 1)[0];
    });
    const boxedRooms = remaining;
    base.rooms = gridCards.map((card, slotIndex) => ({
      slotIndex,
      card,
      state: spec.roomSpecs![slotIndex].state ?? spec.roomStates?.[slotIndex] ?? 'CLEAR',
    }));
    base.boxedRooms = boxedRooms;
  } else if (spec.roomStates) {
    base.rooms = base.rooms.map((r) => ({
      ...r,
      state: spec.roomStates?.[r.slotIndex] ?? r.state,
    }));
  }

  // 2. Chores (18 total across choreRow + choreDeck + doneChores + carriedErrands + boxedChores)
  const choreById = new Map<string, ChoreCardDef>(CHORE_DECK.map((c) => [c.id, c]));
  const hasCustomChores =
    spec.choreRowIds !== undefined ||
    spec.choreDeckIds !== undefined ||
    spec.doneChoreIds !== undefined ||
    Object.values(spec.helpers ?? {}).some((h) => h?.carriedIds !== undefined);

  if (hasCustomChores) {
    const usedIds = new Set<string>();
    const takeChore = (id: string): ChoreCardDef => {
      const c = choreById.get(id);
      if (!c) throw new Error(`Unknown chore id: ${id}`);
      if (usedIds.has(id)) throw new Error(`Duplicate chore id in scenario: ${id}`);
      usedIds.add(id);
      return c;
    };

    const choreRow = (spec.choreRowIds ?? []).map(takeChore);
    const choreDeck = (spec.choreDeckIds ?? []).map(takeChore);
    const doneChores = (spec.doneChoreIds ?? []).map(takeChore);

    for (const hid of SEAT_ORDER) {
      const hSpec = spec.helpers?.[hid];
      const carried = (hSpec?.carriedIds ?? []).map(takeChore);
      base.helpers[hid] = {
        id: hid,
        slotIndex: hSpec?.slotIndex ?? base.helpers[hid].slotIndex,
        carriedErrands: carried,
      };
    }

    base.choreRow = choreRow;
    base.choreDeck = choreDeck;
    base.doneChores = doneChores;
    base.boxedChores = CHORE_DECK.filter((c) => !usedIds.has(c.id));
  } else if (spec.helpers) {
    for (const hid of SEAT_ORDER) {
      const hSpec = spec.helpers[hid];
      if (hSpec) {
        base.helpers[hid] = {
          ...base.helpers[hid],
          slotIndex: hSpec.slotIndex ?? base.helpers[hid].slotIndex,
        };
      }
    }
  }

  // 3. Clock (10 total across clockRow + boxedClockCards)
  if (spec.clockLength !== undefined || spec.clockFlippedCount !== undefined) {
    const len = spec.clockLength ?? base.clockRow.length;
    const flipped = spec.clockFlippedCount ?? 0;
    const afternoons = CLOCK_DECK.filter((c) => !c.isShabbatBegins).map((c) => ({ ...c, flipped: false }));
    const shabbat = { ...CLOCK_DECK.find((c) => c.isShabbatBegins)!, flipped: false };
    const row = [...afternoons.slice(0, len - 1), shabbat].map((c, idx) => ({
      ...c,
      flipped: idx < flipped,
    }));
    base.clockRow = row;
    base.boxedClockCards = afternoons.slice(len - 1);
  }

  // 4. Tools (10 total) & Slow-Downs (18 total)
  const hasCustomEventsOrTools =
    spec.readyToolKinds !== undefined ||
    spec.clockShieldCount !== undefined ||
    spec.eventDeckSpec !== undefined ||
    spec.eventDiscardSpec !== undefined;

  if (hasCustomEventsOrTools) {
    const toolPool = [...TOOL_DECK];
    const slowPool = [...SLOW_DOWN_DECK];

    const takeTool = (kind: ToolCardDef['kind']): ToolCardDef => {
      const idx = toolPool.findIndex((t) => t.kind === kind);
      if (idx < 0) throw new Error(`Not enough tools of kind ${kind}`);
      return toolPool.splice(idx, 1)[0];
    };

    const takeSlow = (opts: { id?: string; kind?: SlowDownCardDef['kind']; zone?: ZoneId }): SlowDownCardDef => {
      const idx = slowPool.findIndex((s) => {
        if (opts.id && s.id !== opts.id) return false;
        if (opts.kind && s.kind !== opts.kind) return false;
        if (opts.zone && s.zone !== opts.zone) return false;
        return true;
      });
      if (idx < 0) throw new Error(`No matching Slow-Down for ${JSON.stringify(opts)}`);
      return slowPool.splice(idx, 1)[0];
    };

    const readyTools = (spec.readyToolKinds ?? []).map(takeTool);
    const clockShields: ToolCardDef[] = [];
    for (let i = 0; i < (spec.clockShieldCount ?? 0); i += 1) {
      clockShields.push(takeTool('EARLY_PREP'));
    }

    const buildEventList = (
      list?: ScenarioSpec['eventDeckSpec'],
    ): EventCard[] =>
      (list ?? []).map((item) =>
        item.category === 'TOOL'
          ? { category: 'TOOL', card: takeTool(item.kind) }
          : { category: 'SLOW_DOWN', card: takeSlow(item) },
      );

    const eventDeck = buildEventList(spec.eventDeckSpec);
    const eventDiscard = buildEventList(spec.eventDiscardSpec);

    if (!spec.exactEventDeck) {
      // Put remaining slow-downs into eventDeck behind our scripted top cards
      while (slowPool.length > 0) {
        eventDeck.push({ category: 'SLOW_DOWN', card: slowPool.shift()! });
      }
    }

    base.readyTools = readyTools;
    base.clockShields = clockShields;
    base.boxedTools = toolPool;
    base.eventDeck = eventDeck;
    base.eventDiscard = eventDiscard;
    base.boxedSlowDowns = slowPool;
  }

  // 5. Turn / Phase fields
  if (spec.round !== undefined) base.round = spec.round;
  if (spec.turnInRound !== undefined) base.turnInRound = spec.turnInRound;
  if (spec.activeHelperId !== undefined) base.activeHelperId = spec.activeHelperId;
  if (spec.actionsRemaining !== undefined) base.actionsRemaining = spec.actionsRemaining;
  if (spec.mommyFreeErrandUsed !== undefined) base.mommyFreeErrandUsed = spec.mommyFreeErrandUsed;
  if (spec.phase !== undefined) base.phase = spec.phase;
  base.pendingSubstep = null;
  base.lastEvent = null;
  base.lastActionNote = null;
  base.lossReason = null;

  return base;
}

// =============================================================================
// AUTONOMOUS COOPERATIVE BROWSER AGENT (Clicks ONLY real DOM elements!)
// =============================================================================

function manhattan(a: number, b: number): number {
  return Math.abs(Math.floor(a / 3) - Math.floor(b / 3)) + Math.abs((a % 3) - (b % 3));
}

function chooseSmartMoveSlot(state: GameState): number | null {
  const moves = getLegalMoves(state);
  if (moves.length === 0) return null;

  const activeId = state.activeHelperId;
  const activeHelper = state.helpers[activeId];
  const curSlot = activeHelper.slotIndex;

  // Target priority 0a: Abba proactively unblocks Red Blocked rooms for Clean House!
  const desiredSlots = new Set<number>();
  const blockedRooms = state.rooms.filter((r) => r.state === 'BLOCKED');
  if (activeId === 'ABBA' && blockedRooms.length > 0 && activeHelper.carriedErrands.length === 0) {
    blockedRooms.forEach((r) => desiredSlots.add(r.slotIndex));
  }

  // Target priority 0b: Any helper joins a teammate waiting inside a Red Blocked room!
  if (desiredSlots.size === 0 && blockedRooms.length > 0) {
    for (const hid of SEAT_ORDER) {
      if (hid === activeId) continue;
      const sl = state.helpers[hid].slotIndex;
      if (state.rooms[sl].state === 'BLOCKED') {
        desiredSlots.add(sl);
      }
    }
  }

  // Target priority 1: Deliver a carried Errand!
  if (desiredSlots.size === 0) {
    for (const err of activeHelper.carriedErrands) {
      state.rooms
        .filter((r) => r.card.zone === err.endZone && r.state !== 'BLOCKED')
        .forEach((r) => desiredSlots.add(r.slotIndex));
    }
  }

  // Target priority 2: Join a teammate already standing in a Team Chore zone!
  if (desiredSlots.size === 0) {
    const teamZones = new Set(
      state.choreRow.filter((c) => c.type === 'TEAM_CHORE').map((c) => c.zone),
    );
    for (const hid of SEAT_ORDER) {
      if (hid === activeId) continue;
      const slot = state.helpers[hid].slotIndex;
      const room = state.rooms[slot];
      if (teamZones.has(room.card.zone) && room.state !== 'BLOCKED') {
        desiredSlots.add(slot);
      }
    }
  }

  // Target priority 3: Pick up a face-up Errand!
  if (desiredSlots.size === 0) {
    const errandZones = new Set(
      state.choreRow.filter((c) => c.type === 'ERRAND').map((c) => c.zone),
    );
    state.rooms
      .filter((r) => errandZones.has(r.card.zone) && r.state !== 'BLOCKED')
      .forEach((r) => desiredSlots.add(r.slotIndex));
  }

  // Target priority 4: Move to any matching Team Chore room (clear or cluttered)
  if (desiredSlots.size === 0) {
    const teamZones = new Set(
      state.choreRow.filter((c) => c.type === 'TEAM_CHORE').map((c) => c.zone),
    );
    state.rooms
      .filter((r) => teamZones.has(r.card.zone) && r.state !== 'BLOCKED')
      .forEach((r) => desiredSlots.add(r.slotIndex));
  }

  // Target priority 5: Cleanup Phase — converge on the first Red Blocked room so 2 Helpers pair up!
  if (desiredSlots.size === 0 && blockedRooms.length > 0) {
    desiredSlots.add(blockedRooms[0].slotIndex);
  }

  // Target priority 6: Tidy any Cluttered room
  if (desiredSlots.size === 0) {
    state.rooms
      .filter((r) => r.state === 'CLUTTERED')
      .forEach((r) => desiredSlots.add(r.slotIndex));
  }

  if (desiredSlots.has(curSlot)) return null;

  // Score legal moves by closest Manhattan distance to any desired slot
  let bestSlot = moves[0].targetSlot;
  let bestScore = Infinity;
  for (const m of moves) {
    let minD = Infinity;
    for (const target of desiredSlots) {
      const d = manhattan(m.targetSlot, target);
      if (d < minD) minD = d;
    }
    // Tie-break: prefer Clear over Cluttered over Blocked
    const roomStatePenalty =
      state.rooms[m.targetSlot].state === 'CLEAR'
        ? 0
        : state.rooms[m.targetSlot].state === 'CLUTTERED'
          ? 0.2
          : 0.5;
    const score = minD + roomStatePenalty;
    if (score < bestScore) {
      bestScore = score;
      bestSlot = m.targetSlot;
    }
  }
  return bestSlot;
}

export interface AutonomousRunSummary {
  outcome: 'WON' | 'LOST';
  rounds: number;
  turns: number;
  doneChores: number;
  totalChores: number;
  toolsUsed: number;
  movesClicked: number;
  eventsFlipped: number;
}

/**
 * Genuine unscripted browser-playing agent!
 * Starts purely from the Start Screen (no scenario injection), plays strictly by
 * clicking visible DOM controls, and verifies invariants throughout the game.
 */
export async function playAutonomousBrowserGame(
  page: Page,
  tracker: HealthTracker,
  opts: {
    difficulty: DifficultyId;
    seed: number;
    strategy: 'WIN_COOP' | 'RUN_OUT_CLOCK';
    maxSteps?: number;
  },
): Promise<AutonomousRunSummary> {
  const maxSteps = opts.maxSteps ?? 260;

  await page.goto(`/?seed=${opts.seed}`);
  await page.getByTestId(`diff-${opts.difficulty}`).click();
  await page.getByTestId('start-game-btn').click();

  await expect(page.getByTestId('room-slot-0')).toBeVisible();
  await assertGameInvariants(page, tracker);

  let steps = 0;
  let toolsUsed = 0;
  let movesClicked = 0;
  let eventsFlipped = 0;

  while (steps < maxSteps) {
    steps += 1;
    const state = await getState(page);

    if (state.phase === 'WON' || state.phase === 'LOST') {
      await expect(page.getByTestId('endgame-modal')).toBeVisible();
      await expect(page.getByTestId('endgame-modal')).toHaveAttribute('data-outcome', state.phase);
      await assertGameInvariants(page, tracker);
      return {
        outcome: state.phase,
        rounds: state.round,
        turns: state.totalTurns,
        doneChores: state.doneChores.length,
        totalChores: state.doneChores.length + state.choreRow.length + state.choreDeck.length,
        toolsUsed,
        movesClicked,
        eventsFlipped,
      };
    }

    if (state.phase === 'EVENT_READY') {
      await page.getByTestId('flip-event-btn').click();
      eventsFlipped += 1;
      // Check health periodically (every Event flip) so tests stay snappy AND thorough
      await assertGameInvariants(page, tracker);
      continue;
    }

    if (state.phase === 'EVENT_RESOLVED') {
      await page.getByTestId('advance-turn-btn').click();
      continue;
    }

    if (state.phase === 'SUBSTEP' && state.pendingSubstep) {
      const sub = state.pendingSubstep;
      if (sub.kind === 'ICE_COFFEE_PICK') {
        const pickCount = Math.min(2, sub.eligibleSlots.length);
        for (let i = 0; i < pickCount; i += 1) {
          await page.getByTestId(`ice-coffee-slot-${sub.eligibleSlots[i]}`).click();
        }
        await page.getByTestId('ice-coffee-confirm').click();
        toolsUsed += 1;
        continue;
      }
      if (sub.kind === 'SNACK_SUMMONS_PICK') {
        // Click directly on a glowing figurine on the 3x3 House!
        const targetHelper = sub.eligibleHelpers[0];
        await page.getByTestId(`board-figurine-${targetHelper}`).click();
        toolsUsed += 1;
        continue;
      }
    }

    // TURN phase
    if (opts.strategy === 'RUN_OUT_CLOCK') {
      await page.getByTestId('end-actions-btn').click();
      continue;
    }

    // WIN_COOP heuristic strategy (clicks real DOM actions & board tiles!)
    const { legal } = getActionEvaluation(state);
    const activeRoom = state.rooms[state.helpers[state.activeHelperId].slotIndex];
    const teamZones = new Set(
      state.choreRow.filter((c) => c.type === 'TEAM_CHORE').map((c) => c.zone),
    );

    // 1. Always deliver an Errand, finish a Team Chore, or Unblock a Red room immediately!
    const deliver = legal.find((a) => a.type === 'DELIVER_ERRAND');
    if (deliver) {
      await page.getByTestId(`action-btn-${deliver.id}`).click();
      continue;
    }
    const teamChore = legal.find((a) => a.type === 'TEAM_CHORE');
    if (teamChore) {
      await page.getByTestId(`action-btn-${teamChore.id}`).click();
      continue;
    }
    const tidyBlocked = legal.find((a) => a.type === 'TIDY_BLOCKED');
    if (tidyBlocked) {
      await page.getByTestId(`action-btn-${tidyBlocked.id}`).click();
      continue;
    }

    // 2. Pick up a matching Errand!
    const pickup = legal.find((a) => a.type === 'PICK_UP_ERRAND');
    if (pickup) {
      await page.getByTestId(`action-btn-${pickup.id}`).click();
      continue;
    }

    // 3. Play Cousin Aviel Shield right away for extra time!
    const shield = legal.find((a) => a.type === 'USE_EARLY_PREP');
    if (shield) {
      await page.getByTestId(`action-btn-${shield.id}`).click();
      toolsUsed += 1;
      continue;
    }

    // 4. Use Strategic Snack Summons if we're in a Clear Team Chore zone alone, or in a Blocked room alone (non-Abba)!
    const snack = legal.find((a) => a.type === 'USE_SNACK_SUMMONS');
    if (
      snack &&
      ((teamZones.has(activeRoom.card.zone) && activeRoom.state === 'CLEAR') ||
        (activeRoom.state === 'BLOCKED' && state.activeHelperId !== 'ABBA'))
    ) {
      await page.getByTestId(`action-btn-${snack.id}`).click();
      continue;
    }

    // 5. Use Ice Coffee Boost when 2+ rooms are Cluttered!
    const coffee = legal.find((a) => a.type === 'USE_ICE_COFFEE');
    const clutteredCount = state.rooms.filter((r) => r.state === 'CLUTTERED').length;
    if (coffee && clutteredCount >= 2) {
      await page.getByTestId(`action-btn-${coffee.id}`).click();
      continue;
    }

    // 6. Tidy current Cluttered room if it blocks an active Mission zone or clutter is building up (>= 3)!
    const tidyCluttered = legal.find((a) => a.type === 'TIDY_CLUTTERED');
    if (
      tidyCluttered &&
      (clutteredCount >= 3 ||
        teamZones.has(activeRoom.card.zone) ||
        state.choreRow.some((c) => c.zone === activeRoom.card.zone) ||
        SEAT_ORDER.some((hid) =>
          state.helpers[hid].carriedErrands.some((e) => e.endZone === activeRoom.card.zone),
        ))
    ) {
      await page.getByTestId(`action-btn-${tidyCluttered.id}`).click();
      continue;
    }

    // 7. Smart cooperative Move by clicking directly on the 3x3 House room tile!
    if (state.actionsRemaining > 0) {
      const targetSlot = chooseSmartMoveSlot(state);
      if (targetSlot !== null) {
        await page.getByTestId(`room-slot-${targetSlot}`).click();
        movesClicked += 1;
        continue;
      }
    }

    // 8. End turn actions (e.g. only free handoffs remain or stuck)
    await page.getByTestId('end-actions-btn').click();
  }

  throw new Error(`Autonomous game did not finish within ${maxSteps} steps!`);
}
