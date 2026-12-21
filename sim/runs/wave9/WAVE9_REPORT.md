# Wave 9 Final Report: Clean Cooperative Retrain and Balagan Gremlin Rebalance

> **Scope & Status:** All tests stayed on branch `house-rules-sim`. Zero production files (`src/`, `RULES.md`, `print-pack/`, `public/`, or `main`) were modified. Zero cards need reprinting. Game 8 of the final Hydrogen head-to-head series was intentionally stopped early after reaching quota limits to save tokens, so this wrap-up uses the 7 completed final games plus fast local C++ evaluations and a deterministic Python verification script.

---

## 1. Executive Recommendations (Ready for Printing and Webapp)

### Regular Cooperative (*Friday Crunch Only*, 3 Clean Modes)

One house rule beyond the printed box: **when 3 or fewer Clock cards remain face-down, flip 2 Event cards at the end of every player's turn instead of 1.** There is no Sunset Tax.

| Mode | Missions | Clocks | Starting Clutter | Time Flies | Primary Target Group | Experienced Adults Win Rate (300 Seeds) | Superhuman AI Win Rate (100 Seeds) | Nail-Biter Rate (Experienced) | Early Wipe Rate | Hydrogen Playtest (10 Games) |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Beginner** (printed) | 10 | 7 | 1 (Center) | Boxed | Ages 6+ and first game (91.3% Casual Family) | Not run | 100.0% | 13.3% (Casual) | 0.0% | Not run |
| **Standard** | 15 | 6 | 2 (Top and Bottom Center) | Included | Balanced family and adult play (46.3% Mixed Family) | 70.0% | 75.0% | 64.3% | 0.0% | 9 of 10 |
| **Hard** | 17 | 6 | 2 (Top and Bottom Center) | Included | Sharp adult challenge (19.0% Mixed Family) | 40.0% | 53.0% | 66.0% | 0.0% | 7 of 10 |

If a family prefers one notch gentler, subtracting 1 Mission keeps the exact same rule: **14 Missions** gives **81.0%** Experienced Adults (`58.3%` Mixed Family, `85.0%` Superhuman AI, `9` of `10` Hydrogen) and **16 Missions** gives **53.0%** Experienced Adults (`31.7%` Mixed Family, `66.0%` Superhuman AI, `6` of `10` Hydrogen).

### Bonus 1-versus-3 Mode (*The Friday Balagan Gremlin!*, 3-Card and 5-Blocked Edition)

Keep the zero-reprint rules from Wave 8 (draw 1 of the 4 Helpers randomly as the Gremlin, 6 Clocks, 2 starting Tools, Team Chore flips 1 Tool up to a maximum of 3 face-up Tools, exact printed one-time *Cousin Aviel Drops By!*, and no *Snack Lure*), with two clean balance updates:

1. **The Gremlin plays 3 Slow-Down cards per round** (one at a time after all 3 Team Helpers finish: *"1 Gremlin card for each of the 3 Team Helpers"*), immediately refilling back to a 3-card hand after each card played.
2. **Total Balagan requires 5 or more Red Blocked rooms** at End of Round (instead of 4), with **10 Missions** as the default target.

| Skill Matchup | Missions | Clocks | Superhuman AI Team Win Rate (200 Seeds) | Experienced AI Team Win Rate (100 Seeds) | Clock Wins / Total Balagan Wins (200 Seeds) | Average Rounds (200 Seeds) | Hydrogen Head-to-Head Result |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| Adult Gremlin versus Kids | 8 | 6 | 83.5% | 82.0% | 18 Clock / 15 Total Balagan | 5.18 | Not run |
| **Evenly Matched (Default)** | **10** | **6** | **56.0%** | **47.0%** | **46 Clock / 42 Total Balagan** | **5.67** | **2 Team / 5 Gremlin (7 games, all Round 5 to 7)** |
| Kid Gremlin versus Sharp Adults | 11 | 6 | 39.0% | 26.0% | 51 Clock / 71 Total Balagan | 5.67 | Not run |

A gentler middle step at **9 Missions** (`65.0%` Superhuman Team, `74.0%` Experienced AI Team) is available whenever a family wants Team Shabbat to win slightly more often.

---

## 2. Track A: Clean No-Sunset-Tax Cooperative Retrain

Wave 8 evaluated *Friday Crunch Only* using an older neural-network AI that had originally been trained with Sunset Tax active. That training mismatch made the Wave 8 bot play overly cautiously and underestimated *Friday Crunch Only* performance by **13.0 to 21.3 percentage points** (`14` Missions rose from `68.0%` to `81.0%`, `15` Missions from `57.0%` to `70.0%`, `16` Missions from `38.0%` to `53.0%`, and `17` Missions from `18.7%` to `40.0%`).

Retraining cleanly without Sunset Tax (`crunch3_only_az8.bin`, best checkpoint from generation 6) brought the C++ bot tightly in line with Hydrogen playtests across unseen certification seeds.

### Full Unseen-Seed Certification Table (Clean No-Sunset-Tax Model)

| Missions | Clocks | Mixed Family Win Rate (300 Seeds) | Calibrated Light Win Rate (300 Seeds) | Experienced Adults Win Rate (300 Seeds) | Superhuman AI Win Rate (100 Seeds) | Nail-Biter Rate (Experienced) | Early Wipe Rate (All Tiers) | Average Rounds (Experienced) |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| 10 (Beginner) | 7 | Not run | Not run | Not run (91.3% Casual) | 100.0% | 13.3% (Casual) | 0.0% | 6.19 (Casual) |
| 14 | 6 | 58.3% | 71.3% | 81.0% | 85.0% | 56.0% | 0.0% | 6.12 |
| 15 | 6 | 46.3% | 58.3% | 70.0% | 75.0% | 64.3% | 0.0% | 6.36 |
| 16 | 6 | 31.7% | 46.7% | 53.0% | 66.0% | 69.7% | 0.0% | 6.49 |
| 17 | 6 | 19.0% | 35.0% | 40.0% | 53.0% | 66.0% | 0.0% | 6.59 |

Note on Beginner: the `300`-seed row uses the Casual Family tier (`274` of `300` wins, `91.3%`), matching ages 6+ first-time play, while the Superhuman AI won `100` of `100` games (`100.0%`, `1.0%` Nail-Biter Rate, `4.81` average rounds).

### Alignment Check on Hydrogen Playtest Seeds (2001 to 2010)

| Missions | Hydrogen Playtest (10 Games) | Clean Experienced AI (10 Games) | Clean Superhuman AI (10 Games) | Clean Experienced AI Nail-Biter Rate |
| :--- | :--- | :--- | :--- | :--- |
| 14 | 9 of 10 (90.0%) | 8 of 10 (80.0%) | 8 of 10 (80.0%) | 50.0% |
| 15 | 9 of 10 (90.0%) | 9 of 10 (90.0%) | 10 of 10 (100.0%) | 60.0% |
| 16 | 6 of 10 (60.0%) | 5 of 10 (50.0%) | 8 of 10 (80.0%) | 90.0% |
| 17 | 7 of 10 (70.0%) | 4 of 10 (40.0%) | 5 of 10 (50.0%) | 50.0% |

Every cooperative tier from 14 to 17 Missions maintains **0.0% Early Wipes**, tight agreement between Hydrogen and the clean neural-network AI, and strong late-game tension (`56.0%` to `69.7%` Nail-Biter Rate on 300 unseen seeds).

---

## 3. Track B: Two-Player Gremlin Neural-Network Upgrade and Why 2 Cards Per Round Failed

Wave 8's lightweight Gremlin heuristic missed how strong 3 coordinated Helpers become when they chain Errand handoffs, Mommy's free Errand, and Team Chore Tool refills. In Wave 9, we built a dedicated multi-ply two-player Information-Set Monte Carlo Tree Search engine with separate Team and Gremlin neural networks (`shabbat_gremlin_az`), verified zero-cheating hidden-deck invariance, 72-card conservation, and gradient checks.

### Proof of Strength and Hydrogen Alignment (2 Cards Per Round)

| Benchmark (2 Gremlin Cards Per Round, 4 or More Red Blocked, 6 Clocks) | Missions | Team Wins | Team Win Rate | Clock Wins | Total Balagan Wins | Average Rounds |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| Old Heuristic Team versus Old Heuristic Gremlin (100 seeds) | 6 | 54 of 100 | 54.0% | 38 | 8 | 5.65 |
| Old Heuristic Team versus Neural-Network Gremlin (100 seeds) | 6 | 58 of 100 | 58.0% | 25 | 17 | 5.49 |
| Neural-Network Team versus Old Heuristic Gremlin (100 seeds) | 6 | 97 of 100 | 97.0% | 2 | 1 | 4.30 |
| Hydrogen Head-to-Head (Seeds 3201 to 3208) | 6 | 7 of 8 | 87.5% | 1 | 0 | 4.50 |
| Neural-Network Self-Play (Seeds 3201 to 3208) | 6 | 8 of 8 | 100.0% | 0 | 0 | 4.25 |
| Hydrogen Head-to-Head (Seeds 3201 to 3208) | 7 | 6 of 8 | 75.0% | 0 | 2 | 5.13 |
| Neural-Network Self-Play (Seeds 3201 to 3208) | 7 | 8 of 8 | 100.0% | 0 | 0 | 4.75 |

Note on average rounds for the 7-Mission Hydrogen row: Team's 6 wins averaged `5.33` rounds, and all 8 games combined averaged `5.13` rounds (`41` total rounds). Once the AI became truly strategic, it matched Hydrogen head-to-head play: **2 Gremlin cards per round is structurally too weak** against sharp 3-Helper teamwork.

### Failed 2-Card Tuning Attempts (200 Unseen Seeds Each)

| Variant (All 2 Gremlin Cards Per Round, 4 or More Red Blocked) | Missions | Clocks | Team Wins | Team Win Rate | Clock Wins | Total Balagan Wins | Average Rounds |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| Standard 2 Cards, Tool Refills On | 6 | 6 | 195 of 200 | 97.5% | 3 | 2 | 4.25 |
| Standard 2 Cards, Tool Refills On | 8 | 6 | 185 of 200 | 92.5% | 10 | 5 | 5.10 |
| Standard 2 Cards, Tool Refills On | 12 | 6 | 141 of 200 | 70.5% | 39 | 20 | 6.67 |
| Shorter Clock (5 Clocks), Tool Refills On | 8 | 5 | 181 of 200 | 90.5% | 18 | 1 | 4.93 |
| No Team Chore Tool Refills | 8 | 6 | 160 of 200 | 80.0% | 28 | 12 | 4.95 |
| No Team Chore Tool Refills (Cross-Check, 100 Seeds) | 8 | 6 | 86 of 100 | 86.0% | 11 | 3 | 4.92 |

Even pushing to 12 Missions, cutting the Clock to 5, or stripping out Tool refills still left Team Shabbat winning 70.5% to 97.5% of games.

---

## 4. Track C: Converging on 3 Gremlin Cards Per Round, 5 or More Red Blocked Rooms, and 10 Missions

Giving the Gremlin **3 Slow-Down cards per round** (*1 Gremlin card for each of the 3 Team Helpers*) immediately fixed the action-economy imbalance while keeping the round easy to teach.

### Comparing 4 or More Red Blocked versus 5 or More Red Blocked (6 Clocks, 200 Unseen Seeds)

| Blocked Limit | Missions | Team Wins | Team Win Rate | Clock Wins | Total Balagan Wins | Average Rounds | Cross-Check (Core Team Net) |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| 4 or more Red Blocked | 5 | 150 of 200 | 75.0% | 11 | 39 | 3.81 | Not run |
| 4 or more Red Blocked | 6 | 138 of 200 | 69.0% | 11 | 51 | 4.20 | Not run |
| 4 or more Red Blocked | 7 | 98 of 200 | 49.0% | 20 | 82 | 4.39 | 121 of 200 (60.5%) |
| 4 or more Red Blocked | 8 | 65 of 200 | 32.5% | 24 | 111 | 4.44 | Not run |
| 5 or more Red Blocked | 6 | 194 of 200 | 97.0% | 3 | 3 | 4.34 | 188 of 200 (94.0%) |
| 5 or more Red Blocked | 7 | 173 of 200 | 86.5% | 19 | 8 | 4.81 | 169 of 200 (84.5%) |
| 5 or more Red Blocked | 8 | 167 of 200 | 83.5% | 18 | 15 | 5.18 | 145 of 200 (72.5%) |
| 5 or more Red Blocked | 9 | 130 of 200 | 65.0% | 38 | 32 | 5.58 | Not run |
| **5 or more Red Blocked** | **10** | **112 of 200** | **56.0%** | **46** | **42** | **5.67** | **89 of 200 (44.5%)** |
| 5 or more Red Blocked | 11 | 78 of 200 | 39.0% | 51 | 71 | 5.67 | Not run |

Under **4 or more Red Blocked rooms and 7 Missions**, the neural-network balance looked near 50/50 on paper (`49.0%`), yet in actual Hydrogen head-to-head play on fresh seeds 3501 to 3508, **Team Shabbat swept 8 to 0** (average `4.63` rounds, repeatedly stalling the Gremlin at `3` of `4` Blocked rooms). Games also ended very quickly at `4.39` rounds because Total Balagan dominated (`82` of `102` Gremlin wins).

Raising the threshold to **5 or more Red Blocked rooms and 10 Missions** solved both issues at once:
- It stretched matches to a crisp **5.67 average rounds** (about 15 minutes at the kitchen table).
- It created a **nearly exact twin threat**: **46 Clock wins and 42 Total Balagan wins** in 200 unseen games (neither win condition dominates).
- In Hydrogen head-to-head testing, **every single game was a dramatic Round 5 to 7 finish**.

### Final Hydrogen Head-to-Head Results (Fresh Seeds 3501 to 3507)

Game 8 (`3508`) was stopped early after quota reached to save tokens. Results for the **7 completed games** of **3 Gremlin cards per round, 5 or more Red Blocked rooms, 6 Clocks, and 10 Missions**:

| Game | Seed | Random Gremlin Helper | Winner | End Condition | Rounds | Missions Done | Blocked Rooms at End |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| 1 | 3501 | Abba | Gremlin Win | Total Balagan | 5 | 7 of 10 | 5 of 5 |
| 2 | 3502 | Nael | Gremlin Win | Shabbat Clock | 6 | 9 of 10 | 4 of 5 |
| 3 | 3503 | Mommy | Gremlin Win | Total Balagan | 6 | 8 of 10 | 5 of 5 |
| 4 | 3504 | Mekimi | Gremlin Win | Shabbat Clock | 6 | 9 of 10 | 4 of 5 |
| 5 | 3505 | Abba | Team Win | Completed All Missions | 6 | 10 of 10 | 4 of 5 |
| 6 | 3506 | Nael | Team Win | Completed All Missions | 7 | 10 of 10 | 4 of 5 |
| 7 | 3507 | Mommy | Gremlin Win | Shabbat Clock (also 5 of 5 Blocked) | 6 | 8 of 10 | 5 of 5 |

- **7-Game Head-to-Head Totals:** Team **2 wins (28.6%)**, Gremlin **5 wins (71.4%)**, with **3 Clock wins and 2 Total Balagan wins** and an average length of **6.00 rounds**.
- **Closeness of the Match:** Games 2 and 4 missed a Team win by just **1 Mission (`9` of `10`)** on Round 6, and **both Team wins (Games 5 and 6) were staring down `4` of `5` Red Blocked rooms**. Neither side achieved a steamroll. By comparison, the neural-network AI went `6` of `8` (`75.0%`, `1` Clock win, `1` Total Balagan win, `6.13` average rounds) across seeds 3501 to 3508.

### Skill Matchup Table (3 Gremlin Cards, 5 or More Red Blocked, 6 Clocks, 100 Seeds Each)

Ran locally in C++ (seeds 1001 to 1100) using the winning Gremlin neural-network model to calibrate the **8 / 10 / 11 Mission skill dial** (plus 9 Missions as a gentler middle option):

| Missions | Experienced Team versus Experienced Gremlin (100 Simulations Each) | Casual Team versus Smart Gremlin (100 Simulations) | Smart Team versus Casual Gremlin (100 Simulations) | Superhuman AI (250 Simulations, 200 Seeds) |
| :--- | :--- | :--- | :--- | :--- |
| 8 | 82.0% (5 Clock / 13 Balagan) | 16.0% (26 Clock / 58 Balagan) | Not run | 83.5% (18 Clock / 15 Balagan) |
| 9 | 74.0% (9 Clock / 17 Balagan) | 7.0% (30 Clock / 63 Balagan) | 71.0% (22 Clock / 7 Balagan) | 65.0% (38 Clock / 32 Balagan) |
| **10 (Default)** | **47.0% (19 Clock / 34 Balagan)** | **0.0% (32 Clock / 68 Balagan)** | **55.0% (34 Clock / 11 Balagan)** | **56.0% (46 Clock / 42 Balagan)** |
| 11 | 26.0% (29 Clock / 45 Balagan) | Not run | 38.0% (48 Clock / 14 Balagan) | 39.0% (51 Clock / 71 Balagan) |

How to read that table for family night:
- **10 Missions** is sharply balanced when both sides know the game (`47.0%` Experienced, `56.0%` Superhuman, `55.0%` Smart Team against a casual Gremlin).
- **8 Missions** is the recommended dial when an adult Gremlin faces kids (and if the adult plays full-strength, jumping down to 6 or 7 Missions keeps it breezy at `97.0%` or `86.5%` Superhuman Team). **9 Missions** (`74.0%` Experienced, `65.0%` Superhuman) is the gentle middle step.
- **11 Missions** lands right at `38.0%` Team when a casual or kid Gremlin plays against sharp adults (and `39.0%` in Superhuman play), giving the kid Gremlin genuine winning chances.

### Random-Helper Fairness Breakdown (10 Missions, 200 Unseen Seeds)

| Randomly Drawn Gremlin Helper | Team Wins | Team Win Rate |
| :--- | :--- | :--- |
| Abba | 32 of 50 | 64.0% |
| Nael | 36 of 50 | 72.0% |
| Mommy | 18 of 50 | 36.0% |
| Mekimi | 26 of 50 | 52.0% |

Mommy is the strongest Team helper to remove from Team Shabbat (her free Errand and Cluttered-room pickup matter most), followed by Mekimi's board-wide jump, Abba's Clutter Guard and solo unblock, and Nael's Learning Tower power. Drawing the Gremlin randomly each game keeps variety high and avoids picking on any single character.

---

## 5. Ready for Option 3 Webapp Integration

Both final rulebooks and AI models are ready whenever you decide to update the React and TypeScript webapp (`src/`) in a future session:

- **Exported Gremlin Neural-Network Weights (JSON):** `sim/runs/wave9/gremlin_az/final_gremlin_weights.json` (`387,896` bytes, valid JSON containing `format`, `dims`, `team_v`, `team_p`, `grem_v`, and `grem_p` ready for a client-side Web Worker).
- **Winning Cooperative Model (Binary):** `sim/runs/wave9/regular/crunch3_only_az8.bin` (clean no-Sunset-Tax *Friday Crunch Only* model).
- **Updated Gemini App Rulebook Brief:** `gemini_app_rulebook_brief.md` (mirrored to `sim/runs/wave8/GEMINI_APP_RULEBOOK_BRIEF.md` and `sim/runs/wave9/GEMINI_APP_RULEBOOK_BRIEF.md`).
- **Deterministic Verification Script:** `scratch/wave9_verify.py` verifies every cited percentage, count, formatting constraint, and git safety invariant against the raw JSON files in `sim/runs/wave9/`.
