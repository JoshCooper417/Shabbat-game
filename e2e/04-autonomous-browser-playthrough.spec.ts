import { expect, test } from '@playwright/test';
import {
  attachHealthMonitors,
  playAutonomousBrowserGame,
} from './helpers/browserAgent';

test.describe('04 · Autonomous Unscripted Browser-Agent Full Playthroughs (Zero State Injection)', () => {
  test.setTimeout(120_000);
  test('agent plays a complete Beginner game from Start Screen to VICTORY clicking only real UI controls', async ({
    page,
  }) => {
    const tracker = attachHealthMonitors(page);
    const summary = await playAutonomousBrowserGame(page, tracker, {
      difficulty: 'BEGINNER',
      seed: 101,
      strategy: 'WIN_COOP',
    });

    expect(summary.outcome).toBe('WON');
    expect(summary.doneChores).toBe(10);
    expect(summary.movesClicked).toBeGreaterThan(0);
    expect(summary.eventsFlipped).toBeGreaterThan(0);
  });

  test('agent plays a complete Standard game (15 Missions, Friday Crunch, Time Flies & 2 starting clutter) from Start Screen to VICTORY', async ({
    page,
  }) => {
    const tracker = attachHealthMonitors(page);
    const summary = await playAutonomousBrowserGame(page, tracker, {
      difficulty: 'STANDARD',
      seed: 207,
      strategy: 'WIN_COOP',
    });

    expect(summary.outcome).toBe('WON');
    expect(summary.doneChores).toBe(15);
    expect(summary.movesClicked).toBeGreaterThan(0);
    expect(summary.eventsFlipped).toBeGreaterThan(0);
  });

  test('agent plays a complete game through Shabbat Begins! sunset clock to DEFEAT and verifies Play Again', async ({
    page,
  }) => {
    const tracker = attachHealthMonitors(page);
    const summary = await playAutonomousBrowserGame(page, tracker, {
      difficulty: 'STANDARD',
      seed: 303,
      strategy: 'RUN_OUT_CLOCK',
    });

    expect(summary.outcome).toBe('LOST');
    expect(summary.eventsFlipped).toBeGreaterThanOrEqual(4);

    // Clicking Play Again resets cleanly into Round 1 Turn 1
    await page.getByTestId('play-again-btn').click();
    await expect(page.getByTestId('endgame-modal')).toHaveCount(0);
    await expect(page.getByTestId('topbar-round-chip')).toContainText('R1 · T1/4');
  });
});
