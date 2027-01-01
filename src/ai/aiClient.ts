import { GremlinGameState } from '../engine/gremlin';
import { GameState } from '../engine/types';
import type { AiWorkerRequest, AiWorkerResponse } from './aiWorker';
import type { CoopSearchResult } from './coopNet';
import type {
  GremlinPlaySearchResult,
  GremlinTeamCanon,
  GremlinTeamSearchResult,
} from './gremlinNet';

export type AiStrengthPreset = 'CASUAL' | 'FAST' | 'BALANCED' | 'STRONG';

export const COOP_SIMS_BY_PRESET: Record<AiStrengthPreset, number> = {
  CASUAL: 15,
  FAST: 30,
  BALANCED: 150,
  STRONG: 500,
};

export const GREMLIN_SIMS_BY_PRESET: Record<AiStrengthPreset, number> = {
  CASUAL: 0,
  FAST: 40,
  BALANCED: 120,
  STRONG: 250,
};

export class AiCancelledError extends Error {
  constructor() {
    super('AI request cancelled');
    this.name = 'AiCancelledError';
  }
}

let workerInstance: Worker | null = null;
let nextReqId = 1;
const pending = new Map<
  number,
  { resolve: (res: AiWorkerResponse) => void; reject: (err: Error) => void }
>();

export function cancelPendingAiRequests(): void {
  if (workerInstance) {
    workerInstance.terminate();
    workerInstance = null;
  }
  if (pending.size > 0) {
    const err = new AiCancelledError();
    for (const [, p] of pending) p.reject(err);
    pending.clear();
  }
}

function getBaseUrl(): string {
  if (typeof window === 'undefined') return './';
  const base = import.meta.env?.BASE_URL ?? './';
  return new URL(base, window.location.href).href;
}

function getWorker(): Worker {
  if (!workerInstance) {
    workerInstance = new Worker(new URL('./aiWorker.ts', import.meta.url), { type: 'module' });
    workerInstance.onmessage = (ev: MessageEvent<AiWorkerResponse>) => {
      const resp = ev.data;
      const entry = pending.get(resp.id);
      if (!entry) return;
      pending.delete(resp.id);
      if (resp.ok) entry.resolve(resp);
      else entry.reject(new Error(resp.error));
    };
    workerInstance.onerror = (err) => {
      const error = new Error(err.message || 'AI Worker crashed');
      for (const [, p] of pending) p.reject(error);
      pending.clear();
      workerInstance?.terminate();
      workerInstance = null;
    };
  }
  return workerInstance;
}

type AiWorkerRequestPayload = AiWorkerRequest extends infer T
  ? T extends AiWorkerRequest
    ? Omit<T, 'id' | 'baseUrl'>
    : never
  : never;

function postRequest(req: AiWorkerRequestPayload): Promise<AiWorkerResponse> {
  const id = nextReqId++;
  const baseUrl = getBaseUrl();
  const full = { ...req, id, baseUrl } as AiWorkerRequest;
  return new Promise((resolve, reject) => {
    pending.set(id, { resolve, reject });
    getWorker().postMessage(full);
  });
}

export async function requestCoopAiSuggestion(
  state: GameState,
  preset: AiStrengthPreset = 'BALANCED',
): Promise<CoopSearchResult> {
  const resp = await postRequest({
    type: 'COOP_SUGGEST',
    state,
    simulations: COOP_SIMS_BY_PRESET[preset],
  });
  if (resp.ok && resp.type === 'COOP_SUGGEST') return resp.result;
  throw new Error('Unexpected AI Worker response');
}

export async function requestGremlinTeamAiMove(
  state: GremlinGameState,
  preset: AiStrengthPreset = 'BALANCED',
  canon?: GremlinTeamCanon,
): Promise<GremlinTeamSearchResult> {
  const resp = await postRequest({
    type: 'GREMLIN_TEAM_MOVE',
    state,
    simulations: GREMLIN_SIMS_BY_PRESET[preset],
    canon,
  });
  if (resp.ok && resp.type === 'GREMLIN_TEAM_MOVE') return resp.result;
  throw new Error('Unexpected AI Worker response');
}

export async function requestGremlinAiPlay(
  state: GremlinGameState,
  preset: AiStrengthPreset = 'BALANCED',
): Promise<GremlinPlaySearchResult> {
  const resp = await postRequest({
    type: 'GREMLIN_PLAY',
    state,
    simulations: GREMLIN_SIMS_BY_PRESET[preset],
  });
  if (resp.ok && resp.type === 'GREMLIN_PLAY') return resp.result;
  throw new Error('Unexpected AI Worker response');
}
