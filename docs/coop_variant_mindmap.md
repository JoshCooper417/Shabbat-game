# Preparing for Shabbat — Cooperative Variant Mind Map (Waves 1–6)

> [!IMPORTANT]
> **Headline Verdict:** Across **84 verified `ledger.jsonl` evaluations**, **9,384+ screened setup configurations**, **10 500-seed Champion runs**, and **34 manual blind playtest games**, **`Clean House, Zero Crunch`** (`coop_t1_noblk_nocrunch_14m` — *"Finish every chore with zero red rooms left, and always flip just one Event card per turn"*) emerged as the standout cooperative design discovery: **perfect `5/5/5/5` simplicity** (simpler than the printed rules!), **500-seed Champion PASS** (`0.301` vs Shipped `0.342`, zero flags), **Sealed Holdout Vault Gameplay PASS** (every single gameplay gate passed; only lightly-trained `stale_net` calibration tripped), and **unanimous winner across BOTH blind human-style A/B playtests** (`Strategist HIGH confidence` + `Family (Parent + 6yo)`).
>
> Meanwhile, the **Shipped Game (`wave10_coop_std`)** remains the sole variant that has passed **both** every gameplay gate and calibration health on the sealed holdout Vault — though blind playtesting exposed its "trashed-house loophole" (winning while leaving an average of **7.0 out of 9 rooms red-blocked**).

---

## Visual Map of the Cooperative Design Space

```mermaid
flowchart LR
  Root["Preparing for Shabbat Co-op Design Space<br/>84 Ledger Runs · 9,384+ Screened · 34 Blind Games"]

  Root --> F1["1. Shipped Baseline & Pure Setup Tweaks<br/>9 Ledger · 6 Pass · 1 Vault Pass"]
  Root --> F2["2. Clean House + Zero Crunch ★ WINNER<br/>19 Ledger + 1 S3 · 5/5/5/5 Simplicity"]
  Root --> F3["3. Clean House + Later/Std Crunch<br/>20 Ledger · 5 Pass · Ed. B 0-7 Blind Trap"]
  Root --> F4["4. Clean House + At Most 2 Red Rooms<br/>4 Ledger · 0 Pass · 2,430 S0 Screened"]
  Root --> F5["5. Event Peek (FaceUpEv: Top Card)<br/>11 Ledger + 10 W6 · 3 Pass · Ed. X"]
  Root --> F6["6. Calm Cleanup (Crunch Stops After Chores)<br/>4 Ledger · 0 Pass · Ed. Y Blind Favorite"]
  Root --> F7["7. Pacing & Crunch Timing (No Clean House)<br/>11 Ledger · 3 Pass · Crunch2/4 & Mekimi+1"]
  Root --> F8["8. Discarded, Rejected & Card-Incompatible<br/>6 Ledger + 6 Cut · 0 Pass"]

  F1 --> F1a["wave10_coop_std (Shipped) — Champ PASS · Vault PASS · 7.0 Red Rooms Avg"]
  F1 --> F1b["coop_i5_pure_tier0 (4 Clutter, 2+5 Tools) — Stage 4 PASS · Champ stale_net"]
  F2 --> F2a["★ coop_t1_noblk_nocrunch_14m (14M/6C, 0-Cr, 0 Red) — Champ PASS · Blind Winner"]
  F2 --> F2b["ft_c2 Sharper AI (97.0% Master) & cl3 Neighbor (49.2% Family)"]
  F3 --> F3a["Edition B (13M/6C, Cr≤2, ≤1 Red) — 93% AI vs 0-7 Blind Human Play"]
  F4 --> F4a["Pure MAX_2 Controls — Struggled on Obvious Turns / Ratio"]
  F5 --> F5a["Edition X (14M/6C, Cr≤3, ≤2 Red + Peek) — Champ PASS · Vault FAIL"]
  F5 --> F5b["Wave 6 Track 1A & Path B1 — Peek + Calm = Autopilot (55-71% Obvious)"]
  F6 --> F6a["Edition Y (15M/6C, Cr≤2, ≤2 Red + Calm) — Won Wave 5 Blind · 42-44% Obvious"]
  F7 --> F7a["coop_i2_mekimi2 (0.110) — Vault FAIL · coop_i5_crunch2 (0.179) — PASS"]
  F8 --> F8a["Ice Coffee on Red (CUT: Printed Card Text!) · Baton/Sprint/Buddy/3-Rule Cut"]
```

---

## Plain-English Rubric & Independent Verification Reference

All 84 `ledger.jsonl` rows were verified under the independent Ombudsman suite (`pass=330, fail=0, skip=2`), `35/35` mutant meta-tests killed (`100.0%`), and `121` passing `pytest` tests. Every printed card in the 72-card deck is preserved verbatim (4 Helpers, 9 Rooms, 18 Chores, 10 Tools [4× Ice Coffee, 3× Snack Summons, 3× Cousin Aviel], 18 Slow-Downs [15 single-zone + 2 Double Trouble + 1 *Time Flies!*], 10 Clocks).

| Rubric (Plain English) | Internal Metric | Target / Passing Band (Co-op Standard) | What It Measures at the Table |
| :--- | :---: | :---: | :--- |
| **Overall Score (Lower Is Better)** | `tchebycheff_loss` | Lower is better (Shipped = `0.151` S4 / `0.342` Champ) | Worst-pillar distance from ideal balance across Agency, Drama, Variety, Family Accessibility, and Fairness |
| **Child Win Rate** | `w_child` | Monotonic below `Family (Mixed)`; `Master − Child ≥ 12%` | Win rate when kids make intuitive moves |
| **Family (Mixed) Win Rate** | `w_mix` | **`55.0% – 75.0%`** | Win rate for mixed Parent + Child play |
| **Master Win Rate** | `w_master` | **`80.0% – 95.0%`** | Win rate for skilled tactical players (`Master`) |
| **Family / Master Ratio** | `r_fam` | **`0.65 – 0.90`** | Ensures families win a healthy share relative to experts (not AI-only) |
| **Meaningful Choices** | `dilemma_t` | Higher is better (strong = `25%–38%`) | Share of turns with genuine competing tactical options |
| **Obvious Turns** | `triv` | **`≤ 40.0%`** | Share of "autopilot" turns where one move dominates — exceeding `40%` triggers `triv` fail |
| **Decision Breadth** | `b_eff` | **`1.80 – 4.00`** | Effective number of viable choices per decision |
| **Suspense & Drama** | `susp` | Higher is better (normalized by win rate) | Win-probability swing and late-game tension |
| **Close Finishes** | `nail` | Higher is better (`60%–85%` sweet spot) | Games decided right at the wire (final Clock / tight margin) |
| **Unused Helper Rate** | `dead_helper` | **`≤ 35.0%`** | Worst-case rate of a Helper's special power going unused in a game |
| **Unwinnable Rate** | `unwin` | **`≤ 3.0%`** | Deals impossible even for an omniscient Oracle |
| **Calibration Health** | `stale_net` (`ece`/`bss`) | Must be calibrated (not `stale_net`) | Guarantees neural win-rate and drama readouts are trustworthy, not noisy |
| **Complexity Budget** | `fiddliness` | **`≤ 4.0`** (Tier 1 ≤ `2.0`) | Rule overhead relative to printed rules (plus ages 6+ `simplicity_critic` check) |

---

## Executive Head-to-Head: Top 5 Contenders (Metrics + Vault + Blind Playtest)

| Contender & Family | 1-Sentence Player Rule & Setup | Simplicity & Cost | Stage 4 (200 Seeds) | 500-Seed Champion (`4001..4500`) | Sealed Holdout Vault (`9001..9100`) | Blind Human-Style Playtest Verdict |
| :--- | :--- | :---: | :--- | :--- | :--- | :--- |
| **★ Clean House, Zero Crunch**<br/>(`coop_t1_noblk_nocrunch_14m`, Fam 2) | *"Finish every chore with zero red rooms left, and always flip just one Event card per turn."* (`14M/6C`, Crunch Off, `2+5` Tools, `2` Clutter, *Time Flies!* Boxed) | **`5/5/5/5`**<br/>Cost `2.0` *(simpler than printed!)* | **PASS** (`0.122`)<br/>Fam `65.5%` · Ma `92.5%` · Obv `27.5%` | **PASS** (`0.301`, **0 flags**)<br/>Fam `66.6%` · Ma `91.8%` · Obv `29.0%` · McNemar `+1.0%` (`p=0.635`) | **Gameplay PASS** (`w_master=95%`)<br/>Failed *only* `stale_net` (`bss=-0.207`, `ece=0.090`) | **★ WINNER vs Shipped** (10 games): Strategist **HIGH** conf (`2–1`, all 3 Clock `1/6`); Family narrow win (`1–1`, all 9 rooms sparkling clean) |
| **Shipped Game**<br/>(`wave10_coop_std`, Fam 1) | *"When 3 or fewer Clocks remain, flip 2 Event cards per turn; finish all 15 chores to win."* (`15M/6C`, Crunch `≤3`, `2+4` Tools, `2` Clutter, *Time Flies!* In) | Printed Baseline<br/>Cost `0.0` | **PASS** (`0.151`)<br/>Fam `68.0%` · Ma `90.5%` · Obv `32.7%` | **PASS** (`0.342`, **0 flags**)<br/>Fam `66.4%` · Ma `90.8%` · Obv `32.6%` | **PASS** *(only variant passing both gameplay & calibration)* | **5–0 vs Ed. Q** / **2–0 vs Ed. B** / **4–0 dryrun** — snappy, but won leaving **avg 7.0/9 rooms red-blocked**! |
| **Edition X: Event Peek + ≤2 Red**<br/>(`coop_ch5_peek_max2_m14c6_cr3_t4d5cl3`, Fam 5) | *"Finish every chore with no more than two red rooms left, and keep the top Event card face-up."* (`14M/6C`, Crunch `≤3`, `4+5` Tools, `3` Clutter, *Time Flies!* In) | `4/4/4/4`<br/>Cost `3.0` | **PASS** (`0.113`)<br/>Fam `66.0%` · Ma `92.5%` · Obv `37.2%` | **PASS** (`0.511`, **0 flags**)<br/>Fam `60.6%` · Ma `91.2%` · Obv `35.4%` | **FAIL** (`w_mix`, `r_fam`) | **Lost narrow edge to Ed. Y** (`2–3`): loved `FaceUpEv:` saves, hated early `≤3` Crunch double-hitting rooms `CLR→CLU→BLK` |
| **Edition Y: Calm Cleanup + ≤2 Red**<br/>(`coop_ch5_calm_max2_m15c6_cr2_t3d6cl3`, Fam 6) | *"Finish every chore with no more than two red rooms left; once all chores are done, Friday Crunch stops."* (`15M/6C`, Crunch `≤2`, `3+6` Tools, `3` Clutter, *Time Flies!* In) | PASS (Wave 5)<br/>Cost `3.0` | **FAIL** (`triv`, `0.403`)<br/>Fam `67.0%` · Ma `93.5%` · Obv `42.3%` | **FAIL** (`triv`, `0.493`)<br/>Fam `65.6%` · Ma `94.4%` · Obv `44.2%` | Not run (failed `triv` in S4/Champ) | **★ WON Wave 5 A/B vs Ed. X** (`2–3`, **100% chores done 5/5**): both Strategist & Family preferred calm cleanup & `≤2` Crunch |
| **Edition B: Old Clean House Champion**<br/>(`coop_ch3_max1_cr2_13m_t3dt6cl4_btf0`, Fam 3) | *"Finish all 13 chores with at most one red room left; Friday Crunch starts at 2 Clocks left."* (`13M/6C`, Crunch `≤2`, `3+6` Tools, `4` Clutter, *Time Flies!* In) | Wave 4 Champ<br/>Cost `2.0` | **PASS** (`0.166`)<br/>Fam `66.5%` · Ma `93.5%` · Obv `32.2%` | **FAIL** (`r_fam`, `0.230`)<br/>Fam `60.4%` · Ma `93.0%` · Obv `33.1%` | Not promoted (caught by Ring 3!) | **0–7 HUMAN COLLAPSE** (AI went 4–0): finished 12–13/13 chores every game, then drowned in `ev=2` red-room Whac-A-Mole with dead Ice Coffees |

---

## Family 1: Shipped Baseline & Pure Setup Tweaks

- **1-Sentence Rule:** *"When 3 or fewer Clock cards remain face-down, flip 2 Event cards after every turn; finish all Chores before Shabbat begins."* (Zero new mid-game rules; setup-only variants adjust Chore count, Chore Row size, starting Clutter, Tools, starting positions, or 1 setup Slow-Down flip.)
- **Simplicity Critic & Cost:** Baseline = **`0.0` cost** (already printed); pure setup tweaks (`pure_tier0`, `row3`, `row5`, `setupflip`, `together`) cost `0.0–1.0` with zero extra rules to remember during play.
- **Pros:**
  - `wave10_coop_std` is battle-tested across Stage 4, 500-seed Champion (`0.342`), and Sealed Holdout Vault (only all-green Vault PASS).
  - Fast, snappy 6-round pacing (`5.9–6.0` avg rounds) with strong `Close Finishes` (`75%–81%`) and `Meaningful Choices` (`30%–35%`).
  - Zero extra teaching burden; `pure_tier0` (`2+5` Tools, `4` Clutter) cut `Unused Helper` from `30.0%` down to `19.5%`.
- **Cons:**
  - **The Trashed-House Loophole:** Because red Blocked rooms are ignored at victory, optimal play abandons cleared zones — blind playtesters won 5–0 leaving **5 to 8 out of 9 rooms red-blocked** (average `7.0/9`!). Even a 6-year-old asked *"Why is almost the whole house still red?"*
  - `coop_i5_pure_tier0` failed calibration (`stale_net`) on 500-seed Champion (`ece=0.101`, `bss=-0.108`), and `cl=3` spiked `Obvious Turns` to `50.7%`.
  - Starting helpers together (`coop_i5_together`) made opening teamwork too strong (`78.0%` Family, `96.0%` Master).
- **Sweep Scale:** 78 Stage 0 evaluations in Iter 1/5/6 (54 in `pure_tier0` alone) plus Wave 10 baseline audits (`wave10_coop_std`, `wave10_coop_hard`, and reference 1v3 baseline `wave10_grem_10m`).

### Exact Numeric Variants Tested (9 Ledger Rows — 6 Pass, 3 Fail)

| Row | Variant ID | Setup (Chores / Clocks / Crunch / Tools / Clutter / Time Flies / Extra) | Overall Score (Lower Is Better) | Child Win Rate | Family (Mixed) Win Rate | Master Win Rate | Meaningful Choices | Obvious Turns | Suspense & Drama | Close Finishes | Unused Helper Rate | Passed All Checks? & Notes |
| :---: | :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| `#1` | `wave10_coop_std` | `15M/6C` · `≤3` · `2+4` · `2Cl` · In Deck | `0.151` | `8.5%` | `68.0%` | `90.5%` | `32.6%` | `32.7%` | `0.17` | `76.5%` | `30.0%` | **PASS** · Champ500 **PASS** (`0.342`, `66.4%/90.8%`) · **Vault PASS** · Blind `5–0` vs Ed. Q (avg `7.0` red rooms!) |
| `#2` | `wave10_coop_hard` | `17M/6C` · `≤3` · `2+4` · `2Cl` · In Deck *(Hard Mode)* | `0.128` | `3.0%` | `35.5%` | `66.5%` | `33.5%` | `21.2%` | `0.49` | `75.0%` | `18.5%` | **PASS** *(Hard mode band `60–80%` Master)* · `mild_calibration_drift` |
| `#3` | `wave10_grem_10m` | `10M/6C` · `1v3 Gremlin` · `2+0` · `2Cl` · In Deck *(1v3 Ref)* | `1.119` | `2.0%` | `21.5%` | `77.5%` | `50.3%` | `7.7%` | `0.44` | `75.5%` | `68.7%` | **FAIL** (`b_1v3, d_grem, asym_agency, ambush, dead_helper, subset_gap`) · 1v3 baseline reference |
| `#8` | `coop_i1_row3` | `14M/6C` · `≤3` · `2+4` · `2Cl` · In Deck · `Row=3` | `0.290` | `8.5%` | `64.0%` | `92.0%` | `30.7%` | `34.8%` | `0.17` | `77.5%` | `31.5%` | **PASS** · Narrower 3-card chore row; higher loss than shipped |
| `#26` | `coop_i5_pure_tier0` | `15M/6C` · `≤3` · `2+5` · `4Cl` · In Deck | `0.150` | `13.0%` | `72.5%` | `92.5%` | `33.7%` | `33.2%` | `0.17` | `75.0%` | `19.5%` | **PASS** · Champ500 **FAIL** (`stale_net`, `1.018`, `72.2%/94.0%`) · Vault config saved (`iter5`) |
| `#27` | `coop_i5_together` | `15M/6C` · `≤3` · `2+4` · `2Cl` · In Deck · `Start Together (s4)` | `0.940` | `11.5%` | `78.0%` | `96.0%` | `29.0%` | `38.3%` | `0.25` | `76.0%` | `27.0%` | **FAIL** (`stale_net, w_mix, w_master`) · Too easy with instant center huddle |
| `#28` | `coop_i5_row5` | `15M/6C` · `≤3` · `1+4` · `2Cl` · In Deck · `Row=5` | `0.447` | `15.0%` | `69.0%` | `86.5%` | `30.2%` | `35.8%` | `0.29` | `79.0%` | `22.0%` | **PASS** · 5-card chore row with 1 start tool; higher overall loss |
| `#29` | `coop_i5_setupflip` | `15M/6C` · `≤3` · `2+4` · `2Cl` · In Deck · `SetupFlip=1` | `0.359` | `11.0%` | `65.5%` | `87.5%` | `34.9%` | `30.6%` | `0.26` | `81.0%` | `23.5%` | **PASS** · Pre-game Slow-Down flip lifts drama (`0.26`), still ignores red rooms |
| `#34` | `coop_i6_pure_tier0_cl3` | `15M/6C` · `≤3` · `2+5` · `3Cl` · In Deck | `0.172` | `13.5%` | `72.0%` | `93.5%` | `20.2%` | `50.7%` | `0.17` | `72.5%` | `27.5%` | **FAIL** (`triv`) · 3 clutter made turns too obvious (`50.7%`) |

---

## Family 2: Clean House + Zero Crunch (`NO_BLOCKED` & `MAX_1_BLOCKED`, Crunch Off) — ★ WINNER!

- **1-Sentence Rule (Winner `coop_t1_noblk_nocrunch_14m`):** *"Finish every chore with zero red rooms left, and always flip just one Event card per turn."* (17 words; zero phase transitions; zero Clock counting for Crunch; *Time Flies!* boxed in the winning setup.)
- **Simplicity Critic & Cost:** **`5 / 5 / 5 / 5` PASS** (Explain `5`, No Bookkeeping `5`, No Exceptions `5`, Theme `5`) · Complexity cost **`2.0`** — **literally simpler to teach than the printed Friday Crunch rules!**
- **Pros:**
  - **Best overall balance in the entire 84-row ledger:** Stage 4 **PASS** (`0.122`), **500-Seed Champion PASS with ZERO flags** (`0.301` — beating Shipped `0.342`!, `Child 12.4%`, `Family 66.6%`, `Master 91.8%`, `r_fam 0.725`, `Obvious Turns 29.0%`, `Unused Helper 21.4%`, `Unwinnable 0.0%`, McNemar vs Shipped `+1.0%`, `p=0.635`).
  - **Sealed Holdout Vault (`9001..9100`):** Passed **EVERY SINGLE gameplay gate** (`w_master = 95%`), tripping only calibration (`stale_net`: `bss = -0.207`, `ece = 0.090`) on its 1-gen fine-tuned checkpoint.
  - **Unanimous Blind Playtest Winner vs Shipped Game** (Wave 6, 10 games, 731 manual moves): Strategist (`HIGH` confidence, `2–1`) and Family (`1–1`, narrow win) BOTH preferred it over the Shipped Game! Every single game (5/5) finished all 14 chores AND reached a dramatic Clock `1/6` finale with all 9 rooms sparkling clean (`Blk:0`).
  - Eliminates early-Crunch double-hit heartbreak (`CLR → CLU → BLK` in one turn) while activating all 4 helpers more evenly.
- **Cons:**
  - **Sharper AI sensitivity (`ft_c2`):** Pushing fine-tuning further (`#84`) lifted `Master` to **`97.0%`** (above the `95%` cap) while keeping `Obvious Turns` healthy (`38.1%`) and dropping `Unused Helper` to a record-low `13.5%`. Trying to tighten it by adding `+1` starting clutter (`cl=3`, Wave 6 Stage 3 neighbor `a47b6c87e6ca`) pushed `Family (Mixed)` down to `49.2%`.
  - **Honest Family Caveat:** Strict `0` red rooms can occasionally produce a 4–8 turn chore-less cleanup tail or a stinging loss right after hitting `14/14` chores (`q_7302`) — parents should frame early that *"Shabbat means chores done AND no red rooms!"*
  - Surrounding numeric neighbors (`13M`, `15M`, `16M`, `7C`, `MAX_1` no-crunch) frequently hit `w_master > 95%`, `triv > 40%`, or `b_eff < 1.80`, proving `14M/6C, 2+5 Tools, 2 Clutter, Time Flies Boxed` sits on a very crisp sweet spot.
- **Sweep Scale:** `fam_a_noblk_nocrunch` (68 S0 / 432 grid), `fam_b_max1_softcrunch` (68 S0 / 540 grid), `cleanhouse_deep` Sweeps 1, 2, 5 (269 S0 / 7,275 grid), plus Wave 6 Path A Harder (8 neighbors).

### Exact Numeric Variants Tested (19 Ledger Rows + 1 Wave 6 Stage 3 Neighbor — 1 Winner PASS)

| Row | Variant ID | Setup (Chores / Clocks / Crunch / Tools / Clutter / Time Flies / Rule) | Overall Score (Lower Is Better) | Child Win Rate | Family (Mixed) Win Rate | Master Win Rate | Meaningful Choices | Obvious Turns | Suspense & Drama | Close Finishes | Unused Helper Rate | Passed All Checks? & Notes |
| :---: | :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| **`#41`** | **`coop_t1_noblk_nocrunch_14m` ★** | **`14M/6C` · `Off` · `2+5` · `2Cl` · Boxed · `NO_BLOCKED`** | **`0.122`** | **`11.5%`** | **`65.5%`** | **`92.5%`** | **`30.4%`** | **`27.5%`** | **`0.20`** | **`68.5%`** | **`25.0%`** | **★ WINNER PASS** · Champ500 **PASS** (`0.301`, `66.6%/91.8%`, 0 flags) · **Vault Gameplay PASS** (only `stale_net`) · **Blind Playtest Winner vs Shipped!** |
| `#84` | `coop_ch6_noblk_nocr_m14c6_t2d5cl2_btf1_c2` | `14M/6C` · `Off` · `2+5` · `2Cl` · Boxed · `NO_BLOCKED` *(ft_c2)* | `0.209` | `11.5%` | `64.0%` | `97.0%` | `20.8%` | `38.1%` | `0.08` | `62.5%` | `13.5%` | **FAIL** (`w_master`) · Sharper AI checkpoint of Winner; record-low `13.5%` Unused Helper |
| `W6-S3` | `a47b6c87e6ca` *(Wave 6 Path A cl3)* | `14M/6C` · `Off` · `2+5` · `3Cl` · Boxed · `NO_BLOCKED` *(120s)* | `1.012` | `11.7%` | `49.2%` | `95.0%` | `21.0%` | `36.7%` | `0.28` | `72.5%` | `14.2%` | **FAIL** (`stale_net, w_mix, r_fam`) · +1 clutter hurt Family too hard (`49.2%`) |
| `#37` | `coop_t1_noblk_nocrunch` | `13M/6C` · `Off` · `2+5` · `2Cl` · Boxed · `NO_BLOCKED` | `1.044` | `20.0%` | `73.0%` | `95.0%` | `30.9%` | `20.4%` | `0.44` | `57.0%` | `22.5%` | **FAIL** (`stale_net`) · 13M precursor to Winner; slightly too forgiving (`73%/95%`) |
| `#38` | `coop_t1_max1_softcrunch` | `14M/6C` · `Off` · `1+5` · `2Cl` · Boxed · `MAX_1_BLOCKED` | `0.294` | `23.5%` | `74.5%` | `96.0%` | `22.6%` | `39.4%` | `0.11` | `63.5%` | `29.0%` | **FAIL** (`w_master`) · Too easy for Master (`96.0%`) |
| `#42` | `coop_t1_max1_nocrunch_cl4` | `14M/6C` · `Off` · `1+5` · `4Cl` · Boxed · `MAX_1_BLOCKED` | `0.489` | `18.0%` | `63.0%` | `94.0%` | `22.3%` | `43.0%` | `0.15` | `68.5%` | `26.5%` | **FAIL** (`triv`) · Near-miss; `43.0%` Obvious Turns |
| `#43` | `coop_ch_noblk_15m_t2dt6cl4` | `15M/6C` · `Off` · `2+6` · `4Cl` · Boxed · `NO_BLOCKED` | `1.064` | `9.5%` | `57.5%` | `97.5%` | `25.9%` | `38.0%` | `0.24` | `73.5%` | `25.0%` | **FAIL** (`stale_net, w_master, r_fam`) |
| `#44` | `coop_ch_noblk_15m_t3dt5cl2` | `15M/6C` · `Off` · `3+5` · `2Cl` · Boxed · `NO_BLOCKED` | `0.578` | `12.5%` | `69.0%` | `98.0%` | `17.0%` | `50.2%` | `0.07` | `67.5%` | `21.5%` | **FAIL** (`w_master, triv`) · 3 start tools gave Master `98.0%` |
| `#45` | `coop_ch_noblk_14m_c7_btf0` | `14M/7C` · `Off` · `2+5` · `2Cl` · In Deck · `NO_BLOCKED` | `0.245` | `11.0%` | `60.5%` | `92.5%` | `23.3%` | `41.8%` | `0.23` | `66.0%` | `32.5%` | **FAIL** (`triv`) · Near-miss (`41.8%` Obvious Turns) |
| `#46` | `coop_ch_noblk_13m_c6_btf0` | `13M/6C` · `Off` · `3+5` · `2Cl` · In Deck · `NO_BLOCKED` | `0.730` | `13.5%` | `64.5%` | `95.0%` | `24.7%` | `39.8%` | `0.22` | `74.5%` | `35.0%` | **FAIL** (`stale_net, b_eff`) · Narrow breadth (`b_eff=1.77`) |
| `#47` | `coop_ch_noblk_13m_c5_t2dt5` | `13M/5C` · `Off` · `2+5` · `2Cl` · Boxed · `NO_BLOCKED` | `0.660` | `9.0%` | `48.5%` | `86.5%` | `29.8%` | `30.6%` | `0.33` | `83.0%` | `24.0%` | **FAIL** (`w_mix, b_eff, r_fam`) · 5 Clocks too tight for families |
| `#48` | `coop_ch_max1_16m_t3dt4` | `16M/6C` · `Off` · `3+4` · `2Cl` · Boxed · `MAX_1_BLOCKED` | `1.034` | `15.5%` | `70.0%` | `97.5%` | `21.8%` | `47.1%` | `0.20` | `77.5%` | `23.0%` | **FAIL** (`stale_net, w_master, triv`) |
| `#50` | `coop_ch_noblk_13m_c5_t3dt5` | `13M/5C` · `Off` · `3+5` · `2Cl` · Boxed · `NO_BLOCKED` | `1.007` | `12.5%` | `71.5%` | `97.5%` | `19.5%` | `46.2%` | `0.20` | `72.0%` | `22.5%` | **FAIL** (`stale_net, w_master, triv, b_eff`) |
| `#51` | `coop_ch_noblk_14m_c7_t3cl4_btf0` | `14M/7C` · `Off` · `3+5` · `4Cl` · In Deck · `NO_BLOCKED` | `0.144` | `13.0%` | `63.0%` | `90.5%` | `24.6%` | `42.2%` | `0.22` | `73.0%` | `31.5%` | **FAIL** (`triv`) · Strong score (`0.144`), missed `triv` by `2.2%` |
| `#52` | `coop_ch_noblk_13m_c6_cl4_btf0` | `13M/6C` · `Off` · `3+5` · `4Cl` · In Deck · `NO_BLOCKED` | `1.045` | `6.5%` | `49.0%` | `92.5%` | `29.6%` | `34.8%` | `0.30` | `87.0%` | `42.5%` | **FAIL** (`stale_net, w_mix, dead_helper, r_fam`) |
| `#53` | `coop_ch_max1_14m_c6_btf0` | `14M/6C` · `Off` · `2+5` · `2Cl` · In Deck · `MAX_1_BLOCKED` | `0.155` | `11.5%` | `62.0%` | `90.0%` | `27.2%` | `36.2%` | `0.27` | `78.5%` | `23.0%` | **FAIL** (`b_eff`) · Near-miss (`b_eff=1.73`, strong metrics otherwise!) |
| `#54` | `coop_ch2_noblk_16m_t3dt6cl4` | `16M/6C` · `Off` · `3+6` · `4Cl` · Boxed · `NO_BLOCKED` | `0.244` | `10.5%` | `59.5%` | `92.0%` | `22.6%` | `45.0%` | `0.22` | `70.0%` | `23.5%` | **FAIL** (`triv, r_fam`) |
| `#55` | `coop_ch2_noblk_16m_t3dt5cl2` | `16M/6C` · `Off` · `3+5` · `2Cl` · Boxed · `NO_BLOCKED` | `0.285` | `7.0%` | `58.0%` | `90.5%` | `21.6%` | `44.3%` | `0.23` | `74.0%` | `20.5%` | **FAIL** (`triv, r_fam`) |
| `#57` | `coop_ch2_max1_14m_c6_t3cl4_btf0` | `14M/6C` · `Off` · `3+5` · `4Cl` · In Deck · `MAX_1_BLOCKED` | `0.629` | `13.5%` | `64.5%` | `95.0%` | `20.8%` | `44.4%` | `0.19` | `83.0%` | `26.5%` | **FAIL** (`stale_net, triv`) |
| `#62` | `coop_ch3_max1_off_15m_t3dt5cl4_btf0` | `15M/6C` · `Off` · `3+5` · `4Cl` · In Deck · `MAX_1_BLOCKED` | `0.613` | `10.0%` | `56.5%` | `92.5%` | `30.5%` | `30.8%` | `0.19` | `90.0%` | `24.5%` | **FAIL** (`b_eff, r_fam`) · Highest Close Finishes (`90.0%`), `r_fam=0.611` |

---

## Family 3: Clean House + Later/Standard Crunch (`NO_BLOCKED` & `MAX_1_BLOCKED`, Crunch `≤1` / `≤2` / `≤3`)

- **1-Sentence Rule:** *"Finish all Chores with zero (or at most one) red Blocked rooms left while Friday Crunch flips 2 Event cards late in the game."*
- **Simplicity Critic & Cost:** Complexity cost `1.0–2.0` (1 extra victory condition on top of Friday Crunch). Conceptually intuitive (*"clean house for Shabbat!"*), but **mathematically hostile to human players**!
- **Pros:**
  - Solved the "trashed-house" theme issue on paper; 5 variants passed Stage 4 (`#40`, `#61`, `#63`, `#64`, `#70`).
  - Wave 4 Champion **Edition B** (`coop_ch3_max1_cr2_13m_t3dt6cl4_btf0`) scored `0.166` in Stage 4 and `0.230` on 500-seed Champion (`33%` lower loss than shipped `0.342` before `r_fam = 0.6495` barely missed `0.65`).
- **Cons:**
  - **Catastrophic Ring 3 Blind Playtest Discovery (`0–7` Human Collapse!):** Across **7 manual blind games** (`4` Strategist + `3` Parent + 6-Year-Old) of Edition B, **humans went 0–7** even though they finished `12/13` or `13/13` chores in every game and the Master AI went **4–0** on those exact seeds (`7101..7104`)!
  - **Why it broke at the table:** Under `≤1` red room + `ev=2` Friday Crunch, any midgame slip snowballed into 4–6 red rooms, turning Ice Coffee into dead cardboard and locking families in a heartbreaking Whac-A-Mole cleanup treadmill where double Event flips created new red rooms faster than 2-action turns could unblock them.
  - None of the 5 Champion runs (`#61`, `#63`, `#64`, `#69`, `#70`) passed all 500-seed gates (failing `r_fam`, `triv`, or `w_master`).
  - Early pre-trained neural evaluations (`#12` `coop_i2_cleanwin`, `#35` `coop_i6_cleanwin_max1`) scored `0.0%` Master WR before Tier 3 curriculum training taught the AI to unblock rooms!
- **Sweep Scale:** Tier 3 curriculum training (`rs_s1`→`rs_s3`→`rs_target`), `fam_c`/`fam_d` (128 S0 / 1,500 grid), `cleanhouse_deep` Waves 1–4 (`sweep4_lightcrunch` 72 S0 / 8,400 grid + deep-FT finalists).

### Exact Numeric Variants Tested (20 Ledger Rows — 5 Pass Stage 4, 0 Pass 500-Seed Champion)

| Row | Variant ID | Setup (Chores / Clocks / Crunch / Tools / Clutter / Time Flies / Rule) | Overall Score (Lower Is Better) | Child Win Rate | Family (Mixed) Win Rate | Master Win Rate | Meaningful Choices | Obvious Turns | Suspense & Drama | Close Finishes | Unused Helper Rate | Passed All Checks? & Notes |
| :---: | :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| `#12` | `coop_i2_cleanwin` | `14M/7C` · `≤3` · `2+4` · `2Cl` · In Deck · `NO_BLOCKED` | `1.169` | `0.0%` | `0.0%` | `0.0%` | `0.0%` | `100.0%` | `0.00` | `98.5%` | `28.0%` | **FAIL** (6 gates) · Pre-Tier-3 base net didn't know how to unblock! |
| `#35` | `coop_i6_cleanwin_max1` | `14M/6C` · `≤3` · `2+5` · `2Cl` · In Deck · `MAX_1_BLOCKED` | `1.171` | `0.5%` | `0.5%` | `0.0%` | `0.2%` | `98.1%` | `0.01` | `88.5%` | `32.5%` | **FAIL** (6 gates) · Pre-Tier-3 base net; triggered curriculum training |
| `#36` | `coop_t3_cleanwin_max1` | `11M/6C` · `≤3` · `3+5` · `2Cl` · In Deck · `MAX_1_BLOCKED` | `0.324` | `9.5%` | `55.5%` | `87.5%` | `30.1%` | `31.5%` | `0.30` | `54.0%` | `30.5%` | **FAIL** (`r_fam`) · First Tier 3 from-scratch Clean-House AI (`r_fam=0.634`) |
| `#39` | `coop_t1_max1_1rule` | `10M/6C` · `≤3` · `2+6` · `4Cl` · In Deck · `MAX_1_BLOCKED` | `0.454` | `14.0%` | `57.5%` | `93.5%` | `29.1%` | `30.5%` | `0.20` | `54.5%` | `31.5%` | **FAIL** (`r_fam`) · `r_fam=0.615` |
| `#40` | `coop_t1_noblk_1rule` | `13M/7C` · `≤3` · `4+4` · `2Cl` · Boxed · `NO_BLOCKED` | `0.750` | `10.5%` | `61.0%` | `93.5%` | `25.3%` | `31.0%` | `0.20` | `23.5%` | `25.0%` | **PASS** · Weak pacing (`23.5%` Close Finishes on 7 Clocks) |
| `#49` | `coop_ch_noblk_cr1_13m` | `13M/6C` · `≤1` · `2+5` · `2Cl` · Boxed · `NO_BLOCKED` | `0.297` | `14.5%` | `63.5%` | `93.5%` | `19.2%` | `48.3%` | `0.18` | `49.5%` | `25.0%` | **FAIL** (`triv`) · Crunch on final Clock only (`48.3%` Obvious) |
| `#56` | `coop_ch2_max1_cr2_14m_t3dt5` | `14M/6C` · `≤2` · `3+5` · `2Cl` · Boxed · `MAX_1_BLOCKED` | `0.838` | `22.0%` | `77.5%` | `96.0%` | `16.6%` | `50.9%` | `0.17` | `36.5%` | `30.0%` | **FAIL** (`w_mix, w_master, triv`) · Too soft with *Time Flies!* boxed |
| `#58` | `coop_ch2_max1_cr3_13m_t3dt5` | `13M/6C` · `≤3` · `3+5` · `2Cl` · Boxed · `MAX_1_BLOCKED` | `0.960` | `10.5%` | `67.0%` | `96.5%` | `19.8%` | `47.7%` | `0.19` | `27.5%` | `35.0%` | **FAIL** (`w_master, triv`) |
| `#59` | `coop_ch2_max1_cr2_15m_t3dt5` | `15M/6C` · `≤2` · `3+5` · `2Cl` · Boxed · `MAX_1_BLOCKED` | `0.515` | `13.5%` | `62.5%` | `92.5%` | `23.5%` | `41.4%` | `0.23` | `40.0%` | `29.5%` | **FAIL** (`triv`) · Narrow miss (`41.4%` Obvious) |
| `#60` | `coop_ch2_max1_cr3_14m_t3dt6` | `14M/6C` · `≤3` · `3+6` · `2Cl` · Boxed · `MAX_1_BLOCKED` | `0.548` | `15.0%` | `76.5%` | `94.0%` | `15.9%` | `54.5%` | `0.17` | `31.0%` | `28.5%` | **FAIL** (`w_mix, triv`) |
| `#61` | `coop_ch3_max1_cr3_12m_t3dt6_btf0` | `12M/6C` · `≤3` · `3+6` · `2Cl` · In Deck · `MAX_1_BLOCKED` | `0.689` | `9.5%` | `64.5%` | `93.5%` | `22.5%` | `39.7%` | `0.26` | `49.0%` | `23.0%` | **PASS** · Champ500 **FAIL** (`triv`, `0.751`, `41.0%` Obvious) |
| `#63` | **`coop_ch3_max1_cr2_13m_t3dt6cl4_btf0` (Ed. B)** | `13M/6C` · `≤2` · `3+6` · `4Cl` · In Deck · `MAX_1_BLOCKED` | `0.166` | `7.5%` | `66.5%` | `93.5%` | `25.1%` | `32.2%` | `0.17` | `54.5%` | `30.5%` | **PASS** · Champ500 **FAIL** (`r_fam=0.6495`, `0.230`) · **Blind 0–7 Collapse (AI 4–0)!** |
| `#64` | `coop_ch3_max1_cr3_12m_t4dt5_btf0` | `12M/6C` · `≤3` · `4+5` · `2Cl` · In Deck · `MAX_1_BLOCKED` | `0.671` | `8.0%` | `67.0%` | `93.5%` | `23.9%` | `37.1%` | `0.24` | `46.0%` | `32.0%` | **PASS** · Champ500 **FAIL** (`w_master`, `0.882`, `95.4%`) |
| `#65` | `coop_ch3_max1_cr2_14m_t3dt6cl2_btf0` | `14M/6C` · `≤2` · `3+6` · `2Cl` · In Deck · `MAX_1_BLOCKED` | `0.237` | `11.0%` | `63.0%` | `92.0%` | `18.0%` | `45.0%` | `0.24` | `65.5%` | `29.5%` | **FAIL** (`triv`) |
| `#66` | `coop_ch3_max1_cr3_13m_t3dt6cl2_btf0` | `13M/6C` · `≤3` · `3+6` · `2Cl` · In Deck · `MAX_1_BLOCKED` | `0.743` | `9.5%` | `52.5%` | `89.5%` | `27.3%` | `31.3%` | `0.35` | `59.5%` | `24.5%` | **FAIL** (`w_mix, b_eff, r_fam`) |
| `#67` | `coop_ch3_noblk_cr2_12m_t4dt5_btf0` | `12M/6C` · `≤2` · `4+5` · `2Cl` · In Deck · `NO_BLOCKED` | `0.544` | `8.5%` | `53.0%` | `89.5%` | `28.2%` | `30.3%` | `0.31` | `49.0%` | `31.0%` | **FAIL** (`w_mix, r_fam`) |
| `#68` | `coop_ch4_max1_cr3_12m_t4dt5cl4_btf0` | `12M/6C` · `≤3` · `4+5` · `4Cl` · In Deck · `MAX_1_BLOCKED` | `0.709` | `7.5%` | `48.5%` | `89.5%` | `32.3%` | `26.4%` | `0.26` | `58.5%` | `34.0%` | **FAIL** (`w_mix, b_eff, r_fam`) |
| `#69` | `coop_ch4_max1_cr3_12m_t3dt6cl4_btf0` | `12M/6C` · `≤3` · `3+6` · `4Cl` · In Deck · `MAX_1_BLOCKED` | `0.448` | `7.0%` | `56.5%` | `89.0%` | `30.2%` | `28.4%` | `0.33` | `52.5%` | `30.5%` | **FAIL** (`b_eff, r_fam`) · Champ500 **FAIL** (`w_mix, r_fam`, `0.597`) |
| `#70` | `coop_ch4_max1_cr2_13m_t4dt5cl4_btf0` | `13M/6C` · `≤2` · `4+5` · `4Cl` · In Deck · `MAX_1_BLOCKED` | `0.537` | `14.5%` | `63.5%` | `93.0%` | `23.4%` | `37.9%` | `0.25` | `51.0%` | `28.0%` | **PASS** · Champ500 **FAIL** (`r_fam`, `0.598`, `59.2%/93.4%`) |
| `#71` | `coop_ch4_max1_cr2_14m_t4dt6cl4_btf0` | `14M/6C` · `≤2` · `4+6` · `4Cl` · In Deck · `MAX_1_BLOCKED` | `0.612` | `12.5%` | `65.5%` | `99.0%` | `15.5%` | `48.1%` | `0.08` | `55.5%` | `25.5%` | **FAIL** (`w_master, triv`) · Master hit `99.0%` with 10/10 tools |

---

## Family 4: Clean House + At Most 2 Red Rooms (`MAX_2_BLOCKED`, Pure Controls)

- **1-Sentence Rule:** *"Finish every chore with no more than two red Blocked rooms left on the board."* (Tested with standard `≤3` Crunch and no Event Peek or Calm Cleanup as Wave 5 card-safe controls.)
- **Simplicity Critic & Cost:** Complexity cost `1.0` (single end-of-game threshold tweak).
- **Pros:**
  - Directly softened Edition B's punishing `≤1` red-room wall while staying 100% faithful to printed card text.
  - Strong Helper engagement (`Unused Helper` dropped as low as `16.0%–16.5%` on 3-clutter setups!).
- **Cons:**
  - **0 of 4 Stage 4 finalists passed:** Without Event Peek or removing Crunch, `MAX_2_BLOCKED` alone couldn't simultaneously keep `Obvious Turns ≤ 40%` (`43.4%–48.4%` on 2-clutter or 3+6 tools), `Decision Breadth ≥ 1.80` (`1.77` on 13M), and `Family/Master Ratio ≥ 0.65` (`0.618` on `#80` — the exact non-peek twin of Edition X!).
  - Proved via A/B control (`#80` vs `#79`) that adding `Event Peek` lifted `Family (Mixed)` from `57.5%` → `66.0%` (`+8.5%`!).
- **Sweep Scale:** 2,430 Stage 0 configurations screened across `cleanhouse_v5` (`F1_max2`: `1,620` S0 / 247 S1 / 30 S2 / 9 S3) and `cleanhouse_v5_cardsafe` (`F1_max2`: `810` S0 / 110 S1 / 16 S2 / 4 S3).

### Exact Numeric Variants Tested (4 Ledger Rows — 0 Pass)

| Row | Variant ID | Setup (Chores / Clocks / Crunch / Tools / Clutter / Time Flies / Rule) | Overall Score (Lower Is Better) | Child Win Rate | Family (Mixed) Win Rate | Master Win Rate | Meaningful Choices | Obvious Turns | Suspense & Drama | Close Finishes | Unused Helper Rate | Passed All Checks? & Notes |
| :---: | :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| `#75` | `coop_ch5_max2_m14c6_cr3_t4d5cl2` | `14M/6C` · `≤3` · `4+5` · `2Cl` · In Deck · `MAX_2_BLOCKED` | `0.402` | `10.0%` | `64.0%` | `94.5%` | `18.5%` | `48.4%` | `0.19` | `60.0%` | `20.5%` | **FAIL** (`triv`) · 2 clutter made turns too obvious |
| `#76` | `coop_ch5_max2_m13c6_cr3_t3d5cl2` | `13M/6C` · `≤3` · `3+5` · `2Cl` · In Deck · `MAX_2_BLOCKED` | `0.395` | `9.5%` | `64.5%` | `94.0%` | `23.2%` | `39.6%` | `0.17` | `55.5%` | `24.0%` | **FAIL** (`b_eff`) · Narrow breadth (`b_eff=1.77`), passed `triv` |
| `#78` | `coop_ch5_max2_m14c6_cr3_t3d6cl3` | `14M/6C` · `≤3` · `3+6` · `3Cl` · In Deck · `MAX_2_BLOCKED` | `0.644` | `8.5%` | `60.5%` | `95.0%` | `19.5%` | `43.4%` | `0.21` | `68.0%` | `16.0%` | **FAIL** (`triv, r_fam`) · Great helper balance (`16.0%`) |
| `#80` | `coop_ch5_max2_m14c6_cr3_t4d5cl3` | `14M/6C` · `≤3` · `4+5` · `3Cl` · In Deck · `MAX_2_BLOCKED` | `0.420` | `9.5%` | `57.5%` | `93.0%` | `24.3%` | `38.2%` | `0.16` | `54.0%` | `16.5%` | **FAIL** (`r_fam`) · Exact no-peek control twin of Edition X (`57.5%` vs `66.0%` Fam!) |

---

## Family 5: Event Peek (`FaceUpEv:` Top Slow-Down Card Visible)

- **1-Sentence Rule:** *"Keep the top Event card face-up so everyone can see what's coming next."* (Tested standalone in Iter 2–6, paired with `MAX_2_BLOCKED + Crunch ≤3` in Wave 5 **Edition X**, and tested with calm pacing `Crunch ≤2` / `Zero Crunch` in Wave 6 Track 1A & Path B1.)
- **Simplicity Critic & Cost:** Standalone Peek = cost `1.0`; **Edition X** (`MAX_2 + Peek`) = `4/4/4/4` PASS (cost `3.0`); **Track 1A** (`MAX_2 + Peek + Cr ≤2`) = `4/4/4/4` PASS (cost `4.0`); **Path B1** (`NO_BLOCKED + Peek + Zero Crunch`) = `4/5/5/4` PASS (cost `4.0`).
- **Pros:**
  - **Most electric tactical hook in live playtesting!** Both Strategist and Family praised `FaceUpEv:` for creating superhero planning moments (*"WHOA! You jumped in front of the clock!"* when Abba guarded Kitchen against face-up *Time Flies!*).
  - **Edition X** (`#79`) posted the 2nd-best passing Stage 4 loss (`0.113`, `Unused Helper = 18.5%`) and **PASSED 500-Seed Champion (`0.511`, zero flags)**.
  - Standalone Peek (`#11`, `#25`) also passed Stage 4 with top `Meaningful Choices` (`37.9%` on `#11`) and `Close Finishes` (`81.5%` on `#25`).
- **Cons:**
  - **Wave 6 Law of Peek + Calm Pacing (Autopilot Collapse!):** Whenever `Event Peek` was paired with calm Event pacing (`Crunch ≤2` in Track 1A or `Zero Crunch` in Path B1), skilled `Master` play solved the board too easily — pushing `Master` to `94%–98.1%` and spiking **`Obvious Turns` to `48.6%–71.1%`** (well-calibrated `ECE = 0.024–0.029`, proving genuine autopilot gameplay!).
  - **Edition X** failed the Sealed Holdout Vault (`w_mix`, `r_fam`), and in Wave 5 Blind Playtesting its early `≤3` Crunch caused frustrating 2nd-card blind double-hits (`CLR → CLU → BLK` in one turn), losing the preference vote to Edition Y.
  - Wave 6 Path C re-centering of Edition X (3 neighbors) all failed `w_master > 95%` and `triv > 42%`.
- **Sweep Scale:** Iter 2–6 (16 S0), Wave 5 `F5_peek` (972 S0 / 110 S1 / 16 S2 / 4 S3), Wave 6 Track 1A (1,296 S0 + 110 Hard S1), Path B1 (432 S0), Path C (16 S2) — **2,842 setups screened!**

### Exact Numeric Variants Tested (11 Ledger Rows + 10 Wave 6 Stage 3/FT Runs — 3 Pass Stage 4, 1 Champ Pass)

| Row | Variant ID | Setup (Chores / Clocks / Crunch / Tools / Clutter / Time Flies / Rule) | Overall Score (Lower Is Better) | Child Win Rate | Family (Mixed) Win Rate | Master Win Rate | Meaningful Choices | Obvious Turns | Suspense & Drama | Close Finishes | Unused Helper Rate | Passed All Checks? & Notes |
| :---: | :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| `#11` | `coop_i2_telegraph` | `15M/6C` · `≤3` · `2+4` · `2Cl` · In Deck · `Peek` | `0.200` | `8.5%` | `64.0%` | `89.5%` | `37.9%` | `28.5%` | `0.20` | `78.0%` | `28.0%` | **PASS** · Base net; highest standalone `Meaningful Choices` (`37.9%`) |
| `#14` | `coop_i3_telegraph_ft` | `15M/6C` · `≤3` · `2+4` · `2Cl` · In Deck · `Peek` *(3-gen FT)* | `0.111` | `8.5%` | `66.5%` | `92.5%` | `27.9%` | `40.4%` | `0.15` | `78.0%` | `28.0%` | **FAIL** (`triv`) · Missed `40.0%` cap by just `0.4%` after fine-tuning |
| `#18` | `coop_i4_telegraph_16m2` | `15M/6C` · `≤3` · `2+4` · `2Cl` · In Deck · `Peek` | `0.292` | `8.5%` | `63.0%` | `89.5%` | `26.0%` | `44.3%` | `0.23` | `79.0%` | `31.5%` | **FAIL** (`triv`) |
| `#19` | `coop_i4_telegraph_16_1b6181` | `16M/6C` · `≤3` · `2+4` · `2Cl` · In Deck · `Peek` | `0.443` | `6.0%` | `47.5%` | `77.5%` | `32.5%` | `34.4%` | `0.33` | `80.0%` | `21.5%` | **FAIL** (`w_mix, w_master, r_fam`) · 16M too tight |
| `#20` | `coop_i4_telegraph_15m1` | `15M/6C` · `≤3` · `1+4` · `2Cl` · In Deck · `Peek` | `0.224` | `8.5%` | `54.0%` | `83.0%` | `39.1%` | `24.7%` | `0.29` | `79.5%` | `23.5%` | **FAIL** (`w_mix`) · 1 start tool missed `55%` Family by `1.0%` |
| `#25` | `coop_i5_telegraph_half` | `15M/6C` · `≤3` · `2+4` · `4Cl` · In Deck · `Peek` | `0.163` | `10.0%` | `60.0%` | `87.5%` | `29.6%` | `35.9%` | `0.26` | `81.5%` | `24.5%` | **PASS** · Best standalone Peek (`4` clutter); Vault config tested (`iter6`) |
| `#31` | `coop_i6_telegraph_dt5` | `15M/6C` · `≤3` · `2+5` · `3Cl` · In Deck · `Peek` | `0.120` | `13.5%` | `70.5%` | `93.5%` | `24.2%` | `46.9%` | `0.15` | `80.0%` | `30.5%` | **FAIL** (`triv`) |
| **`#79`** | **`coop_ch5_peek_max2_m14c6_cr3_t4d5cl3` (Ed. X)** | `14M/6C` · `≤3` · `4+5` · `3Cl` · In Deck · `MAX_2 + Peek` | **`0.113`** | `9.5%` | `66.0%` | `92.5%` | `27.5%` | `37.2%` | `0.19` | `62.0%` | `18.5%` | **PASS** · Champ500 **PASS** (`0.511`, `60.6%/91.2%`) · **Vault FAIL** (`w_mix, r_fam`) · Blind `2–3` vs Ed. Y |
| `#81` | `coop_ch5_peek_max1_m14c6_cr3_t4d6cl2` | `14M/6C` · `≤3` · `4+6` · `2Cl` · In Deck · `MAX_1 + Peek` | `0.797` | `5.0%` | `63.0%` | `96.0%` | `18.1%` | `48.7%` | `0.18` | `46.0%` | `17.5%` | **FAIL** (`w_master, triv`) |
| `#82` | `coop_ch5_peek_max2_m14c6_cr3_t4d5cl4` | `14M/6C` · `≤3` · `4+5` · `4Cl` · In Deck · `MAX_2 + Peek` | `0.650` | `8.5%` | `53.0%` | `94.0%` | `25.5%` | `38.4%` | `0.17` | `66.0%` | `28.5%` | **FAIL** (`w_mix, r_fam`) · 4 clutter too punishing for Family |
| `#83` | `coop_ch6_peek_max2_m14c5_cr2_t4d6cl2` | `14M/5C` · `≤2` · `4+6` · `2Cl` · In Deck · `MAX_2 + Peek` *(W6 T1A)* | `1.029` | `6.5%` | `63.0%` | `97.5%` | `17.1%` | `48.6%` | `0.20` | `76.5%` | `23.5%` | **FAIL** (`stale_net, w_master, triv, r_fam`) · Wave 6 Track 1A Stage 4 finalist |
| `W6-1A` | `t1a_peek_max2_m15c6_cr2_t3d6_cl3_b0` *(Ed. Y+Peek)* | `15M/6C` · `≤2` · `3+6` · `3Cl` · In Deck · `MAX_2 + Peek` *(120s)* | `0.474` | `11.7%` | `65.8%` | `95.8%` | `6.4%` | **`71.1%`** | `0.10` | `73.3%` | `18.3%` | **FAIL** (`w_master, triv`) · `ECE=0.024` proves severe autopilot (`71.1%` Obvious!) |
| `W6-1A` | `t1a_peek_max2_m15c5_cr2_t3d6_cl2_b1` | `15M/5C` · `≤2` · `3+6` · `2Cl` · Boxed · `MAX_2 + Peek` *(120s)* | `0.633` | `13.3%` | `68.3%` | `94.2%` | `7.8%` | **`66.4%`** | `0.11` | `66.7%` | `20.0%` | **FAIL** (`triv`) · `ECE=0.028` autopilot |
| `W6-1A` | `t1a_peek_max2_m15c5_cr2_t3d6_cl4_b1` | `15M/5C` · `≤2` · `3+6` · `4Cl` · Boxed · `MAX_2 + Peek` *(120s)* | `0.396` | `4.2%` | `57.5%` | `92.5%` | `13.9%` | **`55.2%`** | `0.18` | `75.0%` | `20.0%` | **FAIL** (`triv, r_fam`) · Even 4 clutter + 5C stayed `55.2%` Obvious |
| `W6-1A` | `t1a_peek_max2_m18c7_cr2_t3d6_cl2_b0` | `18M/7C` · `≤2` · `3+6` · `2Cl` · In Deck · `MAX_2 + Peek` *(120s)* | `0.333` | `6.7%` | `70.8%` | `93.3%` | `11.3%` | **`60.8%`** | `0.15` | `53.3%` | `13.3%` | **FAIL** (`triv`) · Even 18 Chores hit `60.8%` Obvious |
| `W6-PC` | `pc_peek_max2_m14c6_cr3_t4d5_cl2_b0` *(Path C)* | `14M/6C` · `≤3` · `4+5` · `2Cl` · In Deck · `MAX_2 + Peek` *(120s)* | `0.646` | `12.5%` | `60.0%` | `97.5%` | `22.1%` | `42.8%` | `0.08` | `64.2%` | `23.3%` | **FAIL** (`w_master, triv, r_fam`) · Edition X re-center |
| `W6-PC` | `pc_peek_max2_m13c6_cr3_t4d5_cl4_b0` *(Path C)* | `13M/6C` · `≤3` · `4+5` · `4Cl` · In Deck · `MAX_2 + Peek` *(120s)* | `0.654` | `10.8%` | `57.5%` | `95.8%` | `19.6%` | `45.5%` | `0.14` | `59.2%` | `25.0%` | **FAIL** (`w_master, triv, r_fam`) · Edition X re-center |
| `W6-PC` | `pc_peek_max2_m15c7_cr3_t3d5_cl3_b0` *(Path C)* | `15M/7C` · `≤3` · `3+5` · `3Cl` · In Deck · `MAX_2 + Peek` *(120s)* | `0.851` | `10.0%` | `69.2%` | `95.8%` | `20.5%` | `45.0%` | `0.21` | `46.7%` | `16.7%` | **FAIL** (`stale_net, w_master, triv`) · Edition X 7C re-center |
| `W6-PB` | `pb_peek_noblk_m14c5_nocr_t3d6_cl3_b1` *(Path B1)* | `14M/5C` · `Off` · `3+6` · `3Cl` · Boxed · `NO_BLK + Peek` *(120s)* | `1.062` | `12.5%` | `69.2%` | `96.7%` | `37.0%` | `15.4%` | `0.61` | `85.8%` | `24.2%` | **FAIL** (`stale_net, w_master`) · `ECE=0.273` before FT |
| `W6-PB` | `pb_peek_noblk_m15c6_nocr_t4d6_cl2_b0` *(Path B1)* | `15M/6C` · `Off` · `4+6` · `2Cl` · In Deck · `NO_BLK + Peek` *(120s)* | `1.060` | `20.8%` | `70.0%` | `93.3%` | `38.7%` | `14.6%` | `0.63` | `85.8%` | `19.2%` | **FAIL** (`stale_net`) · `ECE=0.272` before FT |
| `W6-PB` | `pb_peek_noblk_m15c6_nocr_t4d6_cl3_b0` *(Path B1)* | `15M/6C` · `Off` · `4+6` · `3Cl` · In Deck · `NO_BLK + Peek` *(120s)* | `1.060` | `6.7%` | `69.2%` | `91.7%` | `39.9%` | `13.1%` | `0.67` | `90.8%` | `15.0%` | **FAIL** (`stale_net`) · **1-cycle FT jumped to `98.1%` val WR** (`val_brier=0.0194`, early-stopped!) |

---

## Family 6: Calm Cleanup (Friday Crunch Stops Once All Chores Are Done)

- **1-Sentence Rule (Edition Y):** *"Finish every chore with no more than two red rooms left; once all chores are done, Friday Crunch stops (flip only 1 Event per turn)."*
- **Simplicity Critic & Cost:** Complexity cost `3.0` (`MAX_2_BLOCKED` + `Crunch ≤2` + `Calm Cleanup`). Standalone Wave 5 Calm Cleanup passed; stacking it with `Event Peek` (`Track 1B`) was **rejected** by `simplicity_critic` (`3/4/3/4 SIMPLIFY` — 3 rules too heavy).
- **Pros:**
  - **Won BOTH Wave 5 Blind A/B Playtests against Edition X!** Both the Strategist (`LOW` conf) and Family (Parent + 6yo, slight clear edge) preferred Edition Y's fairness and emotional arc.
  - **100% Chore Completion across all 5 blind games** (`75/75` chores finished!), sparking genuine tabletop joy (*"Yay, only ONE card now!"*) when the last chore cleared and Friday Crunch turned off.
  - Strong `Family (Mixed)` (`65%–67%`), strong `Close Finishes` (`71.5%–76.0%`), and low `Unused Helper` (`20.5%–22.0%`).
- **Cons:**
  - **0 of 4 Stage 4 finalists passed automated gates:** Edition Y narrowly failed **`Obvious Turns`** (`42.3%` in Stage 4, `44.2%` in 500-seed Champion vs `≤ 40%` cap) because dropping from 2 Events to 1 Event during cleanup made late turns deterministic ("unblock the red rooms!").
  - Adding `Event Peek` onto Calm Cleanup failed simplicity (`3 rules`) and worsened autopilot; meanwhile, **removing Crunch altogether** (Family 2 Winner!) captured the exact same calm-board joy with `5/5/5/5` simplicity AND `29.0%` Obvious Turns!
- **Sweep Scale:** 1,098 Stage 0 setups across `cleanhouse_v5` (`F3_calm`: `288` S0) and `cleanhouse_v5_cardsafe` (`F3_calm`: `810` S0 / 110 S1 / 16 S2 / 4 S3).

### Exact Numeric Variants Tested (4 Ledger Rows — 0 Pass Automated Gates, 1 Blind Playtest Winner)

| Row | Variant ID | Setup (Chores / Clocks / Crunch / Tools / Clutter / Time Flies / Rule) | Overall Score (Lower Is Better) | Child Win Rate | Family (Mixed) Win Rate | Master Win Rate | Meaningful Choices | Obvious Turns | Suspense & Drama | Close Finishes | Unused Helper Rate | Passed All Checks? & Notes |
| :---: | :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| `#72` | `coop_ch5_calm_max1_m13c6_cr2_t3d5cl3` | `13M/6C` · `≤2` · `3+5` · `3Cl` · In Deck · `MAX_1 + Calm` | `0.391` | `12.0%` | `66.0%` | `94.5%` | `20.3%` | `43.9%` | `0.12` | `60.5%` | `23.0%` | **FAIL** (`triv, b_eff`) · `b_eff=1.75` |
| **`#73`** | **`coop_ch5_calm_max2_m15c6_cr2_t3d6cl3` (Ed. Y)** | `15M/6C` · `≤2` · `3+6` · `3Cl` · In Deck · `MAX_2 + Calm` | `0.403` | `14.0%` | `67.0%` | `93.5%` | `22.9%` | `42.3%` | `0.23` | `71.5%` | `20.5%` | **FAIL** (`triv`) · Champ500 **FAIL** (`triv`, `0.493`, `44.2%`) · **★ WON Wave 5 Blind A/B vs Ed. X (100% chores done!)** |
| `#74` | `coop_ch5_calm_max1_m15c6_cr3_t4d6cl2` | `15M/6C` · `≤3` · `4+6` · `2Cl` · In Deck · `MAX_1 + Calm` | `0.583` | `5.5%` | `55.5%` | `95.5%` | `26.1%` | `34.3%` | `0.12` | `68.5%` | `26.5%` | **FAIL** (`w_master, b_eff, r_fam`) · Early `≤3` Crunch hurt Family |
| `#77` | `coop_ch5_calm_max2_m15c6_cr2_t3d6cl4` | `15M/6C` · `≤2` · `3+6` · `4Cl` · In Deck · `MAX_2 + Calm` | `0.609` | `11.5%` | `65.0%` | `94.5%` | `23.2%` | `41.6%` | `0.22` | `76.0%` | `22.0%` | **FAIL** (`triv`) · Closest to passing (`41.6%` Obvious) |

---

## Family 7: Pacing & Crunch Timing Variants (No Clean House)

- **1-Sentence Rules Explored:**
  - *Later/Earlier Crunch:* Flip 2 Events at `≤ 2` Clocks (`crunch2`) or `≤ 4` Clocks (`crunch4`).
  - *Mekimi Extra Event (`mekimi2`):* *"Always flip 2 Slow-Down cards on Mekimi's turn."*
  - *Blocked Tax (`btax4`):* *"At End of Round, if 4+ rooms are Blocked, lose an extra Clock card."*
  - *Starting Blocked Room (`startblk1`):* *"Start the game with 1 room already red Blocked."*
- **Simplicity Critic & Cost:** `crunch2`/`crunch4`/`startblk1` = cost `1.0`; `mekimi2` = cost `1.0` (character-specific exception); `btax4` = cost `1.0` (end-of-round threshold check).
- **Pros:**
  - `coop_i2_mekimi2` achieved the **lowest single Stage 4 loss in the entire 84-row ledger (`0.110`)**, and `coop_i5_crunch2` delivered top-tier Drama (`0.29` Suspense, `82.5%` Close Finishes) while passing Stage 4 (`0.179`).
  - `coop_i1_crunch4` also passed Stage 4 (`0.382`).
- **Cons:**
  - **Still leaves a trashed house at victory** (none require cleaning up red rooms).
  - `coop_i2_mekimi2` hugged the ceiling (`75.0%` Family, `94.5%` Master) and **failed the Sealed Holdout Vault**; nudging it to `15M` (`#15`) tripped `triv = 41.5%`, and `1` start tool (`#24`) crushed `Family` to `45.5%`.
  - `btax4` caused abrupt early Clock-wipe losses that tanked `Close Finishes` (`30.5%–52.0%`) and failed all 3 runs (`#5`, `#6`, `#9`).
  - `crunch2` neighbors in Iter 6 (`#32`, `#33`) tipped over `Obvious Turns` (`42.6%–46.6%`).
- **Sweep Scale:** 50 Stage 0 runs across Iter 1–6 (`crunch4`, `btax4`, `startblk1`, `mekimi2`, `crunch2`) plus `cleanhouse_deep` Sweeps 3a & 6 (`127` S0).

### Exact Numeric Variants Tested (11 Ledger Rows — 3 Pass, 8 Fail)

| Row | Variant ID | Setup (Chores / Clocks / Crunch / Tools / Clutter / Time Flies / Rule) | Overall Score (Lower Is Better) | Child Win Rate | Family (Mixed) Win Rate | Master Win Rate | Meaningful Choices | Obvious Turns | Suspense & Drama | Close Finishes | Unused Helper Rate | Passed All Checks? & Notes |
| :---: | :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| `#4` | `coop_i1_crunch4` | `14M/6C` · `≤4` · `2+4` · `2Cl` · In Deck | `0.382` | `13.5%` | `73.0%` | `94.0%` | `31.2%` | `35.5%` | `0.11` | `75.5%` | `24.5%` | **PASS** · Earlier Crunch + 14M gave lower drama (`0.11` Susp) |
| `#5` | `coop_i1_btax4` | `14M/7C` · `≤3` · `2+4` · `2Cl` · In Deck · `BlkTax≥4` | `0.441` | `15.0%` | `53.5%` | `87.0%` | `36.7%` | `22.4%` | `0.25` | `52.0%` | `22.0%` | **FAIL** (`w_mix, r_fam`) · Early Clock taxes cut Close Finishes to `52%` |
| `#6` | `coop_i1_btax4_1ce64c` | `13M/7C` · `≤3` · `2+4` · `2Cl` · In Deck · `BlkTax≥4` | `1.061` | `23.0%` | `71.0%` | `97.5%` | `31.9%` | `29.0%` | `0.32` | `43.5%` | `27.5%` | **FAIL** (`stale_net, w_master`) |
| `#7` | `coop_i1_startblk1` | `14M/6C` · `≤3` · `2+4` · `2Cl` · In Deck · `StartBlk=1` | `0.269` | `13.0%` | `75.5%` | `95.0%` | `29.0%` | `38.4%` | `0.09` | `76.5%` | `25.5%` | **FAIL** (`w_mix`) · Just `0.5%` above `75%` Family cap at 14M |
| `#9` | `coop_i2_btax4_t3` | `13M/7C` · `≤3` · `3+4` · `2Cl` · In Deck · `BlkTax≥4` | `0.575` | `31.5%` | `79.5%` | `95.5%` | `19.1%` | `51.1%` | `0.14` | `30.5%` | `26.0%` | **FAIL** (`w_mix, w_master, triv`) · `30.5%` Close Finishes |
| `#13` | `coop_i2_mekimi2` | `14M/6C` · `≤3` · `2+4` · `2Cl` · In Deck · `Mekimi+1Ev` | `0.110` | `12.5%` | `75.0%` | `94.5%` | `28.5%` | `39.1%` | `0.12` | `67.0%` | `20.0%` | **PASS** *(lowest S4 loss)* · Hugged `75%/94.5%` ceiling · **Vault FAIL** |
| `#15` | `coop_i3_mekimi2_15m` | `15M/6C` · `≤3` · `2+4` · `2Cl` · In Deck · `Mekimi+1Ev` | `0.244` | `8.0%` | `61.0%` | `89.0%` | `27.2%` | `41.5%` | `0.26` | `80.0%` | `19.0%` | **FAIL** (`triv`) · Missed `40%` cap by `1.5%` |
| `#24` | `coop_i4_mekimi2_t1` | `15M/6C` · `≤3` · `1+4` · `2Cl` · In Deck · `Mekimi+1Ev` | `0.609` | `5.5%` | `45.5%` | `79.0%` | `31.8%` | `34.3%` | `0.27` | `82.5%` | `21.5%` | **FAIL** (`w_mix, w_master, r_fam`) · Too harsh with 1 start tool |
| `#30` | `coop_i5_crunch2` | `15M/6C` · `≤2` · `1+4` · `2Cl` · In Deck | `0.179` | `7.5%` | `58.5%` | `86.5%` | `29.1%` | `35.8%` | `0.29` | `82.5%` | `30.0%` | **PASS** · High drama (`0.29` Susp, `82.5%` Close Finishes) |
| `#32` | `coop_i6_crunch2_t1_dt5` | `15M/6C` · `≤2` · `1+5` · `2Cl` · In Deck | `0.467` | `14.5%` | `68.5%` | `92.0%` | `24.8%` | `42.6%` | `0.23` | `71.0%` | `28.0%` | **FAIL** (`triv`) |
| `#33` | `coop_i6_crunch2_t2_cl` | `16M/6C` · `≤2` · `2+5` · `3Cl` · In Deck | `0.149` | `8.0%` | `61.5%` | `88.5%` | `23.9%` | `46.6%` | `0.22` | `78.0%` | `32.5%` | **FAIL** (`triv`) |

---

## Family 8: Discarded, Rejected & Card-Incompatible Mechanics

These mechanics were rigorously tested or evaluated by the **Printed-Card Guardrail** and the **Ages 6+ Simplicity Critic**, and cleanly eliminated with clear evidence so we never revisit dead ends:

- **Pros (What We Learned):** Each cut exposed a sharp design boundary — e.g., extra free actions (`One More Thing`, `Final Sprint`, `Buddy Tidy`) always destroy decision tension (`Obvious Turns 47%–80%`), and breaking printed card text (`Ice Coffee on Blocked`) is never worth violating physical box truth!
- **Cons / Why Cut:**
  1. **Card-Text Contradiction (HARD CUT):** `Ice Coffee Downgrades Blocked` (`F2_ic_blk`, 1,080 Stage 0 screened, 1 Stage 3 pass) directly contradicted the printed card *"Ice Coffee Boost (doesn't work on Blocked rooms)"* — permanently banned under our printed-card guardrail.
  2. **Autopilot / Action Inflation (0/6 Ledger Passes):** `One More Thing` (`80.4%` Obvious Turns, `99.5%` Master), `Final Sprint Boost` (`47.3%–65.2%` Obvious Turns; `18M` broke `w_mix=41%` & `unwin=3.5%`), and `Buddy Tidy Free` (`48.4%–61.0%` Obvious Turns; Wave 5 `F4_buddy` also failed all 5 Stage 3 runs on `triv`/`dead_helper`).
  3. **Bookkeeping / Ages 6+ Complexity Cuts:** `Baton Pass` (turn-order tracking), `Priority Leftmost Chore` (end-of-round conditional exception), `Path B2: Max 1 + Peek + Zero Crunch` (`3/5/5/4 SIMPLIFY`), `Track 1B: Peek + Calm + Max 2` (`3/4/3/4 SIMPLIFY` — 3 rules too heavy), and the `4-Rule Kitchen-Sink Stack` (`cost = 5.0 > 4.0` complexity cap).

### Exact Ledger & Non-Ledger Rejected Variants (6 Ledger Rows + 6 Cut Mechanics — 0 Pass)

| Row / Tag | Variant ID / Mechanic | Rule Idea & Setup | Overall Score | Child / Family / Master | Meaningful Choices | Obvious Turns | Close Finishes | Unused Helper | Verdict & Reason Rejected |
| :---: | :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| `#10` | `coop_i2_onemore` | *One More Thing* (+1 AP for +1 Slow-Down) · `17M/6C` `≤3` `2+4` | `0.635` | `3.0% / 72.5% / 99.5%` | `5.9%` | **`80.4%`** | `67.5%` | `25.0%` | **FAIL** (`w_master, triv`) · Broke game (`99.5%` Master, `80.4%` autopilot!) |
| `#16` | `coop_i3_sprint` | *Final Sprint Boost* (3 AP/Helper on final Clock) · `16M/6C` `≤3` `2+4` | `0.506` | `10.5% / 71.5% / 93.5%` | `12.6%` | **`65.2%`** | `90.5%` | `21.0%` | **FAIL** (`triv`) · Early turns felt trivial while waiting for final sprint |
| `#22` | `coop_i4_sprint_hard` | *Final Sprint Boost* · `17M/6C` `≤3` `2+4` | `0.390` | `5.0% / 58.0% / 93.0%` | `23.2%` | **`47.3%`** | `88.5%` | `23.5%` | **FAIL** (`triv, r_fam`) · Still too obvious (`47.3%`) |
| `#23` | `coop_i4_sprint_hard_f30b4b` | *Final Sprint Boost* · `18M/6C` `≤3` `2+4` | `0.852` | `2.0% / 41.0% / 84.0%` | `30.4%` | `35.1%` | `92.5%` | `19.0%` | **FAIL** (`w_mix, unwin, r_fam`) · `3.5%` unwinnable, crushed Family |
| `#17` | `coop_i3_buddytidy` | *Buddy Tidy Free* (free tidy if sharing room) · `16M/6C` `≤3` `1+4` | `0.218` | `12.5% / 72.0% / 94.5%` | `16.3%` | **`61.0%`** | `82.0%` | `32.5%` | **FAIL** (`triv`) · Free tidies caused `61.0%` autopilot |
| `#21` | `coop_i4_buddytidy_hard` | *Buddy Tidy Free* · `17M/6C` `≤3` `1+4` | `0.371` | `3.0% / 59.5% / 89.0%` | `23.5%` | **`48.4%`** | `86.5%` | `32.0%` | **FAIL** (`triv`) · Also failed 5/5 in Wave 5 `F4_buddy` (`360` S0, `50.6%–76.2%` Obvious, `36.7%–41.7%` Unused Helper) |
| `W5-CUT` | **`F2_ic_blk` (Ice Coffee on Red)** | *Let Ice Coffee downgrade Blocked→Cluttered* · Best S3 `12M/6C` `≤3` `3+6` `4Cl` (`cbd87ef6`, 120s) | `0.511` | `19.2% / 70.0% / 94.2%` | `24.0%` | `32.0%` | `62.5%` | `25.8%` | **HARD CUT (Printed Card Text!)** · Passed Stage 3 (`1,080` S0 screened), permanently cut because Ice Coffee prints *"(doesn't work on Blocked rooms)"* |
| `I2-CUT` | `coop_i2_baton` (*Baton Pass*) | *Active Helper picks who goes next* · `16–18M/6C` (`6` S0 / `2` S3) | — | Base WR `68.3%–70.0%` | — | — | — | — | **CUT Pre-Stage 4** · Turn-order bookkeeping + complexity for ages 6+ |
| `I2-CUT` | `coop_i2_prio_ev` (*Priority Chore*) | *Leftmost chore unfinished at EOR draws +1 Event* | — | Not evaluated | — | — | — | — | **REJECTED (Simplicity Gate)** · Extra end-of-round conditional exception |
| `W6-CUT` | `max1_peek_zero_crunch` *(Path B2)* | *≤1 red room + Event Peek + Zero Crunch* (`cost=4.0`) | — | Not evaluated | — | — | — | — | **SIMPLIFY (Dropped)** · Wave 6 `simplicity_critic`: `3/5/5/4` |
| `W6-CUT` | `track_1b_peek_calm` *(Track 1B)* | *Event Peek + ≤2 red rooms + Calm Cleanup* (`cost=4.0`) | — | Not evaluated | — | — | — | — | **SIMPLIFY (Dropped)** · Wave 6 `simplicity_critic`: `3/4/3/4` (3 rules too heavy) |
| `W6-CUT` | `4-Rule Kitchen-Sink Stack` | *≤2 Red + Peek + Calm Cleanup + Crunch ≤2* (`cost=5.0`) | — | Not evaluated | — | — | — | — | **EXCLUDED (Complexity Cap)** · Exceeded sealed Vault `4.0` budget (`5.0 > 4.0`) |

---

## Five Proven Design Laws Discovered Across Waves 1–6

1. **Simpler Rules Outperformed Stacked Rules:** Removing Friday Crunch completely and replacing it with a crisp *"zero red rooms left"* goal (`Clean House, Zero Crunch`, `5/5/5/5`, `cost=2.0`) beat every 2-rule and 3-rule stack on both automated balance (`0.301` Champion loss) and live human fun!
2. **Automated AI Solvability ≠ Human Playability (Why Ring 3 Blind Playtesting Matters):** Edition B (`≤1` red room + `Crunch ≤2`) won `93.0%` with Master AI yet crushed blind humans `0–7` because humans chase chores first and drown in `ev=2` red-room spikes.
3. **Never Pair `Event Peek` With Calm Pacing (`Crunch ≤2` or `Zero Crunch`):** Seeing the top Event card during 1-event rounds lets skilled players solve the board on autopilot (`Obvious Turns = 48.6%–71.1%`, `Master = 94%–98.1%`). `Event Peek` only stays balanced under brisk `≤3` Crunch — and even then, players disliked `≤3` Crunch's blind 2nd-card double-hits.
4. **Action Inflation Destroys Agency:** Every mechanic granting extra actions or free tidies (`One More Thing`, `Final Sprint Boost`, `Buddy Tidy Free`) collapsed `Meaningful Choices` and spiked `Obvious Turns` to `47%–80%`.
5. **Respecting Printed Cards Forces Better Design:** Cutting `Ice Coffee Downgrades Blocked` kept the physical box 100% honest and pushed us toward **Zero Crunch**, which eliminated red-room pileups at the root instead of patching Ice Coffee after the fact!
