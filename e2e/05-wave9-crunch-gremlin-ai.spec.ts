import { expect, test } from '@playwright/test';
import { openNavMenuIfMobile } from './helpers/browserAgent';

test.describe('Clean House Zero Crunch, AI Coach Worker, and Balagan Gremlin 1v4', () => {
  test('enforces Zero Crunch (1 Event/turn even at <=3 Clocks), Clean House Cleanup Phase, and runs AI Coach Worker', async ({
    page,
  }) => {
    await page.goto('/?seed=77');
    await page.getByTestId('diff-STANDARD').click();
    await page.getByTestId('start-game-btn').click();

    // Verify AI Coach button runs the MAZ2 Web Worker and displays a suggestion
    await page.getByTestId('ai-coach-suggest-btn').click();
    await expect(page.getByTestId('ai-coach-result')).toBeVisible({ timeout: 25_000 });
    await expect(page.getByTestId('ai-coach-result')).toContainText('AI Coach');

    // Load a scenario with 3 face-down Clock cards remaining -> Zero Crunch (strictly 1 Event/turn, NO Crunch chip!)
    await page.evaluate(() => {
      const api = window.__SHABBAT_E2E__!;
      const cur = api.getState()!;
      const next = {
        ...cur,
        clockRow: cur.clockRow.map((c, idx) => (idx < 3 ? { ...c, flipped: true } : c)),
        eventDrawsPlanned: 1,
        eventDrawsRemaining: 1,
        phase: 'EVENT_READY' as const,
      };
      api.loadScenario(next);
    });

    await expect(page.getByTestId('topbar-crunch-chip')).toHaveCount(0);
    await expect(page.getByTestId('topbar-cleanhouse-chip')).toBeVisible();

    // Flip 1 Event (use whichever flip button is visible on mobile vs desktop)
    const flipBtn = page
      .locator('[data-testid="flip-event-btn"], [data-testid="mobile-dock-flip-btn"]')
      .locator('visible=true')
      .first();
    await flipBtn.click();

    const stateAfterFlip = await page.evaluate(() => window.__SHABBAT_E2E__!.getState()!);
    expect(stateAfterFlip.phase).toBe('EVENT_RESOLVED');
    expect(stateAfterFlip.eventDrawsRemaining).toBe(0);

    // Advance -> moves directly to NAEL (no 2nd Event draw!)
    const advBtn = page
      .locator('[data-testid="advance-turn-btn"], [data-testid="mobile-dock-advance-btn"]')
      .locator('visible=true')
      .first();
    await advBtn.click();

    const stateAfterAdvance = await page.evaluate(() => window.__SHABBAT_E2E__!.getState()!);
    expect(stateAfterAdvance.activeHelperId).toBe('NAEL');
    expect(stateAfterAdvance.phase).toBe('TURN');
  });

  test('plays a full Mode 2 (1v4) Pass-and-Play Round-1 Head Start into interleaved Round-2 Gremlin privacy curtain', async ({
    page,
  }) => {
    await page.goto('/?seed=19');
    await page.getByTestId('mode-GREMLIN').click();
    await page.getByTestId('gremlin-ctrl-PASS_AND_PLAY').click();
    await page.getByTestId('gremlin-preset-FAMILY_EASY').click();
    await page.getByTestId('gremlin-missions-14').click();
    await page.getByTestId('start-gremlin-btn').click();

    await expect(page.getByTestId('gremlin-board-view')).toBeVisible();
    await expect(page.getByTestId('gremlin-r1-headstart')).toBeVisible();

    // Round 1 Head Start: all 4 Helpers end turn with ZERO privacy curtains!
    for (let i = 0; i < 4; i++) {
      await expect(page.getByTestId('gremlin-privacy-curtain')).toHaveCount(0);
      await page.getByTestId('gremlin-team-end-turn').click();
    }
    // Round 2 begins: Gremlin woke up with 3 cards; Abba acts first
    await expect(page.getByTestId('gremlin-turn-heading')).toContainText('Team Shabbat: Abba');
    await expect(page.getByTestId('gremlin-r1-headstart')).toHaveCount(0);
    await page.getByTestId('gremlin-team-end-turn').click();

    // Interleaved Privacy Curtain appears before Gremlin Play 1/4!
    await expect(page.getByTestId('gremlin-privacy-curtain')).toBeVisible();
    await expect(page.getByTestId('gremlin-curtain-continue')).toContainText('Play 1/4');
    await page.getByTestId('gremlin-curtain-continue').click();
    await expect(page.getByTestId('gremlin-hand-box')).toBeVisible();

    // Play 1 Gremlin Slow-Down card -> hand refills to 3 and TEAM_CURTAIN opens for Nael
    await page.getByTestId('gremlin-hand-card-0').click();
    const targetRoom = page.locator('[data-testid^="gremlin-room-"].gremlin-target').first();
    await expect(targetRoom).toBeVisible();
    await targetRoom.click();

    // Verify 72-card conservation and transition to Nael's curtain (or instant GREMLIN_WIN)
    const count = await page.evaluate(() => window.__SHABBAT_E2E__!.countGremlinCards());
    expect(count).toBe(72);
    const gState = await page.evaluate(() => window.__SHABBAT_E2E__!.getGremlinState()!);
    expect(['TEAM_CURTAIN', 'GREMLIN_WIN']).toContain(gState.phase);
    if (gState.phase === 'TEAM_CURTAIN') {
      expect(gState.activeHelperId).toBe('NAEL');
      expect(gState.gremlinHand.length).toBe(3);
    }
  });

  test('runs Gremlin GAZ2 (36x112) Web Worker AI automatically in Team vs. AI Gremlin mode', async ({
    page,
  }) => {
    await page.goto('/?seed=27');
    await page.getByTestId('mode-GREMLIN').click();
    await page.getByTestId('gremlin-ctrl-TEAM_VS_AI').click();
    await expect(page.getByTestId('gremlin-ai-CASUAL')).toBeVisible();
    await page.getByTestId('gremlin-ai-FAST').click();
    await page.getByTestId('start-gremlin-btn').click();

    await expect(page.getByTestId('gremlin-board-view')).toBeVisible();
    await expect(page.getByTestId('gremlin-r1-headstart')).toHaveCount(0);

    // STANDARD has Gremlin active in Round 1: Abba ends turn -> AI Gremlin plays Play 1/4 via Web Worker and passes to Nael!
    await page.getByTestId('gremlin-team-end-turn').click();

    await expect
      .poll(
        async () => {
          const s = await page.evaluate(() => window.__SHABBAT_E2E__!.getGremlinState());
          return s ? `${s.round}:${s.phase}:${s.activeHelperId}` : 'none';
        },
        { timeout: 30_000 },
      )
      .toMatch(/^(1:TEAM_TURN:NAEL|\d+:GREMLIN_WIN:.*)$/);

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

    // 2. How to Play opens p.11, fits cleanly within viewport (incl. mobile phone) with body scroll locked, Cover/Kid's/Gremlin all work
    await openNavMenuIfMobile(page);
    await page.getByTestId('nav-howto-btn').click();
    await expect(page.getByTestId('booklet-modal')).toBeVisible();
    await expect(page.getByTestId('booklet-page-label')).toContainText('Page 11 of 12');

    const fitCheck = await page.evaluate(() => {
      const card = document.querySelector('.booklet-modal-card')?.getBoundingClientRect();
      const img = document.querySelector('.booklet-page-img')?.getBoundingClientRect();
      const nextBtn = document.querySelector('[data-testid="booklet-next-btn"]')?.getBoundingClientRect();
      return {
        vw: window.innerWidth,
        vh: window.innerHeight,
        bodyOverflow: document.body.style.overflow,
        card: card ? { top: card.top, bottom: card.bottom, left: card.left, right: card.right } : null,
        img: img ? { top: img.top, bottom: img.bottom, left: img.left, right: img.right } : null,
        nextBtn: nextBtn ? { top: nextBtn.top, bottom: nextBtn.bottom } : null,
      };
    });
    expect(fitCheck.bodyOverflow).toBe('hidden');
    expect(fitCheck.card).not.toBeNull();
    expect(fitCheck.card!.top).toBeGreaterThanOrEqual(0);
    expect(fitCheck.card!.bottom).toBeLessThanOrEqual(fitCheck.vh + 1);
    expect(fitCheck.card!.left).toBeGreaterThanOrEqual(0);
    expect(fitCheck.card!.right).toBeLessThanOrEqual(fitCheck.vw + 1);
    expect(fitCheck.img).not.toBeNull();
    expect(fitCheck.img!.bottom).toBeLessThanOrEqual(fitCheck.vh + 1);
    expect(fitCheck.img!.right).toBeLessThanOrEqual(fitCheck.vw + 1);
    expect(fitCheck.nextBtn).not.toBeNull();
    expect(fitCheck.nextBtn!.bottom).toBeLessThanOrEqual(fitCheck.vh + 1);

    await page.getByTestId('booklet-cover-btn').click();
    await expect(page.getByTestId('booklet-page-label')).toContainText('Page 1 of 12');
    await expect(page.getByTestId('booklet-kids-btn')).toContainText('p.11');
    await page.getByTestId('booklet-kids-btn').click();
    await expect(page.getByTestId('booklet-page-label')).toContainText('Page 11 of 12');
    await expect(page.getByTestId('booklet-page-label')).toContainText("Kid's first-game guide");
    await page.getByTestId('booklet-tab-gremlin').click();
    await expect(page.getByTestId('booklet-page-label')).toContainText('Page 1 of 8');
    await page.getByTestId('booklet-next-btn').click();
    await expect(page.getByTestId('booklet-page-label')).toContainText('Page 2 of 8');
    await page.getByTestId('modal-close-btn').click();
    await expect.poll(() => page.evaluate(() => document.body.style.overflow)).toBe('');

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
    await page.getByTestId('gremlin-preset-FAMILY_EASY').click();
    await page.getByTestId('gremlin-missions-14').click();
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

    // 3. Round 1 Head Start: end all 4 Team turns -> Clock #1 -> Round 2 Abba -> end turn -> Gremlin Play 1/4 curtain
    for (let i = 0; i < 4; i++) {
      await page.getByTestId('gremlin-team-end-turn').click();
    }
    await expect(page.getByTestId('gremlin-turn-heading')).toContainText('Team Shabbat: Abba');
    await page.getByTestId('gremlin-team-end-turn').click();

    await expect(page.getByTestId('gremlin-privacy-curtain')).toBeVisible();
    await expect(page.getByTestId('gremlin-turn-heading')).toContainText('Gremlin’s Turn · Hand hidden (Play 1/4)');
    await expect(page.getByTestId('gremlin-turn-heading')).not.toContainText('Team Shabbat');

    // Reveal hand -> heading shows Gremlin's Turn · Play 1/4 this round
    await page.getByTestId('gremlin-curtain-continue').click();
    await expect(page.getByTestId('gremlin-turn-heading')).toContainText('Gremlin’s Turn · Play 1/4 this round');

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

    const guardedRoom = page.getByTestId(`gremlin-room-${guardedSlot}`);
    await expect(page.getByTestId(`gremlin-abba-guard-${guardedSlot}`)).toHaveText('🛡️ Guarded by Abba');

    // No Gremlin card is pre-selected when hand opens
    await expect(page.locator('.gremlin-hand-card.selected')).toHaveCount(0);
    await expect(page.locator('[data-testid^="gremlin-room-"].gremlin-target')).toHaveCount(0);

    await page.getByTestId('gremlin-hand-card-0').click();
    await expect(page.getByTestId(`gremlin-abba-guard-${guardedSlot}`)).toContainText(
      'Abba would cancel this card',
    );
    await expect(page.getByTestId(`gremlin-abba-guard-${guardedSlot}`)).not.toContainText(
      'flip canceled',
    );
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

    // 5. On GREMLIN_WIN end screen, side panel still names Gremlin, never Team Shabbat, and artwork uses lastGremlinCard
    const winCard = await page.evaluate(() => {
      const api = window.__SHABBAT_E2E__!;
      const cur = api.getGremlinState()!;
      const card =
        cur.gremlinDeck.find((c) => c.kind === 'SINGLE_ZONE') ?? cur.gremlinHand[0];
      api.loadGremlinScenario({
        ...cur,
        phase: 'GREMLIN_WIN',
        lossKind: 'TOTAL_BALAGAN',
        lastGremlinCard: card,
        lossReason: `Total Balagan! 6 rooms are Red Blocked (final blow: ${card.title}) — Gremlin wins!`,
      });
      return { title: card.title, frontImage: card.frontImage };
    });
    await expect(page.getByTestId('gremlin-endgame-modal')).toBeVisible();
    await expect(page.locator('.gremlin-end-art')).toHaveAttribute('alt', winCard.title);
    const endArtSrc = await page.locator('.gremlin-end-art').getAttribute('src');
    expect(endArtSrc).toContain(winCard.frontImage);
    await expect(page.getByTestId('gremlin-turn-heading')).toContainText('The Balagan Gremlin Wins!');
    await expect(page.getByTestId('gremlin-turn-heading')).not.toContainText('Team Shabbat');
  });

  test('verifies AI Coach move recommendation (no speculative reason), AI cancel on switch, and AI Gremlin recap', async ({
    page,
  }) => {
    // 1. Coop AI Coach shows exact move with room name (never bare "Walk (1 Action)") and no speculative Why reasoning
    await page.goto('/?seed=77');
    await page.getByTestId('diff-STANDARD').click();
    await page.getByTestId('start-game-btn').click();
    await page.getByTestId('ai-coach-suggest-btn').click();

    const coachResult = page.getByTestId('ai-coach-result');
    await expect(coachResult).toBeVisible({ timeout: 25_000 });
    await expect(coachResult).not.toContainText('% est. win');
    await expect(coachResult).not.toContainText('Strong position');
    await expect(coachResult).not.toContainText('AI Coach: Walk (1 Action)');
    await expect(coachResult).not.toContainText('AI Coach: Turbo Crawl (1 Action)');
    await expect(coachResult).not.toContainText('Why:');
    await expect(coachResult).toContainText('AI Coach:');
    await expect(page.getByTestId('ai-coach-reason')).toHaveCount(0);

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

    // Navbar switches to 8p Mode 2 rulebook and Gremlin topbar has no duplicate Menu button
    await openNavMenuIfMobile(page);
    await expect(page.getByTestId('nav-rulebook-btn')).toHaveText('Rulebook (8p)');
    await expect(page.locator('.gremlin-topbar button', { hasText: 'Menu' })).toHaveCount(0);
    const mobileToggle = page.getByTestId('mobile-menu-toggle');
    if (await mobileToggle.isVisible() && (await mobileToggle.getAttribute('aria-expanded')) === 'true') {
      await mobileToggle.click();
    }

    // 3. STANDARD has Gremlin active in Round 1: Abba ends turn -> AI Gremlin plays Play 1/4
    await expect(page.getByTestId('gremlin-turn-heading')).toContainText('Team Shabbat: Abba');
    await page.getByTestId('gremlin-team-end-turn').click();

    await expect
      .poll(
        async () => {
          const s = await page.evaluate(() => window.__SHABBAT_E2E__!.getGremlinState());
          return s ? `${s.round}:${s.phase}:${s.activeHelperId}` : 'none';
        },
        { timeout: 30_000 },
      )
      .toMatch(/^(1:TEAM_TURN:NAEL|\d+:GREMLIN_WIN:.*)$/);

    const recap = page.getByTestId('gremlin-ai-recap');
    await expect(recap).toBeVisible();
    await expect(recap).toContainText('What AI Gremlin');
    await expect(recap).toContainText('Gremlin Play 1/4');
    const gState = await page.evaluate(() => window.__SHABBAT_E2E__!.getGremlinState()!);
    if (gState.phase === 'TEAM_TURN' && gState.round === 1) {
      // Recap box shows entry without clipping
      const recapOverflow = await page.evaluate(() => {
        const list = document.querySelector('.gremlin-recap-list') as HTMLElement;
        return { scrollH: list.scrollHeight, clientH: list.clientHeight };
      });
      expect(recapOverflow.scrollH).toBeLessThanOrEqual(recapOverflow.clientH + 2);

      // Stale AI Gremlin status banner clears immediately after the player's first move
      await expect(page.getByTestId('ai-thinking-banner')).toBeVisible();
      await page.locator('[data-testid^="gremlin-room-"].clickable').first().click();
      await expect(page.getByTestId('ai-thinking-banner')).toHaveCount(0);
    }
  });

  test('verifies Gremlin safe-flips clock, Time Flies popup, fixed board width, disabled hints, 0-AP prompt, 3-helper spacing, and 500px layout', async ({
    page,
  }) => {
    // --- A. Narrow 500px Start Screen cover crop + Board above Missions on first screen ---
    await page.setViewportSize({ width: 500, height: 844 });
    await page.goto('/?seed=77');
    const coverStyle = await page.evaluate(() => {
      const img = document.querySelector('.start-cover-img') as HTMLElement;
      const cs = getComputedStyle(img);
      return { height: img.getBoundingClientRect().height, objectPos: cs.objectPosition };
    });
    expect(coverStyle.height).toBeGreaterThanOrEqual(165);
    expect(coverStyle.objectPos).toContain('26%');

    await page.getByTestId('start-game-btn').click();
    await expect(page.getByTestId('room-slot-0')).toBeVisible();

    const mobileLayout = await page.evaluate(() => {
      const board = document.getElementById('house-board-section')!.getBoundingClientRect();
      const missions = document.querySelector('.area-missions')!.getBoundingClientRect();
      return {
        boardTop: board.top,
        boardBottom: board.bottom,
        missionsTop: missions.top,
      };
    });
    expect(mobileLayout.boardTop).toBeLessThan(mobileLayout.missionsTop);
    expect(mobileLayout.boardTop).toBeLessThan(200);
    expect(mobileLayout.boardBottom).toBeLessThanOrEqual(844);

    // --- B. Regular game: 3 helpers in one room stand side-by-side without hiding middle helper + Ice Coffee guidance ---
    await page.setViewportSize({ width: 1280, height: 860 });
    await page.evaluate(() => {
      const api = window.__SHABBAT_E2E__!;
      const cur = api.getState()!;
      const rooms = cur.rooms.map((r, i) =>
        i === 1 || i === 2 ? { ...r, state: 'CLUTTERED' as const } : r,
      );
      api.loadScenario({
        ...cur,
        rooms,
        helpers: {
          ...cur.helpers,
          ABBA: { ...cur.helpers.ABBA, slotIndex: 0 },
          NAEL: { ...cur.helpers.NAEL, slotIndex: 0 },
          MOMMY: { ...cur.helpers.MOMMY, slotIndex: 0 },
          MEKIMI: { ...cur.helpers.MEKIMI, slotIndex: 8 },
        },
        phase: 'SUBSTEP',
        pendingSubstep: {
          kind: 'ICE_COFFEE_PICK',
          toolId: 'TOOL_ICE_COFFEE_1',
          selectedSlots: [1],
          eligibleSlots: [1, 2],
        },
      });
    });

    // Verify 3 helpers in Room 0 have cleanly ordered, non-tucked centers
    const figBoxes = await page.evaluate(() => {
      const slot = document.querySelector('[data-testid="room-slot-0"]')!;
      return Array.from(slot.querySelectorAll('.figurine-piece')).map((el) => {
        const r = el.getBoundingClientRect();
        return { left: r.left, right: r.right, top: r.top, cx: (r.left + r.right) / 2 };
      });
    });
    expect(figBoxes).toHaveLength(3);
    expect(figBoxes[1].cx - figBoxes[0].cx).toBeGreaterThan(24);
    expect(figBoxes[2].cx - figBoxes[1].cx).toBeGreaterThan(24);
    // Middle helper is not pushed vertically behind (-20px)
    expect(Math.abs(figBoxes[1].top - figBoxes[0].top)).toBeLessThan(15);

    // Ice Coffee substep Coach banner points clearly to "Clear Selected (1)"
    await expect(page.locator('.coach-card')).toContainText('Clear Selected (1)');

    // --- C. Gremlin mode: safe flips clock, fixed board width, disabled hints, 0-AP prompt, Time Flies end popup ---
    await page.getByTestId('nav-menu-btn').click();
    await page.getByTestId('mode-GREMLIN').click();
    await page.getByTestId('gremlin-ctrl-PASS_AND_PLAY').click();
    await page.getByTestId('gremlin-preset-STANDARD').click();
    await page.getByTestId('start-gremlin-btn').click();
    await expect(page.getByTestId('gremlin-board-view')).toBeVisible();

    // Starts with 7 face-down clocks -> "6 safe flips left"
    await expect(page.getByTestId('gremlin-clock-meter')).toContainText('Clock: 6 safe flips left');

    // Measure Gremlin 3x3 board width with 0 errands carried
    const widthBefore = await page
      .locator('.gremlin-3x3')
      .evaluate((el) => el.getBoundingClientRect().width);

    // Give Abba a carried errand, move Nael alone to a Blocked room, set 2 face-down clocks (1 safe flip left)
    await page.evaluate(() => {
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
        activeHelperId: 'NAEL',
        stepInRound: 1,
        actionsRemaining: 2,
        clockRow: cur.clockRow.map((c, idx) => (idx < 5 ? { ...c, flipped: true } : c)),
        rooms: cur.rooms.map((r) => (r.slotIndex === 4 ? { ...r, state: 'BLOCKED' } : r)),
        helpers: {
          ...cur.helpers,
          ABBA: { ...cur.helpers.ABBA, slotIndex: 0, carriedErrands: [err] },
          NAEL: { ...cur.helpers.NAEL, slotIndex: 4, carriedErrands: [] },
          MEKIMI: { ...cur.helpers.MEKIMI, slotIndex: 8, carriedErrands: [] },
        },
      });
    });

    // Board width MUST NOT shift when an errand is carried!
    const widthWithErrand = await page
      .locator('.gremlin-3x3')
      .evaluate((el) => el.getBoundingClientRect().width);
    expect(Math.abs(widthWithErrand - widthBefore)).toBeLessThan(1);

    // 2 face-down clocks -> "1 safe flip left"
    await expect(page.getByTestId('gremlin-clock-meter')).toContainText('Clock: 1 safe flip left');

    // Nael alone in Blocked room sees "Why can’t I do other actions here?" explaining 2+ Helpers (or Abba alone)
    const hintsDetails = page.getByTestId('gremlin-disabled-hints');
    await expect(hintsDetails).toBeVisible();
    await hintsDetails.locator('summary').click();
    await expect(hintsDetails).toContainText('Needs 2+ Helpers here (or Abba alone).');

    // 1 face-down clock left -> "0 safe flips left" + danger class; 0 actions -> "Take a free action or end your turn."
    await page.evaluate(() => {
      const api = window.__SHABBAT_E2E__!;
      const cur = api.getGremlinState()!;
      api.loadGremlinScenario({
        ...cur,
        actionsRemaining: 0,
        clockRow: cur.clockRow.map((c, idx) => (idx < 6 ? { ...c, flipped: true } : c)),
      });
    });
    await expect(page.getByTestId('gremlin-clock-meter')).toContainText('Clock: 0 safe flips left');
    await expect(page.getByTestId('gremlin-clock-meter')).toHaveClass(/danger/);
    await expect(page.getByTestId('gremlin-turn-hint')).toHaveText(
      'Take a free action or end your turn.',
    );

    // Loss in Round 5 where Time Flies flipped an extra Clock card this round -> popup explains Time Flies + centered buttons
    await page.evaluate(() => {
      const api = window.__SHABBAT_E2E__!;
      const cur = api.getGremlinState()!;
      api.loadGremlinScenario({
        ...cur,
        round: 5,
        phase: 'GREMLIN_WIN',
        lossKind: 'SHABBAT_CLOCK',
        lossReason: 'End of Round 5 flipped Shabbat Begins!',
        log: [
          ...cur.log,
          {
            id: 999,
            round: 5,
            turn: cur.totalTurns,
            helperId: cur.gremlinHelperId,
            kind: 'EVENT',
            message:
              'Gremlin Play 2/4 (Time Flies! at Oven): Friday Afternoon flipped (Time Flies). Oven turned sideways (Cluttered).',
          },
        ],
      });
    });
    await expect(page.getByTestId('gremlin-endgame-modal')).toBeVisible();
    await expect(page.getByTestId('gremlin-time-flies-note')).toHaveText(
      'Time Flies flipped 1 extra Clock card this round.',
    );
    await expect(page.locator('.gremlin-endgame-card .end-stats-grid')).toBeVisible();
    const btnCentered = await page.evaluate(() => {
      const card = document.querySelector('.gremlin-endgame-card')!.getBoundingClientRect();
      const btns = Array.from(
        document.querySelectorAll('.gremlin-endgame-card .start-cta-row button'),
      ).map((b) => b.getBoundingClientRect());
      const groupLeft = Math.min(...btns.map((b) => b.left));
      const groupRight = Math.max(...btns.map((b) => b.right));
      const cardCenter = (card.left + card.right) / 2;
      const groupCenter = (groupLeft + groupRight) / 2;
      return Math.abs(cardCenter - groupCenter);
    });
    expect(btnCentered).toBeLessThan(6);
  });

  test('verifies Gremlin playtest fixes: tool descriptions, no pre-select, Double Trouble preview, Aviel clock total, Ice Coffee emerald highlight & 2-room copy, no stray dot, and 4th card note', async ({
    page,
  }) => {
    await page.goto('/?seed=19');
    await page.getByTestId('mode-GREMLIN').click();
    await page.getByTestId('gremlin-ctrl-PASS_AND_PLAY').click();
    await page.getByTestId('gremlin-preset-STANDARD').click();
    await page.getByTestId('start-gremlin-btn').click();
    await expect(page.getByTestId('gremlin-board-view')).toBeVisible();

    // 1. Setup: all 3 tools ready, 1 Aviel shield + 4 face-down clocks (= 3 safe base + 1 Aviel = 4 safe flips left),
    //    2 Cluttered rooms, and Abba carrying an Errand
    const carriedErrId = await page.evaluate(() => {
      const api = window.__SHABBAT_E2E__!;
      const cur = api.getGremlinState()!;
      const allTools = [...cur.readyTools, ...cur.toolDeck, ...cur.toolDiscard, ...cur.boxedTools];
      const ic = allTools.find((t) => t.kind === 'ICE_COFFEE')!;
      const sn = allTools.find((t) => t.kind === 'SNACK_SUMMONS')!;
      const av1 = allTools.find((t) => t.kind === 'EARLY_PREP')!;
      const av2 = allTools.find((t) => t.kind === 'EARLY_PREP' && t.id !== av1.id)!;
      const usedIds = new Set([ic.id, sn.id, av1.id, av2.id]);
      const restDeck = allTools.filter((t) => !usedIds.has(t.id));

      const errIdx = cur.choreRow.findIndex((c) => c.type === 'ERRAND');
      const err = errIdx >= 0 ? cur.choreRow[errIdx] : cur.choreDeck.find((c) => c.type === 'ERRAND')!;
      const nextRow = errIdx >= 0 ? cur.choreRow.filter((c) => c.id !== err.id) : cur.choreRow;
      const nextDeck = errIdx >= 0 ? cur.choreDeck : cur.choreDeck.filter((c) => c.id !== err.id);

      api.loadGremlinScenario({
        ...cur,
        choreRow: nextRow,
        choreDeck: nextDeck,
        readyTools: [ic, sn, av1],
        toolDeck: restDeck,
        toolDiscard: [],
        boxedTools: [],
        clockShields: [av2],
        clockRow: cur.clockRow.map((c, idx) => (idx < 3 ? { ...c, flipped: true } : c)), // 4 face-down (of 7) -> 3 base + 1 Aviel = 4 total
        rooms: cur.rooms.map((r, i) => ({
          ...r,
          state: i === 1 || i === 7 ? 'CLUTTERED' : 'CLEAR',
        })),
        helpers: {
          ...cur.helpers,
          ABBA: { ...cur.helpers.ABBA, slotIndex: 0, carriedErrands: [err] },
          NAEL: { ...cur.helpers.NAEL, slotIndex: 2, carriedErrands: [] },
          MEKIMI: { ...cur.helpers.MEKIMI, slotIndex: 8, carriedErrands: [] },
        },
      });
      return err.id;
    });

    // Tool buttons show 1-line description including "1 Action"
    await expect(page.locator('[data-testid^="gremlin-action-USE_"]').nth(0)).toContainText('1 Action');
    await expect(page.getByTestId('gremlin-board-view')).toContainText(
      'Clear 1 or 2 Cluttered rooms anywhere (doesn’t work on Blocked rooms).',
    );
    await expect(page.getByTestId('gremlin-board-view')).toContainText(
      'Pull a teammate into your room.',
    );
    await expect(page.getByTestId('gremlin-board-view')).toContainText(
      'Blocks the next Clock flip (then returns to the box).',
    );

    // Team Chore zone pill says "Team · Any <Zone>"
    const hasAnyTeamPill = await page.evaluate(() =>
      Array.from(document.querySelectorAll('.gremlin-mission-pill .zone-pill')).some((el) =>
        el.textContent?.includes('Team · Any '),
      ),
    );
    const hasTeamChoreInRow = await page.evaluate(() =>
      window.__SHABBAT_E2E__!.getGremlinState()!.choreRow.some((m) => m.type === 'TEAM_CHORE'),
    );
    if (hasTeamChoreInRow) expect(hasAnyTeamPill).toBe(true);

    // Carried errand pill on board does NOT start with a stray dot
    const carriedTagText = await page.getByTestId(`gremlin-carried-${carriedErrId}`).textContent();
    expect(carriedTagText?.trim().startsWith('·')).toBe(false);

    // Clock meter counts Aviel shield in the total ("4 safe flips left (1 from Aviel)")
    await expect(page.getByTestId('gremlin-clock-meter')).toHaveText(
      /Clock:\s*4 safe flips left \(1 from Aviel\)/,
    );

    // Ice Coffee Boost: select 2 rooms -> strong emerald highlight + checkmark + "2 Rooms Selected"
    await page.locator('[data-testid^="gremlin-action-USE_"]').first().click();
    await page.getByTestId('gremlin-room-1').click();
    await expect(page.getByTestId('gremlin-ic-selected-1')).toContainText('Selected to Clear');
    await expect(page.getByTestId('gremlin-ic-hint')).toContainText('1 Room Selected');
    await page.getByTestId('gremlin-room-7').click();
    await expect(page.getByTestId('gremlin-ic-selected-7')).toContainText('Selected to Clear');
    await expect(page.getByTestId('gremlin-ic-hint')).toContainText('2 Rooms Selected');
    await expect(page.getByTestId('gremlin-ice-coffee-confirm')).toContainText('Clear Selected (2)');
    await page.getByTestId('gremlin-ice-coffee-confirm').click();

    // Put another Ice Coffee in Toolbox while 0 Cluttered rooms remain -> appears under "Why can’t I do other actions here?"
    await page.evaluate(() => {
      const api = window.__SHABBAT_E2E__!;
      const cur = api.getGremlinState()!;
      const extraIc = cur.toolDeck.find((t) => t.kind === 'ICE_COFFEE')!;
      api.loadGremlinScenario({
        ...cur,
        readyTools: [...cur.readyTools, extraIc],
        toolDeck: cur.toolDeck.filter((t) => t.id !== extraIc.id),
      });
    });
    const hints = page.getByTestId('gremlin-disabled-hints');
    await hints.locator('summary').click();
    await expect(hints).toContainText('Use: Ice Coffee Boost');
    await expect(hints).toContainText('no Cluttered rooms');

    // 1 face-down clock + 1 Aviel shield -> "1 safe flip left (1 from Aviel)" and NOT danger
    await page.evaluate(() => {
      const api = window.__SHABBAT_E2E__!;
      const cur = api.getGremlinState()!;
      api.loadGremlinScenario({
        ...cur,
        clockRow: cur.clockRow.map((c, idx) => (idx < 6 ? { ...c, flipped: true } : c)),
      });
    });
    await expect(page.getByTestId('gremlin-clock-meter')).toHaveText(
      /Clock:\s*1 safe flip left \(1 from Aviel\)/,
    );
    await expect(page.getByTestId('gremlin-clock-meter')).not.toHaveClass(/danger/);

    // 2. Gremlin Turn (Round 2 Play 3/4 -> Mekimi -> Play 4/4): Double Trouble preview + no pre-selected card + Round 3 note
    await page.evaluate(() => {
      const api = window.__SHABBAT_E2E__!;
      const cur = api.getGremlinState()!;
      const allSlows = [
        ...cur.gremlinHand,
        ...cur.gremlinDeck,
        ...cur.gremlinDiscard,
        ...cur.boxedSlowDowns,
      ];
      const dbl = allSlows.find((c) => c.kind === 'DOUBLE_TROUBLE')!;
      const single = allSlows.find((c) => c.kind === 'SINGLE_ZONE')!;
      const single2 = allSlows.find((c) => c.kind === 'SINGLE_ZONE' && c.id !== single.id)!;
      const used = new Set([dbl.id, single.id, single2.id]);
      api.loadGremlinScenario({
        ...cur,
        round: 2,
        phase: 'GREMLIN_TURN',
        stepInRound: 5,
        activeHelperId: cur.gremlinHelperId,
        gremlinPlaysRemaining: 2,
        gremlinPlayInRound: 3,
        rooms: cur.rooms.map((r) => ({ ...r, state: 'CLEAR' })),
        clockShields: [],
        clockRow: cur.clockRow.map((c) => ({ ...c, flipped: false })),
        gremlinHand: [dbl, single, single2],
        gremlinDeck: allSlows.filter((c) => !used.has(c.id)),
        gremlinDiscard: [],
        boxedSlowDowns: [],
      });
    });

    // Starts with 0 cards selected
    await expect(page.locator('.gremlin-hand-card.selected')).toHaveCount(0);
    await expect(page.locator('[data-testid^="gremlin-room-"].gremlin-target')).toHaveCount(0);

    // Select Double Trouble card -> auto second hit badges + preview box appear
    await page.getByTestId('gremlin-hand-card-0').click();
    await expect(page.getByTestId('gremlin-double-preview')).toBeVisible();
    expect(await page.locator('[data-testid^="gremlin-auto-hit-"]').count()).toBeGreaterThanOrEqual(1);

    // Play Double Trouble (Play 3/4) -> selection resets back to 0 and passes to Mekimi curtain
    await page.locator('[data-testid^="gremlin-room-"].gremlin-target').first().click();
    await expect(page.getByTestId('gremlin-curtain-continue')).toBeVisible();
    await page.getByTestId('gremlin-curtain-continue').click();
    await page.getByTestId('gremlin-team-end-turn').click();
    await page.getByTestId('gremlin-curtain-continue').click();

    await expect(page.locator('.gremlin-hand-card.selected')).toHaveCount(0);
    await expect(page.locator('[data-testid^="gremlin-room-"].gremlin-target')).toHaveCount(0);

    // Play 4th card -> Round 2 end message includes "Gremlin Play 4/4" and "Round 3 begins"
    await page.getByTestId('gremlin-hand-card-0').click();
    await page.locator('[data-testid^="gremlin-room-"].gremlin-target').first().click();
    await expect(page.getByTestId('gremlin-last-note')).toContainText('Gremlin Play 4/4');
    await expect(page.getByTestId('gremlin-last-note')).toContainText('Round 3 begins');
    await page.getByTestId('gremlin-curtain-continue').click();

    // 3. Regular game: Ice Coffee with 2 rooms selected shows "2 Rooms Selected" and doesn't ask for a 2nd room
    await openNavMenuIfMobile(page);
    await page.getByTestId('nav-menu-btn').click();
    await page.getByTestId('mode-COOP').click();
    await page.getByTestId('start-game-btn').click();
    await page.evaluate(() => {
      const api = window.__SHABBAT_E2E__!;
      const cur = api.getState()!;
      api.loadScenario({
        ...cur,
        rooms: cur.rooms.map((r, i) =>
          i === 1 || i === 2 ? { ...r, state: 'CLUTTERED' as const } : r,
        ),
        phase: 'SUBSTEP',
        pendingSubstep: {
          kind: 'ICE_COFFEE_PICK',
          toolId: 'TOOL_ICE_COFFEE_1',
          selectedSlots: [1, 2],
          eligibleSlots: [1, 2],
        },
      });
    });
    await expect(page.locator('.coach-card')).toContainText('2 Rooms Selected');
    await expect(page.locator('.coach-card')).toContainText('Clear Selected (2)');
    await expect(page.locator('.coach-card')).not.toContainText('Pick a 2nd Cluttered room');
  });

  test('verifies Mode 2 setup navbar label, Aviel-blocked Time Flies note suppression, and 1-click all-Blocked discard', async ({
    page,
  }) => {
    await page.goto('/?seed=19');
    await openNavMenuIfMobile(page);
    await expect(page.getByTestId('nav-rulebook-btn')).toHaveText('Rulebook (12p)');
    const mobileToggle = page.getByTestId('mobile-menu-toggle');
    if (await mobileToggle.isVisible() && (await mobileToggle.getAttribute('aria-expanded')) === 'true') {
      await mobileToggle.click();
    }

    // Selecting Mode 2 on Start Screen immediately updates navbar to Rulebook (8p)
    await page.getByTestId('mode-GREMLIN').click();
    await expect(page.getByTestId('gremlin-preset-desc')).toContainText('Gremlin');
    await page.getByTestId('gremlin-preset-GENTLE_FAMILY').click();
    await expect(page.getByTestId('gremlin-preset-desc')).toContainText(
      'Recommended for first games & mixed-skill families',
    );
    await openNavMenuIfMobile(page);
    await expect(page.getByTestId('nav-rulebook-btn')).toHaveText('Rulebook (8p)');
    if (await mobileToggle.isVisible() && (await mobileToggle.getAttribute('aria-expanded')) === 'true') {
      await mobileToggle.click();
    }

    await page.getByTestId('gremlin-preset-STANDARD').click();
    await page.getByTestId('gremlin-ctrl-PASS_AND_PLAY').click();
    await page.getByTestId('start-gremlin-btn').click();
    await expect(page.getByTestId('gremlin-board-view')).toBeVisible();

    // 1. All-Blocked Single-Zone Gremlin card shows direct 1-click discard button
    await page.evaluate(() => {
      const api = window.__SHABBAT_E2E__!;
      const cur = api.getGremlinState()!;
      const allSlows = [
        ...cur.gremlinHand,
        ...cur.gremlinDeck,
        ...cur.gremlinDiscard,
        ...cur.boxedSlowDowns,
      ];
      const kitchenCard = allSlows.find((c) => c.kind === 'SINGLE_ZONE' && c.zone === 'KITCHEN')!;
      const other1 = allSlows.find((c) => c.id !== kitchenCard.id && c.kind === 'SINGLE_ZONE')!;
      const other2 = allSlows.find(
        (c) => c.id !== kitchenCard.id && c.id !== other1.id && c.kind === 'SINGLE_ZONE',
      )!;
      const used = new Set([kitchenCard.id, other1.id, other2.id]);
      api.loadGremlinScenario({
        ...cur,
        round: 2,
        phase: 'GREMLIN_TURN',
        stepInRound: 1,
        gremlinPlaysRemaining: 1,
        gremlinPlayInRound: 1,
        activeHelperId: cur.gremlinHelperId,
        rooms: cur.rooms.map((r) =>
          r.card.zone === 'KITCHEN' ? { ...r, state: 'BLOCKED' } : { ...r, state: 'CLEAR' },
        ),
        gremlinHand: [kitchenCard, other1, other2],
        gremlinDeck: allSlows.filter((c) => !used.has(c.id)),
        gremlinDiscard: [],
        boxedSlowDowns: [],
      });
    });

    await page.getByTestId('gremlin-hand-card-0').click();
    const discardBtn = page.getByTestId('gremlin-discard-all-blocked-btn');
    await expect(discardBtn).toBeVisible();
    await expect(discardBtn).toContainText('All rooms Blocked — no effect');
    await discardBtn.click();
    await expect(page.getByTestId('gremlin-last-note')).toContainText('already Blocked');

    // 2. When Cousin Aviel blocked Time Flies!, endgame modal must NOT falsely say Time Flies flipped a Clock card
    await page.evaluate(() => {
      const api = window.__SHABBAT_E2E__!;
      const cur = api.getGremlinState()!;
      const allSlows = [
        ...cur.gremlinHand,
        ...cur.gremlinDeck,
        ...cur.gremlinDiscard,
        ...cur.boxedSlowDowns,
      ];
      const tf = allSlows.find((c) => c.kind === 'TIME_FLIES')!;
      api.loadGremlinScenario({
        ...cur,
        round: 8,
        phase: 'GREMLIN_WIN',
        lossKind: 'SHABBAT_CLOCK',
        lossReason: 'End of Round 8 flipped Shabbat Begins!',
        boxedSlowDowns: [tf],
        gremlinHand: cur.gremlinHand.filter((c) => c.id !== tf.id),
        gremlinDeck: cur.gremlinDeck.filter((c) => c.id !== tf.id),
        gremlinDiscard: cur.gremlinDiscard.filter((c) => c.id !== tf.id),
        log: [
          ...cur.log,
          {
            id: 1001,
            round: 1,
            turn: 2,
            helperId: cur.gremlinHelperId,
            kind: 'EVENT',
            message:
              'Gremlin Play 1/4 (Time Flies! · returned to box at Oven): Cousin Aviel Drops By! blocked Time Flies (returned to box) and returned to the box.',
          },
        ],
      });
    });

    await expect(page.getByTestId('gremlin-endgame-modal')).toBeVisible();
    await expect(page.getByTestId('gremlin-time-flies-note')).toHaveCount(0);
  });
});




