import { expect, test } from '@playwright/test';
import { CHORE_DECK } from '../src/data/cards';
import {
  assertGameInvariants,
  attachHealthMonitors,
  buildScenario,
  getState,
  loadScenario,
} from './helpers/browserAgent';

const KITCHEN_TEAM = CHORE_DECK.find((c) => c.type === 'TEAM_CHORE' && c.zone === 'KITCHEN')!;
const KITCHEN_TO_TABLE_ERRAND = CHORE_DECK.find(
  (c) => c.type === 'ERRAND' && c.zone === 'KITCHEN' && c.endZone === 'TABLE',
)!;
const KITCHEN_TO_TABLE_ERRAND_2 = CHORE_DECK.find(
  (c) =>
    c.type === 'ERRAND' &&
    c.zone === 'KITCHEN' &&
    c.endZone === 'TABLE' &&
    c.id !== KITCHEN_TO_TABLE_ERRAND.id,
)!;
const FILLER_CHORES = CHORE_DECK.filter(
  (c) =>
    c.id !== KITCHEN_TEAM.id &&
    c.id !== KITCHEN_TO_TABLE_ERRAND.id &&
    c.id !== KITCHEN_TO_TABLE_ERRAND_2.id,
);

const STANDARD_9_ROOMS = [
  { zone: 'KITCHEN' as const, state: 'CLEAR' as const },
  { zone: 'KITCHEN' as const, state: 'CLEAR' as const },
  { zone: 'DOWNSTAIRS' as const, state: 'CLEAR' as const },
  { zone: 'TABLE' as const, state: 'CLEAR' as const },
  { zone: 'DOWNSTAIRS' as const, state: 'CLEAR' as const },
  { zone: 'DOWNSTAIRS' as const, state: 'CLEAR' as const },
  { zone: 'TABLE' as const, state: 'CLEAR' as const },
  { zone: 'UPSTAIRS' as const, state: 'CLEAR' as const },
  { zone: 'UPSTAIRS' as const, state: 'CLEAR' as const },
];

test.describe('01 · Setup, Movement, Tidying & All 4 Helper Superpowers', () => {
  test('all 3 difficulty modes initialize exact deck counts, starting clutter & corners from Start Screen', async ({
    page,
  }) => {
    const tracker = attachHealthMonitors(page);
    const cases = [
      { diff: 'BEGINNER' as const, clock: 7, totalChores: 10, clutter: [4], slow: 17, timeFlies: false },
      { diff: 'STANDARD' as const, clock: 6, totalChores: 14, clutter: [1, 7], slow: 17, timeFlies: false },
      { diff: 'HARD' as const, clock: 6, totalChores: 16, clutter: [1, 7], slow: 17, timeFlies: false },
    ];

    for (const tc of cases) {
      await page.goto('/?seed=77');
      await page.getByTestId(`diff-${tc.diff}`).click();
      await page.getByTestId('start-game-btn').click();

      await expect(page.getByTestId('room-slot-0')).toBeVisible();
      await expect(page.getByTestId('topbar-done-chip')).toContainText(`0/${tc.totalChores}`);
      await expect(page.getByTestId('topbar-cleanhouse-chip')).toContainText('0 Red');
      await assertGameInvariants(page, tracker);

      const state = await getState(page);
      expect(state.difficulty).toBe(tc.diff);
      expect(state.clockRow).toHaveLength(tc.clock);
      expect(state.clockRow[tc.clock - 1].isShabbatBegins).toBe(true);
      expect(state.choreRow).toHaveLength(4);
      expect(state.choreDeck).toHaveLength(tc.totalChores - 4);
      expect(state.readyTools).toHaveLength(2);
      expect(state.eventDeck.filter((e) => e.category === 'TOOL')).toHaveLength(5);
      expect(state.boxedTools).toHaveLength(3);
      expect(state.eventDeck).toHaveLength(22);
      expect(state.rooms.filter((r) => r.state === 'CLUTTERED').map((r) => r.slotIndex)).toEqual(
        tc.clutter,
      );
      expect(state.helpers.ABBA.slotIndex).toBe(0);
      expect(state.helpers.NAEL.slotIndex).toBe(2);
      expect(state.helpers.MEKIMI.slotIndex).toBe(6);
      expect(state.helpers.MOMMY.slotIndex).toBe(8);
      expect(state.eventDeck.filter((e) => e.category === 'SLOW_DOWN')).toHaveLength(tc.slow);
      expect(
        state.eventDeck.some((e) => e.category === 'SLOW_DOWN' && e.card.kind === 'TIME_FLIES'),
      ).toBe(tc.timeFlies);
    }
  });

  test('orthogonal Walk, unlimited room occupancy (4 Helpers in Blocked room) & Mekimi Turbo Crawl anywhere', async ({
    page,
  }) => {
    const tracker = attachHealthMonitors(page);
    await page.goto('/?seed=10');
    await page.getByTestId('start-game-btn').click();

    const scenario = buildScenario({
      roomSpecs: STANDARD_9_ROOMS.map((r, i) => (i === 1 ? { ...r, state: 'BLOCKED' } : r)),
      activeHelperId: 'ABBA',
      actionsRemaining: 2,
      helpers: {
        ABBA: { slotIndex: 0 },
        NAEL: { slotIndex: 1 },
        MOMMY: { slotIndex: 1 },
        MEKIMI: { slotIndex: 1 },
      },
    });
    await loadScenario(page, scenario);

    // Slot 0 (Abba): orthogonal slots 1 and 3 clickable; diagonal slot 4 & distant slot 8 NOT clickable!
    await expect(page.getByTestId('room-slot-1')).toHaveAttribute('data-clickable', 'true');
    await expect(page.getByTestId('room-slot-3')).toHaveAttribute('data-clickable', 'true');
    await expect(page.getByTestId('room-slot-4')).toHaveAttribute('data-clickable', 'false');
    await expect(page.getByTestId('room-slot-8')).toHaveAttribute('data-clickable', 'false');

    // Clicking diagonal slot 4 does NOTHING
    await page.getByTestId('room-slot-4').click();
    let s = await getState(page);
    expect(s.helpers.ABBA.slotIndex).toBe(0);
    expect(s.actionsRemaining).toBe(2);

    // Clicking Blocked slot 1 walks Abba straight in alongside all 3 teammates (4 Helpers in 1 room!)
    await page.getByTestId('room-slot-1').click();
    s = await getState(page);
    expect(s.helpers.ABBA.slotIndex).toBe(1);
    expect(s.actionsRemaining).toBe(1);
    await expect(page.getByTestId('board-figurine-ABBA')).toHaveAttribute('data-slot', '1');
    await assertGameInvariants(page, tracker);

    // Mekimi's Turbo Crawl: can tap diagonal far corner slot 8 straight from slot 0!
    const mekimiScenario = buildScenario({
      roomSpecs: STANDARD_9_ROOMS,
      activeHelperId: 'MEKIMI',
      actionsRemaining: 2,
      helpers: {
        ABBA: { slotIndex: 1 },
        NAEL: { slotIndex: 2 },
        MOMMY: { slotIndex: 3 },
        MEKIMI: { slotIndex: 0 },
      },
    });
    await loadScenario(page, mekimiScenario);

    for (let slot = 1; slot <= 8; slot += 1) {
      await expect(page.getByTestId(`room-slot-${slot}`)).toHaveAttribute('data-clickable', 'true');
    }
    await page.getByTestId('room-slot-8').click();
    s = await getState(page);
    expect(s.helpers.MEKIMI.slotIndex).toBe(8);
    expect(s.actionsRemaining).toBe(1);
    await expect(page.getByTestId('board-figurine-MEKIMI')).toHaveAttribute('data-slot', '8');
    await assertGameInvariants(page, tracker);
  });

  test('Tidy Cluttered, Abba Solo Cleanup (Blocked), Non-Abba solo restriction & 2-Helper Unblock', async ({
    page,
  }) => {
    const tracker = attachHealthMonitors(page);
    await page.goto('/?seed=11');
    await page.getByTestId('start-game-btn').click();

    // 1. Abba alone in Red Blocked slot 0 -> quick-unblock right on the board!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r, i) =>
          i === 0 ? { ...r, state: 'BLOCKED' } : i === 1 ? { ...r, state: 'CLUTTERED' } : r,
        ),
        activeHelperId: 'ABBA',
        actionsRemaining: 2,
        helpers: { ABBA: { slotIndex: 0 }, NAEL: { slotIndex: 2 }, MOMMY: { slotIndex: 8 }, MEKIMI: { slotIndex: 6 } },
      }),
    );

    await expect(page.getByTestId('room-slot-0')).toHaveAttribute('data-room-state', 'BLOCKED');
    await page.getByTestId('room-quick-tidy-0').click();
    let s = await getState(page);
    expect(s.rooms[0].state).toBe('CLEAR');
    expect(s.actionsRemaining).toBe(1);
    await expect(page.getByTestId('room-slot-0')).toHaveAttribute('data-room-state', 'CLEAR');

    // Walk to Cluttered slot 1 (2nd Action) -> ends actions cleanly to EVENT_READY
    await page.getByTestId('room-slot-1').click();
    s = await getState(page);
    expect(s.helpers.ABBA.slotIndex).toBe(1);
    expect(s.phase).toBe('EVENT_READY');

    // 2. Non-Abba (Nael) alone in Red Blocked slot 0 CANNOT unblock; hint explains why!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r, i) => (i === 0 ? { ...r, state: 'BLOCKED' } : r)),
        activeHelperId: 'NAEL',
        actionsRemaining: 2,
        helpers: { NAEL: { slotIndex: 0 }, ABBA: { slotIndex: 2 }, MOMMY: { slotIndex: 8 }, MEKIMI: { slotIndex: 6 } },
      }),
    );
    await expect(page.getByTestId('action-btn-TIDY_BLOCKED')).toHaveCount(0);
    await expect(page.getByTestId('disabled-hints-details')).toBeVisible();

    // 3. Two non-Abba Helpers (Nael + Mommy) together in Red Blocked slot 0 CAN unblock!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r, i) => (i === 0 ? { ...r, state: 'BLOCKED' } : r)),
        activeHelperId: 'NAEL',
        actionsRemaining: 2,
        helpers: { NAEL: { slotIndex: 0 }, MOMMY: { slotIndex: 0 }, ABBA: { slotIndex: 2 }, MEKIMI: { slotIndex: 6 } },
      }),
    );
    await page.getByTestId('action-btn-TIDY_BLOCKED').click();
    s = await getState(page);
    expect(s.rooms[0].state).toBe('CLEAR');
    expect(s.actionsRemaining).toBe(1);
    await assertGameInvariants(page, tracker);
  });

  test('Team Chores, auto-refill to 4, Cluttered restriction & Nael Learning Tower Power (blocked still disallowed)', async ({
    page,
  }) => {
    const tracker = attachHealthMonitors(page);
    await page.goto('/?seed=12');
    await page.getByTestId('start-game-btn').click();

    // 1. Abba + Mommy in Cluttered Kitchen (WITHOUT Nael) -> Team Chore blocked, Tidy available!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r, i) => (i === 0 ? { ...r, state: 'CLUTTERED' } : r)),
        choreRowIds: [KITCHEN_TEAM.id, FILLER_CHORES[0].id, FILLER_CHORES[1].id, FILLER_CHORES[2].id],
        choreDeckIds: [FILLER_CHORES[3].id, FILLER_CHORES[4].id],
        activeHelperId: 'ABBA',
        actionsRemaining: 2,
        helpers: { ABBA: { slotIndex: 0 }, MOMMY: { slotIndex: 0 }, NAEL: { slotIndex: 2 }, MEKIMI: { slotIndex: 6 } },
      }),
    );

    await expect(page.getByTestId(`action-btn-TEAM_${KITCHEN_TEAM.id}`)).toHaveCount(0);

    // Tidy Cluttered slot 0 -> now Team Chore becomes playable -> finish it via Mission Chip!
    await page.getByTestId('room-quick-tidy-0').click();
    await expect(page.getByTestId(`mission-chip-${KITCHEN_TEAM.id}`)).toHaveAttribute('data-playable', 'true');
    await page.getByTestId(`mission-chip-${KITCHEN_TEAM.id}`).click();

    let s = await getState(page);
    expect(s.doneChores.some((c) => c.id === KITCHEN_TEAM.id)).toBe(true);
    expect(s.choreRow).toHaveLength(4); // Instant auto-refill from Mission Deck!
    expect(s.choreDeck).toHaveLength(1);
    expect(s.phase).toBe('EVENT_READY');

    // 2. Nael's Learning Tower Power: Mommy's turn sharing CLUTTERED Kitchen with Nael -> CAN finish Team Chore!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r, i) => (i === 0 ? { ...r, state: 'CLUTTERED' } : r)),
        choreRowIds: [KITCHEN_TEAM.id, FILLER_CHORES[0].id, FILLER_CHORES[1].id, FILLER_CHORES[2].id],
        choreDeckIds: [FILLER_CHORES[3].id],
        activeHelperId: 'MOMMY',
        actionsRemaining: 2,
        helpers: { MOMMY: { slotIndex: 0 }, NAEL: { slotIndex: 0 }, ABBA: { slotIndex: 2 }, MEKIMI: { slotIndex: 6 } },
      }),
    );

    const learningTowerBtn = page.getByTestId(`action-btn-TEAM_${KITCHEN_TEAM.id}`);
    await expect(learningTowerBtn).toContainText('Learning Tower Power!');
    await learningTowerBtn.click();
    s = await getState(page);
    expect(s.doneChores.some((c) => c.id === KITCHEN_TEAM.id)).toBe(true);
    expect(s.actionsRemaining).toBe(1);

    // 3. Even WITH Nael, a Red BLOCKED Kitchen forbids Team Chores!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r, i) => (i === 0 ? { ...r, state: 'BLOCKED' } : r)),
        choreRowIds: [KITCHEN_TEAM.id, FILLER_CHORES[0].id, FILLER_CHORES[1].id, FILLER_CHORES[2].id],
        choreDeckIds: [FILLER_CHORES[3].id],
        activeHelperId: 'NAEL',
        actionsRemaining: 2,
        helpers: { NAEL: { slotIndex: 0 }, MOMMY: { slotIndex: 0 }, ABBA: { slotIndex: 2 }, MEKIMI: { slotIndex: 6 } },
      }),
    );
    await expect(page.getByTestId(`action-btn-TEAM_${KITCHEN_TEAM.id}`)).toHaveCount(0);
    await assertGameInvariants(page, tracker);
  });

  test('Mommy Errand Express (1 FREE in Cluttered, 2nd paid in Cluttered, 0-AP Free Deliver window) & Free Handoff in Blocked room', async ({
    page,
  }) => {
    const tracker = attachHealthMonitors(page);
    await page.goto('/?seed=13');
    await page.getByTestId('start-game-btn').click();

    // 1. Mommy in CLUTTERED Kitchen with 2 Kitchen->Table Errands!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r) => ({ ...r, state: 'CLUTTERED' })),
        choreRowIds: [
          KITCHEN_TO_TABLE_ERRAND.id,
          KITCHEN_TO_TABLE_ERRAND_2.id,
          FILLER_CHORES[0].id,
          FILLER_CHORES[1].id,
        ],
        choreDeckIds: [FILLER_CHORES[2].id, FILLER_CHORES[3].id],
        activeHelperId: 'MOMMY',
        actionsRemaining: 2,
        mommyFreeErrandUsed: false,
        helpers: { MOMMY: { slotIndex: 0 }, ABBA: { slotIndex: 2 }, NAEL: { slotIndex: 5 }, MEKIMI: { slotIndex: 8 } },
      }),
    );

    // 1st Pick Up in Cluttered Kitchen is FREE (actionsRemaining stays 2!)
    const freePickup = page.getByTestId(`action-btn-PICKUP_${KITCHEN_TO_TABLE_ERRAND.id}`);
    await expect(freePickup).toContainText('FREE');
    await freePickup.click();
    let s = await getState(page);
    expect(s.actionsRemaining).toBe(2);
    expect(s.mommyFreeErrandUsed).toBe(true);
    expect(s.helpers.MOMMY.carriedErrands).toHaveLength(1);
    await expect(page.getByTestId(`carried-errand-MOMMY-${KITCHEN_TO_TABLE_ERRAND.id}`)).toBeVisible();

    // 2nd Pick Up in Cluttered Kitchen STILL works (no carry limit!) and spends 1 Action!
    await page.getByTestId(`action-btn-PICKUP_${KITCHEN_TO_TABLE_ERRAND_2.id}`).click();
    s = await getState(page);
    expect(s.actionsRemaining).toBe(1);
    expect(s.helpers.MOMMY.carriedErrands).toHaveLength(2);

    // 2. Mommy uses 2 Walks to land on Cluttered Table (slot 3) with 0 Actions left & unused Free Errand -> stays in TURN for FREE Deliver!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r) => ({ ...r, state: 'CLUTTERED' })),
        choreRowIds: [FILLER_CHORES[0].id, FILLER_CHORES[1].id, FILLER_CHORES[2].id, FILLER_CHORES[3].id],
        choreDeckIds: [FILLER_CHORES[4].id],
        activeHelperId: 'MOMMY',
        actionsRemaining: 2,
        mommyFreeErrandUsed: false,
        helpers: {
          MOMMY: { slotIndex: 1, carriedIds: [KITCHEN_TO_TABLE_ERRAND.id] },
          ABBA: { slotIndex: 2 },
          NAEL: { slotIndex: 5 },
          MEKIMI: { slotIndex: 8 },
        },
      }),
    );

    // Walk 1: slot 1 -> slot 0; Walk 2: slot 0 -> slot 3 (Cluttered Table)
    await page.getByTestId('room-slot-0').click();
    await page.getByTestId('room-slot-3').click();

    s = await getState(page);
    expect(s.helpers.MOMMY.slotIndex).toBe(3);
    expect(s.actionsRemaining).toBe(0);
    expect(s.phase).toBe('TURN'); // Held open for FREE Deliver!

    const freeDeliver = page.getByTestId(`action-btn-DELIVER_${KITCHEN_TO_TABLE_ERRAND.id}`);
    await expect(freeDeliver).toBeVisible();
    await freeDeliver.click();

    s = await getState(page);
    expect(s.doneChores.some((c) => c.id === KITCHEN_TO_TABLE_ERRAND.id)).toBe(true);
    expect(s.phase).toBe('EVENT_READY'); // Auto-advanced smoothly!

    // 3. Free Handoff (Give & Take, 0 Actions) works inside a RED BLOCKED room, even at 0 Actions remaining!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r, i) => (i === 4 ? { ...r, state: 'BLOCKED' } : r)),
        choreRowIds: [FILLER_CHORES[0].id, FILLER_CHORES[1].id, FILLER_CHORES[2].id, FILLER_CHORES[3].id],
        choreDeckIds: [FILLER_CHORES[4].id],
        activeHelperId: 'ABBA',
        actionsRemaining: 0,
        helpers: {
          ABBA: { slotIndex: 4, carriedIds: [KITCHEN_TO_TABLE_ERRAND.id] },
          MEKIMI: { slotIndex: 4, carriedIds: [] },
          NAEL: { slotIndex: 2 },
          MOMMY: { slotIndex: 8 },
        },
      }),
    );

    await page.getByTestId(`action-btn-GIVE_${KITCHEN_TO_TABLE_ERRAND.id}_TO_MEKIMI`).click();
    s = await getState(page);
    expect(s.actionsRemaining).toBe(0);
    expect(s.helpers.ABBA.carriedErrands).toHaveLength(0);
    expect(s.helpers.MEKIMI.carriedErrands).toHaveLength(1);
    expect(s.phase).toBe('TURN'); // Still in TURN so player can take back or click Done!

    await page.getByTestId(`action-btn-TAKE_${KITCHEN_TO_TABLE_ERRAND.id}_FROM_MEKIMI`).click();
    s = await getState(page);
    expect(s.helpers.ABBA.carriedErrands).toHaveLength(1);
    expect(s.helpers.MEKIMI.carriedErrands).toHaveLength(0);

    await page.getByTestId('end-actions-btn').click();
    s = await getState(page);
    expect(s.phase).toBe('EVENT_READY');
    await assertGameInvariants(page, tracker);
  });
});
