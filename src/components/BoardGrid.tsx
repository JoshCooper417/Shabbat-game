import { assetUrl, HELPER_DEFS, ZONE_META } from '../data/cards';
import { getActionEvaluation } from '../engine/actions';
import { getHelpersInSlot } from '../engine/helpers';
import { GameState, HelperId, LegalMove } from '../engine/types';
import { InspectedCard } from './CardInspectModal';

interface BoardGridProps {
  state: GameState;
  legalMoves: LegalMove[];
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
    if (state.actionsRemaining > 0) {
      const actionNum = 3 - state.actionsRemaining;
      return state.activeHelperId === 'MEKIMI'
        ? `Action ${actionNum}/2: Click any room to Turbo Crawl, or pick an action`
        : `Action ${actionNum}/2: Click a blue room to Walk, or pick an action`;
    }
    return `0 Actions left — take a FREE bonus action or flip 1 Event`;
  }
  if (state.phase === 'SUBSTEP' && sub) {
    switch (sub.kind) {
      case 'ICE_COFFEE_PICK':
        return 'Select 1 or 2 tilted Cluttered rooms to Clear';
      case 'SNACK_SUMMONS_PICK':
        return `Click a teammate on the board to summon into ${activeRoomName}`;
    }
  }
  if (state.phase === 'EVENT_READY') {
    return 'Click the Friday Events Deck to flip 1 card';
  }
  if (state.phase === 'EVENT_RESOLVED') {
    return state.turnInRound === 4
      ? state.clockShields.length > 0
        ? `Review the Event, then end Round ${state.round} (Cousin Aviel shields the Clock!)`
        : `Review the Event, then end Round ${state.round} & flip the Clock`
      : `Review the Event, then pass the turn after ${activeName}`;
  }
  if (state.phase === 'WON') return 'Shabbat Shalom — all Missions complete!';
  return 'Shabbat Begins!';
}

export function BoardGrid({
  state,
  legalMoves,
  onClickMoveSlot,
  onClickBoardAction,
  onClickSubstepSlot,
  onPickSnackHelper,
  onInspectCard,
}: BoardGridProps) {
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

  return (
    <section className="linen-playmat area-board" aria-label="The 3 by 3 House on the Shabbat Table">
      <div className="playmat-header">
        <div className="playmat-title-group">
          <h2 className="playmat-title">The 3×3 House</h2>
          <span className="playmat-legend">
            Upright = Clear · Tilted = Cluttered · Red = Blocked
          </span>
          <details className="room-states-help">
            <summary>? Room States</summary>
            <div className="room-states-popover">
              <div className="rs-row rs-clear">
                <strong>Clear (Upright):</strong> Everything works! Team Chores, Errands, Handoffs, Tools.
              </div>
              <div className="rs-row rs-cluttered">
                <strong>Cluttered (Tilted):</strong> Walk in/out, Tidy (1 Helper), Free Handoff, Tools.
                <em> Team Chores need Nael; Errands need Mommy.</em>
              </div>
              <div className="rs-row rs-blocked">
                <strong>Red Blocked:</strong> Walk in/out, Free Handoff, Tools. No Team Chores or Errands!
                <em> Fix with 2+ Helpers together (or Abba alone).</em>
              </div>
            </div>
          </details>
        </div>
        <span className="playmat-prompt">{getBoardPrompt(state)}</span>
      </div>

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
                if (el) el.scrollIntoView({ behavior: 'smooth', block: 'center' });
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
                className={tileClasses}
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

                    {/* Top-left action/move badge */}
                    {move && (
                      <span className="room-move-banner">{getShortMoveLabel(move)}</span>
                    )}
                    {isIceCoffeeTarget && (
                      <span className="room-move-banner substep">
                        {isIceCoffeeSelected ? '✓ Selected' : 'Select'}
                      </span>
                    )}
                    {isSnackTarget && (
                      <span className="room-move-banner substep">
                        {eligibleSnackOccupants.length === 1
                          ? `Summon ${HELPER_DEFS[eligibleSnackOccupants[0]].name}`
                          : 'Click Helper'}
                      </span>
                    )}
                    {isSnackSummonsPick && isActiveRoom && (
                      <span className="room-move-banner destination">Destination</span>
                    )}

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
