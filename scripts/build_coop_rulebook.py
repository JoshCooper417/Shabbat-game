#!/usr/bin/env python3
"""Build the unslopped 12-page Cooperative-Only Rulebook (Clean House, Zero Crunch).

Outputs directly from one canonical HTML/CSS source (unslop-anything.dev v2 editorial style):
  1. Pocket single-page PDF (2.75" x 3.75") + 12 PNGs (825x1125 px RGB @ 300 DPI)
  2. A4 Fold-to-A5 Duplex PDF (297 x 210 mm landscape, 3 sheets / 6 pages, Flip on Short Edge, ZERO cutting)
  3. A4 Cut-and-Fold-to-A6 Duplex PDF (210 x 297 mm portrait, 3 sheets / 6 pages, Flip on Long Edge, 1 cut -> 2x A6)

Also supports --update-manifest and --check for SSOT verification across GitHub, web app, and PDFs.
"""

import argparse
import base64
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from datetime import datetime, timezone
from PIL import Image

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PRINT_PACK = os.path.join(REPO_ROOT, "print-pack")
BOOKLET_DIR = os.path.join(PRINT_PACK, "04_Small_Booklet")
PUBLIC_ASSETS = os.path.join(REPO_ROOT, "public", "assets")
PUBLIC_BOOKLET = os.path.join(PUBLIC_ASSETS, "booklet")
COVER_SRC = os.path.join(BOOKLET_DIR, "small_booklet_page_01.png")
MANIFEST_PATH = os.path.join(REPO_ROOT, "SSOT_MANIFEST.json")
RENDER_SCRIPT = os.path.join(REPO_ROOT, "scripts", "render_booklet.mjs")
PREVIEW_DIR = os.path.join(tempfile.gettempdir(), "coop_rulebook_preview")

PDF_POCKET = os.path.join(BOOKLET_DIR, "Preparing_for_Shabbat_Coop_Rulebook_12pp_Pocket_2.75x3.75.pdf")
PDF_A5 = os.path.join(BOOKLET_DIR, "Preparing_for_Shabbat_Coop_Rulebook_12pp_A4_Fold_to_A5_Duplex.pdf")
PDF_A6 = os.path.join(BOOKLET_DIR, "Preparing_for_Shabbat_Coop_Rulebook_12pp_A4_Cut_and_Fold_to_A6_Duplex.pdf")

# 12-page saddle-stitch imposition: [Left | Right]
# Sheet 1 Front [12|1], Back [2|11]; Sheet 2 Front [10|3], Back [4|9]; Sheet 3 Front [8|5], Back [6|7]
IMPOSITION_12PP = [
    (12, 1),
    (2, 11),
    (10, 3),
    (4, 9),
    (8, 5),
    (6, 7),
]

SHARED_CSS = """
  *, *::before, *::after {
    box-sizing: border-box;
  }
  html, body {
    margin: 0;
    padding: 0;
    background: #FBFAF7;
    color: #1C1B19;
    font-family: 'DM Sans', 'Liberation Sans', 'Noto Sans', system-ui, sans-serif;
    -webkit-print-color-adjust: exact;
    print-color-adjust: exact;
  }
  .page {
    width: 2.75in;
    height: 3.75in;
    padding: 0.20in 0.22in 0.17in 0.22in;
    position: relative;
    overflow: hidden;
    background: #FBFAF7;
    display: flex;
    flex-direction: column;
    justify-content: space-between;
  }
  .page-body {
    flex: 1 1 auto;
    overflow: hidden;
    min-height: 0;
  }
  .page-cover {
    padding: 0;
    background: #1E3A89;
  }
  .page-cover img {
    width: 100%;
    height: 100%;
    object-fit: cover;
    display: block;
  }
  h1, h2, h3 {
    font-family: 'Lora', 'Bitstream Charter', Georgia, serif;
    color: #1C1B19;
    margin: 0;
    line-height: 1.12;
    text-wrap: balance;
  }
  h1 {
    font-size: 8.5pt;
    font-weight: 700;
    padding-bottom: 1.9pt;
    margin-bottom: 2.5pt;
    border-bottom: 0.75pt solid rgba(92, 88, 83, 0.28);
  }
  h2 {
    font-size: 6.2pt;
    font-weight: 700;
    margin-top: 2.8pt;
    margin-bottom: 1.1pt;
  }
  p {
    font-size: 5.3pt;
    line-height: 1.23;
    margin: 0 0 1.9pt 0;
    color: #1C1B19;
  }
  .muted {
    color: #5C5853;
    font-size: 4.9pt;
    line-height: 1.18;
  }
  .rule-box {
    border-top: 0.75pt solid rgba(92, 88, 83, 0.35);
    border-bottom: 0.75pt solid rgba(92, 88, 83, 0.35);
    padding: 2.4pt 0;
    margin: 2.6pt 0;
  }
  .rule-box p {
    margin: 0 0 1.2pt 0;
    font-size: 5.15pt;
    line-height: 1.21;
  }
  .rule-box p:last-child {
    margin-bottom: 0;
  }
  ul, ol {
    margin: 0 0 2.1pt 0;
    padding-left: 11pt;
  }
  li {
    font-size: 5.05pt;
    line-height: 1.19;
    margin-bottom: 1.05pt;
  }
  ol.steps li {
    font-size: 5.18pt;
    line-height: 1.2;
    margin-bottom: 1.7pt;
  }
  table {
    width: 100%;
    border-collapse: collapse;
    margin: 2pt 0 2.4pt 0;
  }
  th, td {
    text-align: left;
    vertical-align: top;
    padding: 1.2pt 1.6pt;
    font-size: 4.85pt;
    line-height: 1.15;
    border-bottom: 0.5pt solid rgba(92, 88, 83, 0.22);
  }
  th {
    font-weight: 700;
    color: #1C1B19;
    border-bottom: 0.75pt solid rgba(92, 88, 83, 0.45);
    background: rgba(92, 88, 83, 0.06);
  }
  .badge {
    display: inline-block;
    padding: 0.35pt 2.4pt;
    border-radius: 1.5pt;
    color: #FFFFFF;
    font-weight: 700;
    font-size: 4.95pt;
    line-height: 1.2;
  }
  .z-kitchen { background: #C45A1A; }
  .z-downstairs { background: #1E7278; }
  .z-table { background: #28578A; }
  .z-upstairs { background: #6A3D82; }
  .z-blocked { background: #A62C2B; }
  .footer {
    flex: 0 0 auto;
    display: flex;
    justify-content: space-between;
    font-size: 4.8pt;
    color: #5C5853;
    border-top: 0.5pt solid rgba(92, 88, 83, 0.24);
    padding-top: 1.4pt;
    margin-top: 1.5pt;
  }
  .tight p, .tight li {
    font-size: 4.82pt;
    line-height: 1.15;
    margin-bottom: 0.95pt;
  }
  .tight h2 {
    font-size: 5.75pt;
    margin-top: 2.1pt;
    margin-bottom: 0.8pt;
  }
  .kid-page h1 {
    font-size: 10.2pt;
  }
  .kid-page h2 {
    font-size: 7.5pt;
    margin-top: 5.5pt;
  }
  .kid-page p, .kid-page li {
    font-size: 6.45pt;
    line-height: 1.32;
    margin-bottom: 2.6pt;
  }
  .kid-page ul {
    padding-left: 12.5pt;
  }
  .ref-grid {
    display: grid;
    grid-template-columns: 1fr 1fr;
    gap: 4.5pt;
    margin: 2pt 0;
  }
  .ref-block h2 {
    margin-top: 0;
    font-size: 6.2pt;
  }
  .ref-block p, .ref-block li {
    font-size: 4.85pt;
    line-height: 1.15;
    margin-bottom: 0.85pt;
  }
  .ref-block ul {
    padding-left: 10pt;
    margin-bottom: 1.2pt;
  }
  .diff-table th, .diff-table td {
    font-size: 4.55pt;
    padding: 1.25pt 1.3pt;
  }
  .helper-table td {
    font-size: 4.95pt;
    line-height: 1.19;
    padding: 2pt 1.6pt;
  }
"""

FONT_LINKS = """
<link rel="preconnect" href="https://fonts.googleapis.com">
<link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=DM+Sans:ital,wght@0,400;0,700;1,400&family=Lora:wght@700&display=swap">
"""


def encode_cover_data_uri() -> str:
    with open(COVER_SRC, "rb") as f:
        b64 = base64.b64encode(f.read()).decode("ascii")
    return f"data:image/png;base64,{b64}"


def build_pages(cover_uri: str) -> dict[int, str]:
    """Return mapping 1..12 -> complete <section class="page">...</section> HTML."""
    pages: dict[int, str] = {}

    pages[1] = f"""<section class="page page-cover" data-page="1">
  <img src="{cover_uri}" alt="Preparing for Shabbat Cover">
</section>"""

    pages[2] = """<section class="page" data-page="2">
  <div class="page-body">
    <h1>How to win and choose helpers</h1>
    <p>Cooper Family Edition · Cooperative Mode. 1 to 4 players, ages 6 and up, about 15 to 20 minutes.</p>
    <p>It is Friday afternoon in Givot Eden. Challah is rising, toys are spilling out of the Mamad, and winter sunset is coming fast. Work together as Abba, Nael, Mommy, and Mekimi to finish every Mission and clear every Red Blocked room before <em>Shabbat Begins!</em> flips face-up on the Shabbat Clock.</p>
    <div class="rule-box">
      <p><strong>Win or lose (Clean House):</strong> You win the moment <strong>all Missions</strong> are in the Done Pile <strong>AND zero rooms are Red Blocked</strong>. You lose if <em>Shabbat Begins!</em> flips face-up first (whether Missions or any Red Blocked room remains).</p>
      <p><strong>In one sentence:</strong> Finish all Missions and clear every Red Blocked room before <em>Shabbat Begins!</em>, flipping 1 Event each turn.</p>
    </div>
    <p>Discuss plans freely around the table. The player taking the current turn makes the final call.</p>
    <h2>Clockwise turn order</h2>
    <p>Every round runs in the same order: <strong>Abba, Nael, Mommy, then Mekimi</strong>.</p>
    <h2>Choosing helpers</h2>
    <p>All four Helpers play in every game, no matter how many people sit down.</p>
    <ul>
      <li><strong>4 players:</strong> Each player controls 1 Helper.</li>
      <li><strong>3 players:</strong> One player controls 2 Helpers; the others control 1 each.</li>
      <li><strong>2 players:</strong> Player 1 takes Abba and Mommy (turns 1 and 3); Player 2 takes Nael and Mekimi (turns 2 and 4) so turns alternate.</li>
      <li><strong>1 player:</strong> Control all 4 Helpers in order.</li>
    </ul>
  </div>
  <div class="footer"><span>Preparing for Shabbat · Cooperative</span><span>2</span></div>
</section>"""

    pages[3] = """<section class="page" data-page="3">
  <div class="page-body">
    <h1>What is in the box</h1>
    <p>The printed box holds <strong>72 poker-size cards</strong> and <strong>4 3D-printed family Helpers</strong> (Abba, Mommy, Nael, and Mekimi).</p>
    <h2>The four House Zones (12 Rooms)</h2>
    <p class="muted">Bright room art on front (Clear upright, Cluttered sideways); red-striped Blocked side on back.</p>
    <table>
      <tbody>
        <tr>
          <td style="width:35%"><span class="badge z-kitchen">Kitchen</span><br><span class="muted">Chef's Hat</span></td>
          <td>The Giant Island, Mixer Counter (Plata &amp; Kumkum), The Fridge</td>
        </tr>
        <tr>
          <td><span class="badge z-downstairs">Downstairs</span><br><span class="muted">Toy Blocks</span></td>
          <td>The Mamad (Playroom), The Salon, Sink &amp; Dishwasher</td>
        </tr>
        <tr>
          <td><span class="badge z-table">Table</span><br><span class="muted">Shabbat Candles</span></td>
          <td>The Dining Table, Shabbat Candles Cabinet, Chairs</td>
        </tr>
        <tr>
          <td><span class="badge z-upstairs">Upstairs</span><br><span class="muted">Stairs &amp; Star</span></td>
          <td>The Bathtub, The Shower, The Bedrooms</td>
        </tr>
      </tbody>
    </table>
    <h2>Deck counts (72 cards total)</h2>
    <ul>
      <li><strong>4 Helper Power Cards (#01–#04):</strong> Abba, Mommy, Nael, Mekimi.</li>
      <li><strong>12 Double-Sided Room Cards (#05–#16):</strong> 3 per House Zone (9 dealt each game, 3 boxed).</li>
      <li><strong>18 Mission Cards (#17–#34):</strong> 10 Team Chores (2+ Helpers) and 8 Errands (Start → End).</li>
      <li><strong>10 Household Tools (#35–#44):</strong> 4 Ice Coffee Boost, 3 Strategic Snack Summons, 3 Cousin Aviel Drops By!.</li>
      <li><strong>18 Slow-Downs (#45–#62):</strong> 15 Single-Zone, 2 Double Trouble, 1 <em>Time Flies</em> (boxed in Cooperative mode).</li>
      <li><strong>10 Shabbat Clock Cards (#63–#72):</strong> 9 Friday Afternoon, 1 <em>Shabbat Begins!</em>.</li>
    </ul>
    <p class="muted" style="margin-top:2pt;"><em>Note:</em> Cooperative mode uses only this booklet. A separate bonus pamphlet covers the 1-versus-3 Gremlin mode.</p>
  </div>
  <div class="footer"><span>Preparing for Shabbat · Cooperative</span><span>3</span></div>
</section>"""

    pages[4] = """<section class="page" data-page="4">
  <div class="page-body">
    <h1>Setup (Cooperative mode)</h1>
    <p class="muted">See the table diagram on page 5 and difficulty counts on page 9.</p>
    <ol class="steps">
      <li><strong>Build the 3×3 house:</strong> Shuffle all 12 Room cards and deal 9 upright (Clear) in a 3×3 grid with ~1 inch between cards so rooms turn sideways cleanly. Confirm all 4 Zones appear; if one is missing, swap the bottom-right room for a random set-aside room of that Zone. Box the 3 unused rooms.</li>
      <li><strong>Starting clutter:</strong> In <strong>Beginner</strong>, turn the Center room sideways (Cluttered). In <strong>Standard and Hard</strong>, turn Top-Center and Bottom-Center sideways (Cluttered). Leave the other rooms upright (Clear).</li>
      <li><strong>Place the 4 Helpers:</strong> Abba Top-Left, Nael Top-Right, Mommy Bottom-Right, Mekimi Bottom-Left. Keep each Helper Power Card face-up in front of its player to hold carried Errands.</li>
      <li><strong>Deal Missions:</strong> Shuffle all 18 Missions. Deal your mode's count (<strong>10</strong> Beginner, <strong>14</strong> Standard, <strong>16</strong> Hard) and box the rest unseen. Flip 4 face-up into the Mission Row; stack the rest face-down as the Mission Deck. Leave space for the Done Pile.</li>
      <li><strong>Build the Shabbat Clock:</strong> Put <em>Shabbat Begins!</em> face-down on the far right, with 5 <em>Friday Afternoon</em> cards face-down to its left in Standard and Hard (<strong>6 total</strong>) or 6 in Beginner (<strong>7 total</strong>). Box the remaining Clock cards.</li>
      <li><strong>Tools and Event Deck:</strong> Shuffle all 10 Tools face-down. Place <strong>2</strong> face-up in the Family Toolbox, <strong>box 3 unseen</strong>, and box <em>Time Flies</em> (<em>"Wait—Shabbat Is at WHAT Time?!"</em>) in all three Cooperative modes. Shuffle the remaining <strong>5 Tools</strong> with the other <strong>17 Slow-Downs</strong> to form a <strong>22-card Event Deck</strong>. Leave space for the Event Discard Pile.</li>
    </ol>
  </div>
  <div class="footer"><span>Preparing for Shabbat · Cooperative</span><span>4</span></div>
</section>"""

    pages[5] = """<section class="page" data-page="5">
  <div class="page-body">
    <h1>Table layout (Standard mode)</h1>
    <p class="muted">Arrange the cards like this before Abba's first turn.</p>
    <svg viewBox="0 0 212 240" width="100%" style="display:block; margin-top:2pt;">
      <text x="2" y="9" font-size="6.1" font-weight="700" fill="#1C1B19" font-family="DM Sans, Liberation Sans, sans-serif">SHABBAT CLOCK (6 face-down, left to right)</text>
      <g transform="translate(2, 13)">
        <rect x="0" y="0" width="29" height="17" rx="1.5" fill="#EFECE4" stroke="#5C5853" stroke-width="0.7"/>
        <text x="14.5" y="10.5" font-size="5.2" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, Liberation Sans, sans-serif">Fri 1</text>
        <rect x="33" y="0" width="29" height="17" rx="1.5" fill="#EFECE4" stroke="#5C5853" stroke-width="0.7"/>
        <text x="47.5" y="10.5" font-size="5.2" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, Liberation Sans, sans-serif">Fri 2</text>
        <rect x="66" y="0" width="29" height="17" rx="1.5" fill="#EFECE4" stroke="#5C5853" stroke-width="0.7"/>
        <text x="80.5" y="10.5" font-size="5.2" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, Liberation Sans, sans-serif">Fri 3</text>
        <rect x="99" y="0" width="29" height="17" rx="1.5" fill="#EFECE4" stroke="#5C5853" stroke-width="0.7"/>
        <text x="113.5" y="10.5" font-size="5.2" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, Liberation Sans, sans-serif">Fri 4</text>
        <rect x="132" y="0" width="29" height="17" rx="1.5" fill="#EFECE4" stroke="#5C5853" stroke-width="0.7"/>
        <text x="146.5" y="10.5" font-size="5.2" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, Liberation Sans, sans-serif">Fri 5</text>
        <rect x="165" y="0" width="42" height="17" rx="1.5" fill="#A62C2B" stroke="#7A1D1C" stroke-width="0.7"/>
        <text x="186" y="10.5" font-size="5.0" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, Liberation Sans, sans-serif">SHABBAT!</text>
      </g>
      <text x="2" y="38.5" font-size="4.85" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">Flip 1 Event card after every turn from start to finish · Flip 1 Clock after Mekimi.</text>

      <text x="2" y="51" font-size="6.1" font-weight="700" fill="#1C1B19" font-family="DM Sans, Liberation Sans, sans-serif">THE 3×3 HOUSE (9 Rooms, 1 in. gaps)</text>
      <g transform="translate(8, 56)">
        <rect x="0" y="0" width="38" height="32" rx="1.5" fill="#FFFFFF" stroke="#C45A1A" stroke-width="1"/>
        <text x="19" y="12" font-size="5.3" text-anchor="middle" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">Clear</text>
        <rect x="5" y="17" width="28" height="10" rx="1.5" fill="#28578A"/>
        <text x="19" y="24" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, Liberation Sans, sans-serif">ABBA</text>

        <rect x="46" y="5" width="46" height="22" rx="1.5" fill="#F6EFE2" stroke="#C45A1A" stroke-width="1" stroke-dasharray="2.5,1.5"/>
        <text x="69" y="15" font-size="5.2" font-weight="700" text-anchor="middle" fill="#C45A1A" font-family="DM Sans, Liberation Sans, sans-serif">CLUTTERED</text>
        <text x="69" y="22" font-size="4.6" text-anchor="middle" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">(sideways)</text>

        <rect x="100" y="0" width="38" height="32" rx="1.5" fill="#FFFFFF" stroke="#1E7278" stroke-width="1"/>
        <text x="119" y="12" font-size="5.3" text-anchor="middle" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">Clear</text>
        <rect x="105" y="17" width="28" height="10" rx="1.5" fill="#1E7278"/>
        <text x="119" y="24" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, Liberation Sans, sans-serif">NAEL</text>

        <rect x="0" y="38" width="38" height="32" rx="1.5" fill="#FFFFFF" stroke="#28578A" stroke-width="1"/>
        <text x="19" y="56" font-size="5.3" text-anchor="middle" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">Clear</text>

        <rect x="50" y="38" width="38" height="32" rx="1.5" fill="#FFFFFF" stroke="#6A3D82" stroke-width="1"/>
        <text x="69" y="53" font-size="5.3" text-anchor="middle" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">Center</text>
        <text x="69" y="61" font-size="4.5" text-anchor="middle" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">(Clear*)</text>

        <rect x="100" y="38" width="38" height="32" rx="1.5" fill="#FFFFFF" stroke="#C45A1A" stroke-width="1"/>
        <text x="119" y="56" font-size="5.3" text-anchor="middle" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">Clear</text>

        <rect x="0" y="76" width="38" height="32" rx="1.5" fill="#FFFFFF" stroke="#6A3D82" stroke-width="1"/>
        <text x="19" y="88" font-size="5.3" text-anchor="middle" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">Clear</text>
        <rect x="3" y="93" width="32" height="10" rx="1.5" fill="#6A3D82"/>
        <text x="19" y="100" font-size="5.0" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, Liberation Sans, sans-serif">MEKIMI</text>

        <rect x="46" y="81" width="46" height="22" rx="1.5" fill="#F6EFE2" stroke="#1E7278" stroke-width="1" stroke-dasharray="2.5,1.5"/>
        <text x="69" y="91" font-size="5.2" font-weight="700" text-anchor="middle" fill="#1E7278" font-family="DM Sans, Liberation Sans, sans-serif">CLUTTERED</text>
        <text x="69" y="98" font-size="4.6" text-anchor="middle" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">(sideways)</text>

        <rect x="100" y="76" width="38" height="32" rx="1.5" fill="#FFFFFF" stroke="#28578A" stroke-width="1"/>
        <text x="119" y="88" font-size="5.3" text-anchor="middle" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">Clear</text>
        <rect x="103" y="93" width="32" height="10" rx="1.5" fill="#9E2A5C"/>
        <text x="119" y="100" font-size="5.0" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, Liberation Sans, sans-serif">MOMMY</text>
      </g>

      <g transform="translate(154, 56)">
        <rect x="0" y="0" width="52" height="28" rx="1.5" fill="#EFECE4" stroke="#5C5853" stroke-width="0.7"/>
        <text x="26" y="12" font-size="5.2" font-weight="700" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, Liberation Sans, sans-serif">Event Deck</text>
        <text x="26" y="20" font-size="4.5" text-anchor="middle" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">(5 Tools + 17 SD)</text>

        <rect x="0" y="34" width="52" height="24" rx="1.5" fill="#FBFAF7" stroke="#5C5853" stroke-width="0.7" stroke-dasharray="2,1.5"/>
        <text x="26" y="48" font-size="5.0" text-anchor="middle" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">Event Discard</text>

        <rect x="0" y="64" width="52" height="44" rx="1.5" fill="#FFFFFF" stroke="#28578A" stroke-width="0.8"/>
        <text x="26" y="76" font-size="5.3" font-weight="700" text-anchor="middle" fill="#28578A" font-family="DM Sans, Liberation Sans, sans-serif">Family</text>
        <text x="26" y="84" font-size="5.3" font-weight="700" text-anchor="middle" fill="#28578A" font-family="DM Sans, Liberation Sans, sans-serif">Toolbox</text>
        <text x="26" y="95" font-size="4.6" text-anchor="middle" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">(2 face-up start;</text>
        <text x="26" y="102" font-size="4.6" text-anchor="middle" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">3 Tools boxed)</text>
      </g>

      <text x="2" y="179" font-size="6.1" font-weight="700" fill="#1C1B19" font-family="DM Sans, Liberation Sans, sans-serif">MISSION ROW (4 face-up) + DECK + DONE PILE</text>
      <g transform="translate(2, 184)">
        <rect x="0" y="0" width="32" height="26" rx="1.5" fill="#FFFFFF" stroke="#1C1B19" stroke-width="0.7"/>
        <text x="16" y="15" font-size="5.0" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, Liberation Sans, sans-serif">Mission 1</text>
        <rect x="35" y="0" width="32" height="26" rx="1.5" fill="#FFFFFF" stroke="#1C1B19" stroke-width="0.7"/>
        <text x="51" y="15" font-size="5.0" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, Liberation Sans, sans-serif">Mission 2</text>
        <rect x="70" y="0" width="32" height="26" rx="1.5" fill="#FFFFFF" stroke="#1C1B19" stroke-width="0.7"/>
        <text x="86" y="15" font-size="5.0" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, Liberation Sans, sans-serif">Mission 3</text>
        <rect x="105" y="0" width="32" height="26" rx="1.5" fill="#FFFFFF" stroke="#1C1B19" stroke-width="0.7"/>
        <text x="121" y="15" font-size="5.0" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, Liberation Sans, sans-serif">Mission 4</text>
        <rect x="141" y="0" width="31" height="26" rx="1.5" fill="#EFECE4" stroke="#5C5853" stroke-width="0.7"/>
        <text x="156.5" y="12" font-size="4.8" font-weight="700" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, Liberation Sans, sans-serif">Deck</text>
        <text x="156.5" y="19" font-size="4.5" text-anchor="middle" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">(10)</text>
        <rect x="175" y="0" width="31" height="26" rx="1.5" fill="#FBFAF7" stroke="#5C5853" stroke-width="0.7" stroke-dasharray="2,1.5"/>
        <text x="190.5" y="15" font-size="4.8" text-anchor="middle" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">Done</text>
      </g>
      <text x="2" y="222" font-size="4.9" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">*Beginner: only Center is Cluttered; 7 Clock cards; 10 Missions (Deck 6).</text>
      <text x="2" y="232" font-size="4.9" fill="#5C5853" font-family="DM Sans, Liberation Sans, sans-serif">Always box Time Flies in Co-op · Win = all Missions done + 0 Red Blocked.</text>
    </svg>
  </div>
  <div class="footer"><span>Preparing for Shabbat · Cooperative</span><span>5</span></div>
</section>"""

    pages[6] = """<section class="page tight" data-page="6">
  <div class="page-body">
    <h1>Your turn: Step 1 (2 Actions)</h1>
    <p>Each turn has two steps: take up to <strong>2 Actions</strong> in any order, then flip <strong>1 Event card</strong> (page 7). You may repeat an action or stop early. Free bonuses may happen before, between, or after your 2 Actions.</p>
    <h2>1. Move (1 Action)</h2>
    <p>Walk 1 room up, down, left, or right (no diagonals). You can enter and leave Clear, Cluttered, and Blocked rooms.</p>
    <h2>2. Tidy Room (1 Action)</h2>
    <p>In a sideways Cluttered room, turn it upright to Clear (1 Helper). In a red Blocked room, flip it straight back to Clear (2+ Helpers in that room, or Abba alone).</p>
    <h2>3. Do a Mission (1 Action)</h2>
    <ul>
      <li><strong>Team Chore:</strong> With 2+ Helpers in a Clear room matching the Zone (or Cluttered with Nael and a teammate), move the card to the Done Pile.</li>
      <li><strong>Errand:</strong> Pick Up in a Clear room matching the Start Zone and place on your Helper card (no carry limit); Deliver in a Clear room matching the End Zone to move 1 carried Errand to the Done Pile. Both require a Clear room, except on Mommy's turn (Cluttered works too).</li>
      <li><strong>Free Handoff (0 Actions):</strong> Anytime during Step 1, give or take any carried Errands with any teammate in your same room.</li>
      <li><strong>Instant Refill:</strong> Whenever a Mission leaves the Row, immediately flip the top Mission Deck card so 4 remain face-up while cards remain.</li>
    </ul>
    <h2>4. Use a Household Tool (1 Action, any room)</h2>
    <ul>
      <li><strong>Ice Coffee Boost (reusable):</strong> Turn 1 or 2 Cluttered rooms anywhere upright to Clear. Cannot fix Red Blocked rooms. Discard.</li>
      <li><strong>Strategic Snack Summons (reusable):</strong> Pull any 1 teammate from anywhere into your room (carried Errands travel with them). Discard.</li>
      <li><strong>Cousin Aviel Drops By! (one-time shield):</strong> Place on the leftmost unshielded face-down Clock card. When it would flip, box Aviel instead.</li>
    </ul>
  </div>
  <div class="footer"><span>Preparing for Shabbat · Cooperative</span><span>6</span></div>
</section>"""

    pages[7] = """<section class="page tight" data-page="7">
  <div class="page-body">
    <h1>Step 2: Events and end of round</h1>
    <p>Always flip <strong>1 Event card</strong> at the end of every player's turn from start to finish (no double-event crunch). If the Event Deck is empty when you draw, shuffle the Event Discard Pile face-down first.</p>
    <ul>
      <li><strong>Household Tool:</strong> Place face-up in the Family Toolbox (no cap).</li>
      <li><strong>Single-Zone Slow-Down:</strong> Scan matching Zone rooms left to right, top to bottom (skip Blocked). Flip the 1st Cluttered room to Red Blocked; else turn the 1st Clear room sideways to Cluttered. If all are Blocked, nothing happens. Discard.</li>
      <li><strong>Double Trouble:</strong> Resolve a normal Slow-Down for the left Zone first, then the right Zone. Discard.</li>
      <li><strong>Time Flies:</strong> Stays in the box in Cooperative mode.</li>
    </ul>
    <p class="muted">Slow-Downs always flip a Cluttered room to Blocked before touching a Clear room. Abba's Clutter Guard protects whichever Cluttered room he stands in.</p>
    <h2>End of round</h2>
    <p>Only after Mekimi finishes her turn, do 1 Clock Flip (or return a <em>Cousin Aviel</em> shield on that leftmost face-down Clock card to the box). If <em>Shabbat Begins!</em> flips face-up while any Mission or any Red Blocked room remains, the family loses. Otherwise start the next round with Abba.</p>
    <h2>Key edge cases</h2>
    <ul>
      <li><strong>Cleanup Phase (all Missions done, Red room(s) left):</strong> Keep taking turns normally (still flipping 1 Event per turn and 1 Clock after Mekimi). The instant the last Red Blocked room flips Clear (via 2+ Helpers or Abba), <strong>you win immediately</strong> (skip Event &amp; Clock). <em>Ice Coffee Boost</em> cannot fix Blocked rooms.</li>
      <li><strong>Empty Mission Deck:</strong> With fewer than 4 Missions left total, stop refilling past the deck running out.</li>
      <li><strong>Multiple Cousin Aviel shields:</strong> Guard consecutive face-down Clock cards up to the number remaining. Each shield blocks 1 flip and returns to the box.</li>
    </ul>
  </div>
  <div class="footer"><span>Preparing for Shabbat · Cooperative</span><span>7</span></div>
</section>"""

    pages[8] = """<section class="page" data-page="8">
  <div class="page-body">
    <h1>Meet the Cooper helpers</h1>
    <p>Helper powers apply on top of the four standard actions.</p>
    <table class="helper-table">
      <thead>
        <tr>
          <th style="width:23%">Helper</th>
          <th>Power and example</th>
        </tr>
      </thead>
      <tbody>
        <tr>
          <td><strong>Abba</strong><br><span class="muted">Top-Left<br>Turn 1</span></td>
          <td><strong>Solo Cleanup (your turn):</strong> Unblock a Red Blocked room alone (1 Action).<br><strong>Clutter Guard (always on):</strong> While Abba stands in a Cluttered room, Slow-Downs cannot flip it Blocked (only the hit on Abba's room cancels; on Double Trouble the other Zone's hit still resolves).<br><span class="muted">Ex: Standing in Cluttered Fridge stops a Kitchen Slow-Down.</span></td>
        </tr>
        <tr>
          <td><strong>Nael</strong><br><span class="muted">Top-Right<br>Turn 2</span></td>
          <td><strong>Learning Tower Power (always on):</strong> While Nael shares a Cluttered room with a teammate, either one can finish a Team Chore there on either player's turn (not Blocked).<br><span class="muted">Ex: Nael and Abba finish Set the Shabbat Table in Cluttered Chairs.</span></td>
        </tr>
        <tr>
          <td><strong>Mommy</strong><br><span class="muted">Bot-Right<br>Turn 3</span></td>
          <td><strong>Errand Express (your turn):</strong> Once per turn, Pick Up or Deliver 1 Errand for free (before, between, or after your 2 Actions). Works in Cluttered rooms (not Blocked).<br><span class="muted">Ex: Enter Cluttered Kitchen, pick up Challah free, still have 1 Action.</span></td>
        </tr>
        <tr>
          <td><strong>Mekimi</strong><br><span class="muted">Bot-Left<br>Turn 4</span></td>
          <td><strong>Turbo Crawl (your turn):</strong> Whenever Mekimi spends 1 Action to Move, jump straight into any room on the board.<br><span class="muted">Ex: Jump from Bottom-Left straight to Top-Right in 1 Action.</span></td>
        </tr>
      </tbody>
    </table>
    <p class="muted" style="margin-top:2.5pt;">Tip: Leaving a key delivery room Cluttered with Abba standing inside keeps Slow-Downs from flipping it Blocked while Mommy and Nael can still work there.</p>
  </div>
  <div class="footer"><span>Preparing for Shabbat · Cooperative</span><span>8</span></div>
</section>"""

    pages[9] = """<section class="page" data-page="9">
  <div class="page-body">
    <h1>Room states and difficulty</h1>
    <table>
      <thead>
        <tr>
          <th>State</th>
          <th>Move</th>
          <th>Tidy</th>
          <th>Team</th>
          <th>Errand</th>
          <th>Handoff/Tool</th>
        </tr>
      </thead>
      <tbody>
        <tr>
          <td><strong>Clear</strong></td>
          <td>Yes</td>
          <td>No need</td>
          <td>Yes</td>
          <td>Yes</td>
          <td>Yes</td>
        </tr>
        <tr>
          <td><strong>Cluttered</strong></td>
          <td>Yes</td>
          <td>1 Helper</td>
          <td>With Nael</td>
          <td>Mommy's turn</td>
          <td>Yes</td>
        </tr>
        <tr>
          <td><strong>Blocked</strong></td>
          <td>Yes</td>
          <td>2+ or Abba</td>
          <td>No</td>
          <td>No</td>
          <td>Yes</td>
        </tr>
      </tbody>
    </table>
    <h2>Cooperative difficulty modes</h2>
    <p class="muted" style="margin-bottom:2pt;">Every mode uses the same Clean House, Zero Crunch rules: <strong>2</strong> start / <strong>5</strong> deck / <strong>3</strong> boxed Tools, <em>Time Flies</em> <strong>boxed</strong> (22-card Event Deck), <strong>1 Event/turn</strong>, and <strong>0 Red Blocked</strong> to win.</p>
    <table class="diff-table">
      <thead>
        <tr>
          <th>Mode</th>
          <th>Missions</th>
          <th>Clock</th>
          <th>Start Clutter</th>
          <th>Best For</th>
        </tr>
      </thead>
      <tbody>
        <tr>
          <td><strong>Beginner</strong></td>
          <td>10</td>
          <td>7</td>
          <td>1 (Center)</td>
          <td>Ages 6+ &amp; first game</td>
        </tr>
        <tr>
          <td><strong>Standard</strong></td>
          <td>14</td>
          <td>6</td>
          <td>2 (Top &amp; Bot)</td>
          <td>Balanced family game</td>
        </tr>
        <tr>
          <td><strong>Hard</strong></td>
          <td>16</td>
          <td>6</td>
          <td>2 (Top &amp; Bot)</td>
          <td>Tough family challenge</td>
        </tr>
      </tbody>
    </table>
    <p style="font-size:5.25pt; line-height:1.24; margin-bottom:2.2pt;">Want one notch gentler or tougher? Subtract or add 1 Mission card (<strong>13</strong> for gentler Standard with younger kids, <strong>17</strong> or all <strong>18</strong> Missions for seasoned teams).</p>
    <div class="rule-box" style="margin-top:2pt;">
      <p style="font-size:4.85pt; line-height:1.2; color:#5C5853;"><strong>Simulator benchmark (Standard, 200-seed C++ sim):</strong> Child 11.5% · Family (Mixed) 64.0% · Master 97.0% · 62.5% close finishes. These are neural-network evaluations, not measured human playtests — shift by 1 Mission after 3 to 5 games at your table.</p>
    </div>
  </div>
  <div class="footer"><span>Preparing for Shabbat · Cooperative</span><span>9</span></div>
</section>"""

    pages[10] = """<section class="page tight" data-page="10">
  <div class="page-body">
    <h1>One-round example</h1>
    <p class="muted">Standard mode, mid-afternoon (always 1 Event card at the end of every player's turn).</p>
    <p><strong>1. Abba:</strong> Moves right into Red Blocked <em>The Salon</em> (Action 1) and uses Solo Cleanup to flip it Clear alone (Action 2). Event: a Kitchen Slow-Down flips Cluttered <em>The Fridge</em> (where Mommy stands) to Blocked.</p>
    <p><strong>2. Nael:</strong> Plays <em>Strategic Snack Summons</em> to pull Abba into Cluttered <em>The Dining Table</em> (Action 1), then uses Learning Tower Power to finish <em>Set the Shabbat Table</em> (Action 2) and refills the Mission Row to 4. Event: draws <em>Cousin Aviel Drops By!</em> into the Family Toolbox.</p>
    <p><strong>3. Mommy:</strong> Walks out of Blocked <em>The Fridge</em> into Clear <em>Chairs</em> (Action 1), delivers <em>Challah: Mixer to Oven</em> for free using Errand Express, and places <em>Cousin Aviel</em> onto the leftmost face-down Clock card (Action 2). Event: a Downstairs Slow-Down turns Clear <em>The Salon</em> sideways to Cluttered.</p>
    <p><strong>4. Mekimi:</strong> Uses Turbo Crawl to jump straight into Clear <em>The Giant Island</em> (Action 1) and picks up <em>Half Baked Harvest Showstopper</em> (Action 2), refilling the Mission Row. Event: a Table Slow-Down targets Cluttered <em>The Dining Table</em>, and Abba's Clutter Guard cancels the hit.</p>
    <p><strong>End of round:</strong> <em>Cousin Aviel</em> blocks the Clock Flip and returns to the box. The next round begins with Abba.</p>
    <div class="rule-box" style="margin-top:3pt;">
      <p style="font-size:4.9pt; line-height:1.2;"><strong>Clean House tip:</strong> Keep Red Blocked rooms under control as you go so you do not get stuck in a last-round Cleanup scramble after the final Mission is done.</p>
    </div>
  </div>
  <div class="footer"><span>Preparing for Shabbat · Cooperative</span><span>10</span></div>
</section>"""

    pages[11] = """<section class="page kid-page" data-page="11">
  <div class="page-body">
    <h1>Kid's first-game guide (ages 6+)</h1>
    <p><strong>Goal:</strong> Finish all the Missions <strong>AND</strong> clear every red Blocked room before <em>Shabbat Begins!</em> flips over.</p>
    <h2>On your turn, do 2 things</h2>
    <ul>
      <li><strong>Walk</strong> 1 room up, down, left, or right. (Mekimi jumps anywhere.)</li>
      <li><strong>Tidy</strong> a sideways room alone, or flip a red room back with a friend. (Abba fixes red rooms alone.)</li>
      <li><strong>Finish a Team Chore</strong> with a friend in a Clear room of that color.</li>
      <li><strong>Carry an Errand</strong> from its Start color to its End color. Pass Errands to a friend in your room anytime for free.</li>
      <li><strong>Play a Tool</strong> from the Toolbox from any room.</li>
    </ul>
    <h2>Then flip 1 Event card</h2>
    <p>Always flip <strong>1 Event card</strong> at the end of every player's turn. Tools go to the Toolbox; Slow-Downs mess up their Zone.</p>
    <p>After Mekimi's turn, flip 1 Clock card closer to sunset, then start again with Abba.</p>
  </div>
  <div class="footer"><span>Preparing for Shabbat · Cooperative</span><span>11</span></div>
</section>"""

    pages[12] = """<section class="page" data-page="12">
  <div class="page-body">
    <h1 style="font-size:8.9pt;">Tabletop quick reference</h1>
    <p style="font-size:5.45pt; margin-bottom:2.2pt;"><strong>Turn order:</strong> Abba → Nael → Mommy → Mekimi → Clock Flip.<br>
    <strong>Each turn:</strong> 2 Actions (+ Free Handoff), then flip <strong>1 Event card</strong>.</p>
    <div class="ref-grid">
      <div class="ref-block">
        <h2>4 Actions</h2>
        <ul>
          <li><strong>Move:</strong> 1 room straight</li>
          <li><strong>Tidy:</strong> Cluttered (1) / Blocked (2+ or Abba)</li>
          <li><strong>Mission:</strong> Team Chore (2+) or Errand</li>
          <li><strong>Tool:</strong> Play from Toolbox (any room)</li>
        </ul>
      </div>
      <div class="ref-block">
        <h2>Events &amp; Clean House</h2>
        <ul>
          <li><strong>Every turn:</strong> Always 1 Event card</li>
          <li><strong>Scan L→R, T→B:</strong> 1st Cluttered → Blocked, else 1st Clear → Cluttered</li>
          <li><strong>Win:</strong> All Missions + 0 Red Blocked</li>
        </ul>
      </div>
    </div>
    <h2 style="font-size:6.35pt; margin-top:2pt;">Room states</h2>
    <p style="font-size:5.15pt; line-height:1.21; margin-bottom:2.2pt;"><strong>Clear:</strong> Everything works. <strong>Cluttered:</strong> Walk, Tidy (1), Handoff, Tools (Team with Nael; Errands on Mommy's turn). <strong>Blocked:</strong> Walk, Handoff, Tools; unblock with 2+ Helpers or Abba (<em>Ice Coffee</em> does not fix Blocked).</p>
    <h2 style="font-size:6.35pt; margin-top:2pt;">Four Cooper helpers</h2>
    <ul style="padding-left:8pt; margin-bottom:2.2pt;">
      <li style="font-size:5.15pt; line-height:1.19; margin-bottom:1.1pt;"><strong>Abba:</strong> Unblocks Red alone; Clutter Guard cancels flips on his Cluttered room.</li>
      <li style="font-size:5.15pt; line-height:1.19; margin-bottom:1.1pt;"><strong>Nael:</strong> With a teammate in a Cluttered room, either finishes Team Chores.</li>
      <li style="font-size:5.15pt; line-height:1.19; margin-bottom:1.1pt;"><strong>Mommy:</strong> 1 free Pick Up or Deliver per turn; works in Cluttered rooms.</li>
      <li style="font-size:5.15pt; line-height:1.19; margin-bottom:1.1pt;"><strong>Mekimi:</strong> Jumps straight into any room on any Move action.</li>
    </ul>
    <div class="rule-box" style="margin:2pt 0; padding:2.8pt 0;">
      <p style="font-size:5.05pt; line-height:1.22;"><strong>Cooperative difficulties (Clean House, Zero Crunch):</strong><br>
      <strong>Beginner:</strong> 10 Missions · 7 Clocks · 1 clutter (Center)<br>
      <strong>Standard:</strong> 14 Missions · 6 Clocks · 2 clutter (Top &amp; Bottom Center)<br>
      <strong>Hard:</strong> 16 Missions · 6 Clocks · 2 clutter (Top &amp; Bottom Center)<br>
      <span class="muted">All modes: 2 Start / 5 Deck / 3 Box Tools · <em>Time Flies</em> boxed (22-card Event Deck) · 1 Event/turn · 0 Red Blocked to win.</span></p>
    </div>
    <p class="muted" style="font-size:4.6pt; margin-top:2pt; text-align:center;">Print note: Full 72-card deck list is in <em>RULES.md</em> and the live web app's 72-Card Gallery.</p>
  </div>
  <div class="footer"><span>Preparing for Shabbat: Cooper Family Edition</span><span>12</span></div>
</section>"""

    return pages


def build_pocket_html(pages: dict[int, str]) -> str:
    body = "\n".join(pages[i] for i in range(1, 13))
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>Preparing for Shabbat — Cooperative Rulebook (12pp Pocket)</title>
{FONT_LINKS}
<style>
  @page {{
    size: 2.75in 3.75in;
    margin: 0;
  }}
  {SHARED_CSS}
  .page {{
    page-break-after: always;
    break-after: page;
  }}
  .page:last-child {{
    page-break-after: auto;
    break-after: auto;
  }}
</style>
</head>
<body>
{body}
</body>
</html>
"""


def wrap_panel_content(page_num: int, page_html: str, panel_w_mm: float, panel_h_mm: float, scale: float) -> str:
    if page_num == 1:
        # Cover fills full A5/A6 panel edge-to-edge cleanly
        m = re.search(r'<img src="([^"]+)"', page_html)
        src = m.group(1) if m else ""
        return f"""<div class="panel panel-cover" style="width:{panel_w_mm}mm;height:{panel_h_mm}mm;">
  <img src="{src}" alt="Preparing for Shabbat Cover">
</div>"""
    scaled_h_mm = 95.25 * scale
    top_mm = max(0.0, (panel_h_mm - scaled_h_mm) / 2.0)
    return f"""<div class="panel" style="width:{panel_w_mm}mm;height:{panel_h_mm}mm;">
  <div class="scaler" style="top:{top_mm:.3f}mm;transform:scale({scale:.5f});">
    {page_html}
  </div>
</div>"""


def build_a4_a5_html(pages: dict[int, str]) -> str:
    # A4 landscape: 297 x 210 mm -> two A5 halves (148.5 x 210 mm each).
    # Scale 2.75in (69.85mm) -> 148.5mm = 2.126x (height 95.25*2.126 = 202.5mm inside 210mm).
    scale = 148.5 / 69.85
    sheets = []
    for idx, (left_p, right_p) in enumerate(IMPOSITION_12PP, start=1):
        left_html = wrap_panel_content(left_p, pages[left_p], 148.5, 210.0, scale)
        right_html = wrap_panel_content(right_p, pages[right_p], 148.5, 210.0, scale)
        sheets.append(f"""<div class="sheet" data-sheet="{idx}">
  {left_html}
  {right_html}
  <div class="fold-tick fold-top"></div>
  <div class="fold-tick fold-bottom"></div>
</div>""")
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>Preparing for Shabbat — Cooperative Rulebook (A4 Fold-to-A5 Duplex)</title>
{FONT_LINKS}
<style>
  @page {{
    size: 297mm 210mm;
    margin: 0;
  }}
  {SHARED_CSS}
  .sheet {{
    width: 297mm;
    height: 210mm;
    position: relative;
    display: flex;
    flex-direction: row;
    overflow: hidden;
    background: #FBFAF7;
    page-break-after: always;
    break-after: page;
  }}
  .sheet:last-child {{
    page-break-after: auto;
    break-after: auto;
  }}
  .panel {{
    position: relative;
    overflow: hidden;
    background: #FBFAF7;
    flex: 0 0 auto;
  }}
  .panel-cover {{
    background: #1E3A89;
  }}
  .panel-cover img {{
    width: 100%;
    height: 100%;
    object-fit: cover;
    display: block;
  }}
  .scaler {{
    position: absolute;
    left: 0;
    width: 2.75in;
    height: 3.75in;
    transform-origin: top left;
  }}
  .fold-tick {{
    position: absolute;
    left: 148.5mm;
    width: 0;
    height: 3.5mm;
    border-left: 0.45pt solid rgba(92, 88, 83, 0.45);
    pointer-events: none;
  }}
  .fold-top {{ top: 0; }}
  .fold-bottom {{ bottom: 0; }}
</style>
</head>
<body>
{"".join(sheets)}
</body>
</html>
"""


def build_a4_a6_html(pages: dict[int, str]) -> str:
    # A4 portrait: 210 x 297 mm -> 2-up rows (210 x 148.5 mm each), each row = two A6 panels (105 x 148.5 mm).
    # Scale 2.75in (69.85mm) -> 105mm = 1.5032x (height 95.25*1.5032 = 143.18mm inside 148.5mm).
    scale = 105.0 / 69.85
    sheets = []
    for idx, (left_p, right_p) in enumerate(IMPOSITION_12PP, start=1):
        left_html = wrap_panel_content(left_p, pages[left_p], 105.0, 148.5, scale)
        right_html = wrap_panel_content(right_p, pages[right_p], 105.0, 148.5, scale)
        sheets.append(f"""<div class="sheet" data-sheet="{idx}">
  <div class="row">{left_html}{right_html}</div>
  <div class="row">{left_html}{right_html}</div>
  <div class="cut-line"></div>
  <span class="cut-label cut-left">&#9986;</span>
  <span class="cut-label cut-right">&#9986;</span>
  <div class="fold-tick" style="top:0;"></div>
  <div class="fold-tick" style="top:145.5mm;"></div>
  <div class="fold-tick" style="top:148.5mm;"></div>
  <div class="fold-tick" style="bottom:0;"></div>
</div>""")
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>Preparing for Shabbat — Cooperative Rulebook (A4 Cut-and-Fold-to-A6 Duplex)</title>
{FONT_LINKS}
<style>
  @page {{
    size: 210mm 297mm;
    margin: 0;
  }}
  {SHARED_CSS}
  .sheet {{
    width: 210mm;
    height: 297mm;
    position: relative;
    display: flex;
    flex-direction: column;
    overflow: hidden;
    background: #FBFAF7;
    page-break-after: always;
    break-after: page;
  }}
  .sheet:last-child {{
    page-break-after: auto;
    break-after: auto;
  }}
  .row {{
    width: 210mm;
    height: 148.5mm;
    display: flex;
    flex-direction: row;
    overflow: hidden;
    flex: 0 0 auto;
  }}
  .panel {{
    position: relative;
    overflow: hidden;
    background: #FBFAF7;
    flex: 0 0 auto;
  }}
  .panel-cover {{
    background: #1E3A89;
  }}
  .panel-cover img {{
    width: 100%;
    height: 100%;
    object-fit: cover;
    display: block;
  }}
  .scaler {{
    position: absolute;
    left: 0;
    width: 2.75in;
    height: 3.75in;
    transform-origin: top left;
  }}
  .cut-line {{
    position: absolute;
    left: 0;
    right: 0;
    top: 148.5mm;
    border-top: 0.5pt dashed rgba(92, 88, 83, 0.55);
    pointer-events: none;
  }}
  .cut-label {{
    position: absolute;
    top: 148.5mm;
    transform: translateY(-50%);
    font-size: 6.5pt;
    color: rgba(92, 88, 83, 0.9);
    line-height: 1;
    pointer-events: none;
    background: rgba(251, 250, 247, 0.92);
    border-radius: 1.5mm;
    padding: 0.4mm 1mm;
  }}
  .cut-left {{ left: 1.5mm; }}
  .cut-right {{ right: 1.5mm; }}
  .fold-tick {{
    position: absolute;
    left: 105mm;
    width: 0;
    height: 3mm;
    border-left: 0.45pt solid rgba(92, 88, 83, 0.45);
    pointer-events: none;
  }}
</style>
</head>
<body>
{"".join(sheets)}
</body>
</html>
"""


def run_node_render(html_path: str, pdf_path: str, png_dir: str | None = None,
                    png_selector: str = ".page", png_prefix: str = "page_",
                    dsf: float = 2.0, skip_indices: str = "", only_indices: str = "") -> None:
    cmd = ["node", RENDER_SCRIPT, "--html", html_path, "--pdf", pdf_path, "--png-selector", png_selector, "--png-prefix", png_prefix, "--dsf", str(dsf)]
    if png_dir:
        cmd += ["--png-dir", png_dir]
    if skip_indices:
        cmd += ["--skip-indices", skip_indices]
    if only_indices:
        cmd += ["--only-indices", only_indices]
    subprocess.run(cmd, cwd=REPO_ROOT, check=True)


def make_contact_sheet(paths: list[str], out_path: str, cols: int = 3) -> None:
    tile_w = 480
    gutter = 16
    tiles = []
    max_h = 1
    for p in paths:
        im = Image.open(p).convert("RGB")
        w, h = im.size
        th = int(round(h * (tile_w / w)))
        tiles.append(im.resize((tile_w, th), Image.Resampling.LANCZOS))
        max_h = max(max_h, th)
    rows = (len(tiles) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * (tile_w + gutter) + gutter, rows * (max_h + gutter) + gutter), (68, 68, 68))
    for i, t in enumerate(tiles):
        r, c = divmod(i, cols)
        sheet.paste(t, (gutter + c * (tile_w + gutter), gutter + r * (max_h + gutter)))
    sheet.save(out_path)


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def pdf_info(path: str) -> tuple[int, tuple[float, float] | None]:
    raw = open(path, "rb").read()
    # Count /Type /Page (not /Pages)
    pages = len(re.findall(rb"/Type\s*/Page(?![sA-Za-z])", raw))
    m = re.search(rb"/MediaBox\s*\[\s*([0-9.]+)\s+([0-9.]+)\s+([0-9.]+)\s+([0-9.]+)\s*\]", raw)
    box = (float(m.group(3)) - float(m.group(1)), float(m.group(4)) - float(m.group(2))) if m else None
    return pages, box


def build_all() -> None:
    os.makedirs(PREVIEW_DIR, exist_ok=True)
    os.makedirs(BOOKLET_DIR, exist_ok=True)
    pages = build_pages(encode_cover_data_uri())

    pocket_html = os.path.join(PREVIEW_DIR, "coop_12pp_pocket.html")
    a5_html = os.path.join(PREVIEW_DIR, "coop_12pp_a4_a5.html")
    a6_html = os.path.join(PREVIEW_DIR, "coop_12pp_a4_a6.html")

    with open(pocket_html, "w", encoding="utf-8") as f:
        f.write(build_pocket_html(pages))
    with open(a5_html, "w", encoding="utf-8") as f:
        f.write(build_a4_a5_html(pages))
    with open(a6_html, "w", encoding="utf-8") as f:
        f.write(build_a4_a6_html(pages))

    # 1. Pocket PDF + exact 825x1125 PNGs (keep untouched cover PNG byte-for-byte)
    raw_png_dir = os.path.join(PREVIEW_DIR, "raw_pocket")
    if os.path.exists(raw_png_dir):
        shutil.rmtree(raw_png_dir)
    run_node_render(
        pocket_html, PDF_POCKET, png_dir=raw_png_dir,
        png_selector=".page", png_prefix="coop_booklet_page_",
        dsf=3.125, skip_indices="0",
    )
    shutil.copy2(COVER_SRC, os.path.join(BOOKLET_DIR, "coop_booklet_page_01.png"))
    coop_pngs = [os.path.join(BOOKLET_DIR, "coop_booklet_page_01.png")]
    for i in range(2, 13):
        src = os.path.join(raw_png_dir, f"coop_booklet_page_{i:02d}.png")
        dst = os.path.join(BOOKLET_DIR, f"coop_booklet_page_{i:02d}.png")
        im = Image.open(src).convert("RGB")
        if im.size != (825, 1125):
            im = im.resize((825, 1125), Image.Resampling.LANCZOS)
        im.save(dst, "PNG")
        coop_pngs.append(dst)

    # 2. A4 Fold-to-A5 Duplex PDF + preview PNGs for Sheet 1 Front & Sheet 3 Back
    run_node_render(
        a5_html, PDF_A5, png_dir=PREVIEW_DIR,
        png_selector=".sheet", png_prefix="a5_sheet_",
        dsf=1.5, only_indices="0,5",
    )

    # 3. A4 Cut-and-Fold-to-A6 Duplex PDF + preview PNG for Sheet 1 Front
    run_node_render(
        a6_html, PDF_A6, png_dir=PREVIEW_DIR,
        png_selector=".sheet", png_prefix="a6_sheet_",
        dsf=1.5, only_indices="0",
    )

    make_contact_sheet(coop_pngs[:6], os.path.join(PREVIEW_DIR, "coop_pages_01_06.png"), cols=3)
    make_contact_sheet(coop_pngs[6:], os.path.join(PREVIEW_DIR, "coop_pages_07_12.png"), cols=3)
    print(f"Generated contact sheets in {PREVIEW_DIR}: coop_pages_01_06.png, coop_pages_07_12.png")
    for p in (PDF_POCKET, PDF_A5, PDF_A6):
        n, box = pdf_info(p)
        print(f"  PDF {os.path.basename(p)}: {n} pages, box={box}, {os.path.getsize(p):,} bytes")


def update_manifest(drive_ids: dict[str, str] | None = None) -> None:
    existing = {}
    if os.path.exists(MANIFEST_PATH):
        with open(MANIFEST_PATH, "r", encoding="utf-8") as f:
            existing = json.load(f)

    existing_drive = existing.get("drive_ids", {})
    if drive_ids:
        existing_drive.update({k: v for k, v in drive_ids.items() if v})

    coop_pages = {}
    for i in range(1, 13):
        png_p = os.path.join(BOOKLET_DIR, f"coop_booklet_page_{i:02d}.png")
        webp_p = os.path.join(PUBLIC_BOOKLET, f"coop_booklet_page_{i:02d}.webp")
        coop_pages[f"{i:02d}"] = {
            "png_sha256": sha256_file(png_p) if os.path.exists(png_p) else None,
            "webp_sha256": sha256_file(webp_p) if os.path.exists(webp_p) else None,
        }

    gremlin_pages = {}
    for i in range(1, 3):
        webp_p = os.path.join(PUBLIC_BOOKLET, f"gremlin_booklet_page_{i:02d}.webp")
        gremlin_pages[f"{i:02d}"] = {
            "webp_sha256": sha256_file(webp_p) if os.path.exists(webp_p) else None,
            "status": "DRAFT_PENDING_TUNING",
        }

    commit = subprocess.check_output(["git", "rev-parse", "--short", "HEAD"], cwd=REPO_ROOT, text=True).strip()
    manifest = {
        "schema_version": 2,
        "updated_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "rules_version": "coop_clean_house_zero_crunch_12pp+gremlin_pending",
        "base_commit": commit,
        "printed_deck_frozen": True,
        "coop_pdfs": {
            "pocket_2p75x3p75": {
                "path": os.path.relpath(PDF_POCKET, REPO_ROOT),
                "sha256": sha256_file(PDF_POCKET),
                "pages": 12,
                "size_pt": [198.0, 270.0],
            },
            "a4_fold_to_a5_duplex": {
                "path": os.path.relpath(PDF_A5, REPO_ROOT),
                "sha256": sha256_file(PDF_A5),
                "pages": 6,
                "size_pt": [841.9, 595.3],
            },
            "a4_cut_fold_to_a6_duplex": {
                "path": os.path.relpath(PDF_A6, REPO_ROOT),
                "sha256": sha256_file(PDF_A6),
                "pages": 6,
                "size_pt": [595.3, 841.9],
            },
        },
        "ai_weights": {
            "coop_int8_sha256": sha256_file(os.path.join(PUBLIC_ASSETS, "ai", "final_coop_weights.json")),
            "coop_float32_checkpoint": "ft_c2.bin",
            "coop_float32_sha256": "f668dfb6d3a4572f2bf983f0402d7ee47118090464f85398a2ede64d4dc8087c",
            "gremlin_int8_sha256": sha256_file(os.path.join(PUBLIC_ASSETS, "ai", "final_gremlin_weights.json")),
            "gremlin_float32_checkpoint": "gaz2_gen22_gremlin.bin",
            "gremlin_float32_sha256": "1454c32da81b2deb417038355e1ad22f22538b897c07770f62d4f98d36ec5a18",
        },
        "drive_ids": existing_drive,
        "coop_booklet_pages": coop_pages,
        "gremlin_booklet_pages": gremlin_pages,
    }
    with open(MANIFEST_PATH, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2)
        f.write("\n")
    print(f"Updated {MANIFEST_PATH}")


def check_all() -> int:
    errors: list[str] = []

    # 1. Check 12 Co-op PNGs
    for i in range(1, 13):
        p = os.path.join(BOOKLET_DIR, f"coop_booklet_page_{i:02d}.png")
        if not os.path.exists(p):
            errors.append(f"Missing PNG: {p}")
            continue
        im = Image.open(p)
        if im.mode != "RGB" or im.size != (825, 1125):
            errors.append(f"Bad PNG mode/size for {p}: {im.mode} {im.size}")

    # 2. Check 12 Co-op WebPs + 2 Gremlin WebPs
    for i in range(1, 13):
        w = os.path.join(PUBLIC_BOOKLET, f"coop_booklet_page_{i:02d}.webp")
        if not os.path.exists(w):
            errors.append(f"Missing WebP: {w}")
            continue
        im = Image.open(w)
        if im.size != (750, 1023):
            errors.append(f"Bad Co-op WebP size for {w}: {im.size}")
    for i in range(1, 3):
        w = os.path.join(PUBLIC_BOOKLET, f"gremlin_booklet_page_{i:02d}.webp")
        if not os.path.exists(w):
            errors.append(f"Missing Gremlin WebP: {w}")
            continue
        im = Image.open(w)
        if im.size != (750, 1023):
            errors.append(f"Bad Gremlin WebP size for {w}: {im.size}")

    # 3. Check 3 PDFs (page counts & approximate MediaBox in pt)
    pdf_specs = [
        (PDF_POCKET, 12, 198.0, 270.0),
        (PDF_A5, 6, 841.9, 595.3),
        (PDF_A6, 6, 595.3, 841.9),
    ]
    for path, exp_pages, exp_w, exp_h in pdf_specs:
        if not os.path.exists(path):
            errors.append(f"Missing PDF: {path}")
            continue
        n, box = pdf_info(path)
        if n != exp_pages:
            errors.append(f"PDF page count mismatch for {os.path.basename(path)}: got {n}, expected {exp_pages}")
        if not box or abs(box[0] - exp_w) > 2.5 or abs(box[1] - exp_h) > 2.5:
            errors.append(f"PDF MediaBox mismatch for {os.path.basename(path)}: got {box}, expected ~({exp_w}, {exp_h})")

    # 4. Check SSOT_MANIFEST.json SHA-256 locks
    if not os.path.exists(MANIFEST_PATH):
        errors.append(f"Missing manifest: {MANIFEST_PATH}")
    else:
        m = json.load(open(MANIFEST_PATH, "r", encoding="utf-8"))
        for key, meta in m.get("coop_pdfs", {}).items():
            p = os.path.join(REPO_ROOT, meta["path"])
            if not os.path.exists(p) or sha256_file(p) != meta["sha256"]:
                errors.append(f"Manifest PDF SHA mismatch: {key}")
        for num, meta in m.get("coop_booklet_pages", {}).items():
            png_p = os.path.join(BOOKLET_DIR, f"coop_booklet_page_{num}.png")
            webp_p = os.path.join(PUBLIC_BOOKLET, f"coop_booklet_page_{num}.webp")
            if meta.get("png_sha256") and (not os.path.exists(png_p) or sha256_file(png_p) != meta["png_sha256"]):
                errors.append(f"Manifest PNG SHA mismatch: page {num}")
            if meta.get("webp_sha256") and (not os.path.exists(webp_p) or sha256_file(webp_p) != meta["webp_sha256"]):
                errors.append(f"Manifest WebP SHA mismatch: page {num}")
        ai = m.get("ai_weights", {})
        for label, fname in (("coop_int8_sha256", "final_coop_weights.json"), ("gremlin_int8_sha256", "final_gremlin_weights.json")):
            p = os.path.join(PUBLIC_ASSETS, "ai", fname)
            if ai.get(label) and sha256_file(p) != ai[label]:
                errors.append(f"Manifest AI SHA mismatch: {label}")

    # 5. Check repo doc hygiene
    agents_path = os.path.join(REPO_ROOT, "AGENTS.md")
    if os.path.exists(agents_path) and "9 Rooms" in open(agents_path, encoding="utf-8").read():
        errors.append("AGENTS.md still says '9 Rooms' instead of '12 Rooms'")

    if errors:
        print("SSOT CHECK FAILED:")
        for e in errors:
            print("  -", e)
        return 1
    print("SSOT CHECK PASSED: 12 Co-op PNGs, 12+2 WebPs, 3 PDFs (exact sizes/counts), manifest SHAs, and AGENTS.md clean.")
    return 0


def main() -> None:
    parser = argparse.ArgumentParser(description="Build & verify the 12-page Cooperative-Only Rulebook.")
    parser.add_argument("--no-build", action="store_true", help="Skip rendering HTML/PDF/PNGs.")
    parser.add_argument("--update-manifest", action="store_true", help="Write/refresh SSOT_MANIFEST.json.")
    parser.add_argument("--check", action="store_true", help="Validate outputs, dimensions, PDFs, manifest SHAs, and docs.")
    args = parser.parse_args()

    if not args.no_build and not (args.check and not args.update_manifest):
        build_all()
    if args.update_manifest:
        update_manifest()
    if args.check:
        sys.exit(check_all())


if __name__ == "__main__":
    main()
