# Gemini App Master Prompt: *Preparing for Shabbat — Cooper Family Edition* (Rulebook PDF, Google Drive Save, and Webapp + Strongest Neural-Network AI)

> **How to use this file:**
> 1. Open **Gemini App** with your **GitHub** (`JoshCooper417/Shabbat-game`, branch `house-rules-sim`) and **Google Drive** connected (or upload/attach the repo zip + the files below).
> 2. Make sure Gemini has access to these three existing assets:
>    - `print-pack/04_Small_Booklet/small_booklet_page_01.png` (illustrated cover art, `825×1125 px`)
>    - `sim/runs/wave9/regular/final_coop_weights.json` (**272,238 bytes**, format `MAZ1`, strongest Cooperative neural network)
>    - `sim/runs/wave9/gremlin_az/final_gremlin_weights.json` (**387,896 bytes**, format `GAZ1`, strongest two-player Gremlin neural network)
>    - *(Already live in both places: GitHub branch [`house-rules-sim`](https://github.com/JoshCooper417/Shabbat-game/tree/house-rules-sim) includes `sim_cpp/src/`, `sim_cpp/Makefile`, `sim/runs/wave9/regular/final_coop_weights.json`, `sim/runs/wave9/gremlin_az/final_gremlin_weights.json`, and `sim/runs/wave9/GEMINI_APP_MASTER_PROMPT.md`; Google Drive folder [`Wave9_AI_Weights_And_Prompt`](https://drive.google.com/drive/folders/1CnVu5TCE_n41V4WF5tIXZ-f2Nzx_tjLw) [ID `1CnVu5TCE_n41V4WF5tIXZ-f2Nzx_tjLw`] holds `final_coop_weights.json` [`1GYEFshgqo42rS_SYLAl8cTWJBq9KMkTJ`], `final_gremlin_weights.json` [`1RcnzucpttnCrw_pBpgFWhFNmQAnWAMZ9`], and `GEMINI_APP_MASTER_PROMPT.md` [`1-7DpATukXnq-W5oCM0ljc_i0LC2JELOV`].)*
> 3. Copy **everything below the horizontal line** and paste it into Gemini App.

---

## MASTER PROMPT FOR GEMINI APP

You are completing the final production release of **Preparing for Shabbat — Cooper Family Edition**, an already-printed 72-card family board game (1 to 4 players, ages 6+, about 15 to 20 minutes per game, set in Givot Eden with 4 3D-printed family helpers: Abba, Nael, Mommy, and Mekimi).

You have **two integrated jobs** to execute end-to-end without skipping verification:

1. **Part 1 — Rulebook Rewrite, Print-Ready 16-Page PDF, Booklet PNGs, and Google Drive Upload:** Rewrite `RULES.md` in calm, human editorial prose, generate a print-ready 16-page pocket booklet PDF (`Preparing_for_Shabbat_Rulebook_16pp_v2.pdf`) plus updated page PNGs (`small_booklet_page_01.png` to `small_booklet_page_16.png`, preserving the illustrated cover), regenerate web booklet assets, and save the final PDF and page PNGs to Google Drive (keeping the original files intact as backups).
2. **Part 2 — Webapp Upgrade with Strongest Trained Neural Networks:** Update the existing React 19 / TypeScript 5.7 / Vite 6 webapp (`JoshCooper417/Shabbat-game`, `src/`) with both finalized Wave 9 game modes (**Regular Cooperative: Friday Crunch Only** and **Bonus 1-versus-3: The Friday Balagan Gremlin!**) plus a **pure client-side TypeScript Web Worker AI** running our two strongest trained neural networks (`final_coop_weights.json` and `final_gremlin_weights.json`) with strict zero-cheating determinized search, parity tests, and passing builds.

### Hard Constraints (Never Break These)
- **Zero card reprints.** Every card name, number, count, zone, icon, and helper power printed in the 72-card deck stays intact.
- **No invented rules.** Include *only* the exact verified rules in Sections 2, 3, and 4 below:
  - Regular Cooperative has **no Sunset Tax**, **no *Time Flies* removal in Standard or Hard**, and **no extra house rules** beyond the one-sentence Friday Crunch rule.
  - Gremlin mode picks **1 of the 4 Helpers randomly** each game (never single out Mekimi permanently), has **no *Snack Lure*** action, uses the **exact printed one-time *Cousin Aviel Drops By!*** card, plays **3 Slow-Down cards per round** (1 per Team Helper) with immediate refill to 3 after each card, and wins by Total Balagan at **5 or more Red Blocked rooms** at End of Round.
- **Exact Friday Crunch wording:** Always write **"at the end of every player's turn"** (never "at the end of every round" or "once per round" for Event card flips).
- **Honest difficulty disclaimer:** Explicitly note that all win rates in Section 4 come from C++ simulation benchmarks (plus Hydrogen LLM playtests), **not** measured human family playtests. Real families should adjust by 1 Mission card up or down after a few games at the table.
- **Zero AI-default prose or layout tells.** Follow every rule from `erkamyaman/unslop-anything` listed in Section 5.
- **Zero backend required for the webapp.** Both neural networks run 100% locally in the browser inside a Web Worker. Do **not** drop the neural networks for a hand-coded heuristic.
- **Preserve visual quality.** Keep the webapp's existing "Living Shabbat Table" UI quality (mobile-first + desktop layout, Tap/Hover Sightlines, tucked Errands, sunset candlelight).

---

## 1. Complete Verified 72-Card Deck Inventory

Every single card in the printed box (verify your final rulebook appendix sums to **72**):

### Helpers (4 cards, #01 to #04) + 4 Matching 3D-Printed Figures
- **#01 Abba** (starts Top-Left corner; Turn 1)
- **#02 Mommy** (starts Bottom-Right corner; Turn 3)
- **#03 Nael** (starts Top-Right corner; Turn 2)
- **#04 Mekimi** (starts Bottom-Left corner; Turn 4)

### Double-Sided Room Cards (12 cards, #05 to #16)
Bright illustrated room on the front (Clear when upright, Cluttered when turned sideways). Red-striped **Blocked** side on the back. Zone color and icon stay visible on both sides.

| Zone | Color & Icon | Card # | Room Names | Qty |
| :--- | :--- | :--- | :--- | :--- |
| **Kitchen** | Orange, Chef's Hat | #05 to #07 | The Giant Island; Mixer Counter (Plata & Kumkum); The Fridge | 3 |
| **Downstairs Balagan** | Teal, Toy Blocks | #08 to #10 | The Mamad (Playroom); The Salon; Sink & Dishwasher | 3 |
| **Table** | Blue, Shabbat Candles | #11 to #13 | The Dining Table; Shabbat Candles Cabinet; Chairs | 3 |
| **Upstairs** | Purple, Stairs & Star | #14 to #16 | The Bathtub; The Shower; The Bedrooms | 3 |

### Mission Cards (18 cards, #17 to #34)

**Team Chores (10 cards, marked `TEAM CHORE · 2+`)**

| Zone | Card # & Exact Printed Title | Qty |
| :--- | :--- | :--- |
| Kitchen | #18 Fill Kumkum & Set Plata Timer; #27 Learning Tower Bake-Off; #31 Clear the Giant Island | 3 |
| Downstairs | #28 Mamad Toy Avalanche; #32 The Great Salon Reset | 2 |
| Table | #20 High Chair & Chair Stack; #29 Set the Shabbat Table; #33 Shabbat Candles Ready | 3 |
| Upstairs | #21 Lay Out the Shabbat Outfits; #30 Bath Time Splash Squad | 2 |

**Errands (8 cards, marked `ERRAND · Start → End`)**

| Start Zone | End Zone | Card # & Exact Printed Title | Qty |
| :--- | :--- | :--- | :--- |
| Kitchen | Table | #17 Challah: Mixer to Oven; #22 Half Baked Harvest Showstopper | 2 |
| Downstairs | Table | #23 Shabbat Flowers to the Center | 1 |
| Downstairs | Upstairs | #25 Herd the Kids Upstairs for Baths | 1 |
| Table | Downstairs | #19 Dishwasher Round #3 | 1 |
| Table | Kitchen | #24 Mystery Table Pile | 1 |
| Upstairs | Downstairs | #26 Dressed Kids Downstairs—Keep 'Em Clean! | 1 |
| Upstairs | Table | #34 Everyone in Shabbat Clothes! | 1 |

### Household Tools (10 cards, #35 to #44)
- **#35 to #38 Ice Coffee Boost** (×4, Reusable): Turn **1 or 2 Cluttered rooms** anywhere on the board upright to Clear. Cannot fix Red Blocked rooms. Discard to the Event Discard Pile (Tool Discard Pile in Gremlin mode).
- **#39 to #41 Strategic Snack Summons** (×3, Reusable): Pull **any 1 teammate** from anywhere on the board straight into your room (their carried Errands come with them). Discard to the Event Discard Pile (Tool Discard Pile in Gremlin mode).
- **#42 to #44 Cousin Aviel Drops By!** (×3, One-Time Shield): Place face-up on the leftmost unshielded face-down Clock card. The next time that Clock card would flip for any reason, return Cousin Aviel to the box instead. Multiple shields may guard consecutive face-down Clock cards.

### Slow-Downs (18 cards, #45 to #62)
- **Single-Zone (15 cards):** Kitchen #45 to #47 (3); Downstairs #48 to #51 (4); Table #52 to #55 (4); Upstairs #56 to #59 (4).
- **Double Trouble (2 cards):**
  - #60 **Challah Flour Trail!** (Kitchen, then Downstairs)
  - #61 **Table-to-Upstairs Whirlwind!** (Table, then Upstairs)
- **Time Flies (1 card):**
  - #62 **"Wait—Shabbat Is at WHAT Time?!"** (1 Clock Flip right away, then 1 Kitchen Slow-Down, then return this card to the box)

### Shabbat Clock (10 cards, #63 to #72)
- **#63 to #71 Friday Afternoon** (×9)
- **#72 Shabbat Begins!** (×1)

**Check total:** 4 + 12 + 18 + 10 + 18 + 10 = **72 cards**.

---

## 2. Mode 1 Exact Rules: Regular Cooperative (*Friday Crunch Only*)

### The One-Sentence House Rule Beyond the Printed Box
> **When 3 or fewer Clock cards remain face-down, flip 2 Event cards at the end of every player's turn instead of 1.**

Everything else uses the printed rules. Do **not** include any Sunset Tax.

### Setup
1. **Build the 3×3 House:** Shuffle the 12 Room cards and deal 9 upright (**Clear**) in a 3×3 grid with about 1 inch between cards so rooms turn sideways cleanly. Confirm all 4 House Zones appear; if any Zone is missing, swap the bottom-right room for a random set-aside room of that missing Zone. Box the 3 unused rooms.
2. **Starting Clutter:**
   - **Beginner:** Turn **Center** sideways (**Cluttered**). Leave the other 8 rooms upright (**Clear**).
   - **Standard and Hard:** Turn **Top-Center** and **Bottom-Center** sideways (**Cluttered**). Leave the other 7 rooms upright (**Clear**).
3. **Place the 4 Helpers:** All 4 Helpers play every game regardless of player count:
   - **Abba** Top-Left, **Nael** Top-Right, **Mommy** Bottom-Right, **Mekimi** Bottom-Left.
   - **Turn order every round:** Abba, then Nael, then Mommy, then Mekimi.
   - **Player splits:** 4 players = 1 Helper each. 3 players = one player takes 2 Helpers, others take 1 each. 2 players = Player 1 takes Abba and Mommy; Player 2 takes Nael and Mekimi (so turns alternate). 1 player = control all 4.
4. **Deal the Missions:** Shuffle all 18 Mission cards. Deal the mode's count (Section 4) and box the rest unseen. Flip 4 face-up into the Mission Row; stack the rest face-down as the Mission Deck. Leave space for the Done Pile.
5. **Build the Shabbat Clock:** Put **Shabbat Begins!** face-down on the far right, with `N-1` *Friday Afternoon* cards face-down to its left (6 total for Standard and Hard, 7 total for Beginner). Box the remaining Clock cards.
6. **Tools & Event Deck:** Shuffle all 10 Tools face-down. Place **2 face-up** in the Family Toolbox, box **4 unseen**, and shuffle the **remaining 4** with the Slow-Downs (**17** in Beginner with *Time Flies* boxed; **18** in all other modes) to form the Event Deck (21 cards in Beginner, 22 cards in all other modes). Leave space for the Event Discard Pile.

### Turn Structure (2 Steps)
1. **Take up to 2 Actions** in any order (repeats allowed, stopping early allowed; free bonuses may happen before, between, or after your 2 Actions).
   - **Move (1 Action):** Walk 1 room up, down, left, or right (no diagonals). You can enter and leave Clear, Cluttered, and Blocked rooms.
   - **Tidy Room (1 Action):** Turn a sideways Cluttered room upright to Clear (1 Helper), or flip a red Blocked room straight back to Clear (requires 2+ Helpers in that room, or Abba alone).
   - **Do a Mission (1 Action):**
     - *Team Chore:* With 2+ Helpers in a Clear room matching the Zone (or Cluttered with Nael and a teammate), move the card straight to the Done Pile.
     - *Errand:* Pick up in a Clear room matching the Start Zone (place on your Helper card, no carry limit). Deliver in a Clear room matching the End Zone (move 1 carried Errand to the Done Pile).
     - *Free Handoff (0 Actions):* Anytime during your Step 1, give or take any number of carried Errands with any teammate standing in your same room.
     - *Instant Refill:* Whenever a Mission leaves the Mission Row (completed or picked up), immediately flip the top card of the Mission Deck so 4 remain face-up (while cards remain).
   - **Use a Household Tool (1 Action, from any room):** Play any face-up Tool from the Family Toolbox.
2. **Flip Event Card(s) (Friday Crunch Rule):**
   - Count how many Clock cards remain face-down (a Clock card with a *Cousin Aviel* shield on top still counts as face-down until it is flipped).
   - If **4 or more** Clock cards remain face-down: flip **1** Event card.
   - If **3 or fewer** Clock cards remain face-down: flip **2** Event cards, one at a time, resolving the first completely before flipping the second.
   - If the Event Deck is empty when you need to draw, shuffle the Event Discard Pile face-down first.
   - Resolve each Event:
     - **Tool:** Place face-up in the Family Toolbox (no cap).
     - **Slow-Down:** Scan matching Zone left to right, top to bottom (skipping Blocked rooms). If any room is Cluttered, flip the first Cluttered room to Red Blocked. Otherwise, if any room is Clear, turn the first Clear room sideways to Cluttered. If all matching rooms are already Blocked, nothing happens. Discard.
     - **Double Trouble:** Resolve a normal Slow-Down for the left Zone first, then the right Zone. Discard.
     - **Time Flies:** Do 1 Clock Flip right away (*Shabbat Begins!* loses immediately unless *Cousin Aviel* shields it), resolve 1 Kitchen Slow-Down, and return *Time Flies* to the box.

**End of Round (only after Mekimi's turn):** Do 1 Clock Flip (or box a *Cousin Aviel* shield resting on that leftmost face-down Clock card). If *Shabbat Begins!* flips, the family loses. Otherwise start the next round with Abba.

### Win & Loss Conditions
- **Win immediately** the instant the final Mission reaches the Done Pile (Mission Row, Mission Deck, and all Helper cards are empty).
- **Lose immediately** if *Shabbat Begins!* flips face-up (at End of Round or from *Time Flies*) without a *Cousin Aviel* shield protecting it.

### The 4 Cooper Helper Superpowers
- **Abba:** *Solo Cleanup* — unblock a Red Blocked room alone (1 Action). *Clutter Guard (always on)* — while Abba stands in a Cluttered room, Slow-Downs cannot flip it Red Blocked (that Zone's hit is canceled; on Double Trouble the other Zone still resolves).
- **Nael:** *Learning Tower Power (always on)* — while Nael shares a **Cluttered** room with a teammate, either one can finish a Team Chore there on either player's turn (not in Blocked rooms).
- **Mommy:** *Errand Express (your turn)* — once per turn, Pick Up or Deliver 1 Errand for free (before, between, or after your 2 Actions). Mommy can also Pick Up and Deliver in **Cluttered** rooms (not Blocked).
- **Mekimi:** *Turbo Crawl (your turn)* — whenever Mekimi spends 1 Action to Move, jump straight into any room on the board.

### Key Edge Cases
- **Empty Mission Row check:** If fewer than 4 Missions remain total, do not refill past the deck running out.
- **Double Crunch reshuffle:** If the Event Deck runs out on the 1st flip of a 2-card Crunch turn, reshuffle the Discard Pile before flipping the 2nd.
- **Time Flies + Friday Crunch:** Because the Event draw count is locked in at the start of Event flipping, if *Time Flies* flips on a **1-card** turn (`4` face-down Clock cards remaining) and drops the Clock from `4` to `3`, do **not** flip a second Event card on that same turn; 2-card Friday Crunch begins on the *next* player's turn.
- **Multiple Cousin Aviel shields:** You may stack shields on consecutive face-down Clock cards, up to the number of face-down Clocks remaining. A shielded Clock card still blocks the leftmost slot until the next Clock Flip consumes its shield and returns Cousin Aviel to the box.
- **Beginner note:** Beginner keeps the printed setup (10 Missions, 7 Clocks, 1 starting clutter in the Center, *Time Flies* boxed). Dropping Sunset Tax makes Beginner welcoming for ages 6+.

### Room States Table ("What You Can Do")
Include a crisp 3-row table (Clear, Cluttered, Blocked) showing Move, Tidy/Unblock, Team Chore, Errand Pick Up/Deliver, Free Handoff, and Tool use using plain words (**Yes**, **Only with Nael**, **Only on Mommy's turn**, **2+ Helpers or Abba**, **No**) — never emoji checkmarks or X symbols.

---

## 3. Mode 2 Exact Rules: *The Friday Balagan Gremlin!* (Bonus 1-versus-3 Mode)

**3-Card / 5-Blocked / 6-Clock Edition.** One player becomes a playful Friday troublemaker trying to bury the house in balagan before Shabbat begins; the other 1 to 3 players team up as the remaining Cooper Helpers.

### Setup (Changes from Regular Cooperative)
1. **Pick the Gremlin Randomly:** Shuffle the 4 Helper Power Cards face-down and draw 1 at random. That Helper is the **Gremlin** for this game (never single out one character permanently). Place the Gremlin's 3D figure in the **Center** room. The other 3 Helpers are **Team Shabbat** and start in their printed corner rooms. *(The drawn Gremlin Helper does not play on Team Shabbat and grants no Team superpower this game.)*
2. **Build the 3×3 House:** Same 9-room shuffle with all 4 Zones present, and **2 starting Cluttered rooms** (Top-Center and Bottom-Center).
3. **Separate Tools and Slow-Downs (No Event Deck):**
   - **Tools (10 cards):** Shuffle face-down. Place **2 face-up** in the Family Toolbox and stack the remaining **8 face-down** as the **Tool Deck**. Leave space for a **Tool Discard Pile**.
   - **Slow-Downs (18 cards):** Shuffle **all 18 Slow-Downs** (including both *Double Trouble* cards and *Time Flies*) into a **Gremlin Deck**. The Gremlin draws **3 cards** into a private hand (keep hidden from Team Shabbat). Leave space for a **Gremlin Discard Pile**.
4. **Deal Missions & Clock:**
   - Shuffle all 18 Missions. Default is **10 Missions** (4 face-up in the Mission Row, 6 face-down in the Mission Deck, 8 boxed). *Skill dial: use **8 Missions** if an adult is Gremlin against kids (or **9 Missions** for a gentler step down), or **11 Missions** if a kid is Gremlin against sharp adults.*
   - Build a **6-card Shabbat Clock** (5 *Friday Afternoon* + *Shabbat Begins!* face-down on the far right; 4 boxed).

### Round Order (Clean End-of-Round)
1. **Team Shabbat Turns:** All **3 Team Helpers** take their turns in clockwise order (skipping whichever Helper is the Gremlin).
   - Each Team Helper takes normal printed turns (2 Actions, Free Handoff, printed Helper superpower).
   - **Do NOT flip an Event card** after Team turns.
   - **No *Snack Lure*** and no extra invented actions. Use only the 4 printed actions.
   - **Tool Refill on Team Chores:** Whenever Team Shabbat completes a **Team Chore**, flip the top card of the **Tool Deck** face-up into the Family Toolbox, **up to a maximum of 3 face-up Tools**. (If the Toolbox already holds 3 Tools, skip drawing. If the Tool Deck is empty, reshuffle the Tool Discard Pile first.) Completing an **Errand** does *not* flip a Tool.
   - **Reusable & One-Time Tools:** *Ice Coffee Boost* and *Strategic Snack Summons* go to the Tool Discard Pile when played (so they can return when the Tool Deck reshuffles). *Snack Summons* can only pull a Team Helper, never the Gremlin. *Cousin Aviel Drops By!* keeps its exact printed rule: place on the leftmost unshielded face-down Clock card, and return it to the box after it absorbs 1 Clock Flip.
2. **Gremlin Turn (3 Slow-Down Cards, One at a Time — 1 Card for Each of the 3 Team Helpers):**
   - For Play 1, choose 1 card from your hand of 3 and move your 3D Gremlin figure straight into **any room card matching a Zone printed on that card** (you jump directly; no walking path needed):
     - **Single-Zone Slow-Down:** Hit the room you landed on: Clear turns sideways to **Cluttered**; Cluttered flips to **Red Blocked** *(unless Abba is on Team Shabbat and standing in that Cluttered room, in which case **Abba's Clutter Guard cancels the flip**)*. If the room you landed on is **already Red Blocked**, automatically hit that Zone using the normal left-to-right, top-to-bottom scan (1st Cluttered becomes Blocked, else 1st Clear becomes Cluttered). Discard the card to the Gremlin Discard Pile.
     - **Double Trouble:** Land on any room matching either Zone on the card and hit it (or auto-scan that Zone if it is already Blocked). Then automatically scan the **other** Zone on the card (1st Cluttered becomes Blocked, else 1st Clear becomes Cluttered). Abba's Clutter Guard protects against both hits. Discard the card.
     - **Time Flies:** Land on any **Kitchen** room, trigger **1 Clock Flip immediately** (blocked by *Cousin Aviel* if shielded; flipping *Shabbat Begins!* wins right away for the Gremlin), apply the Kitchen clutter hit to your chosen room (or auto-scan Kitchen if already Blocked), then **return *Time Flies* to the box**.
   - **Immediately refill** your hand back to **3 cards** after each card played (after Play 1, Play 2, and Play 3). If the Gremlin Deck is empty, reshuffle the Gremlin Discard Pile first.
   - Repeat for Play 2 and Play 3.
3. **End of Round (after the Gremlin's 3rd card):**
   - Do **1 Clock Flip** (or box a *Cousin Aviel* shield resting on it). If *Shabbat Begins!* flips, the Gremlin wins.
   - Count **Red Blocked** rooms. If **5 or more rooms are Red Blocked**, the Gremlin wins by **Total Balagan**.
   - Otherwise start the next round with the first Team Helper.

### Win Conditions
- **Team Shabbat wins immediately** the instant the final Mission reaches the Done Pile (even if 5 rooms are currently Blocked; Total Balagan is only checked at End of Round).
- **The Gremlin wins** if *Shabbat Begins!* flips face-up (at End of Round or from *Time Flies*) **OR** if **5 or more rooms are Red Blocked** at End of Round.

---

## 4. Verified Wave 9 Difficulty Tables (Simulation Ground Truth — Do Not Alter Numbers)

> **Important honesty note for the rulebook:** All percentages below are **C++ neural-network simulator benchmarks and Hydrogen LLM playtests, not measured human playtest data**. "Experienced AI" (`150` simulations/turn in Cooperative, `100` in Gremlin) and "Mixed Family" (learned bot on Abba & Mommy, simple greedy bot on Nael & Mekimi) are simulator proxies. Real human families may perform below *or* above these benchmarks (for example, Hydrogen tied our `2,000`-simulation Cooperative AI `31–31` across seeds `2001`–`2010` and led `7–5` at `17` Missions). Invite families to shift up or down by 1 Mission card after 3 to 5 real games.

### Regular Cooperative: *Friday Crunch Only (3 or Fewer Clocks)*

Keep **only these 3 clean modes** in the rulebook table (**Beginner**, **Standard**, **Hard**) — do not invent extra mode names like "Veteran" or "Expert":

| Mode | Missions | Clock | Starting Clutter | Time Flies | Best For | Experienced Bot Win Rate (300 Seeds) | Strongest AI Win Rate (100 Seeds) | Hydrogen 10-Game Playtest |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Beginner** (printed) | **10** | 7 | 1 (Center) | Boxed | Ages 6+ and first game (91.3% Casual Bot) | Not run | 100.0% | Not run |
| **Standard** | **15** | 6 | 2 (Top and Bottom Center) | Included | Balanced family game (46.3% Mixed Bot, 64.3% nail-biters) | **70.0%** | **75.0%** | **9/10** |
| **Hard** | **17** | 6 | 2 (Top and Bottom Center) | Included | Tough challenge (66.0% nail-biters) | **40.0%** | **53.0%** | **7/10** |

*Optional one-line footnote below the table:* **"Want one notch gentler? Subtract 1 Mission (`14` for gentler Standard with younger kids, `16` for gentler Hard)."** *(Verified background stats: `14` Missions = `81.0%` Experienced Bot, `85.0%` Strongest AI, `58.3%` Mixed Bot, `56.0%` nail-biters, `9/10` Hydrogen; `16` Missions = `53.0%` Experienced Bot, `66.0%` Strongest AI, `31.7%` Mixed Bot, `69.7%` nail-biters, `6/10` Hydrogen. Every dial has `0.0%` early wipes. Note: `18` Missions is also in the printed box if seasoned teams ever outgrow `17`.)* Mention briefly in a short tip that leaving a key delivery room Cluttered with Abba standing in it keeps Slow-Downs from flipping it Blocked while Mommy and Nael can still work there.

### Bonus 1-versus-3: *The Friday Balagan Gremlin! (3-Card / 5-Blocked / 6-Clock Edition)*

| Skill Matchup | Missions | Clock | Team Win Rate (Experienced Bot, 100 Seeds) | Team Win Rate (Strongest AI, 200 Seeds) | Hydrogen Head-to-Head Playtest |
| :--- | :--- | :--- | :--- | :--- | :--- |
| Adult Gremlin versus Kids | 8 | 6 | 82.0% | 83.5% | Not run |
| **Evenly Matched (Default)** | **10** | 6 | **47.0%** | **56.0%** | **2 Team / 5 Gremlin** (7 completed games, all Round 5 to 7; Games 2 and 4 reached 9/10 Missions) |
| Kid Gremlin versus Sharp Adults | 11 | 6 | 26.0% (38.0% versus Casual Gremlin) | 39.0% | Not run |

*Random-helper win distribution (`10` Missions, `6` Clocks, `200` Strongest AI games): Abba as Gremlin `64.0%` Team wins, Nael `72.0%`, Mommy `36.0%`, Mekimi `52.0%`. Both Gremlin win paths stay evenly balanced (`46` Clock wins and `42` Total Balagan wins), average length `5.67` rounds (about 15 minutes). **Optional family note:** Drop to **`9` Missions** (`65.0%` Strongest AI Team, `74.0%` Experienced Bot Team) if your Gremlin wins most early games; drop to `6` or `7` Missions (`97.0%` or `86.5%` Strongest AI Team) if an adult plays full-strength Gremlin against younger kids.*

---

## 5. Part 1 Deliverables: Rulebook Rewrite, Print-Ready 16-Page PDF, PNGs, and Google Drive Save

### Anti-Slop Copy & Editorial Design Standards (from `erkamyaman/unslop-anything`)
Eliminate every generated-looking pattern from the existing `RULES.md` and `print-pack/04_Small_Booklet/`:
- **No em dashes joining clauses** in prose (keep only inside exact printed card titles like *Dressed Kids Downstairs—Keep 'Em Clean!* or *"Wait—Shabbat Is at WHAT Time?!"*).
- **No exclamation marks for fake energy** (*"Just 2 Easy Steps!"*, *"Pick Any 2 Fun Actions!"*). Use calm, confident statements.
- **No middle-dot metadata strips or glued arrows** in prose (`1 to 4 players, ages 6 and up, about 15 to 20 minutes`; `Abba, Nael, Mommy, then Mekimi`).
- **No filler headings or subtitles repeating the heading.** Use plain sentence-case titles (*Your turn*, *What you are trying to do*).
- **No emoji checkmarks or X bullets.** Use plain table words (`Yes`, `No`, `With Nael`).
- **No buzzwords or narrated UI** (*seamless*, *effortless*, *thrilling*, *ultimate*, *unlock*, *supercharge*). Say *"Helper powers are on page 9."*
- **Visual bans for the PDF/PNGs:** No thick colored left-edge stripes (`edge-stripe`), no nested rounded white bordered cards (`nested-cards`), no thick colored underlines beneath sans-serif headings, no tracked small-caps eyebrow labels (`tracked-caps-label`), no drop shadows or decorative blobs.

**Voice Anchors:**
- Replace `*Official Family Rulebook · 1–4 Players · Ages 6+ · 15–20 Minutes*` with `Cooper Family Edition. 1 to 4 players, ages 6 and up, about 15 to 20 minutes.`
- Replace `### On Every Turn: Just 2 Easy Steps!` with `### Your turn`
- Replace `> **Win Right Away:** The instant your family finishes the final Mission, **Shabbat Shalom—the game ends immediately and you win!**` with `You win the moment the last Mission goes into the Done Pile. You lose if Shabbat Begins! flips face-up first.`
- Replace `> **Watch Out for Cluttered Rooms!** Slow-Downs always flip Cluttered rooms to **Red Blocked** first—Tidy messy rooms early (or stand **Abba** there with *Clutter Guard*)!` with `Slow-Downs always flip a Cluttered room to Blocked before touching a Clear room. Tidying early keeps rooms open, and Abba protects whichever Cluttered room he stands in.`

**Editorial Design Tokens:**
- Paper `#FBFAF7` (or `#FFFFFF` for home printing) · Primary ink `#1C1B19` · Secondary ink `#5C5853` · Hairline dividers `1px solid rgba(92, 88, 83, 0.28)`
- Printed Zone accents **only** where they carry real game meaning (badges, diagrams, legend): Kitchen `#C45A1A`, Downstairs Balagan `#1E7278`, Table `#28578A`, Upstairs `#6A3D82`, Blocked `#A62C2B`
- Headlines: classic serif (`Georgia`, `Lora`, `Source Serif 4`, or `ui-serif, Georgia, serif`), `1.1–1.2` line height, `text-wrap: balance`
- Body: clean legible sans (`Source Sans 3`, `system-ui`, no Inter by default), `1.45–1.55` line height, `8.0pt–9.5pt` minimum in pocket print, `0px–2px` corners, zero shadows

### 16-Page Pocket Booklet Map & Exact Print Dimensions
Target **The Game Crafter Small Booklet** specs matching the existing `small_booklet_page_01.png` (`825×1125 px` at 300 DPI = **`2.75in × 3.75in` with bleed**, `2.5in × 3.5in` trim, `0.125in` bleed on every side, keep all text inside a `0.25in` safe margin from the outer edge):

| Page | Title | Contents |
| :--- | :--- | :--- |
| **1** | Cover | Reuse existing `small_booklet_page_01.png` illustrated family cover art intact (preserve original visual style) |
| **2** | How to win & choosing helpers | Warm Givot Eden Friday afternoon intro, win/lose rule, clockwise turn order, 1/2/3/4-player helper splits |
| **3** | What is in the box | 72-card summary + 4 3D helpers, Zone legend with exact card colors and icons |
| **4** | Setup (Cooperative mode) | 6 numbered steps directly on the page (no rounded boxes), Beginner vs. Standard clutter noted |
| **5** | Table layout diagram | Crisp SVG bird's-eye diagram of 3×3 room grid, corner helpers, starting clutter, Mission Row, Done Pile, Toolbox, Event Deck/Discard, Clock line |
| **6** | Your turn | 2-step turn structure, plain-English **Friday Crunch** (*3 or fewer face-down Clocks = flip 2 Event cards at the end of every player's turn*), room states mini-key |
| **7** | The four actions | Move, Tidy Room, Do a Mission (Team Chore + Errand + Free Handoff), Use a Tool (*Ice Coffee Boost*, *Snack Summons*, *Cousin Aviel Drops By!*) |
| **8** | Events & end of round | Slow-Down scan rule, Double Trouble, Time Flies, reshuffling, End-of-Round Clock Flip, key edge cases |
| **9** | Meet the Cooper helpers | Clean 4-row table (Abba, Nael, Mommy, Mekimi) with corner, power, and 1 plain example each |
| **10** | Room states & difficulty modes | Plain-word CAN/CANNOT table, 3-mode Cooperative table (Beginner 10 / Standard 15 / Hard 17 + 1-line `14`/`16` note + honest simulation disclaimer) |
| **11** | One-round example | Full 4-helper round walkthrough using real printed card titles (*The Salon*, *Set the Shabbat Table*, *Challah*, *The Giant Island*) |
| **12** | Bonus game: The Friday Balagan Gremlin | Setup for 1-versus-3 3-Card / 5-Blocked / 6-Clock / 10-Mission mode, random Helper draw, Tool Deck separation, Gremlin hand of 3 |
| **13** | Gremlin rules & skill dial | Round order (all 3 Team Helpers, then Gremlin plays 3 cards one at a time, Clock Flip & 5+ Blocked check), Team Chore Tool refill, Single/Double/Time Flies resolution, 8/10/11 Mission skill dial |
| **14** | Kid's first-game guide (ages 6+) | Large-type, friendly 1-page summary with simple verbs, zero cross-references |
| **15** | Complete 72-card inventory | Compact serif-headed table listing every card #01 to #72, verified sum = 72 |
| **16** | Back cover: Tabletop quick reference | High-contrast cheat sheet: turn order, 4 actions, Friday Crunch trigger, Slow-Down rule, 4 helper powers, Room States, Gremlin 3-line summary |

### Build & Google Drive Save Instructions
1. Write the clean replacement Markdown rulebook to `RULES.md`.
2. Build a self-contained HTML/CSS print template with `@page { size: 2.75in 3.75in; margin: 0; }` (each page exactly `2.75in × 3.75in` with `page-break-after: always`, embedding `small_booklet_page_01.png` on Page 1).
3. Render **print-ready 16-page PDF** via Chromium headless / Playwright / WeasyPrint to `print-pack/04_Small_Booklet/Preparing_for_Shabbat_Rulebook_16pp_v2.pdf`. Verify exact page count = **16**, page size = `2.75in × 3.75in`, and visually inspect rendered PNGs of every page for zero clipped text, overflow, or overlap.
4. Rasterize pages 2–16 at 300 DPI (`825×1125 px` PNGs) to `print-pack/04_Small_Booklet/small_booklet_page_02.png` through `small_booklet_page_16.png` (keeping `small_booklet_page_01.png` untouched, or saving backups of the old PNGs in `print-pack/04_Small_Booklet/v1_backup/`).
5. Run `npm run assets` (`python3 scripts/build-web-assets.py`) so `public/assets/` updates for the webapp's `BookletModal.tsx`.
6. **Save to Google Drive** (parent folder **`Preparing for Shabbat — Cooper Family Edition (TGC Print Pack)`**, URL `https://drive.google.com/drive/folders/1F7XeV3Coa3AVcHTNjb77diLb4ymiVN2U`, ID `1F7XeV3Coa3AVcHTNjb77diLb4ymiVN2U`):
   - Upload `Preparing_for_Shabbat_Rulebook_16pp_v2.pdf` into **`04_Small_Booklet`** (Drive Folder ID **`1YR-gDhUH4jWOgbvhOwCj3yDW4JZLWnKQ`**). Do **not** delete or overwrite the existing `Preparing_for_Shabbat_Rulebook_16pp.pdf` — keep it intact as backup!
   - Also upload a copy of `Preparing_for_Shabbat_Rulebook_16pp_v2.pdf` into **`Final prints`** (Drive Folder ID **`1j_qG4m1OH8dMNhXiQJgeSSUQkMpqDB1z`**).
   - Upload the updated `small_booklet_page_02.png` to `small_booklet_page_16.png` into a new subfolder `v2_pages/` inside `04_Small_Booklet` so the original v1 PNGs stay preserved.
   - Verify each uploaded Drive file exists, is non-empty, and report its Drive URL back to the user.

---

## 6. Part 2 Deliverables: Update the Webapp (`JoshCooper417/Shabbat-game`, `src/`) with Our Strongest Neural Networks

### Existing Repo Stack & File Map
- **Stack:** React `^19.0.0`, TypeScript `^5.7.3`, Vite `^6.1.0`, Vitest `^3.0.5`, Playwright `^1.65.1`.
- **Scripts:** `npm test` (`vitest run src`), `npm run build` (`tsc -b && vite build`), `npm run test:e2e` (`playwright test` — `mobile` and `desktop`), `npm run assets` (`python3 scripts/build-web-assets.py`).
- **Existing files:** `src/App.tsx`, `src/data/cards.ts`, `src/engine/{types,setup,actions,events,helpers,movement,reducer}.ts`, `src/engine/engine.test.ts`, `src/engine/parity.export.test.ts`, `src/components/{StartScreen,BoardGrid,ActionPanel,ClockStrip,MissionRowZone,ToolboxEventsZone,FigureBar,CoachBanner,EndGameModal,BookletModal,CardGalleryModal,CardInspectModal,HistoryLogModal}.tsx`, `src/styles/index.css`.

### A. Rules Engine Updates (`src/engine/`)
1. **Regular Cooperative (*Friday Crunch Only*):**
   - Remove Sunset Tax completely.
   - Implement exact Friday Crunch rule: lock `drawsThisTurn = faceDownClocks <= 3 ? 2 : 1` at the start of Event flipping, drawing **at the end of every player's turn** (so *Time Flies* flipping Clock `4 → 3` does **not** trigger a second draw on that same turn).
   - Update presets: **Beginner** (`10` Missions, `7` Clocks, `1` Center clutter, *Time Flies* boxed), **Standard** (`15` Missions, `6` Clocks, `2` Top/Bottom Center clutter, *Time Flies* included), **Hard** (`17` Missions, `6` Clocks, `2` clutter, *Time Flies* included), plus an optional custom Mission stepper (`10..18`) so families can easily select `14`, `16`, or `18`.
2. **Bonus 1-versus-3 Mode (*The Friday Balagan Gremlin!*):**
   - Create `src/engine/gremlin.ts` (or extend `types.ts` + `reducer.ts`) implementing every exact rule in Section 3:
     - Random Helper draw (with optional manual override in setup).
     - Separated Tool Deck/Discard (`2` start face-up, Team Chore flips `1` up to max `3`, *Cousin Aviel* boxed after blocking 1 Clock Flip, *Snack Summons* pulls only Team Helpers).
     - Separated Gremlin Deck/Discard (all `18` Slow-Downs, hidden `3`-card hand, `3` plays/round after all `3` Team Helpers, immediate refill to `3` after each play, jump-to-Zone placement with Abba Clutter Guard & auto-scan fallback, *Time Flies* triggers immediate Clock Flip and returns to box).
     - End-of-Round Clock Flip + **5 or more Red Blocked rooms = Total Balagan** check (after Team instant-win check).
     - Default **`10` Missions** with `8 / 9 / 10 / 11` Mission selector.
   - Support **Pass-and-Play** (with a privacy curtain between Team Shabbat and the Gremlin turn before showing the Gremlin's 3-card hand) as well as **Solo vs. Computer**.

### B. Strongest Neural-Network AI in Pure Client-Side TypeScript Web Worker (`src/ai/`)
Place both exported JSON weight files in **`public/assets/ai/`** and **lazy-fetch** them inside a Web Worker (`src/ai/aiWorker.ts`) only when AI is enabled so the main app bundle stays fast and small.

1. **Strongest Balagan Gremlin Model — `final_gremlin_weights.json`**
   - Source: `sim/runs/wave9/gremlin_az/final_gremlin_weights.json` (**`387,896` bytes**, exported from `sim/runs/wave9/gremlin_az/grem_az_end3_b5.bin`, format **`GAZ1`**).
   - Exact schema:
     - `dims`: `slot=20, glob=48, cfeat=10, shid=24, hid1=64, hid2=32, t_pol_shid=16, g_pol_hid=16, team_acts=73, t_glob_acts=55`
     - `team_v`: `8,825` floats (Team value network)
     - `team_p`: `11,553` floats (Team policy network)
     - `grem_v`: `8,825` floats (Gremlin value network)
     - `grem_p`: `9,881` floats (Gremlin policy network)
   - Port exact feature extraction, legal action space, forward pass, and **zero-cheating determinized SO-ISMCTS** directly from `sim_cpp/src/gremlin_az.cpp` (when playing as Team, never peek at the Gremlin's private hand or deck order; when playing as Gremlin, never peek at future Mission or Tool deck order — determinize hidden cards randomly on each simulation).
   - Powers: **Play as Team Shabbat vs. AI Gremlin**, **Play as Balagan Gremlin vs. AI Team Shabbat**, and AI strength presets (**Fast `30` sims / Balanced `100` sims / Strong `250` sims**).

2. **Strongest Regular Cooperative Model — `final_coop_weights.json`**
   - Source: `sim/runs/wave9/regular/final_coop_weights.json` (**`272,238` bytes**, exported from `sim/runs/wave9/regular/crunch3_only_az8.bin`, header magic `0x53484142`, version `2`, format **`MAZ1`**).
   - Exact schema:
     - `dims`: `slot_feat=32, glob_feat=112, slot_hid=24, pool_dim=48, trunk_in=160, hid1=64, hid2=32, slot_head_in=56, slot_head_hid=16, num_actions=64, slot_actions=18, glob_actions=46`
     - *(Important note when reading C++ source: `nn.hpp` line 16 has a stale comment saying `// 144`, but actual `NN_POOL_DIM (48) + GLOB_FEAT_DIM (112) = 160`, matching `W_FC1_SZ = 10,240 = 160 * 64`.)*
     - `offsets` (inside flat float array):
       - Shared trunk: `w_slot: [0, 768]`, `b_slot: [768, 24]`, `w_fc1: [792, 10240]`, `b_fc1: [11032, 64]`, `w_fc2: [11096, 2048]`, `b_fc2: [13144, 32]`, `head_start: 13176`
       - Value head (`value`, **`13,209` floats**): `w_val: [13176, 32]`, `b_val: [13208, 1]`
       - Policy head (`policy`, **`15,640` floats**): `w_pslot1: [13176, 896]`, `b_pslot1: [14072, 16]`, `w_pslot2: [14088, 32]`, `b_pslot2: [14120, 2]`, `w_pglob: [14122, 1472]`, `b_pglob: [15594, 46]`
   - Port exact feature extraction, canonical action encoding, forward pass, and **zero-cheating determinized IS-MCTS** directly from `sim_cpp/src/{features,nn,canonical_actions,ismcts}.*`.
   - Powers: an optional **"Ask AI Coach (Suggest Best Move)"** button upgrading `CoachBanner.tsx` on demand, plus optional AI-controlled teammate auto-play in Cooperative mode (`Fast 30 / Balanced 150 / Strong 500` simulations).

3. **Mandatory AI Parity & Anti-Cheat Tests (`src/ai/*.test.ts`):**
   - Generate fixed reference state/logit vectors from `sim_cpp` (or verify directly in Node against the C++ binary) and assert TypeScript forward-pass outputs (`value` and `policy` logits) match C++ to **`< 1e-4`** for both `MAZ1` and `GAZ1`.
   - Assert **zero-cheating invariance**: permuting hidden deck orders produces bit-identical observable feature vectors for both bots.
   - Assert **72-card conservation** across full automated Cooperative and Gremlin rollouts.

### C. UI Updates & Verification Gate
- Update `StartScreen.tsx` with clean selectors for:
  - Mode: **Regular Cooperative** vs. **The Friday Balagan Gremlin!**
  - Cooperative: `Beginner (10)` / `Standard (15)` / `Hard (17)` + optional Mission stepper (`10..18`) + optional AI Coach toggle
  - Gremlin: `Pass-and-Play` / `Play as Team vs. AI Gremlin` / `Play as Gremlin vs. AI Team` + Mission dial (`8 / 9 / 10 / 11`) + Helper draw (`Random` or manual override) + AI Strength (`Fast / Balanced / Strong`)
- Update `BookletModal.tsx` (automatically refreshed via `npm run assets` from the new 16-page PNGs).
- Show clean non-blocking "AI thinking..." feedback while the Web Worker runs (keeping the UI responsive at 60 fps on mobile and desktop).
- **Run full verification gate and fix any failure:**
  1. `npm test` (including new Friday Crunch, Gremlin engine, neural-network parity, anti-cheat, and 72-card conservation Vitest tests)
  2. `npm run build` (`tsc -b && vite build` clean with zero errors)
  3. `npm run test:e2e` (Playwright mobile + desktop, adding E2E coverage for Friday Crunch 2-card flips, Gremlin Pass-and-Play privacy curtain & 3-card round loop, and Gremlin vs. AI Worker completing a move)
- Commit cleanly on a dedicated feature branch (e.g., `wave9-release`) or let the user review before merging to `main`.

---

## 7. Final Verification Rubric (Confirm Every Box Passes Before Finishing)

- [ ] **Card math:** Rulebook appendix sums to exactly **72 cards** (4 Helpers + 12 Rooms + 10 Team Chores + 8 Errands + 10 Tools + 18 Slow-Downs + 10 Clock).
- [ ] **Friday Crunch wording:** Every single mention says *"at the end of every player's turn"* (zero *"every round"* / *"once per round"* for Event flips; *Time Flies* lock-in edge case handled correctly in both rulebook and `src/engine/`).
- [ ] **No Sunset Tax:** Zero references in Regular Cooperative rules, booklet, or `src/engine/`.
- [ ] **Gremlin accuracy:** Random Helper draw every game; no *Snack Lure*; exact printed one-time *Cousin Aviel*; Tool refill only on Team Chores (max 3 face-up); **3** Slow-Down cards after all 3 Team Helpers with refill to **3** after each card; *Time Flies* boxed after use; **5 or more Red Blocked rooms at End of Round** = Gremlin win; **6 Clocks / 10 Missions** default (`8` / `11` dial, `9` gentle step down).
- [ ] **Honest difficulty disclaimer:** Explicitly notes percentages are C++ simulation benchmarks / Hydrogen playtests, not measured human playtests.
- [ ] **Zero AI-slop prose or layout:** Passes `unslop-anything` copy and editorial visual rules; zero clipped text, overflow, or overlap across all 16 PDF/PNG pages.
- [ ] **Google Drive saved & verified:** `Preparing_for_Shabbat_Rulebook_16pp_v2.pdf` uploaded to both `04_Small_Booklet` (`1YR-gDhUH4jWOgbvhOwCj3yDW4JZLWnKQ`) and `Final prints` (`1j_qG4m1OH8dMNhXiQJgeSSUQkMpqDB1z`); v2 PNGs uploaded to `04_Small_Booklet/v2_pages/`; original PDF and PNGs kept intact; Drive links returned.
- [ ] **Strongest neural networks running in browser:** Both `final_coop_weights.json` (`MAZ1`) and `final_gremlin_weights.json` (`GAZ1`) lazy-loaded in `src/ai/aiWorker.ts`, verified `< 1e-4` logit parity with C++, zero-cheating invariance, and 72-card conservation.
- [ ] **Tests & builds green:** `npm run assets`, `npm test`, `npm run build`, and `npm run test:e2e` (mobile + desktop) all pass.
