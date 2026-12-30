#!/usr/bin/env python3
"""Build the unslopped 12-page Cooperative Rulebook with real-card editorial visuals.

Outputs directly from one canonical HTML/CSS source (unslop-anything.dev editorial style):
  1. Pocket single-page PDF (2.75" x 3.75") + 12 PNGs (825x1125 px RGB @ 300 DPI)
  2. A4 Fold-to-A5 Duplex PDF (297 x 210 mm landscape, 3 sheets / 6 pages, Flip on Short Edge, ZERO cutting)
  3. A4 Cut-and-Fold-to-A6 Duplex PDF (210 x 297 mm portrait, 3 sheets / 6 pages, Flip on Long Edge, 1 cut -> 2x A6)

Also supports --update-manifest and --check for SSOT verification across GitHub, web app, and PDFs.
"""

import argparse
import base64
import hashlib
import io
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

# TGC Poker Card (825x1125 @ 300 DPI) trim box removes 37.5px bleed on each edge -> 750x1050
CARD_TRIM_BOX = (37, 37, 788, 1088)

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

# Crisp inline Zone icons (flat single-color strokes/fills matching the printed cards)
ICON_KITCHEN = (
    '<svg viewBox="0 0 16 16" class="z-ico" aria-hidden="true">'
    '<path fill="currentColor" d="M4.2 10.6V12.5c0 .4.3.7.7.7h6.2c.4 0 .7-.3.7-.7v-1.9H4.2z"/>'
    '<path fill="currentColor" d="M12.3 9.7H3.7c-.7 0-1.3-.5-1.4-1.2-.1-.9.5-1.7 1.4-1.8.2-1.4 1.4-2.5 2.9-2.5.5 0 1 .1 1.4.4.4-.3.9-.4 1.4-.4 1.5 0 2.7 1.1 2.9 2.5.9.1 1.5.9 1.4 1.8-.1.7-.7 1.2-1.4 1.2z"/>'
    '</svg>'
)
ICON_DOWNSTAIRS = (
    '<svg viewBox="0 0 16 16" class="z-ico" aria-hidden="true">'
    '<rect x="2" y="8.6" width="5.4" height="5.4" rx="1" fill="currentColor"/>'
    '<rect x="8.6" y="8.6" width="5.4" height="5.4" rx="1" fill="currentColor"/>'
    '<rect x="5.3" y="2" width="5.4" height="5.4" rx="1" fill="currentColor"/>'
    '</svg>'
)
ICON_TABLE = (
    '<svg viewBox="0 0 16 16" class="z-ico" aria-hidden="true">'
    '<path fill="currentColor" d="M5.4 2.2c.7.9 1 1.6 1 2.2a1 1 0 1 1-2 0c0-.6.3-1.3 1-2.2zm5.2 0c.7.9 1 1.6 1 2.2a1 1 0 1 1-2 0c0-.6.3-1.3 1-2.2z"/>'
    '<rect x="4.3" y="6.1" width="2.2" height="6.2" rx="0.6" fill="currentColor"/>'
    '<rect x="9.5" y="6.1" width="2.2" height="6.2" rx="0.6" fill="currentColor"/>'
    '<rect x="2.5" y="12.6" width="11" height="1.5" rx="0.7" fill="currentColor"/>'
    '</svg>'
)
ICON_UPSTAIRS = (
    '<svg viewBox="0 0 16 16" class="z-ico" aria-hidden="true">'
    '<path fill="currentColor" d="M2 13.5v-2.4h3V8.7h3V6.3h3V4h3v9.5H2z"/>'
    '<path fill="currentColor" d="M4.6 2l.55 1.35L6.6 3.5l-1.1.95.33 1.4-1.23-.76-1.23.76.33-1.4-1.1-.95 1.45-.15z"/>'
    '</svg>'
)

# Master canvas is 2.75in x 3.75in (198pt x 270pt).
# Scale factors: A5 = 2.126x (1pt -> 2.13pt), A6 = 1.503x (1pt -> 1.50pt), 300-DPI PNG = 4.167px/pt.
# Body typography sits at 5.95pt-6.15pt (~25px em on 825x1125 -> ~9.0-9.3pt A6 / ~12.7-13.1pt A5).
# Minimum diagram/caption text >= 5.3pt (~22px em -> >= 8.0pt A6 / >= 11.3pt A5).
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
    letter-spacing: 0.012em;
    text-rendering: geometricPrecision;
    -webkit-print-color-adjust: exact;
    print-color-adjust: exact;
  }
  .page {
    width: 2.75in;
    height: 3.75in;
    padding: 0.14in 0.16in 0.12in 0.16in;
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
    line-height: 1.1;
    letter-spacing: 0;
    text-wrap: balance;
  }
  h1 {
    font-size: 9.0pt;
    font-weight: 700;
    padding-bottom: 1.5pt;
    margin-bottom: 2.2pt;
    border-bottom: 0.75pt solid rgba(92, 88, 83, 0.28);
  }
  h2 {
    font-size: 6.55pt;
    font-weight: 700;
    margin-top: 2.4pt;
    margin-bottom: 1.0pt;
  }
  p {
    font-size: 5.85pt;
    line-height: 1.20;
    margin: 0 0 1.8pt 0;
    color: #1C1B19;
  }
  .muted {
    color: #5C5853;
    font-size: 5.35pt;
    line-height: 1.16;
  }
  .lead {
    color: #5C5853;
    font-size: 5.45pt;
    line-height: 1.16;
    margin-bottom: 2.0pt;
  }
  .rule-box {
    border-top: 0.75pt solid rgba(92, 88, 83, 0.38);
    border-bottom: 0.75pt solid rgba(92, 88, 83, 0.38);
    background: #F4F1EA;
    padding: 2.1pt 3.2pt;
    margin: 2.1pt 0;
  }
  .rule-box p {
    margin: 0 0 1.2pt 0;
    font-size: 5.75pt;
    line-height: 1.18;
  }
  .rule-box p:last-child {
    margin-bottom: 0;
  }
  ul {
    margin: 0 0 1.8pt 0;
    padding-left: 9pt;
  }
  li {
    font-size: 5.75pt;
    line-height: 1.18;
    margin-bottom: 1.05pt;
  }
  table {
    width: 100%;
    border-collapse: collapse;
    margin: 1.4pt 0 2.0pt 0;
  }
  th, td {
    text-align: left;
    vertical-align: top;
    padding: 1.15pt 1.6pt;
    font-size: 5.4pt;
    line-height: 1.14;
    border-bottom: 0.5pt solid rgba(92, 88, 83, 0.22);
  }
  th {
    font-weight: 700;
    color: #1C1B19;
    border-bottom: 0.75pt solid rgba(92, 88, 83, 0.45);
    background: #EFECE4;
  }
  .footer {
    flex: 0 0 auto;
    display: flex;
    justify-content: space-between;
    align-items: center;
    font-size: 5.25pt;
    color: #5C5853;
    border-top: 0.5pt solid rgba(92, 88, 83, 0.24);
    padding-top: 1.3pt;
    margin-top: 1.3pt;
    letter-spacing: 0.01em;
  }

  /* Zone chips & icons */
  .z-tag {
    display: inline-flex;
    align-items: center;
    gap: 1.4pt;
    padding: 0.45pt 2.4pt;
    border-radius: 1.5pt;
    color: #FFFFFF;
    font-weight: 700;
    font-size: 5.3pt;
    line-height: 1.18;
    vertical-align: middle;
  }
  .z-ico {
    width: 5.4pt;
    height: 5.4pt;
    display: inline-block;
    flex: 0 0 auto;
  }
  .z-kitchen { background: #C45A1A; }
  .z-downstairs { background: #1E7278; }
  .z-table { background: #28578A; }
  .z-upstairs { background: #6A3D82; }
  .z-blocked { background: #A62C2B; }
  .z-clear { background: #2E6F4E; }
  .z-clutter { background: #A86416; }

  /* Visual 1 (p.2): 3-Step Turn Loop + Helper Portraits */
  .loop-bar {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 2pt;
    margin: 2.2pt 0 2.5pt 0;
  }
  .loop-step {
    flex: 1 1 0;
    border: 0.65pt solid rgba(92, 88, 83, 0.35);
    border-radius: 2pt;
    background: #FFFFFF;
    padding: 1.8pt 1.8pt;
    text-align: center;
  }
  .loop-num {
    font-size: 5.25pt;
    font-weight: 700;
    color: #28578A;
    display: block;
    line-height: 1.08;
  }
  .loop-txt {
    font-size: 5.45pt;
    font-weight: 700;
    color: #1C1B19;
    display: block;
    line-height: 1.12;
    margin-top: 0.4pt;
  }
  .loop-arr {
    font-size: 6.2pt;
    font-weight: 700;
    color: #5C5853;
    flex: 0 0 auto;
  }
  .turn-strip {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 1.2pt;
    margin: 1.6pt 0 1.4pt 0;
  }
  .turn-chip {
    flex: 1 1 0;
    display: flex;
    flex-direction: column;
    align-items: center;
    text-align: center;
  }
  .turn-chip img {
    width: 21pt;
    height: 21pt;
    border-radius: 50%;
    object-fit: cover;
    display: block;
    border: 1.1pt solid #1C1B19;
  }
  .turn-chip .t-name {
    font-size: 5.4pt;
    font-weight: 700;
    margin-top: 1.1pt;
    line-height: 1.08;
  }
  .turn-chip .t-corner {
    font-size: 5.25pt;
    color: #5C5853;
    line-height: 1.08;
  }

  /* Visual 2 (p.3): 5 Card Backs + 4 Zones + 3 Room States */
  .backs-strip {
    display: grid;
    grid-template-columns: repeat(5, 1fr);
    gap: 2.5pt;
    margin: 1.4pt 0 2.0pt 0;
  }
  .back-item {
    display: flex;
    flex-direction: column;
    align-items: center;
    text-align: center;
  }
  .back-item img {
    width: 21.5pt;
    height: 30.1pt;
    border-radius: 1.8pt;
    border: 0.5pt solid rgba(28, 27, 25, 0.25);
    display: block;
  }
  .back-cnt {
    font-size: 5.35pt;
    font-weight: 700;
    margin-top: 1.0pt;
    line-height: 1.08;
  }
  .back-sub {
    font-size: 5.25pt;
    color: #5C5853;
    line-height: 1.06;
  }
  .zones-grid {
    display: grid;
    grid-template-columns: 1fr 1fr;
    gap: 1.8pt 3pt;
    margin: 1.2pt 0 2.0pt 0;
  }
  .zone-item {
    border-left: 2pt solid #5C5853;
    padding: 0.4pt 0 0.4pt 2.6pt;
  }
  .zone-rooms {
    font-size: 5.3pt;
    color: #1C1B19;
    line-height: 1.12;
    margin-top: 0.7pt;
  }
  .states-strip {
    display: grid;
    grid-template-columns: 1fr 1.22fr 1fr;
    gap: 2.5pt;
    align-items: start;
    border-top: 0.6pt solid rgba(92, 88, 83, 0.28);
    padding-top: 2.0pt;
    margin-top: 1.2pt;
  }
  .state-card {
    display: flex;
    flex-direction: column;
    align-items: center;
    text-align: center;
  }
  .state-card .img-slot {
    height: 32pt;
    display: flex;
    align-items: center;
    justify-content: center;
  }
  .state-card img.upright {
    width: 22.5pt;
    height: 31.5pt;
    border-radius: 1.8pt;
    border: 0.5pt solid rgba(28, 27, 25, 0.28);
    display: block;
  }
  .state-card img.sideways {
    width: 31.5pt;
    height: 22.5pt;
    border-radius: 1.8pt;
    border: 0.5pt solid rgba(28, 27, 25, 0.28);
    display: block;
  }
  .state-title {
    font-size: 5.4pt;
    font-weight: 700;
    margin-top: 1.1pt;
    line-height: 1.08;
  }
  .state-desc {
    font-size: 5.25pt;
    color: #5C5853;
    line-height: 1.10;
    margin-top: 0.3pt;
  }

  /* Page 4: Circled step badges & compact setup */
  .step-list {
    list-style: none;
    padding: 0;
    margin: 1.2pt 0 0 0;
  }
  .step-list li {
    display: flex;
    align-items: flex-start;
    gap: 2.8pt;
    font-size: 5.5pt;
    line-height: 1.14;
    margin-bottom: 1.65pt;
  }
  .step-num {
    width: 8.8pt;
    height: 8.8pt;
    border-radius: 50%;
    background: #1C1B19;
    color: #FBFAF7;
    font-size: 5.3pt;
    font-weight: 700;
    display: inline-flex;
    align-items: center;
    justify-content: center;
    flex: 0 0 auto;
    margin-top: 0.3pt;
  }
  .setup-diff th, .setup-diff td {
    font-size: 5.3pt;
    padding: 0.95pt 1.5pt;
    line-height: 1.10;
  }

  /* Page 6: Card anatomy & Tool cycle */
  .act-block p, .act-block li {
    font-size: 5.55pt;
    line-height: 1.14;
    margin-bottom: 0.95pt;
  }
  .act-block h2 {
    font-size: 6.25pt;
    margin-top: 1.8pt;
    margin-bottom: 0.6pt;
  }
  .act-block ul {
    margin-bottom: 1.1pt;
    padding-left: 8pt;
  }
  .anatomy-row {
    display: grid;
    grid-template-columns: 1fr 1fr;
    gap: 3pt;
    margin: 1.2pt 0;
    padding: 1.4pt 2.0pt;
    background: #F4F1EA;
    border-top: 0.6pt solid rgba(92, 88, 83, 0.3);
    border-bottom: 0.6pt solid rgba(92, 88, 83, 0.3);
  }
  .anat-card {
    display: flex;
    align-items: center;
    gap: 2.3pt;
  }
  .anat-card img {
    width: 18.2pt;
    height: 25.5pt;
    border-radius: 1.5pt;
    border: 0.5pt solid rgba(28, 27, 25, 0.25);
    flex: 0 0 auto;
    display: block;
  }
  .anat-txt {
    font-size: 5.3pt;
    line-height: 1.11;
  }
  .tool-cycle {
    display: grid;
    grid-template-columns: 1fr 1fr;
    gap: 2.5pt;
    margin-top: 1.3pt;
    padding-top: 1.3pt;
    border-top: 0.5pt solid rgba(92, 88, 83, 0.28);
  }
  .cycle-pill {
    font-size: 5.25pt;
    line-height: 1.10;
    color: #1C1B19;
    background: #EFECE4;
    padding: 1.2pt 2.2pt;
    border-radius: 1.5pt;
  }

  /* Page 7: Slow-Down Visual + Events */
  .ev-page p, .ev-page li {
    font-size: 5.6pt;
    line-height: 1.15;
    margin-bottom: 1.05pt;
  }
  .ev-page h2 {
    font-size: 6.35pt;
    margin-top: 1.9pt;
    margin-bottom: 0.7pt;
  }
  .scan-box {
    display: grid;
    grid-template-columns: 24pt 1fr 44pt;
    gap: 2.6pt;
    align-items: center;
    background: #F4F1EA;
    border-top: 0.65pt solid rgba(92, 88, 83, 0.34);
    border-bottom: 0.65pt solid rgba(92, 88, 83, 0.34);
    padding: 2.0pt 2.4pt;
    margin: 1.8pt 0;
  }
  .scan-card img {
    width: 23.5pt;
    height: 32.9pt;
    border-radius: 1.6pt;
    border: 0.5pt solid rgba(28, 27, 25, 0.28);
    display: block;
  }
  .abba-guard {
    display: flex;
    flex-direction: column;
    align-items: center;
    text-align: center;
    border-left: 0.6pt solid rgba(92, 88, 83, 0.28);
    padding-left: 2.4pt;
  }
  .abba-guard img {
    width: 18pt;
    height: 18pt;
    border-radius: 50%;
    border: 1pt solid #28578A;
    display: block;
    margin-bottom: 1.0pt;
  }
  .abba-guard span {
    font-size: 5.25pt;
    line-height: 1.10;
  }

  /* Page 8: Helper Showcase Rows */
  .helper-row {
    display: flex;
    align-items: flex-start;
    gap: 4pt;
    padding: 2.0pt 0 2.0pt 3.2pt;
    border-bottom: 0.5pt solid rgba(92, 88, 83, 0.22);
    border-left: 2.2pt solid #28578A;
    margin-bottom: 1.8pt;
  }
  .helper-row:last-of-type {
    border-bottom: none;
    margin-bottom: 0;
  }
  .helper-avatar {
    width: 25pt;
    flex: 0 0 auto;
    text-align: center;
  }
  .helper-avatar img {
    width: 22pt;
    height: 22pt;
    border-radius: 50%;
    object-fit: cover;
    display: block;
    margin: 0 auto 1.0pt auto;
    border: 1pt solid rgba(28, 27, 25, 0.25);
  }
  .helper-meta {
    font-size: 5.25pt;
    color: #5C5853;
    line-height: 1.06;
  }
  .helper-copy {
    flex: 1 1 auto;
    font-size: 5.55pt;
    line-height: 1.15;
  }
  .helper-name {
    font-family: 'Lora', Georgia, serif;
    font-size: 6.35pt;
    font-weight: 700;
    color: #1C1B19;
    margin-bottom: 0.5pt;
  }
  .helper-ex {
    color: #5C5853;
    font-size: 5.3pt;
    margin-top: 0.6pt;
    display: block;
  }

  /* Page 9: Tricky moments Q&A */
  .qa-list {
    list-style: none;
    padding: 0;
    margin: 1.2pt 0 1.6pt 0;
  }
  .qa-list li {
    font-size: 5.55pt;
    line-height: 1.15;
    margin-bottom: 1.55pt;
    padding-left: 3.2pt;
    border-left: 1.5pt solid rgba(92, 88, 83, 0.35);
  }
  .mini-states th, .mini-states td {
    font-size: 5.3pt;
    padding: 1.05pt 1.3pt;
    line-height: 1.10;
  }

  /* Page 10: Visual example */
  .ex-steps p {
    display: flex;
    align-items: flex-start;
    gap: 2.6pt;
    font-size: 5.5pt;
    line-height: 1.15;
    margin-bottom: 1.45pt;
  }
  .ex-steps p.ex-end {
    display: block;
    margin-bottom: 0;
  }
  .ex-badge {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: 8.6pt;
    height: 8.6pt;
    border-radius: 50%;
    color: #FFFFFF;
    font-size: 5.25pt;
    font-weight: 700;
    flex: 0 0 auto;
    margin-top: 0.4pt;
  }

  /* Page 11: Kid's Guide (extra large & joyful) */
  .kid-page h1 {
    font-size: 9.8pt;
    margin-bottom: 3pt;
  }
  .kid-page h2 {
    font-size: 7.2pt;
    margin-top: 3.4pt;
    margin-bottom: 1.5pt;
  }
  .kid-page p {
    font-size: 6.3pt;
    line-height: 1.24;
    margin-bottom: 2.2pt;
  }
  .kid-steps {
    list-style: none;
    padding: 0;
    margin: 1.6pt 0 2.4pt 0;
  }
  .kid-steps li {
    display: flex;
    align-items: flex-start;
    gap: 3.5pt;
    font-size: 6.1pt;
    line-height: 1.22;
    margin-bottom: 2.0pt;
  }
  .kid-num {
    width: 11pt;
    height: 11pt;
    border-radius: 50%;
    background: #28578A;
    color: #FFFFFF;
    font-size: 6.0pt;
    font-weight: 700;
    display: inline-flex;
    align-items: center;
    justify-content: center;
    flex: 0 0 auto;
    margin-top: 0.4pt;
  }
  .kid-helpers {
    display: grid;
    grid-template-columns: 1fr 1fr;
    gap: 2.6pt;
    margin-top: 1.8pt;
  }
  .kid-h-card {
    display: flex;
    align-items: center;
    gap: 2.8pt;
    background: #F4F1EA;
    border: 0.55pt solid rgba(92, 88, 83, 0.28);
    border-radius: 2pt;
    padding: 2.2pt 2.5pt;
  }
  .kid-h-card img {
    width: 20pt;
    height: 20pt;
    border-radius: 50%;
    object-fit: cover;
    flex: 0 0 auto;
    display: block;
  }
  .kid-h-card span {
    font-size: 5.55pt;
    line-height: 1.15;
  }

  /* Page 12: Back-Cover Quick Reference */
  .ref-page h1 {
    font-size: 9.2pt;
  }
  .ref-grid {
    display: grid;
    grid-template-columns: 1fr 1fr;
    gap: 4.5pt;
    margin: 1.8pt 0;
  }
  .ref-block h2 {
    margin-top: 0;
    font-size: 6.45pt;
    margin-bottom: 1.1pt;
  }
  .ref-block li {
    font-size: 5.55pt;
    line-height: 1.16;
    margin-bottom: 1.05pt;
  }
  .ref-block ul {
    padding-left: 8pt;
    margin-bottom: 0.8pt;
  }
  .ref-zones {
    display: flex;
    justify-content: space-between;
    gap: 2pt;
    margin: 2.0pt 0 3.2pt 0;
  }
  .ref-zones .z-tag {
    flex: 1 1 0;
    justify-content: center;
    padding: 1.0pt 1.4pt;
    font-size: 5.25pt;
  }
  .ref-helpers {
    list-style: none;
    padding: 0;
    margin: 1.1pt 0 0 0;
  }
  .ref-helpers li {
    display: flex;
    align-items: center;
    gap: 2.8pt;
    font-size: 5.55pt;
    line-height: 1.15;
    margin-bottom: 1.35pt;
  }
  .ref-helpers img {
    width: 12.5pt;
    height: 12.5pt;
    border-radius: 50%;
    object-fit: cover;
    flex: 0 0 auto;
    display: block;
  }
"""

FONT_LINKS = """
<link rel="preconnect" href="https://fonts.googleapis.com">
<link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=DM+Sans:ital,wght@0,400;0,700;1,400&family=Lora:wght@700&display=swap">
"""


def _img_to_png_uri(im: Image.Image) -> str:
    buf = io.BytesIO()
    im.save(buf, format="PNG", optimize=True)
    b64 = base64.b64encode(buf.getvalue()).decode("ascii")
    return f"data:image/png;base64,{b64}"


def encode_cover_data_uri() -> str:
    with open(COVER_SRC, "rb") as f:
        b64 = base64.b64encode(f.read()).decode("ascii")
    return f"data:image/png;base64,{b64}"


def encode_trimmed_card_uri(rel_path: str, target_h: int = 320, rotate_cw: bool = False) -> str:
    """Trim 37.5px TGC bleed from a print-pack card PNG and encode crisp miniature data URI."""
    full_path = os.path.join(PRINT_PACK, rel_path)
    im = Image.open(full_path).convert("RGB").crop(CARD_TRIM_BOX)
    w, h = im.size
    target_w = int(round(w * (target_h / h)))
    im = im.resize((target_w, target_h), Image.Resampling.LANCZOS)
    if rotate_cw:
        im = im.transpose(Image.Transpose.ROTATE_270)
    return _img_to_png_uri(im)


def encode_avatar_uri(name: str, size: int = 160) -> str:
    full_path = os.path.join(PUBLIC_ASSETS, "avatars", f"{name}.webp")
    im = Image.open(full_path).convert("RGB").resize((size, size), Image.Resampling.LANCZOS)
    return _img_to_png_uri(im)


def load_visual_assets() -> dict[str, str]:
    """Preload all real printed card thumbnails and Helper portraits as crisp data URIs."""
    return {
        "cover": encode_cover_data_uri(),
        "av_abba": encode_avatar_uri("abba"),
        "av_nael": encode_avatar_uri("nael"),
        "av_mommy": encode_avatar_uri("mommy"),
        "av_mekimi": encode_avatar_uri("mekimi"),
        "back_helpers": encode_trimmed_card_uri("02_Cards_Backs/back_SHARED_helpers.png", 260),
        "back_rooms": encode_trimmed_card_uri("02_Cards_Backs/back_room_05_giant_island_BLOCKED.png", 260),
        "back_chores": encode_trimmed_card_uri("02_Cards_Backs/back_SHARED_chores.png", 260),
        "back_events": encode_trimmed_card_uri("02_Cards_Backs/back_SHARED_events_and_tools.png", 260),
        "back_clock": encode_trimmed_card_uri("02_Cards_Backs/back_SHARED_shabbat_clock.png", 260),
        "room_clear": encode_trimmed_card_uri("01_Cards_Fronts/room_05_giant_island.png", 280),
        "room_cluttered": encode_trimmed_card_uri("01_Cards_Fronts/room_05_giant_island.png", 280, rotate_cw=True),
        "room_blocked": encode_trimmed_card_uri("02_Cards_Backs/back_room_05_giant_island_BLOCKED.png", 280),
        "chore_team": encode_trimmed_card_uri("01_Cards_Fronts/chore_18_kumkum_plata.png", 280),
        "chore_errand": encode_trimmed_card_uri("01_Cards_Fronts/chore_17_challah_oven.png", 280),
        "slowdown_kitchen": encode_trimmed_card_uri("01_Cards_Fronts/slowdown_45_missing_ingredient.png", 280),
    }


def build_pages(assets: dict[str, str]) -> dict[int, str]:
    """Return mapping 1..12 -> complete <section class="page">...</section> HTML."""
    pages: dict[int, str] = {}
    footer_brand = "Preparing for Shabbat: Cooper Family Edition"

    pages[1] = f"""<section class="page page-cover" data-page="1">
  <img src="{assets['cover']}" alt="Preparing for Shabbat Cover">
</section>"""

    pages[2] = f"""<section class="page" data-page="2">
  <div class="page-body">
    <h1>Welcome and how to win</h1>
    <p class="lead">1 to 4 players | Ages 6 and up | About 15 to 20 minutes</p>
    <p>It is Friday afternoon in Givot Eden. Challah is rising, toys are spilling out of the Mamad, and winter sunset is coming fast. Work together as the Cooper family to get the house ready before <em>Shabbat Begins!</em> flips face-up.</p>
    <div class="rule-box">
      <p><strong>How to win:</strong> Finish <strong>all Missions</strong> in your game <strong>AND</strong> clear every <strong>Red Blocked room</strong> before <em>Shabbat Begins!</em> flips face-up.</p>
      <p><strong>How you lose:</strong> <em>Shabbat Begins!</em> flips face-up while any Mission is unfinished or any Red Blocked room remains.</p>
    </div>
    <div class="loop-bar">
      <div class="loop-step"><span class="loop-num">STEP 1</span><span class="loop-txt">Take 2 Actions</span></div>
      <span class="loop-arr">&rarr;</span>
      <div class="loop-step"><span class="loop-num">STEP 2</span><span class="loop-txt">Flip 1 Event</span></div>
      <span class="loop-arr">&rarr;</span>
      <div class="loop-step"><span class="loop-num">AFTER MEKIMI</span><span class="loop-txt">Flip 1 Clock</span></div>
    </div>
    <h2>Turn order around the house</h2>
    <div class="turn-strip">
      <div class="turn-chip">
        <img src="{assets['av_abba']}" alt="Abba" style="border-color:#28578A;">
        <span class="t-name">1. Abba</span>
        <span class="t-corner">Top-Left</span>
      </div>
      <span class="loop-arr">&rarr;</span>
      <div class="turn-chip">
        <img src="{assets['av_nael']}" alt="Nael" style="border-color:#1E7278;">
        <span class="t-name">2. Nael</span>
        <span class="t-corner">Top-Right</span>
      </div>
      <span class="loop-arr">&rarr;</span>
      <div class="turn-chip">
        <img src="{assets['av_mommy']}" alt="Mommy" style="border-color:#9E2A5C;">
        <span class="t-name">3. Mommy</span>
        <span class="t-corner">Bottom-Right</span>
      </div>
      <span class="loop-arr">&rarr;</span>
      <div class="turn-chip">
        <img src="{assets['av_mekimi']}" alt="Mekimi" style="border-color:#6A3D82;">
        <span class="t-name">4. Mekimi</span>
        <span class="t-corner">Bottom-Left</span>
      </div>
    </div>
    <p class="muted" style="text-align:center; margin-bottom:2.2pt;">Turns follow the four corner rooms clockwise on the board (powers on p.8).</p>
    <h2>Choosing helpers</h2>
    <p style="margin-bottom:1.4pt;">All four Helpers play in every game. Discuss plans freely; the active player makes the final call.</p>
    <ul>
      <li><strong>4 players:</strong> 1 Helper each. <strong>3 players:</strong> One player takes 2; others take 1 each.</li>
      <li><strong>2 players:</strong> Player 1 takes Abba &amp; Mommy; Player 2 takes Nael &amp; Mekimi so turns alternate. <strong>1 player:</strong> Play all 4 in order.</li>
    </ul>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>2</span></div>
</section>"""

    pages[3] = f"""<section class="page" data-page="3">
  <div class="page-body">
    <h1>Inside the box and room states</h1>
    <p class="lead">72 poker-size cards sorted by 5 color-coded backs, plus 4 3D-printed Helper figures.</p>
    <div class="backs-strip">
      <div class="back-item">
        <img src="{assets['back_helpers']}" alt="Helper cards back">
        <span class="back-cnt">4 Helpers</span>
        <span class="back-sub">Blue back</span>
      </div>
      <div class="back-item">
        <img src="{assets['back_rooms']}" alt="Room card blocked back">
        <span class="back-cnt">12 Rooms</span>
        <span class="back-sub">Red back</span>
      </div>
      <div class="back-item">
        <img src="{assets['back_chores']}" alt="Missions cards back">
        <span class="back-cnt">18 Missions</span>
        <span class="back-sub">10 Team, 8 Errand</span>
      </div>
      <div class="back-item">
        <img src="{assets['back_events']}" alt="Friday Events back">
        <span class="back-cnt">28 Events</span>
        <span class="back-sub">Tools &amp; Slow-Downs</span>
      </div>
      <div class="back-item">
        <img src="{assets['back_clock']}" alt="Shabbat Clock back">
        <span class="back-cnt">10 Clocks</span>
        <span class="back-sub">9 Fri, 1 Shabbat!</span>
      </div>
    </div>
    <h2>The four House Zones (3 rooms each)</h2>
    <div class="zones-grid">
      <div class="zone-item" style="border-color:#C45A1A;">
        <span class="z-tag z-kitchen">{ICON_KITCHEN}Kitchen</span>
        <div class="zone-rooms">Giant Island, Mixer Counter, The Fridge</div>
      </div>
      <div class="zone-item" style="border-color:#1E7278;">
        <span class="z-tag z-downstairs">{ICON_DOWNSTAIRS}Downstairs (Balagan)</span>
        <div class="zone-rooms">The Mamad, The Salon, Sink &amp; Dishwasher</div>
      </div>
      <div class="zone-item" style="border-color:#28578A;">
        <span class="z-tag z-table">{ICON_TABLE}Table</span>
        <div class="zone-rooms">Dining Table, Candles Cabinet, Chairs</div>
      </div>
      <div class="zone-item" style="border-color:#6A3D82;">
        <span class="z-tag z-upstairs">{ICON_UPSTAIRS}Upstairs</span>
        <div class="zone-rooms">The Bathtub, The Shower, The Bedrooms</div>
      </div>
    </div>
    <h2 style="margin-top:2.2pt;">Three room states</h2>
    <div class="states-strip">
      <div class="state-card">
        <div class="img-slot"><img class="upright" src="{assets['room_clear']}" alt="Clear room upright"></div>
        <span class="state-title" style="color:#2E6F4E;">Clear (upright)</span>
        <span class="state-desc">Everything works.</span>
      </div>
      <div class="state-card">
        <div class="img-slot"><img class="sideways" src="{assets['room_cluttered']}" alt="Cluttered room sideways"></div>
        <span class="state-title" style="color:#A86416;">Cluttered (sideways)</span>
        <span class="state-desc">Tidy alone; Nael &amp; Mommy can work here.</span>
      </div>
      <div class="state-card">
        <div class="img-slot"><img class="upright" src="{assets['room_blocked']}" alt="Red Blocked room"></div>
        <span class="state-title" style="color:#A62C2B;">Blocked (red back)</span>
        <span class="state-desc">No Missions; 2+ Helpers or Abba unblock.</span>
      </div>
    </div>
    <p class="muted" style="margin-top:2.2pt;"><em>Note:</em> This booklet teaches the main family game. A separate bonus pamphlet covers the 1-versus-3 Gremlin game.</p>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>3</span></div>
</section>"""

    pages[4] = f"""<section class="page" data-page="4">
  <div class="page-body">
    <h1>Setup (6 quick steps)</h1>
    <table class="setup-diff">
      <thead>
        <tr>
          <th style="width:36%;">Difficulty</th>
          <th style="width:16%;">Missions</th>
          <th style="width:18%;">Clock</th>
          <th>Starting Clutter</th>
        </tr>
      </thead>
      <tbody>
        <tr>
          <td><strong>Beginner</strong> <span class="muted">(1st game, 6+)</span></td>
          <td><strong>10</strong></td>
          <td><strong>7</strong> <span class="muted">(6+1)</span></td>
          <td>1 room (Center)</td>
        </tr>
        <tr>
          <td><strong>Standard</strong> <span class="muted">(Balanced)</span></td>
          <td><strong>14</strong></td>
          <td><strong>6</strong> <span class="muted">(5+1)</span></td>
          <td>2 (Top &amp; Bottom Center)</td>
        </tr>
        <tr>
          <td><strong>Hard</strong> <span class="muted">(Tough)</span></td>
          <td><strong>16</strong></td>
          <td><strong>6</strong> <span class="muted">(5+1)</span></td>
          <td>2 (Top &amp; Bottom Center)</td>
        </tr>
      </tbody>
    </table>
    <ul class="step-list">
      <li><span class="step-num">1</span><span><strong>Build the 3&times;3 house:</strong> Shuffle 12 Rooms and deal <strong>9 upright (Clear)</strong> with ~1 in. (2&ndash;3 cm) gaps. Confirm all 4 colors appear (swap a duplicate if one is missing). Return 3 unused rooms to the box.</span></li>
      <li><span class="step-num">2</span><span><strong>Starting clutter:</strong> Turn your difficulty's starting room(s) sideways (<strong>Cluttered</strong>); leave the rest upright.</span></li>
      <li><span class="step-num">3</span><span><strong>Place Helpers:</strong> Set <strong>Abba</strong> Top-Left, <strong>Nael</strong> Top-Right, <strong>Mommy</strong> Bottom-Right, <strong>Mekimi</strong> Bottom-Left. Keep each Helper card <strong>face-up</strong> in front of its player for carried Errands.</span></li>
      <li><span class="step-num">4</span><span><strong>Deal Missions:</strong> Shuffle 18 green Missions, deal your count, and return the rest to the box unseen. Flip <strong>4 face-up</strong> (Mission Row); stack the rest <strong>face-down</strong> (Mission Deck). Leave space for a <strong>face-up Done Pile</strong>.</span></li>
      <li><span class="step-num">5</span><span><strong>Shabbat Clock:</strong> Put <em>Shabbat Begins!</em> <strong>face-down</strong> on the far right, with 5 or 6 <em>Friday Afternoon</em> cards <strong>face-down</strong> to its left. Return unused Clock cards to the box.</span></li>
      <li><span class="step-num">6</span><span><strong>Tools &amp; Event Deck:</strong> Sort the 28 maroon Event cards face-up into <strong>10 Tools</strong> and <strong>18 Slow-Downs</strong>. Return <em>TIME FLIES!</em> (<em>"Wait&mdash;Shabbat Is at WHAT Time?!"</em>) to the box; it is only used in the bonus Gremlin game (ignore its note on <em>Friday Afternoon</em> cards). Shuffle 10 Tools face-down: put <strong>2 face-up</strong> in the Family Toolbox, return <strong>3 unseen</strong> to the box, and shuffle the remaining <strong>5 Tools</strong> + <strong>17 Slow-Downs</strong> face-down as the <strong>22-card Event Deck</strong>. Leave space for a <strong>face-up Event Discard</strong>.</span></li>
    </ul>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>4</span></div>
</section>"""

    # Page 5: Daniel-Solis-style Combined Table Layout SVG (viewBox 173 x 176 -> clean fit!)
    pages[5] = f"""<section class="page" data-page="5">
  <div class="page-body">
    <h1>Table layout</h1>
    <p class="lead">Numbers 1&ndash;6 match setup on page 4 (shown for Standard).</p>
    <svg viewBox="0 0 173 176" width="100%" style="display:block;">
      <!-- 5. SHABBAT CLOCK -->
      <circle cx="5.2" cy="5.5" r="4.5" fill="#1C1B19"/>
      <text x="5.2" y="7.3" font-size="5.3" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">5</text>
      <text x="12" y="7.4" font-size="5.6" font-weight="700" fill="#1C1B19" font-family="DM Sans, sans-serif">SHABBAT CLOCK (all 6 face-down, flip left to right)</text>
      <g transform="translate(1, 11.5)">
        <rect x="0" y="0" width="24" height="15.5" rx="1.6" fill="#252B69" stroke="#D99B26" stroke-width="0.7"/>
        <text x="12" y="9.8" font-size="5.3" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">Fri 1</text>
        <rect x="27" y="0" width="24" height="15.5" rx="1.6" fill="#252B69" stroke="#D99B26" stroke-width="0.7"/>
        <text x="39" y="9.8" font-size="5.3" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">Fri 2</text>
        <rect x="54" y="0" width="24" height="15.5" rx="1.6" fill="#252B69" stroke="#D99B26" stroke-width="0.7"/>
        <text x="66" y="9.8" font-size="5.3" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">Fri 3</text>
        <rect x="81" y="0" width="24" height="15.5" rx="1.6" fill="#252B69" stroke="#D99B26" stroke-width="0.7"/>
        <text x="93" y="9.8" font-size="5.3" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">Fri 4</text>
        <rect x="108" y="0" width="24" height="15.5" rx="1.6" fill="#252B69" stroke="#D99B26" stroke-width="0.7"/>
        <text x="120" y="9.8" font-size="5.3" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">Fri 5</text>
        <rect x="135" y="0" width="36" height="15.5" rx="1.6" fill="#252B69" stroke="#E06A3B" stroke-width="1.1"/>
        <text x="153" y="6.8" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FCD37D" font-family="DM Sans, sans-serif">Shabbat</text>
        <text x="153" y="13.0" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FCD37D" font-family="DM Sans, sans-serif">Begins!</text>
      </g>

      <!-- 1, 2, 3. THE 3x3 HOUSE -->
      <circle cx="5.2" cy="34.5" r="4.5" fill="#1C1B19"/>
      <text x="5.2" y="36.3" font-size="5.3" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">1</text>
      <text x="12" y="36.4" font-size="5.5" font-weight="700" fill="#1C1B19" font-family="DM Sans, sans-serif">3&times;3 HOUSE (9 random rooms; all 4 colors appear)</text>

      <!-- True poker card aspect ratio: upright 23x30.5, sideways 31x22.5 -->
      <g transform="translate(2, 40.5)">
        <!-- Row 1 -->
        <rect x="4" y="0" width="23" height="30.5" rx="1.7" fill="#FFFFFF" stroke="#8C857B" stroke-width="0.75"/>
        <text x="15.5" y="10.5" font-size="5.25" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Clear</text>
        <rect x="5.5" y="16.5" width="20" height="9.5" rx="1.4" fill="#28578A"/>
        <text x="15.5" y="23.2" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">ABBA</text>

        <rect x="35.5" y="4" width="31" height="22.5" rx="1.7" fill="#F5EADB" stroke="#A86416" stroke-width="0.9"/>
        <text x="51" y="13.8" font-size="5.25" font-weight="700" text-anchor="middle" fill="#A86416" font-family="DM Sans, sans-serif">Cluttered</text>
        <text x="51" y="20.8" font-size="5.2" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">sideways</text>
        <circle cx="65.5" cy="5" r="4.3" fill="#1C1B19"/>
        <text x="65.5" y="6.8" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">2</text>

        <rect x="75" y="0" width="23" height="30.5" rx="1.7" fill="#FFFFFF" stroke="#8C857B" stroke-width="0.75"/>
        <text x="86.5" y="10.5" font-size="5.25" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Clear</text>
        <rect x="76.5" y="16.5" width="20" height="9.5" rx="1.4" fill="#1E7278"/>
        <text x="86.5" y="23.2" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">NAEL</text>

        <!-- Row 2 -->
        <rect x="4" y="34" width="23" height="30.5" rx="1.7" fill="#FFFFFF" stroke="#8C857B" stroke-width="0.75"/>
        <text x="15.5" y="51" font-size="5.25" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Clear</text>

        <rect x="39.5" y="34" width="23" height="30.5" rx="1.7" fill="#FFFFFF" stroke="#8C857B" stroke-width="0.75"/>
        <text x="51" y="48" font-size="5.25" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Center</text>
        <text x="51" y="55" font-size="5.2" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Clear*</text>

        <rect x="75" y="34" width="23" height="30.5" rx="1.7" fill="#FFFFFF" stroke="#8C857B" stroke-width="0.75"/>
        <text x="86.5" y="51" font-size="5.25" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Clear</text>

        <!-- Row 3 -->
        <rect x="4" y="68" width="23" height="30.5" rx="1.7" fill="#FFFFFF" stroke="#8C857B" stroke-width="0.75"/>
        <text x="15.5" y="78.5" font-size="5.25" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Clear</text>
        <rect x="4.6" y="84.5" width="21.8" height="9.5" rx="1.4" fill="#6A3D82"/>
        <text x="15.5" y="91.2" font-size="5.0" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">MEKIMI</text>
        <circle cx="4.5" cy="69" r="4.3" fill="#1C1B19"/>
        <text x="4.5" y="70.8" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">3</text>

        <rect x="35.5" y="72" width="31" height="22.5" rx="1.7" fill="#F5EADB" stroke="#A86416" stroke-width="0.9"/>
        <text x="51" y="81.8" font-size="5.25" font-weight="700" text-anchor="middle" fill="#A86416" font-family="DM Sans, sans-serif">Cluttered</text>
        <text x="51" y="88.8" font-size="5.2" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">sideways</text>

        <rect x="75" y="68" width="23" height="30.5" rx="1.7" fill="#FFFFFF" stroke="#8C857B" stroke-width="0.75"/>
        <text x="86.5" y="78.5" font-size="5.25" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Clear</text>
        <rect x="75.6" y="84.5" width="21.8" height="9.5" rx="1.4" fill="#9E2A5C"/>
        <text x="86.5" y="91.2" font-size="5.0" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">MOMMY</text>
      </g>

      <!-- 6. EVENT DECK, DISCARD & TOOLBOX -->
      <g transform="translate(106, 40.5)">
        <rect x="0" y="0" width="65" height="30.5" rx="1.7" fill="#6E281F" stroke="#D99B26" stroke-width="0.75"/>
        <circle cx="62" cy="3.5" r="4.3" fill="#1C1B19"/>
        <text x="62" y="5.3" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">6</text>
        <text x="32.5" y="9.8" font-size="5.4" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">Event Deck</text>
        <text x="32.5" y="17.2" font-size="5.2" text-anchor="middle" fill="#FCD37D" font-family="DM Sans, sans-serif">Face-down (22)</text>
        <text x="32.5" y="25" font-size="4.85" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">5 Tools + 17 Slow-Downs</text>

        <rect x="0" y="34" width="64" height="22" rx="1.7" fill="#FBFAF7" stroke="#5C5853" stroke-width="0.75" stroke-dasharray="2.5,1.5"/>
        <text x="32" y="43.5" font-size="5.4" font-weight="700" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Event Discard</text>
        <text x="32" y="51.2" font-size="5.2" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Face-up</text>

        <rect x="0" y="60" width="64" height="38.5" rx="1.7" fill="#FFFFFF" stroke="#1E7278" stroke-width="0.85"/>
        <text x="32" y="70" font-size="5.5" font-weight="700" text-anchor="middle" fill="#1E7278" font-family="DM Sans, sans-serif">Family Toolbox</text>
        <text x="32" y="78.5" font-size="5.25" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">2 Tools face-up</text>
        <text x="32" y="86.2" font-size="5.2" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">(3 returned to box)</text>
        <text x="32" y="94.2" font-size="5.2" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">No limit</text>
      </g>

      <!-- 4. MISSION ROW, DECK & DONE -->
      <circle cx="5.2" cy="146.5" r="4.5" fill="#1C1B19"/>
      <text x="5.2" y="148.3" font-size="5.3" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">4</text>
      <text x="12" y="148.4" font-size="5.5" font-weight="700" fill="#1C1B19" font-family="DM Sans, sans-serif">MISSION ROW (4 face-up) + DECK + DONE</text>
      <g transform="translate(1, 153)">
        <rect x="0" y="0" width="26" height="20" rx="1.6" fill="#FFFFFF" stroke="#1C1B19" stroke-width="0.7"/>
        <text x="13" y="12" font-size="5.25" font-weight="700" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Row 1</text>
        <rect x="29" y="0" width="26" height="20" rx="1.6" fill="#FFFFFF" stroke="#1C1B19" stroke-width="0.7"/>
        <text x="42" y="12" font-size="5.25" font-weight="700" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Row 2</text>
        <rect x="58" y="0" width="26" height="20" rx="1.6" fill="#FFFFFF" stroke="#1C1B19" stroke-width="0.7"/>
        <text x="71" y="12" font-size="5.25" font-weight="700" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Row 3</text>
        <rect x="87" y="0" width="26" height="20" rx="1.6" fill="#FFFFFF" stroke="#1C1B19" stroke-width="0.7"/>
        <text x="100" y="12" font-size="5.25" font-weight="700" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Row 4</text>
        <rect x="116" y="0" width="26" height="20" rx="1.6" fill="#165C4E" stroke="#D99B26" stroke-width="0.7"/>
        <text x="129" y="8.5" font-size="5.25" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">Deck</text>
        <text x="129" y="16" font-size="5.2" text-anchor="middle" fill="#FCD37D" font-family="DM Sans, sans-serif">down</text>
        <rect x="145" y="0" width="26" height="20" rx="1.6" fill="#FBFAF7" stroke="#5C5853" stroke-width="0.7" stroke-dasharray="2.5,1.5"/>
        <text x="158" y="8.5" font-size="5.25" font-weight="700" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Done</text>
        <text x="158" y="16" font-size="5.2" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">up</text>
      </g>
    </svg>
    <div class="rule-box" style="margin-top:2pt; padding:1.8pt 3pt;">
      <p style="font-size:5.35pt; line-height:1.15;"><strong>*Beginner:</strong> Only <strong>Center</strong> starts sideways (Cluttered); <strong>7</strong> Clock cards; <strong>10</strong> Missions (6 in Deck). <strong>Hard:</strong> Same as Standard with <strong>16</strong> Missions (12 in Deck).</p>
    </div>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>5</span></div>
</section>"""

    pages[6] = f"""<section class="page act-block" data-page="6">
  <div class="page-body">
    <h1>Your turn: Step 1 (2 Actions)</h1>
    <p>Take up to <strong>2 Actions</strong> in any order (repeats/stopping early OK). Free bonuses happen anytime in Step 1.</p>
    <h2>1. Move &amp; 2. Tidy Room (1 Action each)</h2>
    <ul>
      <li><strong>Move:</strong> Walk 1 room straight (no diagonals) into any room state. <em>(Mekimi jumps anywhere, p.8.)</em></li>
      <li><strong>Tidy:</strong> Turn a Cluttered room Clear alone, or flip a Blocked room Clear with <strong>2+ Helpers</strong> there (or Abba alone); only the active player spends 1 Action.</li>
    </ul>
    <h2>3. Do a Mission (1 Action, Row or carried)</h2>
    <ul>
      <li><strong>Team Chore:</strong> With 2+ Helpers in a Clear Zone room <em>(or Cluttered with Nael, p.8)</em>, active player spends 1 Action &rarr; Done Pile.</li>
      <li><strong>Errand (1 Action each step):</strong> <strong>Pick Up</strong> in a Clear Start room (on Helper card, no limit); <strong>Deliver</strong> 1 carried Errand in a Clear End room &rarr; Done. <em>(Mommy: Cluttered OK, p.8.)</em></li>
      <li><strong>Free Handoff (0 Actions):</strong> Give/take any carried Errands with teammates in your room anytime in Step 1.</li>
      <li><strong>Instant Refill:</strong> When a Mission leaves the Row (<strong>picked up or completed</strong>), flip the top Deck card to keep 4 up.</li>
    </ul>
    <div class="anatomy-row">
      <div class="anat-card">
        <img src="{assets['chore_team']}" alt="Team Chore example card">
        <div class="anat-txt"><strong>Team Chore</strong><br>2+ in Kitchen &rarr; <strong>1 Action</strong> &rarr; Done.</div>
      </div>
      <div class="anat-card">
        <img src="{assets['chore_errand']}" alt="Errand example card">
        <div class="anat-txt"><strong>Errand</strong><br><strong>1 Action</strong> Pick Up &rarr; <strong>1 Action</strong> Deliver.</div>
      </div>
    </div>
    <h2>4. Use a Household Tool (1 Action, any room)</h2>
    <ul>
      <li><strong>Ice Coffee Boost</strong> <em>(Reusable)</em>: Clear 1&ndash;2 Cluttered rooms anywhere <em>(never fixes Blocked)</em>.</li>
      <li><strong>Snack Summons</strong> <em>(Reusable)</em>: Pull 1 teammate anywhere into your room (with Errands).</li>
      <li><strong>Cousin Aviel</strong> <em>(One-Time Shield)</em>: Set on leftmost unshielded face-down Clock card.</li>
    </ul>
    <div class="tool-cycle">
      <div class="cycle-pill"><strong>Reusable</strong> &rarr; Event Discard (shuffles back)</div>
      <div class="cycle-pill"><strong>Cousin Aviel</strong> &rarr; Return to box after 1 block</div>
    </div>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>6</span></div>
</section>"""

    pages[7] = f"""<section class="page ev-page" data-page="7">
  <div class="page-body">
    <h1>Step 2: Flip 1 Event &amp; end of round</h1>
    <p>After every player's Actions, flip <strong>1 Event card</strong>. If the Event Deck is empty, shuffle the Event Discard face-down first.</p>
    <ul>
      <li><strong>Household Tool:</strong> Place face-up in the Family Toolbox (no limit).</li>
      <li><strong>Single-Zone Slow-Down:</strong> Scan matching Zone rooms left to right, top to bottom (skip Blocked). Flip the <strong>1st Cluttered</strong> room to Red Blocked; else turn the <strong>1st Clear</strong> room sideways to Cluttered. If all are Blocked, nothing happens. Discard face-up.</li>
      <li><strong>Double Trouble:</strong> Resolve left Zone first, then right Zone. Discard face-up.</li>
    </ul>
    <div class="scan-box">
      <div class="scan-card">
        <img src="{assets['slowdown_kitchen']}" alt="Kitchen Slow-Down example">
      </div>
      <div>
        <svg viewBox="0 0 88 62" width="100%" style="display:block;">
          <text x="44" y="5.6" font-size="5.2" font-weight="700" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Cluttered flips BEFORE Clear!</text>
          <g transform="translate(8, 8)">
            <!-- Row 1: upright Clear Kitchen (skipped!) + 2 upright rooms -->
            <rect x="4" y="0" width="13.5" height="14.5" rx="1.4" fill="#FEF4E6" stroke="#C45A1A" stroke-width="0.9"/>
            <text x="10.75" y="8.8" font-size="4.6" font-weight="700" text-anchor="middle" fill="#C45A1A" font-family="DM Sans, sans-serif">Clear</text>
            <rect x="29.2" y="0" width="13.5" height="14.5" rx="1.4" fill="#FFFFFF" stroke="#B8B2A8" stroke-width="0.6"/>
            <rect x="54.5" y="0" width="13.5" height="14.5" rx="1.4" fill="#FFFFFF" stroke="#B8B2A8" stroke-width="0.6"/>
            <!-- Row 2: 3 upright rooms -->
            <rect x="4" y="16.5" width="13.5" height="14.5" rx="1.4" fill="#FFFFFF" stroke="#B8B2A8" stroke-width="0.6"/>
            <rect x="29.2" y="16.5" width="13.5" height="14.5" rx="1.4" fill="#FFFFFF" stroke="#B8B2A8" stroke-width="0.6"/>
            <rect x="54.5" y="16.5" width="13.5" height="14.5" rx="1.4" fill="#FFFFFF" stroke="#B8B2A8" stroke-width="0.6"/>
            <!-- Row 3: upright + SIDEWAYS Cluttered -> BLOCK + upright -->
            <rect x="4" y="33" width="13.5" height="14.5" rx="1.4" fill="#FFFFFF" stroke="#B8B2A8" stroke-width="0.6"/>
            <rect x="21" y="34" width="30" height="12.5" rx="1.5" fill="#A62C2B" stroke="#D99B26" stroke-width="0.95" stroke-dasharray="2.4,1.2"/>
            <text x="36" y="39.2" font-size="4.4" font-weight="700" text-anchor="middle" fill="#FCD37D" font-family="DM Sans, sans-serif">Cluttered</text>
            <text x="36" y="44.8" font-size="4.7" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">&rarr; BLOCK!</text>
            <rect x="54.5" y="33" width="13.5" height="14.5" rx="1.4" fill="#FFFFFF" stroke="#B8B2A8" stroke-width="0.6"/>
            <!-- Scan arrow skipping upright Clear TL to sideways Cluttered BC -->
            <path d="M 14.5 14 C 21 20, 22 27, 29 33.4" fill="none" stroke="#A62C2B" stroke-width="1.35" stroke-dasharray="2.2,1.2"/>
            <polygon points="30.2,34.4 26,33 29.1,30.1" fill="#A62C2B"/>
          </g>
          <text x="44" y="60.4" font-size="4.7" font-weight="700" text-anchor="middle" fill="#A62C2B" font-family="DM Sans, sans-serif">Skips Clear &rarr; flips Cluttered</text>
        </svg>
      </div>
      <div class="abba-guard">
        <img src="{assets['av_abba']}" alt="Abba Clutter Guard">
        <span><strong>Abba in that Cluttered room?</strong><br>STOP! Hit is canceled.</span>
      </div>
    </div>
    <h2>End of round (Clock Flip)</h2>
    <p>Only after <strong>Mekimi</strong> finishes, flip the leftmost face-down Clock card face-up (or return a <em>Cousin Aviel</em> shield on it to the box). Then start the next round with Abba.</p>
    <div class="rule-box" style="margin-top:1.8pt;">
      <p><strong>Instant Victory:</strong> The instant <strong>all Missions are done AND 0 Red Blocked rooms remain</strong>, you <strong>win immediately</strong> (skip Event &amp; Clock)!</p>
      <p><strong>Losing:</strong> If <em>Shabbat Begins!</em> flips face-up before the house is ready (any Mission or Red room left), try again! <em>(See p.9 if Missions finish while a Red room remains.)</em></p>
    </div>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>7</span></div>
</section>"""

    pages[8] = f"""<section class="page" data-page="8">
  <div class="page-body">
    <h1>Meet the Cooper helpers</h1>
    <p class="lead">Each Helper brings a special superpower on top of the four standard actions.</p>
    <div class="helper-row" style="border-left-color:#28578A;">
      <div class="helper-avatar">
        <img src="{assets['av_abba']}" alt="Abba" style="border-color:#28578A;">
        <div class="helper-meta"><strong>Turn 1</strong><br>Top-Left</div>
      </div>
      <div class="helper-copy">
        <div class="helper-name">Abba</div>
        <strong>Solo Cleanup (Your Turn):</strong> Flip a Red Blocked room you are in back to Clear alone (1 Action).<br>
        <strong>Clutter Guard (Always On):</strong> While Abba stands in a Cluttered room, Slow-Downs cannot flip it Blocked (that Zone's hit is canceled).
        <span class="helper-ex">Ex: Standing in Cluttered Fridge stops a Kitchen Slow-Down.</span>
      </div>
    </div>
    <div class="helper-row" style="border-left-color:#1E7278;">
      <div class="helper-avatar">
        <img src="{assets['av_nael']}" alt="Nael" style="border-color:#1E7278;">
        <div class="helper-meta"><strong>Turn 2</strong><br>Top-Right</div>
      </div>
      <div class="helper-copy">
        <div class="helper-name">Nael</div>
        <strong>Learning Tower Power! (Always On):</strong> While Nael shares a Cluttered room with a teammate, either Helper can finish a Team Chore there on either player's turn <em>(not Blocked)</em>.
        <span class="helper-ex">Ex: Nael &amp; Abba finish Set the Shabbat Table in Cluttered Chairs.</span>
      </div>
    </div>
    <div class="helper-row" style="border-left-color:#9E2A5C;">
      <div class="helper-avatar">
        <img src="{assets['av_mommy']}" alt="Mommy" style="border-color:#9E2A5C;">
        <div class="helper-meta"><strong>Turn 3</strong><br>Bottom-Right</div>
      </div>
      <div class="helper-copy">
        <div class="helper-name">Mommy</div>
        <strong>Errand Express (Your Turn):</strong> Once per turn, Pick Up or Deliver 1 Errand for <strong>free</strong> (before, between, or after your 2 Actions). Mommy can also Pick Up or Deliver in Cluttered rooms <em>(not Blocked)</em>.
        <span class="helper-ex">Ex: Step into Cluttered Kitchen, pick up Challah free, keep 1 Action.</span>
      </div>
    </div>
    <div class="helper-row" style="border-left-color:#6A3D82;">
      <div class="helper-avatar">
        <img src="{assets['av_mekimi']}" alt="Mekimi" style="border-color:#6A3D82;">
        <div class="helper-meta"><strong>Turn 4</strong><br>Bottom-Left</div>
      </div>
      <div class="helper-copy">
        <div class="helper-name">Mekimi</div>
        <strong>Turbo Crawl (Your Turn):</strong> Whenever Mekimi spends 1 Action to Move, jump straight into <strong>any room</strong> on the board.
        <span class="helper-ex">Ex: Jump from Bottom-Left straight to Top-Right in 1 Action.</span>
      </div>
    </div>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>8</span></div>
</section>"""

    pages[9] = f"""<section class="page" data-page="9">
  <div class="page-body">
    <h1>Tricky moments and family tips</h1>
    <table class="mini-states">
      <thead>
        <tr>
          <th>Room State</th>
          <th>Move</th>
          <th>Tidy</th>
          <th>Team</th>
          <th>Errand</th>
          <th>Handoff / Tool</th>
        </tr>
      </thead>
      <tbody>
        <tr>
          <td><strong style="color:#2E6F4E;">Clear</strong></td>
          <td>Yes</td>
          <td>Not needed</td>
          <td>Yes (2+)</td>
          <td>Yes</td>
          <td>Yes</td>
        </tr>
        <tr>
          <td><strong style="color:#A86416;">Cluttered</strong></td>
          <td>Yes</td>
          <td>1 Helper</td>
          <td>With Nael</td>
          <td>Mommy only</td>
          <td>Yes</td>
        </tr>
        <tr>
          <td><strong style="color:#A62C2B;">Blocked</strong></td>
          <td>Yes</td>
          <td>2+ or Abba</td>
          <td>No</td>
          <td>No</td>
          <td>Yes</td>
        </tr>
      </tbody>
    </table>
    <h2 style="margin-top:2.2pt;">Wait, what if&hellip;?</h2>
    <ul class="qa-list">
      <li><strong>All Missions are done, but a Red Blocked room is left?</strong> The house is not ready yet: keep taking normal turns (still flipping 1 Event per turn and 1 Clock after Mekimi). The instant the last Red room flips Clear, you <strong>win immediately</strong>!</li>
      <li><strong>Can <em>Ice Coffee Boost</em> fix a Red Blocked room?</strong> No. It only clears sideways Cluttered rooms; use 2+ Helpers or Abba alone for Red rooms.</li>
      <li><strong>What if Abba guards a room on <em>Double Trouble</em>?</strong> Only the hit on Abba's Cluttered room cancels (it never spills to another room in that Zone). The card's other Zone still resolves.</li>
      <li><strong>How do multiple <em>Cousin Aviel</em> shields work?</strong> Place them on consecutive face-down Clock cards (up to the number left). Each shield blocks 1 Clock flip and returns to the box.</li>
      <li><strong>What if the Mission Deck runs out?</strong> Stop refilling past the empty deck and finish the remaining Missions. <em>(Free Handoff and Tools still work inside Blocked rooms.)</em></li>
    </ul>
    <div class="rule-box" style="margin-top:2pt;">
      <p style="font-size:5.45pt; line-height:1.17;"><strong>Family tip:</strong> Park Abba in a key Cluttered room to block Slow-Downs while Nael and Mommy still work there. After a few games, add or subtract <strong>1 Mission card</strong> (e.g., 13 for gentler Standard, or 17&ndash;18 for experts) to tune the challenge.</p>
    </div>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>9</span></div>
</section>"""

    # Page 10: Illustrated 3x3 Example Board + crisp numbered walkthrough
    pages[10] = f"""<section class="page" data-page="10">
  <div class="page-body">
    <h1>One round in action</h1>
    <svg viewBox="0 0 173 91" width="100%" style="display:block; margin-bottom:2.2pt;">
      <rect x="0.5" y="0.5" width="172" height="90" rx="2.2" fill="#F4F1EA" stroke="#C9C3B8" stroke-width="0.6"/>
      <!-- Row 1 -->
      <rect x="5" y="4.5" width="51" height="24.5" rx="1.8" fill="#FFFFFF" stroke="#C45A1A" stroke-width="0.9"/>
      <text x="8" y="12" font-size="5.3" font-weight="700" fill="#C45A1A" font-family="DM Sans, sans-serif">Giant Island</text>
      <text x="8" y="18.6" font-size="5.2" fill="#5C5853" font-family="DM Sans, sans-serif">Kitchen (Clear)</text>
      <rect x="8" y="20.8" width="17" height="6.6" rx="1.2" fill="#28578A"/>
      <text x="16.5" y="25.8" font-size="5.0" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">Abba</text>

      <rect x="61" y="4.5" width="51" height="24.5" rx="1.8" fill="#FBEAEA" stroke="#A62C2B" stroke-width="1"/>
      <text x="64" y="12" font-size="5.3" font-weight="700" fill="#1E7278" font-family="DM Sans, sans-serif">The Salon</text>
      <text x="64" y="18.6" font-size="5.0" fill="#5C5853" font-family="DM Sans, sans-serif">Downstairs</text>
      <text x="64" y="26.2" font-size="4.55" font-weight="700" fill="#A62C2B" font-family="DM Sans, sans-serif">Blocked &rarr; Clear!</text>

      <rect x="117" y="4.5" width="51" height="24.5" rx="1.8" fill="#F5EADB" stroke="#28578A" stroke-width="0.9" stroke-dasharray="2.5,1.2"/>
      <text x="120" y="12" font-size="5.3" font-weight="700" fill="#28578A" font-family="DM Sans, sans-serif">Dining Table</text>
      <text x="120" y="18.6" font-size="5.2" fill="#A86416" font-family="DM Sans, sans-serif">Cluttered</text>
      <rect x="148" y="20.8" width="17" height="6.6" rx="1.2" fill="#1E7278"/>
      <text x="156.5" y="25.8" font-size="5.0" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">Nael</text>

      <!-- Row 2 -->
      <rect x="5" y="33" width="51" height="24.5" rx="1.8" fill="#FFFFFF" stroke="#1E7278" stroke-width="0.7"/>
      <text x="8" y="42" font-size="5.3" font-weight="700" fill="#1E7278" font-family="DM Sans, sans-serif">The Mamad</text>
      <text x="8" y="49.5" font-size="5.2" fill="#5C5853" font-family="DM Sans, sans-serif">Downstairs</text>

      <rect x="61" y="33" width="51" height="24.5" rx="1.8" fill="#F5EADB" stroke="#C45A1A" stroke-width="0.9" stroke-dasharray="2.5,1.2"/>
      <text x="64" y="40.5" font-size="5.3" font-weight="700" fill="#C45A1A" font-family="DM Sans, sans-serif">The Fridge</text>
      <text x="64" y="47.2" font-size="5.2" fill="#A86416" font-family="DM Sans, sans-serif">Clut. &rarr; Block</text>
      <rect x="64" y="49.4" width="23" height="6.6" rx="1.2" fill="#9E2A5C"/>
      <text x="75.5" y="54.4" font-size="5.0" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">Mommy</text>

      <rect x="117" y="33" width="51" height="24.5" rx="1.8" fill="#FFFFFF" stroke="#28578A" stroke-width="0.9"/>
      <text x="121" y="42" font-size="5.3" font-weight="700" fill="#28578A" font-family="DM Sans, sans-serif">Chairs</text>
      <text x="121" y="49.5" font-size="5.2" fill="#5C5853" font-family="DM Sans, sans-serif">Table (Clear)</text>

      <!-- Row 3 -->
      <rect x="5" y="61.5" width="51" height="24.5" rx="1.8" fill="#FFFFFF" stroke="#6A3D82" stroke-width="0.8"/>
      <text x="8" y="69" font-size="5.3" font-weight="700" fill="#6A3D82" font-family="DM Sans, sans-serif">The Bathtub</text>
      <text x="8" y="75.6" font-size="5.2" fill="#5C5853" font-family="DM Sans, sans-serif">Upstairs</text>
      <rect x="8" y="77.8" width="23" height="6.6" rx="1.2" fill="#6A3D82"/>
      <text x="19.5" y="82.8" font-size="5.0" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">Mekimi</text>

      <rect x="61" y="61.5" width="51" height="24.5" rx="1.8" fill="#FFFFFF" stroke="#28578A" stroke-width="0.7"/>
      <text x="64" y="71.5" font-size="5.3" font-weight="700" fill="#28578A" font-family="DM Sans, sans-serif">Candles Cab.</text>
      <text x="64" y="79" font-size="5.2" fill="#5C5853" font-family="DM Sans, sans-serif">Table (Clear)</text>

      <rect x="117" y="61.5" width="51" height="24.5" rx="1.8" fill="#FFFFFF" stroke="#6A3D82" stroke-width="0.7"/>
      <text x="120" y="71.5" font-size="5.3" font-weight="700" fill="#6A3D82" font-family="DM Sans, sans-serif">Bedrooms</text>
      <text x="120" y="79" font-size="5.2" fill="#5C5853" font-family="DM Sans, sans-serif">Upstairs</text>

      <!-- Numbered Action Arrows -->
      <path d="M 47 22 L 60 22" stroke="#28578A" stroke-width="1.4" fill="none"/>
      <polygon points="62.5,22 58.8,19.8 58.8,24.2" fill="#28578A"/>
      <circle cx="54" cy="14" r="4.5" fill="#28578A"/>
      <text x="54" y="15.8" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">1</text>

      <path d="M 106.5 22 L 116.5 22" stroke="#1E7278" stroke-width="1.4" stroke-dasharray="2.2,1.2" fill="none"/>
      <polygon points="119,22 115.2,19.8 115.2,24.2" fill="#1E7278"/>
      <circle cx="114.5" cy="14" r="4.5" fill="#1E7278"/>
      <text x="114.5" y="15.8" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">2</text>

      <path d="M 104 51.5 L 116.5 51.5" stroke="#9E2A5C" stroke-width="1.4" fill="none"/>
      <polygon points="119,51.5 115.2,49.3 115.2,53.7" fill="#9E2A5C"/>
      <circle cx="114.5" cy="43" r="4.5" fill="#9E2A5C"/>
      <text x="114.5" y="44.8" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">3</text>

      <path d="M 44 76 C 55.5 63.5, 55.5 40, 42.5 26.5" stroke="#6A3D82" stroke-width="1.4" stroke-dasharray="2.5,1.3" fill="none"/>
      <polygon points="41,25 45.1,26.3 42.3,29.1" fill="#6A3D82"/>
      <circle cx="53.5" cy="51" r="4.5" fill="#6A3D82"/>
      <text x="53.5" y="52.8" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">4</text>
    </svg>
    <div class="ex-steps">
      <p><span class="ex-badge" style="background:#28578A;">1</span><span><strong>Abba</strong> moves right into Blocked <em>The Salon</em> (Act 1) and flips it Clear alone (Act 2). <em>Event:</em> A Kitchen Slow-Down skips Clear <em>Giant Island</em> and flips Cluttered <em>The Fridge</em> Blocked.</span></p>
      <p><span class="ex-badge" style="background:#1E7278;">2</span><span><strong>Nael</strong> plays <em>Snack Summons</em> to pull Abba into Cluttered <em>Dining Table</em> (Act 1), finishes <em>Set the Shabbat Table</em> via Learning Tower Power! (Act 2), and refills the Row. <em>Event:</em> Draws <em>Cousin Aviel</em> into the Toolbox.</span></p>
      <p><span class="ex-badge" style="background:#9E2A5C;">3</span><span><strong>Mommy</strong> walks from Blocked <em>Fridge</em> into Clear <em>Chairs</em> (Act 1), delivers <em>Challah</em> free via Errand Express, and puts <em>Cousin Aviel</em> on the leftmost Clock card (Act 2). <em>Event:</em> Downstairs Slow-Down clutters <em>The Salon</em>.</span></p>
      <p><span class="ex-badge" style="background:#6A3D82;">4</span><span><strong>Mekimi</strong> Turbo Crawls to <em>Giant Island</em> (Act 1) and picks up <em>Half Baked Harvest Showstopper</em> (Act 2), refilling the Row. <em>Event:</em> Table Slow-Down hits <em>Dining Table</em>; Abba's Clutter Guard cancels it!</span></p>
      <p class="ex-end"><strong>End of round:</strong> <em>Cousin Aviel</em> blocks the Clock flip and returns to the box. Next round starts with Abba!</p>
    </div>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>10</span></div>
</section>"""

    pages[11] = f"""<section class="page kid-page" data-page="11">
  <div class="page-body">
    <h1>Kid's first-game guide (ages 6+)</h1>
    <p><strong>Goal:</strong> Finish all the Missions <strong>AND</strong> flip every red Blocked room back to Clear before <em>Shabbat Begins!</em> turns over.</p>
    <h2>Your turn in 3 easy steps</h2>
    <ul class="kid-steps">
      <li><span class="kid-num">1</span><span><strong>Do 2 things:</strong> Walk 1 room straight, Tidy a sideways room (or fix a red room with a friend), finish a Team Chore together, carry or drop off an Errand (pass Errands for free in the same room!), or play a Tool from anywhere.</span></li>
      <li><span class="kid-num">2</span><span><strong>Flip 1 Event card:</strong> Tools go into the Toolbox; Slow-Downs mess up their color Zone.</span></li>
      <li><span class="kid-num">3</span><span><strong>After Mekimi's turn:</strong> Flip 1 Clock card closer to sunset, then start again with Abba!</span></li>
    </ul>
    <h2>Your 4 family superpowers</h2>
    <div class="kid-helpers">
      <div class="kid-h-card">
        <img src="{assets['av_abba']}" alt="Abba" style="border:1pt solid #28578A;">
        <span><strong>Abba:</strong> Fixes red rooms alone &amp; shields his messy room.</span>
      </div>
      <div class="kid-h-card">
        <img src="{assets['av_nael']}" alt="Nael" style="border:1pt solid #1E7278;">
        <span><strong>Nael:</strong> Does Team Chores with a friend in messy rooms.</span>
      </div>
      <div class="kid-h-card">
        <img src="{assets['av_mommy']}" alt="Mommy" style="border:1pt solid #9E2A5C;">
        <span><strong>Mommy:</strong> 1 free Pick Up or Deliver each turn, even in messy rooms.</span>
      </div>
      <div class="kid-h-card">
        <img src="{assets['av_mekimi']}" alt="Mekimi" style="border:1pt solid #6A3D82;">
        <span><strong>Mekimi:</strong> Crawls straight to any room in 1 Move!</span>
      </div>
    </div>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>11</span></div>
</section>"""

    pages[12] = f"""<section class="page ref-page" data-page="12">
  <div class="page-body">
    <h1>Tabletop quick reference</h1>
    <div class="rule-box" style="margin:2pt 0 2.6pt 0;">
      <p style="font-size:5.75pt;"><strong>Turn order:</strong> Abba &rarr; Nael &rarr; Mommy &rarr; Mekimi &rarr; Clock Flip.<br>
      <strong>Each turn:</strong> 2 Actions (+ Free Handoff), then flip <strong>1 Event card</strong>.</p>
    </div>
    <div class="ref-grid">
      <div class="ref-block">
        <h2>4 Actions</h2>
        <ul>
          <li><strong>Move:</strong> 1 room straight</li>
          <li><strong>Tidy:</strong> Cluttered (1) / Blocked (2+ or Abba)</li>
          <li><strong>Mission:</strong> Team Chore (2+) or Errand (1 Pick Up, 1 Deliver)</li>
          <li><strong>Tool:</strong> Play from Toolbox (any room)</li>
        </ul>
      </div>
      <div class="ref-block">
        <h2>Events &amp; winning</h2>
        <ul>
          <li><strong>Slow-Down:</strong> Scan left to right, top to bottom: 1st Cluttered flips Blocked; else 1st Clear turns Cluttered.</li>
          <li><strong>Win instantly:</strong> All Missions done + 0 Red Blocked!</li>
          <li><strong>Lose:</strong> <em>Shabbat Begins!</em> flips first.</li>
        </ul>
      </div>
    </div>
    <h2 style="margin-top:2pt;">Room states</h2>
    <p style="font-size:5.65pt; line-height:1.19; margin-bottom:2.2pt;"><strong style="color:#2E6F4E;">Clear:</strong> Everything works. <strong style="color:#A86416;">Cluttered:</strong> Walk, Tidy (1), Handoff, Tools <em>(Team with Nael; Errands Mommy only)</em>. <strong style="color:#A62C2B;">Blocked:</strong> Walk, Handoff, Tools; unblock with 2+ Helpers or Abba <em>(Ice Coffee never fixes Blocked)</em>.</p>
    <div class="ref-zones">
      <span class="z-tag z-kitchen">{ICON_KITCHEN}Kitchen</span>
      <span class="z-tag z-downstairs">{ICON_DOWNSTAIRS}Downstairs</span>
      <span class="z-tag z-table">{ICON_TABLE}Table</span>
      <span class="z-tag z-upstairs">{ICON_UPSTAIRS}Upstairs</span>
    </div>
    <h2 style="margin-top:2pt;">Four Cooper helpers</h2>
    <ul class="ref-helpers">
      <li><img src="{assets['av_abba']}" alt="Abba"><span><strong>Abba:</strong> Unblocks Red alone; Clutter Guard cancels flips on his Cluttered room.</span></li>
      <li><img src="{assets['av_nael']}" alt="Nael"><span><strong>Nael:</strong> Shares a Cluttered room with a teammate &rarr; either finishes Team Chores.</span></li>
      <li><img src="{assets['av_mommy']}" alt="Mommy"><span><strong>Mommy:</strong> 1 free Pick Up or Deliver per turn; works in Cluttered rooms.</span></li>
      <li><img src="{assets['av_mekimi']}" alt="Mekimi"><span><strong>Mekimi:</strong> Jumps straight into any room on any Move action.</span></li>
    </ul>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>12</span></div>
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
    pages = len(re.findall(rb"/Type\s*/Page(?![sA-Za-z])", raw))
    m = re.search(rb"/MediaBox\s*\[\s*([0-9.]+)\s+([0-9.]+)\s+([0-9.]+)\s+([0-9.]+)\s*\]", raw)
    box = (float(m.group(3)) - float(m.group(1)), float(m.group(4)) - float(m.group(2))) if m else None
    return pages, box


def build_all() -> None:
    os.makedirs(PREVIEW_DIR, exist_ok=True)
    os.makedirs(BOOKLET_DIR, exist_ok=True)
    assets = load_visual_assets()
    pages = build_pages(assets)

    pocket_html = os.path.join(PREVIEW_DIR, "coop_12pp_pocket.html")
    a5_html = os.path.join(PREVIEW_DIR, "coop_12pp_a4_a5.html")
    a6_html = os.path.join(PREVIEW_DIR, "coop_12pp_a4_a6.html")

    with open(pocket_html, "w", encoding="utf-8") as f:
        f.write(build_pocket_html(pages))
    with open(a5_html, "w", encoding="utf-8") as f:
        f.write(build_a4_a5_html(pages))
    with open(a6_html, "w", encoding="utf-8") as f:
        f.write(build_a4_a6_html(pages))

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

    run_node_render(
        a5_html, PDF_A5, png_dir=PREVIEW_DIR,
        png_selector=".sheet", png_prefix="a5_sheet_",
        dsf=1.5, only_indices="0,5",
    )
    run_node_render(
        a6_html, PDF_A6, png_dir=PREVIEW_DIR,
        png_selector=".sheet", png_prefix="a6_sheet_",
        dsf=1.5, only_indices="0,5",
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
        "rules_version": "coop_12pp_editorial_visual_v3+gremlin_pending",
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

    for i in range(1, 13):
        p = os.path.join(BOOKLET_DIR, f"coop_booklet_page_{i:02d}.png")
        if not os.path.exists(p):
            errors.append(f"Missing PNG: {p}")
            continue
        im = Image.open(p)
        if im.mode != "RGB" or im.size != (825, 1125):
            errors.append(f"Bad PNG mode/size for {p}: {im.mode} {im.size}")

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
    parser = argparse.ArgumentParser(description="Build & verify the 12-page Cooperative Rulebook.")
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
