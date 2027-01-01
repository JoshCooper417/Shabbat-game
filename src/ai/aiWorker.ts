/// <reference lib="webworker" />

import { GremlinGameState } from '../engine/gremlin';
import { GameState } from '../engine/types';
import {
  CoopSearchResult,
  CoopWeights,
  CoopWeightsJson,
  parseCoopWeights,
  searchCoopBestAction,
} from './coopNet';
import {
  GremlinPlaySearchResult,
  GremlinTeamCanon,
  GremlinTeamSearchResult,
  GremlinWeights,
  GremlinWeightsJson,
  parseGremlinWeights,
  searchGremlinBestPlay,
  searchGremlinTeamBestAction,
} from './gremlinNet';

export type AiWorkerRequest =
  | {
      id: number;
      type: 'COOP_SUGGEST';
      state: GameState;
      simulations: number;
      baseUrl: string;
    }
  | {
      id: number;
      type: 'GREMLIN_TEAM_MOVE';
      state: GremlinGameState;
      simulations: number;
      canon?: GremlinTeamCanon;
      baseUrl: string;
    }
  | {
      id: number;
      type: 'GREMLIN_PLAY';
      state: GremlinGameState;
      simulations: number;
      baseUrl: string;
    };

export type AiWorkerResponse =
  | { id: number; ok: true; type: 'COOP_SUGGEST'; result: CoopSearchResult }
  | { id: number; ok: true; type: 'GREMLIN_TEAM_MOVE'; result: GremlinTeamSearchResult }
  | { id: number; ok: true; type: 'GREMLIN_PLAY'; result: GremlinPlaySearchResult }
  | { id: number; ok: false; error: string };

let cachedCoopWeights: CoopWeights | null = null;
let cachedGremlinWeights: GremlinWeights | null = null;

async function loadCoopWeights(baseUrl: string): Promise<CoopWeights> {
  if (cachedCoopWeights) return cachedCoopWeights;
  const url = `${baseUrl}assets/ai/final_coop_weights.json`;
  const resp = await fetch(url);
  if (!resp.ok) throw new Error(`Failed to fetch Cooperative AI weights (${resp.status})`);
  const json = (await resp.json()) as CoopWeightsJson;
  cachedCoopWeights = parseCoopWeights(json);
  return cachedCoopWeights;
}

async function loadGremlinWeights(baseUrl: string): Promise<GremlinWeights> {
  if (cachedGremlinWeights) return cachedGremlinWeights;
  const url = `${baseUrl}assets/ai/final_gremlin_weights.json`;
  const resp = await fetch(url);
  if (!resp.ok) throw new Error(`Failed to fetch Gremlin AI weights (${resp.status})`);
  const json = (await resp.json()) as GremlinWeightsJson;
  cachedGremlinWeights = parseGremlinWeights(json);
  return cachedGremlinWeights;
}

self.onmessage = async (event: MessageEvent<AiWorkerRequest>) => {
  const req = event.data;
  try {
    if (req.type === 'COOP_SUGGEST') {
      const weights = await loadCoopWeights(req.baseUrl);
      const seed = (Date.now() ^ (req.state.totalTurns * 2654435761)) >>> 0;
      const result = searchCoopBestAction(req.state, weights, req.simulations, seed);
      const msg: AiWorkerResponse = { id: req.id, ok: true, type: 'COOP_SUGGEST', result };
      self.postMessage(msg);
    } else if (req.type === 'GREMLIN_TEAM_MOVE') {
      const weights = await loadGremlinWeights(req.baseUrl);
      const seed = (Date.now() ^ (req.state.totalTurns * 2654435761)) >>> 0;
      const result = searchGremlinTeamBestAction(req.state, weights, req.simulations, seed, req.canon);
      const msg: AiWorkerResponse = { id: req.id, ok: true, type: 'GREMLIN_TEAM_MOVE', result };
      self.postMessage(msg);
    } else if (req.type === 'GREMLIN_PLAY') {
      const weights = await loadGremlinWeights(req.baseUrl);
      const seed = (Date.now() ^ (req.state.totalTurns * 2654435761)) >>> 0;
      const result = searchGremlinBestPlay(req.state, weights, req.simulations, seed);
      const msg: AiWorkerResponse = { id: req.id, ok: true, type: 'GREMLIN_PLAY', result };
      self.postMessage(msg);
    }
  } catch (err) {
    const msg: AiWorkerResponse = {
      id: req.id,
      ok: false,
      error: err instanceof Error ? err.message : String(err),
    };
    self.postMessage(msg);
  }
};
