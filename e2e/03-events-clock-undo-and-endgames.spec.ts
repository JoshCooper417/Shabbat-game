import { expect, test } from '@playwright/test';
import { CHORE_DECK, SLOW_DOWN_DECK } from '../src/data/cards';
import {
  assertGameInvariants,
  attachHealthMonitors,
  buildScenario,
  clickUndo,
  getState,
  loadScenario,
  openNavMenuIfMobile,
} from './helpers/browserAgent';

const KITCHEN_TEAM = CHORE_DECK.find((c) => c.type === 'TEAM_CHORE' && c.zone === 'KITCHEN')!;
const KITCHEN_TO_TABLE_ERRAND = CHORE_DECK.find(
  (c) => c.type === 'ERRAND' && c.zone === 'KITCHEN' && c.endZone === 'TABLE',
)!;
const DOUBLE_TROUBLE_SD = SLOW_DOWN_DECK.find((s) => s.kind === 'DOUBLE_TROUBLE')!;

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

test.describe('03 · All Event Types, Abba Clutter Guard, Reshuffle, Undo, Modals & Win/Loss Endgames', () => {
  test('Cluttered-First targeting, Abba Always-On Clutter Guard, All-Blocked harmless hit, Double Trouble & Tool draw', async ({
    page,
  }) => {
    const tracker = attachHealthMonitors(page);
    await page.goto('/?seed=31');
    await page.getByTestId('start-game-btn').click();

    // 1. Universal Cluttered-First: slot 0 Kitchen is CLEAR, slot 1 Kitchen is CLUTTERED -> Kitchen Slow-Down MUST hit slot 1 (Blocked) first!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r, i) => (i === 1 ? { ...r, state: 'CLUTTERED' } : r)),
        activeHelperId: 'NAEL',
        turnInRound: 2,
        phase: 'EVENT_READY',
        actionsRemaining: 0,
        helpers: { ABBA: { slotIndex: 0 }, NAEL: { slotIndex: 2 }, MOMMY: { slotIndex: 8 }, MEKIMI: { slotIndex: 6 } },
        eventDeckSpec: [
          { category: 'SLOW_DOWN', kind: 'SINGLE_ZONE', zone: 'KITCHEN' },
          { category: 'SLOW_DOWN', kind: 'SINGLE_ZONE', zone: 'KITCHEN' },
          { category: 'SLOW_DOWN', kind: 'SINGLE_ZONE', zone: 'KITCHEN' },
        ],
      }),
    );

    await page.getByTestId('flip-event-btn').click();
    let s = await getState(page);
    expect(s.rooms[1].state).toBe('BLOCKED'); // Cluttered flipped to Blocked first!
    expect(s.rooms[0].state).toBe('CLEAR'); // Untouched!
    await expect(page.getByTestId('room-slot-1')).toHaveAttribute('data-room-state', 'BLOCKED');

    // 2. Abba's Always-On Clutter Guard: Abba stands in Cluttered slot 0 -> Kitchen Slow-Down triggers BARRIER (room stays CLUTTERED!)
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r, i) =>
          i === 0 ? { ...r, state: 'CLUTTERED' } : i === 1 ? { ...r, state: 'BLOCKED' } : r,
        ),
        activeHelperId: 'NAEL',
        turnInRound: 2,
        phase: 'EVENT_READY',
        actionsRemaining: 0,
        helpers: { ABBA: { slotIndex: 0 }, NAEL: { slotIndex: 2 }, MOMMY: { slotIndex: 8 }, MEKIMI: { slotIndex: 6 } },
        eventDeckSpec: [{ category: 'SLOW_DOWN', kind: 'SINGLE_ZONE', zone: 'KITCHEN' }],
      }),
    );
    await page.getByTestId('flip-event-btn').click();
    s = await getState(page);
    expect(s.rooms[0].state).toBe('CLUTTERED'); // Protected by Abba!
    await expect(page.locator('[data-note-kind="BARRIER"]')).toBeVisible();

    // 3. All Kitchen rooms already BLOCKED -> harmless ALL_BLOCKED note!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r) => (r.zone === 'KITCHEN' ? { ...r, state: 'BLOCKED' } : r)),
        activeHelperId: 'NAEL',
        phase: 'EVENT_READY',
        actionsRemaining: 0,
        eventDeckSpec: [{ category: 'SLOW_DOWN', kind: 'SINGLE_ZONE', zone: 'KITCHEN' }],
      }),
    );
    await page.getByTestId('flip-event-btn').click();
    await expect(page.locator('[data-note-kind="ALL_BLOCKED"]')).toBeVisible();

    // 4. Double Trouble Slow-Down hits BOTH listed zones in 1 flip!
    const [z1, z2] = DOUBLE_TROUBLE_SD.zones!;
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS,
        activeHelperId: 'NAEL',
        phase: 'EVENT_READY',
        actionsRemaining: 0,
        eventDeckSpec: [{ category: 'SLOW_DOWN', id: DOUBLE_TROUBLE_SD.id }],
      }),
    );
    await page.getByTestId('flip-event-btn').click();
    s = await getState(page);
    expect(s.rooms.some((r) => r.card.zone === z1 && r.state === 'CLUTTERED')).toBe(true);
    expect(s.rooms.some((r) => r.card.zone === z2 && r.state === 'CLUTTERED')).toBe(true);

    // 5. Event Flip draws Household Tool -> added straight to Family Toolbox (no cap — 4th tool!)
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS,
        readyToolKinds: ['ICE_COFFEE', 'SNACK_SUMMONS', 'EARLY_PREP'],
        activeHelperId: 'ABBA',
        phase: 'EVENT_READY',
        actionsRemaining: 0,
        eventDeckSpec: [{ category: 'TOOL', kind: 'ICE_COFFEE' }],
      }),
    );
    await page.getByTestId('flip-event-btn').click();
    s = await getState(page);
    expect(s.readyTools).toHaveLength(4);
    await expect(page.locator('[data-note-kind="TOOL_READY"]')).toBeVisible();
    await assertGameInvariants(page, tracker);
  });

  test('Time Flies (boxed + Clock flip first + Kitchen hit; Shield blocks Clock; Final Clock triggers immediate LOST)', async ({
    page,
  }) => {
    const tracker = attachHealthMonitors(page);
    await page.goto('/?seed=32');
    await page.getByTestId('start-game-btn').click();

    // A. Standard Time Flies with safe Clock left: flips Clock #1, hits Kitchen, and returns Time Flies to BOX!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS,
        clockFlippedCount: 0,
        clockShieldCount: 0,
        activeHelperId: 'ABBA',
        phase: 'EVENT_READY',
        actionsRemaining: 0,
        eventDeckSpec: [{ category: 'SLOW_DOWN', kind: 'TIME_FLIES' }],
      }),
    );
    await page.getByTestId('flip-event-btn').click();
    let s = await getState(page);
    expect(s.phase).toBe('EVENT_RESOLVED');
    expect(s.clockRow.filter((c) => c.flipped)).toHaveLength(1);
    expect(s.rooms[0].state).toBe('CLUTTERED'); // Kitchen hit!
    expect(s.boxedSlowDowns.some((sd) => sd.kind === 'TIME_FLIES')).toBe(true); // Boxed, NOT discarded!
    expect(s.eventDiscard.some((e) => e.category === 'SLOW_DOWN' && e.card.kind === 'TIME_FLIES')).toBe(false);

    // B. Time Flies with Cousin Aviel Shield active -> consumes Shield (0 Clock flipped), STILL hits Kitchen!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS,
        clockFlippedCount: 2,
        clockShieldCount: 1,
        activeHelperId: 'ABBA',
        phase: 'EVENT_READY',
        actionsRemaining: 0,
        eventDeckSpec: [{ category: 'SLOW_DOWN', kind: 'TIME_FLIES' }],
      }),
    );
    await page.getByTestId('flip-event-btn').click();
    s = await getState(page);
    expect(s.clockRow.filter((c) => c.flipped)).toHaveLength(2); // Shield absorbed Clock flip!
    expect(s.clockShields).toHaveLength(0);
    expect(s.rooms[0].state).toBe('CLUTTERED'); // Kitchen STILL hit!
    await expect(page.locator('[data-note-kind="CLOCK_SHIELDED"]')).toBeVisible();

    // C. Time Flies when ONLY Shabbat Begins! remains unflipped (unshielded) -> IMMEDIATE LOST MODAL!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS,
        clockLength: 6,
        clockFlippedCount: 5, // Only index 5 (Shabbat Begins!) remains!
        clockShieldCount: 0,
        activeHelperId: 'ABBA',
        phase: 'EVENT_READY',
        actionsRemaining: 0,
        eventDeckSpec: [{ category: 'SLOW_DOWN', kind: 'TIME_FLIES' }],
      }),
    );
    await page.getByTestId('flip-event-btn').click();
    await expect(page.getByTestId('endgame-modal')).toBeVisible();
    await expect(page.getByTestId('endgame-modal')).toHaveAttribute('data-outcome', 'LOST');
    await expect(page.getByTestId('endgame-lead')).toContainText('WHAT Time?!');
    await assertGameInvariants(page, tracker);
  });

  test('Empty Event Deck reshuffles single Event Discard (including spent Reusable Tools!) back into play', async ({
    page,
  }) => {
    const tracker = attachHealthMonitors(page);
    await page.goto('/?seed=33');
    await page.getByTestId('start-game-btn').click();

    // Empty eventDeck, 1 spent Ice Coffee Tool sitting in eventDiscard!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS,
        activeHelperId: 'ABBA',
        phase: 'EVENT_READY',
        actionsRemaining: 0,
        readyToolKinds: [],
        eventDeckSpec: [],
        eventDiscardSpec: [{ category: 'TOOL', kind: 'ICE_COFFEE' }],
        exactEventDeck: true,
      }),
    );

    await page.getByTestId('flip-event-btn').click();
    await expect(page.getByTestId('event-reshuffled-banner')).toBeVisible();

    const s = await getState(page);
    expect(s.readyTools.some((t) => t.kind === 'ICE_COFFEE')).toBe(true);
    expect(s.eventDiscard).toHaveLength(0);
    await assertGameInvariants(page, tracker);
  });

  test('Immediate Win on Final Team Chore & Final Mommy Free Deliver + End-of-Round Loss + Play Again', async ({
    page,
  }) => {
    const tracker = attachHealthMonitors(page);
    await page.goto('/?seed=34');
    await page.getByTestId('start-game-btn').click();

    // A. Immediate Win on Final Team Chore (with 1 Action still left -> skips Event & Clock flip!)
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS,
        choreRowIds: [KITCHEN_TEAM.id],
        choreDeckIds: [],
        doneChoreIds: CHORE_DECK.filter((c) => c.id !== KITCHEN_TEAM.id).slice(0, 12).map((c) => c.id),
        activeHelperId: 'ABBA',
        actionsRemaining: 2,
        helpers: { ABBA: { slotIndex: 0 }, NAEL: { slotIndex: 0 }, MOMMY: { slotIndex: 8 }, MEKIMI: { slotIndex: 6 } },
      }),
    );
    await page.getByTestId(`action-btn-TEAM_${KITCHEN_TEAM.id}`).click();
    await expect(page.getByTestId('endgame-modal')).toBeVisible();
    await expect(page.getByTestId('endgame-modal')).toHaveAttribute('data-outcome', 'WON');
    await expect(page.getByTestId('endgame-title')).toContainText('Shabbat Shalom');

    // B. Immediate Win on Final Delivered Errand via Mommy's FREE Deliver at 0 Actions remaining!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r) => ({ ...r, state: 'CLUTTERED' })),
        choreRowIds: [],
        choreDeckIds: [],
        doneChoreIds: CHORE_DECK.filter((c) => c.id !== KITCHEN_TO_TABLE_ERRAND.id)
          .slice(0, 12)
          .map((c) => c.id),
        activeHelperId: 'MOMMY',
        actionsRemaining: 0,
        mommyFreeErrandUsed: false,
        helpers: {
          MOMMY: { slotIndex: 3, carriedIds: [KITCHEN_TO_TABLE_ERRAND.id] },
          ABBA: { slotIndex: 0 },
          NAEL: { slotIndex: 2 },
          MEKIMI: { slotIndex: 6 },
        },
      }),
    );
    await page.getByTestId(`action-btn-DELIVER_${KITCHEN_TO_TABLE_ERRAND.id}`).click();
    await expect(page.getByTestId('endgame-modal')).toHaveAttribute('data-outcome', 'WON');

    // C. Clean House Cleanup Phase: finishing last Chore with 1 Red Blocked room enters Cleanup Phase -> unblocking wins!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r, i) => (i === 1 ? { ...r, state: 'BLOCKED' } : r)),
        choreRowIds: [KITCHEN_TEAM.id],
        choreDeckIds: [],
        doneChoreIds: CHORE_DECK.filter((c) => c.id !== KITCHEN_TEAM.id).slice(0, 13).map((c) => c.id),
        activeHelperId: 'ABBA',
        actionsRemaining: 2,
        helpers: { ABBA: { slotIndex: 0 }, NAEL: { slotIndex: 0 }, MOMMY: { slotIndex: 8 }, MEKIMI: { slotIndex: 6 } },
      }),
    );
    await page.getByTestId(`action-btn-TEAM_${KITCHEN_TEAM.id}`).click();
    await expect(page.getByTestId('endgame-modal')).toHaveCount(0);
    await expect(page.getByTestId('cleanup-phase-banner')).toBeVisible();
    await expect(page.getByTestId('topbar-cleanhouse-chip')).toContainText('Cleanup: 1 Red!');

    // Abba walks into Blocked slot 1 -> on next turn or same turn? Only 1 AP left -> move into slot 1, then test unblock on next scenario
    // Load Cleanup Phase with Abba inside Blocked slot 1 and 1 AP -> Unblock wins immediately!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r, i) => (i === 1 ? { ...r, state: 'BLOCKED' } : r)),
        choreRowIds: [],
        choreDeckIds: [],
        doneChoreIds: CHORE_DECK.slice(0, 14).map((c) => c.id),
        activeHelperId: 'ABBA',
        actionsRemaining: 1,
        helpers: { ABBA: { slotIndex: 1 }, NAEL: { slotIndex: 0 }, MOMMY: { slotIndex: 8 }, MEKIMI: { slotIndex: 6 } },
      }),
    );
    await page.getByTestId('action-btn-TIDY_BLOCKED').click();
    await expect(page.getByTestId('endgame-modal')).toHaveAttribute('data-outcome', 'WON');
    await expect(page.getByTestId('endgame-blocked-stat')).toHaveText('0');

    // D. Cleanup Phase Loss when Shabbat Begins! flips with 0 chores left and 1 Red Blocked room -> distinct loss message!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r, i) => (i === 1 ? { ...r, state: 'BLOCKED' } : r)),
        choreRowIds: [],
        choreDeckIds: [],
        doneChoreIds: CHORE_DECK.slice(0, 14).map((c) => c.id),
        clockLength: 6,
        clockFlippedCount: 5,
        clockShieldCount: 0,
        activeHelperId: 'MEKIMI',
        turnInRound: 4,
        round: 6,
        phase: 'EVENT_READY',
        actionsRemaining: 0,
        eventDeckSpec: [{ category: 'TOOL', kind: 'ICE_COFFEE' }],
      }),
    );
    await page.getByTestId('flip-event-btn').click();
    await page.getByTestId('advance-turn-btn').click();
    await expect(page.getByTestId('endgame-modal')).toHaveAttribute('data-outcome', 'LOST');
    await expect(page.getByTestId('endgame-lead')).toContainText('All Missions done');
    await expect(page.getByTestId('endgame-lead')).toContainText('1 Red Blocked room');

    // E. End-of-Round Loss with chores left -> Play Again starts fresh game!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS,
        clockLength: 6,
        clockFlippedCount: 5, // Only Shabbat Begins! left
        clockShieldCount: 0,
        activeHelperId: 'MEKIMI',
        turnInRound: 4,
        round: 6,
        phase: 'EVENT_READY',
        actionsRemaining: 0,
        eventDeckSpec: [{ category: 'TOOL', kind: 'ICE_COFFEE' }],
      }),
    );
    await page.getByTestId('flip-event-btn').click();
    await page.getByTestId('advance-turn-btn').click();
    await expect(page.getByTestId('endgame-modal')).toHaveAttribute('data-outcome', 'LOST');
    await expect(page.getByTestId('endgame-lead')).toContainText('Missions left');

    await page.getByTestId('play-again-btn').click();
    await expect(page.getByTestId('endgame-modal')).toHaveCount(0);
    const fresh = await getState(page);
    expect(fresh.round).toBe(1);
    expect(fresh.phase).toBe('TURN');
    expect(fresh.activeHelperId).toBe('ABBA');
    await assertGameInvariants(page, tracker);
  });

  test('Undo across Move + Event Flip, plus Reference Modals (Blocked Room Inspect Flip, 16p Rulebook, 72-Card Gallery & Log)', async ({
    page,
  }) => {
    const tracker = attachHealthMonitors(page);
    await page.goto('/?seed=35');
    await page.getByTestId('start-game-btn').click();

    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r, i) => (i === 4 ? { ...r, state: 'BLOCKED' } : r)),
        activeHelperId: 'ABBA',
        actionsRemaining: 2,
        eventDeckSpec: [{ category: 'SLOW_DOWN', kind: 'SINGLE_ZONE', zone: 'KITCHEN' }],
      }),
    );

    // Move -> End Actions -> Flip Event -> Undo Event -> Undo End Actions -> Undo Move!
    await page.getByTestId('room-slot-1').click();
    await page.getByTestId('end-actions-btn').click();
    await page.getByTestId('flip-event-btn').click();

    let s = await getState(page);
    expect(s.phase).toBe('EVENT_RESOLVED');
    expect(s.rooms[0].state).toBe('CLUTTERED');

    await clickUndo(page);
    s = await getState(page);
    expect(s.phase).toBe('EVENT_READY');
    expect(s.rooms[0].state).toBe('CLEAR');

    await clickUndo(page);
    s = await getState(page);
    expect(s.phase).toBe('TURN');
    expect(s.actionsRemaining).toBe(1);

    await clickUndo(page);
    s = await getState(page);
    expect(s.helpers.ABBA.slotIndex).toBe(0);
    expect(s.actionsRemaining).toBe(2);

    // Inspect Blocked Room slot 4 -> opens on back side -> flip to front side -> close!
    await page.getByTestId('room-inspect-4').click();
    await expect(page.getByTestId('inspect-modal')).toBeVisible();
    await expect(page.getByTestId('inspect-modal-img')).toHaveAttribute('data-side', 'back');
    await page.getByTestId('inspect-flip-btn').click();
    await expect(page.getByTestId('inspect-modal-img')).toHaveAttribute('data-side', 'front');
    await page.getByTestId('modal-close-btn').click();
    await expect(page.getByTestId('inspect-modal')).toHaveCount(0);

    // Open 12-Page Co-op Rulebook -> flip to Page 2 -> close
    await openNavMenuIfMobile(page);
    await page.getByTestId('nav-rulebook-btn').click();
    await expect(page.getByTestId('booklet-modal')).toBeVisible();
    await expect(page.getByTestId('booklet-page-label')).toContainText('Page 1 of 12');
    await page.getByTestId('booklet-next-btn').click();
    await expect(page.getByTestId('booklet-page-label')).toContainText('Page 2 of 12');
    await page.getByTestId('modal-close-btn').click();

    // Open 72-Card Gallery -> close
    await openNavMenuIfMobile(page);
    await page.getByTestId('nav-gallery-btn').click();
    await expect(page.getByTestId('gallery-modal')).toBeVisible();
    await page.getByTestId('modal-close-btn').click();

    // Open Turn & Event Log -> close
    await openNavMenuIfMobile(page);
    await page.getByTestId('nav-log-btn').click();
    await expect(page.getByTestId('log-modal')).toBeVisible();
    await page.getByTestId('modal-close-btn').click();

    await assertGameInvariants(page, tracker);
  });
});
