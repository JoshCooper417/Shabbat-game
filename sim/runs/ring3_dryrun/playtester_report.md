# Blind Playtester Report — `wave10_finalist_dryrun`

## Executive Summary
Across **8 complete blind playtest games** (4 Cooperative + 4 alternating Gremlin 1v3), the tabletop design largely delivers on its advertised feel: **Co-op** went **4–0** with 3 of 4 games climaxing in gripping Round 6 Friday Crunch finishes (7–8 rooms Blocked!), and **Gremlin 1v3** produced **4 razor-close thrillers** (2 `GREMLIN_WIN` at 9/10, 2 `TEAM_WIN` on Round 6) where both sides had rich counterplay. However, live play uncovered **three genuine rulebook-vs-engine action-ordering bugs** (around `AVIEL` and `GIVE`) and **major Gremlin CLI visibility gaps** (hiding public Chores/Carry from the Gremlin).

---

## Game Results

### Part A — Cooperative Mode (Goal: 15/15 Missions)
| Seed | Outcome | Rounds | Done | Moves | Highlights |
|---:|:---|---:|---:|---:|:---|
| `7001` | **WON** | 6 | 15/15 | 65 | Time Flies R3; 7/9 rooms Blocked in R6; Abba solo-unblocked `[8]D:BLK`, Nael finished `TEAM(D)` in `CLU`, Mommy free-delivered final `M[D]` in `CLU`. |
| `7002` | **WON** | 6 | 15/15 | 62 | **AVIEL-on-AP:2 bug** on R1 T1; Clutter Guard verified R2 T4 & R6 T1; recovered from **8/9 Blocked rooms** in R5 T4 via Mekimi Snack + Aviel + Abba unblock. |
| `7003` | **WON** | 5 | 15/15 | 58 | Two early Aviels prevented Friday Crunch (`Clock 4/6`). **GIVE-hides-Tools quirk** observed R2 T2 & R5 T3; verified `IC` on AP:2 & Mommy pickup in `CLU`. |
| `7004` | **WON** | 6 | 15/15 | 54 | Early Friday Crunch R3 (`ev=2`); simultaneous lockout of all 3 Upstairs & both Kitchens in R4; won **final round R6 T1 (`Clock 1/6`)** via Snack rescue & Clutter Guard. |

### Part B — Friday Balagan Gremlin 1v3 (Goal: 10 Missions vs. Clock / 5 Blocked)
| Seed | Played As | Outcome | Rounds | Moves | Highlights |
|---:|:---|:---|---:|---:|:---|
| `7001` | **Team** | **GREMLIN_WIN** (`TOTAL_BALAGAN`) | 5 | 37 | AI Gremlin blocked all 3 distance-2 corners on R2; at `9/10` on R5 we tidied `3:Uc` instead of unblocking `1:DB`, and AI Gremlin instantly hit `Blk=5/5`. |
| `7002` | **Team** | **GREMLIN_WIN** (`SHABBAT_CLOCK`) | 7 | 50 | **Gremlin AVIEL-auto-end bug** cost Mommy's R5 S2 free take+deliver at `AP=0`; AI Gremlin sealed `9/10` R7 Clock win by surgically blocking `0:TB` beside Mommy@1 on R6. |
| `7003` | **Gremlin** | **TEAM_WIN** | 6 | 15 | Pushed `Blk=4/5` twice and locked sole Kitchen (R2) + both Tables (R5); AI Team surged `6->9/10` in R5 and closed `10/10` in R6 while Gremlin played blind to Chores. |
| `7004` | **Gremlin** | **TEAM_WIN** | 6 | 15 | Reached `Blk=3/5` + 2 clutters entering final R6 (`Clk=1/6`, Team at `6/10` with no Mommy/IC/AV); AI Team pulled off a stunning **4-mission R6 buzzer-beater (`6->10/10`)**. |

---

## Rulebook vs. Engine Findings
- **MISMATCH — `AVIEL` on AP:2 locks out AP:1 (Co-op):** In Co-op `7002` R1 T1, Abba played `AVIEL` with `AP:2`. The HUD displayed `AP:1 | Sh:1`, yet `MOVE(1)`, `MOVE(3)`, and `IC_PICK` vanished and only `0: END_TURN` was legal — forfeiting 1 AP. Both `SNACK` (`7004` R1 T4) and `IC_PICK` (`7003` R5 T1) preserved AP:1 normally.
- **MISMATCH — `aviel` on AP:1 skips AP:0 free actions (Gremlin 1v3):** In Gremlin `7002` R5 S2, Mommy played `aviel` on `AP:1/2` while standing with Abba (carrying `E(K->T)` at `7:T.`); instead of pausing at `AP=0` for legal free `take 0 2` + free `deliver` (as Co-op `7001` R5 T3 did), the turn auto-ended, directly contributing to a `9/10` Clock loss.
- **MISMATCH — Free `GIVE` hides Toolbox Tools & `TAKE` until `MOVE` (Both Modes):** Observed in Co-op `7003` R2 T2 & R5 T3 and Gremlin `7002` R6 S0. Nothing in the rulebook restricts playing Tools after a free handoff.
- **AMBIGUITY — Gremlin targeting Abba's `CLU` room:** In Gremlin `7004` R2 P3, `play 2 0 (Kc)` was offered as legal even while `ABBA@0` stood in `0:Kc` (Clutter Guard); unclear whether it silently fizzles or bypasses Clutter Guard.
- **VERIFIED WORKING:** Abba solo-Unblock & Clutter Guard (`7002` R2 T4); Nael Learning Tower in `CLU`; Mommy once-per-turn free Errand including `CLU` & `AP=0`; Mekimi jump; Friday Crunch (`ev=2` at `Clock <= 3`); *Time Flies* (+Clock +Kitchen, leaves deck); Gremlin Tool refills (+1 on Team Chores up to cap 3, none on Errands); Total Balagan at `Blk=5/5`.

---

## Claim vs. Reality & Biggest AI Moments
- **Co-op Claim (~80–95% experienced win rate, tense Friday Crunch):** **Confirmed.** 4/4 wins with 3/4 going to thrilling Round 6 climaxes at 7–8 Blocked rooms. Mild variance note: drawing two early Aviels (`7003`) bypassed Friday Crunch completely.
- **Gremlin 1v3 Claim (playful cat-and-mouse tug-of-war from both sides):** **Confirmed in gameplay, hampered by Gremlin CLI.** Outcomes split 2–2 across sides (`GREMLIN_WIN` x2 at `9/10`, `TEAM_WIN` x2 on R6), proving both sides have deep, balanced win lines.
- **Standout AI Plays:** (1) AI Team's shocking **4-mission Round 6 comeback** from `6/10` (`Blk=3/5`, `Clk=1/6`, no Mommy/IC/AV) in `7004`; (2) AI Gremlin's **R6 checkmate block on `0:TB`** beside Mommy@1 in `7002` cutting off delivery by 1 AP; (3) AI Gremlin's **R2 corner-blocking geometry** in `7001` placing all 3 Blocks at distance 2 from center `4:K`.

---

## Friction Flags
1. **Hidden public info for Gremlin (High):** Gremlin CLI omits the face-up `Chores:` row and `Carry:` errands, forcing blind guesses on decisive final turns (`7003` R5 at `9/10`, `7004` R5).
2. **Missing Event/Turn Log (High):** Co-op prints `ev=1/2` without naming flipped Event cards or Clutter Guard triggers; Gremlin `Log:` prints only the opponent's single last move instead of the full round recap.
3. **Gremlin CLI readability (Medium):** Flat single-line board (`0:T. ... 8:T.`) instead of 3x3 grid, numeric IDs in actions (`snack 1`, `pickup 2`, `give 1 2`), and opaque carried errand IDs (`MOMMY=[CHORE_34]` without destination zone).
4. **Action-ordering gotchas (Medium):** `AVIEL` and `GIVE` ordering bugs act as invisible traps that punish natural tabletop turn sequencing.
