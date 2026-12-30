> **HISTORICAL — SUPERSEDED BY `RULES.md` (Clean House, Zero Crunch).** Kept for design history only; do not use as current game rules.

# Phase 0 Report (v2 — Post-Audit Hardened): Proof-of-Intelligence & Empirical Baseline Diagnosis (`v3_official`)

> [!TIP]
> **Phase 0 Gate: ALL 5 PROOF-OF-INTELLIGENCE CHECKS + WAVE-1 STRESS CHECKS PASSED.**
> Following an independent red-team audit (`6.8/10`), we fixed all 6 planner defects plus an all-Blocked zone paralysis edge case (`sim/solver.py`), expanded to 10 IQ puzzles + upgraded `DeepISMCTSPlanner` (95%-WR rollouts, 28 finalist determinizations), verified Wave-1 house-rule readiness, and regenerated all Phase 0 artifacts.

---

## Part 1: Proof-of-Intelligence Gate (Is the Python Engine Smart, Honest & Wave-1 Ready?)

### 1. Automated Verification, Zero-Cheating & Wave-1 Stress Checks
| Verification Check | Result | Evidence |
| :--- | :---: | :--- |
| **TS ↔ Python Bit-for-Bit Parity** | **PASS** | `11/11` setups (incl. missing-zone swap seed 61) + `202/202` golden trace & edge-branch steps (incl. Round-6 Event Discard reshuffle PRNG `seed + totalTurns*7919 + round*131`). `43/43` Python tests + `11/11` Vitest tests green. |
| **10 Crafted "IQ Puzzle" Unit Tests** | **10/10 PASS** | Passes Team Chore rendezvous, Nael+Abba Cluttered skip-tidy, Mekimi→Mommy Free relay, Tool discipline (hold Ice Coffee on 1 room; play Aviel before *Time Flies*), Action ordering (finish Team Chore *first* to peek refill), Abba Clutter Guard, No-Hoard Delivery (`Hard s7`), Zone Lockout Unblock Approach, Mekimi→Abba Forced Win Relay (`STD s24`), and All-Blocked Errand Zone Unblock (`BEG s878`). (`CasualPolicy` fails 5/10: IQ 3, 5, 6, 8, 9.) |
| **Hidden-Deck Permutation Test (Zero Peeking)** | **PASS** | Automated permutation tests in `test_iq_puzzles.py` prove **100% invariance** across 10 mid-game snapshots × 5 random hidden-deck swaps for `SmartCoopPlanner` and across 2 swaps for `DeepISMCTSPlanner` (reduced schedule in unit test; static AST audit + live default-schedule `DeepISMCTSPlanner` invariance independently verified by re-auditor). |
| **Speed SLA (4 CPU Cores, Pure Python 3.12)** | **PASS** | **52.2 games/sec** on 200 Standard seeds (exceeds ≥50 games/sec gate; 12,000 full games ran in 93.3s). |
| **30-Seed Upgraded `DeepISMCTSPlanner` Audit (Standard)** | **PASS** | Standalone rollout policy upgraded to **95.0% WR** (up from 58%); 28 finalist rollouts (`((12,4),(4,8),(2,16))`). `SmartCoopPlanner` **96.7% (29/30)** vs. `DeepISMCTSPlanner` **100.0% (30/30)** → **3.33pp gap** (`within_6pp: true`, sole diff `STD s2` R5 *Time Flies*). |
| **Wave-1 House-Rule Stress Checks** | **PASS** | • `errand_carry_limit=1` (100 STD seeds): **97.0% → 95.0%** (monotonic; inversion eliminated).<br>• `top_k=6 → 16` (50 HARD seeds): **84.0% → 88.0%** (+4.0pp; zero regression).<br>• `zone_blocked_lockout=True` (50 STD seeds): **44.0% WR** (up from 14%; wasted END down to 8.6%).<br>• `clean_house_to_win="NO_BLOCKED"` (50 STD seeds): **36.0% WR** (up from 12%; wasted END 4.3%).<br>• `max_blocked_meltdown=3` (50 STD seeds): **54.0% WR** (up from 38%; wasted END 2.7%). |

### 2. Monotonic Skill-Ladder (1,000 Seeds × 3 Modes × 4 Policies = 12,000 Games)

| Mode | Random | Casual Greedy (`CasualPolicy`) | Mixed Family *(Smart Parents + Kid-Played Nael/Mekimi)* | **Smart Adult (`SmartCoopPlanner`)** | Skill Gap *(Smart − Casual)* | Nail-Biter % *(Smart)* | Early Wipe % *(Rd ≤3)* | Seed Spread *(Q-Spread)* |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **Beginner** | 0.0% | 94.7% | 99.9% | **100.0%** | +5.3pp | 0.0% | 0.0% | 0.0pp |
| **Standard** | 0.0% | **37.6%** | **85.9%** | **97.4%** | **+59.8pp** | **23.0%** | 0.0% | 1.6pp |
| **Hard** | 0.0% | **17.8%** | **63.3%** | **88.0%** | **+70.2pp** | 44.9% | 0.0% | 1.6pp |

> [!IMPORTANT]
> **This proves your exact past simulator problem to the decimal place:** A naive greedy Python bot (`CasualPolicy`) gets only **37.6% on Standard** and **17.8% on Hard** — falsely flagging the game as punishing! Meanwhile, our general engine-driven `SmartCoopPlanner` wins **97.4% on Standard** and **88.0% on Hard** (+60 to +70pp higher!), and even a **Mixed Family** (only Abba & Mommy played smart while Nael & Mekimi play casually) wins **85.9% on Standard** and **63.3% on Hard**!

### 3. Shared-Seed Head-to-Head vs. 10 Blind LLM Playtests (Exact Honest Comparison)

| Worker (Model) | Lens | Mode & Seed | LLM Result (Tools) | `SmartCoopPlanner` Result (Tools) | Honest Comparison |
| :--- | :--- | :--- | :---: | :---: | :--- |
| `playtester-w0-2` (Hydrogen) | Family/Kid | BEGINNER s301 | **WON** R4 (Av:1) | **WON** R5 (Av:2) | Smart played 1 extra Aviel |
| `playtester-w0-2` (Hydrogen) | Family/Kid | BEGINNER s302 | **WON** R4 14t (Av:1) | **WON** R4 15t (Av:2) | Exact round tie |
| `rule-designer` (**Neon**) | Sharp Adult | STANDARD s101 | **WON** R5 17t (Av:0) | **WON** R5 20t (Av:0) | **Exact round tie** (0 Aviels each) |
| `playtester-w0-1` (Hydrogen) | Tactical Adult | STANDARD s102 | **WON** R4 (Av:1) | **WON** R6 (Av:2) | Hydrogen rushed faster (+1 Aviel by Smart) |
| `playtester-w0-1` (Hydrogen) | Tactical Adult | STANDARD s103 | **WON** R6 23t (Av:1) | **WON** **R5 20t** (Av:1) | **Smart beat Hydrogen by 1 round!** |
| `playtester-w0-2` (Hydrogen) | Family/Kid | STANDARD s104 | **WON** R7 27t (Av:2) | **WON** **R6 23t** (Av:2) | **Smart beat Hydrogen by 1 round!** |
| `rule-designer` (**Neon**) | Sharp Adult | HARD s201 | **WON** R4 (Av:0) | **WON** R5 (Av:1) | Neon batched 3 Table errands w/ 0 Aviels |
| `playtester-w0-1` (Hydrogen) | Tactical Adult | HARD s202 | **WON** R5 (Av:2) | **WON** R6 (Av:2) | Hydrogen chained faster (same 2 Aviels) |
| `playtester-w0-3` (Hydrogen) | Hard Stress | HARD s203 | **WON** R5 (Av:2) | **WON** R6 21t (Av:3) | Smart played 3 Aviels; Hydrogen rushed R5 |
| `playtester-w0-3` (Hydrogen) | Hard Stress | HARD s204 | **WON** R6 (Av:2) | **WON** R7 (Av:2) | Hydrogen chained faster (same 2 Aviels) |

- **Outcome alignment:** **10/10 WINS** by both LLMs and `SmartCoopPlanner`.
- **Honest tempo note:** `SmartCoopPlanner` optimizes *win probability* (97.4% Standard / 88.0% Hard — higher than casual or risk-taking rush play) rather than speed-running minimum rounds, so it sometimes plays extra Cousin Aviels or finishes 1 round slower than Neon/Hydrogen on winning seeds while beating them by 1 round on messy clutch seeds (`s103`, `s104`). On Hard mode, multi-turn 3-errand batching by sharp humans can still shave ~1 round off winning seeds — a known 1-turn-horizon nuance monitored via `DeepISMCTSPlanner` (which sat within **3.33pp** on Standard!).

### 4. The "Human Eyeball Check" — Regenerated Clean Play-by-Play Transcripts

Full turn-by-turn transcripts (with ASCII boards, chosen vs. runner-up plans, and win-probability estimates):
- **[transcript_std_s101.md](file:///home/antigravity/JoshCooper417/Shabbat-game/sim/runs/wave0/transcript_std_s101.md)** — Standard seed 101: **Clean Round 5 (20t) win** tying Neon (0 Aviels, zero dead/safe-zone unblocks, Mommy delivers both errands + enters Kitchen cleanly in R2 T3, zero wasted `EndTurn`s!).
- **[transcript_hard_nailbiter.md](file:///home/antigravity/JoshCooper417/Shabbat-game/sim/runs/wave0/transcript_hard_nailbiter.md)** — Hard seed 7: **Round 6 (24t) nail-biter win** — Mekimi uses Ice Coffee cleanly on `[1],[2]` and splits Table errands to Nael (no Mommy hoarding!), zero self-inflicted R5 crisis, closing out with R6 T2 `SnackSummons(Mommy) → Team CHORE_28` + R6 T4 walk-off `Take → Deliver`!

---

## Part 2: Empirical Baseline Diagnosis — Why Printed `v3_official` Is Too Easy (and What Already Works!)

### Target Gap Summary
| Metric | Printed `v3_official` (Observed, 1,000 seeds) | Target Band | Verdict |
| :--- | :---: | :---: | :--- |
| **Beginner Smart / Casual WR** | **100.0% / 94.7%** | 85–95% / ≥75% | Slightly too breezy, already kid-friendly |
| **Standard Smart WR** | **97.4%** | **55–70%** | **+27 to +42pp too easy** |
| **Standard Mixed-Family WR** | **85.9%** | **50–65%** | **+21 to +36pp too easy** |
| **Standard Nail-Biter Rate** | **23.0%** | **≥45%** | **Too flat — way too many comfortable wins** |
| **Hard Smart WR** | **88.0%** | **30–45%** | **+43 to +58pp too easy** (LLMs went **4/4**!) |
| **Early Wipes (Round ≤3)** | **0.0%** | **<5%** | **Great fairness — protect this!** |
| **Seed Fairness (Q-Spread)** | **1.6pp** | Low | **Super fair layouts — protect this!** |

### Top 4 Root Causes Observed Organically Across the 10 Blind Games & 12,000 Sims
1. **Unlimited Carry + Mission Deck Exhaustion:** Mommy averaged **4.49–5.11 Free Errands/game** (`4.80–5.31` in Mixed Family)! Hoarding 2–3 Errands via Free Handoffs + Snack Summons empties the Mission Deck by Round 2–3 and turns the second half into a deterministic cleanup (Neon beat **Hard s201 in Round 4 Turn 4** with 3 Table deliveries in 1 turn!).
2. **Red Blocked Rooms Barely Bite:** Players routinely won with **4–6 of 9 rooms Red Blocked** (Neon used Abba's *Solo Cleanup* **0 times in 33 turns**!) because walking through Blocked rooms is free, other rooms of the same Zone stay open, and fully-Blocked Zones turn future Slow-Downs into harmless whiffs!
3. **Excess Clock Cushion via Multiple Cousin Aviels:** Playing 1.5–2+ Cousin Aviels stretches the 6-card Clock out to 7–9 effective rounds (and Neon didn't even need a single Aviel to beat Standard s101 and Hard s201!).
4. **Clutter Immunity Stack:** Abba's *Clutter Guard* + Nael's *Learning Tower* + Mommy's *Errand Express* in Cluttered rooms let smart teams skip tidying almost entirely.

### What ALREADY Feels Great (Protected Guardrails for Wave 1+)
- **Core Loop & Clarity (4–5/5):** 2 Actions + 1 Event feels snappy, intuitive, and thematic.
- **All 4 Cooper Helpers Feel Like Heroes (4–5/5):** **Nael** (`Learning Tower` ~1.3–1.5×/game, 4–5/5 hero feel) and **Mekimi** (`Turbo Crawl`) are already fan favorites — **do NOT nerf Nael or Mekimi!**
- **Clutch Board-Pressure Puzzles (5/5 Fun & Tension):** The highest-rated blind games (`Standard s103` and `Standard s104`) hit **5/5 Fun & 5/5 Tension** whenever mess + clock pressure forced real teamwork!
- **Zero-Wipe Fairness:** `0.0%` Round ≤3 early wipes and tiny `1.6pp` board-layout variance — preserve this fairness when raising difficulty!
