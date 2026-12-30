# Project Agent Instructions (`Shabbat-game`)

## Mandatory Executive-Level Update Format

Whenever you give the user a progress update, milestone summary, or final report, keep it simple and executive-level — written for someone who cares about outcomes, game feel, and trustworthy decisions, not internal plumbing. Use this exact 6-part structure:

1. **As a reminder, our current overall goal is:**
   Plain-English summary of the outcome we are working toward (no internal jargon).
2. **Here is what we tried:**
   Concise, exec-level prose describing the experiments or rule ideas tested.
3. **Results are:**
   Short plain-English takeaway prose followed by a table whose column headers are the rubrics written clearly in plain English (never cryptic abbreviations). Recommended columns:
   - `Rule Idea` (name + 1-sentence player rule)
   - `Overall Score (Lower Is Better)`
   - `Family Win Rate`
   - `Expert Win Rate`
   - `Meaningful Choices`
   - `Obvious Turns`
   - `Suspense & Drama`
   - `Close Finishes`
   - `Unused Helper Rate`
   - `Passed All Checks?`
4. **Here is what the Ombudsman said:**
   Plain-English summary of what the independent verification suite, mutant checks, and sealed holdout test found (trustworthiness, overfit catches, calibration health).
5. **Here is what I think we should do next:**
   Plain-English recommendation for the next step or iteration.
6. **Here is where I need your input:**
   Plain-English decision request first (or explicitly state that no input is needed because work is continuing autonomously), followed by a brief **Technical Details** subsection only when engineering details help the decision.

*(Brief one-line status notifications while background jobs run can stay one plain-English sentence; every substantive update must follow the 6-part format above.)*

## Core Project Guardrails

- **Protect production app code:** Do not edit `src/` during simulator design-loop iterations. Changes belong in `sim_cpp/src/`, `scripts/`, `tests/`, `ledger.jsonl`, and (only via the isolated auditor) `ombudsman/`.
- **Never contradict printed card text or physical card counts:** Rulebooks and setup counts are freely tunable (reprintable), but every card's effect must match the printed 72-card deck in `src/data/cards.ts` verbatim (4 Helpers, 12 Rooms [9 dealt per game], 18 Chores, 10 Tools [4× Ice Coffee, 3× Snack Summons, 3× Cousin Aviel], 18 Slow-Downs [15 single-zone + 2 Double Trouble + 1 Time Flies], 10 Clocks [9× Friday Afternoon + 1× Shabbat Begins!]). For example, Ice Coffee Boost literally prints *"(doesn't work on Blocked rooms)"*, so rules must never let it affect red Blocked rooms.
- **Keep the Ombudsman independent and strong:** Never edit `ombudsman/verify.py` directly; delegate any Ombudsman changes to the isolated `ombudsman_auditor` subagent. Verify changes with `ombudsman/verify.py` and `ombudsman/meta_verify.py`, and validate any candidate that beats the baseline on the sealed holdout vault (`9001..9100`) using its exact verified checkpoint (`--vault-model` when fine-tuned).
- **Keep rules simple for ages 6+:** All proposed rule changes must pass the 1-sentence simplicity gate (<= 22 words, zero bookkeeping, zero jargon, zero complex exceptions, <= 1 house rule, low fiddliness) and be table-tested by the isolated `simplicity_critic` subagent before coding new mechanics.
- **Avoid command timeouts:** Run heavy multi-stage evaluations and warm-start fine-tuning in bounded chunks (`--stop-after stage3`, `--stop-after warmstart`, then `rule_loop.py run-batch`) so no non-daemon command approaches the 600s limit.
- **Clean git hygiene:** Never commit `.bin` checkpoints or `sim/runs/` artifacts. Run `make -C sim_cpp clean` whenever modifying headers in `sim_cpp/src/` (`Makefile` does not track header dependencies).
- **Skill ladder terminology:** Use `Child`, `Family (Mixed)`, and `Master` (never `Adult`).
