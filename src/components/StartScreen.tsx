import { AiStrengthPreset } from '../ai/aiClient';
import {
  assetUrl,
  COVER_IMAGE,
  DIFFICULTY_CONFIGS,
  HELPER_DEFS,
  SEAT_ORDER,
  SHARED_BACKS,
} from '../data/cards';
import { GremlinControlMode } from '../engine/gremlin';
import { DifficultyId, HelperId } from '../engine/types';
import { InspectedCard } from './CardInspectModal';

export type GameModeId = 'COOP' | 'GREMLIN';

interface StartScreenProps {
  mode: GameModeId;
  difficulty: DifficultyId;
  customMissions: number | null;
  coachEnabled: boolean;
  aiStrength: AiStrengthPreset;
  gremlinControlMode: GremlinControlMode;
  gremlinMissions: number;
  gremlinHelperChoice: HelperId | 'RANDOM';
  onSelectMode: (m: GameModeId) => void;
  onSelectDifficulty: (d: DifficultyId) => void;
  onChangeCustomMissions: (n: number | null) => void;
  onToggleCoach: (enabled: boolean) => void;
  onSelectAiStrength: (s: AiStrengthPreset) => void;
  onSelectGremlinControlMode: (m: GremlinControlMode) => void;
  onSelectGremlinMissions: (n: number) => void;
  onSelectGremlinHelper: (h: HelperId | 'RANDOM') => void;
  onStartGame: () => void;
  onStartGremlinGame: () => void;
  onOpenBooklet: (page?: number, section?: 'coop' | 'gremlin') => void;
  onOpenGallery: () => void;
  onInspectCard: (card: InspectedCard) => void;
}

const DIFF_ORDER: DifficultyId[] = ['BEGINNER', 'STANDARD', 'HARD'];
const GREMLIN_MISSION_DIALS = [8, 9, 10, 11];
const AI_STRENGTHS: { id: AiStrengthPreset; label: string }[] = [
  { id: 'FAST', label: 'Fast' },
  { id: 'BALANCED', label: 'Balanced' },
  { id: 'STRONG', label: 'Strong' },
];

export function StartScreen({
  mode,
  difficulty,
  customMissions,
  coachEnabled,
  aiStrength,
  gremlinControlMode,
  gremlinMissions,
  gremlinHelperChoice,
  onSelectMode,
  onSelectDifficulty,
  onChangeCustomMissions,
  onToggleCoach,
  onSelectAiStrength,
  onSelectGremlinControlMode,
  onSelectGremlinMissions,
  onSelectGremlinHelper,
  onStartGame,
  onStartGremlinGame,
  onOpenBooklet,
  onOpenGallery,
  onInspectCard,
}: StartScreenProps) {
  const activeCfg = DIFFICULTY_CONFIGS[difficulty];
  const effectiveMissions = customMissions ?? activeCfg.totalChores;

  return (
    <main className="start-screen">
      <section className="start-hero">
        <div className="start-cover-frame">
          <div className="start-cover-img-wrap">
            <img
              src={assetUrl(COVER_IMAGE)}
              alt="The Cooper Family preparing for Shabbat"
              className="start-cover-img"
            />
          </div>
          <div className="start-cover-caption">1 to 4 Players · Ages 6+ · 15 to 20 Min</div>
        </div>

        <div className="start-config">
          <span className="start-kicker">Cooper Family Edition</span>
          <h1 className="start-heading">Preparing for Shabbat</h1>
          <p className="start-lead">
            <strong>Work together as Abba, Nael, Mommy, and Mekimi</strong> to finish every{' '}
            <strong>Mission</strong> with <strong>0 Red Blocked rooms</strong> before{' '}
            <strong>Shabbat Begins!</strong> flips on the Clock, or play the 1-versus-3{' '}
            <strong>Friday Balagan Gremlin</strong> bonus mode.
          </p>

          <div className="mode-tabs" role="tablist" aria-label="Game Mode">
            <button
              type="button"
              role="tab"
              aria-selected={mode === 'COOP'}
              data-testid="mode-COOP"
              className={`mode-tab-btn ${mode === 'COOP' ? 'selected' : ''}`}
              onClick={() => onSelectMode('COOP')}
            >
              Regular Cooperative (Clean House)
            </button>
            <button
              type="button"
              role="tab"
              aria-selected={mode === 'GREMLIN'}
              data-testid="mode-GREMLIN"
              className={`mode-tab-btn ${mode === 'GREMLIN' ? 'selected' : ''}`}
              onClick={() => onSelectMode('GREMLIN')}
            >
              The Friday Balagan Gremlin! (1v3)
            </button>
          </div>

          {mode === 'COOP' ? (
            <>
              <div className="newcomer-strip" aria-label="How to play in 15 seconds">
                <div className="newcomer-item">
                  <span className="newcomer-num">Goal</span>
                  <span>Finish all Missions AND have 0 Red Blocked rooms before sunset.</span>
                </div>
                <div className="newcomer-item">
                  <span className="newcomer-num">Events</span>
                  <span>
                    Always flip 1 Event card at the end of every player&apos;s turn (steady pace
                    from start to finish).
                  </span>
                </div>
                <div className="newcomer-item">
                  <span className="newcomer-num">AI</span>
                  <span>Optional neural-network AI Coach runs locally in your browser.</span>
                </div>
              </div>

              <div className="diff-grid" role="radiogroup" aria-label="Choose Difficulty">
                {DIFF_ORDER.map((id) => {
                  const cfg = DIFFICULTY_CONFIGS[id];
                  return (
                    <button
                      key={id}
                      type="button"
                      role="radio"
                      aria-checked={difficulty === id}
                      data-testid={`diff-${id}`}
                      className={`diff-card ${difficulty === id ? 'selected' : ''}`}
                      onClick={() => {
                        onSelectDifficulty(id);
                        onChangeCustomMissions(null);
                      }}
                    >
                      <span className="diff-name">{cfg.name}</span>
                      <span className="diff-tagline">{cfg.tagline}</span>
                      <span className="diff-meta">
                        {cfg.totalChores} Missions (4 face-up + {cfg.choreDeckStart} deck)
                        <br />
                        {cfg.clockLength} Clock · {cfg.startingClutterSlots.length} Clutter · 0 Red to win
                      </span>
                    </button>
                  );
                })}
              </div>

              <div className="start-options-row">
                <div className="stepper-inline" aria-label="Custom Mission Count">
                  <span className="stepper-label">Missions:</span>
                  <button
                    type="button"
                    className="btn btn-secondary btn-xs"
                    data-testid="coop-missions-dec"
                    disabled={effectiveMissions <= 10}
                    onClick={() => onChangeCustomMissions(Math.max(10, effectiveMissions - 1))}
                  >
                    −
                  </button>
                  <strong data-testid="coop-missions-value">{effectiveMissions}</strong>
                  <button
                    type="button"
                    className="btn btn-secondary btn-xs"
                    data-testid="coop-missions-inc"
                    disabled={effectiveMissions >= 18}
                    onClick={() => onChangeCustomMissions(Math.min(18, effectiveMissions + 1))}
                  >
                    +
                  </button>
                </div>

                <label className="coach-checkbox">
                  <input
                    type="checkbox"
                    data-testid="coach-toggle"
                    checked={coachEnabled}
                    onChange={(e) => onToggleCoach(e.target.checked)}
                  />
                  Live Turn Coach
                </label>

                <div className="stepper-inline" aria-label="AI Coach Strength">
                  <span className="stepper-label">AI Coach:</span>
                  {AI_STRENGTHS.map((s) => (
                    <button
                      key={s.id}
                      type="button"
                      className={`btn btn-xs ${aiStrength === s.id ? 'btn-gold' : 'btn-secondary'}`}
                      onClick={() => onSelectAiStrength(s.id)}
                    >
                      {s.label}
                    </button>
                  ))}
                </div>
              </div>

              <div className="start-cta-row">
                <button
                  type="button"
                  className="btn btn-gold"
                  data-testid="start-game-btn"
                  onClick={onStartGame}
                >
                  Start Game ({activeCfg.name} · {effectiveMissions} Missions)
                </button>
                <button
                  type="button"
                  className="btn btn-secondary"
                  data-testid="start-rulebook-btn"
                  onClick={() => onOpenBooklet(1, 'coop')}
                >
                  Read Co-op Rulebook (12p)
                </button>
                <button
                  type="button"
                  className="btn btn-secondary"
                  data-testid="start-gallery-btn"
                  onClick={onOpenGallery}
                >
                  Browse All 72 Cards
                </button>
              </div>
            </>
          ) : (
            <div className="gremlin-setup-panel" data-testid="gremlin-setup-panel">
              <p className="panel-hint">
                <strong>1-versus-3 Bonus Mode:</strong> 1 randomly drawn Helper causes balagan by
                playing 3 Slow-Downs in a row after all 3 Team Helpers act (drawing 1 replacement
                after each play to keep 3 cards). Team wins on the last Mission; Gremlin wins
                immediately on <em>Shabbat Begins!</em> or 5 Red Blocked rooms.
              </p>

              <div className="gremlin-setup-group">
                <span className="stepper-label">Players &amp; AI:</span>
                <div className="pill-row">
                  {(
                    [
                      { id: 'PASS_AND_PLAY', label: 'Pass-and-Play (Privacy Curtain)' },
                      { id: 'TEAM_VS_AI', label: 'Play as Team vs. AI Gremlin' },
                      { id: 'GREMLIN_VS_AI', label: 'Play as Gremlin vs. AI Team' },
                    ] as const
                  ).map((opt) => (
                    <button
                      key={opt.id}
                      type="button"
                      data-testid={`gremlin-ctrl-${opt.id}`}
                      className={`btn btn-xs ${gremlinControlMode === opt.id ? 'btn-gold' : 'btn-secondary'}`}
                      onClick={() => onSelectGremlinControlMode(opt.id)}
                    >
                      {opt.label}
                    </button>
                  ))}
                </div>
              </div>

              <div className="gremlin-setup-group">
                <span className="stepper-label">Mission Skill Dial:</span>
                <div className="pill-row">
                  {GREMLIN_MISSION_DIALS.map((n) => (
                    <button
                      key={n}
                      type="button"
                      data-testid={`gremlin-missions-${n}`}
                      className={`btn btn-xs ${gremlinMissions === n ? 'btn-gold' : 'btn-secondary'}`}
                      onClick={() => onSelectGremlinMissions(n)}
                    >
                      {n} Missions{n === 10 ? ' (Default)' : ''}
                    </button>
                  ))}
                </div>
              </div>

              <div className="gremlin-setup-group">
                <span className="stepper-label">Gremlin Helper:</span>
                <div className="pill-row">
                  <button
                    type="button"
                    data-testid="gremlin-helper-RANDOM"
                    className={`btn btn-xs ${gremlinHelperChoice === 'RANDOM' ? 'btn-gold' : 'btn-secondary'}`}
                    onClick={() => onSelectGremlinHelper('RANDOM')}
                  >
                    Random (Official)
                  </button>
                  {SEAT_ORDER.map((id) => (
                    <button
                      key={id}
                      type="button"
                      data-testid={`gremlin-helper-${id}`}
                      className={`btn btn-xs ${gremlinHelperChoice === id ? 'btn-gold' : 'btn-secondary'}`}
                      onClick={() => onSelectGremlinHelper(id)}
                    >
                      {HELPER_DEFS[id].name}
                    </button>
                  ))}
                </div>
              </div>

              {gremlinControlMode !== 'PASS_AND_PLAY' && (
                <div className="gremlin-setup-group">
                  <span className="stepper-label">Neural-Net AI Strength:</span>
                  <div className="pill-row">
                    {AI_STRENGTHS.map((s) => (
                      <button
                        key={s.id}
                        type="button"
                        data-testid={`gremlin-ai-${s.id}`}
                        className={`btn btn-xs ${aiStrength === s.id ? 'btn-gold' : 'btn-secondary'}`}
                        onClick={() => onSelectAiStrength(s.id)}
                      >
                        {s.label} ({s.id === 'FAST' ? '30' : s.id === 'BALANCED' ? '100' : '250'} sims)
                      </button>
                    ))}
                  </div>
                </div>
              )}

              <div className="start-cta-row">
                <button
                  type="button"
                  className="btn btn-gold"
                  data-testid="start-gremlin-btn"
                  onClick={onStartGremlinGame}
                >
                  Start Balagan Gremlin ({gremlinMissions} Missions)
                </button>
                <button
                  type="button"
                  className="btn btn-secondary"
                  onClick={() => onOpenBooklet(1, 'gremlin')}
                >
                  Read Gremlin Rules (2p)
                </button>
              </div>
            </div>
          )}
        </div>
      </section>

      <section className="start-helpers-section">
        <div className="start-helpers-head">
          <h2 className="section-heading">Meet Your 4 3D Family Figurines &amp; Helper Cards</h2>
          <p className="section-sub">
            Click any Helper card to inspect full-size. Every Helper gets 2 Actions per turn plus
            their own superpower.
          </p>
        </div>

        <div className="helper-showcase-grid">
          {SEAT_ORDER.map((id) => {
            const h = HELPER_DEFS[id];
            return (
              <div key={id} className="showcase-helper-col">
                <div className="showcase-figurine-stand">
                  <div className="figurine-shadow large" />
                  <img
                    src={assetUrl(h.figurineImage)}
                    alt={`${h.name} 3D tabletop figurine`}
                    className={`showcase-figurine-img ${id === 'MEKIMI' ? 'mekimi' : ''}`}
                  />
                </div>
                <button
                  type="button"
                  className="showcase-card-btn"
                  aria-label={`Inspect ${h.name} Helper Card`}
                  onClick={() =>
                    onInspectCard({
                      title: `${h.name} — Helper Power Card`,
                      subtitle: `2 Actions/Turn · ${h.powers.map((p) => p.name).join(' & ')}`,
                      frontImage: h.cardImage,
                      backImage: SHARED_BACKS.helpers,
                    })
                  }
                >
                  <img src={assetUrl(h.cardImage)} alt={`${h.name} Helper Card`} />
                </button>
              </div>
            );
          })}
        </div>
      </section>
    </main>
  );
}
