import { expect, test } from '@playwright/test';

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
});
