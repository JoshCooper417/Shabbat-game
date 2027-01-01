import { describe, expect, it } from 'vitest';
import {
  GREMLIN_PRESETS,
  GremlinGameState,
  GremlinPresetId,
  applyGremlinPlay,
  applyGremlinTeamEndTurn,
  applyGremlinTeamMove,
  countAllGremlinCards,
  createGremlinGameState,
  getGremlinLegalPlays,
  getGremlinTeamLegalMoves,
} from './gremlin';

function snap(s: GremlinGameState) {
  expect(countAllGremlinCards(s)).toBe(72);
  return {
    gremlinHelperId: 'BALAGAN_GREMLIN',
    gremlinPos: s.gremlinPos,
    round: s.round,
    stepInRound: s.stepInRound,
    totalTurns: s.totalTurns,
    phase: s.phase,
    lossKind: s.lossKind,
    rooms: s.rooms.map((r) => ({ cardId: r.card.id, state: r.state })),
    helperPos: (['ABBA', 'NAEL', 'MOMMY', 'MEKIMI'] as const).map((id) => s.helpers[id].slotIndex),
    choreRow: s.choreRow.map((c) => c.id),
    choreDeck: s.choreDeck.map((c) => c.id),
    doneChores: s.doneChores.map((c) => c.id),
    readyTools: s.readyTools.map((t) => t.id),
    toolDeck: s.toolDeck.map((t) => t.id),
    toolDiscard: s.toolDiscard.map((t) => t.id),
    clockShields: s.clockShields.map((t) => t.id),
    boxedTools: s.boxedTools.map((t) => t.id),
    gremlinHand: s.gremlinHand.map((c) => c.id),
    gremlinDeck: s.gremlinDeck.map((c) => c.id),
    gremlinDiscard: s.gremlinDiscard.map((c) => c.id),
    boxedSlowDowns: s.boxedSlowDowns.map((c) => c.id),
    clockFlipped: s.clockRow.filter((c) => c.flipped).length,
  };
}

function configJsonFor(presetId: GremlinPresetId, totalMissions: number) {
  const p = GREMLIN_PRESETS[presetId];
  return {
    total_chores: totalMissions,
    rhythm: p.rhythm,
    grem_plays: p.gremPlays,
    balagan_limit: p.balaganLimit,
    clock_len: p.clockLen,
    start_clutter: 9,
    chore_row_size: 4,
    start_tools: 2,
    tool_on_team_chore: true,
    box_aviel: true,
    allow_lure: false,
    start_center: false,
    start_pairs: false,
    nael_with_mommy: p.naelWithMommy,
    all_team_chores: false,
    grem_hand_size: 3,
    dt_choose_both: false,
    r1_grem_skip: p.r1GremSkip,
  };
}

describe('TS -> C++ Mode 2 (1v4 l7_b6_c7_cl9_14m) Gremlin Parity Golden Fixture', () => {
  it('exports 8 all-4 setups (Standard + Family Dials) and 6 multi-round traces', async () => {
    const setupSpecs: Array<{ seed: number; presetId: GremlinPresetId }> = [
      { seed: 101, presetId: 'STANDARD' },
      { seed: 102, presetId: 'STANDARD' },
      { seed: 103, presetId: 'STANDARD' },
      { seed: 104, presetId: 'STANDARD' },
      { seed: 105, presetId: 'GENTLE_FAMILY' },
      { seed: 106, presetId: 'FAMILY_EASY' },
      { seed: 107, presetId: 'KIDS_MODE' },
      { seed: 108, presetId: 'KID_GREMLIN' },
    ];
    const setups = setupSpecs.map(({ seed, presetId }) => {
      const totalMissions = GREMLIN_PRESETS[presetId].totalMissions;
      const s = createGremlinGameState({
        seed,
        presetId,
        totalMissions,
        controlMode: 'TEAM_VS_AI',
      });
      expect(s.rooms.every((r) => r.state === 'CLUTTERED')).toBe(true);
      expect(s.gremlinHand.length).toBe(GREMLIN_PRESETS[presetId].r1GremSkip ? 0 : 3);
      return {
        seed,
        totalMissions,
        forcedGremlin: null,
        config: configJsonFor(presetId, totalMissions),
        state: snap(s),
      };
    });

    const traces = [];
    let sawRound2Wakeup = false;
    let sawDoubleTrouble = false;
    let sawTimeFlies = false;
    let sawInstantBalagan = false;

    const tracePresets: GremlinPresetId[] = [
      'STANDARD',
      'STANDARD',
      'FAMILY_EASY',
      'GENTLE_FAMILY',
      'KIDS_MODE',
      'KID_GREMLIN',
    ];
    for (let ti = 0; ti < tracePresets.length; ti++) {
      const seed = 501 + ti;
      const presetId = tracePresets[ti];
      const totalMissions = GREMLIN_PRESETS[presetId].totalMissions;
      let s = createGremlinGameState({
        seed,
        presetId,
        totalMissions,
        controlMode: 'TEAM_VS_AI',
      });
      const initial = snap(s);
      const steps = [];

      for (let st = 0; st < 80 && s.phase !== 'TEAM_WIN' && s.phase !== 'GREMLIN_WIN'; st++) {
        if (s.phase === 'TEAM_TURN') {
          if (st % 4 === 0 && s.actionsRemaining > 0) {
            const moves = getGremlinTeamLegalMoves(s);
            if (moves.length > 0) {
              const target = moves[0].targetSlot;
              s = applyGremlinTeamMove(s, target);
              steps.push({ step: st, side: 'TEAM', code: target, post: snap(s) });
              continue;
            }
          }
          s = applyGremlinTeamEndTurn(s);
          if (s.round === 2 && s.gremlinHand.length === 3 && GREMLIN_PRESETS[presetId].r1GremSkip) {
            sawRound2Wakeup = true;
          }
          steps.push({ step: st, side: 'TEAM', code: 31, post: snap(s) });
        } else if (s.phase === 'GREMLIN_TURN') {
          const plays = getGremlinLegalPlays(s);
          const legalCodes = plays.map((p) => p.actionCode);
          let chosen = plays[0];
          for (const p of plays) {
            if (s.rooms[p.targetSlot].state === 'CLUTTERED') {
              chosen = p;
              break;
            }
          }
          if (chosen.card.kind === 'DOUBLE_TROUBLE') sawDoubleTrouble = true;
          if (chosen.card.kind === 'TIME_FLIES') sawTimeFlies = true;
          s = applyGremlinPlay(s, chosen.cardIndex, chosen.targetSlot);
          if (s.phase === 'GREMLIN_WIN' && s.lossKind === 'TOTAL_BALAGAN') {
            sawInstantBalagan = true;
          }
          steps.push({
            step: st,
            side: 'GREMLIN',
            legalCodes,
            code: chosen.actionCode,
            post: snap(s),
          });
        }
      }
      traces.push({
        name: `gremlin_all4_${presetId}_s${seed}`,
        seed,
        totalMissions,
        forcedGremlin: null,
        config: configJsonFor(presetId, totalMissions),
        initial,
        steps,
      });
    }

    expect(sawRound2Wakeup).toBe(true);
    expect(sawInstantBalagan || sawDoubleTrouble || sawTimeFlies).toBe(true);
    expect(sawDoubleTrouble || sawTimeFlies).toBe(true);

    const fsMod = 'node:fs';
    const pathMod = 'node:path';
    const urlMod = 'node:url';
    const fs = (await import(/* @vite-ignore */ fsMod)) as {
      mkdirSync(p: string, o: { recursive: boolean }): void;
      writeFileSync(p: string, c: string, e: string): void;
    };
    const path = (await import(/* @vite-ignore */ pathMod)) as {
      dirname(p: string): string;
      resolve(...s: string[]): string;
    };
    const url = (await import(/* @vite-ignore */ urlMod)) as {
      fileURLToPath(u: string): string;
    };
    const here = path.dirname(url.fileURLToPath(import.meta.url));
    const outPath = path.resolve(here, '../../sim/tests/gremlin_ts_parity_golden.json');
    fs.mkdirSync(path.dirname(outPath), { recursive: true });
    fs.writeFileSync(outPath, `${JSON.stringify({ setups, traces })}\n`, 'utf8');
  });
});
