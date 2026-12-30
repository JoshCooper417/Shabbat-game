import { useEffect, useState } from 'react';
import { assetUrl, COVER_IMAGE, HELPER_DEFS, SEAT_ORDER, ZONE_META } from '../data/cards';
import {
  GremlinGameState,
  GremlinPlayCandidate,
  getGremlinLegalPlays,
  getGremlinTeamActions,
  getGremlinTeamLegalMoves,
} from '../engine/gremlin';
import { HelperId, ToolKind, ZoneId } from '../engine/types';

const TOOL_SHORT_DESCS: Record<ToolKind, string> = {
  ICE_COFFEE: 'Clear 1 or 2 Cluttered rooms anywhere (1 Action)',
  SNACK_SUMMONS: 'Pull a teammate into your room (1 Action)',
  EARLY_PREP: 'Blocks the next Clock flip (1 Action, one-time)',
};

interface GremlinBoardViewProps {
  state: GremlinGameState;
  aiThinking: boolean;
  aiStatusText: string | null;
  onTeamMove: (slot: number) => void;
  onTeamAction: (actionId: string) => void;
  onTeamSubstep: (
    payload:
      | { type: 'TOGGLE_ICE_COFFEE_SLOT'; slotIndex: number }
      | { type: 'CONFIRM_ICE_COFFEE' }
      | { type: 'PICK_SNACK_HELPER'; helperId: HelperId }
      | { type: 'CANCEL_SUBSTEP' },
  ) => void;
  onTeamEndTurn: () => void;
  onGremlinPlay: (cardIndex: number, targetSlot: number) => void;
  onAcknowledgeCurtain: () => void;
  onNewGame: () => void;
  onBackToMenu: () => void;
  onOpenBooklet: (page?: number, section?: 'coop' | 'gremlin') => void;
}

export function GremlinBoardView({
  state,
  aiThinking,
  aiStatusText,
  onTeamMove,
  onTeamAction,
  onTeamSubstep,
  onTeamEndTurn,
  onGremlinPlay,
  onAcknowledgeCurtain,
  onNewGame,
  onBackToMenu,
  onOpenBooklet,
}: GremlinBoardViewProps) {
  const [selectedCardIdx, setSelectedCardIdx] = useState<number | null>(null);
  const [hoveredSlot, setHoveredSlot] = useState<number | null>(null);

  useEffect(() => {
    setSelectedCardIdx(null);
    setHoveredSlot(null);
  }, [state.phase, state.round, state.gremlinPlaysRemaining, state.seed]);

  const isHumanTeamTurn =
    (state.phase === 'TEAM_TURN' || state.phase === 'TEAM_SUBSTEP') &&
    state.controlMode !== 'GREMLIN_VS_AI';
  const isHumanGremlinTurn =
    state.phase === 'GREMLIN_TURN' && state.controlMode !== 'TEAM_VS_AI';

  const legalMoves = isHumanTeamTurn && state.phase === 'TEAM_TURN' ? getGremlinTeamLegalMoves(state) : [];
  const moveSlotSet = new Set(legalMoves.map((m) => m.targetSlot));
  const { legal: teamActions, disabledHints: teamDisabledHints } =
    isHumanTeamTurn && state.phase === 'TEAM_TURN'
      ? getGremlinTeamActions(state)
      : { legal: [], disabledHints: [] };

  const legalGremlinPlays: GremlinPlayCandidate[] = isHumanGremlinTurn
    ? getGremlinLegalPlays(state)
    : [];
  const safeSelectedCardIdx =
    isHumanGremlinTurn &&
    selectedCardIdx !== null &&
    selectedCardIdx >= 0 &&
    selectedCardIdx < state.gremlinHand.length
      ? selectedCardIdx
      : null;
  const selectedCard =
    safeSelectedCardIdx !== null ? state.gremlinHand[safeSelectedCardIdx] : null;
  const validTargetsForSelectedCard = new Set(
    safeSelectedCardIdx === null
      ? []
      : legalGremlinPlays
          .filter((p) => p.cardIndex === safeSelectedCardIdx)
          .map((p) => p.targetSlot),
  );

  const getAutoScanSlot = (zone: ZoneId): number | null => {
    const nonBlocked = state.rooms.filter((r) => r.card.zone === zone && r.state !== 'BLOCKED');
    if (nonBlocked.length === 0) return null;
    const target = nonBlocked.find((r) => r.state === 'CLUTTERED') ?? nonBlocked[0];
    return target.slotIndex;
  };

  const doubleZones =
    selectedCard?.kind === 'DOUBLE_TROUBLE' && selectedCard.zones ? selectedCard.zones : null;
  const autoZ0 = doubleZones ? getAutoScanSlot(doubleZones[0]) : null;
  const autoZ1 = doubleZones ? getAutoScanSlot(doubleZones[1]) : null;
  const activeAutoHitSlot = (() => {
    if (!doubleZones || hoveredSlot === null || !validTargetsForSelectedCard.has(hoveredSlot)) {
      return null;
    }
    const hoveredZone = state.rooms[hoveredSlot].card.zone;
    return hoveredZone === doubleZones[0] ? autoZ1 : autoZ0;
  })();

  const blockedCount = state.rooms.filter((r) => r.state === 'BLOCKED').length;
  const faceDownClocks = state.clockRow.filter((c) => !c.flipped).length;
  const baseSafeFlips = Math.max(0, faceDownClocks - 1);
  const shieldCount = state.clockShields.length;
  const totalSafeFlipsLeft = baseSafeFlips + shieldCount;
  const gremlinDef = HELPER_DEFS[state.gremlinHelperId];
  const activeDef = HELPER_DEFS[state.activeHelperId];

  const timeFliesLossNote = (() => {
    if (state.phase !== 'GREMLIN_WIN' || state.lossKind !== 'SHABBAT_CLOCK') return null;
    if (state.lossReason?.includes('Time Flies')) return null;
    const tfFlips = state.log.filter(
      (e) => e.kind === 'EVENT' && e.message.includes('Friday Afternoon flipped (Time Flies)'),
    );
    const tfThisRound = tfFlips.filter((e) => e.round === state.round);
    if (tfThisRound.length > 0) {
      return tfThisRound.length === 1
        ? 'Time Flies flipped 1 extra Clock card this round.'
        : `Time Flies flipped ${tfThisRound.length} extra Clock cards this round.`;
    }
    if (tfFlips.length > 0) {
      const rounds = Array.from(new Set(tfFlips.map((e) => e.round)));
      return rounds.length === 1
        ? `Time Flies flipped 1 extra Clock card in Round ${rounds[0]}.`
        : `Time Flies flipped ${tfFlips.length} extra Clock cards earlier (Rounds ${rounds.join(', ')}).`;
    }
    if (state.boxedSlowDowns.some((c) => c.kind === 'TIME_FLIES')) {
      return 'Time Flies flipped 1 extra Clock card earlier in the game.';
    }
    return null;
  })();

  const handleRoomClick = (slotIndex: number) => {
    if (aiThinking) return;
    if (isHumanTeamTurn && state.phase === 'TEAM_TURN' && moveSlotSet.has(slotIndex)) {
      onTeamMove(slotIndex);
      return;
    }
    if (
      isHumanTeamTurn &&
      state.phase === 'TEAM_SUBSTEP' &&
      state.pendingSubstep?.kind === 'ICE_COFFEE_PICK'
    ) {
      onTeamSubstep({ type: 'TOGGLE_ICE_COFFEE_SLOT', slotIndex });
      return;
    }
    if (
      isHumanGremlinTurn &&
      safeSelectedCardIdx !== null &&
      validTargetsForSelectedCard.has(slotIndex)
    ) {
      setSelectedCardIdx(null);
      setHoveredSlot(null);
      onGremlinPlay(safeSelectedCardIdx, slotIndex);
    }
  };

  return (
    <div className="gremlin-shell" data-testid="gremlin-board-view">
      <header className="gremlin-topbar">
        <div>
          <strong>The Friday Balagan Gremlin!</strong> · Round {state.round} ·{' '}
          <span>Gremlin: {gremlinDef.name}</span>
        </div>
        <div className="gremlin-topbar-metrics">
          <span className="pill-badge">
            Missions: {state.doneChores.length}/{state.totalMissionsTarget}
          </span>
          <span
            className={`pill-badge ${totalSafeFlipsLeft === 0 ? 'danger' : ''}`}
            data-testid="gremlin-clock-meter"
          >
            Clock: {totalSafeFlipsLeft} safe flip{totalSafeFlipsLeft === 1 ? '' : 's'} left
            {shieldCount > 0 ? ` (${shieldCount} from Aviel)` : ''}
          </span>
          <span className={`pill-badge ${blockedCount >= 4 ? 'danger' : ''}`} data-testid="gremlin-blocked-meter">
            Blocked: {blockedCount}/5
          </span>
        </div>
        <div className="gremlin-topbar-actions">
          <button type="button" className="btn btn-secondary btn-xs" onClick={() => onOpenBooklet(1, 'gremlin')}>
            Gremlin Rules
          </button>
          <button type="button" className="btn btn-secondary btn-xs" onClick={onNewGame}>
            New Game
          </button>
          <button type="button" className="btn btn-secondary btn-xs" onClick={onBackToMenu}>
            Menu
          </button>
        </div>
      </header>

      {(aiThinking || aiStatusText) && (
        <div className="ai-thinking-banner" data-testid="ai-thinking-banner" role="status">
          {aiThinking ? 'Neural-Network AI thinking…' : aiStatusText}
        </div>
      )}

      {state.lastActionNote && (
        <div className="gremlin-note-banner" data-testid="gremlin-last-note">
          {state.lastActionNote}
        </div>
      )}

      {(state.phase === 'GREMLIN_CURTAIN' || state.phase === 'TEAM_CURTAIN') && (
        <div className="curtain-overlay" data-testid="gremlin-privacy-curtain">
          <div className="curtain-card">
            <h2>
              {state.phase === 'GREMLIN_CURTAIN'
                ? `Pass the screen to ${gremlinDef.name} (The Gremlin)`
                : `Pass the screen back to Team Shabbat (${activeDef.name})`}
            </h2>
            <p>
              {state.phase === 'GREMLIN_CURTAIN'
                ? 'Keep the Gremlin’s 3-card Slow-Down hand hidden from Team Shabbat.'
                : `Round ${state.round} is ready. Make sure the Gremlin hand is hidden before continuing.`}
            </p>
            <button
              type="button"
              className="btn btn-gold"
              data-testid="gremlin-curtain-continue"
              onClick={onAcknowledgeCurtain}
            >
              {state.phase === 'GREMLIN_CURTAIN' ? 'Reveal Gremlin Hand (3 Plays)' : 'Start Team Shabbat Turn'}
            </button>
          </div>
        </div>
      )}

      {(state.phase === 'TEAM_WIN' || state.phase === 'GREMLIN_WIN') && (
        <div className="curtain-overlay" data-testid="gremlin-endgame-modal">
          <div className="curtain-card gremlin-endgame-card">
            <img
              src={assetUrl(
                state.phase === 'TEAM_WIN'
                  ? COVER_IMAGE
                  : state.lossKind === 'SHABBAT_CLOCK'
                    ? 'assets/cards/clock_72_shabbat_begins_QTY1.webp'
                    : gremlinDef.avatarImage,
              )}
              alt={
                state.phase === 'TEAM_WIN'
                  ? 'Cooper Family Shabbat victory'
                  : state.lossKind === 'SHABBAT_CLOCK'
                    ? 'Shabbat Begins! card'
                    : `${gremlinDef.name} the Balagan Gremlin`
              }
              className="gremlin-end-art"
            />
            <h2>{state.phase === 'TEAM_WIN' ? 'Team Shabbat Wins!' : 'The Balagan Gremlin Wins!'}</h2>
            <p>
              {state.phase === 'TEAM_WIN'
                ? `All ${state.totalMissionsTarget} Missions finished in Round ${state.round}!`
                : state.lossReason ?? 'The house fell into balagan before Shabbat.'}
            </p>
            {timeFliesLossNote && (
              <p className="gremlin-end-extra-note" data-testid="gremlin-time-flies-note">
                {timeFliesLossNote}
              </p>
            )}
            <div className="end-stats-grid">
              <div className="end-stat-box">
                <span className="end-stat-val">
                  {state.doneChores.length}/{state.totalMissionsTarget}
                </span>
                <span className="end-stat-lbl">Missions Done</span>
              </div>
              <div className="end-stat-box">
                <span className="end-stat-val">Round {state.round}</span>
                <span className="end-stat-lbl">Gremlin: {gremlinDef.name}</span>
              </div>
              <div className="end-stat-box">
                <span className="end-stat-val">{blockedCount}/5</span>
                <span className="end-stat-lbl">Blocked Rooms</span>
              </div>
            </div>
            <div className="start-cta-row">
              <button type="button" className="btn btn-gold" onClick={onNewGame}>
                Play Again
              </button>
              <button type="button" className="btn btn-secondary" onClick={onBackToMenu}>
                Back to Start
              </button>
            </div>
          </div>
        </div>
      )}

      <div className="gremlin-main-grid">
        <section className="gremlin-board-section">
          <div className="gremlin-3x3">
            {state.rooms.map((room) => {
              const zm = ZONE_META[room.card.zone];
              const helpersHere = SEAT_ORDER.filter((id) => state.helpers[id].slotIndex === room.slotIndex);
              const isMoveTarget = isHumanTeamTurn && state.phase === 'TEAM_TURN' && moveSlotSet.has(room.slotIndex);
              const isIcTarget =
                isHumanTeamTurn &&
                state.phase === 'TEAM_SUBSTEP' &&
                state.pendingSubstep?.kind === 'ICE_COFFEE_PICK' &&
                state.pendingSubstep.eligibleSlots.includes(room.slotIndex);
              const isIcSelected =
                state.pendingSubstep?.kind === 'ICE_COFFEE_PICK' &&
                state.pendingSubstep.selectedSlots.includes(room.slotIndex);
              const isGremlinTarget = isHumanGremlinTurn && validTargetsForSelectedCard.has(room.slotIndex);
              const isAbbaGuarded =
                state.gremlinHelperId !== 'ABBA' &&
                room.state === 'CLUTTERED' &&
                state.helpers.ABBA.slotIndex === room.slotIndex;
              const isHighlightedGremlinTarget = isGremlinTarget && !isAbbaGuarded;
              const isGuardedGremlinTarget = isGremlinTarget && isAbbaGuarded;
              const isPotentialAutoSecondHit =
                doubleZones !== null && (room.slotIndex === autoZ0 || room.slotIndex === autoZ1);
              const isAutoSecondHitActive = activeAutoHitSlot === room.slotIndex;
              const isAutoSecondHitPreview = activeAutoHitSlot === null && isPotentialAutoSecondHit;
              const isAutoSecondHit = isAutoSecondHitActive || isAutoSecondHitPreview;
              const isAutoSecondHitSuperseded = isPotentialAutoSecondHit && !isAutoSecondHit;
              const triggerZoneForPreview =
                doubleZones && room.slotIndex === autoZ0
                  ? doubleZones[1]
                  : doubleZones
                    ? doubleZones[0]
                    : null;
              const clickable = !aiThinking && (isMoveTarget || isIcTarget || isGremlinTarget);

              return (
                <button
                  key={room.slotIndex}
                  type="button"
                  data-testid={`gremlin-room-${room.slotIndex}`}
                  data-abba-guarded={isAbbaGuarded ? 'true' : 'false'}
                  data-auto-second-hit={isAutoSecondHit ? 'true' : 'false'}
                  title={
                    isGuardedGremlinTarget
                      ? "Abba would cancel this card: Clutter Guard prevents this Cluttered room from flipping Blocked (only click to cycle or trigger Time Flies / Double Trouble's other zone)"
                      : isAbbaGuarded
                        ? 'Guarded by Abba: Slow-Downs cannot flip this Cluttered room to Blocked while Abba stands here'
                        : undefined
                  }
                  className={[
                    'gremlin-room-tile',
                    `state-${room.state.toLowerCase()}`,
                    clickable ? 'clickable' : '',
                    isHighlightedGremlinTarget ? 'gremlin-target' : '',
                    isGuardedGremlinTarget ? 'gremlin-target-guarded' : '',
                    isAutoSecondHit ? 'gremlin-auto-hit' : '',
                    isAutoSecondHitActive ? 'gremlin-auto-hit-active' : '',
                    isIcSelected ? 'ic-selected' : '',
                  ].join(' ')}
                  style={{ borderColor: room.state === 'BLOCKED' ? '#a62c2b' : zm.color }}
                  disabled={!clickable}
                  onMouseEnter={() => {
                    if (isGremlinTarget) setHoveredSlot(room.slotIndex);
                  }}
                  onMouseLeave={() => {
                    if (hoveredSlot === room.slotIndex) setHoveredSlot(null);
                  }}
                  onFocus={() => {
                    if (isGremlinTarget) setHoveredSlot(room.slotIndex);
                  }}
                  onBlur={() => {
                    if (hoveredSlot === room.slotIndex) setHoveredSlot(null);
                  }}
                  onClick={() => handleRoomClick(room.slotIndex)}
                >
                  <div className="gremlin-room-head">
                    <span className="zone-pill" style={{ background: zm.color }}>
                      {zm.shortName}
                    </span>
                    <span className="room-state-tag">{room.state}</span>
                  </div>
                  <div className="gremlin-room-name">{room.card.name}</div>
                  {isIcSelected && (
                    <div
                      className="ic-selected-badge"
                      data-testid={`gremlin-ic-selected-${room.slotIndex}`}
                    >
                      ✓ Selected to Clear
                    </div>
                  )}
                  {isAbbaGuarded && (
                    <div
                      className="abba-guard-badge"
                      data-testid={`gremlin-abba-guard-${room.slotIndex}`}
                    >
                      {isGuardedGremlinTarget
                        ? '🛡️ Abba would cancel this card'
                        : '🛡️ Guarded by Abba'}
                    </div>
                  )}
                  {isPotentialAutoSecondHit && (
                    <div
                      className={`gremlin-auto-hit-badge ${isAutoSecondHitSuperseded ? 'is-superseded' : ''}`}
                      data-testid={
                        isAutoSecondHit ? `gremlin-auto-hit-${room.slotIndex}` : undefined
                      }
                      aria-hidden={isAutoSecondHitSuperseded || undefined}
                    >
                      {isAutoSecondHitActive
                        ? `⚡ Auto 2nd hit${isAbbaGuarded ? ' (Abba guards)' : ''}`
                        : `⚡ 2nd hit if ${
                            triggerZoneForPreview ? ZONE_META[triggerZoneForPreview].shortName : ''
                          }${isAbbaGuarded ? ' (Abba)' : ''}`}
                    </div>
                  )}
                  <div className="gremlin-room-helpers">
                    {helpersHere.map((hid) => {
                      const carried = state.helpers[hid].carriedErrands;
                      return (
                        <span
                          key={hid}
                          data-testid={`gremlin-helper-chip-${hid}`}
                          className={`mini-helper-chip ${hid === state.gremlinHelperId ? 'is-gremlin' : ''}`}
                        >
                          <img src={assetUrl(HELPER_DEFS[hid].avatarImage)} alt={HELPER_DEFS[hid].name} />
                          <span>
                            {HELPER_DEFS[hid].name}
                            {hid === state.gremlinHelperId ? ' (Gremlin)' : ''}
                          </span>
                          {carried.map((err) => (
                            <span
                              key={err.id}
                              data-testid={`gremlin-carried-${err.id}`}
                              className="mini-errand-tag"
                              style={{ borderColor: ZONE_META[err.endZone!].color }}
                              title={`Carrying "${err.title}" — deliver to ${ZONE_META[err.endZone!].name}`}
                            >
                              {err.title} → {ZONE_META[err.endZone!].shortName}
                            </span>
                          ))}
                        </span>
                      );
                    })}
                  </div>
                </button>
              );
            })}
          </div>

          <div className="gremlin-missions-strip">
            <h3>Mission Row ({state.choreRow.length} face-up · {state.choreDeck.length} deck)</h3>
            <div className="gremlin-mission-cards">
              {state.choreRow.map((m) => (
                <div key={m.id} className="gremlin-mission-pill">
                  <span className="zone-pill" style={{ background: ZONE_META[m.zone].color }}>
                    {m.type === 'TEAM_CHORE'
                      ? `Team · Any ${ZONE_META[m.zone].shortName}`
                      : `${ZONE_META[m.zone].shortName} → ${ZONE_META[m.endZone!].shortName}`}
                  </span>
                  <strong>{m.title}</strong>
                </div>
              ))}
            </div>
            {(() => {
              const allCarried = state.teamOrder.flatMap((hid) =>
                state.helpers[hid].carriedErrands.map((err) => ({ hid, err })),
              );
              if (allCarried.length === 0) return null;
              return (
                <div className="gremlin-carried-strip" data-testid="gremlin-carried-strip">
                  <span className="gremlin-carried-label">Carried Errands:</span>
                  <div className="gremlin-carried-list">
                    {allCarried.map(({ hid, err }) => (
                      <span
                        key={err.id}
                        className="gremlin-carried-pill"
                        style={{ borderColor: ZONE_META[err.endZone!].color }}
                      >
                        <strong>{HELPER_DEFS[hid].name}</strong> · {err.title}{' '}
                        <span className="zone-pill" style={{ background: ZONE_META[err.endZone!].color }}>
                          → {ZONE_META[err.endZone!].shortName}
                        </span>
                      </span>
                    ))}
                  </div>
                </div>
              );
            })()}
          </div>
        </section>

        <aside className="gremlin-controls-panel">
          <div className="gremlin-turn-card">
            <h3 data-testid="gremlin-turn-heading">
              {state.phase === 'GREMLIN_TURN'
                ? `Gremlin’s Turn (${gremlinDef.name}) · ${state.gremlinPlaysRemaining} ${
                    state.gremlinPlaysRemaining === 1 ? 'play' : 'plays'
                  } left (of 3)`
                : state.phase === 'GREMLIN_CURTAIN'
                  ? `Gremlin’s Turn (${gremlinDef.name}) · Hand hidden`
                  : state.phase === 'TEAM_CURTAIN'
                    ? `Team Shabbat (${activeDef.name}) · Ready for Round ${state.round}`
                    : state.phase === 'TEAM_WIN'
                      ? 'Team Shabbat Wins!'
                      : state.phase === 'GREMLIN_WIN'
                        ? `The Balagan Gremlin (${gremlinDef.name}) Wins!`
                        : `Team Shabbat: ${activeDef.name} · ${state.actionsRemaining} ${
                            state.actionsRemaining === 1 ? 'Action' : 'Actions'
                          } left`}
            </h3>

            {isHumanTeamTurn && state.phase === 'TEAM_TURN' && (
              <div className="gremlin-action-list">
                <p className="panel-hint" data-testid="gremlin-turn-hint">
                  {state.actionsRemaining === 0
                    ? 'Take a free action or end your turn.'
                    : 'Click a highlighted room to move, or choose an action:'}
                </p>
                {teamActions.map((act) => (
                  <button
                    key={act.id}
                    type="button"
                    data-testid={`gremlin-action-${act.id}`}
                    className="btn btn-secondary btn-block gremlin-action-btn"
                    disabled={aiThinking}
                    onClick={() => onTeamAction(act.id)}
                  >
                    <span className="gremlin-action-title">
                      {act.label}
                      {act.bonusTag ? ` (${act.bonusTag})` : ''}
                    </span>
                    {act.detail && <span className="gremlin-action-detail">{act.detail}</span>}
                  </button>
                ))}
                <button
                  type="button"
                  className="btn btn-gold btn-block"
                  data-testid="gremlin-team-end-turn"
                  disabled={aiThinking}
                  onClick={onTeamEndTurn}
                >
                  End {activeDef.name}&apos;s Turn
                </button>
                {teamDisabledHints.length > 0 && (
                  <details className="disabled-hints-details" data-testid="gremlin-disabled-hints">
                    <summary>
                      Why can’t I do other actions here? ({teamDisabledHints.length})
                    </summary>
                    <ul className="disabled-hints-list">
                      {teamDisabledHints.map((hint, idx) => (
                        <li key={idx}>
                          <strong>{hint.label}:</strong> {hint.reason}
                        </li>
                      ))}
                    </ul>
                  </details>
                )}
              </div>
            )}

            {isHumanTeamTurn && state.phase === 'TEAM_SUBSTEP' && state.pendingSubstep && (
              <div className="gremlin-action-list">
                {state.pendingSubstep.kind === 'ICE_COFFEE_PICK' ? (
                  <>
                    <p className="panel-hint" data-testid="gremlin-ic-hint">
                      {state.pendingSubstep.selectedSlots.length >= 2
                        ? '2 Rooms Selected — click Clear Selected (2) below to clear both.'
                        : state.pendingSubstep.selectedSlots.length === 1
                          ? '1 Room Selected — pick a 2nd Cluttered room or click Clear Selected (1) below.'
                          : 'Select 1 or 2 Cluttered rooms on the board (0/2 selected).'}
                    </p>
                    <button
                      type="button"
                      data-testid="gremlin-ice-coffee-confirm"
                      className="btn btn-gold btn-block"
                      disabled={state.pendingSubstep.selectedSlots.length === 0}
                      onClick={() => onTeamSubstep({ type: 'CONFIRM_ICE_COFFEE' })}
                    >
                      Clear Selected ({state.pendingSubstep.selectedSlots.length})
                    </button>
                  </>
                ) : (
                  <>
                    <p className="panel-hint">Choose a Team Helper to summon into your room:</p>
                    {state.pendingSubstep.eligibleHelpers.map((hid) => (
                      <button
                        key={hid}
                        type="button"
                        className="btn btn-gold btn-block"
                        onClick={() => onTeamSubstep({ type: 'PICK_SNACK_HELPER', helperId: hid })}
                      >
                        Summon {HELPER_DEFS[hid].name}
                      </button>
                    ))}
                  </>
                )}
                <button
                  type="button"
                  className="btn btn-secondary btn-block"
                  onClick={() => onTeamSubstep({ type: 'CANCEL_SUBSTEP' })}
                >
                  Cancel
                </button>
              </div>
            )}

            {isHumanGremlinTurn && (
              <div className="gremlin-hand-box" data-testid="gremlin-hand-box">
                <p className="panel-hint">
                  1. Pick a Slow-Down card below. 2. Click any matching highlighted room on the
                  board. Your hand refills to 3 immediately after each play.
                </p>
                <div className="gremlin-hand-cards">
                  {state.gremlinHand.map((card, idx) => (
                    <button
                      key={`${card.id}-${idx}`}
                      type="button"
                      data-testid={`gremlin-hand-card-${idx}`}
                      className={`gremlin-hand-card ${safeSelectedCardIdx === idx ? 'selected' : ''}`}
                      onClick={() => {
                        setHoveredSlot(null);
                        setSelectedCardIdx((prev) => (prev === idx ? null : idx));
                      }}
                    >
                      <span className="gremlin-card-title">{card.title}</span>
                      <span className="gremlin-card-zone">
                        {card.kind === 'SINGLE_ZONE' && card.zone
                          ? ZONE_META[card.zone].shortName
                          : card.kind === 'DOUBLE_TROUBLE' && card.zones
                            ? `${ZONE_META[card.zones[0]].shortName} + ${ZONE_META[card.zones[1]].shortName} (double hit)`
                            : 'Time Flies (Clock + Kitchen)'}
                      </span>
                    </button>
                  ))}
                </div>
                {doubleZones && (
                  <div className="gremlin-double-preview" data-testid="gremlin-double-preview">
                    <strong>Double Trouble 2nd hit:</strong>{' '}
                    {activeAutoHitSlot !== null ? (
                      <>
                        Automatically hits{' '}
                        <strong>{state.rooms[activeAutoHitSlot].card.name}</strong>!
                      </>
                    ) : (
                      <>
                        Pick {ZONE_META[doubleZones[0]].shortName} → auto hits{' '}
                        <strong>
                          {autoZ1 !== null
                            ? state.rooms[autoZ1].card.name
                            : `all ${ZONE_META[doubleZones[1]].shortName} Blocked — no 2nd hit`}
                        </strong>
                        ; pick {ZONE_META[doubleZones[1]].shortName} → auto hits{' '}
                        <strong>
                          {autoZ0 !== null
                            ? state.rooms[autoZ0].card.name
                            : `all ${ZONE_META[doubleZones[0]].shortName} Blocked — no 2nd hit`}
                        </strong>
                        .
                      </>
                    )}
                  </div>
                )}
              </div>
            )}
          </div>

          {(() => {
            const isAiMode = state.controlMode !== 'PASS_AND_PLAY';
            const aiSideIsGremlin = state.controlMode === 'TEAM_VS_AI';
            let recapTitle = 'Recent Moves';
            let recapEntries: typeof state.log = [];

            if (aiSideIsGremlin) {
              // Gather all entries from the most recent Gremlin turn (all 3 plays + End-of-Round Clock flip)
              const gremEntries = state.log.filter(
                (e) =>
                  e.kind === 'EVENT' ||
                  (e.kind === 'ROUND' && !e.message.startsWith('Round ')) ||
                  (e.kind === 'END' && state.phase === 'GREMLIN_WIN'),
              );
              if (gremEntries.length > 0) {
                const lastRound = gremEntries[gremEntries.length - 1].round;
                recapEntries = gremEntries.filter((e) => e.round === lastRound);
                recapTitle = `What AI Gremlin (${gremlinDef.name}) did in Round ${lastRound}`;
              }
            } else if (state.controlMode === 'GREMLIN_VS_AI') {
              // Gather all AI Team moves & actions from the most recent Team round
              const teamEntries = state.log.filter(
                (e) =>
                  (e.kind === 'MOVE' ||
                    e.kind === 'ACTION' ||
                    (e.kind === 'END' && state.phase === 'TEAM_WIN')) &&
                  e.helperId !== state.gremlinHelperId &&
                  !e.message.includes('ended their turn'),
              );
              if (teamEntries.length > 0) {
                const lastRound = teamEntries[teamEntries.length - 1].round;
                recapEntries = teamEntries.filter((e) => e.round === lastRound);
                recapTitle = `What AI Team Shabbat did in Round ${lastRound}`;
              }
            } else {
              recapEntries = state.log.filter((e) => e.kind !== 'SETUP').slice(-5);
            }

            if (recapEntries.length === 0 && !isAiMode) return null;

            return (
              <div className="gremlin-recap-card" data-testid="gremlin-ai-recap">
                <h3>{recapTitle}</h3>
                {recapEntries.length === 0 ? (
                  <p className="panel-hint">No AI moves yet this game.</p>
                ) : (
                  <ul className="gremlin-recap-list">
                    {recapEntries.map((entry) => (
                      <li key={entry.id}>{entry.message}</li>
                    ))}
                  </ul>
                )}
              </div>
            );
          })()}

          <div className="gremlin-toolbox-card">
            <h3>Family Toolbox ({state.readyTools.length}/3 · Deck {state.toolDeck.length})</h3>
            {state.readyTools.length === 0 ? (
              <p className="panel-hint">Empty — finish a Team Chore to draw a Tool.</p>
            ) : (
              <ul className="gremlin-tool-list">
                {state.readyTools.map((t) => (
                  <li key={t.id}>
                    <strong>{t.title}</strong>
                    <span className="gremlin-tool-desc"> — {TOOL_SHORT_DESCS[t.kind]}</span>
                  </li>
                ))}
              </ul>
            )}
          </div>
        </aside>
      </div>
    </div>
  );
}
