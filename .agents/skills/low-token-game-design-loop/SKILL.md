---
name: low-token-game-design-loop
description: Iterative low-token board-game or simulation design loop combining compact ledgers, cone-pruned multi-stage screening, warm-start neural fine-tuning, ages 6+ simplicity gating, three-ring Ombudsman verification (including mutant meta-testing and sealed holdout vault), and mandatory executive-level reporting.
---

# Low-Token Game Design Loop

Use this general workflow to systematically discover, polish, and verify better rule variants for a simulated game while keeping LLM token usage low, rules easy for humans to learn, and evaluation numbers strictly trustworthy.

## 1. Core Architecture (Keep Token Cost Low)

- **Compact Ledger (`ledger.jsonl`):** Store only distilled summary scorecards per evaluated candidate (win rates, fairness, agency, drama, pacing, variety, calibration health, pillar scores, overall Tchebycheff loss, hard-gate verdicts, flags). Never feed raw per-game logs into LLM prompts.
- **Budgeted Prompt Packet (`< 4000` tokens):** Generate a concise briefing containing the baseline metrics, weakest pillars, prior proposal history (to prevent duplicates), allowed knobs, and the simplicity mandate.
- **Deterministic Screening Before Spending Compute:**
  - Validate JSON schema, domain bounds, mutual-exclusion feature collisions, card/inventory conservation, and canonical deduplication against both the current batch and prior history.
  - Run a fast deterministic multi-stage funnel on strictly disjoint paired seed blocks (`stage0` oracle solvability check → `stage1` fast screen → `stage2` medium screen → `stage3` lean audit + drift check → `stage4` full holdout evaluation).
  - Use monotonicity cone pruning for low-drift numeric sweeps; disable aggressive lower-bound pruning when new rules could cause evaluator drift.
- **Bounded Chunked Execution:** Split heavy runs into resumable stages backed by a persistent disk cache (`eval_cache.jsonl`) and SHA-256-verified fine-tuned checkpoint reuse so no single command times out.
- **Warm-Start Fine-Tuning & Spare Feature Slots:** When a rule causes calibration drift or introduces a new mechanic, fine-tune from the shipped base checkpoint (keeping base dimensions backward-compatible via partial weight loading into spare feature/action slots) and apply a post-fine-tune monotonic neighbor snap if win rate shifts strongly.

## 2. Simplicity & Ease-of-Learning Gate

Every candidate rule must be effortless for real players (e.g., ages 6+) to learn and run without bookkeeping:

1. **Automated Filter:** Require a single `teach_sentence` (<= 22 words, 1 sentence, zero technical jargon, zero complex exception clauses like *unless/except/provided that*, `<= 1` house rule concept, low fiddliness score).
2. **Isolated Plain-English Critic:** Before implementing a new mechanic in code, send only the plain-English rule sentence (no metrics, code, or file paths) to an isolated critic subagent to score:
   - 1-sentence teachability
   - Zero bookkeeping
   - Easy on turn 1
   - Low chance of forgotten triggers or mistakes
   Proceed only with `PASS` (or tightened wording).

## 3. Three-Ring Verification Defense

Never trust optimization scores without independent verification:

- **Ring 1 (Fast Deterministic Checks):** Clean build with strict warnings, engine unit & invariant tests (conservation, determinism across threads, zero hidden-information leaks), cross-stack parity tests, and optimizer/loop mock stress tests.
- **Ring 2 (Black-Box Isolated Ombudsman):**
  - Maintain an independent verifier script edited **only** by an isolated auditor subagent (never the builder editing the simulator or loop scripts).
  - Recount every ledger row directly from raw per-game files, check calibration health (ECE, Brier, BSS, AUROC, late AUROC, out-of-fold Platt scaling), verify disjoint seed logs, and confirm live feature/model SHA-256 integrity.
  - Run a **Mutant Meta-Verifier** that injects deliberate bugs (broken gates, leaked seeds, bad tiebreaks, disabled simplicity guards, calibration drift, tampered checksums) and verifies `100%` of mutants are killed.
  - **Sealed Holdout Vault:** Reserve a strictly disjoint final seed block (never used during tuning or ranking) to test any candidate that beats the incumbent baseline. When evaluating a fine-tuned or spare-slot candidate, pass its exact checkpoint (verifying SHA-256 against its training manifest) and matching binary.
- **Ring 3 (Blind Qualitative Playtester):** Periodically test top contenders against the baseline using a blind playtester with no access to source metrics to catch human friction, unfun loops, or misleading metric gains.

## 4. Saturation Loop Strategy

Keep iterating until every promising simple family has been explored and tightened:

1. **Explore** untouched simple rule families (setup tweaks, visibility tweaks, turn/pacing rules, win-condition tweaks).
2. **Tighten & Polish** near-misses that show strong drama/agency/variety gains by shifting numeric knobs (e.g., mission count, starting resources) into the interior of the passable win-rate band so fine-tuned bots stay inside both win-rate and obvious-turn limits.
3. **Stop / Saturate** when:
   - Remaining untouched simple rules either fail simplicity or are ruled out by hard constraints,
   - Near-misses and top contenders have been bracketed on both sides of the target difficulty band, and
   - Either a verified champion clearly beats the incumbent on the **sealed holdout vault** (with clean calibration and `100%` mutant kill rate) or the incumbent is confirmed undefeated across the full simple design space.

## 5. Mandatory Executive-Level User Update Format

Whenever giving the user an update, keep it simple and executive-level — written for someone who cares about outcomes, not internal plumbing. Use this exact 6-part structure:

```markdown
**As a reminder, our current overall goal is:** <plain-English outcome we are trying to achieve>

**Here is what we tried:** <short exec-level prose describing the rule ideas or adjustments tested>

**Results are:** <short exec-level prose takeaway, followed by a table where every column header is a rubric written clearly in plain English — never cryptic abbreviations>

| Rule Idea | Overall Score (Lower Is Better) | Family Win Rate | Expert Win Rate | Meaningful Choices | Obvious Turns | Suspense & Drama | Close Finishes | Unused Helper Rate | Passed All Checks? |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| ... | ... | ... | ... | ... | ... | ... | ... | ... | ... |

**Here is what the Ombudsman said:** <exec-level prose covering whether the independent checks, mutant stress tests, calibration checks, and sealed holdout test agreed or caught overfitting>

**Here is what I think we should do next:** <exec-level prose recommending the next step>

**Here is where I need your input:** <exec-level prose first, stating clearly if a decision is needed or none is needed right now>

### Technical Details *(include briefly only when relevant to user input or verification)*
- ...
```
