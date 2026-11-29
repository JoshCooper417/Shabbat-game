import { assetUrl, SHARED_BACKS } from '../data/cards';
import { getActionEvaluation } from '../engine/actions';
import { ActionCandidate, GameState, ToolKind } from '../engine/types';
import { InspectedCard } from './CardInspectModal';

interface ToolboxEventsZoneProps {
  state: GameState;
  onPlayAction: (actionId: string) => void;
  onCancelSubstep: () => void;
  onFlipEvent: () => void;
  onInspectCard: (card: InspectedCard) => void;
}

export function ToolboxEventsZone({
  state,
  onPlayAction,
  onCancelSubstep,
  onFlipEvent,
  onInspectCard,
}: ToolboxEventsZoneProps) {
  const { legal } = state.phase === 'TURN' ? getActionEvaluation(state) : { legal: [] };

  const toolKindActionMap = new Map<ToolKind, ActionCandidate>();
  for (const act of legal) {
    if (!act.toolId) continue;
    const found = state.readyTools.find((t) => t.id === act.toolId);
    if (found && !toolKindActionMap.has(found.kind)) {
      toolKindActionMap.set(found.kind, act);
    }
  }

  const topDiscard =
    state.eventDiscard.length > 0 ? state.eventDiscard[state.eventDiscard.length - 1] : null;
  const eventReady = state.phase === 'EVENT_READY';

  return (
    <section
      className="living-zone area-toolbox"
      aria-label="Friday Events Deck and Family Toolbox"
    >
      <div className="living-zone-head">
        <div className="living-zone-title-wrap">
          <h2 className="living-zone-title">
            Events &amp; Toolbox ({state.readyTools.length} Ready)
          </h2>
        </div>
        <div className="living-zone-pills">
          <span className="living-pill">Deck: {state.eventDeck.length}</span>
          <span className="living-pill">Discard: {state.eventDiscard.length}</span>
        </div>
      </div>

      {/* Physical Events Deck + Event Discard + Family Toolbox Cards */}
      <div className="living-toolbox-layout">
        {/* Stacked Friday Events Deck + Discard */}
        <div className="living-events-pair">
          <button
            type="button"
            className={`living-deck-stack stack-thick ${eventReady ? 'ready-pulse clickable-deck' : ''}`}
            disabled={!eventReady}
            title={
              eventReady
                ? 'Click to flip 1 Friday Event card!'
                : `${state.eventDeck.length} cards left in Friday Events Deck`
            }
            onClick={() => {
              if (eventReady) onFlipEvent();
            }}
          >
            <img src={assetUrl(SHARED_BACKS.eventsAndTools)} alt="Friday Events Deck" />
            <span className="living-deck-badge">{state.eventDeck.length}</span>
            {eventReady && <span className="living-card-cta gold">Flip!</span>}
          </button>

          <button
            type="button"
            className={`living-deck-stack ${topDiscard ? 'stack-med' : 'stack-empty'}`}
            title={
              topDiscard
                ? `Event Discard top: ${topDiscard.card.title} (${state.eventDiscard.length} cards — reshuffles when deck empties)`
                : 'Event Discard Pile (empty)'
            }
            onClick={() => {
              if (!topDiscard) return;
              onInspectCard({
                title: `Event Discard: ${topDiscard.card.title}`,
                subtitle: `${state.eventDiscard.length} card${state.eventDiscard.length === 1 ? '' : 's'} in Event Discard (reshuffles when Event Deck empties)`,
                frontImage: topDiscard.card.frontImage,
                backImage: SHARED_BACKS.eventsAndTools,
              });
            }}
          >
            <img
              src={assetUrl(topDiscard ? topDiscard.card.frontImage : SHARED_BACKS.eventsAndTools)}
              alt={topDiscard ? `Event Discard: ${topDiscard.card.title}` : 'Empty Event Discard'}
              className={topDiscard ? '' : 'empty-pile-img'}
            />
            <span className="living-deck-badge muted">{state.eventDiscard.length}</span>
          </button>
        </div>

        {/* Family Toolbox physical cards */}
        {state.readyTools.length === 0 ? (
          <div className="living-empty-msg">
            Toolbox empty — flip Tools from the Friday Events Deck!
          </div>
        ) : (
          <div className="living-tools-grid">
            {state.readyTools.map((tool) => {
              const playableAction = toolKindActionMap.get(tool.kind);
              const isActiveSubstepTool =
                state.phase === 'SUBSTEP' && state.pendingSubstep?.toolId === tool.id;
              const inspectObj: InspectedCard = {
                title: tool.title,
                subtitle: tool.badge,
                frontImage: tool.frontImage,
                backImage: SHARED_BACKS.eventsAndTools,
              };

              return (
                <div
                  key={tool.id}
                  data-testid={`tool-card-${tool.kind}`}
                  data-tool-id={tool.id}
                  className={`living-phys-card ${playableAction ? 'is-playable' : ''} ${
                    isActiveSubstepTool ? 'is-active-tool' : ''
                  }`}
                >
                  <button
                    type="button"
                    className="living-card-face-btn"
                    title={
                      isActiveSubstepTool
                        ? 'Currently active — pick a target above or click Cancel'
                        : playableAction
                          ? `Use ${tool.title}`
                          : `${tool.title} — click to inspect`
                    }
                    onClick={() => {
                      if (isActiveSubstepTool) {
                        const box = document.querySelector('.substep-box');
                        if (box) box.scrollIntoView({ behavior: 'auto', block: 'center' });
                      } else if (playableAction) {
                        onPlayAction(playableAction.id);
                      } else {
                        onInspectCard(inspectObj);
                      }
                    }}
                  >
                    <img src={assetUrl(tool.frontImage)} alt={tool.title} />
                    {isActiveSubstepTool ? (
                      <span
                        className="living-card-cta gold"
                        data-testid={`tool-cancel-${tool.kind}`}
                        role="button"
                        onClick={(e) => {
                          e.stopPropagation();
                          onCancelSubstep();
                        }}
                      >
                        ✕ Cancel
                      </span>
                    ) : playableAction ? (
                      <span
                        className="living-card-cta"
                        data-testid={`tool-use-${tool.kind}`}
                      >
                        ▶ Use
                      </span>
                    ) : null}
                  </button>

                  <button
                    type="button"
                    className="living-card-zoom-btn"
                    title={`Inspect ${tool.title}`}
                    aria-label={`Inspect ${tool.title} full card`}
                    onClick={(e) => {
                      e.stopPropagation();
                      onInspectCard(inspectObj);
                    }}
                  >
                    🔍
                  </button>
                </div>
              );
            })}
          </div>
        )}
      </div>
    </section>
  );
}
