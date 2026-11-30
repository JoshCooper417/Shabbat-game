import { expect, test } from '@playwright/test';
import { CHORE_DECK } from '../src/data/cards';
import {
  assertGameInvariants,
  assertInViewport,
  attachHealthMonitors,
  buildScenario,
  getState,
  getUndoDepth,
  loadScenario,
} from './helpers/browserAgent';

const ERRAND_1 = CHORE_DECK.find((c) => c.type === 'ERRAND')!;
const FILLER_CHORES = CHORE_DECK.filter((c) => c.id !== ERRAND_1.id);

const STANDARD_9_ROOMS = [
  { zone: 'KITCHEN' as const, state: 'CLEAR' as const },
  { zone: 'KITCHEN' as const, state: 'CLUTTERED' as const },
  { zone: 'DOWNSTAIRS' as const, state: 'CLUTTERED' as const },
  { zone: 'TABLE' as const, state: 'CLUTTERED' as const },
  { zone: 'DOWNSTAIRS' as const, state: 'BLOCKED' as const },
  { zone: 'DOWNSTAIRS' as const, state: 'CLEAR' as const },
  { zone: 'TABLE' as const, state: 'CLEAR' as const },
  { zone: 'UPSTAIRS' as const, state: 'CLEAR' as const },
  { zone: 'UPSTAIRS' as const, state: 'CLEAR' as const },
];

test.describe('02 · All 3 Household Tools, Substeps & Mobile Viewport Ergonomics', () => {
  test('Strategic Snack Summons: Toolbox click scrolls picker in-view, Cancel cleans undo, and all 3 pick targets (Board Figurine, Helper Seat, Substep Button) work', async ({
    page,
  }) => {
    const tracker = attachHealthMonitors(page);
    await page.goto('/?seed=21');
    await page.getByTestId('start-game-btn').click();

    const makeSnackScenario = () =>
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS,
        choreRowIds: [FILLER_CHORES[0].id, FILLER_CHORES[1].id, FILLER_CHORES[2].id, FILLER_CHORES[3].id],
        choreDeckIds: [FILLER_CHORES[4].id],
        readyToolKinds: ['SNACK_SUMMONS'],
        activeHelperId: 'ABBA',
        actionsRemaining: 2,
        helpers: {
          ABBA: { slotIndex: 0, carriedIds: [] },
          NAEL: { slotIndex: 2, carriedIds: [ERRAND_1.id] },
          MOMMY: { slotIndex: 8, carriedIds: [] },
          MEKIMI: { slotIndex: 6, carriedIds: [] },
        },
      });

    // PATH A: Click Use from Family Toolbox -> substep MUST scroll into visible viewport -> Cancel cleans state & undo!
    await loadScenario(page, makeSnackScenario());
    await page.getByTestId('tool-use-SNACK_SUMMONS').click();

    const substepPanel = page.getByTestId('substep-panel');
    await expect(substepPanel).toHaveAttribute('data-substep-kind', 'SNACK_SUMMONS_PICK');
    await assertInViewport(page, substepPanel);

    // Toolbox button swaps to ✕ Cancel while substep active
    await expect(page.getByTestId('tool-cancel-SNACK_SUMMONS')).toBeVisible();
    await page.getByTestId('tool-cancel-SNACK_SUMMONS').click();

    let s = await getState(page);
    expect(s.phase).toBe('TURN');
    expect(s.actionsRemaining).toBe(2);
    expect(await getUndoDepth(page)).toBe(0);

    // PATH B: Click Strategic Snack Summons -> click glowing NAEL figurine DIRECTLY on the 3x3 House!
    await page.getByTestId('tool-use-SNACK_SUMMONS').click();
    await page.getByTestId('board-figurine-NAEL').click();

    s = await getState(page);
    expect(s.phase).toBe('TURN');
    expect(s.actionsRemaining).toBe(1);
    expect(s.helpers.NAEL.slotIndex).toBe(0); // Joined Abba!
    expect(s.helpers.NAEL.carriedErrands.map((e) => e.id)).toContain(ERRAND_1.id); // Carried Errands travel with teammate!
    expect(s.readyTools).toHaveLength(0);
    expect(s.eventDiscard.some((e) => e.category === 'TOOL' && e.card.kind === 'SNACK_SUMMONS')).toBe(true);
    await expect(page.getByTestId('board-figurine-NAEL')).toHaveAttribute('data-slot', '0');
    await assertGameInvariants(page, tracker);

    // PATH C: Summon MOMMY via highlighted Helper Seat card button!
    await loadScenario(page, makeSnackScenario());
    await page.getByTestId('tool-use-SNACK_SUMMONS').click();
    await page.getByTestId('helper-summon-btn-MOMMY').click();

    s = await getState(page);
    expect(s.helpers.MOMMY.slotIndex).toBe(0);
    expect(s.actionsRemaining).toBe(1);

    // PATH D: Summon MEKIMI via ActionPanel Substep button!
    await loadScenario(page, makeSnackScenario());
    await page.getByTestId('tool-use-SNACK_SUMMONS').click();
    await page.getByTestId('snack-pick-MEKIMI').click();

    s = await getState(page);
    expect(s.helpers.MEKIMI.slotIndex).toBe(0);
    expect(s.actionsRemaining).toBe(1);

    // EDGE CASE: All teammates already in active room -> Snack Summons NOT playable, hint shown!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS,
        readyToolKinds: ['SNACK_SUMMONS'],
        activeHelperId: 'ABBA',
        actionsRemaining: 2,
        helpers: { ABBA: { slotIndex: 0 }, NAEL: { slotIndex: 0 }, MOMMY: { slotIndex: 0 }, MEKIMI: { slotIndex: 0 } },
      }),
    );
    await expect(page.getByTestId('tool-use-SNACK_SUMMONS')).toHaveCount(0);
    await expect(page.getByTestId('disabled-hints-details')).toBeVisible();
    await assertGameInvariants(page, tracker);
  });

  test('Ice Coffee Boost: picks up to 2 Cluttered rooms on board (excludes Blocked), rotates 3rd pick, clears both to Event Discard, and disables when 0 Cluttered', async ({
    page,
  }) => {
    const tracker = attachHealthMonitors(page);
    await page.goto('/?seed=22');
    await page.getByTestId('start-game-btn').click();

    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS, // Slots 1, 2, 3 are CLUTTERED; slot 4 is BLOCKED
        readyToolKinds: ['ICE_COFFEE'],
        activeHelperId: 'ABBA',
        actionsRemaining: 2,
      }),
    );

    await page.getByTestId('tool-use-ICE_COFFEE').click();
    const substep = page.getByTestId('substep-panel');
    await expect(substep).toHaveAttribute('data-substep-kind', 'ICE_COFFEE_PICK');
    await assertInViewport(page, substep);

    // Blocked slot 4 is NOT an eligible Ice Coffee target!
    await expect(page.getByTestId('room-slot-4')).toHaveAttribute('data-clickable', 'false');
    await expect(page.getByTestId('ice-coffee-confirm')).toBeDisabled();

    // Pick slots 1, 2, then 3 on the 3x3 House -> rotating max-2 keeps [2, 3]!
    await page.getByTestId('room-slot-1').click();
    await page.getByTestId('room-slot-2').click();
    await page.getByTestId('room-slot-3').click();

    let s = await getState(page);
    expect(s.pendingSubstep?.kind === 'ICE_COFFEE_PICK' ? s.pendingSubstep.selectedSlots : []).toEqual([2, 3]);

    await page.getByTestId('ice-coffee-confirm').click();

    s = await getState(page);
    expect(s.phase).toBe('TURN');
    expect(s.actionsRemaining).toBe(1);
    expect(s.rooms[1].state).toBe('CLUTTERED');
    expect(s.rooms[2].state).toBe('CLEAR');
    expect(s.rooms[3].state).toBe('CLEAR');
    expect(s.rooms[4].state).toBe('BLOCKED'); // Untouched!
    expect(s.readyTools).toHaveLength(0);
    expect(s.eventDiscard.some((e) => e.category === 'TOOL' && e.card.kind === 'ICE_COFFEE')).toBe(true);
    await assertGameInvariants(page, tracker);

    // Edge case: 0 Cluttered rooms -> Ice Coffee Boost disabled!
    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS.map((r) => ({ ...r, state: r.state === 'CLUTTERED' ? 'CLEAR' : r.state })),
        readyToolKinds: ['ICE_COFFEE'],
        activeHelperId: 'ABBA',
        actionsRemaining: 2,
      }),
    );
    await expect(page.getByTestId('tool-use-ICE_COFFEE')).toHaveCount(0);
    await expect(page.getByTestId('disabled-hints-details')).toBeVisible();
    await assertGameInvariants(page, tracker);
  });

  test('Cousin Aviel Drops By!: stacks 2 shields on Shabbat Clock and blocks end-of-round flip (boxing 1 spent shield)', async ({
    page,
  }) => {
    const tracker = attachHealthMonitors(page);
    await page.goto('/?seed=23');
    await page.getByTestId('start-game-btn').click();

    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS,
        readyToolKinds: ['EARLY_PREP', 'EARLY_PREP'],
        clockShieldCount: 0,
        clockFlippedCount: 0,
        activeHelperId: 'MEKIMI',
        turnInRound: 4,
        actionsRemaining: 2,
        eventDeckSpec: [{ category: 'TOOL', kind: 'SNACK_SUMMONS' }],
      }),
    );

    // Play 1st Cousin Aviel Shield
    await page.getByTestId('tool-use-EARLY_PREP').first().click();
    await expect(page.getByTestId('clock-shield-badge')).toContainText('Cousin Aviel');
    await expect(page.getByTestId('clock-card-0')).toHaveAttribute('data-shielded', 'true');

    // Play 2nd Cousin Aviel Shield (stackable!) -> spends 2nd Action -> EVENT_READY
    await page.getByTestId('tool-use-EARLY_PREP').first().click();
    await expect(page.getByTestId('clock-shield-badge')).toContainText('×2');
    await expect(page.getByTestId('clock-card-1')).toHaveAttribute('data-shielded', 'true');

    let s = await getState(page);
    expect(s.clockShields).toHaveLength(2);
    expect(s.phase).toBe('EVENT_READY');

    // Flip Event (draws Snack Summons tool) -> Advance End of Round 1!
    await page.getByTestId('flip-event-btn').click();
    await expect(page.getByTestId('advance-turn-btn')).toContainText('Cousin Aviel Shields Clock!');
    await page.getByTestId('advance-turn-btn').click();

    s = await getState(page);
    expect(s.round).toBe(2);
    expect(s.activeHelperId).toBe('ABBA');
    expect(s.clockRow.filter((c) => c.flipped)).toHaveLength(0); // Shield blocked the flip!
    expect(s.clockShields).toHaveLength(1); // 1 shield left!
    expect(s.boxedTools.some((t) => t.kind === 'EARLY_PREP')).toBe(true); // Spent shield boxed!
    await assertGameInvariants(page, tracker);
  });

  test('Living Shabbat Table: Tap-Sightlines highlight matching rooms + banner, and Final Round triggers Shabbat candlelight glow', async ({
    page,
  }) => {
    const tracker = attachHealthMonitors(page);
    await page.goto('/?seed=24');
    await page.getByTestId('start-game-btn').click();

    const tableTeam = CHORE_DECK.find((c) => c.type === 'TEAM_CHORE' && c.zone === 'TABLE')!;
    const fillers = CHORE_DECK.filter((c) => c.id !== tableTeam.id);

    await loadScenario(
      page,
      buildScenario({
        roomSpecs: STANDARD_9_ROOMS,
        choreRowIds: [tableTeam.id, fillers[0].id, fillers[1].id, fillers[2].id],
        choreDeckIds: [fillers[3].id],
        clockLength: 6,
        clockFlippedCount: 5, // Final Round!
        activeHelperId: 'ABBA',
        actionsRemaining: 2,
        helpers: { ABBA: { slotIndex: 0 }, NAEL: { slotIndex: 2 }, MOMMY: { slotIndex: 8 }, MEKIMI: { slotIndex: 6 } },
      }),
    );

    // Final Round triggers twilight sunset glow + twin Shabbat candles!
    await expect(page.locator('.app-shell')).toHaveAttribute('data-sunset-phase', 'twilight');
    await expect(page.getByTestId('shabbat-candles')).toBeVisible();

    // Tap non-playable Table Team Chore -> highlights both Table rooms (slots 3 & 6) + shows readable banner!
    await page.getByTestId(`mission-chip-${tableTeam.id}`).click();
    await expect(page.getByTestId('sightline-banner')).toBeVisible();
    await expect(page.getByTestId('sightline-banner')).toContainText(tableTeam.title);
    await expect(page.getByTestId('room-slot-3')).toHaveAttribute('data-sightline', 'true');
    await expect(page.getByTestId('room-slot-6')).toHaveAttribute('data-sightline', 'true');
    await expect(page.getByTestId('room-slot-0')).toHaveAttribute('data-sightline', 'false');

    // Clear Sightline banner cleanly
    await page.getByTestId('clear-sightline-btn').click();
    await expect(page.getByTestId('sightline-banner')).toHaveCount(0);
    await expect(page.getByTestId('room-slot-3')).toHaveAttribute('data-sightline', 'false');
    await assertGameInvariants(page, tracker);
  });

  test('Blind-playtest regressions: fixed mobile dock & auto-scroll, ? States popover bounds/dismiss, crowded figurines, unclipped errand destination, Next/Later tags, and Coach non-redundancy', async ({
    page,
  }, testInfo) => {
    const tracker = attachHealthMonitors(page);
    const isMobile = testInfo.project.name === 'mobile';
    await page.goto('/?seed=25');

    // 1. Mobile Start Screen CTA is near/above the fold (< 860px, down from 1477px)
    const startBtn = page.getByTestId('start-game-btn');
    await expect(startBtn).toBeVisible();
    if (isMobile) {
      const startBox = await startBtn.boundingBox();
      expect(startBox).not.toBeNull();
      expect(startBox!.y).toBeLessThan(820);
    }

    await startBtn.click();

    // Load scenario with 3 Helpers in Room 0 (Kitchen), Abba carrying an Errand -> Table,
    // plus an Upstairs Errand pickable in Room 7 & Room 8 (for Coach non-redundancy check on Mekimi/Abba)
    const kitchenErrand = CHORE_DECK.find((c) => c.type === 'ERRAND' && c.zone === 'KITCHEN')!;
    const tableDestErrand = CHORE_DECK.find(
      (c) => c.type === 'ERRAND' && c.endZone === 'TABLE' && c.id !== kitchenErrand.id,
    )!;
    const fillers = CHORE_DECK.filter(
      (c) => c.id !== kitchenErrand.id && c.id !== tableDestErrand.id && c.zone !== 'KITCHEN',
    );

    await loadScenario(
      page,
      buildScenario({
        roomSpecs: [
          { zone: 'KITCHEN', state: 'CLEAR' },
          { zone: 'KITCHEN', state: 'CLEAR' },
          { zone: 'DOWNSTAIRS', state: 'CLEAR' },
          { zone: 'TABLE', state: 'CLEAR' },
          { zone: 'DOWNSTAIRS', state: 'BLOCKED' },
          { zone: 'DOWNSTAIRS', state: 'CLEAR' },
          { zone: 'TABLE', state: 'CLEAR' },
          { zone: 'UPSTAIRS', state: 'CLEAR' },
          { zone: 'UPSTAIRS', state: 'CLEAR' },
        ],
        choreRowIds: [kitchenErrand.id, fillers[0].id, fillers[1].id, fillers[2].id],
        choreDeckIds: [fillers[3].id],
        activeHelperId: 'ABBA',
        turnInRound: 1,
        actionsRemaining: 2,
        helpers: {
          ABBA: { slotIndex: 0, carriedIds: [tableDestErrand.id] },
          NAEL: { slotIndex: 0, carriedIds: [] },
          MOMMY: { slotIndex: 0, carriedIds: [] },
          MEKIMI: { slotIndex: 8, carriedIds: [] },
        },
        eventDeckSpec: [{ category: 'TOOL', kind: 'SNACK_SUMMONS' }],
      }),
    );

    // 2. ? States popover stays 100% inside viewport AND closes via Escape, outside click, and ✕ button
    const statesToggle = page.getByTestId('room-states-toggle');
    await statesToggle.click();
    const popover = page.getByTestId('room-states-popover');
    await expect(popover).toBeVisible();

    const popBounds = await popover.evaluate((el) => {
      const r = el.getBoundingClientRect();
      return { left: r.left, right: r.right, top: r.top, bottom: r.bottom, vw: window.innerWidth };
    });
    expect(popBounds.left).toBeGreaterThanOrEqual(0);
    expect(popBounds.right).toBeLessThanOrEqual(popBounds.vw + 1);

    // Dismiss with Escape
    await page.keyboard.press('Escape');
    await expect(popover).toHaveCount(0);

    // Re-open and dismiss by clicking outside
    await statesToggle.click();
    await expect(popover).toBeVisible();
    await page.locator('.playmat-title').click();
    await expect(popover).toHaveCount(0);

    // Re-open and dismiss with explicit ✕ button
    await statesToggle.click();
    await expect(popover).toBeVisible();
    await page.getByTestId('room-states-close').click();
    await expect(popover).toHaveCount(0);

    // 3. Mobile 3-Helper crowded room: figurines NEVER overlap top Zone pill!
    if (isMobile) {
      const overlapCheck = await page.evaluate(() => {
        const slot = document.querySelector('[data-testid="room-slot-0"]')!;
        const pill = slot.querySelector('.zone-pill')!.getBoundingClientRect();
        const figs = Array.from(slot.querySelectorAll('.figurine-piece')).map((el) =>
          el.getBoundingClientRect(),
        );
        return { pillBottom: pill.bottom, minFigTop: Math.min(...figs.map((f) => f.top)) };
      });
      expect(overlapCheck.minFigTop).toBeGreaterThanOrEqual(overlapCheck.pillBottom - 2);
    }

    // 4. Carried Errand pill destination ("→ Table") is ALWAYS 100% visible (not clipped behind ellipsis!)
    const destSpan = page.getByTestId(`carried-errand-dest-ABBA-${tableDestErrand.id}`);
    await expect(destSpan).toBeVisible();
    await expect(destSpan).toContainText('→ Table');
    const destFit = await destSpan.evaluate((el) => {
      const dr = el.getBoundingClientRect();
      const pr = el.parentElement!.getBoundingClientRect();
      return { destWidth: dr.width, destRight: dr.right, pillRight: pr.right };
    });
    expect(destFit.destWidth).toBeGreaterThan(24);
    expect(destFit.destRight).toBeLessThanOrEqual(destFit.pillRight + 2);

    // 5. Turn-order badges: only immediate next helper (Nael) shows "Next"; Mommy & Mekimi show "Later"
    await expect(page.getByTestId('helper-seat-NAEL').locator('.seat-status-tag')).toHaveText('Next');
    await expect(page.getByTestId('helper-seat-MOMMY').locator('.seat-status-tag')).toHaveText('Later');
    await expect(page.getByTestId('helper-seat-MEKIMI').locator('.seat-status-tag')).toHaveText('Later');

    // 6. CoachBanner does NOT suggest walking from Kitchen slot 0 -> Kitchen slot 1 for the SAME Kitchen errand!
    const coachTips = await page.locator('.coach-tips-list li').allTextContents();
    expect(coachTips.some((t) => t.startsWith('Right here:') && t.includes(kitchenErrand.title))).toBe(true);
    expect(coachTips.some((t) => t.startsWith('Move →') && t.includes(kitchenErrand.title))).toBe(false);

    // 7. Mobile sticky bottom dock is genuinely position: fixed at bottom of viewport & drives Flip -> Next Helper -> scroll to top!
    if (isMobile) {
      const dock = page.getByTestId('mobile-turn-dock');
      await expect(dock).toBeVisible();
      const dockMetrics = await dock.evaluate((el) => {
        const s = window.getComputedStyle(el);
        const r = el.getBoundingClientRect();
        return { position: s.position, bottom: r.bottom, top: r.top, vh: window.innerHeight };
      });
      expect(dockMetrics.position).toBe('fixed');
      expect(dockMetrics.bottom).toBeLessThanOrEqual(dockMetrics.vh + 2);
      expect(dockMetrics.top).toBeGreaterThanOrEqual(dockMetrics.vh - 96);

      // End actions early -> Flip Event from fixed bottom dock -> stale action-note-banner hides during Event Reveal
      await page.getByTestId('end-actions-btn').click();
      await expect(page.getByTestId('mobile-dock-flip-btn')).toBeVisible();
      await page.getByTestId('mobile-dock-flip-btn').click();
      await expect(page.getByTestId('event-reveal-box')).toBeVisible();
      await expect(page.getByTestId('action-note-banner')).toHaveCount(0);

      // Advance to Nael via fixed bottom dock -> smoothly scrolls back to top (3x3 House in view!)
      await page.getByTestId('mobile-dock-advance-btn').click();
      await expect.poll(async () => page.evaluate(() => window.scrollY)).toBeLessThanOrEqual(12);
      const s = await getState(page);
      expect(s.activeHelperId).toBe('NAEL');
    }

    await assertGameInvariants(page, tracker);
  });
});

