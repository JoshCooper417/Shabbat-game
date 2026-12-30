import { assetUrl, COVER_IMAGE, DIFFICULTY_CONFIGS } from '../data/cards';
import { countBlockedRooms } from '../engine/helpers';
import { GameState } from '../engine/types';

interface EndGameModalProps {
  state: GameState;
  onPlayAgain: () => void;
  onBackToMenu: () => void;
}

export function EndGameModal({ state, onPlayAgain, onBackToMenu }: EndGameModalProps) {
  if (state.phase !== 'WON' && state.phase !== 'LOST') return null;

  const won = state.phase === 'WON';
  const cfg = DIFFICULTY_CONFIGS[state.difficulty];
  const totalMissions = state.totalMissionsTarget ?? cfg.totalChores;
  const blockedCount = countBlockedRooms(state);
  const img = won ? COVER_IMAGE : 'assets/cards/clock_72_shabbat_begins_QTY1.webp';

  return (
    <div
      className="modal-backdrop"
      data-testid="endgame-modal"
      data-outcome={won ? 'WON' : 'LOST'}
      role="dialog"
      aria-modal="true"
      aria-label={won ? 'Shabbat Shalom! You Won!' : 'Shabbat Begins!'}
    >
      <div className="modal-card narrow">
        <div className="modal-header">
          <h2 className="modal-title" data-testid="endgame-title">
            {won ? 'Shabbat Shalom — You Did It!' : 'Shabbat Begins!'}
          </h2>
        </div>
        <div className="modal-body">
          <div className="end-game-hero">
            <img
              src={assetUrl(img)}
              alt={won ? 'Cooper Family Shabbat victory' : 'Shabbat Begins! card'}
              className="end-game-art"
            />
            <p className="start-lead" data-testid="endgame-lead">
              {won
                ? `Amazing teamwork! Abba, Nael, Mommy, and Mekimi finished all ${totalMissions} Missions with a Clean House (0 Red Blocked rooms) before sunset on ${cfg.name} difficulty!`
                : state.lossReason ??
                  'Candles are lit before the house was ready — reshuffle and give Friday afternoon another run!'}
            </p>

            <div className="end-stats-grid four-col">
              <div className="end-stat-box">
                <span className="end-stat-val">
                  {state.doneChores.length}/{totalMissions}
                </span>
                <span className="end-stat-lbl">Missions Done</span>
              </div>
              <div className="end-stat-box">
                <span className="end-stat-val" data-testid="endgame-blocked-stat">
                  {blockedCount}
                </span>
                <span className="end-stat-lbl">Red Blocked</span>
              </div>
              <div className="end-stat-box">
                <span className="end-stat-val">Round {state.round}</span>
                <span className="end-stat-lbl">{cfg.name}</span>
              </div>
              <div className="end-stat-box">
                <span className="end-stat-val">{state.totalTurns}</span>
                <span className="end-stat-lbl">Total Turns</span>
              </div>
            </div>

            <div className="start-cta-row">
              <button type="button" className="btn btn-gold" data-testid="play-again-btn" onClick={onPlayAgain}>
                Play Again ({cfg.name})
              </button>
              <button type="button" className="btn btn-secondary" data-testid="endgame-menu-btn" onClick={onBackToMenu}>
                Change Mode / Menu
              </button>
            </div>
          </div>
        </div>
      </div>
    </div>
  );
}
