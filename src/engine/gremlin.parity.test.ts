import { describe, expect, it } from 'vitest';
import { SEAT_ORDER } from '../data/cards';
import {
  GremlinGameState,
  applyGremlinPlay,
  applyGremlinTeamEndTurn,
  applyGremlinTeamMove,
  countAllGremlinCards,
  createGremlinGameState,
  getGremlinLegalPlays,
  getGremlinTeamLegalMoves,
} from './gremlin';
import { HelperId } from './types';

function snap(s: GremlinGameState) {
  expect(countAllGremlinCards(s)).toBe(72);
  return {
    gremlinHelperId: s.gremlinHelperId,
    round: s.round,
    stepInRound: s.stepInRound,
    totalTurns: s.totalTurns,
    phase: s.phase,
    lossKind: s.lossKind,
    rooms: s.rooms.map((r) => ({ cardId: r.card.id, state: r.state })),
    helperPos: SEAT_ORDER.map((id) => s.helpers[id].slotIndex),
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

describe('TS -> C++ Gremlin Parity Golden Fixture', () => {
  it('exports 10 setups and multi-round 635d257 Gremlin traces', async () => {
    const setups = [];
    for (let i = 0; i < 10; i++) {
      const seed = 101 + i;
      const totalMissions = 10;
      const forcedIdx = i < 4 ? i : null;
      const forcedHelper: HelperId | undefined = forcedIdx !== null ? SEAT_ORDER[forcedIdx] : undefined;
      const s = createGremlinGameState({
        seed,
        totalMissions,
        gremlinHelperId: forcedHelper,
        controlMode: 'TEAM_VS_AI',
      });
      setups.push({
        seed,
        totalMissions,
        forcedGremlin: forcedIdx,
        state: snap(s),
      });
    }

    // Play 5 deterministic games where Team passes/walks and Gremlin aggressively targets Cluttered rooms first
    // so we exercise instant 5-Blocked win on Play 1/2, non-Blocked filtering, Double Trouble 2nd-zone auto-scan,
    // Time Flies, Abba Clutter Guard, and Gremlin deck reshuffle!
    const traces = [];
    let sawInstantBalagan = false;
    let sawDoubleTrouble = false;
    let sawTimeFlies = false;
    let sawAllBlockedNoOp = false;

    for (let ti = 0; ti < 6; ti++) {
      const seed = 501 + ti;
      const totalMissions = 10;
      const forcedIdx = ti % 4;
      let s = createGremlinGameState({
        seed,
        totalMissions,
        gremlinHelperId: SEAT_ORDER[forcedIdx],
        controlMode: 'TEAM_VS_AI',
      });
      const initial = snap(s);
      const steps = [];

      for (let st = 0; st < 60 && s.phase !== 'TEAM_WIN' && s.phase !== 'GREMLIN_WIN'; st++) {
        if (s.phase === 'TEAM_TURN') {
          if (st % 3 === 0 && s.actionsRemaining > 0) {
            const moves = getGremlinTeamLegalMoves(s);
            if (moves.length > 0) {
              const target = moves[0].targetSlot;
              s = applyGremlinTeamMove(s, target);
              steps.push({ step: st, side: 'TEAM', code: target, post: snap(s) });
              continue;
            }
          }
          s = applyGremlinTeamEndTurn(s);
          steps.push({ step: st, side: 'TEAM', code: 31, post: snap(s) });
        } else if (s.phase === 'GREMLIN_TURN') {
          const plays = getGremlinLegalPlays(s);
          const legalCodes = plays.map((p) => p.actionCode);
          // Prefer Cluttered non-Abba target to drive toward 5-Blocked quickly
          let chosen = plays[0];
          for (const p of plays) {
            if (s.rooms[p.targetSlot].state === 'CLUTTERED') {
              chosen = p;
              break;
            }
          }
          if (chosen.card.kind === 'DOUBLE_TROUBLE') sawDoubleTrouble = true;
          if (chosen.card.kind === 'TIME_FLIES') sawTimeFlies = true;
          if (s.rooms[chosen.targetSlot].state === 'BLOCKED') sawAllBlockedNoOp = true;
          const prevRem = s.gremlinPlaysRemaining;
          s = applyGremlinPlay(s, chosen.cardIndex, chosen.targetSlot);
          if (s.phase === 'GREMLIN_WIN' && s.lossKind === 'TOTAL_BALAGAN' && prevRem > 1) {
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
        name: `gremlin_trace_s${seed}`,
        seed,
        totalMissions,
        forcedGremlin: forcedIdx,
        initial,
        steps,
      });
    }

    expect(sawInstantBalagan || sawDoubleTrouble || sawTimeFlies).toBe(true);
    expect(sawDoubleTrouble).toBe(true);
    expect(sawTimeFlies).toBe(true);
    void sawAllBlockedNoOp;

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
