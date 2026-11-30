import { assetUrl, HELPER_DEFS, SEAT_ORDER, SHARED_BACKS, ZONE_META } from '../data/cards';
import { getActionEvaluation } from '../engine/actions';
import { GameState, HelperId } from '../engine/types';
import { SightlineTarget } from './BoardGrid';
import { InspectedCard } from './CardInspectModal';

interface FigureBarProps {
  state: GameState;
  onPlayAction: (actionId: string) => void;
  onPickSnackHelper: (helperId: HelperId) => void;
  onHoverSightline: (target: SightlineTarget | null) => void;
  onInspectCard: (card: InspectedCard) => void;
}

export function FigureBar({
  state,
  onPlayAction,
  onPickSnackHelper,
  onHoverSightline,
  onInspectCard,
}: FigureBarProps) {
  const sub = state.phase === 'SUBSTEP' ? state.pendingSubstep : null;
  const snackEligible = sub?.kind === 'SNACK_SUMMONS_PICK' ? sub.eligibleHelpers : [];
  const activeRoomName = state.rooms[state.helpers[state.activeHelperId].slotIndex].card.name;
  const { legal } = state.phase === 'TURN' ? getActionEvaluation(state) : { legal: [] };
  const deliverableErrandMap = new Map(
    legal.filter((a) => a.type === 'DELIVER_ERRAND' && a.choreId).map((a) => [a.choreId!, a]),
  );

  return (
    <section
      className="living-zone player-seats-tray area-helpers"
      aria-label="4 Family Helper Seats Around the Table"
    >
      <div className="living-zone-head">
        <div className="living-zone-title-wrap">
          <h2 className="living-zone-title">4 Cooper Helper Power Cards</h2>
          <span className="living-zone-hint">
            {snackEligible.length > 0
              ? `Tap a highlighted Helper to summon into ${activeRoomName}`
              : 'Clockwise: Abba → Nael → Mommy → Mekimi · Carried Errands tuck on top'}
          </span>
        </div>
      </div>

      <div className="living-helpers-grid">
        {SEAT_ORDER.map((id, idx) => {
          const def = HELPER_DEFS[id];
          const hs = state.helpers[id];
          const room = state.rooms[hs.slotIndex];
          const isActive =
            state.activeHelperId === id && state.phase !== 'WON' && state.phase !== 'LOST';
          const isSummonTarget = snackEligible.includes(id);
          const wentThisRound = idx + 1 < state.turnInRound;
          const isUpNext = !isActive && !wentThisRound && idx === state.turnInRound;

          return (
            <div
              key={id}
              data-testid={`helper-seat-${id}`}
              className={`living-helper-card ${isActive ? 'active' : ''} ${
                isSummonTarget ? 'summon-target' : ''
              }`}
              role={isSummonTarget ? 'button' : undefined}
              tabIndex={isSummonTarget ? 0 : undefined}
              onClick={isSummonTarget ? () => onPickSnackHelper(id) : undefined}
              onKeyDown={
                isSummonTarget
                  ? (e) => {
                      if (e.key === 'Enter' || e.key === ' ') {
                        e.preventDefault();
                        onPickSnackHelper(id);
                      }
                    }
                  : undefined
              }
              style={
                {
                  '--helper-color': def.accent,
                  '--helper-soft': def.softBg,
                } as React.CSSProperties
              }
            >
              {/* Physically tucked Carried Errands peeking right above the Helper Card! */}
              {hs.carriedErrands.length > 0 && (
                <div className="tucked-errands-row">
                  {hs.carriedErrands.map((errand) => {
                    const deliverAct =
                      id === state.activeHelperId ? deliverableErrandMap.get(errand.id) : undefined;
                    const endShort = ZONE_META[errand.endZone!].shortName;
                    const inspectObj: InspectedCard = {
                      title: `Carried Errand: ${errand.title}`,
                      subtitle: `Deliver to a Clear ${endShort} room`,
                      frontImage: errand.frontImage,
                      backImage: SHARED_BACKS.chores,
                    };
                    const sight: SightlineTarget = {
                      id: `err-${errand.id}`,
                      startZone: null,
                      endZone: errand.endZone!,
                      label: errand.title,
                      detail: `Deliver to a Clear ${endShort} room`,
                      inspectCard: inspectObj,
                    };

                    return (
                      <button
                        key={errand.id}
                        type="button"
                        data-testid={`carried-errand-${id}-${errand.id}`}
                        className={`tucked-errand-pill ${deliverAct ? 'deliverable' : ''}`}
                        onMouseEnter={() => onHoverSightline(sight)}
                        onMouseLeave={() => onHoverSightline(null)}
                        onClick={(e) => {
                          e.stopPropagation();
                          if (deliverAct) {
                            onPlayAction(deliverAct.id);
                          } else {
                            onInspectCard(inspectObj);
                          }
                        }}
                      >
                        <span className="tucked-errand-title">📦 {errand.title}</span>
                        <span
                          className="tucked-errand-dest"
                          data-testid={`carried-errand-dest-${id}-${errand.id}`}
                        >
                          → {endShort}
                          {deliverAct ? ' ▶' : ''}
                        </span>
                      </button>
                    );
                  })}
                </div>
              )}

              <div className="living-helper-body">
                <button
                  type="button"
                  className="living-helper-card-thumb"
                  title={`Inspect ${def.name}'s Helper Card`}
                  onClick={(e) => {
                    e.stopPropagation();
                    onInspectCard({
                      title: `${def.name} — Helper Power Card`,
                      subtitle: `2 Actions/Turn · ${def.powers.map((p) => p.name).join(' & ')}`,
                      frontImage: def.cardImage,
                      backImage: SHARED_BACKS.helpers,
                    });
                  }}
                >
                  <img src={assetUrl(def.cardImage)} alt={`${def.name} card`} />
                </button>

                <div className="living-helper-meta">
                  <div className="helper-seat-name-row">
                    <span className="helper-seat-name">
                      {idx + 1}. {def.name}
                    </span>
                    <span
                      className={`seat-status-tag ${
                        isActive
                          ? 'active'
                          : wentThisRound
                            ? 'resting'
                            : isUpNext
                              ? 'ready'
                              : 'later'
                      }`}
                    >
                      {isActive
                        ? `${state.actionsRemaining}★`
                        : wentThisRound
                          ? 'Done'
                          : isUpNext
                            ? 'Next'
                            : 'Later'}
                    </span>
                  </div>
                  <div className="living-helper-loc">
                    <strong>{room.card.name}</strong> ({ZONE_META[room.card.zone].shortName})
                  </div>
                  <div className="living-helper-power">
                    {def.powers.map((p) => p.name).join(' · ')}
                  </div>
                  {isSummonTarget && (
                    <button
                      type="button"
                      data-testid={`helper-summon-btn-${id}`}
                      className="btn btn-gold btn-sm helper-summon-btn"
                      onClick={(e) => {
                        e.stopPropagation();
                        onPickSnackHelper(id);
                      }}
                    >
                      ▶ Summon {def.name}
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
