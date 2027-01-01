import { useEffect, useMemo, useRef, useState } from 'react';
import {
  AiCancelledError,
  AiStrengthPreset,
  cancelPendingAiRequests,
  requestCoopAiSuggestion,
  requestGremlinAiPlay,
  requestGremlinTeamAiMove,
} from './ai/aiClient';
import { CoopSearchResult, getCoopCanonicalActions } from './ai/coopNet';
import {
  GremlinTeamCanon,
  applyGremlinTeamActionCodeWithCanon,
  emptyGremlinTeamCanon,
} from './ai/gremlinNet';
import { ActionPanel } from './components/ActionPanel';
import { BoardGrid, SightlineTarget } from './components/BoardGrid';
import { BookletModal } from './components/BookletModal';
import { CardGalleryModal } from './components/CardGalleryModal';
import { CardInspectModal, InspectedCard } from './components/CardInspectModal';
import { ClockStrip } from './components/ClockStrip';
import { EndGameModal } from './components/EndGameModal';
import { FigureBar } from './components/FigureBar';
import { GremlinBoardView } from './components/GremlinBoardView';
import { HistoryLogModal } from './components/HistoryLogModal';
import { MissionRowZone } from './components/MissionRowZone';
import { GameModeId, StartScreen } from './components/StartScreen';
import { ToolboxEventsZone } from './components/ToolboxEventsZone';
import { assetUrl, DIFFICULTY_CONFIGS, HELPER_DEFS, SEAT_ORDER, TABLE_WOOD_IMAGE } from './data/cards';
import {
  GremlinControlMode,
  GremlinGameState,
  GremlinPresetId,
  acknowledgeGremlinPrivacyCurtain,
  applyGremlinPlay,
  applyGremlinTeamAction,
  applyGremlinTeamEndTurn,
  applyGremlinTeamMove,
  applyGremlinTeamSubstep,
  countAllGremlinCards,
  createGremlinGameState,
} from './engine/gremlin';
import {
  countAllPhysicalCards,
  countBlockedRooms,
  isCleanHouseCleanupPhase,
} from './engine/helpers';
import { getLegalMoves } from './engine/movement';
import {
  applyAction,
  applyAdvanceTurn,
  applyEndTurnActions,
  applyEventFlip,
  applyMove,
  applySubstepChoice,
} from './engine/reducer';
import { createInitialGameState } from './engine/setup';
import { DifficultyId, GameState } from './engine/types';

declare global {
  interface Window {
    __SHABBAT_E2E__?: {
      getState: () => GameState | null;
      getGremlinState: () => GremlinGameState | null;
      getUndoDepth: () => number;
      countCards: () => ReturnType<typeof countAllPhysicalCards> | null;
      countGremlinCards: () => number | null;
      loadScenario: (nextState: GameState) => void;
      loadGremlinScenario: (nextState: GremlinGameState) => void;
    };
  }
}

function getSeedFromUrl(): number | undefined {
  const raw = new URLSearchParams(window.location.search).get('seed');
  if (!raw) return undefined;
  const parsed = Number(raw);
  return Number.isInteger(parsed) && parsed > 0 ? parsed : undefined;
}

export default function App() {
  const [startMode, setStartMode] = useState<GameModeId>('COOP');
  const [selectedDifficulty, setSelectedDifficulty] = useState<DifficultyId>('BEGINNER');
  const [customMissions, setCustomMissions] = useState<number | null>(null);
  const [coachEnabled, setCoachEnabled] = useState(true);
  const [aiStrength, setAiStrength] = useState<AiStrengthPreset>('BALANCED');
  const [gremlinControlMode, setGremlinControlMode] = useState<GremlinControlMode>('PASS_AND_PLAY');
  const [gremlinMissions, setGremlinMissions] = useState<number>(14);
  const [gremlinPreset, setGremlinPreset] = useState<GremlinPresetId>('STANDARD');
  const [mobileMenuOpen, setMobileMenuOpen] = useState(false);

  const [gameState, setGameState] = useState<GameState | null>(null);
  const [gremlinState, setGremlinState] = useState<GremlinGameState | null>(null);
  const [undoStack, setUndoStack] = useState<GameState[]>([]);
  const [lockedSightline, setLockedSightline] = useState<SightlineTarget | null>(null);
  const [hoverSightline, setHoverSightline] = useState<SightlineTarget | null>(null);

  // Cooperative AI Coach state (Web Worker)
  const [coopAiThinking, setCoopAiThinking] = useState(false);
  const [coopAiSuggestion, setCoopAiSuggestion] = useState<CoopSearchResult | null>(null);
  const [coopAiError, setCoopAiError] = useState<string | null>(null);

  // Gremlin AI state (Web Worker)
  const [gremlinAiThinking, setGremlinAiThinking] = useState(false);
  const [gremlinAiStatus, setGremlinAiStatus] = useState<string | null>(null);
  const coopAiReqSeqRef = useRef(0);
  const gremlinAiTurnHistoryRef = useRef<{
    turnKey: string;
    seenPositions: Set<string>;
    steps: number;
    canon: GremlinTeamCanon;
  }>({ turnKey: '', seenPositions: new Set(), steps: 0, canon: emptyGremlinTeamCanon() });

  const [bookletOpen, setBookletOpen] = useState(false);
  const [bookletPage, setBookletPage] = useState(1);
  const [bookletSection, setBookletSection] = useState<'coop' | 'gremlin'>('coop');
  const [galleryOpen, setGalleryOpen] = useState(false);
  const [logOpen, setLogOpen] = useState(false);
  const [inspectedCard, setInspectedCard] = useState<InspectedCard | null>(null);

  const resetAiState = () => {
    coopAiReqSeqRef.current += 1;
    cancelPendingAiRequests();
    setCoopAiThinking(false);
    setCoopAiSuggestion(null);
    setCoopAiError(null);
    setGremlinAiThinking(false);
    setGremlinAiStatus(null);
    gremlinAiTurnHistoryRef.current = {
      turnKey: '',
      seenPositions: new Set(),
      steps: 0,
      canon: emptyGremlinTeamCanon(),
    };
  };

  const exitToMenu = () => {
    resetAiState();
    setGameState(null);
    setGremlinState(null);
    setUndoStack([]);
    setLockedSightline(null);
    setHoverSightline(null);
    setMobileMenuOpen(false);
  };

  useEffect(() => {
    window.__SHABBAT_E2E__ = {
      getState: () => gameState,
      getGremlinState: () => gremlinState,
      getUndoDepth: () => undoStack.length,
      countCards: () => (gameState ? countAllPhysicalCards(gameState) : null),
      countGremlinCards: () => (gremlinState ? countAllGremlinCards(gremlinState) : null),
      loadScenario: (nextState: GameState) => {
        resetAiState();
        setGremlinState(null);
        setGameState(nextState);
        setUndoStack([]);
        setLockedSightline(null);
        setHoverSightline(null);
        setBookletOpen(false);
        setGalleryOpen(false);
        setLogOpen(false);
        setInspectedCard(null);
        setMobileMenuOpen(false);
      },
      loadGremlinScenario: (nextState: GremlinGameState) => {
        resetAiState();
        setGameState(null);
        setGremlinState(nextState);
        setBookletOpen(false);
        setGalleryOpen(false);
        setLogOpen(false);
        setInspectedCard(null);
        setMobileMenuOpen(false);
      },
    };
    return () => {
      delete window.__SHABBAT_E2E__;
    };
  }, [gameState, gremlinState, undoStack]);

  // Clear stale Coop AI suggestion whenever gameState changes
  useEffect(() => {
    coopAiReqSeqRef.current += 1;
    setCoopAiThinking(false);
    setCoopAiSuggestion(null);
    setCoopAiError(null);
  }, [gameState]);

  // Autonomous Gremlin Web Worker turn driver (TEAM_VS_AI or GREMLIN_VS_AI)
  useEffect(() => {
    if (!gremlinState) {
      setGremlinAiThinking(false);
      return;
    }
    if (gremlinState.phase === 'TEAM_WIN' || gremlinState.phase === 'GREMLIN_WIN') {
      setGremlinAiThinking(false);
      return;
    }

    const aiShouldPlayGremlin =
      gremlinState.controlMode === 'TEAM_VS_AI' && gremlinState.phase === 'GREMLIN_TURN';
    const aiShouldPlayTeam =
      gremlinState.controlMode === 'GREMLIN_VS_AI' &&
      (gremlinState.phase === 'TEAM_TURN' || gremlinState.phase === 'TEAM_SUBSTEP');

    if (!aiShouldPlayGremlin && !aiShouldPlayTeam) {
      setGremlinAiThinking(false);
      return;
    }

    // Belt-and-suspenders anti-loop guard for AI Team turns (prevents any repeated state or runaway free actions)
    if (aiShouldPlayTeam) {
      const turnKey = `${gremlinState.seed}:${gremlinState.round}:${gremlinState.totalTurns}:${gremlinState.activeHelperId}`;
      const posSig = [
        gremlinState.phase,
        gremlinState.actionsRemaining,
        gremlinState.mommyFreeErrandUsed ? 1 : 0,
        gremlinState.rooms.map((r) => r.state[0]).join(''),
        SEAT_ORDER.map(
          (h) =>
            `${gremlinState.helpers[h].slotIndex}:${gremlinState.helpers[h].carriedErrands
              .map((e) => e.id)
              .sort()
              .join(',')}`,
        ).join('|'),
        gremlinState.doneChores.length,
        gremlinState.readyTools.map((t) => t.id).join(','),
      ].join('#');

      const hist = gremlinAiTurnHistoryRef.current;
      if (hist.turnKey !== turnKey) {
        hist.turnKey = turnKey;
        hist.seenPositions = new Set([posSig]);
        hist.steps = 1;
        hist.canon = emptyGremlinTeamCanon();
      } else if (hist.seenPositions.has(posSig) || hist.steps >= 10) {
        setGremlinAiThinking(false);
        setGremlinAiStatus(`AI Team (${HELPER_DEFS[gremlinState.activeHelperId].name}) finished turn.`);
        hist.canon = emptyGremlinTeamCanon();
        setGremlinState((prev) =>
          prev && (prev.phase === 'TEAM_TURN' || prev.phase === 'TEAM_SUBSTEP')
            ? applyGremlinTeamEndTurn(prev)
            : prev,
        );
        return;
      } else {
        hist.seenPositions.add(posSig);
        hist.steps += 1;
      }
    }

    const currentCanon: GremlinTeamCanon = aiShouldPlayTeam
      ? { ...gremlinAiTurnHistoryRef.current.canon }
      : emptyGremlinTeamCanon();
    const expectedTurnKey = gremlinAiTurnHistoryRef.current.turnKey;

    let cancelled = false;
    setGremlinAiThinking(true);

    const timer = window.setTimeout(async () => {
      try {
        if (aiShouldPlayGremlin) {
          const res = await requestGremlinAiPlay(gremlinState, aiStrength);
          if (cancelled) return;
          const playedCard = gremlinState.gremlinHand[res.cardIndex];
          const targetRoom = gremlinState.rooms[res.targetSlot];
          setGremlinAiStatus(
            `AI Gremlin: ${playedCard?.title ?? 'Slow-Down'} → ${
              targetRoom?.card.name ?? 'room'
            }`,
          );
          setGremlinState((prev) =>
            prev && prev.phase === 'GREMLIN_TURN'
              ? applyGremlinPlay(prev, res.cardIndex, res.targetSlot)
              : prev,
          );
        } else if (aiShouldPlayTeam) {
          const res = await requestGremlinTeamAiMove(gremlinState, aiStrength, currentCanon);
          if (cancelled) return;
          const applied = applyGremlinTeamActionCodeWithCanon(
            gremlinState,
            res.actionCode,
            currentCanon,
            true,
          );
          if (gremlinAiTurnHistoryRef.current.turnKey === expectedTurnKey) {
            gremlinAiTurnHistoryRef.current.canon = applied.canon;
          }
          setGremlinAiStatus(
            `AI Team (${HELPER_DEFS[gremlinState.activeHelperId].name}): ${res.label}`,
          );
          setGremlinState((prev) =>
            prev === gremlinState
              ? applied.state
              : prev && (prev.phase === 'TEAM_TURN' || prev.phase === 'TEAM_SUBSTEP')
                ? applyGremlinTeamActionCodeWithCanon(prev, res.actionCode, currentCanon, true).state
                : prev,
          );
        }
      } catch (err) {
        if (!cancelled && !(err instanceof AiCancelledError)) {
          setGremlinAiStatus(
            `AI error: ${err instanceof Error ? err.message : String(err)}`,
          );
        }
      } finally {
        if (!cancelled) setGremlinAiThinking(false);
      }
    }, 500);

    return () => {
      cancelled = true;
      window.clearTimeout(timer);
      setGremlinAiThinking(false);
    };
  }, [gremlinState, aiStrength]);

  const screenKey = gameState
    ? `game-${gameState.seed}`
    : gremlinState
      ? `gremlin-${gremlinState.seed}`
      : 'menu';
  useEffect(() => {
    setMobileMenuOpen(false);
    const resetScroll = () => {
      window.scrollTo({ top: 0, left: 0, behavior: 'auto' });
      document.documentElement.scrollTop = 0;
      document.body.scrollTop = 0;
    };
    resetScroll();
    const raf = window.requestAnimationFrame(resetScroll);
    return () => window.cancelAnimationFrame(raf);
  }, [screenKey]);

  const legalMoves = useMemo(() => {
    if (!gameState || gameState.phase !== 'TURN' || gameState.actionsRemaining <= 0) return [];
    return getLegalMoves(gameState);
  }, [gameState]);

  const startNewGame = (diff = selectedDifficulty) => {
    resetAiState();
    const fresh = createInitialGameState({
      difficulty: diff,
      seed: getSeedFromUrl(),
      customMissionCount: customMissions ?? undefined,
    });
    setGremlinState(null);
    setGameState(fresh);
    setUndoStack([]);
    setLockedSightline(null);
    setHoverSightline(null);
    setMobileMenuOpen(false);
    window.scrollTo({ top: 0, left: 0, behavior: 'auto' });
  };

  const startNewGremlinGame = () => {
    resetAiState();
    const fresh = createGremlinGameState({
      seed: getSeedFromUrl(),
      presetId: gremlinPreset,
      totalMissions: gremlinMissions,
      controlMode: gremlinControlMode,
    });
    setGameState(null);
    setUndoStack([]);
    setGremlinState(fresh);
    setMobileMenuOpen(false);
    window.scrollTo({ top: 0, left: 0, behavior: 'auto' });
  };

  const transition = (next: GameState) => {
    if (!gameState || next === gameState) return;
    setUndoStack((prev) => [...prev, gameState]);
    setLockedSightline(null);
    setHoverSightline(null);
    setGameState(next);
  };

  const handleAskCoopAiCoach = async () => {
    if (!gameState || coopAiThinking) return;
    const reqSeq = ++coopAiReqSeqRef.current;
    setCoopAiThinking(true);
    setCoopAiError(null);
    try {
      const res = await requestCoopAiSuggestion(gameState, aiStrength);
      if (coopAiReqSeqRef.current === reqSeq) {
        setCoopAiSuggestion(res);
      }
    } catch (err) {
      if (coopAiReqSeqRef.current === reqSeq && !(err instanceof AiCancelledError)) {
        setCoopAiError(err instanceof Error ? err.message : String(err));
      }
    } finally {
      if (coopAiReqSeqRef.current === reqSeq) {
        setCoopAiThinking(false);
      }
    }
  };

  const handleApplyCoopAiSuggestion = (canonicalAction: number) => {
    if (!gameState) return;
    const mapping = getCoopCanonicalActions(gameState).actions.find(
      (a) => a.canonicalAction === canonicalAction,
    );
    if (!mapping) return;
    transition(mapping.apply(gameState));
  };

  const handleUndo = () => {
    if (undoStack.length === 0) return;
    const prev = undoStack[undoStack.length - 1];
    setUndoStack((stack) => stack.slice(0, -1));
    setLockedSightline(null);
    setHoverSightline(null);
    setGameState(prev);
  };

  const handleMove = (targetSlot: number) => {
    if (!gameState) return;
    transition(applyMove(gameState, targetSlot));
  };

  const handleAction = (actionId: string) => {
    if (!gameState) return;
    transition(applyAction(gameState, actionId));
  };

  const handleEndActions = () => {
    if (!gameState) return;
    transition(applyEndTurnActions(gameState));
  };

  const handleSubstepChoice = (payload: Parameters<typeof applySubstepChoice>[1]) => {
    if (!gameState) return;
    if (payload.type === 'CANCEL_SUBSTEP') {
      const canceled = applySubstepChoice(gameState, payload);
      if (canceled !== gameState) {
        setUndoStack((stack) =>
          stack.length > 0 && stack[stack.length - 1].phase === 'TURN' ? stack.slice(0, -1) : stack,
        );
        setGameState(canceled);
      }
      return;
    }
    if (payload.type === 'TOGGLE_ICE_COFFEE_SLOT') {
      setGameState(applySubstepChoice(gameState, payload));
      return;
    }
    transition(applySubstepChoice(gameState, payload));
  };

  const handleBoardSubstepClick = (slotIndex: number) => {
    if (!gameState || gameState.phase !== 'SUBSTEP' || !gameState.pendingSubstep) return;
    if (gameState.pendingSubstep.kind === 'ICE_COFFEE_PICK') {
      handleSubstepChoice({ type: 'TOGGLE_ICE_COFFEE_SLOT', slotIndex });
    }
  };

  const handleFlipEvent = () => {
    if (!gameState) return;
    const next = applyEventFlip(gameState);
    transition(next);
    if (window.innerWidth < 1060 && next.phase === 'EVENT_RESOLVED') {
      window.setTimeout(() => {
        window.requestAnimationFrame(() => {
          const reveal = document.querySelector('[data-testid="event-reveal-box"]');
          if (!reveal) return;
          const rect = reveal.getBoundingClientRect();
          const inView = rect.top >= 56 && rect.bottom <= window.innerHeight - 64;
          if (!inView) {
            const targetY = Math.max(0, window.scrollY + rect.top - 72);
            window.scrollTo({ top: targetY, behavior: 'auto' });
          }
        });
      }, 25);
    }
  };

  const handleAdvanceTurn = () => {
    if (!gameState) return;
    const next = applyAdvanceTurn(gameState);
    transition(next);
    if (window.innerWidth < 1060 && next.phase !== 'WON' && next.phase !== 'LOST') {
      window.requestAnimationFrame(() => {
        window.scrollTo({ top: 0, left: 0, behavior: 'auto' });
      });
    }
  };

  const openBooklet = (page = 1, section: 'coop' | 'gremlin' = 'coop') => {
    setBookletSection(section);
    setBookletPage(page);
    setBookletOpen(true);
    setMobileMenuOpen(false);
  };

  useEffect(() => {
    const anyModalOpen =
      bookletOpen || galleryOpen || logOpen || Boolean(inspectedCard) || mobileMenuOpen;
    if (!gameState || anyModalOpen) return;
    if (gameState.phase !== 'EVENT_READY' && gameState.phase !== 'EVENT_RESOLVED') return;

    const onKeyDown = (e: KeyboardEvent) => {
      if (e.key !== ' ' && e.key !== 'Enter') return;
      const target = e.target as HTMLElement | null;
      if (
        target &&
        ['BUTTON', 'INPUT', 'SELECT', 'TEXTAREA', 'SUMMARY', 'A'].includes(target.tagName)
      ) {
        return;
      }
      e.preventDefault();
      if (gameState.phase === 'EVENT_READY') handleFlipEvent();
      else if (gameState.phase === 'EVENT_RESOLVED') handleAdvanceTurn();
    };
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
  });

  const substepKey =
    gameState?.phase === 'SUBSTEP' && gameState.pendingSubstep
      ? `${gameState.pendingSubstep.kind}:${gameState.pendingSubstep.toolId}`
      : null;

  useEffect(() => {
    if (!substepKey) return;
    const scrollBoxIntoView = () => {
      const box = document.querySelector('.substep-box');
      if (!box) return;
      const rect = box.getBoundingClientRect();
      const inView = rect.top >= 64 && rect.bottom <= window.innerHeight - 24;
      if (!inView) {
        const targetY = Math.max(
          0,
          window.scrollY + rect.top - Math.max(72, (window.innerHeight - rect.height) / 2),
        );
        window.scrollTo({ top: targetY, behavior: 'auto' });
      }
    };
    const timer = window.setTimeout(() => {
      window.requestAnimationFrame(scrollBoxIntoView);
    }, 30);
    return () => window.clearTimeout(timer);
  }, [substepKey]);

  const scrollToBoard = () => window.scrollTo({ top: 0, left: 0, behavior: 'smooth' });
  const scrollToActions = () => {
    const el = document.querySelector('.substep-box') ?? document.getElementById('turn-actions-panel');
    if (el) {
      const rect = el.getBoundingClientRect();
      const targetY = Math.max(0, window.scrollY + rect.top - 64);
      window.scrollTo({ top: targetY, behavior: 'smooth' });
    }
  };

  const cfg = gameState ? DIFFICULTY_CONFIGS[gameState.difficulty] : null;
  const activeHelperDef = gameState ? HELPER_DEFS[gameState.activeHelperId] : null;
  const nextHelperName = gameState
    ? HELPER_DEFS[
        SEAT_ORDER[(SEAT_ORDER.indexOf(gameState.activeHelperId) + 1) % SEAT_ORDER.length]
      ].name
    : '';

  const unflippedClock = gameState
    ? gameState.clockRow.filter((c) => !c.flipped).length
    : gremlinState
      ? gremlinState.clockRow.filter((c) => !c.flipped).length
      : 6;
  const safeFlipsLeft = Math.max(0, unflippedClock - 1);
  const sunsetWarmth =
    !gameState && !gremlinState
      ? 0.08
      : safeFlipsLeft === 0
        ? 0.62
        : safeFlipsLeft === 1
          ? 0.42
          : safeFlipsLeft === 2
            ? 0.24
            : 0.08;
  const sunsetDark =
    !gameState && !gremlinState
      ? 0
      : safeFlipsLeft === 0
        ? 0.36
        : safeFlipsLeft === 1
          ? 0.16
          : 0;
  const isTwilight = Boolean((gameState || gremlinState) && safeFlipsLeft === 0);
  const activeSightline = hoverSightline ?? lockedSightline;

  return (
    <div
      className={`app-shell tabletop-surface ${isTwilight ? 'is-twilight' : ''}`}
      data-sunset-phase={isTwilight ? 'twilight' : safeFlipsLeft <= 2 ? 'golden' : 'afternoon'}
      style={
        {
          '--table-wood-url': `url("${new URL(assetUrl(TABLE_WOOD_IMAGE), document.baseURI).href}")`,
          '--sunset-warmth': sunsetWarmth,
          '--sunset-dark': sunsetDark,
        } as React.CSSProperties
      }
    >
      <div className="sunset-candle-overlay" aria-hidden="true" />
      <header className="topbar">
        <div className="topbar-row-primary">
          <div className="topbar-brand">
            <button
              type="button"
              className="topbar-title-btn"
              onClick={exitToMenu}
            >
              <span className="topbar-title">Preparing for Shabbat</span>
              <span className="topbar-sub">Cooper Family Edition</span>
            </button>

            {gameState && cfg && (() => {
              const blockedCount = countBlockedRooms(gameState);
              const inCleanupPhase = isCleanHouseCleanupPhase(gameState);
              return (
                <div className="topbar-stats">
                  <span className="stat-chip stat-chip-desktop">{cfg.name}</span>
                  <span className="stat-chip" data-testid="topbar-round-chip">
                    R{gameState.round} · T{gameState.turnInRound}/4
                  </span>
                  <span className="stat-chip gold" data-testid="topbar-done-chip">
                    ✓ {gameState.doneChores.length}/{gameState.totalMissionsTarget ?? cfg.totalChores}
                  </span>
                  <span
                    className={`stat-chip ${
                      inCleanupPhase
                        ? 'cleanhouse-alert'
                        : blockedCount > 0
                          ? 'cleanhouse-warn'
                          : 'cleanhouse-ok'
                    }`}
                    data-testid="topbar-cleanhouse-chip"
                    title="Clean House rule: have 0 Red Blocked rooms when all Missions are done to win"
                  >
                    {inCleanupPhase
                      ? `Cleanup: ${blockedCount} Red!`
                      : blockedCount > 0
                        ? `Red: ${blockedCount} (0 to win)`
                        : 'Clean: 0 Red'}
                  </span>
                </div>
              );
            })()}
          </div>

          <div className="topbar-mobile-quick">
            {gameState && (
              <button
                type="button"
                className="nav-btn"
                data-testid="undo-btn-mobile"
                disabled={undoStack.length === 0}
                onClick={handleUndo}
                aria-label="Undo last action"
              >
                ↶{undoStack.length > 0 ? ` ${undoStack.length}` : ''}
              </button>
            )}
            <button
              type="button"
              className={`nav-btn ${mobileMenuOpen ? 'active' : ''}`}
              data-testid="mobile-menu-toggle"
              aria-expanded={mobileMenuOpen}
              aria-label="Toggle menu"
              onClick={() => setMobileMenuOpen((v) => !v)}
            >
              {mobileMenuOpen ? '✕' : '☰'}
            </button>
          </div>
        </div>

        <nav
          className={`topbar-actions ${mobileMenuOpen ? 'mobile-open' : ''}`}
          aria-label="Game controls"
        >
          {gameState && (
            <>
              <button
                type="button"
                className="nav-btn nav-btn-desktop-undo"
                data-testid="undo-btn-desktop"
                disabled={undoStack.length === 0}
                onClick={handleUndo}
              >
                ↶ Undo ({undoStack.length})
              </button>
              <button
                type="button"
                className={`nav-btn ${coachEnabled ? 'active' : ''}`}
                data-testid="nav-coach-btn"
                onClick={() => {
                  setCoachEnabled((v) => !v);
                  setMobileMenuOpen(false);
                }}
              >
                Coach: {coachEnabled ? 'On' : 'Off'}
              </button>
              <button
                type="button"
                className="nav-btn"
                data-testid="nav-log-btn"
                onClick={() => {
                  setLogOpen(true);
                  setMobileMenuOpen(false);
                }}
              >
                Log
              </button>
            </>
          )}
          {(() => {
            const isGremlinNav = Boolean(gremlinState) || (!gameState && startMode === 'GREMLIN');
            return (
              <>
                <button
                  type="button"
                  className="nav-btn"
                  data-testid="nav-howto-btn"
                  title={
                    isGremlinNav
                      ? 'Opens Gremlin Quick Reference (Page 8 of 8)'
                      : "Opens Kid's Guide (Page 11 of 12)"
                  }
                  onClick={() => (isGremlinNav ? openBooklet(8, 'gremlin') : openBooklet(11, 'coop'))}
                >
                  How to Play
                </button>
                <button
                  type="button"
                  className="nav-btn"
                  data-testid="nav-rulebook-btn"
                  onClick={() => (isGremlinNav ? openBooklet(1, 'gremlin') : openBooklet(1, 'coop'))}
                >
                  {isGremlinNav ? 'Rulebook (8p)' : 'Rulebook (12p)'}
                </button>
              </>
            );
          })()}
          <button
            type="button"
            className="nav-btn"
            data-testid="nav-gallery-btn"
            onClick={() => {
              setGalleryOpen(true);
              setMobileMenuOpen(false);
            }}
          >
            72 Cards
          </button>
          {(gameState || gremlinState) && (
            <button
              type="button"
              className="nav-btn"
              data-testid="nav-menu-btn"
              onClick={exitToMenu}
            >
              Menu
            </button>
          )}
        </nav>
      </header>

      {gremlinState ? (
        <GremlinBoardView
          state={gremlinState}
          aiThinking={gremlinAiThinking}
          aiStatusText={gremlinAiStatus}
          onTeamMove={(slot) => {
            setGremlinAiStatus(null);
            setGremlinState((prev) => (prev ? applyGremlinTeamMove(prev, slot) : prev));
          }}
          onTeamAction={(id) => {
            setGremlinAiStatus(null);
            setGremlinState((prev) => (prev ? applyGremlinTeamAction(prev, id) : prev));
          }}
          onTeamSubstep={(payload) => {
            setGremlinAiStatus(null);
            setGremlinState((prev) => (prev ? applyGremlinTeamSubstep(prev, payload) : prev));
          }}
          onTeamEndTurn={() => {
            setGremlinAiStatus(null);
            setGremlinState((prev) => (prev ? applyGremlinTeamEndTurn(prev) : prev));
          }}
          onGremlinPlay={(ci, slot) => {
            setGremlinAiStatus(null);
            setGremlinState((prev) => (prev ? applyGremlinPlay(prev, ci, slot) : prev));
          }}
          onAcknowledgeCurtain={() =>
            setGremlinState((prev) => (prev ? acknowledgeGremlinPrivacyCurtain(prev) : prev))
          }
          onNewGame={startNewGremlinGame}
          onBackToMenu={exitToMenu}
          onOpenBooklet={openBooklet}
        />
      ) : !gameState ? (
        <StartScreen
          mode={startMode}
          difficulty={selectedDifficulty}
          customMissions={customMissions}
          coachEnabled={coachEnabled}
          aiStrength={aiStrength}
          gremlinControlMode={gremlinControlMode}
          gremlinMissions={gremlinMissions}
          gremlinPreset={gremlinPreset}
          onSelectMode={setStartMode}
          onSelectDifficulty={setSelectedDifficulty}
          onChangeCustomMissions={setCustomMissions}
          onToggleCoach={setCoachEnabled}
          onSelectAiStrength={setAiStrength}
          onSelectGremlinControlMode={setGremlinControlMode}
          onSelectGremlinMissions={setGremlinMissions}
          onSelectGremlinPreset={setGremlinPreset}
          onStartGame={() => startNewGame(selectedDifficulty)}
          onStartGremlinGame={startNewGremlinGame}
          onOpenBooklet={openBooklet}
          onOpenGallery={() => setGalleryOpen(true)}
          onInspectCard={setInspectedCard}
        />
      ) : (
        <main className="game-container living-table-grid">
          <ClockStrip state={gameState} onInspectCard={setInspectedCard} />

          <MissionRowZone
            state={gameState}
            lockedSightline={lockedSightline}
            onPlayAction={handleAction}
            onToggleSightline={setLockedSightline}
            onHoverSightline={setHoverSightline}
            onInspectCard={setInspectedCard}
          />

          <BoardGrid
            state={gameState}
            legalMoves={legalMoves}
            activeSightline={activeSightline}
            lockedSightline={lockedSightline}
            onClearSightline={() => setLockedSightline(null)}
            onClickMoveSlot={handleMove}
            onClickBoardAction={handleAction}
            onClickSubstepSlot={handleBoardSubstepClick}
            onPickSnackHelper={(helperId) =>
              handleSubstepChoice({ type: 'PICK_SNACK_HELPER', helperId })
            }
            onInspectCard={setInspectedCard}
          />

          <div className="area-actions" id="turn-actions-panel">
            <ActionPanel
              state={gameState}
              legalMoves={legalMoves}
              coachEnabled={coachEnabled}
              aiThinking={coopAiThinking}
              aiSuggestion={coopAiSuggestion}
              aiError={coopAiError}
              onAskAiCoach={handleAskCoopAiCoach}
              onApplyAiSuggestion={handleApplyCoopAiSuggestion}
              onMove={handleMove}
              onAction={handleAction}
              onEndActions={handleEndActions}
              onSubstepChoice={handleSubstepChoice}
              onFlipEvent={handleFlipEvent}
              onAdvanceTurn={handleAdvanceTurn}
              onInspectCard={setInspectedCard}
            />
          </div>

          <ToolboxEventsZone
            state={gameState}
            onPlayAction={handleAction}
            onCancelSubstep={() => handleSubstepChoice({ type: 'CANCEL_SUBSTEP' })}
            onFlipEvent={handleFlipEvent}
            onInspectCard={setInspectedCard}
          />

          <FigureBar
            state={gameState}
            onPlayAction={handleAction}
            onPickSnackHelper={(helperId) =>
              handleSubstepChoice({ type: 'PICK_SNACK_HELPER', helperId })
            }
            onHoverSightline={setHoverSightline}
            onInspectCard={setInspectedCard}
          />
        </main>
      )}

      {gameState && activeHelperDef && gameState.phase !== 'WON' && gameState.phase !== 'LOST' && (
        <div
          className="mobile-turn-dock"
          data-testid="mobile-turn-dock"
          role="region"
          aria-label="Quick Turn Controls"
        >
          <button
            type="button"
            className="mobile-dock-helper"
            data-testid="mobile-dock-board-btn"
            onClick={scrollToBoard}
            aria-label="Jump to top of Shabbat table and 3 by 3 House"
          >
            <img
              src={assetUrl(activeHelperDef.avatarImage)}
              alt={activeHelperDef.name}
              className="mobile-dock-avatar"
              style={{ '--helper-color': activeHelperDef.accent } as React.CSSProperties}
            />
            <div className="mobile-dock-info">
              <span className="mobile-dock-name">{activeHelperDef.name}</span>
              <span className="mobile-dock-meta">
                {gameState.phase === 'TURN' || gameState.phase === 'SUBSTEP'
                  ? `${gameState.actionsRemaining}/2 Actions`
                  : gameState.phase === 'EVENT_READY'
                    ? 'Flip 1 Event'
                    : gameState.turnInRound === 4
                      ? `End Round ${gameState.round}`
                      : `Next: ${nextHelperName}`}
              </span>
            </div>
          </button>

          <div className="mobile-dock-cta">
            {gameState.phase === 'TURN' && (
              <>
                <button
                  type="button"
                  className="btn btn-secondary btn-sm"
                  data-testid="mobile-dock-actions-btn"
                  onClick={scrollToActions}
                >
                  Actions
                </button>
                {gameState.actionsRemaining === 0 && (
                  <button
                    type="button"
                    className="btn btn-gold btn-sm"
                    data-testid="mobile-dock-end-actions-btn"
                    onClick={handleEndActions}
                  >
                    Flip Event →
                  </button>
                )}
              </>
            )}
            {gameState.phase === 'SUBSTEP' && gameState.pendingSubstep?.kind === 'ICE_COFFEE_PICK' && (
              <button
                type="button"
                className={`btn btn-sm ${
                  gameState.pendingSubstep.selectedSlots.length > 0 ? 'btn-gold' : 'btn-secondary'
                }`}
                data-testid="mobile-dock-substep-btn"
                onClick={() => {
                  if (gameState.pendingSubstep?.kind === 'ICE_COFFEE_PICK' && gameState.pendingSubstep.selectedSlots.length > 0) {
                    handleSubstepChoice({ type: 'CONFIRM_ICE_COFFEE' });
                  } else {
                    scrollToBoard();
                  }
                }}
              >
                {gameState.pendingSubstep.selectedSlots.length > 0
                  ? `Clear Selected (${gameState.pendingSubstep.selectedSlots.length})`
                  : 'Tap 1–2 Cluttered'}
              </button>
            )}
            {gameState.phase === 'SUBSTEP' && gameState.pendingSubstep?.kind === 'SNACK_SUMMONS_PICK' && (
              <button
                type="button"
                className="btn btn-gold btn-sm"
                data-testid="mobile-dock-substep-btn"
                onClick={scrollToActions}
              >
                Pick Teammate
              </button>
            )}
            {gameState.phase === 'EVENT_READY' && (
              <button
                type="button"
                className="btn btn-gold btn-sm"
                data-testid="mobile-dock-flip-btn"
                onClick={handleFlipEvent}
              >
                Flip 1 Event
              </button>
            )}
            {gameState.phase === 'EVENT_RESOLVED' && (
              <button
                type="button"
                className="btn btn-primary btn-sm"
                data-testid="mobile-dock-advance-btn"
                onClick={handleAdvanceTurn}
              >
                {gameState.turnInRound === 4
                  ? gameState.clockShields.length > 0
                    ? 'Shield Clock →'
                    : 'Flip Clock →'
                  : `${nextHelperName} →`}
              </button>
            )}
          </div>
        </div>
      )}

      <BookletModal
        open={bookletOpen}
        initialPage={bookletPage}
        initialSection={bookletSection}
        onClose={() => setBookletOpen(false)}
      />
      <CardGalleryModal
        open={galleryOpen}
        onClose={() => setGalleryOpen(false)}
        onInspect={setInspectedCard}
      />
      <CardInspectModal card={inspectedCard} onClose={() => setInspectedCard(null)} />
      {gameState && (
        <>
          <HistoryLogModal open={logOpen} log={gameState.log} onClose={() => setLogOpen(false)} />
          <EndGameModal
            state={gameState}
            onPlayAgain={() => startNewGame(gameState.difficulty)}
            onBackToMenu={exitToMenu}
          />
        </>
      )}
    </div>
  );
}
