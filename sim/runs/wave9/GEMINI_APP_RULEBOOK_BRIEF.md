# Gemini App Prompt & Brief: *Preparing for Shabbat — Cooper Family Edition* Rulebook Rewrite

> **How to use this file:** Copy everything below the horizontal line and paste it straight into **Gemini App** (works great with long-context reasoning models). Attach your existing `small_booklet_page_01.png` illustration if you want Gemini to match the cover art style. Do **not** let Gemini invent new cards, change card counts, or add house rules beyond the exact verified rules below.
>
> *Verified status: All **91 completed Hydrogen playtest games** (`40` Regular Cooperative + `20` Wave 8 Gremlin + `31` Wave 9 head-to-head Gremlin games) plus clean no-Sunset-Tax `300`-seed Cooperative and `200`-seed two-player Gremlin neural-network certifications are baked into Sections 3 and 4 below.*

---

## PROMPT FOR GEMINI APP

You are editing and rewriting the official rulebook for an already-printed 72-card family board game: **Preparing for Shabbat — Cooper Family Edition** (1 to 4 players, ages 6+, about 15 to 20 minutes per game, played in Givot Eden with 4 3D-printed family helpers: Abba, Nael, Mommy, and Mekimi).

Your job is to produce **two deliverables** from this brief:

1. **A complete, clean Markdown rulebook** (ready to replace `RULES.md`) covering **both** the main cooperative game (*Friday Crunch Only*) and the bonus 1-versus-3 game (*The Friday Balagan Gremlin!*), plus a 1-page Kid's Guide, a 1-page Tabletop Quick Reference, and the complete 72-card inventory.
2. **A print-ready 16-page pocket booklet specification** (and optionally clean HTML/CSS using `@page` print rules) designed in a calm, human, **editorial publication** style that follows every anti-slop rule in Section 6 below.

### Hard Constraints (Never Break These)
- **Zero card reprints.** Every card name, count, zone, icon, and helper power printed in the 72-card deck stays intact.
- **No invented rules.** Include *only* the exact rules verified in Sections 2, 3, and 4 below. In particular:
  - Regular Cooperative has **no Sunset Tax**, **no *Time Flies* removal in Standard or Hard**, and **no extra house rules** beyond the one-sentence Friday Crunch rule.
  - Gremlin mode picks **1 of the 4 Helpers randomly** each game (never single out Mekimi as the Gremlin), has **no *Snack Lure*** action, and uses the **exact printed one-time *Cousin Aviel Drops By!*** card.
- **Exact Friday Crunch wording:** Always write **"at the end of every player's turn"** (never "at the end of every round" or "once per round").
- **Zero AI-default prose or layout tells.** Follow every rule from `erkamyaman/unslop-anything` listed in Section 6. Do not swap one generic template for another.
- **Plain, warm, readable English.** A tired parent should be able to teach the core game in under 60 seconds, and a 6-year-old should understand their turn without squinting at jargon or filler slogans.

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
4. **Deal the Missions:** Shuffle all 18 Mission cards. Deal the mode's count (see table in Section 4) and box the rest unseen. Flip 4 face-up into the Mission Row; stack the rest face-down as the Mission Deck. Leave space for the Done Pile.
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
   - If **3 or fewer** Clock cards remain face-down: flip **2** Event cards, one at a time, resolving the first completely before flipping the second. *(Both Slow-Downs and Tools come out twice as fast in the final stretch.)*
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

### Clarifying Edge Cases to Include Quietly Where Needed
- **Empty Mission Row check:** If fewer than 4 Missions remain total, you do not refill past the deck running out.
- **Double Crunch reshuffle:** If you run out of Event cards on the 1st flip of a 2-card Crunch turn, reshuffle the Discard Pile before flipping the 2nd.
- **Time Flies + Friday Crunch:** Because the Event draw count is locked in at the start of Event flipping, if *Time Flies* flips on a **1-card** turn (`4` face-down Clock cards remaining) and drops the Clock from `4` to `3`, do **not** flip a second Event card on that same turn; 2-card Friday Crunch begins on the *next* player's turn.
- **Multiple Cousin Aviel shields:** You may stack shields on consecutive face-down Clock cards, up to the number of face-down Clocks remaining. A shielded Clock card still blocks the leftmost slot until the next Clock Flip consumes its shield and returns Cousin Aviel to the box.
- **Note on Beginner:** Explain clearly that Beginner keeps the printed setup (10 Missions, 7 Clocks, 1 starting clutter in the Center, *Time Flies* boxed). In the printed box, losing only happened often because of Sunset Tax; dropping Sunset Tax makes Beginner very welcoming for ages 6+.

### Table for "Room States: What You Can Do"
Keep a crisp 3-row table (Clear, Cluttered, Blocked) showing Move, Tidy/Unblock, Team Chore, Errand Pick Up/Deliver, Free Handoff, and Tool use — with plain words (**Yes**, **Only with Nael**, **Only on Mommy's turn**, **2+ Helpers or Abba**, **No**) instead of colored check/X emoji symbols.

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
   - **Tool Refill on Team Chores:** Whenever Team Shabbat completes a **Team Chore**, flip the top card of the **Tool Deck** face-up into the Family Toolbox — **up to a maximum of 3 face-up Tools**. (If the Toolbox already holds 3 Tools, skip drawing. If the Tool Deck is empty, reshuffle the Tool Discard Pile first.) Completing an **Errand** does *not* flip a Tool.
   - **Reusable & One-Time Tools:** *Ice Coffee Boost* and *Strategic Snack Summons* go to the Tool Discard Pile when played (so they can return when the Tool Deck reshuffles). *Snack Summons* can only pull a Team Helper, never the Gremlin. *Cousin Aviel Drops By!* keeps its exact printed rule: place on the leftmost unshielded face-down Clock card, and return it to the box after it absorbs 1 Clock Flip.
2. **Gremlin Turn (3 Slow-Down Cards, One at a Time — 1 Card for Each of the 3 Team Helpers):**
   - For Play 1, choose 1 card from your hand of 3 and move your 3D Gremlin figure straight into **any room card matching a Zone printed on that card** (you jump directly; no walking path needed):
     - **Single-Zone Slow-Down:** Hit the room you landed on — Clear turns sideways to **Cluttered**; Cluttered flips to **Red Blocked** *(unless Abba is on Team Shabbat and standing in that Cluttered room, in which case **Abba's Clutter Guard cancels the flip**)*. If the room you landed on is **already Red Blocked**, automatically hit that Zone using the normal left-to-right, top-to-bottom scan (1st Cluttered becomes Blocked, else 1st Clear becomes Cluttered). Discard the card to the Gremlin Discard Pile.
     - **Double Trouble:** Land on any room matching either Zone on the card and hit it (or auto-scan that Zone if it is already Blocked). Then automatically scan the **other** Zone on the card (1st Cluttered becomes Blocked, else 1st Clear becomes Cluttered). Abba's Clutter Guard protects against both hits. Discard the card.
     - **Time Flies:** Land on any **Kitchen** room, trigger **1 Clock Flip immediately** (blocked by *Cousin Aviel* if shielded; flipping *Shabbat Begins!* wins right away for the Gremlin), apply the Kitchen clutter hit to your chosen room (or auto-scan Kitchen if already Blocked), then **return *Time Flies* to the box**.
   - **Immediately refill** your hand back to **3 cards** after each card played (after Play 1, Play 2, and Play 3). If the Gremlin Deck is empty, reshuffle the Gremlin Discard Pile first.
   - Repeat for Play 2 and Play 3.
3. **End of Round (after the Gremlin's 3rd card):**
   - Do **1 Clock Flip** (or box a *Cousin Aviel* shield resting on it). If *Shabbat Begins!* flips, the Gremlin wins.
   - Count **Red Blocked** rooms. If **5 or more rooms are Red Blocked**, the Gremlin wins by **Total Balagan**.
   - Otherwise start the next round with the first Team Helper.

### Win Conditions
- **Team Shabbat wins immediately** the instant the final Mission reaches the Done Pile (even if 5 rooms are currently Blocked — Total Balagan is only checked at End of Round).
- **The Gremlin wins** if *Shabbat Begins!* flips face-up (at End of Round or from *Time Flies*) **OR** if **5 or more rooms are Red Blocked** at End of Round.

---

## 4. Verified Difficulty Tables (Ground Truth — Do Not Alter Numbers)

Verified across large Wave 9 C++ unseen-seed benchmarks (`300` seeds per cooperative tier using the clean no-Sunset-Tax model, `100` seeds for the zero-cheating Superhuman Cooperative AI, `200` seeds for the two-player Gremlin AlphaZero AI, and `100` seeds for Experienced and asymmetric Gremlin matchups) **and** `91` completed zero-cheating Hydrogen playtest games (`40` Regular Cooperative on seeds `2001` through `2010`, `20` Wave 8 Gremlin games, and `31` Wave 9 head-to-head Gremlin games including `7` completed final games on seeds `3501` through `3507`).

### Regular Cooperative: *Friday Crunch Only (3 or Fewer Clocks)*

Keep **only these 3 clean modes** in the rulebook table (**Beginner**, **Standard**, **Hard**) — do not invent extra mode names like "Veteran" or "Expert":

| Mode | Missions | Clock | Starting Clutter | Time Flies | Best For | Experienced Adults Win Rate (300 Seeds) | Superhuman AI Win Rate (100 Seeds) | Hydrogen 10-Game Playtest |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Beginner** (printed) | **10** | 7 | 1 (Center) | Boxed | Ages 6+ and first game (91.3% Casual Family) | Not run | 100.0% | Not run |
| **Standard** | **15** | 6 | 2 (Top and Bottom Center) | Included | Balanced family game (46.3% Mixed Family, 64.3% nail-biters) | **70.0%** | **75.0%** | **9/10** |
| **Hard** | **17** | 6 | 2 (Top and Bottom Center) | Included | Sharp adult challenge (66.0% nail-biters) | **40.0%** | **53.0%** | **7/10** |

*Optional one-line footnote below the table:* **"Want one notch gentler? Subtract 1 Mission (`14` for gentler Standard with younger kids, `16` for gentler Hard)."** *(Verified background stats from the clean no-Sunset-Tax retrain: `14` Missions = `81.0%` Experienced, `85.0%` Superhuman, `58.3%` Mixed Family, `56.0%` nail-biters, `9/10` Hydrogen; `16` Missions = `53.0%` Experienced, `66.0%` Superhuman, `31.7%` Mixed Family, `69.7%` nail-biters, `6/10` Hydrogen. Every dial has `0.0%` early wipes.)* Mention briefly in a short tip that leaving a key delivery room Cluttered with Abba standing in it keeps Slow-Downs from flipping it Blocked while Mommy and Nael can still work there.

### Bonus 1-versus-3: *The Friday Balagan Gremlin! (3-Card / 5-Blocked / 6-Clock Edition)*

| Skill Matchup | Missions | Clock | Team Win Rate (Experienced AI, 100 Seeds) | Team Win Rate (Superhuman AI, 200 Seeds) | Hydrogen Head-to-Head Playtest |
| :--- | :--- | :--- | :--- | :--- | :--- |
| Adult Gremlin versus Kids | 8 | 6 | 82.0% | 83.5% | Not run |
| **Evenly Matched (Default)** | **10** | 6 | **47.0%** | **56.0%** | **2 Team / 5 Gremlin** (7 completed games, all Round 5 to 7; Games 2 and 4 reached 9/10 Missions) |
| Kid Gremlin versus Sharp Adults | 11 | 6 | 26.0% (38.0% versus Casual Gremlin) | 39.0% | Not run |

*Random-helper win distribution (`10` Missions, `6` Clocks, `200` Superhuman games): Abba as Gremlin `64.0%` Team wins, Nael `72.0%`, Mommy `36.0%`, Mekimi `52.0%`. Both Gremlin win paths stay evenly balanced (`46` Clock wins and `42` Total Balagan wins), with an overall average length of `5.67` rounds (about 15 minutes). **Optional family note:** If your Gremlin wins most early games, step down to **`9` Missions** (`65.0%` Superhuman Team, `74.0%` Experienced AI Team). When an adult plays full-strength Gremlin against younger kids, `8` Missions gives a fighting chance (`16.0%` Casual Team against a full-strength neural-network Gremlin), and `6` or `7` Missions (`97.0%` or `86.5%` Superhuman Team) keeps it breezy.*

---

## 5. Exact AI-Default Tells Found in the Current Rulebook & Booklet (Fix All of These)

Based on `erkamyaman/unslop-anything` (`reference/tells.md` and `reference/styles/editorial.md`), the existing `RULES.md` and `print-pack/04_Small_Booklet/` contain these exact generated-looking patterns:

### Copy Tells to Eliminate
1. **Em dashes joining clauses (`em-dash`):** The current rulebook uses dozens of em dashes where a period, comma, or colon reads naturally. Remove them in prose and short labels (keep only inside exact printed card titles like *Dressed Kids Downstairs—Keep 'Em Clean!* or *"Wait—Shabbat Is at WHAT Time?!"* where they match the physical card).
2. **Exclamation marks as fake energy:** Phrases like *"Shabbat Shalom—the game ends immediately and you win!"*, *"Just 2 Easy Steps!"*, *"Pick Any 2 Fun Actions"*, *"Clock Flip!"* sound breathless and generated. Use calm, confident statements. Reserve exclamation marks only for actual printed card titles or rare real moments (e.g., *Shabbat Shalom.* or once in the welcome intro).
3. **Middle-dot metadata strips & glued arrows (`template-punctuation`):** Replace `Official Family Rulebook · 1–4 Players · Ages 6+ · 15–20 Minutes` and `Abba → Nael → Mommy → Mekimi` in prose with plain words (`1 to 4 players, ages 6 and up, 15 to 20 minutes`, `Abba, Nael, Mommy, then Mekimi`). Use arrows only in diagrams or when quoting the printed Errand icon.
4. **Filler headings & subtitles repeating the title:** Replace *"On Every Turn: Just 2 Easy Steps!"* with *"How a turn works"*, *"Welcome, Goal & Players"* with *"What you are trying to do"*, and cut any gray subtitle that restates the heading right below it.
5. **Checkmark and X bullet clutter (`emoji-icon`):** Replace `✓ Everything!` and `✗ Team Chores` with plain left-aligned table text (`Yes`, `No`, `With Nael`).
6. **Buzzwords & narrated UI (`buzzword-copy`, `narrated-ui`):** Avoid *seamless*, *effortless*, *thrilling*, *ultimate*, *unlock*, *supercharge*, *everything in one place*. Avoid *"See Section 7 once you've read all 4 Actions and Events!"* — say plainly *"Helper powers are on page 9."*

### Concrete Before-and-After Voice Rewrites
Use these as your tone anchor throughout the whole rulebook:

| Existing `RULES.md` (Too AI-Generated) | Target Human Editorial Voice |
| :--- | :--- |
| `*Official Family Rulebook · 1–4 Players · Ages 6+ · 15–20 Minutes*` | `Cooper Family Edition. 1 to 4 players, ages 6 and up, about 15 to 20 minutes.` |
| `**You may think you are just coming to play a game, but today we are Mommy, Abba, Nael, and Mekimi!**` | `It is Friday afternoon in Givot Eden. Challah is rising, toys are out of the Mamad, and sunset arrives sooner than anyone thinks. Work together to finish every Mission before Shabbat Begins! flips on the Clock.` |
| `> **Win Right Away:** The instant your family finishes the final Mission, **Shabbat Shalom—the game ends immediately and you win!**` | `You win the moment the last Mission goes into the Done Pile. You lose if Shabbat Begins! flips face-up first.` |
| `### On Every Turn: Just 2 Easy Steps!` | `### Your turn` |
| `> **Watch Out for Cluttered Rooms!** Slow-Downs always flip Cluttered rooms to **Red Blocked** first—Tidy messy rooms early (or stand **Abba** there with *Clutter Guard*)!` | `Slow-Downs always flip a Cluttered room to Blocked before touching a Clear room. Tidying early keeps rooms open, and Abba protects whichever Cluttered room he stands in.` |
| `> **Great 2-Action Combos:** Tidy a Cluttered room on Action 1 and immediately finish a Mission there on Action 2—or play **Snack Summons** on Action 1 and finish a **Team Chore** together on Action 2!` | `For example, tidy a Cluttered room on your first action and finish the Mission there on your second. Or call a teammate in with Snack Summons and knock out a Team Chore together.` |
| `**Family Tip:** Play **Beginner** once so kids learn the flow (almost every family wins their first game!), then step up to **Standard** for thrilling final-round finishes—and try **Hard** when your family is ready for a true Friday afternoon sprint!` | `Start with Beginner once so younger kids learn the flow without pressure. Move to Standard once everyone knows their helper powers.` |

### Visual & Layout Tells to Eliminate (For the 16-Page Booklet)
In the existing `print-pack/04_Small_Booklet/`, Pages 2 and 6 show the classic modern-AI look:
- Thick colored left-edge stripes on tinted callout boxes (`edge-stripe`). **Ban these.** Use thin 1px horizontal rules and whitespace instead.
- Identical rounded white bordered cards on an off-white background wrapping every rule block (`nested-cards` / card soup). **Ban card boxes around prose.** Set text directly on the page like a real printed board-game booklet (think *Ticket to Ride*, *Codenames*, *Wingspan*, or a good recipe book).
- Repetitive thick colored underlines beneath sans-serif blue section headings. **Use clean serif headings with space and a quiet 1px hairline rule.**
- Tracked small-caps eyebrow labels (`OVERVIEW`, `QUICK ACTIONS`) above headings (`tracked-caps-label`). **Ban these.** Use plain sentence-case section titles.
- Arbitrary rounded radii, soft drop shadows, decorative icons/dots beside bullets, and low-contrast gray text on tinted panels. **Use square corners (0px radius), zero shadows, zero decorative blobs or pulsing dots.**

---

## 6. Editorial Design Tokens (from `unslop-anything/reference/styles/editorial.md`)

- **Paper background:** `#FBFAF7` (warm off-white paper; plain `#FFFFFF` works too for home printing)
- **Primary ink (headlines & body):** `#1C1B19` (16.5:1 contrast on `#FBFAF7`)
- **Secondary ink (captions, page numbers, quiet labels):** `#5C5853` (6.8:1 contrast on `#FBFAF7`)
- **Rules & table dividers:** `1px solid rgba(92, 88, 83, 0.28)` (quiet hairline rules, never heavy colored borders)
- **Zone & brand accent discipline:** Keep body and headlines in `#1C1B19`. Use the 4 existing printed Zone colors **only** where they carry real game meaning (Zone badges, room state diagrams, and setup table legend) so players match color + icon to the printed cards:
  - Kitchen: muted warm orange `#C45A1A`
  - Downstairs Balagan: muted teal `#1E7278`
  - Table: muted cobalt blue `#28578A`
  - Upstairs: muted plum `#6A3D82`
  - Blocked state: muted brick red `#A62C2B`
- **Typography:**
  - Headlines: classic readable serif (`Georgia`, `Lora`, `Source Serif 4`, or platform serif fallback `ui-serif, Georgia, serif`), tight `1.1` to `1.2` line height, `text-wrap: balance`.
  - Body: clean legible sans-serif (`system-ui`, `Source Sans 3`, or clean print sans — avoid loading Inter just by default), `1.45` to `1.55` line height, comfortable reading measure (`max-width: 65ch` on web/single-column layouts; never tiny body text — minimum `8.5pt`–`9.5pt` in pocket print, `16px+` on screen).
  - Type scale ratio: about `1.25` between steps (no 9 different random sizes or 900 black weights).
- **Shape & depth:** Square edges (`0px`–`2px`), zero drop shadows, no left-stripe callout boxes. Rules and whitespace separate sections.

---

## 7. 16-Page Small Booklet Page Map (Suggested Layout)

Keep every page airy, scannable at the kitchen table, and printable duplex as a 16-page saddle-stitched pocket booklet (4 sheets folded in half):

| Page | Title | Contents |
| :--- | :--- | :--- |
| **1** | Cover | Illustrated family art placeholder (`small_booklet_page_01.png`), clean serif title, one-line subtitle (*1 to 4 players, ages 6+, 15 to 20 minutes*), subtle web link |
| **2** | How to win & choosing helpers | Short warm intro to Givot Eden Friday afternoon, win/lose rule, clockwise turn order, 1/2/3/4-player helper splits |
| **3** | What is in the box | Clean summary of the 72 cards + 4 3D helpers (counts by type, Zone legend with exact card icons & colors) |
| **4** | Setup (Cooperative mode) | 6 numbered steps directly on the page (no rounded cards), clear difference noted between Beginner and Standard |
| **5** | Table layout diagram | Clean bird's-eye diagram showing the 3×3 room grid, corner helpers, starting clutter, Mission Row, Done Pile, Toolbox, Event Deck/Discard, and Clock line |
| **6** | Your turn | 2-step turn structure, plain-English **Friday Crunch** rule (*3 or fewer face-down Clocks = flip 2 Event cards at the end of every player's turn*), room states mini-key |
| **7** | The four actions | Move, Tidy Room, Do a Mission (Team Chore + Errand + Free Handoff), Use a Tool (*Ice Coffee Boost*, *Snack Summons*, *Cousin Aviel Drops By!*) |
| **8** | Events & end of round | Slow-Down scan rule, Double Trouble, Time Flies, reshuffling the Event Discard Pile, End-of-Round Clock Flip, key edge cases |
| **9** | Meet the Cooper helpers | Clean 4-row table (Abba, Nael, Mommy, Mekimi) with corner, power, and one short plain example each |
| **10** | Room states & difficulty modes | Clean CAN / CANNOT table (plain words, no emoji ticks), Cooperative Difficulty table (Beginner, Standard, Hard, plus 1-line optional Mission note), short 1-round gameplay example |
| **11** | One-round example (or split cleanly from p.10) | Full 4-helper round walkthrough using real printed card titles (*The Salon*, *Set the Shabbat Table*, *Challah*, *The Giant Island*) |
| **12** | Bonus game: The Friday Balagan Gremlin | Setup for 1-versus-3 3-Card / 5-Blocked / 6-Clock / 10-Mission mode, random Helper draw, Tool Deck separation, Gremlin hand of 3 |
| **13** | Gremlin rules & skill dial | Round order (all 3 Team Helpers, then Gremlin plays 3 cards one at a time, then Clock Flip & 5+ Blocked check), Team Chore Tool refill, Single/Double/Time Flies resolution, 8/10/11 Mission skill dial |
| **14** | Kid's first-game guide (ages 6+) | Large-type, friendly 1-page summary with simple verbs, zero rulebook cross-references |
| **15** | Complete 72-card inventory | Compact serif-headed table listing every single card #01 to #72, verified sum = 72 |
| **16** | Back cover: Tabletop quick reference | High-contrast tear-free cheat sheet meant to sit face-up during play: turn order, 4 actions, Friday Crunch trigger, Slow-Down rule, 4 helper powers, Room States, Gremlin 3-line summary |

---

## 8. Self-Check Rubric (Run Before Returning Your Final Output)

Before finalizing, inspect your own output and confirm **every** line passes:

- [ ] **Card math:** Appendix sums to exactly **72 cards** (4 Helpers + 12 Rooms + 10 Team Chores + 8 Errands + 10 Tools + 18 Slow-Downs + 10 Clock).
- [ ] **Friday Crunch wording:** Every single mention says *"at the end of every player's turn"* (zero occurrences of *"every round"* or *"once per round"* for Event draws).
- [ ] **No Sunset Tax:** Zero leftover references to counting Red rooms in Regular Cooperative.
- [ ] **Gremlin accuracy:** Random Helper draw every game (never singling out Mekimi); no *Snack Lure*; exact printed one-time *Cousin Aviel*; Tool refill only on Team Chores (max 3 face-up); Gremlin plays **3** cards after all 3 Team Helpers (1 per Team Helper), refills hand to **3** after each card; *Time Flies* included in Gremlin Deck and boxed after use; **5 or more Red Blocked rooms at End of Round** = Gremlin win; **6 Clocks / 10 Missions** default (`8` / `11` skill dial, with `9` Missions as a gentle step down).
- [ ] **Zero AI-slop prose:** No buzzwords (*seamless, effortless, thrilling, supercharge, ultimate*), no middle-dot metadata strings, no exclamation marks for fake energy, no em dashes joining clauses in prose, no subtitles repeating headings, no emoji checkmarks/X icons.
- [ ] **Zero AI-slop layout (if outputting HTML/CSS):** No left-edge colored stripes (`edge-stripe`), no nested bordered cards (`nested-cards`), no tracked-caps eyebrow labels (`tracked-caps-label`), no soft shadows, no decorative icons/blobs, warm `#FBFAF7` paper, `#1C1B19` ink, `#5C5853` secondary text, serif headlines, `1px` hairline dividers.
- [ ] **Cover-the-title test:** Does it read like a real, loved, human-written Cooper family game rulebook instead of a generic AI template?

Now write Deliverable 1 (complete Markdown rulebook) followed by Deliverable 2 (the 16-page printable booklet spec / print-ready HTML+CSS).
