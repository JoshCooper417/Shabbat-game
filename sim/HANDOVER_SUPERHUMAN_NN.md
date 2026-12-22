# Deep Technical Handover: Scaling *Preparing for Shabbat* Neural Networks to True Superhuman Play & Validating Against Neon

> **Last Verified State:** December 22, 2026 (`main` at commit `4d6d36d`, live on GitHub Pages)  
> **Repository:** `/home/antigravity/JoshCooper417/Shabbat-game` (`https://github.com/JoshCooper417/Shabbat-game`)  
> **Live Web App:** `https://joshcooper417.github.io/Shabbat-game/`  
> **Google Drive Root Folder (*TGC Print Pack*):** `1F7XeV3Coa3AVcHTNjb77diLb4ymiVN2U`  
> **Prior Handover (Waves 0–3):** `sim/HANDOVER_CPP_ALPHAZERO.md`  
> **Wave 9 Summary Report:** `sim/runs/wave9/WAVE9_REPORT.md`

---

## 1. Executive Mission for the Next Conversation

The finalized **zero-reprint** House Rules, 16-page editorial rulebook PDF, and upgraded React/TypeScript webapp (with client-side neural-network Web Workers) are **shipped and live on `main`**.

However, our Wave 9 neural networks (`MAZ1` for Regular Cooperative and `GAZ1` for 1-versus-3 Balagan Gremlin) are **still tiny CPU prototypes** (`~29K` and `~39K` parameters total, trained for only 6 generations in a few minutes on 4 CPU cores). On Cooperative Seeds `2001–2010`, our strongest Cooperative AI only **tied Hydrogen `31–31`** across 40 games and **trailed Hydrogen `5–7` at `17` Missions**.

**Next objective:**
1. Fix three concrete **Step 0 parity & curriculum gaps** (including a critical Gremlin rules drift introduced in commit `635d257`!).
2. Scale both Cooperative (`MAZ2`) and Balagan Gremlin (`GAZ2`) to **genuinely superhuman neural networks** (spatial relational architectures, exact card-counting features, auxiliary value/belief heads, Gumbel AlphaZero / league self-play, deeper search + wider endgame Expectimax / tactical solvers).
3. Run a **scientifically airtight "Superhuman vs. Warmed-Up Neon" validation protocol** proving statistical dominance over warmed-up high-reasoning **Neon** (paired unseen seeds, McNemar's test, duplicate Gremlin matches, and Cheating-Oracle gap analysis).
4. Ship the upgraded models cleanly back into the live webapp (via quantized weights and/or C++20 → WebAssembly SIMD in `src/ai/aiWorker.ts` for zero TS↔C++ drift and 10×–30× faster browser search).

---

## 2. Exact Current State of Repo, Branches, Drive & Tests

### Branches & Key Commits (Verified on GitHub)
- **`main` (`4d6d36d53850a54f88ad6fc0a5898c7b92bd5e96`)** — Deployed live to GitHub Pages (GitHub Actions run `50971907262` passed). Contains:
  - `cf087f4`: `sim_cpp/Makefile`, `sim_cpp/src/` (30 C++20 source/header files), `sim/runs/wave9/regular/final_coop_weights.json`, `sim/runs/wave9/gremlin_az/final_gremlin_weights.json`, `sim/runs/wave9/WAVE9_REPORT.md`, `sim/runs/wave9/GEMINI_APP_MASTER_PROMPT.md`.
  - `b59ca78`: Wave 9 webapp release (`RULES.md`, 16-page PDF & PNGs, `src/engine/gremlin.ts`, `src/ai/{coopNet,gremlinNet,aiWorker,aiClient,ai.test}.ts`, `public/assets/ai/final_{coop,gremlin}_weights.json`, `e2e/05-wave9-crunch-gremlin-ai.spec.ts`).
  - `635d257`: Gremlin rules polish in `RULES.md`, booklet pages 12/13/16, `StartScreen.tsx`, and **`src/engine/gremlin.ts` (instant 5-Blocked win + non-Blocked room targeting)** — *see Step 0 Gap #1 below!*
  - `300dbcf` / `e00bfa8`: Fixed pre-Wave-9 E2E expectations (`15`/`17` Missions, seed `207`) and tightened mobile Start Screen CSS fold spacing.
- **`wave9-release` (`e00bfa8`)** — Tree bit-for-bit identical to `main` (`4d6d36d`).
- **`house-rules-sim` (`cf087f4`)** — Pre-webapp simulation snapshot.
- **Important note about fresh VMs:** Compiled binaries (`sim_cpp/build/`), raw `.bin` checkpoints (`sim/runs/wave9/regular/crunch3_only_az8.bin`, `sim/runs/wave9/gremlin_az/grem_az_*.bin`), and intermediate JSON evals (`sim/runs/wave4..9/*.json`) were **NOT** committed to git. Everything needed to rebuild `sim_cpp` (`make -C sim_cpp all`) and load both deployed weight JSONs (`public/assets/ai/final_coop_weights.json` and `public/assets/ai/final_gremlin_weights.json`) **IS** committed on `main`.

### Google Drive Assets
- Root folder `Preparing for Shabbat — Cooper Family Edition (TGC Print Pack)`: `1F7XeV3Coa3AVcHTNjb77diLb4ymiVN2U`
- `04_Small_Booklet`: `1YR-gDhUH4jWOgbvhOwCj3yDW4JZLWnKQ`
- `Final prints`: `1j_qG4m1OH8dMNhXiQJgeSSUQkMpqDB1z`
- `Wave9_AI_Weights_And_Prompt`: `1CnVu5TCE_n41V4WF5tIXZ-f2Nzx_tjLw` (`final_coop_weights.json`, `final_gremlin_weights.json`, `GEMINI_APP_MASTER_PROMPT.md`)

### Verified Automated Test Gates on `main` (`4d6d36d`)
- `npm test` (Vitest): **3/3 files, 17/17 tests passing** (`2.23s`), including `src/ai/ai.test.ts` (forward-pass parity against `src/ai/cpp_reference_vectors.json`, zero-cheating invariance, 72-card conservation).
- `npm run build` (`tsc -b && vite build`): **Clean** (`2.44s`, `aiWorker` `84.6 kB`).
- `npm run test:e2e` (Playwright `mobile` + `desktop`): **42/42 passing** (`2.6m`).
- `make -C sim_cpp test`: Bit-for-bit TS↔C++ Cooperative parity against `sim/tests/ts_parity_golden.json` (note: verify `sim/tests/ts_parity_golden.json` still passes after `b59ca78`'s 2-line change!).

### Finalized Shipped Game Rules (Zero Card Reprints — All 72 Printed Cards Intact)
1. **Mode 1 — Regular Cooperative (*Friday Crunch Only*):**
   - One house rule beyond printed box: **When 3 or fewer Clock cards remain face-down, flip 2 Event cards at the end of every player's turn instead of 1** (draw count locks in at the start of Event flipping, so *Time Flies* dropping Clock `4 → 3` does not trigger a 2nd draw on that same turn). **No Sunset Tax.**
   - 3 modes: **Beginner** (`10` Missions, `7` Clocks, `1` Center clutter, *Time Flies* boxed), **Standard** (`15` Missions, `6` Clocks, `2` Top/Bottom Center clutter, *Time Flies* included), **Hard** (`17` Missions, `6` Clocks, `2` clutter, *Time Flies* included), plus custom `10..18` stepper (`14`, `16`, `18`).
2. **Mode 2 — Bonus 1-versus-3 (*The Friday Balagan Gremlin!*, Updated in `635d257`):**
   - Random Helper drawn as Gremlin (starts Center); other 3 Helpers are Team Shabbat (start printed corners). `6` Clocks, `2` starting clutter, `2` starting Tools, Team Chore flips `1` Tool (max `3` face-up), exact printed one-time *Cousin Aviel*, no *Snack Lure*.
   - All `18` Slow-Downs form the Gremlin Deck; Gremlin holds `3` hidden cards.
   - After all `3` Team Helpers act, Gremlin plays **`3` Slow-Down cards one at a time** (1 per Team Helper), refilling hand to `3` immediately after each card.
   - **Commit `635d257` live webapp/rulebook rules:**
     - **Instant 5-Blocked Win:** The moment **5 or more rooms are Red Blocked** (even after Play 1 or Play 2), the Gremlin wins immediately by Total Balagan (do not wait for End of Round).
     - **Non-Blocked Targeting:** Gremlin must target a non-Blocked room matching a Zone printed on the card if one exists; only if **all** rooms in the card's valid Zone(s) are already Blocked may the Gremlin play on a Blocked room (which is a no-op / `ALL_BLOCKED`, no auto-scan).
   - Default **`10` Missions** (`8` / `9` / `10` / `11` Mission skill dial).

---

## 3. CRITICAL Step 0 Issues to Fix BEFORE Any Superhuman Training

Do **NOT** train new models until these three gaps are closed:

### Gap 1 (CRITICAL): C++ ↔ TypeScript Gremlin Rules Drift (`635d257`)
Commit `635d257` updated `src/engine/gremlin.ts` (lines 918–970 and 1146–1165) with **instant 5-Blocked Total Balagan win** and **non-Blocked room targeting / no auto-scan**, while `sim_cpp/src/gremlin_az.cpp` (lines 858–905) still implements the **pre-`635d257`** rules (Total Balagan checked only at End of Round, Blocked slots allowed in `get_grem_actions`, and `hit_zone_auto` fallback when targeting a Blocked slot)!
- **Impact:**
  1. The currently shipped `public/assets/ai/final_gremlin_weights.json` (`GAZ1`) was trained under slightly different Gremlin rules than the live webapp now enforces!
  2. Instant 5-Blocked win makes the Gremlin measurably **stronger** (can win on Play 1/2 before Team gets any chance, and doesn't need to worry about *Time Flies* / Play 3 sequencing once 5 rooms are Blocked — though removing auto-scan on `Double Trouble` changes edge cases slightly).
- **Required Fix (Step 0.1):**
  1. Inspect `git show 635d257 -- src/engine/gremlin.ts RULES.md` completely and mirror **exact** `635d257` semantics into `sim_cpp/src/gremlin_az.cpp` (and verify whether `Double Trouble`'s *second* zone hit still auto-scans — check `src/engine/gremlin.ts`!).
  2. Export a **Gremlin Golden Parity Fixture** (`sim/tests/gremlin_ts_parity_golden.json`, analogous to `sim/tests/ts_parity_golden.json`) from Vitest covering 10 initial setups + 100 trace steps (including instant 5-Blocked on Play 1/2, non-Blocked filtering, Double Trouble, Time Flies + Cousin Aviel shield, Abba Clutter Guard, Team Chore Tool refill max-3, and Tool/Gremlin deck reshuffles).
  3. Add a `--verify-ts-parity` check to `sim_cpp/src/gremlin_az.cpp` and verify **100% bit-for-bit parity** between `src/engine/gremlin.ts` and `sim_cpp/src/gremlin_az.cpp`!
  4. Re-benchmark `10` Missions (`8/9/10/11` dial) under the exact `635d257` rules so we know if instant 5-Blocked shifted Team win rate by 2–5 percentage points!

### Gap 2: Cooperative Training Curriculum Never Saw `15`, `17`, or `18` Missions!
Look at `sim_cpp/src/ruleset.hpp:448–454`:
```cpp
if (name == "crunch3_only_6c") {
    rs.event_draw_on_clock_remaining = 3;
    if (diff == Difficulty::BEGINNER) rs.total_chores = 10;
    else if (diff == Difficulty::STANDARD) rs.total_chores = 14;
    else rs.total_chores = 16;
    return rs;
}
```
- `crunch3_only_az8.bin` was trained 65% on `14`M and 35% on `16`M (and timed out during Gen 7 of 8, saving Gen 6). It **never saw a single `15`-, `17`-, or `18`-Mission game in training**!
- **Required Fix (Step 0.2):** Add `crunch3_only_final` (or update `crunch3_only_6c` + curriculum sampler in `sim_cpp/src/trainer.cpp`) to train uniformly across `14, 15, 16, 17, 18` Missions (`6` Clocks) — with extra weight on **`16, 17, 18` Missions** (hard games teach far sharper action economy and tempo than easy `14`M games!) — plus include a `10%` slice of `10`M/`7`C Beginner so one single unified model dominates every preset.

### Gap 3: Minor Code Hygiene & Browser Search Parity
- Fix the stale comment in `sim_cpp/src/nn.hpp:16` (`NN_TRUNK_IN` is `48 + 112 = 160`, NOT `144`).
- Clean up the minor GCC warnings in `sim_cpp/src/gremlin_az.cpp` (`-Wclass-memaccess` on `std::memset` and `-Wmisleading-indentation` in `save_sess`).
- Note that `src/ai/coopNet.ts` currently runs raw determinized IS-MCTS **without** C++'s 1-turn forced-win solver or Exact Endgame Expectimax (`sim_cpp/src/expectimax.cpp`), and `src/ai/gremlinNet.ts` lacks C++'s tactical win-in-1 / forced-block solver. Either port those solvers to TS or compile the C++ engine to **WebAssembly SIMD** (Section 5.5).

---

## 4. Forensic Diagnosis: Why Current Models Plateaued at "Hydrogen-Par"

### Current Deployed Models vs. Hydrogen Baseline

| Dimension | Cooperative `MAZ1` (`crunch3_only_az8.bin`) | Balagan Gremlin `GAZ1` (`grem_az_end3_b5.bin`) |
| :--- | :--- | :--- |
| **Architecture** | Separate Value & Policy nets; shared pattern: Slot MLP `32→24`, mean+max pool `48`, concat glob `112` → `160→64→32` MLP | 4 tiny nets (`team_v`, `team_p`, `grem_v`, `grem_p`): Slot MLP `20→24`, pool `48`, concat glob `48` → `96→64→32` MLP |
| **Total Parameters** | `13,209` (V) + `15,640` (P) = **`28,849`** (`115 KB` fp32 / `266 KB` JSON) | `8,825 + 11,553 + 8,825 + 9,881` = **`39,084`** (`156 KB` fp32 / `379 KB` JSON) |
| **Spatial / Relational Layers** | **None** (independent per-slot MLP + flat pooling; zero room-to-room message passing or attention) | **None** (independent per-slot MLP + flat pooling) |
| **Training Compute** | `6` completed gens (~`7,200` games, `10 min` on 4 vCPUs; timed out in Gen 7) | `6` gens (~`4,000` games, **`~80 sec` total** on 4 vCPUs!) |
| **Training Targets** | Binary outcome `z ∈ {0,1}` + MCTS visit policy `π` (no auxiliary heads) | Binary outcome `z ∈ {0,1}` + MCTS visit policy `π` (no auxiliary or belief heads) |
| **Training Search Budget** | `64` fast / `280` full sims (30% full) | `48` fast / `160` full sims (`BS=64`) |
| **Known Benchmark Ceiling** | `15`M: `75.0%` (`100` unseen), `10/10` on `2001–2010`; `17`M: `53.0%` (`100` unseen), **`5/10` vs Hydrogen `7/10`**; tied Hydrogen `31–31` across 40 games | `10`M: `56.0%` self-play (`200` unseen), `44.5%` cross-check (`core` Team vs `b5` Gremlin); Hydrogen PvP `2–5` Team across 7 games (`3501–3507`) |

### Five Specific Structural Bottlenecks Holding Strength Back

1. **Zero Multi-Hop Spatial / Relational Capacity:**
   - A `32`-dim final bottleneck with no graph convolutions or attention cannot natively represent 3-way multi-helper synergies (*"Mommy picks up Kitchen→Table, walks to Center, hands off to Mekimi, who Turbo Crawls to Dining Table next turn while Abba holds Clutter Guard on Kitchen"*).
   - Hydrogen (an LLM reasoning explicitly across 2–3 full rounds) beat `MAZ1` on `17` Missions precisely because `17` Missions requires long-horizon multi-helper Errand relay planning and deliberate Abba Clutter Guard positioning.
2. **Severe Under-Training & Tiny Capacity:**
   - `29K`–`39K` parameters trained on `4K`–`7K` games is 2–3 orders of magnitude below saturation. Even in `grem_az_end3_b5.bin.train.json`, self-play Team win rate was still climbing steeply every single generation (`14.5% → 14.2% → 27.8% → 39.8% → 45.6% → 50.2%`) when training stopped at Gen 5!
3. **Coarse Deck-Tracking / Belief Features (Especially in `GAZ1`):**
   - Hydrogen mentally counts every single card remaining in the Event Deck / Gremlin Deck / Tool Deck (e.g., *"Time Flies hasn't appeared yet and only 4 cards remain in the Event Deck, so Cousin Aviel is mandatory right now"*).
   - `GAZ1` has only `48` global features and `20` slot features — it lacks exact remaining counts per card kind, exact Gremlin hand-cycle beliefs, and short turn-history context.
4. **High-Variance Sparse Binary Rewards (`z ∈ {0, 1}`):**
   - At `17`–`18` Missions, early generations lose most games, giving near-zero learning signal to distinguish a `16/17` close loss from a `10/17` collapse. KataGo-style **auxiliary heads** (remaining missions at end, spare clocks on win, final blocked count, loss cause, and Gremlin-hand belief distribution) provide dense, low-variance gradients on every single position.
5. **Search Depth Wasted on Atomic Walk Plies + Strategy Fusion:**
   - Single-action atomic SO-ISMCTS spends 4–6 plies just walking between rooms and taking 1 turn, limiting effective lookahead to ~1.5–2 rounds at `250`–`500` sims.
   - `expectimax.cpp` only activates in the very final round (`eff_rounds <= 1 && m_left <= 5`, or `eff_rounds == 2 && turn == 4 && m_left <= 3`), leaving critical Round 4–5 decision points entirely to noisy rollout-free PUCT.
   - In Gremlin mode, pure self-play against only the latest checkpoint risks cyclic drift / narrow blind spots (recall how `end3_b4` looked `49.0%` in self-play yet lost `0–8` to Hydrogen!).

---

## 5. Architecture & Training Roadmap for Truly Superhuman `MAZ2` and `GAZ2`

### 5.1 Hardware & Training Infrastructure Options
The current remote devbox has **4 AVX-512 Xeon vCPUs (`avx512f/bw/vl/dq`), no GPU, and no Python ML packages preinstalled**. Choose one of two paths depending on available compute:

| Path | Best Target Scale | Where It Runs | Pros / Cons |
| :--- | :--- | :--- | :--- |
| **Track A: Pure C++20 SIMD + Multi-Threaded Engine (`sim_cpp`)** | **`150K–400K` params** (3×3 Neighbor-Conv / Grid ResNet + Global FiLM) | Right here on this devbox (or a 16–64 core CPU VM) | Zero external dependencies, ultra-fast self-play + AVX-512 vectorized inference, trivial exact export to WASM/JSON. Expect ~10–30× more training games overnight (`50K+` games). |
| **Track B: Hybrid C++ Self-Play Actors + PyTorch GPU Trainer** | **`500K–2.5M` params** (Entity Transformer over 9 rooms + 4 helpers + 4 missions + global tokens) | Colab Pro / Cloud GPU (A100/L4/T4) or local GPU | **Highest absolute strength ceiling.** C++ generates zero-cheating trajectories at thousands of steps/sec (`pybind11` or binary `.rec` shards); PyTorch trains deep Transformer with bf16 + cosine warmup + auxiliary heads in minutes; export quantized weights (or distilled student) for browser. |

**Recommended Strategy:** Start with **Track A** immediately (or if you have GPU access, jump straight to **Track B** using `sim_cpp` as the data generator!). Even better: train a large **Teacher (`500K–2M` params)** for the Superhuman vs. Neon proof, and if needed, distill into a crisp `~200K` **Int8 Browser Student** for the webapp!

### 5.2 Model Architecture Upgrades (`MAZ2` & `GAZ2`)

#### Recommended Architecture Option 1 (Best for Pure C++ SIMD & Fast Browser Inference): **Spatial Grid-Graph ResNet + Global FiLM (`~180K–350K` params)**
- **Shared Backbone** (Value + Policy + Auxiliary heads share the trunk — cuts compute nearly in half and shares representation!):
  1. Per-slot projection: `slot_x[9][D_slot_in]` → `H[9][D]` (`D = 64` or `96`, LayerNorm + GELU/SiLU).
  2. Global context projection: `glob_x[D_glob_in]` → `g[D]`.
  3. **`L = 3` or `4` Orthogonal-Grid Message-Passing Residual Blocks:**
     - For each room `s ∈ {0..8}`, aggregate `H[s]`, `mean(orthogonal_neighbors(s))`, `max(orthogonal_neighbors(s))`, `mean(same_zone_rooms(s))`, and global `g` (via FiLM scale/shift `γ(g) * x + β(g)` or concat).
     - Apply residual MLP (`D → 2D → D` with LayerNorm + GELU) and update global `g` via attention-weighted pooling over the 9 updated room embeddings.
     - **Why this crushes flat MLPs:** In 3–4 blocks, every room's representation directly integrates **exact 3–4 step orthogonal paths** across the 3×3 grid, same-zone alternative rooms (crucial for Cluttered-First Slow-Down targeting!), and helper rendezvous geometry!
  4. **Multi-Task Output Heads:**
     - **Value Head:** `P(win)` logit (BCE loss) + **Auxiliary Heads** (weight `0.25` total):
       - Cooperative aux: predicted `missions_remaining_at_end / total_chores`, `spare_clocks_on_win / clock_len`, `expected_rounds_remaining`.
       - Gremlin aux: `P(team_win)`, `P(gremlin_clock_win)`, `P(gremlin_balagan_win)` (3-class cross-entropy!), predicted `blocked_rooms_in_1_round`, and for Team's network an **Opponent-Hand Belief Head** predicting `P(slowdown_card_i ∈ gremlin_hand)` for each of the 18 Slow-Downs!
     - **Policy Head:**
       - Per-slot actions (Move to slot, Ice Coffee slot, Gremlin play card `c` on slot `s`): conditioned directly on the final spatial embedding `H_L[s]` + `g` (+ card embedding `E[c]` for Gremlin!).
       - Global actions (Team Chore, Pick Up, Deliver, Handoffs, Tools, End Turn): conditioned on `g` + `H_L[active_helper_slot]` + `H_L[teammate_slots]`.

#### Recommended Architecture Option 2 (Best for PyTorch GPU): **Entity Transformer (`~600K–2M` params)**
- Token sequence (`~21` tokens, tiny sequence length so attention is blazingly fast!):
  - `9` Room tokens (with 2D `(row, col)` + zone + state + Cluttered-First next-hit + helper presence)
  - `4` Helper tokens (position, superpower flags, active/turn-order index, carried errand summary, distance to each zone)
  - `4` Face-up Mission tokens (Team Chore vs. Errand, start zone, end zone, currently actionable / rendezvous distance)
  - `4` Summary tokens (Clock/Crunch/Shields, Toolbox/Tool-Deck exact remaining counts, Event/Gremlin Deck exact remaining counts, History/Round state)
- `4` to `6` Pre-LN Transformer Encoder blocks (`d_model = 128` or `192`, `4` or `6` heads, FFN `4×`) with relative 2D Manhattan-distance bias on Room↔Room attention.
- Cross-attention policy head scoring every legal action directly against its target Room/Helper/Mission/Card tokens.

### 5.3 Feature Upgrades (Strictly Zero-Cheating!)
Every feature MUST continue to be computed exclusively from `ObservableState` (compile-time enforced, verified by hidden-deck permutation invariance):
1. **Exact Bayesian Deck-Count Vector (Cooperative & Gremlin):**
   - Exact count of unseen cards remaining in the current deck cycle by exact card kind (Kitchen SD, Downstairs SD, Table SD, Upstairs SD, *Challah Flour Trail*, *Table-to-Upstairs Whirlwind*, *Time Flies*, *Ice Coffee*, *Snack Summons*, *Cousin Aviel*), plus exact unseen-deck size and discard-pile composition (so the network knows what comes back after the next reshuffle!).
   - Exact remaining Mission Zone demand estimates (computed strictly from `full_18_mission_deck - seen_in_row - done - carried`, scaled by `remaining_deck_size / total_unseen_pool` so boxed cards are never leaked!).
2. **Explicit Multi-Helper Relay & Tempo Features:**
   - For each Helper `h` and each carried/row Errand `e`: exact 1-turn deliverability flag, exact handoff-relay distance (`dist(carrier, mate) + dist(mate, dest)` accounting for Mekimi's 1-action global jump and Mommy's free errand!).
   - Remaining actions in the current round across upcoming helpers (`actions_left_this_round`, `mommy_turn_still_ahead`, `mekimi_turn_still_ahead`, `abba_clutter_guard_active_slots`).
3. **Short History Window (Gremlin Especially):**
   - Last 3 Gremlin plays (card kind + target slot + whether Abba blocked it) and last 3 Team completions/tool plays, enabling tactical inference about the Gremlin's remaining hidden hand.

### 5.4 Training Algorithm & Search Upgrades (Where Most Superhuman Elo Comes From!)
1. **Gumbel AlphaZero (Danihelka et al., ICLR 2022):**
   - Replace standard PUCT+Dirichlet self-play with **Gumbel Top-k Sequential Halving** at the root and **completed-Q policy improvement targets** (`softmax(logits + sigma(completed_Q))`).
   - Why: Proven mathematically to guarantee policy improvement even at `16–64` simulations per move, eliminating the noisy low-visit policy targets that stall small-budget AlphaZero runs!
2. **KataGo Playout Cap Randomization + Value-Target Mixing:**
   - `25%` full searches (`400–800` sims, recorded for both Policy and Value) and `75%` fast searches (`32–64` sims, Value/Aux only).
   - Mix Monte-Carlo final outcome `z` with TD/MCTS root value `q_root` (e.g. `0.7 * z + 0.3 * q_root` after Gen 3) to slash variance on `17`–`18` Mission games.
   - Use **Cosine LR schedule with warmup**, **EMA (Exponential Moving Average) of weights** (`decay = 0.995`), and a **sliding replay window** over the most recent `5–8` generations (`500K–1M` positions).
3. **Training Scale Targets:**
   - **Cooperative `MAZ2`:** `25–40` generations × `2,000` games/gen (`50,000–80,000` self-play games), joint curriculum over `14 / 15 / 16 / 17 / 18` Missions (with `>= 60%` of games at `16, 17, 18` Missions!) plus `10%` `10`M/`7`C Beginner.
   - **Gremlin `GAZ2` (under synced `635d257` rules!):** `25–40` generations × `1,500` games/gen (`40,000–60,000` games) across `8..12` Missions, using **Fictitious Self-Play / League Pool**:
     - `70%` latest vs. latest
     - `20%` latest vs. uniformly sampled strong historical checkpoints (prevents cyclic forgetting!)
     - `10%` vs. **Dedicated Exploiter Nets** (1 Team Exploiter + 1 Gremlin Exploiter trained against frozen current main agents to expose blind spots like the Wave 9 `end3_b4` 0–8 exploit!).
4. **Search-Time Upgrades (Inference / Evaluation):**
   - **DAG / Transposition-Aware Belief-Key Tree:** Share child nodes across action permutations within the same turn (e.g., `Move→Tidy` and `Tidy→Move`) and reuse the subtree across actions within a turn.
   - **Batched Leaf Evaluation (`B = 8` or `16` with Virtual Loss):** Essential when moving to a `200K–2M` param net so AVX-512 / GPU runs at peak FLOPs.
   - **Wider Exact Endgame Expectimax (Cooperative):** Upgrade `sim_cpp/src/expectimax.cpp` with transposition hashing + neural value evaluation cutoff so it solves **2-round endgames** cleanly (`eff_rounds <= 2 && m_left <= 6`, node budget `500K` for offline Superhuman eval).
   - **Tactical Instant-Win & Mate-Defense Solver (Gremlin, `635d257` rules):** Before MCTS on Gremlin's turn, run an exact 3-card depth-3 check over the Gremlin's visible 3-card hand (plus Play 1/2 forced 5-Blocked win check!). On Team's turn, check whether Team has a forced win this round OR faces an unavoidable 5-Blocked threat if it leaves `3–4` rooms Blocked + `2+` Cluttered.
   - **Determinization Quality (Reducing Strategy Fusion):** Instead of pure Single-Observer MCTS where one tree mixes incompatible hidden decks, test **Root Parallelized Multiple-Observer IS-MCTS** (run `K = 8–16` independent determinized trees of `250` sims each in parallel on multiple cores and aggregate root visit distributions / mean Q-values — naturally parallelizes across CPU cores AND cleanly prevents strategy fusion!).

### 5.5 Shipping Larger Nets to the Webapp Without Slowing Down Mobile
Right now `public/assets/ai/final_coop_weights.json` (`266 KB`) and `final_gremlin_weights.json` (`379 KB`) are plain-text fp32 JSONs running in pure JS inside `src/ai/aiWorker.ts`.
When upgrading to `MAZ2` / `GAZ2` (`150K–400K` params):
1. **Int8 Quantized Binary Weights (`.bin` with per-row float32 scale):** A `250K`-parameter network shrinks to **`~255 KB` raw (~`170 KB` gzipped)** — *smaller* than the current JSONs — with `< 0.5%` Elo loss!
2. **Compile `sim_cpp` to WebAssembly SIMD (`-msimd128` via Emscripten) inside `src/ai/aiWorker.ts`:**
   - Eliminates **100% of C++↔TS engine/feature/MCTS porting bugs** permanently (the browser runs the exact C++ bitboard engine, exact `635d257` Gremlin rules, exact 1-turn forced-win & Expectimax solvers, and SIMD neural inference!).
   - Gives **10×–30× faster MCTS** in the browser (`500`–`1,000` sims in `< 200 ms` on phone/laptop!).
   - Keep `src/ai/aiClient.ts` message protocol identical so the React UI (`StartScreen.tsx`, `CoachBanner.tsx`, `GremlinBoardView.tsx`, `App.tsx`) needs zero structural rewrite!

---

## 6. Rigorous "Superhuman vs. Neon" Validation Protocol

To claim **proven superhuman mastery** (not an unverified label or lucky 10-seed sample), run this **4-stage gated protocol** and do **not** burn Neon tokens until Stages 1–3 pass:

### Stage 1: Free CPU Progression Gate (300 Unseen Seeds, `1001..1300`)
Must crush Wave 9 baselines on unseen certification seeds before calling any LLM:
- **Cooperative `MAZ2` (`2,000` sims + Expectimax) vs. Wave 9 `MAZ1` (`crunch3_only_az8.bin`):**
  - `15`M: beat `75.0%` → target **`≥ 88%`**
  - `16`M: beat `66.0%` → target **`≥ 80%`**
  - `17`M: beat `53.0%` → target **`≥ 70%–75%`** (huge headroom here!)
  - `18`M: establish strong baseline (target **`≥ 55%–65%`**)
- **Gremlin `GAZ2` vs. Wave 9 `GAZ1` (synced `635d257` rules, `200` duplicate seed pairs = `400` games at `10`M):**
  - `GAZ2` must win **`≥ 75%`** of duplicate matches against `GAZ1` (and beat both `GAZ1` Team and `GAZ1` Gremlin independently).

### Stage 2: Cheating (Face-Up Deck) Oracle Ceiling Audit (`100` Unseen Seeds)
Run `sim_cpp/src/oracle.cpp` (face-up decks, beam search) on the exact same `100` unseen seeds at `15`, `16`, `17`, and `18` Missions:
- Report the **Oracle Efficiency Ratio** = `(Zero-Cheating MAZ2 Win Rate) / (Cheating Oracle Upper Bound)`.
- Target: **`≥ 85%` of Oracle winnability** on `15`M & `16`M, and **`≥ 75%`** on `17`M (remembering that some seeds are only winnable with clairvoyant knowledge of *Time Flies* and reshuffle order).
- Inspect every seed where the Cheating Oracle wins and `MAZ2` loses: separate **genuinely hidden-information losses** (unpredictable late *Time Flies* or lucky Mission flip) from **real strategic mistakes** (missed Errand handoff, bad Abba positioning, wasted Move).

### Stage 3: Cheap LLM Pre-Gate vs. Hydrogen (`20` Paired Seeds)
Before spending high-reasoning Neon quota, run a 20-seed paired check against **Hydrogen** (`17`M Cooperative + `10` duplicate Gremlin pairs = `20` games):
- Cooperative `17`M: `MAZ2` must beat Hydrogen by **`≥ +15` percentage points** (e.g., `≥ 15/20` vs `≤ 12/20`).
- Gremlin `10`M: `GAZ2` must win **`≥ 14/20` (`70%`)** duplicate games against Hydrogen.

### Stage 4: Final Boss Proof — Head-to-Head vs. Warmed-Up High-Reasoning **Neon**

#### 4A. Cooperative Paired Challenge (`17` Missions & `18` Missions, `N = 30` Unseen Seeds Each)
- **Seeds:** Fresh unseen block never used in training/val/Wave 8/Wave 9 (e.g., **`5001`–`5030`** for `17`M; **`5101`–`5130`** for `18`M).
- **Warm-Up Protocol for Neon (Fair, Strongest-Opponent Standard):**
  - First let Neon play **3 warm-up games** on disjoint seeds (`4901`–`4903`) using the strict zero-cheating CLI harness (`sim_cpp` `--play-new/view/act` — build a clean C++ Cooperative `--play-*` CLI mirroring `gremlin_az.cpp`'s `--pvp-*` CLI so Neon can submit whole turns via `--seq` in 1 tool call per turn, cutting token cost by 3×!).
  - After the 3 warm-up games, let Neon distill a persistent **"Playbook / Strategy Notes"** file that is provided to Neon at the start of every evaluation game (keeping per-game context fresh so context length stays lean while giving Neon full adapted mastery!).
- **Strict Zero-Cheating Symmetry:** Both Neon and `MAZ2` receive **identical `ObservableState`**. Verify `MAZ2` passes `100/100` hidden-deck permutation invariance checks on the exact evaluation build.
- **Statistical Proof Criteria (Superhuman Verified):**
  - Compute paired 2×2 contingency table (`both_win`, `bot_only`, `neon_only`, `both_lose`).
  - Run **two-sided exact McNemar's test** on discordant pairs (`bot_only` vs. `neon_only`) plus Wilson 95% confidence intervals.
  - **PASS:** `MAZ2` beats warmed-up Neon by **`≥ +15` percentage points** on `17`M (or `18`M) with **McNemar `p < 0.05`** (for example, `bot_only = 9, neon_only = 1` gives `p = 0.0215`; `bot_only = 10, neon_only = 1` gives `p = 0.0117`).

#### 4B. Balagan Gremlin Duplicate Match (`10` Missions, Synced `635d257` Rules, `N = 20` Seeds = `40` Games)
- **Seeds:** Fresh unseen block **`6001`–`6020`** (`forced_gremlin = (seed - 6001) % 4`, 5 games per Helper).
- **Warm-Up Protocol for Neon:** 2 warm-up duplicate pairs (`5901`–`5902`, 4 games: 2 as Team, 2 as Gremlin) with distilled Team & Gremlin strategy notes carried forward.
- **Duplicate Pairing (Cancels Seed Variance Completely!):**
  - On EVERY seed `s ∈ {6001..6020}`:
    - **Game `s-A`:** Warmed-up **Neon (Team Shabbat)** vs. **`GAZ2` (Gremlin)**
    - **Game `s-B`:** **`GAZ2` (Team Shabbat)** vs. Warmed-up **Neon (Gremlin)**
  - Score each duplicate seed `+1` for `GAZ2` (won both), `0` (split 1–1), or `-1` for Neon (Neon won both).
- **Statistical Proof Criteria (Superhuman Verified):**
  - **PASS:** `GAZ2` achieves **`≥ 65%` overall match score (`≥ 26/40`)**, beats Neon on **both** roles individually (`GAZ2` Team WR > Neon Team WR AND `GAZ2` Gremlin WR > Neon Gremlin WR), and wins the paired seed-level sign test at **`p < 0.05`**.
- **Anti-Exploitability Stress Test (Optional Gold Standard):**
  - Give Neon the transcripts of its first 10 games against `GAZ2` and explicitly prompt Neon to find and exploit any recurring habit of `GAZ2` in Games 11–20. True superhuman play holds **`≥ 60%`** even against an opponent actively trying to counter-strat it!

#### 4C. Real-World Family Calibration (Important Reminder!)
Keep our honest calibration rule from Wave 9: **bot strength tiers (`Fast / Balanced / Strong`) are simulation proxies, not measured human playtests.** Once `MAZ2` and `GAZ2` are superhuman, we should calibrate the webapp's `Fast / Balanced / Strong` presets explicitly against human table games (e.g., `Fast` = shallow search / soft temperature for ages 6+, `Balanced` = fun competitive match, `Strong` = full superhuman mode!).

---

## 7. Quick-Start Checklist for the Next Conversation

Run these exact commands on Turn 1 of the next session to orient cleanly:

```bash
cd /home/antigravity/JoshCooper417/Shabbat-game
git status --short -b && git log -n 5 --oneline
make -C sim_cpp all && make -C sim_cpp test
./sim_cpp/build/shabbat_gremlin_az --test
npm test
```

### Ordered Milestones for the Next Session
1. **Milestone 0 — Parity & Curriculum Lock:**
   - Sync `sim_cpp/src/gremlin_az.cpp` to `src/engine/gremlin.ts` commit `635d257` (instant 5-Blocked win + non-Blocked targeting) and create `sim/tests/gremlin_ts_parity_golden.json` verified bit-for-bit.
   - Update `sim_cpp/src/ruleset.hpp` + `sim_cpp/src/trainer.cpp` so Cooperative trains across `14..18` Missions (heavy weight on `16..18`M).
   - Add a clean `--play-new/view/act` batch-turn CLI to `sim_cpp/src/lab_main.cpp` for token-efficient Cooperative Neon games.
2. **Milestone 1 — Architecture & Feature Upgrade (`MAZ2` & `GAZ2`):**
   - Implement Spatial 3×3 Grid-Graph ResNet + Global FiLM (C++ AVX-512) OR Entity Transformer (PyTorch GPU + C++ self-play actors), exact Bayesian remaining-deck features, and KataGo-style auxiliary + Gremlin-hand belief heads.
   - Pass finite-difference gradient checks (`< 2e-4`), `100/100` zero-cheating permutation invariance, and `400/400` 72-card conservation tests.
3. **Milestone 2 — Superhuman Training Runs:**
   - Train `MAZ2` (Gumbel AlphaZero + Playout Cap Randomization + EMA + `50K+` games across `14..18`M).
   - Train `GAZ2` (League/Fictitious Self-Play + Exploiters + `40K+` games under `635d257` rules across `8..12`M).
4. **Milestone 3 — Offline CPU & Oracle Validation (Stages 1–2):**
   - Verify `MAZ2` crushes `MAZ1` on `300` unseen seeds (`15/16/17/18`M) and closes `≥ 85%` of the gap to the Cheating Oracle.
   - Verify `GAZ2` crushes `GAZ1` (`≥ 75%` duplicate score across `200` seed pairs) and re-verify `8/9/10/11` Mission balance under `635d257` instant 5-Blocked rules.
5. **Milestone 4 — Superhuman vs. Warmed-Up Neon Proof (Stages 3–4):**
   - Clear Hydrogen pre-gate (Stage 3), then execute the full warmed-up Neon paired evaluation (`30` paired seeds Cooperative `17`M/`18`M + `20` duplicate pairs Gremlin `10`M) with exact McNemar's `p < 0.05` and full transcripts saved under `sim/runs/wave10/`.
6. **Milestone 5 — Ship Upgraded AI to Live Webapp:**
   - Export quantized Int8 weights (`MAZ2`/`GAZ2`) and optionally compile `sim_cpp` to WebAssembly SIMD (`src/ai/aiWorker.ts`), pass Vitest parity + anti-cheat + `42/42` Playwright E2E, and deploy to `main` / GitHub Pages.
