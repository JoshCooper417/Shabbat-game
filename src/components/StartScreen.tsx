import { AiStrengthPreset } from '../ai/aiClient';
import {
  assetUrl,
  COVER_IMAGE,
  DIFFICULTY_CONFIGS,
  HELPER_DEFS,
  SEAT_ORDER,
  SHARED_BACKS,
} from '../data/cards';
import {
  GREMLIN_PRESET_ORDER,
  GREMLIN_PRESETS,
  GremlinControlMode,
  GremlinPresetId,
} from '../engine/gremlin';
import { DifficultyId } from '../engine/types';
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
  gremlinPreset: GremlinPresetId;
  onSelectMode: (m: GameModeId) => void;
  onSelectDifficulty: (d: DifficultyId) => void;
  onChangeCustomMissions: (n: number | null) => void;
  onToggleCoach: (enabled: boolean) => void;
  onSelectAiStrength: (s: AiStrengthPreset) => void;
  onSelectGremlinControlMode: (m: GremlinControlMode) => void;
  onSelectGremlinMissions: (n: number) => void;
  onSelectGremlinPreset: (p: GremlinPresetId) => void;
  onStartGame: () => void;
  onStartGremlinGame: () => void;
  onOpenBooklet: (page?: number, section?: 'coop' | 'gremlin') => void;
  onOpenGallery: () => void;
  onInspectCard: (card: InspectedCard) => void;
}

const DIFF_ORDER: DifficultyId[] = ['BEGINNER', 'STANDARD', 'HARD'];
const GREMLIN_MISSION_DIALS = [12, 13, 14, 15, 16];
const AI_STRENGTHS: { id: AiStrengthPreset; label: string }[] = [
  { id: 'CASUAL', label: 'Casual' },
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
  gremlinPreset,
  onSelectMode,
  onSelectDifficulty,
  onChangeCustomMissions,
  onToggleCoach,
  onSelectAiStrength,
  onSelectGremlinControlMode,
  onSelectGremlinMissions,
  onSelectGremlinPreset,
  onStartGame,
  onStartGremlinGame,
  onOpenBooklet,
  onOpenGallery,
  onInspectCard,
}: StartScreenProps) {
  const activeCfg = DIFFICULTY_CONFIGS[difficulty];
  const effectiveMissions = customMissions ?? activeCfg.totalChores;
  const activePreset = GREMLIN_PRESETS[gremlinPreset];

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
          <div className="start-cover-caption">
            {mode === 'GREMLIN' ? '2 to 5 Players' : '1 to 4 Players'} · Ages 6+ · 15 to 20 Min
          </div>
        </div>

        <div className="start-config">
          <span className="start-kicker">Cooper Family Edition</span>
          <h1 className="start-heading">Preparing for Shabbat</h1>
          <p className="start-lead">
            <strong>Work together as Abba, Nael, Mommy, and Mekimi</strong> to finish every{' '}
            <strong>Mission</strong> with <strong>0 Red Blocked rooms</strong> before{' '}
            <strong>Shabbat Begins!</strong> flips on the Clock, or play the 1-versus-4{' '}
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
              The Friday Balagan Gremlin! (1v4)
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
                <strong>All 4 Helpers vs. The Gremlin (1v4):</strong> All 9 rooms start Cluttered,
                <strong> Nael starts with Mommy</strong>, and you use{' '}
                <strong>{activePreset.clockLen} Clocks</strong>.{' '}
                {activePreset.r1GremSkip
                  ? 'The Gremlin skips Round 1 and wakes up at the end of Round 1 with 3 Slow-Down cards. '
                  : 'The Gremlin plays 1 Slow-Down card after each Helper turn starting in Round 1. '}
                Team wins on the <strong>{gremlinMissions}th Mission</strong>; Gremlin wins
                immediately on <strong>{activePreset.balaganLimit} Red Blocked rooms</strong> or{' '}
                <em>Shabbat Begins!</em>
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
                <span className="stepper-label">Table Matchup Dial:</span>
                <div className="pill-row">
                  {GREMLIN_PRESET_ORDER.map((id) => {
                    const p = GREMLIN_PRESETS[id];
                    return (
                      <button
                        key={id}
                        type="button"
                        data-testid={`gremlin-preset-${id}`}
                        className={`btn btn-xs ${gremlinPreset === id ? 'btn-gold' : 'btn-secondary'}`}
                        onClick={() => {
                          onSelectGremlinPreset(id);
                          onSelectGremlinMissions(p.totalMissions);
                        }}
                      >
                        {p.shortLabel}
                      </button>
                    );
                  })}
                </div>
                <p className="panel-hint" data-testid="gremlin-preset-desc" style={{ marginTop: 4 }}>
                  <strong>{activePreset.label}:</strong> {activePreset.description}
                </p>
              </div>

              <div className="gremlin-setup-group">
                <span className="stepper-label">Mission Count:</span>
                <div className="pill-row">
                  {GREMLIN_MISSION_DIALS.map((n) => (
                    <button
                      key={n}
                      type="button"
                      data-testid={`gremlin-missions-${n}`}
                      className={`btn btn-xs ${gremlinMissions === n ? 'btn-gold' : 'btn-secondary'}`}
                      onClick={() => onSelectGremlinMissions(n)}
                    >
                      {n} Missions{n === 14 ? ' (Standard)' : ''}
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
                        {s.label} (
                        {s.id === 'CASUAL'
                          ? 'Playful'
                          : s.id === 'FAST'
                            ? '40 sims'
                            : s.id === 'BALANCED'
                              ? '120 sims'
                              : '250 sims'}
                        )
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
                  Start Balagan Gremlin ({activePreset.shortLabel} · {gremlinMissions} Missions)
                </button>
                <button
                  type="button"
                  className="btn btn-secondary"
                  onClick={() => onOpenBooklet(1, 'gremlin')}
                >
                  Read Gremlin Rules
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
