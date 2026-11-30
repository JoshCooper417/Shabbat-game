import { assetUrl, SHARED_BACKS } from '../data/cards';
import { GameState } from '../engine/types';
import { InspectedCard } from './CardInspectModal';

interface ClockStripProps {
  state: GameState;
  onInspectCard: (card: InspectedCard) => void;
}

export function ClockStrip({ state, onInspectCard }: ClockStripProps) {
  const nextUnflippedIdx = state.clockRow.findIndex((c) => !c.flipped);
  const unflippedCount = state.clockRow.filter((c) => !c.flipped).length;
  const safeFlipsLeft = Math.max(0, unflippedCount - 1);
  const shieldCount = state.clockShields.length;

  const isFinalRound = safeFlipsLeft === 0;

  return (
    <section
      className={`clock-strip living-zone area-clock ${isFinalRound ? 'is-final-round' : ''}`}
      aria-label="Shabbat Clock"
      data-final-round={isFinalRound ? 'true' : 'false'}
    >
      <div className="clock-strip-head">
        <div className="clock-title-row">
          {isFinalRound && (
            <div className="shabbat-candles-pair" data-testid="shabbat-candles" aria-hidden="true">
              <span className="shabbat-candle">
                <span className="candle-flame" />
                <span className="candle-wax" />
              </span>
              <span className="shabbat-candle">
                <span className="candle-flame" />
                <span className="candle-wax" />
              </span>
            </div>
          )}
          <span className="clock-strip-title">Shabbat Clock</span>
        </div>
        <span className={`clock-strip-sub ${isFinalRound ? 'urgent' : ''}`}>
          {state.phase === 'LOST'
            ? 'Shabbat Begins! — Candles are lit'
            : state.phase === 'WON'
              ? 'Shabbat Shalom — Finished in time!'
              : isFinalRound
                ? shieldCount > 0
                  ? `FINAL ROUND (+${shieldCount} shielded by Cousin Aviel!)`
                  : 'FINAL ROUND — Next flip is Shabbat Begins!'
                : `${safeFlipsLeft} safe flip${safeFlipsLeft === 1 ? '' : 's'} left${
                    shieldCount > 0 ? ` (+${shieldCount} shielded)` : ''
                  }`}
        </span>
      </div>

      <div className="clock-cards-row">
        {state.clockRow.map((card, idx) => {
          const isNext = idx === nextUnflippedIdx;
          const shieldIdx =
            !card.flipped && nextUnflippedIdx >= 0 ? idx - nextUnflippedIdx : -1;
          const isShielded = shieldIdx >= 0 && shieldIdx < shieldCount;
          const shieldTool = isShielded ? state.clockShields[shieldIdx] : null;
          const img = card.flipped ? card.frontImage : SHARED_BACKS.clock;

          return (
            <button
              key={card.id}
              type="button"
              data-testid={`clock-card-${idx}`}
              data-flipped={card.flipped ? 'true' : 'false'}
              data-shielded={isShielded ? 'true' : 'false'}
              className={`clock-slot ${card.flipped ? 'flipped' : ''} ${
                isNext ? 'next-up' : ''
              } ${isShielded ? 'shielded' : ''}`}
              title={
                card.flipped
                  ? `${card.title} (Flipped)`
                  : isShielded
                    ? 'Shielded by Cousin Aviel Drops By!'
                    : idx === state.clockRow.length - 1
                      ? 'Rightmost Clock card: Shabbat Begins! (face-down)'
                      : `Clock card #${idx + 1} (face-down)`
              }
              onClick={() =>
                onInspectCard({
                  title: card.flipped ? card.title : `Shabbat Clock Card #${idx + 1}`,
                  subtitle: card.flipped
                    ? 'Already flipped'
                    : isShielded
                      ? 'Guarded by Cousin Aviel Drops By! (absorbs 1 Clock flip)'
                      : idx === state.clockRow.length - 1
                        ? 'Shabbat Begins! sits face-down at the far right'
                        : "Flips after Mekimi's turn (or Time Flies)",
                  frontImage: card.flipped ? card.frontImage : SHARED_BACKS.clock,
                })
              }
            >
              <img
                src={assetUrl(img)}
                alt={card.flipped ? card.title : 'Face-down Shabbat Clock card'}
                className="clock-card-img"
              />
              {shieldTool && (
                <img
                  src={assetUrl(shieldTool.frontImage)}
                  alt="Cousin Aviel Shield perched on Clock"
                  className="clock-shield-overlay"
                />
              )}
            </button>
          );
        })}
      </div>

      <div className="clock-strip-badges">
        <span
          className="clock-events-pill"
          data-testid="clock-events-count"
          title={`${state.eventDeck.length} cards left in Friday Events Deck · ${state.eventDiscard.length} in Event Discard (reshuffles when empty)`}
        >
          Events: <strong>{state.eventDeck.length}</strong>
        </span>

        {shieldCount > 0 && (
          <button
            type="button"
            className="clock-shield-badge"
            data-testid="clock-shield-badge"
            onClick={() =>
              onInspectCard({
                title: state.clockShields[0].title,
                subtitle: `${shieldCount} active shield${shieldCount > 1 ? 's' : ''} guarding upcoming Clock flips (boxed once triggered)`,
                frontImage: state.clockShields[0].frontImage,
                backImage: SHARED_BACKS.eventsAndTools,
              })
            }
          >
            <img
              src={assetUrl(state.clockShields[0].frontImage)}
              alt="Cousin Aviel Drops By! shield"
              className="clock-shield-thumb"
            />
            Shield: Cousin Aviel{shieldCount > 1 ? ` ×${shieldCount}` : ''}
          </button>
        )}
      </div>
    </section>
  );
}
