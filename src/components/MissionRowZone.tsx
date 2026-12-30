import { assetUrl, DIFFICULTY_CONFIGS, SHARED_BACKS, ZONE_META } from '../data/cards';
import { getActionEvaluation } from '../engine/actions';
import { countBlockedRooms, isCleanHouseCleanupPhase } from '../engine/helpers';
import { ActionCandidate, ChoreCardDef, GameState } from '../engine/types';
import { SightlineTarget } from './BoardGrid';
import { InspectedCard } from './CardInspectModal';

interface MissionRowZoneProps {
  state: GameState;
  lockedSightline: SightlineTarget | null;
  onPlayAction: (actionId: string) => void;
  onToggleSightline: (target: SightlineTarget | null) => void;
  onHoverSightline: (target: SightlineTarget | null) => void;
  onInspectCard: (card: InspectedCard) => void;
}

function buildMissionSightline(chore: ChoreCardDef): SightlineTarget {
  const startName = ZONE_META[chore.zone].shortName;
  const endName = chore.endZone ? ZONE_META[chore.endZone].shortName : null;
  const inspectCard: InspectedCard = {
    title: chore.title,
    subtitle: endName ? `Errand · ${startName} → ${endName}` : `Team Chore · ${startName}`,
    frontImage: chore.frontImage,
    backImage: SHARED_BACKS.chores,
  };
  return {
    id: chore.id,
    startZone: chore.zone,
    endZone: chore.endZone ?? null,
    label: chore.title,
    detail: endName
      ? `Pick up in ${startName} → Deliver to ${endName}`
      : `2+ Helpers in a Clear ${startName} room`,
    inspectCard,
  };
}

export function MissionRowZone({
  state,
  lockedSightline,
  onPlayAction,
  onToggleSightline,
  onHoverSightline,
  onInspectCard,
}: MissionRowZoneProps) {
  const cfg = DIFFICULTY_CONFIGS[state.difficulty];
  const totalMissions = state.totalMissionsTarget ?? cfg.totalChores;
  const blockedCount = countBlockedRooms(state);
  const inCleanupPhase = isCleanHouseCleanupPhase(state);
  const { legal } = state.phase === 'TURN' ? getActionEvaluation(state) : { legal: [] };

  const choreActionMap = new Map<string, ActionCandidate>();
  for (const act of legal) {
    if (!act.choreId) continue;
    if (act.type === 'TEAM_CHORE' || act.type === 'PICK_UP_ERRAND') {
      choreActionMap.set(act.choreId, act);
    }
  }

  return (
    <section
      className="living-zone area-missions"
      aria-label="Mission Row on the Shabbat Table"
    >
      <div className="living-zone-head">
        <div className="living-zone-title-wrap">
          <h2 className="living-zone-title">Mission Row ({state.choreRow.length}/4)</h2>
          <span className="living-zone-hint desktop-only">Hover = Highlight Zone</span>
          <span className="living-zone-hint mobile-only">Tap = Highlight Zone</span>
        </div>
        <div className="living-zone-pills">
          <span className="living-pill done">
            ✓ {state.doneChores.length}/{totalMissions}
          </span>
          <span className="living-pill deck">Deck: {state.choreDeck.length}</span>
        </div>
      </div>

      {state.choreRow.length === 0 ? (
        <div className="living-empty-msg">
          {state.phase === 'WON'
            ? 'Shabbat Shalom — Clean House & all Missions complete!'
            : state.phase === 'LOST'
              ? blockedCount > 0
                ? `Shabbat Begins! — ${blockedCount} Red Blocked room${blockedCount === 1 ? '' : 's'} remained.`
                : 'Shabbat Begins! — Time ran out before all carried Errands were delivered.'
              : inCleanupPhase
                ? `All Missions done! Unblock the remaining ${blockedCount} Red Blocked room${blockedCount === 1 ? '' : 's'} to win!`
                : 'Mission Row empty — deliver remaining carried Errands (and keep 0 Red rooms) to win!'}
        </div>
      ) : (
        <div className="living-mission-grid">
          {state.choreRow.map((chore) => {
            const playableAction = choreActionMap.get(chore.id);
            const sight = buildMissionSightline(chore);
            const isSightLocked = lockedSightline?.id === chore.id;

            return (
              <div
                key={chore.id}
                data-testid={`mission-card-${chore.id}`}
                className={`living-phys-card ${playableAction ? 'is-playable' : ''} ${
                  isSightLocked ? 'is-sight-locked' : ''
                }`}
                onMouseEnter={() => onHoverSightline(sight)}
                onMouseLeave={() => onHoverSightline(null)}
              >
                <button
                  type="button"
                  data-testid={`mission-chip-${chore.id}`}
                  data-playable={playableAction ? 'true' : 'false'}
                  className="living-card-face-btn"
                  title={
                    playableAction
                      ? `Play: ${playableAction.label}`
                      : `${chore.title} — tap to highlight matching rooms on the 3×3 House`
                  }
                  onClick={() => {
                    if (playableAction) {
                      onToggleSightline(null);
                      onPlayAction(playableAction.id);
                    } else if (isSightLocked) {
                      onToggleSightline(null);
                    } else {
                      onToggleSightline(sight);
                    }
                  }}
                >
                  <img src={assetUrl(chore.frontImage)} alt={chore.title} />
                  {playableAction && (
                    <span
                      className={`living-card-cta ${playableAction.isFree ? 'gold' : ''}`}
                      data-testid={`mission-play-${chore.id}`}
                    >
                      {playableAction.type === 'PICK_UP_ERRAND'
                        ? playableAction.isFree
                          ? '✨ Free'
                          : '▶ Pick'
                        : '▶ Finish'}
                    </span>
                  )}
                </button>

                <button
                  type="button"
                  data-testid={`mission-inspect-${chore.id}`}
                  className="living-card-zoom-btn"
                  title={`Zoom ${chore.title}`}
                  aria-label={`Inspect ${chore.title} full card`}
                  onClick={(e) => {
                    e.stopPropagation();
                    if (sight.inspectCard) onInspectCard(sight.inspectCard);
                  }}
                >
                  🔍
                </button>
              </div>
            );
          })}
        </div>
      )}

      {/* Desktop physical stacked Mission Deck + Done Pile */}
      <div className="living-deck-footer desktop-only">
        <div
          className="living-deck-mini-row"
          title={`${state.choreDeck.length} face-down Missions in Mission Deck (auto-refills Mission Row to 4)`}
        >
          <div className={`living-deck-stack ${state.choreDeck.length > 0 ? 'stack-thick' : 'stack-empty'}`}>
            <img src={assetUrl(SHARED_BACKS.chores)} alt="Mission Deck" />
            <span className="living-deck-badge">{state.choreDeck.length}</span>
          </div>
          <div className="living-deck-caption">
            <strong>Mission Deck</strong>
            <span>Auto-refills to 4</span>
          </div>
        </div>
        <div className="living-done-box">
          <strong>✓ {state.doneChores.length}</strong>
          <span>Done</span>
        </div>
      </div>
    </section>
  );
}
