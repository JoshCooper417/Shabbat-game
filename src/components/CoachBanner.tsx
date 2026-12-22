import type { CoopSearchResult } from '../ai/coopNet';
import { HELPER_DEFS } from '../data/cards';
import { getActionEvaluation } from '../engine/actions';
import { GameState, LegalMove } from '../engine/types';

interface CoachBannerProps {
  state: GameState;
  legalMoves: LegalMove[];
  aiThinking?: boolean;
  aiSuggestion?: CoopSearchResult | null;
  aiError?: string | null;
  onAskAiCoach?: () => void;
  onApplyAiSuggestion?: (canonicalAction: number) => void;
}

export function CoachBanner({
  state,
  legalMoves,
  aiThinking = false,
  aiSuggestion = null,
  aiError = null,
  onAskAiCoach,
  onApplyAiSuggestion,
}: CoachBannerProps) {
  const active = HELPER_DEFS[state.activeHelperId];
  const isFinalTurnOfRound = state.turnInRound === 4;
  const faceDownClocks = state.clockRow.filter((c) => !c.flipped).length;
  const inFridayCrunch = faceDownClocks <= 3;
  const isFirstActionEver =
    state.round === 1 && state.turnInRound === 1 && state.actionsRemaining === 2;

  let heading = 'Live Turn Coach';
  let summary = '';
  const tips: string[] = [];

  if (state.phase === 'TURN') {
    const { legal } = getActionEvaluation(state);

    if (state.actionsRemaining === 0) {
      heading = `Free Bonus Window for ${active.name}`;
      summary = inFridayCrunch
        ? 'You used both Actions and have a FREE action here. Take it or click Done to flip 2 Friday Crunch Event cards.'
        : 'You used both Actions, and you still have a FREE action right here! Take it now or click Done to flip 1 Event card.';
    } else if (isFirstActionEver) {
      heading = `Welcome! Take 2 Actions for ${active.name}`;
      summary =
        'Finish all Missions together before Shabbat Begins! flips on the Clock above. Every turn: take 2 Actions, then flip Event card(s) at the end of every player’s turn (2 cards once 3 or fewer Clocks remain face-down).';
    } else {
      const actionNum = 3 - state.actionsRemaining;
      heading = `Step 1 — Action ${actionNum} of 2 for ${active.name}`;
      summary =
        legal.length > 0
          ? 'Pick an action below, click a green “Play / Use” card on the table, or click a blue room on the board to move.'
          : 'Click any blue-outlined room on the board (or a Move button below) to walk closer to a Mission or teammate.';
    }

    if (inFridayCrunch) {
      tips.push(
        `Friday Crunch Active (${faceDownClocks} face-down Clocks left): flip 2 Event cards at the end of every player's turn.`,
      );
    }

    if (state.actionsRemaining > 0) {
      const immediateWins = legal.filter(
        (a) =>
          a.type === 'DELIVER_ERRAND' ||
          a.type === 'TEAM_CHORE' ||
          a.type === 'TIDY_BLOCKED' ||
          a.type === 'PICK_UP_ERRAND',
      );
      const immediateIds = new Set(immediateWins.map((a) => a.id));
      if (immediateWins.length > 0) {
        tips.push(`Right here: ${immediateWins[0].label}`);
      }

      if (state.actionsRemaining >= 2 || (state.activeHelperId === 'MOMMY' && !state.mommyFreeErrandUsed)) {
        const oneMoveHits: string[] = [];
        for (const move of legalMoves) {
          const simulated: GameState = {
            ...state,
            actionsRemaining: Math.max(0, state.actionsRemaining - 1),
            helpers: {
              ...state.helpers,
              [state.activeHelperId]: {
                ...state.helpers[state.activeHelperId],
                slotIndex: move.targetSlot,
              },
            },
          };
          const simEval = getActionEvaluation(simulated);
          const hit = simEval.legal.find(
            (a) =>
              !immediateIds.has(a.id) &&
              (a.type === 'DELIVER_ERRAND' ||
                a.type === 'TEAM_CHORE' ||
                a.type === 'TIDY_BLOCKED' ||
                a.type === 'PICK_UP_ERRAND'),
          );
          if (hit) {
            const roomName = state.rooms[move.targetSlot].card.name;
            oneMoveHits.push(`Move → ${roomName}: then ${hit.label}`);
          }
          if (oneMoveHits.length >= 2) break;
        }
        tips.push(...oneMoveHits);
      }
    }

    if (state.activeHelperId === 'MOMMY' && !state.mommyFreeErrandUsed) {
      tips.push(
        'Mommy’s Errand Express: your first Pick Up or Deliver this turn is FREE and works even in Cluttered rooms.',
      );
    } else if (state.activeHelperId === 'MEKIMI' && state.actionsRemaining > 0) {
      tips.push('Mekimi’s Turbo Crawl: 1 Move jumps straight to ANY room on the 3×3 board.');
    } else if (state.activeHelperId === 'NAEL') {
      tips.push(
        'Nael’s Learning Tower Power: with any teammate in a Cluttered room, either of you can finish a Team Chore.',
      );
    } else if (state.activeHelperId === 'ABBA') {
      tips.push(
        'Abba’s Powers: unblocks Red Blocked rooms alone (1 Action), and his Cluttered room cannot flip Blocked.',
      );
    }

    if (isFinalTurnOfRound && state.clockShields.length === 0) {
      const hasShieldTool = state.readyTools.some((t) => t.kind === 'EARLY_PREP');
      if (hasShieldTool) {
        tips.push(
          'Turn 4 of 4: Playing Cousin Aviel Drops By! from the Toolbox will shield this round’s Clock flip.',
        );
      } else {
        tips.push('Turn 4 of 4: After this turn’s Event flip(s), 1 Shabbat Clock card will flip.');
      }
    }
  } else if (state.phase === 'SUBSTEP' && state.pendingSubstep) {
    const sub = state.pendingSubstep;
    if (sub.kind === 'ICE_COFFEE_PICK') {
      if (sub.selectedSlots.length >= 2) {
        heading = 'Ice Coffee Boost — 2 Rooms Selected';
        summary =
          '2 rooms selected! Click “Clear Selected (2)” below to clear both rooms (or click another Cluttered room to swap).';
      } else if (sub.selectedSlots.length === 1) {
        heading = 'Ice Coffee Boost — 1 Room Selected';
        summary =
          '1 room selected! Pick a 2nd Cluttered room on the board to clear both, or click “Clear Selected (1)” below.';
      } else {
        heading = 'Ice Coffee Boost — Select 1 or 2 Cluttered Rooms';
        summary =
          'Click 1 or 2 tilted Cluttered rooms on the board (or buttons below), then click “Clear Selected”.';
      }
    } else if (sub.kind === 'SNACK_SUMMONS_PICK') {
      heading = 'Strategic Snack Summons — Pick a Teammate';
      summary = `Choose any teammate below to pull straight into ${
        state.rooms[state.helpers[state.activeHelperId].slotIndex].card.name
      }.`;
    }
  } else if (state.phase === 'EVENT_READY') {
    const planned = state.eventDrawsPlanned || 1;
    const drawNum = planned - (state.eventDrawsRemaining || 1) + 1;
    heading =
      planned > 1
        ? `Friday Crunch: Flip Event ${drawNum} of ${planned}`
        : 'Step 2: Flip 1 Friday Event Card';
    summary =
      planned > 1
        ? `3 or fewer face-down Clocks remain — flipping Event ${drawNum} of ${planned} at the end of ${active.name}'s turn (${state.eventDeck.length} left in deck).`
        : `Flip 1 card from the Friday Events Deck (${state.eventDeck.length} left) at the end of ${active.name}'s turn.`;
  } else if (state.phase === 'EVENT_RESOLVED') {
    const hasSecondDraw = (state.eventDrawsRemaining ?? 0) > 0;
    heading = hasSecondDraw
      ? `Friday Crunch: Ready for Event 2 of ${state.eventDrawsPlanned}`
      : isFinalTurnOfRound
        ? `End of Round ${state.round} Ready`
        : 'Event Complete — Next Helper Ready';
    summary = hasSecondDraw
      ? `Review Event 1 below, then click to flip Event 2 of ${state.eventDrawsPlanned} for ${active.name}.`
      : isFinalTurnOfRound
        ? state.clockShields.length > 0
          ? 'Review the Event result below, then end the round — Cousin Aviel’s shield will block the Clock flip.'
          : 'Review the Event result below, then end the round to flip 1 Shabbat Clock card and start the next round with Abba.'
        : 'Review the Event result below, then click to pass the turn clockwise to the next Helper.';
  }

  const canAskAi = (state.phase === 'TURN' || state.phase === 'SUBSTEP') && Boolean(onAskAiCoach);

  const aiApplyButtonLabel = (() => {
    if (!aiSuggestion) return 'Apply Move';
    const ca = aiSuggestion.bestCanonicalAction;
    if (ca === 18) return 'Clear Selected';
    if (ca >= 9 && ca <= 17) {
      const clutteredCount = state.rooms.filter((r) => r.state === 'CLUTTERED').length;
      const icSub =
        state.phase === 'SUBSTEP' && state.pendingSubstep?.kind === 'ICE_COFFEE_PICK'
          ? state.pendingSubstep
          : null;
      if ((state.phase === 'TURN' && clutteredCount >= 2) || (icSub && icSub.selectedSlots.length === 0)) {
        return 'Select Room';
      }
    }
    return 'Apply Move';
  })();

  return (
    <div className="coach-card" aria-live="polite">
      <div className="coach-title-row">
        <div className="coach-title">{heading}</div>
        {canAskAi && (
          <button
            type="button"
            className="btn btn-secondary btn-xs"
            data-testid="ai-coach-suggest-btn"
            disabled={aiThinking}
            onClick={onAskAiCoach}
          >
            {aiThinking ? 'AI thinking…' : 'Ask AI Coach (Suggest Best Move)'}
          </button>
        )}
      </div>
      <p className="coach-text">{summary}</p>
      {aiSuggestion && (
        <div className="ai-suggestion-box" data-testid="ai-coach-result">
          <div className="ai-suggestion-copy">
            <div>
              <strong>AI Coach:</strong> {aiSuggestion.label}
            </div>
            {aiSuggestion.reason && (
              <div className="ai-coach-reason" data-testid="ai-coach-reason">
                Why: {aiSuggestion.reason}
              </div>
            )}
          </div>
          {onApplyAiSuggestion && (
            <button
              type="button"
              className="btn btn-gold btn-xs"
              data-testid="ai-coach-apply-btn"
              onClick={() => onApplyAiSuggestion(aiSuggestion.bestCanonicalAction)}
            >
              {aiApplyButtonLabel}
            </button>
          )}
        </div>
      )}
      {aiError && <p className="coach-text" style={{ color: '#a62c2b' }}>AI Coach: {aiError}</p>}
      {tips.length > 0 && (
        <ul className="coach-tips-list">
          {tips.map((tip, i) => (
            <li key={i}>{tip}</li>
          ))}
        </ul>
      )}
    </div>
  );
}
