import { useEffect, useRef, useState } from 'react';
import { assetUrl, HELPER_DEFS, ZONE_META } from '../data/cards';
import { getActionEvaluation } from '../engine/actions';
import {
  countBlockedRooms,
  getHelpersInSlot,
  isCleanHouseCleanupPhase,
} from '../engine/helpers';
import { GameState, HelperId, LegalMove, ZoneId } from '../engine/types';
import { InspectedCard } from './CardInspectModal';

export interface SightlineTarget {
  id: string;
  startZone: ZoneId | null;
  endZone: ZoneId | null;
  label: string;
  detail: string;
  inspectCard?: InspectedCard;
}

interface BoardGridProps {
  state: GameState;
  legalMoves: LegalMove[];
  activeSightline?: SightlineTarget | null;
  lockedSightline?: SightlineTarget | null;
  onClearSightline?: () => void;
  onClickMoveSlot: (slotIndex: number) => void;
  onClickBoardAction: (actionId: string) => void;
  onClickSubstepSlot: (slotIndex: number) => void;
  onPickSnackHelper: (helperId: HelperId) => void;
  onInspectCard: (card: InspectedCard) => void;
}

function getShortMoveLabel(move: LegalMove): string {
  return move.kind === 'TURBO_CRAWL' ? 'Turbo Crawl' : 'Walk (1)';
}

function getBoardPrompt(state: GameState): string {
  const activeName = HELPER_DEFS[state.activeHelperId].name;
  const activeRoomName = state.rooms[state.helpers[state.activeHelperId].slotIndex].card.name;
  const sub = state.pendingSubstep;

  if (state.phase === 'TURN') {
    if (isCleanHouseCleanupPhase(state)) {
      const blk = countBlockedRooms(state);
      return `Cleanup Phase: unblock ${blk} Red room${blk === 1 ? '' : 's'} to win!`;
    }
    if (state.actionsRemaining > 0) {
      const actionNum = 3 - state.actionsRemaining;
      return state.activeHelperId === 'MEKIMI'
        ? `Action ${actionNum}/2: Tap any room to Turbo Crawl`
        : `Action ${actionNum}/2: Tap a blue room to Walk`;
    }
    return `0 Actions left — take a FREE bonus or flip 1 Event`;
  }
  if (state.phase === 'SUBSTEP' && sub) {
    switch (sub.kind) {
      case 'ICE_COFFEE_PICK':
        return 'Tap 1 or 2 tilted Cluttered rooms to Clear';
      case 'SNACK_SUMMONS_PICK':
        return `Tap a glowing teammate to join ${activeRoomName}`;
    }
  }
  if (state.phase === 'EVENT_READY') {
    return 'Flip 1 Friday Event card';
  }
  if (state.phase === 'EVENT_RESOLVED') {
    return state.turnInRound === 4
      ? state.clockShields.length > 0
        ? `Review Event → Cousin Aviel shields Round ${state.round}!`
        : `Review Event → End Round ${state.round} & flip Clock`
      : `Review Event → pass turn after ${activeName}`;
  }
  if (state.phase === 'WON') return 'Shabbat Shalom — Clean House & all Missions done!';
  return 'Shabbat Begins!';
}

export function BoardGrid({
  state,
  legalMoves,
  activeSightline = null,
  lockedSightline = null,
  onClearSightline,
  onClickMoveSlot,
  onClickBoardAction,
  onClickSubstepSlot,
  onPickSnackHelper,
  onInspectCard,
}: BoardGridProps) {
  const [statesOpen, setStatesOpen] = useState(false);
  const statesRef = useRef<HTMLDivElement | null>(null);

  useEffect(() => {
    if (!statesOpen) return;
    const onKeyDown = (e: KeyboardEvent) => {
      if (e.key === 'Escape') {
        e.stopPropagation();
        setStatesOpen(false);
      }
    };
    const onPointerDown = (e: MouseEvent | TouchEvent) => {
      const target = e.target as Node | null;
      if (statesRef.current && target && !statesRef.current.contains(target)) {
        setStatesOpen(false);
      }
    };
    window.addEventListener('keydown', onKeyDown);
    document.addEventListener('mousedown', onPointerDown);
    document.addEventListener('touchstart', onPointerDown);
    return () => {
      window.removeEventListener('keydown', onKeyDown);
      document.removeEventListener('mousedown', onPointerDown);
      document.removeEventListener('touchstart', onPointerDown);
    };
  }, [statesOpen]);

  const moveBySlot = new Map(legalMoves.map((m) => [m.targetSlot, m]));
  const sub = state.pendingSubstep;
  const activeSlot = state.helpers[state.activeHelperId].slotIndex;
  const highlightedEventSlots = new Set(state.lastEvent?.highlightedSlots ?? []);

  // Direct on-board quick Tidy/Unblock action in active room during TURN phase
  const { legal: legalActions } =
    state.phase === 'TURN' && state.actionsRemaining > 0
      ? getActionEvaluation(state)
      : { legal: [] };
  const directRoomAction = legalActions.find(
    (a) => a.type === 'TIDY_BLOCKED' || a.type === 'TIDY_CLUTTERED',
  );

  const isIceCoffeePick = state.phase === 'SUBSTEP' && sub?.kind === 'ICE_COFFEE_PICK';
  const isSnackSummonsPick = state.phase === 'SUBSTEP' && sub?.kind === 'SNACK_SUMMONS_PICK';
  const activeHelperDef = HELPER_DEFS[state.activeHelperId];

  return (
    <section
      id="house-board-section"
      className="linen-playmat area-board"
      aria-label="The 3 by 3 House on the Shabbat Table"
    >
      <div className="playmat-header">
        <div className="playmat-title-group">
          <h2 className="playmat-title">The 3×3 House</h2>
          {state.phase !== 'WON' && state.phase !== 'LOST' && (
            <span
              className="playmat-turn-pill"
              style={{ backgroundColor: activeHelperDef.accent }}
            >
              {activeHelperDef.name} · {state.actionsRemaining}/2
            </span>
          )}
          <div className={`room-states-help ${statesOpen ? 'open' : ''}`} ref={statesRef}>
            <button
              type="button"
              className="room-states-trigger"
              data-testid="room-states-toggle"
              aria-expanded={statesOpen}
              aria-controls="room-states-popover"
              onClick={() => setStatesOpen((v) => !v)}
            >
              ? States
            </button>
            {statesOpen && (
              <div
                id="room-states-popover"
                className="room-states-popover"
                data-testid="room-states-popover"
                role="dialog"
                aria-label="Room states guide"
              >
                <div className="rs-popover-head">
                  <strong>Room States Guide</strong>
                  <button
                    type="button"
                    className="rs-close-btn"
                    data-testid="room-states-close"
                    aria-label="Close room states guide"
                    onClick={() => setStatesOpen(false)}
                  >
                    ✕
                  </button>
                </div>
                <div className="rs-row rs-clear">
                  <strong>Clear (Upright):</strong> Everything works! Team Chores, Errands, Handoffs, Tools.
                </div>
                <div className="rs-row rs-cluttered">
                  <strong>Cluttered (Tilted):</strong> Walk in/out, Tidy (1 Helper), Free Handoff, Tools.
                  <em> Team Chores need Nael; Errands need Mommy.</em>
                </div>
                <div className="rs-row rs-blocked">
                  <strong>Red Blocked:</strong> Walk in/out, Free Handoff, Tools. No Team Chores or Errands!
                  <em> Fix with 2+ Helpers together (or Abba alone). Clear all Red rooms (0) to win!</em>
                </div>
              </div>
            )}
          </div>
        </div>
        <span className="playmat-prompt">{getBoardPrompt(state)}</span>
      </div>

      {isCleanHouseCleanupPhase(state) && (
        <div className="cleanup-phase-banner" data-testid="cleanup-phase-banner" role="status">
          <strong>🧹 Cleanup Phase — All Missions Done!</strong>{' '}
          Unblock the remaining{' '}
          <strong>
            {countBlockedRooms(state)} Red Blocked room{countBlockedRooms(state) === 1 ? '' : 's'}
          </strong>{' '}
          (2+ Helpers together, or Abba alone) to win immediately!
        </div>
      )}

      {/* Readable 1-line Sightline Banner when a player taps a Mission or Carried Errand */}
      {lockedSightline && (
        <div className="sightline-banner" data-testid="sightline-banner">
          <div className="sightline-banner-text">
            <strong>✨ {lockedSightline.label}:</strong> {lockedSightline.detail}
          </div>
          <div className="sightline-banner-actions">
            {lockedSightline.inspectCard && (
              <button
                type="button"
                className="sightline-banner-btn"
                onClick={() => onInspectCard(lockedSightline.inspectCard!)}
              >
                🔍 Card
              </button>
            )}
            {onClearSightline && (
              <button
                type="button"
                data-testid="clear-sightline-btn"
                className="sightline-banner-btn close"
                onClick={onClearSightline}
              >
                ✕
              </button>
            )}
          </div>
        </div>
      )}

      <div className="house-grid">
        {state.rooms.map((room) => {
          const zone = ZONE_META[room.card.zone];
          const occupants = getHelpersInSlot(state, room.slotIndex);
          const move =
            state.phase === 'TURN' && state.actionsRemaining > 0
              ? moveBySlot.get(room.slotIndex)
              : undefined;

          const isIceCoffeeTarget =
            isIceCoffeePick && sub.eligibleSlots.includes(room.slotIndex);
          const isIceCoffeeSelected =
            isIceCoffeePick && sub.selectedSlots.includes(room.slotIndex);

          const eligibleSnackOccupants = isSnackSummonsPick
            ? occupants.filter((hid) => sub.eligibleHelpers.includes(hid))
            : [];
          const isSnackTarget = eligibleSnackOccupants.length > 0;

          const isEventHit = highlightedEventSlots.has(room.slotIndex);
          const isActiveRoom =
            room.slotIndex === activeSlot && state.phase !== 'WON' && state.phase !== 'LOST';

          // Sightline cross-highlighting (Tap or Hover Mission / Carried Errand!)
          let sightBadge = '';
          let isSightline = false;
          if (activeSightline) {
            if (activeSightline.startZone === room.card.zone && activeSightline.endZone) {
              isSightline = true;
              sightBadge = '1. Start';
            } else if (activeSightline.endZone === room.card.zone) {
              isSightline = true;
              sightBadge = '2. Deliver';
            } else if (activeSightline.startZone === room.card.zone && !activeSightline.endZone) {
              isSightline = true;
              sightBadge = '★ Zone';
            }
          }

          const isClickable = Boolean(move || isIceCoffeeTarget || isSnackTarget);
          const isUnreachableDuringPick =
            (isIceCoffeePick && !isIceCoffeeTarget) ||
            (isSnackSummonsPick && !isSnackTarget && !isActiveRoom);

          const handleTileClick = () => {
            if (move) {
              onClickMoveSlot(room.slotIndex);
            } else if (isIceCoffeeTarget) {
              onClickSubstepSlot(room.slotIndex);
            } else if (isSnackTarget) {
              if (eligibleSnackOccupants.length === 1) {
                onPickSnackHelper(eligibleSnackOccupants[0]);
              } else {
                const el = document.querySelector('.substep-box');
                if (el) el.scrollIntoView({ behavior: 'auto', block: 'center' });
              }
            }
          };

          const tileClasses = [
            'room-tile',
            room.state === 'CLUTTERED' ? 'cluttered' : '',
            room.state === 'BLOCKED' ? 'blocked' : '',
            isClickable ? 'clickable' : '',
            isUnreachableDuringPick ? 'dimmed-non-target' : '',
            isIceCoffeeSelected ? 'selected-substep' : '',
            isEventHit ? 'event-hit' : '',
            isSightline ? 'is-sightline' : '',
            !isClickable && isActiveRoom ? 'active-room' : '',
          ]
            .filter(Boolean)
            .join(' ');

          const crowdClass =
            occupants.length >= 4
              ? 'crowd crowd-4'
              : occupants.length === 3
                ? 'crowd crowd-3'
                : occupants.length === 2
                  ? 'duo'
                  : 'solo';

          return (
            <div key={room.card.id} className="room-slot-wrap">
              <div
                role={isClickable ? 'button' : undefined}
                tabIndex={isClickable ? 0 : undefined}
                data-testid={`room-slot-${room.slotIndex}`}
                data-room-state={room.state}
                data-room-zone={room.card.zone}
                data-clickable={isClickable ? 'true' : 'false'}
                data-sightline={isSightline ? 'true' : 'false'}
                className={tileClasses}
                style={{ '--sight-color': zone.color } as React.CSSProperties}
                onClick={handleTileClick}
                onKeyDown={(e) => {
                  if (isClickable && (e.key === 'Enter' || e.key === ' ')) {
                    e.preventDefault();
                    handleTileClick();
                  }
                }}
              >
                <div className="room-top-bar">
                  <span className="zone-pill" style={{ backgroundColor: zone.color }}>
                    {zone.shortName}
                  </span>
                  <div className="room-top-right">
                    <button
                      type="button"
                      className="room-inspect-btn"
                      data-testid={`room-inspect-${room.slotIndex}`}
                      title={`Inspect ${room.card.name} full card`}
                      onClick={(e) => {
                        e.stopPropagation();
                        onInspectCard({
                          title: room.card.subtitle
                            ? `${room.card.name} (${room.card.subtitle})`
                            : room.card.name,
                          subtitle: `${zone.name} · Currently ${room.state}`,
                          frontImage: room.card.frontImage,
                          backImage: room.card.blockedImage,
                          startOnBack: room.state === 'BLOCKED',
                        });
                      }}
                    >
                      🔍
                    </button>
                  </div>
                </div>

                {/* Room Surface Artwork + Status Pill + Standing 3D Figurines */}
                <div className="room-art-wrap">
                  <div className={room.state === 'BLOCKED' ? 'room-blocked-cover' : 'room-art-box'}>
                    <img
                      src={assetUrl(
                        room.state === 'BLOCKED' ? room.card.blockedImage : room.card.artImage,
                      )}
                      alt={
                        room.state === 'BLOCKED'
                          ? `${room.card.name} — Red Blocked`
                          : room.card.name
                      }
                      className="room-art-img"
                    />

                    {/* Top-left action/move/sightline badge */}
                    {sightBadge ? (
                      <span
                        className="room-move-banner sightline"
                        style={{ backgroundColor: zone.color }}
                      >
                        {sightBadge}
                      </span>
                    ) : isIceCoffeeTarget ? (
                      <span className="room-move-banner substep">
                        {isIceCoffeeSelected ? '✓ Selected' : 'Select'}
                      </span>
                    ) : isSnackTarget ? (
                      <span className="room-move-banner substep">
                        {eligibleSnackOccupants.length === 1
                          ? `Summon ${HELPER_DEFS[eligibleSnackOccupants[0]].name}`
                          : 'Click Helper'}
                      </span>
                    ) : isSnackSummonsPick && isActiveRoom ? (
                      <span className="room-move-banner destination">Destination</span>
                    ) : move ? (
                      <span className="room-move-banner">{getShortMoveLabel(move)}</span>
                    ) : null}

                    {/* Top-right room state / just-hit badge */}
                    <div className="room-art-right-badges">
                      {isEventHit && <span className="room-status-pill just-hit">⚡ Hit</span>}
                      {room.state === 'CLUTTERED' && (
                        <span className="room-status-pill cluttered">Cluttered</span>
                      )}
                      {room.state === 'BLOCKED' && (
                        <span className="room-status-pill blocked">Blocked</span>
                      )}
                    </div>
                  </div>

                  {occupants.length > 0 && (
                    <div
                      className={`figurines-stage ${crowdClass}`}
                      aria-label={`Helpers in ${room.card.name}: ${occupants.map((h) => HELPER_DEFS[h].name).join(', ')}`}
                    >
                      {occupants.map((hid, idx) => {
                        const def = HELPER_DEFS[hid];
                        const hState = state.helpers[hid];
                        const isActive =
                          hid === state.activeHelperId &&
                          state.phase !== 'WON' &&
                          state.phase !== 'LOST';
                        const isMekimi = hid === 'MEKIMI';
                        const isSummonableFigurine =
                          isSnackSummonsPick && sub.eligibleHelpers.includes(hid);
                        const errandTooltip =
                          hState.carriedErrands.length > 0
                            ? `Carrying: ${hState.carriedErrands
                                .map((e) => `${e.title} → ${ZONE_META[e.endZone!].shortName}`)
                                .join('; ')}`
                            : undefined;

                        return (
                          <div
                            key={hid}
                            data-idx={idx}
                            data-testid={`board-figurine-${hid}`}
                            data-slot={room.slotIndex}
                            role={isSummonableFigurine ? 'button' : undefined}
                            tabIndex={isSummonableFigurine ? 0 : undefined}
                            className={`figurine-piece ${isActive ? 'is-active' : ''} ${
                              isMekimi ? 'is-mekimi' : ''
                            } ${isSummonableFigurine ? 'summon-target' : ''}`}
                            style={{ '--helper-color': def.accent } as React.CSSProperties}
                            title={
                              isSummonableFigurine
                                ? `Click to summon ${def.name}`
                                : errandTooltip
                            }
                            onClick={
                              isSummonableFigurine
                                ? (e) => {
                                    e.stopPropagation();
                                    onPickSnackHelper(hid);
                                  }
                                : undefined
                            }
                            onKeyDown={
                              isSummonableFigurine
                                ? (e) => {
                                    if (e.key === 'Enter' || e.key === ' ') {
                                      e.preventDefault();
                                      e.stopPropagation();
                                      onPickSnackHelper(hid);
                                    }
                                  }
                                : undefined
                            }
                          >
                            <div className="figurine-token-socket" />
                            <div className="figurine-sprite-wrap">
                              <img
                                src={assetUrl(def.figurineImage)}
                                alt={`${def.name} 3D figurine`}
                                className="figurine-sprite"
                              />
                            </div>
                            <div className="figurine-plate">
                              <span>{def.name}</span>
                              {hState.carriedErrands.length > 0 && (
                                <span className="figurine-errand-pip" title={errandTooltip}>
                                  📦{hState.carriedErrands.length}
                                </span>
                              )}
                            </div>
                          </div>
                        );
                      })}
                    </div>
                  )}
                </div>

                <div className="room-footer">
                  <div className="room-name-block">
                    <span className="room-name">{room.card.name}</span>
                    {room.card.subtitle && (
                      <span className="room-subtitle">{room.card.subtitle}</span>
                    )}
                  </div>

                  {isActiveRoom && directRoomAction && (
                    <button
                      type="button"
                      className="room-quick-act-btn"
                      data-testid={`room-quick-tidy-${room.slotIndex}`}
                      onClick={(e) => {
                        e.stopPropagation();
                        onClickBoardAction(directRoomAction.id);
                      }}
                    >
                      {directRoomAction.type === 'TIDY_BLOCKED' ? 'Unblock Room' : '✨ Tidy Room'}
                    </button>
                  )}
                </div>
              </div>
            </div>
          );
        })}
      </div>
    </section>
  );
}
