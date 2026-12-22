import { expect, test } from '@playwright/test';
import { openNavMenuIfMobile } from './helpers/browserAgent';

test.describe('Wave 9: Friday Crunch, AI Coach Worker, and Balagan Gremlin 1v3', () => {
  test('triggers 2-card Friday Crunch when 3 or fewer face-down Clocks remain and runs AI Coach Worker', async ({
    page,
  }) => {
    await page.goto('/?seed=77');
    await page.getByTestId('diff-STANDARD').click();
    await page.getByTestId('start-game-btn').click();

    // Verify AI Coach button runs the MAZ1 Web Worker and displays a suggestion
    await page.getByTestId('ai-coach-suggest-btn').click();
    await expect(page.getByTestId('ai-coach-result')).toBeVisible({ timeout: 25_000 });
    await expect(page.getByTestId('ai-coach-result')).toContainText('AI Coach');

    // Load a scenario with 3 face-down Clock cards remaining (Friday Crunch active!)
    await page.evaluate(() => {
      const api = window.__SHABBAT_E2E__!;
      const cur = api.getState()!;
      const next = {
        ...cur,
        clockRow: cur.clockRow.map((c, idx) => (idx < 3 ? { ...c, flipped: true } : c)),
        eventDrawsPlanned: 2,
        eventDrawsRemaining: 2,
        phase: 'EVENT_READY' as const,
      };
      api.loadScenario(next);
    });

    await expect(page.getByTestId('topbar-crunch-chip')).toBeVisible();

    // Flip Event 1 of 2 (use whichever flip button is visible on mobile vs desktop)
    const flipBtn = page
      .locator('[data-testid="flip-event-btn"], [data-testid="mobile-dock-flip-btn"]')
      .locator('visible=true')
      .first();
    await flipBtn.click();

    const stateAfterFlip1 = await page.evaluate(() => window.__SHABBAT_E2E__!.getState()!);
    expect(stateAfterFlip1.phase).toBe('EVENT_RESOLVED');
    expect(stateAfterFlip1.eventDrawsRemaining).toBe(1);

    // Advance -> should stay on ABBA in EVENT_READY for Event 2 of 2!
    const advBtn = page
      .locator('[data-testid="advance-turn-btn"], [data-testid="mobile-dock-advance-btn"]')
      .locator('visible=true')
      .first();
    await advBtn.click();

    const stateBeforeFlip2 = await page.evaluate(() => window.__SHABBAT_E2E__!.getState()!);
    expect(stateBeforeFlip2.activeHelperId).toBe('ABBA');
    expect(stateBeforeFlip2.phase).toBe('EVENT_READY');
    expect(stateBeforeFlip2.eventDrawsRemaining).toBe(1);
  });

  test('plays a full Gremlin Pass-and-Play round with privacy curtain and 3-card refill loop', async ({
    page,
  }) => {
    await page.goto('/?seed=19');
    await page.getByTestId('mode-GREMLIN').click();
    await page.getByTestId('gremlin-ctrl-PASS_AND_PLAY').click();
    await page.getByTestId('gremlin-missions-10').click();
    await page.getByTestId('gremlin-helper-MEKIMI').click();
    await page.getByTestId('start-gremlin-btn').click();

    await expect(page.getByTestId('gremlin-board-view')).toBeVisible();

    // End all 3 Team Shabbat turns -> Privacy Curtain appears
    for (let i = 0; i < 3; i++) {
      await page.getByTestId('gremlin-team-end-turn').click();
    }
    await expect(page.getByTestId('gremlin-privacy-curtain')).toBeVisible();
    await page.getByTestId('gremlin-curtain-continue').click();
    await expect(page.getByTestId('gremlin-hand-box')).toBeVisible();

    // Play 3 Gremlin Slow-Down cards one at a time
    for (let play = 0; play < 3; play++) {
      await page.getByTestId('gremlin-hand-card-0').click();
      const targetRoom = page.locator('[data-testid^="gremlin-room-"].gremlin-target').first();
      await expect(targetRoom).toBeVisible();
      await targetRoom.click();
    }

    // Verify 72-card conservation and end-of-round transition (TEAM_CURTAIN or GREMLIN_WIN)
    const count = await page.evaluate(() => window.__SHABBAT_E2E__!.countGremlinCards());
    expect(count).toBe(72);
    const gState = await page.evaluate(() => window.__SHABBAT_E2E__!.getGremlinState()!);
    expect(['TEAM_CURTAIN', 'GREMLIN_WIN']).toContain(gState.phase);
  });

  test('runs Gremlin GAZ1 Web Worker AI automatically in Team vs. AI Gremlin mode', async ({
    page,
  }) => {
    await page.goto('/?seed=27');
    await page.getByTestId('mode-GREMLIN').click();
    await page.getByTestId('gremlin-ctrl-TEAM_VS_AI').click();
    await page.getByTestId('gremlin-ai-FAST').click();
    await page.getByTestId('start-gremlin-btn').click();

    await expect(page.getByTestId('gremlin-board-view')).toBeVisible();

    // End all 3 Team turns -> AI Gremlin automatically plays all 3 Slow-Down cards via Web Worker and advances to Round 2!
    for (let i = 0; i < 3; i++) {
      await page.getByTestId('gremlin-team-end-turn').click();
    }

    await expect
      .poll(
        async () => {
          const s = await page.evaluate(() => window.__SHABBAT_E2E__!.getGremlinState());
          return s ? `${s.round}:${s.phase}` : 'none';
        },
        { timeout: 30_000 },
      )
      .toMatch(/^(2:TEAM_TURN|\d+:GREMLIN_WIN)$/);

    const count = await page.evaluate(() => window.__SHABBAT_E2E__!.countGremlinCards());
    expect(count).toBe(72);
  });

  test('verifies Kid Guide p.14 link, Cover p.1 jump, Coach label, and 500px Mission/Clock layout', async ({
    page,
  }) => {
    // 1. Start Screen: Coach checkbox label never claims "On" when unchecked
    await page.goto('/?seed=77');
    const coachLabel = page.locator('label.coach-checkbox');
    await expect(coachLabel).toHaveText('Live Turn Coach');
    await page.getByTestId('coach-toggle').uncheck();
    await expect(coachLabel).toHaveText('Live Turn Coach');
    await expect(coachLabel).not.toContainText('On');

    // 2. How to Play opens p.14, Cover (p.1) jumps to p.1, Kid's Guide (p.14) returns to p.14
    await openNavMenuIfMobile(page);
    await page.getByTestId('nav-howto-btn').click();
    await expect(page.getByTestId('booklet-modal')).toBeVisible();
    await expect(page.getByTestId('booklet-page-label')).toContainText('Page 14 of 16');
    await page.getByTestId('booklet-cover-btn').click();
    await expect(page.getByTestId('booklet-page-label')).toContainText('Page 1 of 16');
    await expect(page.getByTestId('booklet-kids-btn')).toContainText('p.14');
    await page.getByTestId('booklet-kids-btn').click();
    await expect(page.getByTestId('booklet-page-label')).toContainText('Page 14 of 16');
    await expect(page.getByTestId('booklet-page-label')).toContainText("Kid's first-game guide");
    await page.getByTestId('modal-close-btn').click();

    // 3. Narrow 500px viewport with 2 Cousin Aviel shields on the Clock
    await page.setViewportSize({ width: 500, height: 844 });
    await page.getByTestId('start-game-btn').click();
    await expect(page.getByTestId('room-slot-0')).toBeVisible();

    await page.evaluate(() => {
      const api = window.__SHABBAT_E2E__!;
      const cur = api.getState()!;
      const shields = [...cur.clockShields];
      const boxed = [...cur.boxedTools];
      const ready = [...cur.readyTools];
      const deck = [...cur.eventDeck];
      const pullShield = () => {
        const bi = boxed.findIndex((t) => t.kind === 'EARLY_PREP');
        if (bi >= 0) return boxed.splice(bi, 1)[0];
        const ri = ready.findIndex((t) => t.kind === 'EARLY_PREP');
        if (ri >= 0) return ready.splice(ri, 1)[0];
        const di = deck.findIndex((e) => e.category === 'TOOL' && e.card.kind === 'EARLY_PREP');
        if (di >= 0) {
          const ev = deck.splice(di, 1)[0];
          return ev.category === 'TOOL' ? ev.card : null;
        }
        return null;
      };
      while (shields.length < 2) {
        const sh = pullShield();
        if (!sh) break;
        shields.push(sh);
      }
      api.loadScenario({
        ...cur,
        clockShields: shields,
        boxedTools: boxed,
        readyTools: ready,
        eventDeck: deck,
      });
    });

    await expect(page.getByTestId('clock-shield-badge')).toBeVisible();

    // Mission cards: 2 per row at 500px
    const cards = page.locator('.living-mission-grid .living-phys-card');
    await expect(cards).toHaveCount(4);
    const boxes = await Promise.all([0, 1, 2, 3].map((i) => cards.nth(i).boundingBox()));
    expect(boxes.every(Boolean)).toBe(true);
    expect(Math.abs(boxes[0]!.y - boxes[1]!.y)).toBeLessThan(6);
    expect(boxes[2]!.y).toBeGreaterThan(boxes[0]!.y + boxes[0]!.height * 0.5);

    // Zoom button sits in the lower half, clear of the top zone label
    const zoomBtn = cards.nth(0).locator('.living-card-zoom-btn');
    const zoomBox = await zoomBtn.boundingBox();
    expect(zoomBox).not.toBeNull();
    expect(zoomBox!.y).toBeGreaterThan(boxes[0]!.y + boxes[0]!.height * 0.5);

    // Clock row wraps with zero horizontal scrollbar, and page has zero horizontal overflow
    const overflow = await page.evaluate(() => {
      const row = document.querySelector('.clock-strip.living-zone .clock-cards-row') as HTMLElement;
      return {
        rowScrollW: row.scrollWidth,
        rowClientW: row.clientWidth,
        rowOverflowX: getComputedStyle(row).overflowX,
        docScrollW: document.documentElement.scrollWidth,
        docClientW: document.documentElement.clientWidth,
      };
    });
    expect(overflow.rowOverflowX).toBe('visible');
    expect(overflow.rowScrollW).toBeLessThanOrEqual(overflow.rowClientW + 1);
    expect(overflow.docScrollW).toBeLessThanOrEqual(overflow.docClientW + 1);
  });

  test('verifies Gremlin turn heading, singular Action pluralization, carried errands display, and Abba Clutter Guard', async ({
    page,
  }) => {
    await page.goto('/?seed=19');
    await page.getByTestId('mode-GREMLIN').click();
    await page.getByTestId('gremlin-ctrl-PASS_AND_PLAY').click();
    await page.getByTestId('gremlin-missions-10').click();
    await page.getByTestId('gremlin-helper-MOMMY').click();
    await page.getByTestId('start-gremlin-btn').click();
    await expect(page.getByTestId('gremlin-board-view')).toBeVisible();

    // 1. Singular "1 Action left" after spending 1 Action
    await expect(page.getByTestId('gremlin-turn-heading')).toHaveText('Team Shabbat: Abba · 2 Actions left');
    await page.locator('[data-testid^="gremlin-room-"].clickable').first().click();
    await expect(page.getByTestId('gremlin-turn-heading')).toHaveText('Team Shabbat: Abba · 1 Action left');
    await expect(page.getByTestId('gremlin-turn-heading')).not.toContainText('1 Actions');

    // 2. Carried errand appears on helper chip AND in the Carried Errands strip
    const carriedTitle = await page.evaluate(() => {
      const api = window.__SHABBAT_E2E__!;
      const cur = api.getGremlinState()!;
      const errIdx = cur.choreRow.findIndex((c) => c.type === 'ERRAND');
      const err = errIdx >= 0 ? cur.choreRow[errIdx] : cur.choreDeck.find((c) => c.type === 'ERRAND')!;
      const nextRow = errIdx >= 0 ? cur.choreRow.filter((c) => c.id !== err.id) : cur.choreRow;
      const nextDeck = errIdx >= 0 ? cur.choreDeck : cur.choreDeck.filter((c) => c.id !== err.id);
      api.loadGremlinScenario({
        ...cur,
        choreRow: nextRow,
        choreDeck: nextDeck,
        helpers: {
          ...cur.helpers,
          ABBA: { ...cur.helpers.ABBA, carriedErrands: [err] },
        },
      });
      return err.title;
    });
    await expect(page.getByTestId('gremlin-helper-chip-ABBA')).toContainText(carriedTitle);
    await expect(page.getByTestId('gremlin-carried-strip')).toBeVisible();
    await expect(page.getByTestId('gremlin-carried-strip')).toContainText('Abba');
    await expect(page.getByTestId('gremlin-carried-strip')).toContainText(carriedTitle);

    // 3. After last Team helper ends turn, side panel names Mommy as Gremlin (not Team!) behind curtain
    for (let i = 0; i < 3; i++) {
      await page.getByTestId('gremlin-team-end-turn').click();
    }
    await expect(page.getByTestId('gremlin-privacy-curtain')).toBeVisible();
    await expect(page.getByTestId('gremlin-turn-heading')).toContainText('Gremlin’s Turn (Mommy)');
    await expect(page.getByTestId('gremlin-turn-heading')).not.toContainText('Team Shabbat');

    // Reveal hand -> heading shows Gremlin's Turn (Mommy)
    await page.getByTestId('gremlin-curtain-continue').click();
    await expect(page.getByTestId('gremlin-turn-heading')).toContainText('Gremlin’s Turn (Mommy)');
    await expect(page.getByTestId('gremlin-turn-heading')).toContainText('3 plays left');

    // 4. Abba standing in a Cluttered room matching Gremlin's card: labeled "Guarded by Abba",
    //    NOT highlighted red as .gremlin-target, and clicking confirms Abba's Clutter Guard cancels the flip
    const guardedSlot = await page.evaluate(() => {
      const api = window.__SHABBAT_E2E__!;
      const cur = api.getGremlinState()!;
      const card0 = cur.gremlinHand[0];
      const zone =
        card0.kind === 'SINGLE_ZONE' && card0.zone
          ? card0.zone
          : card0.kind === 'DOUBLE_TROUBLE' && card0.zones
            ? card0.zones[0]
            : 'KITCHEN';
      const targetRoom = cur.rooms.find((r) => r.card.zone === zone)!;
      api.loadGremlinScenario({
        ...cur,
        rooms: cur.rooms.map((r) =>
          r.slotIndex === targetRoom.slotIndex ? { ...r, state: 'CLUTTERED' } : r,
        ),
        helpers: {
          ...cur.helpers,
          ABBA: { ...cur.helpers.ABBA, slotIndex: targetRoom.slotIndex },
        },
      });
      return targetRoom.slotIndex;
    });

    await page.getByTestId('gremlin-hand-card-0').click();
    const guardedRoom = page.getByTestId(`gremlin-room-${guardedSlot}`);
    await expect(page.getByTestId(`gremlin-abba-guard-${guardedSlot}`)).toContainText('Guarded by Abba');
    await expect(guardedRoom).not.toHaveClass(/(?:^|\s)gremlin-target(?:\s|$)/);
    await expect(guardedRoom).toHaveClass(/(?:^|\s)gremlin-target-guarded(?:\s|$)/);

    // Clicking confirms Abba's Clutter Guard holds and cancels the Blocked flip
    await guardedRoom.click();
    await expect(page.getByTestId('gremlin-last-note')).toContainText("Abba's Clutter Guard canceled");
    const roomStateAfter = await page.evaluate(
      (slot) => window.__SHABBAT_E2E__!.getGremlinState()!.rooms[slot].state,
      guardedSlot,
    );
    expect(roomStateAfter).toBe('CLUTTERED');

    // 5. On GREMLIN_WIN end screen, side panel still names Gremlin, never Team Shabbat
    await page.evaluate(() => {
      const api = window.__SHABBAT_E2E__!;
      const cur = api.getGremlinState()!;
      api.loadGremlinScenario({
        ...cur,
        phase: 'GREMLIN_WIN',
        lossKind: 'TOTAL_BALAGAN',
        lossReason: 'Total Balagan! 5 rooms are Red Blocked — Gremlin wins!',
      });
    });
    await expect(page.getByTestId('gremlin-endgame-modal')).toBeVisible();
    await expect(page.getByTestId('gremlin-turn-heading')).toContainText('Balagan Gremlin (Mommy) Wins!');
    await expect(page.getByTestId('gremlin-turn-heading')).not.toContainText('Team Shabbat');
  });

  test('verifies AI Coach room name/qualitative outlook/reason, AI cancel on switch, and AI Gremlin recap', async ({
    page,
  }) => {
    // 1. Coop AI Coach shows room name (never bare "Walk (1 Action)"), qualitative outlook (no "% est. win"), and a Why reason
    await page.goto('/?seed=77');
    await page.getByTestId('diff-STANDARD').click();
    await page.getByTestId('start-game-btn').click();
    await page.getByTestId('ai-coach-suggest-btn').click();

    const coachResult = page.getByTestId('ai-coach-result');
    await expect(coachResult).toBeVisible({ timeout: 25_000 });
    await expect(coachResult).not.toContainText('% est. win');
    await expect(coachResult).not.toContainText('AI Coach: Walk (1 Action)');
    await expect(coachResult).not.toContainText('AI Coach: Turbo Crawl (1 Action)');
    await expect(coachResult).toContainText(
      /(Strong position|Looking good|Close race|Tough spot|Long shot)/,
    );
    const reasonEl = page.getByTestId('ai-coach-reason');
    await expect(reasonEl).toBeVisible();
    await expect(reasonEl).toContainText(/Why:\s+\S.{8,}/);

    // 2. Exiting GREMLIN_VS_AI while AI Team is thinking and starting TEAM_VS_AI clears thinking banner & enables buttons
    await openNavMenuIfMobile(page);
    await page.getByTestId('nav-menu-btn').click();
    await page.getByTestId('mode-GREMLIN').click();
    await page.getByTestId('gremlin-ctrl-GREMLIN_VS_AI').click();
    await page.getByTestId('gremlin-ai-BALANCED').click();
    await page.getByTestId('start-gremlin-btn').click();
    await expect(page.getByTestId('ai-thinking-banner')).toContainText('Neural-Network AI thinking');

    // Immediately leave via Menu while AI is thinking, then start Team vs AI Gremlin
    await openNavMenuIfMobile(page);
    await page.getByTestId('nav-menu-btn').click();
    await page.getByTestId('mode-GREMLIN').click();
    await page.getByTestId('gremlin-ctrl-TEAM_VS_AI').click();
    await page.getByTestId('gremlin-ai-FAST').click();
    await page.getByTestId('start-gremlin-btn').click();

    await expect(page.getByTestId('gremlin-board-view')).toBeVisible();
    await expect(page.getByTestId('ai-thinking-banner')).toHaveCount(0);
    await expect(page.getByTestId('gremlin-team-end-turn')).toBeEnabled();

    // 3. End all 3 Team turns -> AI Gremlin plays 3 cards + End-of-Round Clock flip, all listed in persistent recap panel
    for (let i = 0; i < 3; i++) {
      await page.getByTestId('gremlin-team-end-turn').click();
    }
    await expect
      .poll(
        async () => {
          const s = await page.evaluate(() => window.__SHABBAT_E2E__!.getGremlinState());
          return s ? `${s.round}:${s.phase}` : 'none';
        },
        { timeout: 30_000 },
      )
      .toMatch(/^(2:TEAM_TURN|\d+:GREMLIN_WIN)$/);

    const recap = page.getByTestId('gremlin-ai-recap');
    await expect(recap).toBeVisible();
    await expect(recap).toContainText('What AI Gremlin');
    await expect(recap).toContainText('Gremlin Play 1/3');
    const gState = await page.evaluate(() => window.__SHABBAT_E2E__!.getGremlinState()!);
    if (gState.round === 2) {
      await expect(recap).toContainText('Gremlin Play 2/3');
      await expect(recap).toContainText('Gremlin Play 3/3');
      await expect(recap).toContainText(/(Friday Afternoon flipped|Cousin Aviel)/);
    }
  });
});

