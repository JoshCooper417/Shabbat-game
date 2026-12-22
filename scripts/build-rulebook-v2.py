#!/usr/bin/env python3
"""Build print-ready 16-page pocket booklet PDF (2.75in x 3.75in) and 300-DPI PNGs (825x1125px).

Preserves small_booklet_page_01.png and original Preparing_for_Shabbat_Rulebook_16pp.pdf.
Backs up original pages 2-16 to print-pack/04_Small_Booklet/v1_backup/.
Verifies zero DOM overflow on every single page before exporting.
"""

import base64
import os
import shutil
import tempfile
import time
from PIL import Image
import pypdfium2 as pdfium
from selenium import webdriver
from selenium.webdriver.chrome import options as chrome_options
from selenium.webdriver.chrome import service as chrome_service

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BOOKLET_DIR = os.path.join(REPO_ROOT, "print-pack", "04_Small_Booklet")
V1_BACKUP_DIR = os.path.join(BOOKLET_DIR, "v1_backup")
COVER_PNG = os.path.join(BOOKLET_DIR, "small_booklet_page_01.png")
OUT_PDF = os.path.join(BOOKLET_DIR, "Preparing_for_Shabbat_Rulebook_16pp_v2.pdf")
INTERMEDIATE_DIR = os.path.join(tempfile.gettempdir(), "shabbat_booklet_v2", "intermediate")
OUTPUT_DIR = os.path.join(tempfile.gettempdir(), "shabbat_booklet_v2", "output")


def encode_cover_data_uri() -> str:
    with open(COVER_PNG, "rb") as f:
        b64 = base64.b64encode(f.read()).decode("ascii")
    return f"data:image/png;base64,{b64}"


def build_html(cover_uri: str) -> str:
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>Preparing for Shabbat: Cooper Family Edition — Rulebook v2</title>
<link rel="preconnect" href="https://fonts.googleapis.com">
<link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=DM+Sans:ital,wght@0,400;0,700;1,400&family=Lora:wght@700&display=swap">
<style>
  @page {{
    size: 2.75in 3.75in;
    margin: 0;
  }}
  *, *::before, *::after {{
    box-sizing: border-box;
  }}
  html, body {{
    margin: 0;
    padding: 0;
    background: #FBFAF7;
    color: #1C1B19;
    font-family: 'DM Sans', 'Noto Sans', system-ui, sans-serif;
    -webkit-print-color-adjust: exact;
    print-color-adjust: exact;
  }}
  .page {{
    width: 2.75in;
    height: 3.75in;
    padding: 0.25in 0.25in 0.25in 0.25in;
    position: relative;
    overflow: hidden;
    background: #FBFAF7;
    page-break-after: always;
    break-after: page;
    display: flex;
    flex-direction: column;
    justify-content: space-between;
  }}
  .page:last-child {{
    page-break-after: auto;
    break-after: auto;
  }}
  .page-body {{
    flex: 1 1 auto;
    overflow: hidden;
    min-height: 0;
  }}
  .page-cover {{
    padding: 0;
    background: #1C2E6B;
  }}
  .page-cover img {{
    width: 2.75in;
    height: 3.75in;
    object-fit: cover;
    display: block;
  }}
  h1, h2, h3 {{
    font-family: 'Lora', Georgia, serif;
    color: #1C1B19;
    margin: 0;
    line-height: 1.12;
    text-wrap: balance;
  }}
  h1 {{
    font-size: 8.6pt;
    font-weight: 700;
    padding-bottom: 2pt;
    margin-bottom: 2.8pt;
    border-bottom: 0.75pt solid rgba(92, 88, 83, 0.28);
  }}
  h2 {{
    font-size: 6.4pt;
    font-weight: 700;
    margin-top: 3pt;
    margin-bottom: 1.2pt;
  }}
  p {{
    font-size: 5.55pt;
    line-height: 1.26;
    margin: 0 0 2.1pt 0;
    color: #1C1B19;
  }}
  .muted {{
    color: #5C5853;
    font-size: 5.2pt;
    line-height: 1.2;
  }}
  .rule-box {{
    border-top: 0.75pt solid rgba(92, 88, 83, 0.35);
    border-bottom: 0.75pt solid rgba(92, 88, 83, 0.35);
    padding: 3pt 0;
    margin: 3.2pt 0;
  }}
  .rule-box p {{
    margin: 0;
    font-size: 5.45pt;
    line-height: 1.24;
  }}
  ul, ol {{
    margin: 0 0 2.8pt 0;
    padding-left: 9.5pt;
  }}
  li {{
    font-size: 5.35pt;
    line-height: 1.22;
    margin-bottom: 1.2pt;
  }}
  ol.steps li {{
    font-size: 5.3pt;
    line-height: 1.2;
    margin-bottom: 1.5pt;
  }}
  table {{
    width: 100%;
    border-collapse: collapse;
    margin: 2.5pt 0 3pt 0;
  }}
  th, td {{
    text-align: left;
    vertical-align: top;
    padding: 1.25pt 1.8pt;
    font-size: 4.95pt;
    line-height: 1.15;
    border-bottom: 0.5pt solid rgba(92, 88, 83, 0.22);
  }}
  th {{
    font-weight: 700;
    color: #1C1B19;
    border-bottom: 0.75pt solid rgba(92, 88, 83, 0.45);
    background: rgba(92, 88, 83, 0.06);
  }}
  .badge {{
    display: inline-block;
    padding: 0.4pt 2.6pt;
    border-radius: 1.5pt;
    color: #FFFFFF;
    font-weight: 700;
    font-size: 5.2pt;
    line-height: 1.22;
  }}
  .z-kitchen {{ background: #C45A1A; }}
  .z-downstairs {{ background: #1E7278; }}
  .z-table {{ background: #28578A; }}
  .z-upstairs {{ background: #6A3D82; }}
  .z-blocked {{ background: #A62C2B; }}
  .footer {{
    flex: 0 0 auto;
    display: flex;
    justify-content: space-between;
    font-size: 4.9pt;
    color: #5C5853;
    border-top: 0.5pt solid rgba(92, 88, 83, 0.24);
    padding-top: 1.5pt;
    margin-top: 1.5pt;
  }}
  .tight p, .tight li {{
    font-size: 5.05pt;
    line-height: 1.18;
    margin-bottom: 1.1pt;
  }}
  .tight h2 {{
    font-size: 6.0pt;
    margin-top: 2.2pt;
    margin-bottom: 0.9pt;
  }}
  .kid-page h1 {{
    font-size: 10.5pt;
  }}
  .kid-page h2 {{
    font-size: 7.8pt;
    margin-top: 5pt;
  }}
  .kid-page p, .kid-page li {{
    font-size: 6.8pt;
    line-height: 1.34;
    margin-bottom: 2.6pt;
  }}
  .inv-table th, .inv-table td {{
    padding: 0.45pt 1.2pt;
    font-size: 4.05pt;
    line-height: 1.04;
  }}
  .ref-grid {{
    display: grid;
    grid-template-columns: 1fr 1fr;
    gap: 4pt;
    margin: 2pt 0;
  }}
  .ref-block h2 {{
    margin-top: 0;
    font-size: 6.6pt;
  }}
  .ref-block p, .ref-block li {{
    font-size: 4.95pt;
    line-height: 1.16;
    margin-bottom: 0.9pt;
  }}
  .ref-block ul {{
    padding-left: 7.5pt;
    margin-bottom: 1.5pt;
  }}
</style>
</head>
<body>

<!-- PAGE 1: COVER -->
<section class="page page-cover">
  <img src="{cover_uri}" alt="Preparing for Shabbat Cover">
</section>

<!-- PAGE 2: HOW TO WIN & CHOOSING HELPERS -->
<section class="page">
  <div class="page-body">
    <h1>How to win and choose helpers</h1>
    <p>Cooper Family Edition. 1 to 4 players, ages 6 and up, about 15 to 20 minutes.</p>
    <p>It is Friday afternoon in Givot Eden. Challah is rising, toys are spilling out of the Mamad, and winter sunset is coming fast. Work together as Abba, Nael, Mommy, and Mekimi to finish every Mission before <em>Shabbat Begins!</em> flips face-up on the Shabbat Clock.</p>
    <div class="rule-box">
      <p><strong>Win or lose:</strong> You win the moment the last Mission goes into the Done Pile. You lose if <em>Shabbat Begins!</em> flips face-up first.</p>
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
  <div class="footer"><span>Preparing for Shabbat</span><span>2</span></div>
</section>

<!-- PAGE 3: WHAT IS IN THE BOX -->
<section class="page">
  <div class="page-body">
    <h1>What is in the box</h1>
    <p>The printed box holds <strong>72 poker-size cards</strong> and <strong>4 3D-printed family Helpers</strong> (Abba, Mommy, Nael, and Mekimi).</p>
    <h2>The four House Zones (12 Rooms)</h2>
    <p class="muted">Bright room art on front (Clear upright, Cluttered sideways); red-striped Blocked side on back.</p>
    <table>
      <tbody>
        <tr>
          <td style="width:36%"><span class="badge z-kitchen">Kitchen</span><br><span class="muted">Chef's Hat</span></td>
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
      <li><strong>4 Helper Power Cards:</strong> Abba, Mommy, Nael, Mekimi.</li>
      <li><strong>12 Double-Sided Room Cards:</strong> 3 per House Zone.</li>
      <li><strong>18 Mission Cards:</strong> 10 Team Chores (2+ Helpers) and 8 Errands (Start to End).</li>
      <li><strong>10 Household Tools:</strong> 4 Ice Coffee Boost, 3 Strategic Snack Summons, 3 Cousin Aviel Drops By!.</li>
      <li><strong>18 Slow-Downs:</strong> 15 Single-Zone, 2 Double Trouble, 1 Time Flies.</li>
      <li><strong>10 Shabbat Clock Cards:</strong> 9 Friday Afternoon, 1 Shabbat Begins!.</li>
    </ul>
  </div>
  <div class="footer"><span>Preparing for Shabbat</span><span>3</span></div>
</section>

<!-- PAGE 4: SETUP (COOPERATIVE MODE) -->
<section class="page">
  <div class="page-body">
    <h1>Setup (Cooperative mode)</h1>
    <p class="muted">See the table diagram on page 5 and mode counts on page 10.</p>
    <ol class="steps">
      <li><strong>Build the 3×3 house:</strong> Shuffle 12 Room cards and deal 9 upright (Clear) in a 3×3 grid with ~1 inch between cards. Confirm all 4 Zones appear; if one is missing, swap the bottom-right room for a random set-aside room of that Zone. Box the 3 unused rooms.</li>
      <li><strong>Starting clutter:</strong> In <strong>Beginner</strong>, turn Center sideways (Cluttered). In <strong>Standard and Hard</strong>, turn Top-Center and Bottom-Center sideways (Cluttered). Leave the rest upright (Clear).</li>
      <li><strong>Place the 4 Helpers:</strong> Abba Top-Left, Nael Top-Right, Mommy Bottom-Right, Mekimi Bottom-Left. Keep each Helper Power Card face-up in front of its player.</li>
      <li><strong>Deal Missions:</strong> Shuffle all 18 Missions. Deal your mode's count (10 Beginner, 15 Standard, 17 Hard) and box the rest unseen. Flip 4 face-up into the Mission Row; stack the rest face-down as the Mission Deck. Leave space for the Done Pile.</li>
      <li><strong>Build the Shabbat Clock:</strong> Put <em>Shabbat Begins!</em> face-down on the far right, with 5 <em>Friday Afternoon</em> cards face-down to its left (6 total in Standard and Hard; 7 in Beginner). Box the rest.</li>
      <li><strong>Tools and Event Deck:</strong> Shuffle 10 Tools face-down. Put 2 face-up in the Family Toolbox, box 4 unseen, and shuffle the remaining 4 with the Slow-Downs (17 in Beginner with <em>Time Flies</em> boxed; 18 in Standard and Hard) to form the Event Deck. Leave space for the Event Discard Pile.</li>
    </ol>
  </div>
  <div class="footer"><span>Preparing for Shabbat</span><span>4</span></div>
</section>

<!-- PAGE 5: TABLE LAYOUT DIAGRAM -->
<section class="page">
  <div class="page-body">
    <h1>Table layout (Standard mode)</h1>
    <p class="muted">Arrange the cards like this before Abba's first turn.</p>
    <svg viewBox="0 0 212 246" width="100%" style="display:block; margin-top:1pt;">
      <text x="2" y="9" font-size="6.2" font-weight="700" fill="#1C1B19" font-family="DM Sans, sans-serif">SHABBAT CLOCK (6 face-down, left to right)</text>
      <g transform="translate(2, 13)">
        <rect x="0" y="0" width="29" height="17" rx="1.5" fill="#EFECE4" stroke="#5C5853" stroke-width="0.7"/>
        <text x="14.5" y="10.5" font-size="5.2" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Fri 1</text>
        <rect x="33" y="0" width="29" height="17" rx="1.5" fill="#EFECE4" stroke="#5C5853" stroke-width="0.7"/>
        <text x="47.5" y="10.5" font-size="5.2" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Fri 2</text>
        <rect x="66" y="0" width="29" height="17" rx="1.5" fill="#EFECE4" stroke="#5C5853" stroke-width="0.7"/>
        <text x="80.5" y="10.5" font-size="5.2" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Fri 3</text>
        <rect x="99" y="0" width="29" height="17" rx="1.5" fill="#EFECE4" stroke="#5C5853" stroke-width="0.7"/>
        <text x="113.5" y="10.5" font-size="5.2" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Fri 4</text>
        <rect x="132" y="0" width="29" height="17" rx="1.5" fill="#EFECE4" stroke="#5C5853" stroke-width="0.7"/>
        <text x="146.5" y="10.5" font-size="5.2" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Fri 5</text>
        <rect x="165" y="0" width="42" height="17" rx="1.5" fill="#A62C2B" stroke="#7A1D1C" stroke-width="0.7"/>
        <text x="186" y="10.5" font-size="5.0" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">SHABBAT!</text>
      </g>
      <line x1="101" y1="33" x2="209" y2="33" stroke="#A62C2B" stroke-width="0.8"/>
      <text x="155" y="40" font-size="5.0" text-anchor="middle" fill="#A62C2B" font-weight="700" font-family="DM Sans, sans-serif">3 or fewer left: Friday Crunch (2 Events/turn)</text>

      <text x="2" y="51" font-size="6.2" font-weight="700" fill="#1C1B19" font-family="DM Sans, sans-serif">THE 3×3 HOUSE (9 Rooms, 1 in. gaps)</text>
      <g transform="translate(8, 56)">
        <rect x="0" y="0" width="38" height="32" rx="1.5" fill="#FFFFFF" stroke="#C45A1A" stroke-width="1"/>
        <text x="19" y="12" font-size="5.3" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Clear</text>
        <rect x="5" y="17" width="28" height="10" rx="1.5" fill="#28578A"/>
        <text x="19" y="24" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">ABBA</text>

        <rect x="46" y="5" width="46" height="22" rx="1.5" fill="#F6EFE2" stroke="#C45A1A" stroke-width="1" stroke-dasharray="2.5,1.5"/>
        <text x="69" y="15" font-size="5.2" font-weight="700" text-anchor="middle" fill="#C45A1A" font-family="DM Sans, sans-serif">CLUTTERED</text>
        <text x="69" y="22" font-size="4.6" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">(sideways)</text>

        <rect x="100" y="0" width="38" height="32" rx="1.5" fill="#FFFFFF" stroke="#1E7278" stroke-width="1"/>
        <text x="119" y="12" font-size="5.3" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Clear</text>
        <rect x="105" y="17" width="28" height="10" rx="1.5" fill="#1E7278"/>
        <text x="119" y="24" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">NAEL</text>

        <rect x="0" y="38" width="38" height="32" rx="1.5" fill="#FFFFFF" stroke="#28578A" stroke-width="1"/>
        <text x="19" y="56" font-size="5.3" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Clear</text>

        <rect x="50" y="38" width="38" height="32" rx="1.5" fill="#FFFFFF" stroke="#6A3D82" stroke-width="1"/>
        <text x="69" y="53" font-size="5.3" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Center</text>
        <text x="69" y="61" font-size="4.5" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">(Clear*)</text>

        <rect x="100" y="38" width="38" height="32" rx="1.5" fill="#FFFFFF" stroke="#C45A1A" stroke-width="1"/>
        <text x="119" y="56" font-size="5.3" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Clear</text>

        <rect x="0" y="76" width="38" height="32" rx="1.5" fill="#FFFFFF" stroke="#6A3D82" stroke-width="1"/>
        <text x="19" y="88" font-size="5.3" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Clear</text>
        <rect x="3" y="93" width="32" height="10" rx="1.5" fill="#6A3D82"/>
        <text x="19" y="100" font-size="5.0" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">MEKIMI</text>

        <rect x="46" y="81" width="46" height="22" rx="1.5" fill="#F6EFE2" stroke="#1E7278" stroke-width="1" stroke-dasharray="2.5,1.5"/>
        <text x="69" y="91" font-size="5.2" font-weight="700" text-anchor="middle" fill="#1E7278" font-family="DM Sans, sans-serif">CLUTTERED</text>
        <text x="69" y="98" font-size="4.6" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">(sideways)</text>

        <rect x="100" y="76" width="38" height="32" rx="1.5" fill="#FFFFFF" stroke="#28578A" stroke-width="1"/>
        <text x="119" y="88" font-size="5.3" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Clear</text>
        <rect x="103" y="93" width="32" height="10" rx="1.5" fill="#9E2A5C"/>
        <text x="119" y="100" font-size="5.0" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">MOMMY</text>
      </g>

      <g transform="translate(154, 56)">
        <rect x="0" y="0" width="52" height="28" rx="1.5" fill="#EFECE4" stroke="#5C5853" stroke-width="0.7"/>
        <text x="26" y="12" font-size="5.3" font-weight="700" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Event Deck</text>
        <text x="26" y="20" font-size="4.7" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">(22 face-down)</text>

        <rect x="0" y="34" width="52" height="24" rx="1.5" fill="#FBFAF7" stroke="#5C5853" stroke-width="0.7" stroke-dasharray="2,1.5"/>
        <text x="26" y="48" font-size="5.0" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Event Discard</text>

        <rect x="0" y="64" width="52" height="44" rx="1.5" fill="#FFFFFF" stroke="#28578A" stroke-width="0.8"/>
        <text x="26" y="76" font-size="5.3" font-weight="700" text-anchor="middle" fill="#28578A" font-family="DM Sans, sans-serif">Family</text>
        <text x="26" y="84" font-size="5.3" font-weight="700" text-anchor="middle" fill="#28578A" font-family="DM Sans, sans-serif">Toolbox</text>
        <text x="26" y="96" font-size="4.7" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">(2 face-up</text>
        <text x="26" y="103" font-size="4.7" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Tools start)</text>
      </g>

      <text x="2" y="179" font-size="6.2" font-weight="700" fill="#1C1B19" font-family="DM Sans, sans-serif">MISSION ROW (4 face-up) + DECK + DONE PILE</text>
      <g transform="translate(2, 184)">
        <rect x="0" y="0" width="32" height="26" rx="1.5" fill="#FFFFFF" stroke="#1C1B19" stroke-width="0.7"/>
        <text x="16" y="15" font-size="5.0" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Mission 1</text>
        <rect x="35" y="0" width="32" height="26" rx="1.5" fill="#FFFFFF" stroke="#1C1B19" stroke-width="0.7"/>
        <text x="51" y="15" font-size="5.0" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Mission 2</text>
        <rect x="70" y="0" width="32" height="26" rx="1.5" fill="#FFFFFF" stroke="#1C1B19" stroke-width="0.7"/>
        <text x="86" y="15" font-size="5.0" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Mission 3</text>
        <rect x="105" y="0" width="32" height="26" rx="1.5" fill="#FFFFFF" stroke="#1C1B19" stroke-width="0.7"/>
        <text x="121" y="15" font-size="5.0" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Mission 4</text>
        <rect x="141" y="0" width="31" height="26" rx="1.5" fill="#EFECE4" stroke="#5C5853" stroke-width="0.7"/>
        <text x="156.5" y="12" font-size="4.8" font-weight="700" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Deck</text>
        <text x="156.5" y="19" font-size="4.5" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">(11)</text>
        <rect x="175" y="0" width="31" height="26" rx="1.5" fill="#FBFAF7" stroke="#5C5853" stroke-width="0.7" stroke-dasharray="2,1.5"/>
        <text x="190.5" y="15" font-size="4.8" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Done</text>
      </g>
      <text x="2" y="222" font-size="5.2" fill="#5C5853" font-family="DM Sans, sans-serif">*Beginner: only Center is Cluttered; 7 Clock cards; 10 Missions; box Time Flies.</text>
      <text x="2" y="232" font-size="5.2" fill="#5C5853" font-family="DM Sans, sans-serif">Keep each Helper Power Card face-up in front of its player to hold carried Errands.</text>
    </svg>
  </div>
  <div class="footer"><span>Preparing for Shabbat</span><span>5</span></div>
</section>

<!-- PAGE 6: YOUR TURN -->
<section class="page">
  <div class="page-body">
    <h1>Your turn</h1>
    <p>Every turn has two steps. Complete Step 1, then Step 2.</p>
    <h2>Step 1: Take up to 2 Actions</h2>
    <p>Spend up to 2 Actions in any order (move, tidy, do a Mission, or use a Tool). You may repeat the same action twice or stop early. Free bonuses (Free Handoff and Mommy's Errand Express) may happen before, between, or after your 2 Actions. Details are on page 7.</p>
    <h2>Step 2: Flip Event cards</h2>
    <p>Count how many Shabbat Clock cards remain face-down at the start of Step 2. A Clock card with a <em>Cousin Aviel</em> shield on top still counts as face-down until it is flipped.</p>
    <div class="rule-box">
      <p><strong>Friday Crunch:</strong> When 4 or more Clock cards remain face-down, flip <strong>1</strong> Event card at the end of every player's turn. When <strong>3 or fewer</strong> Clock cards remain face-down, flip <strong>2</strong> Event cards at the end of every player's turn instead of 1 (resolve the first completely before flipping the second).</p>
    </div>
    <h2>Room states at a glance</h2>
    <ul>
      <li><strong>Clear (upright):</strong> Everything works normally.</li>
      <li><strong>Cluttered (sideways):</strong> Needs tidying (1 Helper) before most Missions. Nael and Mommy have exceptions (page 9).</li>
      <li><strong>Blocked (red back):</strong> No Missions here. Needs 2+ Helpers (or Abba alone) to flip straight back to Clear.</li>
    </ul>
  </div>
  <div class="footer"><span>Preparing for Shabbat</span><span>6</span></div>
</section>

<!-- PAGE 7: THE FOUR ACTIONS -->
<section class="page tight">
  <div class="page-body">
    <h1>The four actions</h1>
    <h2>1. Move (1 Action)</h2>
    <p>Walk 1 room up, down, left, or right (no diagonals). You may enter and leave Clear, Cluttered, and Blocked rooms.</p>
    <h2>2. Tidy Room (1 Action)</h2>
    <p>Turn a sideways Cluttered room upright to Clear (1 Helper), or flip a red Blocked room straight back to Clear (2+ Helpers in that room, or Abba alone).</p>
    <h2>3. Do a Mission (1 Action)</h2>
    <ul>
      <li><strong>Team Chore:</strong> With 2+ Helpers in a Clear room matching the Zone (or Cluttered with Nael and a teammate), move the card to the Done Pile.</li>
      <li><strong>Errand:</strong> Pick Up in a Clear room matching the Start Zone and place on your Helper card (no carry limit); Deliver in a Clear room matching the End Zone to move 1 carried Errand to the Done Pile. Both require a Clear room, except on Mommy's turn (Cluttered works too).</li>
      <li><strong>Free Handoff (0 Actions):</strong> Anytime during Step 1, give or take any carried Errands with a teammate in your same room.</li>
      <li><strong>Instant Refill:</strong> Whenever a Mission leaves the Row, flip the top Mission Deck card so 4 stay face-up while cards remain.</li>
    </ul>
    <h2>4. Use a Household Tool (1 Action, any room)</h2>
    <ul>
      <li><strong>Ice Coffee Boost (reusable):</strong> Turn 1 or 2 Cluttered rooms anywhere upright to Clear (not Blocked). Discard.</li>
      <li><strong>Strategic Snack Summons (reusable):</strong> Pull any 1 teammate from anywhere into your room (carried Errands travel with them). Discard.</li>
      <li><strong>Cousin Aviel Drops By! (one-time):</strong> Place on the leftmost unshielded face-down Clock card. When it would flip, box Aviel instead.</li>
    </ul>
  </div>
  <div class="footer"><span>Preparing for Shabbat</span><span>7</span></div>
</section>

<!-- PAGE 8: EVENTS & END OF ROUND -->
<section class="page tight">
  <div class="page-body">
    <h1>Events and end of round</h1>
    <p>Flip Event card(s) at the end of every player's turn (1 normally, or 2 during Friday Crunch). If the Event Deck is empty when you draw, shuffle the Event Discard Pile face-down first.</p>
    <ul>
      <li><strong>Household Tool:</strong> Place face-up in the Family Toolbox (no cap).</li>
      <li><strong>Single-Zone Slow-Down:</strong> Scan matching Zone rooms left to right, top to bottom (skip Blocked). Flip the 1st Cluttered room to Red Blocked; else turn the 1st Clear room sideways to Cluttered. If all are Blocked, nothing happens. Discard.</li>
      <li><strong>Double Trouble:</strong> Resolve a Slow-Down for the left Zone first, then the right Zone. Discard.</li>
      <li><strong>Time Flies:</strong> Do 1 Clock Flip right away (<em>Shabbat Begins!</em> loses unless shielded), resolve 1 Kitchen Slow-Down, and return <em>Time Flies</em> to the box.</li>
    </ul>
    <p>Slow-Downs always flip a Cluttered room to Blocked before touching a Clear room. Tidying early keeps rooms open, and Abba protects whichever Cluttered room he stands in.</p>
    <h2>End of round</h2>
    <p>Only after Mekimi's turn, do 1 Clock Flip (or box a <em>Cousin Aviel</em> shield on that leftmost face-down Clock). If <em>Shabbat Begins!</em> flips, you lose. Otherwise start the next round with Abba.</p>
    <h2>Key edge cases</h2>
    <ul>
      <li><strong>Time Flies and Crunch:</strong> Draw count locks at the start of Step 2. If <em>Time Flies</em> drops the Clock from 4 to 3 on a 1-card turn, do not draw a 2nd Event that turn; 2-card Crunch starts on the next player's turn.</li>
      <li><strong>Crunch reshuffle:</strong> If the deck runs out after the 1st Crunch flip, reshuffle Discard before the 2nd flip.</li>
      <li><strong>Multiple shields:</strong> Guard consecutive face-down Clocks with multiple <em>Cousin Aviel</em> cards.</li>
    </ul>
  </div>
  <div class="footer"><span>Preparing for Shabbat</span><span>8</span></div>
</section>

<!-- PAGE 9: MEET THE COOPER HELPERS -->
<section class="page">
  <div class="page-body">
    <h1>Meet the Cooper helpers</h1>
    <p>Helper powers apply on top of the four standard actions.</p>
    <table>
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
    <p class="muted" style="margin-top:2pt;">Tip: Leaving a key delivery room Cluttered with Abba standing inside keeps Slow-Downs from flipping it Blocked while Mommy and Nael can still work there.</p>
  </div>
  <div class="footer"><span>Preparing for Shabbat</span><span>9</span></div>
</section>

<!-- PAGE 10: ROOM STATES & DIFFICULTY MODES -->
<section class="page">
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
          <th>Handoff / Tool</th>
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
    <table>
      <thead>
        <tr>
          <th>Mode</th>
          <th>Missions</th>
          <th>Clock</th>
          <th>Clutter</th>
          <th>Time Flies</th>
          <th>Bot / AI*</th>
        </tr>
      </thead>
      <tbody>
        <tr>
          <td><strong>Beginner</strong></td>
          <td>10</td>
          <td>7</td>
          <td>1 (Ctr)</td>
          <td>Boxed</td>
          <td>100% AI</td>
        </tr>
        <tr>
          <td><strong>Standard</strong></td>
          <td>15</td>
          <td>6</td>
          <td>2 (T/B)</td>
          <td>In</td>
          <td>70% / 75%</td>
        </tr>
        <tr>
          <td><strong>Hard</strong></td>
          <td>17</td>
          <td>6</td>
          <td>2 (T/B)</td>
          <td>In</td>
          <td>40% / 53%</td>
        </tr>
      </tbody>
    </table>
    <p style="font-size:5.75pt; line-height:1.25; margin-bottom:2.5pt;">Want one notch gentler? Subtract 1 Mission (14 for gentler Standard with younger kids, 16 for gentler Hard). Seasoned teams can also use all 18 printed Missions.</p>
    <p class="muted" style="font-size:5.4pt; line-height:1.22;">*Honesty note: All win rates come from C++ neural-network simulator benchmarks (Experienced Bot 300 seeds / Strongest AI 100 seeds) and Hydrogen LLM playtests (9/10 Standard, 7/10 Hard), not measured human playtests. Shift by 1 Mission after 3 to 5 games at your table.</p>
  </div>
  <div class="footer"><span>Preparing for Shabbat</span><span>10</span></div>
</section>

<!-- PAGE 11: ONE-ROUND EXAMPLE -->
<section class="page tight">
  <div class="page-body">
    <h1>One-round example</h1>
    <p class="muted">Standard mode, 4 face-down Clocks remaining (1 Event card at the end of every player's turn).</p>
    <p><strong>1. Abba:</strong> Moves right into Red Blocked <em>The Salon</em> (Action 1) and uses Solo Cleanup to flip it Clear alone (Action 2). Event: a Kitchen Slow-Down flips Cluttered <em>The Fridge</em> (where Mommy stands) to Blocked.</p>
    <p><strong>2. Nael:</strong> Plays <em>Strategic Snack Summons</em> to pull Abba into Cluttered <em>The Dining Table</em> (Action 1), then uses Learning Tower Power to finish <em>Set the Shabbat Table</em> (Action 2) and refills the Mission Row to 4. Event: draws <em>Cousin Aviel Drops By!</em> into the Family Toolbox.</p>
    <p><strong>3. Mommy:</strong> Walks out of Blocked <em>The Fridge</em> into Clear <em>Chairs</em> (Action 1), delivers <em>Challah: Mixer to Oven</em> for free using Errand Express, and places <em>Cousin Aviel</em> onto the leftmost face-down Clock card (Action 2). Event: a Downstairs Slow-Down turns Clear <em>The Salon</em> sideways to Cluttered.</p>
    <p><strong>4. Mekimi:</strong> Uses Turbo Crawl to jump straight into Clear <em>The Giant Island</em> (Action 1) and picks up <em>Half Baked Harvest Showstopper</em> (Action 2), refilling the Mission Row. Event: a Table Slow-Down targets Cluttered <em>The Dining Table</em>, and Abba's Clutter Guard cancels the hit.</p>
    <p><strong>End of round:</strong> <em>Cousin Aviel</em> blocks the Clock Flip and returns to the box. The next round begins with Abba.</p>
  </div>
  <div class="footer"><span>Preparing for Shabbat</span><span>11</span></div>
</section>

<!-- PAGE 12: BONUS GAME: THE FRIDAY BALAGAN GREMLIN -->
<section class="page tight">
  <div class="page-body">
    <h1>Bonus: The Friday Balagan Gremlin</h1>
    <p class="muted">1-versus-3 mode. One player causes Friday balagan; 1 to 3 players team up as the other three Helpers (Team Shabbat).</p>
    <h2>Setup changes</h2>
    <ol class="steps" style="margin-bottom:1.5pt;">
      <li style="margin-bottom:1pt;"><strong>Pick the Gremlin randomly:</strong> Shuffle the 4 Helper Power Cards face-down and draw 1 at random. Set that Helper's 3D figure in the Center room; during play it simply marks whichever room the Gremlin just hit (never blocks teammates). The other 3 Helpers are Team Shabbat in their printed corners. The Gremlin grants no Team superpower.</li>
      <li style="margin-bottom:1pt;"><strong>Build the 3×3 house:</strong> Same 9-room shuffle with all four Zones present, and 2 starting Cluttered rooms (Top-Center and Bottom-Center).</li>
      <li style="margin-bottom:1pt;"><strong>Separate Tools and Slow-Downs (no Event Deck):</strong>
        <ul style="margin-top:1pt; margin-bottom:1pt;">
          <li><strong>Tools (10 cards):</strong> Shuffle face-down. Place 2 face-up in the Family Toolbox and stack 8 face-down as the <strong>Tool Deck</strong>. Leave space for a Tool Discard Pile.</li>
          <li><strong>Slow-Downs (18 cards):</strong> Shuffle all 18 Slow-Downs (including Double Trouble and <em>Time Flies</em>) into a <strong>Gremlin Deck</strong>. The Gremlin draws <strong>3 cards</strong> into a private hand hidden from Team Shabbat. Leave space for a Gremlin Discard Pile.</li>
        </ul>
      </li>
      <li style="margin-bottom:1pt;"><strong>Missions and Clock:</strong> Deal <strong>10 Missions</strong> (4 face-up, 6 face-down, 8 boxed). Build a <strong>6-card Clock</strong> (5 Friday Afternoon + Shabbat Begins!; 4 boxed).</li>
    </ol>
    <div class="rule-box" style="margin:2pt 0 0 0; padding:2.2pt 0;">
      <p style="font-size:4.9pt; line-height:1.15;"><strong>Important note (printed card text):</strong> Because the cards were printed for 4-Helper Co-op, pages 12–13 override four Co-op card lines in Gremlin mode: ignore printed auto-scan on Slow-Downs (except Double Trouble's 2nd Zone), put spent reusable Tools in <strong>Tool Discard</strong> (not Event Discard), skip the Gremlin's Helper power, and ignore "Mekimi/Abba" on Clock cards.</p>
    </div>
  </div>
  <div class="footer"><span>Preparing for Shabbat</span><span>12</span></div>
</section>

<!-- PAGE 13: GREMLIN RULES & SKILL DIAL -->
<section class="page tight">
  <div class="page-body">
    <h1>Gremlin rules and skill dial</h1>
    <h2>1. Team Shabbat turns</h2>
    <p>All 3 Team Helpers take normal turns clockwise (skip the Gremlin; do not flip Event cards). Completing a <strong>Team Chore</strong> flips 1 Tool Deck card face-up into the Toolbox (max 3; reshuffle Tool Discard if empty; Errands do not refill). <em>Snack Summons</em> pulls Team Helpers only. <em>Cousin Aviel</em> keeps its printed one-time shield rule.</p>
    <h2>2. Gremlin turn (3 Slow-Down cards in a row)</h2>
    <p>Play 3 cards in a row, drawing 1 replacement after each play to keep 3 cards (reshuffle Discard if empty). Move the Gremlin figure to any non-Blocked room in a matching Zone to mark the hit (if all are Blocked, nothing happens):</p>
    <ul>
      <li><strong>Single-Zone:</strong> Hit your chosen non-Blocked room (Clear to Cluttered, Cluttered to Blocked; Abba's Clutter Guard cancels). Discard.</li>
      <li><strong>Double Trouble:</strong> Hit a non-Blocked room in either Zone, then auto-scan the other Zone L-to-R, T-to-B (Cluttered first, else Clear). Abba cancels only his own room's hit. Discard.</li>
      <li><strong>Time Flies:</strong> Do 1 Clock Flip right away (Aviel shields), hit any non-Blocked Kitchen room, then box <em>Time Flies</em>.</li>
    </ul>
    <h2>3. End of round and winning</h2>
    <p>After the 3rd card, do 1 Clock Flip. <strong>Team wins</strong> on the last Mission. <strong>Gremlin wins immediately</strong> if <em>Shabbat Begins!</em> flips or <strong>5 rooms are Red Blocked</strong> (Total Balagan).</p>
    <table style="margin:1pt 0 1.5pt 0;">
      <thead>
        <tr><th>Matchup</th><th>Missions</th><th>Clock</th></tr>
      </thead>
      <tbody>
        <tr><td>Adult Gremlin vs. Kids</td><td>8</td><td>6</td></tr>
        <tr><td><strong>Evenly Matched (Default)</strong></td><td><strong>10</strong></td><td><strong>6</strong></td></tr>
        <tr><td>Kid Gremlin vs. Adults</td><td>11</td><td>6</td></tr>
      </tbody>
    </table>
    <p class="muted" style="font-size:4.95pt; line-height:1.15;">Starting counts estimated from computer simulations, not human playtests. Drop to 9 Missions if Gremlin wins early, or 6–7 for an adult Gremlin vs. younger kids.</p>
  </div>
  <div class="footer"><span>Preparing for Shabbat</span><span>13</span></div>
</section>

<!-- PAGE 14: KID'S FIRST-GAME GUIDE -->
<section class="page kid-page">
  <div class="page-body">
    <h1>Kid's first-game guide (ages 6+)</h1>
    <p><strong>Goal:</strong> Finish all the Missions together before <em>Shabbat Begins!</em> flips over.</p>
    <h2>On your turn, do 2 things</h2>
    <ul>
      <li><strong>Walk</strong> 1 room up, down, left, or right. (Mekimi jumps anywhere.)</li>
      <li><strong>Tidy</strong> a sideways room alone, or flip a red room back with a friend. (Abba fixes red rooms alone.)</li>
      <li><strong>Finish a Team Chore</strong> with a friend in a Clear room of that color.</li>
      <li><strong>Carry an Errand</strong> from its Start color to its End color. Pass Errands to a friend in your room anytime for free.</li>
      <li><strong>Play a Tool</strong> from the Toolbox from any room.</li>
    </ul>
    <h2>Then flip Event cards</h2>
    <p>Flip <strong>1 Event card</strong> at the end of every player's turn. When 3 or fewer Clock cards are still face-down, flip <strong>2 Event cards</strong> at the end of every player's turn.</p>
    <p>After Mekimi's turn, flip 1 Clock card closer to sunset, then start again with Abba.</p>
  </div>
  <div class="footer"><span>Preparing for Shabbat</span><span>14</span></div>
</section>

<!-- PAGE 15: COMPLETE 72-CARD INVENTORY -->
<section class="page">
  <div class="page-body">
    <h1 style="font-size:8.6pt; margin-bottom:2pt; padding-bottom:1.5pt;">Complete 72-card inventory</h1>
    <table class="inv-table" style="margin:0;">
      <thead>
        <tr><th style="width:15%">#</th><th style="width:55%">Card Title</th><th style="width:23%">Zone / Type</th><th style="width:7%">Qty</th></tr>
      </thead>
      <tbody>
        <tr><td>01–04</td><td>Abba, Mommy, Nael, Mekimi</td><td>Helpers</td><td>4</td></tr>
        <tr><td>05–07</td><td>Giant Island, Mixer Counter, The Fridge</td><td>Kitchen Rooms</td><td>3</td></tr>
        <tr><td>08–10</td><td>The Mamad, The Salon, Sink &amp; Dishwasher</td><td>Down. Rooms</td><td>3</td></tr>
        <tr><td>11–13</td><td>Dining Table, Candles Cabinet, Chairs</td><td>Table Rooms</td><td>3</td></tr>
        <tr><td>14–16</td><td>The Bathtub, The Shower, The Bedrooms</td><td>Upst. Rooms</td><td>3</td></tr>
        <tr><td>18,27,31</td><td>Fill Kumkum, Learning Tower, Clear Island</td><td>Kitchen Chores</td><td>3</td></tr>
        <tr><td>28,32</td><td>Mamad Toy Avalanche, Great Salon Reset</td><td>Down. Chores</td><td>2</td></tr>
        <tr><td>20,29,33</td><td>High Chair Stack, Set Table, Candles Ready</td><td>Table Chores</td><td>3</td></tr>
        <tr><td>21,30</td><td>Shabbat Outfits, Bath Time Splash Squad</td><td>Upst. Chores</td><td>2</td></tr>
        <tr><td>17,22</td><td>Challah: Mixer to Oven; HBH Showstopper</td><td>Kit. to Table</td><td>2</td></tr>
        <tr><td>23,25</td><td>Shabbat Flowers; Herd Kids for Baths</td><td>Down. to Tab/Up</td><td>2</td></tr>
        <tr><td>19,24</td><td>Dishwasher Round #3; Mystery Table Pile</td><td>Tab. to Down/Kit</td><td>2</td></tr>
        <tr><td>26,34</td><td>Dressed Kids—Keep 'Em Clean!; Shabbat Clothes!</td><td>Up. to Down/Tab</td><td>2</td></tr>
        <tr><td>35–38</td><td>Ice Coffee Boost</td><td>Reusable Tool</td><td>4</td></tr>
        <tr><td>39–41</td><td>Strategic Snack Summons</td><td>Reusable Tool</td><td>3</td></tr>
        <tr><td>42–44</td><td>Cousin Aviel Drops By!</td><td>One-Time Shield</td><td>3</td></tr>
        <tr><td>45–47</td><td>Missing Ingredient, Sticky Counter, Fridge Tetris</td><td>Kit. Slow-Down</td><td>3</td></tr>
        <tr><td>48–51</td><td>Toy Dump, Mekimi Found, Sink Stack, Dishwasher</td><td>Down. Slow-Down</td><td>4</td></tr>
        <tr><td>52–55</td><td>Table Magnet, Kiddush Cup, Candles, Tablecloth</td><td>Tab. Slow-Down</td><td>4</td></tr>
        <tr><td>56–59</td><td>Diaper Detour, Escape Artist, Shirt, Book Pile</td><td>Upst. Slow-Down</td><td>4</td></tr>
        <tr><td>60–61</td><td>Challah Flour Trail!; Table-to-Upstairs Whirlwind!</td><td>Double Trouble</td><td>2</td></tr>
        <tr><td>62</td><td>"Wait—Shabbat Is at WHAT Time?!"</td><td>Time Flies (box)</td><td>1</td></tr>
        <tr><td>63–72</td><td>Friday Afternoon (9), Shabbat Begins! (1)</td><td>Shabbat Clock</td><td>10</td></tr>
      </tbody>
    </table>
    <p style="font-size:5.2pt; margin-top:2pt; color:#1C1B19;"><strong>Verified total:</strong> 4 + 12 + 10 + 8 + 10 + 18 + 10 = <strong>72 cards</strong> (+ 4 3D Helpers).</p>
  </div>
  <div class="footer"><span>Preparing for Shabbat</span><span>15</span></div>
</section>

<!-- PAGE 16: BACK COVER TABLETOP QUICK REFERENCE -->
<section class="page">
  <div class="page-body">
    <h1 style="font-size:9.0pt;">Tabletop quick reference</h1>
    <p style="font-size:5.65pt; margin-bottom:2pt;"><strong>Turn order:</strong> Abba, Nael, Mommy, Mekimi, then Clock Flip.<br>
    <strong>Each turn:</strong> 2 Actions (+ Free Handoff), then flip Event card(s) at the end of every player's turn.</p>
    <div class="ref-grid">
      <div class="ref-block">
        <h2>4 Actions</h2>
        <ul>
          <li><strong>Move:</strong> 1 room straight</li>
          <li><strong>Tidy:</strong> Cluttered (1) / Blocked (2+ or Abba)</li>
          <li><strong>Mission:</strong> Team Chore (2+) or Errand</li>
          <li><strong>Tool:</strong> Play from Toolbox</li>
        </ul>
      </div>
      <div class="ref-block">
        <h2>Events &amp; Crunch</h2>
        <ul>
          <li><strong>4+ Clocks left:</strong> 1 Event</li>
          <li><strong>3 or fewer left:</strong> 2 Events</li>
          <li><strong>Scan L-to-R, T-to-B:</strong> 1st Cluttered to Blocked, else 1st Clear to Cluttered</li>
        </ul>
      </div>
    </div>
    <h2 style="font-size:6.6pt; margin-top:1.5pt;">Room states</h2>
    <p style="font-size:5.4pt; line-height:1.22; margin-bottom:2pt;"><strong>Clear:</strong> Everything works. <strong>Cluttered:</strong> Walk, Tidy (1), Handoff, Tools (Team with Nael; Errands on Mommy's turn). <strong>Blocked:</strong> Walk, Handoff, Tools; unblock with 2+ Helpers or Abba.</p>
    <h2 style="font-size:6.6pt; margin-top:1.5pt;">Four Cooper helpers</h2>
    <ul style="padding-left:8pt; margin-bottom:2pt;">
      <li style="font-size:5.35pt; line-height:1.19; margin-bottom:1pt;"><strong>Abba:</strong> Unblocks Red alone; Clutter Guard cancels flips on his Cluttered room.</li>
      <li style="font-size:5.35pt; line-height:1.19; margin-bottom:1pt;"><strong>Nael:</strong> With a teammate in a Cluttered room, either finishes Team Chores.</li>
      <li style="font-size:5.35pt; line-height:1.19; margin-bottom:1pt;"><strong>Mommy:</strong> 1 free Pick Up or Deliver per turn; works in Cluttered rooms.</li>
      <li style="font-size:5.35pt; line-height:1.19; margin-bottom:1pt;"><strong>Mekimi:</strong> Jumps straight into any room on any Move action.</li>
    </ul>
    <div class="rule-box" style="margin:1.5pt 0; padding:2.5pt 0;">
      <p style="font-size:5.3pt; line-height:1.2;"><strong>Cooperative modes:</strong> Beginner 10 Missions / 7 Clocks (box Time Flies). Standard 15 / 6. Hard 17 / 6.<br>
      <strong>Gremlin 1v3:</strong> Random Gremlin; 3 Team turns (no Events; Team Chores refill Tools up to 3); Gremlin plays 3 Slow-Downs in a row (draw 1 after each to keep 3); Clock Flip after 3rd card. 5 Blocked = instant Gremlin win. Default 10 Missions / 6 Clocks (dial 8 or 11).</p>
    </div>
  </div>
  <div class="footer"><span>Preparing for Shabbat: Cooper Family Edition</span><span>16</span></div>
</section>

</body>
</html>
"""


def compile_pdf(html_path: str, out_pdf: str) -> None:
    user_data_dir = tempfile.mkdtemp(prefix="booklet_chromium_")
    xdg_config = os.path.join(user_data_dir, ".config")
    xdg_cache = os.path.join(user_data_dir, ".cache")
    os.makedirs(os.path.join(xdg_config, "chromium", "Crash Reports"), exist_ok=True)
    os.makedirs(xdg_cache, exist_ok=True)
    env = {
        **os.environ,
        "HOME": user_data_dir,
        "XDG_CONFIG_HOME": xdg_config,
        "XDG_CACHE_HOME": xdg_cache,
        "CHROME_CONFIG_HOME": xdg_config,
    }
    opts = chrome_options.Options()
    opts.add_argument("--headless=new")
    opts.add_argument("--no-sandbox")
    opts.add_argument("--disable-dev-shm-usage")
    opts.add_argument("--disable-gpu")
    opts.add_argument("--disable-software-rasterizer")
    opts.add_argument("--disable-extensions")
    opts.add_argument("--no-first-run")
    opts.add_argument("--disable-crash-reporter")
    opts.add_argument(f"--user-data-dir={user_data_dir}")
    opts.add_argument(f"--crash-dumps-dir={user_data_dir}")

    driver = None
    try:
        driver = webdriver.Chrome(
            options=opts,
            service=chrome_service.Service(env=env),
        )
        driver.get(f"file://{os.path.abspath(html_path)}")
        driver.execute_async_script(
            "const done = arguments[0]; document.fonts.ready.then(() => done(true));"
        )
        loaded_fonts = driver.execute_script(
            "return [...document.fonts].filter(f => f.status === 'loaded').map(f => `${f.family}:${f.weight}:${f.style}`);"
        )
        print("Loaded fonts:", sorted(set(loaded_fonts)))
        time.sleep(1.0)
        overflows = driver.execute_script(
            """
            const issues = [];
            const pages = document.querySelectorAll('.page');
            pages.forEach((p, idx) => {
              const body = p.querySelector('.page-body');
              if (body && body.scrollHeight > body.clientHeight + 1) {
                issues.push({page: idx + 1, scrollH: body.scrollHeight, clientH: body.clientHeight, diff: body.scrollHeight - body.clientHeight});
              }
            });
            return issues;
            """
        )
        if overflows:
            print("OVERFLOW DETECTED:", overflows)
            raise RuntimeError(f"Page overflow detected: {overflows}")
        print("DOM overflow check: 0 overflows across all 16 pages!")

        result = driver.execute_cdp_cmd(
            "Page.printToPDF",
            {
                "landscape": False,
                "displayHeaderFooter": False,
                "printBackground": True,
                "preferCSSPageSize": True,
                "marginTop": 0,
                "marginBottom": 0,
                "marginLeft": 0,
                "marginRight": 0,
            },
        )
        pdf_bytes = base64.b64decode(result["data"])
        with open(out_pdf, "wb") as f:
            f.write(pdf_bytes)
    finally:
        if driver is not None:
            try:
                driver.quit()
            except Exception:
                pass
        shutil.rmtree(user_data_dir, ignore_errors=True)


def make_contact_sheet(paths: list[str], out_path: str, cols: int = 4) -> None:
    tile_w = 420
    gutter = 12
    tiles = []
    max_h = 1
    for p in paths:
        im = Image.open(p).convert("RGB")
        w, h = im.size
        th = int(round(h * (tile_w / w)))
        tiles.append(im.resize((tile_w, th), Image.Resampling.LANCZOS))
        max_h = max(max_h, th)
    rows = (len(tiles) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * (tile_w + gutter) + gutter, rows * (max_h + gutter) + gutter), (72, 72, 72))
    for i, t in enumerate(tiles):
        r, c = divmod(i, cols)
        sheet.paste(t, (gutter + c * (tile_w + gutter), gutter + r * (max_h + gutter)))
    sheet.save(out_path)


def main() -> None:
    os.makedirs(INTERMEDIATE_DIR, exist_ok=True)
    os.makedirs(OUTPUT_DIR, exist_ok=True)

    if not os.path.exists(V1_BACKUP_DIR):
        os.makedirs(V1_BACKUP_DIR, exist_ok=True)
        for i in range(2, 17):
            src = os.path.join(BOOKLET_DIR, f"small_booklet_page_{i:02d}.png")
            if os.path.exists(src):
                shutil.copy2(src, os.path.join(V1_BACKUP_DIR, f"small_booklet_page_{i:02d}.png"))

    html_path = os.path.join(INTERMEDIATE_DIR, "rulebook_16pp_v2.html")
    with open(html_path, "w", encoding="utf-8") as f:
        f.write(build_html(encode_cover_data_uri()))

    compile_pdf(html_path, OUT_PDF)
    shutil.copy2(OUT_PDF, os.path.join(OUTPUT_DIR, "Preparing_for_Shabbat_Rulebook_16pp_v2.pdf"))

    pdf = pdfium.PdfDocument(OUT_PDF)
    n_pages = len(pdf)
    w_pt, h_pt = pdf[0].get_size()
    print(f"Compiled PDF: {OUT_PDF} ({os.path.getsize(OUT_PDF)} bytes), pages={n_pages}, size={w_pt:.2f}x{h_pt:.2f} pt ({w_pt/72:.3f}x{h_pt/72:.3f} in)")
    assert n_pages == 16, f"Expected 16 pages, got {n_pages}"

    scale = 300.0 / 72.0
    all_pngs = [COVER_PNG]
    for i in range(2, 17):
        page = pdf[i - 1]
        pil_img = page.render(scale=scale).to_pil().convert("RGB")
        if pil_img.size != (825, 1125):
            pil_img = pil_img.resize((825, 1125), Image.Resampling.LANCZOS)
        out_png = os.path.join(BOOKLET_DIR, f"small_booklet_page_{i:02d}.png")
        pil_img.save(out_png, "PNG")
        all_pngs.append(out_png)
    pdf.close()

    cs1 = os.path.join(INTERMEDIATE_DIR, "booklet_v2_pages_01_08.png")
    cs2 = os.path.join(INTERMEDIATE_DIR, "booklet_v2_pages_09_16.png")
    make_contact_sheet(all_pngs[:8], cs1, cols=4)
    make_contact_sheet(all_pngs[8:], cs2, cols=4)
    print(f"Contact sheets: {cs1} and {cs2}")


if __name__ == "__main__":
    main()
