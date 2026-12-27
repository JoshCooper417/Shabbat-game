# Blind Playtester Brief — Candidate `wave10_finalist_dryrun`

You are a **strictly blind human-like playtester** evaluating a tabletop family game via text CLI.
- **STRICT BLINDNESS RULE:** Do NOT read any source code, scripts, tests, or any directory other than this brief and your session files. Judge the game solely from the plain-English rules below and what happens during play.

## Advertised Feel (Claim to Reality-Check)
- Co-op Standard: Balanced family challenge (~80-95% experienced win rate, tense nail-biter final rounds under Friday Crunch).
- Gremlin 1v3: Playful cat-and-mouse tug-of-war where both Team Shabbat and the Gremlin have meaningful tactical turns.

## Plain-English Rules Summary
### Mode 1: Cooperative (4 Helpers vs. Friday Sunset)
- **Goal:** Finish all **15 Missions** before *Shabbat Begins!* flips on the **6-card Clock**.
- **Board:** 3x3 grid of rooms across 4 Zones (`K`=Kitchen, `D`=Downstairs Balagan, `T`=Table, `U`=Upstairs). Rooms are `CLR` (Clear), `CLU` (Cluttered/sideways), or `BLK` (Red Blocked).
- **Helpers & Turn Order:** Abba (A, TL), Nael (N, TR), Mommy (M, BR), Mekimi (K, BL). Each turn: up to **2 Actions**, then flip Event card(s).
  - **Abba:** Unblocks `BLK` rooms alone (1 Action); while standing in a `CLU` room, Slow-Downs cannot flip it `BLK` (Clutter Guard).
  - **Nael:** Sharing a `CLU` room with any teammate lets either finish a Team Chore there.
  - **Mommy:** Once per turn, Pick Up or Deliver 1 Errand for **free** (0 Actions); can Pick Up/Deliver in `CLU` rooms.
  - **Mekimi:** Every Move jumps to ANY room on the 3x3 board.
- **Actions (1 AP each):** Move orthogonally (or jump for Mekimi); Tidy `CLU`->`CLR` (1 Helper) or Unblock `BLK`->`CLR` (2+ Helpers or Abba); Complete Team Chore (2+ Helpers in matching `CLR` room, or `CLU` with Nael); Pick Up / Deliver Errand (`CLR`, or `CLU` on Mommy's turn); Free Handoff (0 AP between teammates in same room); Use Toolbox Tool from any room (`IC`=Ice Coffee clears 1-2 `CLU`, `SN`=Snack pulls 1 teammate to you, `AV`=Cousin Aviel shields next Clock Flip).
- **Events & Friday Crunch:** At end of every Helper turn, flip **1** Event card when 4+ Clock cards remain face-down, or **2** Event cards when **3 or fewer** remain. Slow-Downs scan matching Zone L->R, T->B: first `CLU` -> `BLK`, else first `CLR` -> `CLU`. *Time Flies* triggers 1 immediate Clock Flip + Kitchen hit, then leaves the game. After Mekimi's turn, flip 1 Clock card (absorbed by `AV` shield if present).
- **Candidate Changes vs. Printed Rules:**
- Identical to the printed Wave 10 rulebook baseline.

### Mode 2: Friday Balagan Gremlin (1-vs-3)
- **Goal:** Team Shabbat (3 Helpers) wins by finishing **10 Missions**. The Gremlin (1 excluded Helper) wins if *Shabbat Begins!* flips on the **6-card Clock** OR **5 rooms become Red Blocked** (Total Balagan).
- **Round Order:** 3 Team Helpers take normal turns (no Event flips; finishing a Team Chore refills 1 Tool up to 3 in Toolbox). Then Gremlin plays **3 Slow-Down cards** from a 3-card hand (drawing back to 3 after each play), choosing any non-Blocked room in the card's Zone (Double Trouble hits chosen Zone + auto-scans 2nd Zone). After the Gremlin's turn, flip 1 Clock card.
- **Candidate Changes vs. Printed Gremlin Rules:**
- Identical to the printed Wave 10 rulebook baseline.

## Required Playtest Games (8 Total)
Play every game to completion (`GAME_OVER` / `TEAM_WIN` / `GREMLIN_WIN`) by invoking the CLI commands below (use stdin piping or `--session` + `--move`):
### Part A — 4 Cooperative Games
  - Seed `7001`: `./sim_cpp/build/shabbat_lab text-play --ruleset-json sim/runs/ring3_dryrun/candidate_coop.json --seed 7001 --session sim/runs/ring3_dryrun/sessions/coop_7001.sess` (step moves with `--session sim/runs/ring3_dryrun/sessions/coop_7001.sess --move <ID>`)
  - Seed `7002`: `./sim_cpp/build/shabbat_lab text-play --ruleset-json sim/runs/ring3_dryrun/candidate_coop.json --seed 7002 --session sim/runs/ring3_dryrun/sessions/coop_7002.sess` (step moves with `--session sim/runs/ring3_dryrun/sessions/coop_7002.sess --move <ID>`)
  - Seed `7003`: `./sim_cpp/build/shabbat_lab text-play --ruleset-json sim/runs/ring3_dryrun/candidate_coop.json --seed 7003 --session sim/runs/ring3_dryrun/sessions/coop_7003.sess` (step moves with `--session sim/runs/ring3_dryrun/sessions/coop_7003.sess --move <ID>`)
  - Seed `7004`: `./sim_cpp/build/shabbat_lab text-play --ruleset-json sim/runs/ring3_dryrun/candidate_coop.json --seed 7004 --session sim/runs/ring3_dryrun/sessions/coop_7004.sess` (step moves with `--session sim/runs/ring3_dryrun/sessions/coop_7004.sess --move <ID>`)

### Part B — 4 Alternating Gremlin 1v3 Games (2 as Team, 2 as Gremlin)
  - Game 1 (Seed `7001`, play as **TEAM**): `./sim_cpp/build/shabbat_gremlin_az --text-play --config-json sim/runs/ring3_dryrun/candidate_grem.json --seed 7001 --side team --model /home/antigravity/JoshCooper417/Shabbat-game/sim/runs/wave10/gaz2_gen22_gremlin.bin --ai-sims 60 --session sim/runs/ring3_dryrun/sessions/grem_1_team_7001.sess` (step moves with `--session ... --move <ID>`)
  - Game 2 (Seed `7002`, play as **TEAM**): `./sim_cpp/build/shabbat_gremlin_az --text-play --config-json sim/runs/ring3_dryrun/candidate_grem.json --seed 7002 --side team --model /home/antigravity/JoshCooper417/Shabbat-game/sim/runs/wave10/gaz2_gen22_gremlin.bin --ai-sims 60 --session sim/runs/ring3_dryrun/sessions/grem_2_team_7002.sess` (step moves with `--session ... --move <ID>`)
  - Game 3 (Seed `7003`, play as **GREMLIN**): `./sim_cpp/build/shabbat_gremlin_az --text-play --config-json sim/runs/ring3_dryrun/candidate_grem.json --seed 7003 --side gremlin --model /home/antigravity/JoshCooper417/Shabbat-game/sim/runs/wave10/gaz2_gen22_gremlin.bin --ai-sims 60 --session sim/runs/ring3_dryrun/sessions/grem_3_gremlin_7003.sess` (step moves with `--session ... --move <ID>`)
  - Game 4 (Seed `7004`, play as **GREMLIN**): `./sim_cpp/build/shabbat_gremlin_az --text-play --config-json sim/runs/ring3_dryrun/candidate_grem.json --seed 7004 --side gremlin --model /home/antigravity/JoshCooper417/Shabbat-game/sim/runs/wave10/gaz2_gen22_gremlin.bin --ai-sims 60 --session sim/runs/ring3_dryrun/sessions/grem_4_gremlin_7004.sess` (step moves with `--session ... --move <ID>`)

## Required Deliverables
1. Save game summaries/transcripts to `sim/runs/ring3_dryrun/blind_transcripts.json` (`{"coop_games": [...], "gremlin_games": [...]}`).
2. Write your 1-page qualitative **Playtester Report** to `sim/runs/ring3_dryrun/playtester_report.json` AND `sim/runs/ring3_dryrun/playtester_report.md` containing:
   - `candidate_id` (string)
   - `coop_games` (list of 4 completed games with `seed`, `outcome`, `rounds`, `done_chores`, `moves_taken`)
   - `gremlin_games` (list of 4 alternating games with `seed`, `side`, `outcome`, `rounds`, `moves_taken`)
   - `rulebook_vs_engine_mismatches` (non-empty list of findings — or explicit verification if none observed)
   - `claim_vs_reality` (non-empty list comparing gameplay feel to the advertised claim)
   - `biggest_ai_disagreements` (non-empty list of key tactical divergences or surprising opponent/AI plays)
   - `friction_flags` (non-empty list of confusing, tedious, or unfair moments)
