#!/usr/bin/env python3
"""Build the standalone retail 8-page Mode 2 Rulebook: The Friday Balagan Gremlin!

Outputs directly from one canonical HTML/CSS source (editorial flat tabletop style):
  1. Pocket single-page PDF (2.75" x 3.75", 8 pages) + 8 PNGs (825x1125 px RGB @ 300 DPI)
  2. A4 Fold-to-A5 Duplex PDF (297 x 210 mm landscape, 2 sheets / 4 pages, Flip on Short Edge, ZERO cutting)
  3. A4 Cut-and-Fold-to-A6 Duplex PDF (210 x 297 mm portrait, 2 sheets / 4 pages, Flip on Long Edge, 1 cut -> 2x A6)
  4. 8 WebP web-viewer pages (750x1023 px, quality 88) in public/assets/booklet/

Also supports --no-build, --update-manifest, --drive-ids-json, and --check for SSOT verification.
Mode 1 (Cooperative) files, PDFs, PNGs, WebPs, and build_coop_rulebook.py remain 100% untouched.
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
COVER_ART_SRC = os.path.join(PUBLIC_ASSETS, "cover_family.webp")
MANIFEST_PATH = os.path.join(REPO_ROOT, "SSOT_MANIFEST.json")
RENDER_SCRIPT = os.path.join(REPO_ROOT, "scripts", "render_booklet.mjs")
PREVIEW_DIR = os.path.join(tempfile.gettempdir(), "gremlin_rulebook_preview")

PDF_POCKET = os.path.join(BOOKLET_DIR, "Preparing_for_Shabbat_Gremlin_Rulebook_8pp_Pocket_2.75x3.75.pdf")
PDF_A5 = os.path.join(BOOKLET_DIR, "Preparing_for_Shabbat_Gremlin_Rulebook_8pp_A4_Fold_to_A5_Duplex.pdf")
PDF_A6 = os.path.join(BOOKLET_DIR, "Preparing_for_Shabbat_Gremlin_Rulebook_8pp_A4_Cut_and_Fold_to_A6_Duplex.pdf")

# TGC Poker Card (825x1125 @ 300 DPI) trim box removes 37.5px bleed on each edge -> 750x1050
CARD_TRIM_BOX = (37, 37, 788, 1088)

# 8-page saddle-stitch imposition: [Left | Right]
# Sheet 1 Front [8|1], Back [2|7]; Sheet 2 Front [6|3], Back [4|5]
IMPOSITION_8PP = [
    (8, 1),
    (2, 7),
    (6, 3),
    (4, 5),
]

# Crisp inline Zone icons matching printed cards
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

# Master canvas: 2.75in x 3.75in (198pt x 270pt).
# Scale factors: A5 = 2.126x, A6 = 1.503x, 300-DPI PNG = 4.167px/pt.
# Body typography sits at 5.75-5.95pt (~8.6-9.0pt A6 / ~12.2-12.7pt A5);
# minimum captions/diagram labels >= 5.1pt (~7.7pt A6 / ~10.8pt A5).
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
    padding: 0.13in 0.15in 0.11in 0.15in;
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
  /* Cover */
  .page-cover {
    padding: 0.18in 0.16in 0.16in 0.16in;
    background: #26183A;
    color: #FBFAF7;
    align-items: center;
    text-align: center;
    justify-content: space-between;
  }
  .cover-kicker {
    font-size: 5.5pt;
    font-weight: 700;
    letter-spacing: 0.14em;
    color: #F6BC47;
    text-transform: uppercase;
    margin-top: 2pt;
  }
  .cover-title {
    font-family: 'Lora', 'Bitstream Charter', Georgia, serif;
    font-size: 13.6pt;
    font-weight: 700;
    line-height: 1.08;
    color: #FFFFFF;
    border: none;
    padding: 0;
    margin: 2pt 0 2pt 0;
  }
  .cover-sub {
    font-size: 5.3pt;
    font-weight: 700;
    letter-spacing: 0.09em;
    color: #FCD37D;
    text-transform: uppercase;
    margin-bottom: 4pt;
  }
  .cover-art-wrap {
    width: 100%;
    position: relative;
    flex: 1 1 auto;
    min-height: 0;
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    margin: 2pt 0 3pt 0;
  }
  .cover-frame {
    width: 1.98in;
    height: 1.62in;
    border-radius: 7pt;
    border: 1.6pt solid #F6BC47;
    overflow: hidden;
    background: #1C1B19;
    position: relative;
  }
  .cover-frame img {
    width: 100%;
    height: 100%;
    object-fit: cover;
    object-position: 50% 60%;
    display: block;
  }
  .cover-cards-strip {
    margin-top: 4pt;
    display: flex;
    align-items: center;
    justify-content: center;
    gap: 8pt;
  }
  .cover-mini-card {
    width: 24pt;
    height: 33.6pt;
    border-radius: 2pt;
    border: 1pt solid #F6BC47;
    overflow: hidden;
    background: #FFFFFF;
  }
  .cover-mini-card img {
    width: 100%;
    height: 100%;
    object-fit: cover;
    display: block;
  }
  .cover-mini-left { transform: rotate(-7deg); }
  .cover-mini-center { transform: translateY(-1.5pt); width: 26pt; height: 36.4pt; border-color: #FFFFFF; }
  .cover-mini-right { transform: rotate(7deg); }
  .cover-pill {
    background: #F6BC47;
    color: #26183A;
    font-size: 5.5pt;
    font-weight: 700;
    letter-spacing: 0.06em;
    padding: 3.1pt 10pt;
    border-radius: 10pt;
    text-transform: uppercase;
    margin-bottom: 1pt;
  }
  .cover-foot {
    font-size: 5.0pt;
    color: #D7CBE8;
    letter-spacing: 0.03em;
  }

  /* Interior typography */
  h1, h2, h3 {
    font-family: 'Lora', 'Bitstream Charter', Georgia, serif;
    color: #1C1B19;
    margin: 0;
    line-height: 1.08;
    letter-spacing: 0;
    text-wrap: balance;
  }
  h1 {
    font-size: 8.8pt;
    font-weight: 700;
    padding-bottom: 1.4pt;
    margin-bottom: 2.0pt;
    border-bottom: 0.75pt solid rgba(38, 24, 58, 0.28);
    color: #26183A;
  }
  h2 {
    font-size: 6.4pt;
    font-weight: 700;
    margin-top: 2.4pt;
    margin-bottom: 0.9pt;
    color: #26183A;
  }
  p {
    font-size: 5.65pt;
    line-height: 1.19;
    margin: 0 0 1.6pt 0;
    color: #1C1B19;
  }
  .muted {
    color: #5C5853;
    font-size: 5.15pt;
    line-height: 1.14;
  }
  .lead {
    color: #5C5853;
    font-size: 5.3pt;
    line-height: 1.14;
    margin-bottom: 1.8pt;
  }
  .rule-box {
    border-top: 0.8pt solid #26183A;
    border-bottom: 0.8pt solid #26183A;
    background: #F4F0F7;
    padding: 2.2pt 3.2pt;
    margin: 1.9pt 0;
  }
  .rule-box-warm {
    border-top: 0.75pt solid rgba(168, 100, 22, 0.55);
    border-bottom: 0.75pt solid rgba(168, 100, 22, 0.55);
    background: #F8F3EA;
    padding: 2.0pt 3.0pt;
    margin: 1.9pt 0;
  }
  .rule-box p, .rule-box-warm p {
    margin: 0 0 1.1pt 0;
    font-size: 5.5pt;
    line-height: 1.17;
  }
  .rule-box p:last-child, .rule-box-warm p:last-child {
    margin-bottom: 0;
  }
  ul {
    margin: 0 0 1.5pt 0;
    padding-left: 8.5pt;
  }
  li {
    font-size: 5.45pt;
    line-height: 1.16;
    margin-bottom: 0.95pt;
  }
  table {
    width: 100%;
    border-collapse: collapse;
    margin: 1.2pt 0 1.6pt 0;
  }
  th, td {
    text-align: left;
    vertical-align: top;
    padding: 1.05pt 1.4pt;
    font-size: 5.15pt;
    line-height: 1.12;
    border-bottom: 0.5pt solid rgba(92, 88, 83, 0.22);
  }
  th {
    font-weight: 700;
    color: #26183A;
    border-bottom: 0.75pt solid rgba(38, 24, 58, 0.45);
    background: #EFEAF4;
  }
  .footer {
    flex: 0 0 auto;
    display: flex;
    justify-content: space-between;
    align-items: center;
    font-size: 5.05pt;
    color: #5C5853;
    border-top: 0.5pt solid rgba(92, 88, 83, 0.24);
    padding-top: 1.2pt;
    margin-top: 1.2pt;
    letter-spacing: 0.01em;
  }

  /* Zone chips & icons */
  .z-tag {
    display: inline-flex;
    align-items: center;
    gap: 1.2pt;
    padding: 0.4pt 2.2pt;
    border-radius: 1.5pt;
    color: #FFFFFF;
    font-weight: 700;
    font-size: 5.0pt;
    line-height: 1.15;
    vertical-align: middle;
  }
  .z-ico {
    width: 5.0pt;
    height: 5.0pt;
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
  .z-grem { background: #5B2C6F; }

  /* Round rhythm boxes */
  .rhythm-box {
    border: 0.65pt solid rgba(38, 24, 58, 0.28);
    border-radius: 2pt;
    background: #FFFFFF;
    padding: 2.0pt 2.8pt;
    margin: 1.5pt 0;
  }
  .rhythm-label {
    font-size: 5.1pt;
    font-weight: 700;
    text-transform: uppercase;
    letter-spacing: 0.04em;
    color: #5B2C6F;
    margin-bottom: 1.0pt;
    display: block;
  }
  .rhythm-chain {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 1.2pt;
    font-size: 5.1pt;
    font-weight: 700;
    flex-wrap: nowrap;
  }
  .rc-pill {
    padding: 1.0pt 2.0pt;
    border-radius: 1.4pt;
    background: #EFECE4;
    color: #1C1B19;
    text-align: center;
    white-space: nowrap;
  }
  .rc-grem {
    background: #5B2C6F;
    color: #FFFFFF;
    padding: 1.0pt 1.9pt;
    border-radius: 1.4pt;
  }
  .rc-clk {
    background: #252B69;
    color: #FCD37D;
    padding: 1.0pt 2.0pt;
    border-radius: 1.4pt;
  }
  .rc-arr {
    color: #5C5853;
    font-size: 5.0pt;
  }

  /* Helper portraits */
  .turn-strip {
    display: flex;
    align-items: flex-start;
    justify-content: space-between;
    gap: 2pt;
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
    width: 17pt;
    height: 17pt;
    border-radius: 50%;
    object-fit: cover;
    display: block;
    border: 0.9pt solid #26183A;
  }
  .turn-chip .t-name {
    font-size: 5.2pt;
    font-weight: 700;
    margin-top: 0.7pt;
    line-height: 1.05;
  }
  .turn-chip .t-corner {
    font-size: 4.75pt;
    color: #5C5853;
    line-height: 1.04;
  }

  /* Helper mini-grid (p.3) */
  .helper-mini-grid {
    display: grid;
    grid-template-columns: 1fr 1fr;
    gap: 1.4pt;
    margin: 0.9pt 0 1.4pt 0;
  }
  .helper-mini {
    display: flex;
    align-items: flex-start;
    gap: 2.0pt;
    border: 0.5pt solid rgba(92, 88, 83, 0.28);
    border-radius: 1.6pt;
    background: #FFFFFF;
    padding: 1.2pt 1.7pt;
  }
  .helper-mini img {
    width: 11.5pt;
    height: 11.5pt;
    border-radius: 50%;
    object-fit: cover;
    flex: 0 0 auto;
    border: 0.6pt solid #26183A;
  }
  .helper-mini div {
    font-size: 4.85pt;
    line-height: 1.09;
  }

  /* Tools strip (p.3) */
  .tools-strip {
    display: grid;
    grid-template-columns: repeat(3, 1fr);
    gap: 2.0pt;
    margin: 1.0pt 0 0.8pt 0;
  }
  .tool-card {
    border: 0.5pt solid rgba(92, 88, 83, 0.28);
    border-radius: 1.6pt;
    background: #FFFFFF;
    padding: 1.2pt 1.3pt 1.1pt 1.3pt;
    text-align: center;
  }
  .tool-card img {
    width: 18pt;
    height: 25.2pt;
    border-radius: 1.4pt;
    border: 0.45pt solid rgba(28, 27, 25, 0.25);
    display: block;
    margin: 0 auto 0.7pt auto;
  }
  .tool-card .tc-title {
    font-size: 4.85pt;
    font-weight: 700;
    line-height: 1.06;
    color: #26183A;
  }
  .tool-card .tc-desc {
    font-size: 4.65pt;
    color: #5C5853;
    line-height: 1.08;
    margin-top: 0.3pt;
  }

  /* Setup numbered list (p.4) */
  .step-list {
    list-style: none;
    padding: 0;
    margin: 1.0pt 0 0 0;
  }
  .step-list li {
    display: flex;
    align-items: flex-start;
    gap: 2.5pt;
    font-size: 5.15pt;
    line-height: 1.11;
    margin-bottom: 1.15pt;
  }
  .step-num {
    width: 8.2pt;
    height: 8.2pt;
    border-radius: 50%;
    background: #26183A;
    color: #FBFAF7;
    font-size: 5.0pt;
    font-weight: 700;
    display: inline-flex;
    align-items: center;
    justify-content: center;
    flex: 0 0 auto;
    margin-top: 0.2pt;
  }

  /* Room states strip (p.4) */
  .states-strip {
    display: grid;
    grid-template-columns: 1fr 1.24fr 1fr;
    gap: 2.0pt;
    align-items: start;
    border-top: 0.6pt solid rgba(92, 88, 83, 0.28);
    padding-top: 1.3pt;
    margin-top: 1.2pt;
  }
  .state-card {
    display: flex;
    flex-direction: column;
    align-items: center;
    text-align: center;
  }
  .state-card .img-slot {
    height: 22pt;
    display: flex;
    align-items: center;
    justify-content: center;
  }
  .state-card img.upright {
    width: 15.5pt;
    height: 21.7pt;
    border-radius: 1.4pt;
    border: 0.45pt solid rgba(28, 27, 25, 0.28);
    display: block;
  }
  .state-card img.sideways {
    width: 21.7pt;
    height: 15.5pt;
    border-radius: 1.4pt;
    border: 0.45pt solid rgba(28, 27, 25, 0.28);
    display: block;
  }
  .state-title {
    font-size: 5.0pt;
    font-weight: 700;
    margin-top: 0.6pt;
    line-height: 1.05;
  }
  .state-desc {
    font-size: 4.75pt;
    color: #5C5853;
    line-height: 1.05;
  }

  /* Gremlin card rows (p.6) */
  .gcard-row {
    display: flex;
    align-items: flex-start;
    gap: 3.2pt;
    border: 0.55pt solid rgba(92, 88, 83, 0.28);
    border-radius: 2pt;
    background: #FFFFFF;
    padding: 2.0pt 2.4pt;
    margin-bottom: 1.8pt;
  }
  .gcard-row img {
    width: 25pt;
    height: 35pt;
    border-radius: 1.6pt;
    border: 0.45pt solid rgba(28, 27, 25, 0.28);
    flex: 0 0 auto;
    display: block;
  }
  .gcard-body {
    flex: 1 1 auto;
    min-width: 0;
  }
  .gcard-body h3 {
    font-size: 5.8pt;
    font-weight: 700;
    color: #26183A;
    margin-bottom: 0.7pt;
  }
  .gcard-body p {
    font-size: 5.15pt;
    line-height: 1.13;
    margin: 0 0 0.8pt 0;
  }
  .gcard-body p:last-child { margin-bottom: 0; }

  /* Q&A compact items (p.7) */
  .qa-item {
    border-left: 1.8pt solid #5B2C6F;
    padding: 0.5pt 0 0.5pt 2.6pt;
    margin-bottom: 1.5pt;
  }
  .qa-q {
    font-size: 5.2pt;
    font-weight: 700;
    color: #26183A;
    line-height: 1.11;
  }
  .qa-a {
    font-size: 5.05pt;
    color: #1C1B19;
    line-height: 1.12;
  }

  /* Quick Reference (p.8) */
  .ref-block {
    border: 0.6pt solid rgba(38, 24, 58, 0.25);
    border-radius: 2pt;
    background: #FFFFFF;
    padding: 2.0pt 2.8pt;
    margin-bottom: 1.9pt;
  }
  .ref-block h2 {
    margin-top: 0;
    font-size: 5.95pt;
    margin-bottom: 0.8pt;
  }
  .ref-block ul {
    padding-left: 7.5pt;
    margin-bottom: 0.4pt;
  }
  .ref-block li {
    font-size: 5.15pt;
    line-height: 1.13;
    margin-bottom: 0.65pt;
  }
  .ref-helpers {
    list-style: none;
    padding: 0;
    margin: 0.8pt 0 0 0;
  }
  .ref-helpers li {
    display: flex;
    align-items: center;
    gap: 2.4pt;
    font-size: 5.15pt;
    line-height: 1.12;
    margin-bottom: 1.05pt;
  }
  .ref-helpers img {
    width: 11.5pt;
    height: 11.5pt;
    border-radius: 50%;
    object-fit: cover;
    flex: 0 0 auto;
    border: 0.6pt solid #26183A;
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


def encode_cover_photo_uri() -> str:
    im = Image.open(COVER_ART_SRC).convert("RGB")
    return _img_to_png_uri(im)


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
        "cover_photo": encode_cover_photo_uri(),
        "av_abba": encode_avatar_uri("abba"),
        "av_nael": encode_avatar_uri("nael"),
        "av_mommy": encode_avatar_uri("mommy"),
        "av_mekimi": encode_avatar_uri("mekimi"),
        "room_clear": encode_trimmed_card_uri("01_Cards_Fronts/room_05_giant_island.png", 260),
        "room_cluttered": encode_trimmed_card_uri("01_Cards_Fronts/room_05_giant_island.png", 260, rotate_cw=True),
        "room_blocked": encode_trimmed_card_uri("02_Cards_Backs/back_room_05_giant_island_BLOCKED.png", 260),
        "tool_coffee": encode_trimmed_card_uri("01_Cards_Fronts/tool_35_38_ice_coffee_boost_QTY4.png", 260),
        "tool_snack": encode_trimmed_card_uri("01_Cards_Fronts/tool_39_41_strategic_snack_summons_QTY3.png", 260),
        "tool_aviel": encode_trimmed_card_uri("01_Cards_Fronts/tool_42_44_cousin_aviel_drops_by_QTY3.png", 260),
        "slow_single": encode_trimmed_card_uri("01_Cards_Fronts/slowdown_47_fridge_tetris.png", 280),
        "slow_double": encode_trimmed_card_uri("01_Cards_Fronts/slowdown_60_bamba_trail.png", 280),
        "slow_time": encode_trimmed_card_uri("01_Cards_Fronts/slowdown_62_what_time.png", 280),
    }


def build_pages(assets: dict[str, str]) -> dict[int, str]:
    """Return mapping 1..8 -> complete <section class='page'>...</section> HTML."""
    pages: dict[int, str] = {}
    footer_brand = "The Friday Balagan Gremlin! · Bonus Mode"

    # Page 1: Standalone Retail Front Cover
    pages[1] = f"""<section class="page page-cover" data-page="1">
  <div>
    <div class="cover-kicker">Bonus Mode Rulebook</div>
    <h1 class="cover-title">The Friday<br>Balagan Gremlin!</h1>
    <div class="cover-sub">Preparing for Shabbat &middot; Cooper Family Edition</div>
  </div>
  <div class="cover-art-wrap">
    <div class="cover-frame">
      <img src="{assets['cover_photo']}" alt="Cooper Family preparing for Shabbat">
    </div>
    <div class="cover-cards-strip" aria-hidden="true">
      <div class="cover-mini-card cover-mini-left"><img src="{assets['slow_double']}" alt=""></div>
      <div class="cover-mini-card cover-mini-center"><img src="{assets['slow_time']}" alt=""></div>
      <div class="cover-mini-card cover-mini-right"><img src="{assets['room_blocked']}" alt=""></div>
    </div>
  </div>
  <div>
    <div class="cover-pill">2&ndash;5 Players &middot; Ages 6+ &middot; 15&ndash;20 Min</div>
    <div class="cover-foot" style="margin-top:3pt;">Uses the same 72 printed cards &middot; All 4 Helpers vs. 1 Gremlin</div>
  </div>
</section>"""

    # Page 2: Welcome, How to Win & Round Rhythm
    pages[2] = f"""<section class="page" data-page="2">
  <div class="page-body">
    <h1>Welcome &amp; how to win</h1>
    <p class="lead">2 to 5 players | Ages 6 and up | About 15 to 20 minutes</p>
    <p>Every room starts sideways! One mischievous player is <strong>The Balagan Gremlin</strong>, trying to pile up messes before sunset. Everyone else plays together as <strong>Team Shabbat</strong> &mdash; using all four Cooper family Helpers.</p>
    <div class="rule-box">
      <p><strong>Team Shabbat wins immediately</strong> when your <strong>14th Mission</strong> reaches the Done Pile. No extra cleanup step needed!</p>
      <p><strong>The Gremlin wins immediately</strong> on <strong>6 Red Blocked rooms</strong> (<em>Total Balagan</em>) <strong>OR</strong> when <em>Shabbat Begins!</em> flips.</p>
    </div>
    <h2>Interleaved round rhythm (starting Round 1!)</h2>
    <div class="rhythm-box" style="padding:2.2pt 2.6pt;margin:1.8pt 0;">
      <span class="rhythm-label">Every round &mdash; Helpers &amp; Gremlin take turns</span>
      <div class="rhythm-chain">
        <span class="rc-pill">Ab</span><span class="rc-arr">&rarr;</span>
        <span class="rc-grem">G</span><span class="rc-arr">&rarr;</span>
        <span class="rc-pill">Na</span><span class="rc-arr">&rarr;</span>
        <span class="rc-grem">G</span><span class="rc-arr">&rarr;</span>
        <span class="rc-pill">Mo</span><span class="rc-arr">&rarr;</span>
        <span class="rc-grem">G</span><span class="rc-arr">&rarr;</span>
        <span class="rc-pill">Me</span><span class="rc-arr">&rarr;</span>
        <span class="rc-grem">G</span><span class="rc-arr">&rarr;</span>
        <span class="rc-clk">Clk</span>
      </div>
      <p class="muted" style="margin:1.4pt 0 0 0;">The Gremlin starts with <strong>3 Slow-Down cards</strong> from Setup (no Event Deck is flipped). After each Helper, the Gremlin (<strong style="color:#5B2C6F;">G</strong>) plays <strong>1 card</strong> and draws back to 3. Flip <strong>1 Clock card</strong> after the 4th Gremlin play.</p>
    </div>
    <p class="muted" style="margin:1.4pt 0 1.8pt 0;"><em>Playing with kids or an experienced Gremlin?</em> Try the easy family dials (<strong>Gentle Gremlin</strong> or <strong>R1 Head Start</strong>) on page&nbsp;7!</p>
    <h2 style="margin-top:2.4pt;">All 4 Helpers are on Team Shabbat</h2>
    <div class="turn-strip" style="margin:1.6pt 0 1.4pt 0;">
      <div class="turn-chip"><img src="{assets['av_abba']}" alt="Abba"><span class="t-name">Abba</span><span class="t-corner">1st &middot; Top-Left</span></div>
      <div class="turn-chip"><img src="{assets['av_nael']}" alt="Nael"><span class="t-name">Nael</span><span class="t-corner">2nd &middot; Bot-Right<br>(with Mommy)</span></div>
      <div class="turn-chip"><img src="{assets['av_mommy']}" alt="Mommy"><span class="t-name">Mommy</span><span class="t-corner">3rd &middot; Bot-Right</span></div>
      <div class="turn-chip"><img src="{assets['av_mekimi']}" alt="Mekimi"><span class="t-name">Mekimi</span><span class="t-corner">4th &middot; Bot-Left</span></div>
    </div>
    <h2 style="margin-top:3.8pt;">Splitting players (4 Helpers vs. 1 Gremlin)</h2>
    <p style="font-size:5.1pt;line-height:1.15;margin:0 0 2.0pt 0;"><strong>5p:</strong> 1 Gremlin + 1 Helper each. <strong>4p:</strong> 1 Gremlin + one takes 2, two take 1. <strong>3p:</strong> 1 Gremlin + 2 each. <strong>2p:</strong> 1 Gremlin vs. 1 running all 4.</p>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>2</span></div>
</section>"""

    # Page 3: Team Shabbat's Turn & Tool Refills
    pages[3] = f"""<section class="page" data-page="3">
  <div class="page-body">
    <h1>Team Shabbat&rsquo;s turn</h1>
    <p class="lead">Take up to 2 Actions + Free Handoff anytime. <em>First game? Start on pp.&nbsp;4&ndash;5 to set up.</em></p>
    <h2 style="margin-top:1.1pt;">Actions (1 Action each unless noted; no Event flips)</h2>
    <ul style="margin-bottom:0.7pt;">
      <li style="font-size:4.68pt;line-height:1.07;margin-bottom:0.38pt;"><strong>Move:</strong> Step up, down, left, or right (not diagonal); may enter Red Blocked rooms.</li>
      <li style="font-size:4.68pt;line-height:1.07;margin-bottom:0.38pt;"><strong>Tidy:</strong> Turn the Cluttered (sideways) room you&rsquo;re in upright (Clear).</li>
      <li style="font-size:4.68pt;line-height:1.07;margin-bottom:0.38pt;"><strong>Unblock:</strong> With a teammate here (or Abba alone), flip Red Blocked to Clear (1 Action total).</li>
      <li style="font-size:4.68pt;line-height:1.07;margin-bottom:0.38pt;"><strong>Errand:</strong> Pick up/deliver in Clear Zone (Mommy: free &amp; 1-Action work in Cluttered). Unlimited carry.</li>
      <li style="font-size:4.68pt;line-height:1.07;margin-bottom:0.38pt;"><strong>Free Handoff (0 Actions):</strong> Pass/take Errands in same room (any state; works after <em>Snack Summons</em>).</li>
      <li style="font-size:4.68pt;line-height:1.07;margin-bottom:0.38pt;"><strong>Team Chore:</strong> 2+ Helpers in Clear Zone (or Cluttered with Nael) &mdash; <strong>flips 1 Tool!</strong></li>
      <li style="font-size:4.68pt;line-height:1.07;margin-bottom:0.28pt;"><strong>Use a Tool:</strong> Play any Ready Tool from anywhere on the board.</li>
    </ul>
    <p class="muted" style="margin:0 0 1.3pt 0;font-size:4.5pt;line-height:1.08;"><strong>Instant Refill:</strong> Flip a new Mission whenever an Errand is <strong>picked up</strong> OR a <strong>Team Chore is completed</strong> (keep 4 open while Deck lasts).</p>
    <h2 style="margin-top:1.7pt;">Printed Helper superpowers (all 4 active)</h2>
    <div class="helper-mini-grid" style="margin:0.7pt 0 1.4pt 0;gap:1.2pt;">
      <div class="helper-mini"><img src="{assets['av_abba']}" alt="Abba"><div><strong>Solo Cleanup &amp; Clutter Guard:</strong> Unblocks Red alone. While his room is <em>Cluttered</em>, it cannot flip Red.</div></div>
      <div class="helper-mini"><img src="{assets['av_nael']}" alt="Nael"><div><strong>Learning Tower Power:</strong> Either Helper sharing Nael&rsquo;s Cluttered room can finish a Team Chore there.</div></div>
      <div class="helper-mini"><img src="{assets['av_mommy']}" alt="Mommy"><div><strong>Errand Express:</strong> 1 free Errand pick-up/drop-off per turn. Free &amp; 1-Action Errands work in Cluttered rooms.</div></div>
      <div class="helper-mini"><img src="{assets['av_mekimi']}" alt="Mekimi"><div><strong>Turbo Crawl:</strong> Jump straight to <em>any</em> room on the board for 1 Action.</div></div>
    </div>
    <h2 style="margin-top:1.7pt;">Team Chore reward &amp; Family Toolbox</h2>
    <div class="rule-box-warm" style="padding:1.1pt 2.1pt;margin:0.7pt 0;">
      <p style="font-size:4.65pt;line-height:1.09;"><strong>Team Chore &rarr; flip 1 Tool</strong> into Toolbox (<strong>max 3 Ready</strong>; skip if full). Reshuffle Tool Discard when Tool Deck empties. <em>Errands don&rsquo;t flip Tools.</em></p>
    </div>
    <div class="tools-strip" style="margin:0.7pt 0 0 0;">
      <div class="tool-card">
        <img src="{assets['tool_coffee']}" alt="Ice Coffee Boost" style="width:15pt;height:21pt;">
        <div class="tc-title">Ice Coffee</div>
        <div class="tc-desc">Clear 1&ndash;2 Cluttered only (<strong>not</strong> Red). Tool Discard.</div>
      </div>
      <div class="tool-card">
        <img src="{assets['tool_snack']}" alt="Snack Summons" style="width:15pt;height:21pt;">
        <div class="tc-title">Snack Summons</div>
        <div class="tc-desc">Pull a teammate to your room. Tool Discard.</div>
      </div>
      <div class="tool-card">
        <img src="{assets['tool_aviel']}" alt="Cousin Aviel Drops By" style="width:15pt;height:21pt;">
        <div class="tc-title">Cousin Aviel</div>
        <div class="tc-desc">Stacks on Clock! Blocks 1 flip, then <strong>box</strong>.</div>
      </div>
    </div>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>3</span></div>
</section>"""

    # Page 4: Setup (5 Quick Steps) — faces Page 5 Table Layout!
    pages[4] = f"""<section class="page" data-page="4">
  <div class="page-body">
    <h1>Setup (5 quick steps)</h1>
    <p class="lead">Numbers 1&ndash;5 match the table layout right across the page (all 72 printed cards).</p>
    <ul class="step-list">
      <li><span class="step-num">1</span><span><strong>3&times;3 House:</strong> Shuffle 12 Rooms; deal <strong>9</strong> with ~1 in. gaps showing all 4 Zones (<em>swap if a Zone is missing</em>). Box 3 unused. <strong>Turn all 9 sideways (Cluttered).</strong> Place Abba TL, <strong>Nael &amp; Mommy together BR</strong>, Mekimi BL (TR empty).</span></li>
      <li><span class="step-num">2</span><span><strong>14 Missions:</strong> Shuffle 18 green Missions. Deal <strong>14</strong> (4 face-up row, 10 face-down deck). Box 4 unseen. Leave space for a Done Pile.</span></li>
      <li><span class="step-num">3</span><span><strong>7-Card Clock:</strong> Place <em>Shabbat Begins!</em> face-down far right, with <strong>6</strong> <em>Friday Afternoon</em> cards to its left. Box 3 unused Clocks.</span></li>
      <li><span class="step-num">4</span><span><strong>Tools (10 cards):</strong> Split 28 maroon Events into <strong>10 Tools</strong> &amp; <strong>18 Slow-Downs</strong> (no Event Deck). Keep <strong>all 3 <em>Cousin Aviels</em></strong> in! Shuffle Tools: flip <strong>2 Ready</strong> (max 3), stack <strong>8 Tool Deck</strong>, space for Tool Discard.</span></li>
      <li><span class="step-num">5</span><span><strong>Gremlin Deck (18 Slow-Downs):</strong> Shuffle all <strong>18 Slow-Downs</strong> (incl. both <em>Double Troubles</em> &amp; <em>Time Flies!</em>). <strong>Draw 3 right away</strong> into the Gremlin&rsquo;s private hand (15 left in deck).</span></li>
    </ul>
    <div class="rule-box" style="margin:1.3pt 0;padding:1.5pt 2.4pt;">
      <p style="font-size:4.9pt;line-height:1.11;"><strong>Printed card notes:</strong> Gremlin <strong>chooses</strong> which non-Blocked room in a matching Zone to hit (except <em>Double Trouble</em>&rsquo;s auto 2nd Zone). Spent reusable Tools go to <strong>Tool Discard</strong>. Clock flips once at <strong>end of round</strong>. <em>Aviel</em> boxes after blocking 1 Clock Flip.</p>
    </div>
    <h2 style="margin-top:1.3pt;">Three room states (all 9 start sideways!)</h2>
    <div class="states-strip">
      <div class="state-card">
        <div class="img-slot"><img class="upright" src="{assets['room_clear']}" alt="Clear room upright"></div>
        <span class="state-title" style="color:#2E6F4E;">Clear (upright)</span>
        <span class="state-desc">Ready for Missions.</span>
      </div>
      <div class="state-card">
        <div class="img-slot"><img class="sideways" src="{assets['room_cluttered']}" alt="Cluttered room sideways"></div>
        <span class="state-title" style="color:#A86416;">Cluttered (sideways)</span>
        <span class="state-desc">All 9 start here!</span>
      </div>
      <div class="state-card">
        <div class="img-slot"><img class="upright" src="{assets['room_blocked']}" alt="Blocked room red back"></div>
        <span class="state-title" style="color:#A62C2B;">Blocked (red back)</span>
        <span class="state-desc">6 Red = Gremlin wins!</span>
      </div>
    </div>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>4</span></div>
</section>"""

    # Page 5: Full-page Vector Table Layout Diagram (matches 1-5 on Page 4!)
    pages[5] = f"""<section class="page" data-page="5">
  <div class="page-body">
    <h1>Table layout</h1>
    <p class="lead">Numbers 1&ndash;5 match setup on page 4 (shown at start of Round 1).</p>
    <svg viewBox="0 0 173 176" width="100%" style="display:block;">
      <!-- 3. SHABBAT CLOCK (7 cards) -->
      <circle cx="5.2" cy="5.5" r="4.5" fill="#26183A"/>
      <text x="5.2" y="7.3" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">3</text>
      <text x="12" y="7.4" font-size="5.3" font-weight="700" fill="#1C1B19" font-family="DM Sans, sans-serif">SHABBAT CLOCK (7 face-down, flip left to right)</text>
      <g transform="translate(1, 11.5)">
        <rect x="0" y="0" width="19.5" height="15" rx="1.5" fill="#252B69" stroke="#D99B26" stroke-width="0.65"/>
        <text x="9.75" y="9.3" font-size="4.7" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">Fri 1</text>
        <rect x="21.7" y="0" width="19.5" height="15" rx="1.5" fill="#252B69" stroke="#D99B26" stroke-width="0.65"/>
        <text x="31.45" y="9.3" font-size="4.7" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">Fri 2</text>
        <rect x="43.4" y="0" width="19.5" height="15" rx="1.5" fill="#252B69" stroke="#D99B26" stroke-width="0.65"/>
        <text x="53.15" y="9.3" font-size="4.7" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">Fri 3</text>
        <rect x="65.1" y="0" width="19.5" height="15" rx="1.5" fill="#252B69" stroke="#D99B26" stroke-width="0.65"/>
        <text x="74.85" y="9.3" font-size="4.7" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">Fri 4</text>
        <rect x="86.8" y="0" width="19.5" height="15" rx="1.5" fill="#252B69" stroke="#D99B26" stroke-width="0.65"/>
        <text x="96.55" y="9.3" font-size="4.7" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">Fri 5</text>
        <rect x="108.5" y="0" width="19.5" height="15" rx="1.5" fill="#252B69" stroke="#D99B26" stroke-width="0.65"/>
        <text x="118.25" y="9.3" font-size="4.7" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">Fri 6</text>
        <rect x="131.0" y="0" width="39.5" height="15" rx="1.5" fill="#252B69" stroke="#E06A3B" stroke-width="1.05"/>
        <text x="150.75" y="6.6" font-size="4.9" font-weight="700" text-anchor="middle" fill="#FCD37D" font-family="DM Sans, sans-serif">Shabbat</text>
        <text x="150.75" y="12.6" font-size="4.9" font-weight="700" text-anchor="middle" fill="#FCD37D" font-family="DM Sans, sans-serif">Begins!</text>
      </g>

      <!-- 2. MISSIONS (Left Column) -->
      <circle cx="5.2" cy="34.5" r="4.5" fill="#26183A"/>
      <text x="5.2" y="36.3" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">2</text>
      <text x="11.5" y="36.3" font-size="5.2" font-weight="700" fill="#1C1B19" font-family="DM Sans, sans-serif">14 MISSIONS</text>
      <g transform="translate(1, 41)">
        <rect x="0" y="0" width="44" height="14.5" rx="1.4" fill="#E8F1E8" stroke="#2E6F4E" stroke-width="0.7"/>
        <text x="22" y="9.1" font-size="5.0" font-weight="700" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Face-up 1</text>
        <rect x="0" y="16.5" width="44" height="14.5" rx="1.4" fill="#E8F1E8" stroke="#2E6F4E" stroke-width="0.7"/>
        <text x="22" y="25.6" font-size="5.0" font-weight="700" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Face-up 2</text>
        <rect x="0" y="33" width="44" height="14.5" rx="1.4" fill="#E8F1E8" stroke="#2E6F4E" stroke-width="0.7"/>
        <text x="22" y="42.1" font-size="5.0" font-weight="700" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Face-up 3</text>
        <rect x="0" y="49.5" width="44" height="14.5" rx="1.4" fill="#E8F1E8" stroke="#2E6F4E" stroke-width="0.7"/>
        <text x="22" y="58.6" font-size="5.0" font-weight="700" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Face-up 4</text>
        <rect x="0" y="67" width="21" height="20" rx="1.4" fill="#2E6F4E"/>
        <text x="10.5" y="76" font-size="4.8" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">Deck</text>
        <text x="10.5" y="82" font-size="5.0" font-weight="700" text-anchor="middle" fill="#FCD37D" font-family="DM Sans, sans-serif">(10)</text>
        <rect x="23" y="67" width="21" height="20" rx="1.4" fill="#F4F1EA" stroke="#2E6F4E" stroke-width="0.7" stroke-dasharray="1.8,1.2"/>
        <text x="33.5" y="76" font-size="4.8" font-weight="700" text-anchor="middle" fill="#2E6F4E" font-family="DM Sans, sans-serif">Done</text>
        <text x="33.5" y="82" font-size="4.5" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">0/14</text>
      </g>

      <!-- 1. 3x3 HOUSE (ALL 9 SIDEWAYS! NAEL + MOMMY TOGETHER BR!) -->
      <circle cx="56.5" cy="34.5" r="4.5" fill="#26183A"/>
      <text x="56.5" y="36.3" font-size="5.2" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">1</text>
      <text x="63" y="36.3" font-size="5.2" font-weight="700" fill="#1C1B19" font-family="DM Sans, sans-serif">3&times;3 HOUSE &mdash; ALL 9 SIDEWAYS</text>
      <rect x="52" y="40.5" width="119.5" height="87.5" rx="3" fill="#F4EFE6" stroke="#C8BEA9" stroke-width="0.7"/>

      <!-- Row 1 (sideways cards) -->
      <rect x="56.5" y="46" width="33.5" height="22" rx="1.8" fill="#FFF8EE" stroke="#A86416" stroke-width="0.85"/>
      <text x="73.2" y="54.2" font-size="4.5" text-anchor="middle" fill="#A86416" font-family="DM Sans, sans-serif">sideways</text>
      <rect x="61.5" y="57.2" width="23.5" height="8.2" rx="4" fill="#28578A"/>
      <text x="73.2" y="63.1" font-size="4.8" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">Abba</text>

      <rect x="95" y="46" width="33.5" height="22" rx="1.8" fill="#FFF8EE" stroke="#A86416" stroke-width="0.85"/>
      <text x="111.7" y="58.6" font-size="4.6" text-anchor="middle" fill="#A86416" font-family="DM Sans, sans-serif">Cluttered</text>

      <rect x="133.5" y="46" width="33.5" height="22" rx="1.8" fill="#FFF8EE" stroke="#A86416" stroke-width="0.85"/>
      <text x="150.2" y="58.6" font-size="4.6" text-anchor="middle" fill="#A86416" font-family="DM Sans, sans-serif">Cluttered</text>

      <!-- Row 2 (sideways cards) -->
      <rect x="56.5" y="73" width="33.5" height="22" rx="1.8" fill="#FFF8EE" stroke="#A86416" stroke-width="0.85"/>
      <text x="73.2" y="85.6" font-size="4.6" text-anchor="middle" fill="#A86416" font-family="DM Sans, sans-serif">Cluttered</text>
      <rect x="95" y="73" width="33.5" height="22" rx="1.8" fill="#FFF8EE" stroke="#A86416" stroke-width="0.85"/>
      <text x="111.7" y="85.6" font-size="4.6" text-anchor="middle" fill="#A86416" font-family="DM Sans, sans-serif">Cluttered</text>
      <rect x="133.5" y="73" width="33.5" height="22" rx="1.8" fill="#FFF8EE" stroke="#A86416" stroke-width="0.85"/>
      <text x="150.2" y="85.6" font-size="4.6" text-anchor="middle" fill="#A86416" font-family="DM Sans, sans-serif">Cluttered</text>

      <!-- Row 3 (sideways cards) -->
      <rect x="56.5" y="100" width="33.5" height="22" rx="1.8" fill="#FFF8EE" stroke="#A86416" stroke-width="0.85"/>
      <text x="73.2" y="108.2" font-size="4.5" text-anchor="middle" fill="#A86416" font-family="DM Sans, sans-serif">sideways</text>
      <rect x="60.2" y="111.2" width="26" height="8.2" rx="4" fill="#6A3D82"/>
      <text x="73.2" y="117.1" font-size="4.8" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">Mekimi</text>

      <rect x="95" y="100" width="33.5" height="22" rx="1.8" fill="#FFF8EE" stroke="#A86416" stroke-width="0.85"/>
      <text x="111.7" y="112.6" font-size="4.6" text-anchor="middle" fill="#A86416" font-family="DM Sans, sans-serif">Cluttered</text>

      <rect x="133.5" y="100" width="33.5" height="22" rx="1.8" fill="#FFF8EE" stroke="#A86416" stroke-width="0.85"/>
      <rect x="137.5" y="102.0" width="25.5" height="8.0" rx="4" fill="#1E7278"/>
      <text x="150.2" y="107.7" font-size="4.7" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">Nael</text>
      <rect x="137.2" y="111.5" width="26" height="8.0" rx="4" fill="#C45A1A"/>
      <text x="150.2" y="117.2" font-size="4.7" font-weight="700" text-anchor="middle" fill="#FFFFFF" font-family="DM Sans, sans-serif">Mommy</text>

      <!-- Bottom Split: 4. TOOLBOX (3 Ready slots) & 5. GREMLIN AREA -->
      <!-- 4. Family Toolbox -->
      <rect x="1" y="133" width="84" height="41" rx="2.5" fill="#FDF8EE" stroke="#A86416" stroke-width="0.7"/>
      <circle cx="8" cy="140" r="4.3" fill="#26183A"/>
      <text x="8" y="141.7" font-size="5.0" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">4</text>
      <text x="14.2" y="141.8" font-size="4.55" font-weight="700" fill="#1C1B19" font-family="DM Sans, sans-serif">FAMILY TOOLBOX (max 3)</text>
      <rect x="3.5" y="147" width="14.2" height="22" rx="1.3" fill="#FFFFFF" stroke="#2E6F4E" stroke-width="0.65"/>
      <text x="10.6" y="156.8" font-size="4.0" font-weight="700" text-anchor="middle" fill="#2E6F4E" font-family="DM Sans, sans-serif">Tool</text>
      <text x="10.6" y="162.4" font-size="3.9" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Up 1</text>
      <rect x="19.2" y="147" width="14.2" height="22" rx="1.3" fill="#FFFFFF" stroke="#2E6F4E" stroke-width="0.65"/>
      <text x="26.3" y="156.8" font-size="4.0" font-weight="700" text-anchor="middle" fill="#2E6F4E" font-family="DM Sans, sans-serif">Tool</text>
      <text x="26.3" y="162.4" font-size="3.9" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Up 2</text>
      <rect x="34.9" y="147" width="14.2" height="22" rx="1.3" fill="#F8F5EE" stroke="#2E6F4E" stroke-width="0.6" stroke-dasharray="1.5,1.0"/>
      <text x="42.0" y="156.8" font-size="3.8" font-weight="700" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Open</text>
      <text x="42.0" y="162.4" font-size="3.7" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">Slot 3</text>
      <rect x="51.1" y="147" width="15.2" height="22" rx="1.3" fill="#6F2E2F"/>
      <text x="58.7" y="156.8" font-size="4.0" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">Deck</text>
      <text x="58.7" y="162.5" font-size="4.5" font-weight="700" text-anchor="middle" fill="#FCD37D" font-family="DM Sans, sans-serif">(8)</text>
      <rect x="67.8" y="147" width="14.7" height="22" rx="1.3" fill="#F4F1EA" stroke="#6F2E2F" stroke-width="0.65" stroke-dasharray="1.5,1.0"/>
      <text x="75.15" y="156.8" font-size="3.9" font-weight="700" text-anchor="middle" fill="#6F2E2F" font-family="DM Sans, sans-serif">Disc.</text>
      <text x="75.15" y="162.5" font-size="3.9" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">(0)</text>

      <!-- 5. Gremlin Area -->
      <rect x="88" y="133" width="83.5" height="41" rx="2.5" fill="#F4EFF8" stroke="#5B2C6F" stroke-width="0.7"/>
      <circle cx="95" cy="140" r="4.3" fill="#26183A"/>
      <text x="95" y="141.7" font-size="5.0" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">5</text>
      <text x="101.5" y="141.8" font-size="5.0" font-weight="700" fill="#26183A" font-family="DM Sans, sans-serif">GREMLIN AREA</text>
      <rect x="91" y="147" width="18" height="22" rx="1.4" fill="#5B2C6F"/>
      <text x="100" y="156.5" font-size="4.3" font-weight="700" text-anchor="middle" fill="#FBFAF7" font-family="DM Sans, sans-serif">Deck</text>
      <text x="100" y="162.5" font-size="4.7" font-weight="700" text-anchor="middle" fill="#FCD37D" font-family="DM Sans, sans-serif">(15)</text>
      <rect x="111.5" y="147" width="38.5" height="22" rx="1.4" fill="#FFFFFF" stroke="#5B2C6F" stroke-width="0.7" stroke-dasharray="1.8,1.1"/>
      <text x="130.7" y="155.5" font-size="4.2" font-weight="700" text-anchor="middle" fill="#5B2C6F" font-family="DM Sans, sans-serif">Private Hand</text>
      <text x="130.7" y="161.2" font-size="4.0" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">3 cards (R1+)</text>
      <rect x="152.5" y="147" width="15.5" height="22" rx="1.4" fill="#F4F1EA" stroke="#5B2C6F" stroke-width="0.65" stroke-dasharray="1.6,1.1"/>
      <text x="160.2" y="157" font-size="4.0" font-weight="700" text-anchor="middle" fill="#5B2C6F" font-family="DM Sans, sans-serif">Disc.</text>
      <text x="160.2" y="162.5" font-size="3.9" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">(0)</text>
    </svg>
    <p class="muted" style="margin-top:2.0pt;text-align:center;"><strong>Reminder:</strong> Keep each Helper card in front of its player to hold carried Errands. No Event Deck is used. Multiple <em>Cousin Aviels</em> stack on consecutive Clock cards.</p>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>5</span></div>
</section>"""

    # Page 6: The Gremlin's Turn & Card Powers (real card art + Double Trouble scan diagram)
    pages[6] = f"""<section class="page" data-page="6">
  <div class="page-body">
    <h1>The Gremlin&rsquo;s turn</h1>
    <p class="lead">Starting <strong>Round 1</strong>, play <strong>1 card</strong> from your 3-card hand after each Helper&rsquo;s turn, then <strong>immediately draw back to 3</strong>.</p>
    <div class="gcard-row" style="padding:1.7pt 2.2pt;margin-bottom:1.4pt;">
      <img src="{assets['slow_single']}" alt="Single-Zone Slow-Down" style="width:23.5pt;height:33pt;">
      <div class="gcard-body">
        <h3>1. Single-Zone Slow-Down (15 cards)</h3>
        <p><strong>You choose</strong> <em>any</em> non-Blocked room in the card&rsquo;s Zone:</p>
        <p>&bull; <strong>Clear &rarr;</strong> turn sideways (Cluttered).<br>&bull; <strong>Cluttered &rarr;</strong> flip to <strong>Red Blocked</strong>! <em>(Canceled if Abba stands there.)</em></p>
        <p class="muted">Place in the Gremlin Discard Pile.</p>
      </div>
    </div>
    <div class="gcard-row" style="padding:1.7pt 2.2pt;margin-bottom:1.4pt;">
      <img src="{assets['slow_double']}" alt="Double Trouble card" style="width:23.5pt;height:33pt;">
      <div class="gcard-body">
        <h3>2. Double Trouble (2 cards)</h3>
        <p>Hits <strong>both</strong> printed Zones in two quick steps:</p>
        <svg viewBox="0 0 146 34" width="100%" style="display:block;margin:0.9pt 0;">
          <rect x="0.8" y="0.8" width="60" height="32.4" rx="2.1" fill="#F4EFF8" stroke="#5B2C6F" stroke-width="0.7"/>
          <text x="30.8" y="8.8" font-size="4.7" font-weight="700" text-anchor="middle" fill="#26183A" font-family="DM Sans, sans-serif">STEP 1: YOU PICK</text>
          <text x="30.8" y="16.4" font-size="4.15" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Any non-Blocked room</text>
          <text x="30.8" y="22.4" font-size="4.15" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">in either Zone</text>
          <text x="30.8" y="28.6" font-size="3.35" text-anchor="middle" fill="#5C5853" font-family="DM Sans, sans-serif">(may pick Abba&rsquo;s Cluttered)</text>
          <path d="M63.5 17.0 L72.0 17.0 M69.0 13.6 L72.5 17.0 L69.0 20.4" stroke="#5B2C6F" stroke-width="1.2" fill="none" stroke-linecap="round" stroke-linejoin="round"/>
          <rect x="75.2" y="0.8" width="70.0" height="32.4" rx="2.1" fill="#FFF8EE" stroke="#A86416" stroke-width="0.7"/>
          <text x="110.2" y="8.8" font-size="4.7" font-weight="700" text-anchor="middle" fill="#A86416" font-family="DM Sans, sans-serif">STEP 2: AUTO-SCAN</text>
          <text x="110.2" y="16.2" font-size="3.55" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">Other Zone: left&rarr;right, top&rarr;bottom</text>
          <text x="110.2" y="22.3" font-size="3.5" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">1st Cluttered &rarr; Red (Abba cancels),</text>
          <text x="110.2" y="28.5" font-size="3.85" text-anchor="middle" fill="#1C1B19" font-family="DM Sans, sans-serif">else 1st Clear &rarr; Sideways</text>
        </svg>
        <p class="muted" style="font-size:4.55pt;line-height:1.09;">Abba stops the scan on his Cluttered room (no skip past). Skip Step&nbsp;2 if the other Zone is all Red Blocked. Discard.</p>
      </div>
    </div>
    <div class="gcard-row" style="padding:1.7pt 2.2pt;margin-bottom:1.3pt;">
      <img src="{assets['slow_time']}" alt="Time Flies card" style="width:23.5pt;height:33pt;">
      <div class="gcard-body">
        <h3>3. Time Flies! (1 card)</h3>
        <p style="font-size:4.85pt;"><em>&ldquo;Wait&mdash;Shabbat Is at WHAT Time?!&rdquo;</em></p>
        <p style="font-size:4.85pt;line-height:1.11;"><strong>1.</strong> Flip <strong>1 extra Clock card</strong> <em>(in addition to end-of-round flip; Aviel blocks; Shabbat Begins! wins!)</em>.<br><strong>2.</strong> Hit any non-Blocked <strong>Kitchen</strong> room <em>(Abba cancels if Cluttered)</em>.<br><strong>3.</strong> <strong>Return to the box</strong> (one-time card).</p>
      </div>
    </div>
    <div class="rule-box-warm" style="margin-top:0.9pt;padding:1.3pt 2.3pt;">
      <p style="font-size:4.7pt;line-height:1.1;"><strong>All-Blocked Zone?</strong> Discard a Slow-Down or <em>Double Trouble</em> with no room hit if all its Zone(s) are Red Blocked. (<em>Time Flies!</em> still flips the Clock and returns to the box.) <strong>Empty deck?</strong> Shuffle Gremlin Discard.</p>
    </div>
    <p class="muted" style="text-align:center;font-size:4.65pt;line-height:1.11;margin-top:1.0pt;"><strong>Instant Total Balagan:</strong> The <strong>6th Red Blocked room</strong> (even mid-card) wins right away! No Gremlin pawn moves on the tabletop.</p>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>6</span></div>
</section>"""

    # Page 7: Family Table Matchup Dials & Tricky Moments Q&A
    pages[7] = f"""<section class="page" data-page="7">
  <div class="page-body">
    <h1>Matchup dials &amp; tricky moments</h1>
    <p class="lead" style="margin-bottom:1.1pt;">Same <strong>7 Clocks</strong> &amp; <strong>all 9 Cluttered</strong> &mdash; tweak only rhythm, R1 start, or Missions.</p>
    <table style="margin:0.8pt 0 1.0pt 0;">
      <thead>
        <tr>
          <th style="width:27%;padding:0.8pt 1.2pt;">Dial Setting</th>
          <th style="width:23%;padding:0.8pt 1.2pt;">Best Match</th>
          <th style="padding:0.8pt 1.2pt;">How It Works</th>
        </tr>
      </thead>
      <tbody>
        <tr>
          <td style="padding:0.75pt 1.2pt;"><strong>Standard</strong> <span class="muted">(Default)</span></td>
          <td style="padding:0.75pt 1.2pt;">Even match</td>
          <td style="padding:0.75pt 1.2pt;"><strong>14 Missions</strong> &middot; <strong>4</strong>/rd from R1 &middot; <strong>6 Red</strong> wins</td>
        </tr>
        <tr>
          <td style="padding:0.75pt 1.2pt;"><strong>Gentle Gremlin</strong></td>
          <td style="padding:0.75pt 1.2pt;">Parent vs. Family</td>
          <td style="padding:0.75pt 1.2pt;"><strong>14 Missions</strong> &middot; <strong>Skips Abba</strong> (3/rd) &middot; <strong>6 Red</strong> wins</td>
        </tr>
        <tr>
          <td style="padding:0.75pt 1.2pt;"><strong>R1 Head Start</strong></td>
          <td style="padding:0.75pt 1.2pt;">Easier family night</td>
          <td style="padding:0.75pt 1.2pt;"><strong>14 Missions</strong> &middot; <strong>Skip Setup draw &amp; R1</strong> (draw 3 end R1, even if <em>Aviel</em> blocks; 4/rd R2+) &middot; <strong>6 Red</strong></td>
        </tr>
        <tr>
          <td style="padding:0.75pt 1.2pt;"><strong>Kids Mode</strong></td>
          <td style="padding:0.75pt 1.2pt;">Parent vs. young kids</td>
          <td style="padding:0.75pt 1.2pt;"><strong>14 Missions</strong> &middot; After <strong>Nael &amp; Mekimi</strong> (2/rd) &middot; <strong>6 Red</strong></td>
        </tr>
        <tr>
          <td style="padding:0.75pt 1.2pt;"><strong>Kid Gremlin</strong></td>
          <td style="padding:0.75pt 1.2pt;">Kid as Gremlin</td>
          <td style="padding:0.75pt 1.2pt;"><strong>15 Missions</strong> (11 deck, 3 boxed) &middot; 4/rd R1+ &middot; <strong>6 Red</strong></td>
        </tr>
      </tbody>
    </table>
    <p class="muted" style="margin:0.3pt 0 1.0pt 0;font-size:4.55pt;"><em>Ultra-Hard Challenge?</em> Lower Total Balagan to <strong>5 Red Blocked</strong> (very tough!).</p>
    <h2 style="margin-top:0.8pt;margin-bottom:0.7pt;">Tricky moments Q&amp;A</h2>
    <div class="qa-item" style="margin-bottom:1.0pt;padding:0.35pt 0 0.35pt 2.4pt;">
      <div class="qa-q" style="font-size:4.95pt;line-height:1.08;">Do we need 0 Red Blocked rooms to win on Mission 14?</div>
      <div class="qa-a" style="font-size:4.8pt;line-height:1.09;">No! Team Shabbat wins <strong>immediately</strong> when the <strong>14th Mission</strong> reaches the Done Pile &mdash; even if Red rooms remain.</div>
    </div>
    <div class="qa-item" style="margin-bottom:1.0pt;padding:0.35pt 0 0.35pt 2.4pt;">
      <div class="qa-q" style="font-size:4.95pt;line-height:1.08;">Does Abba block a Clear room from turning sideways?</div>
      <div class="qa-a" style="font-size:4.8pt;line-height:1.09;">No. Abba&rsquo;s <em>Clutter Guard</em> only stops a <strong>Cluttered</strong> room from flipping Red Blocked. A Clear room still turns sideways.</div>
    </div>
    <div class="qa-item" style="margin-bottom:1.0pt;padding:0.35pt 0 0.35pt 2.4pt;">
      <div class="qa-q" style="font-size:4.95pt;line-height:1.08;">When does the Gremlin draw back to 3 cards?</div>
      <div class="qa-a" style="font-size:4.8pt;line-height:1.09;"><strong>Immediately after every card played</strong> (not at round end), so the Gremlin always holds 3 choices.</div>
    </div>
    <div class="qa-item" style="margin-bottom:1.0pt;padding:0.35pt 0 0.35pt 2.4pt;">
      <div class="qa-q" style="font-size:4.95pt;line-height:1.08;">Can Ice Coffee Boost clear a Red Blocked room?</div>
      <div class="qa-a" style="font-size:4.8pt;line-height:1.09;">No &mdash; as printed, it clears 1 or 2 <strong>Cluttered (sideways)</strong> rooms anywhere and never affects Red Blocked rooms.</div>
    </div>
    <div class="qa-item" style="margin-bottom:0;padding:0.35pt 0 0.35pt 2.4pt;">
      <div class="qa-q" style="font-size:4.95pt;line-height:1.08;">How do Cousin Aviel shields stack with Clock flips &amp; Time Flies!?</div>
      <div class="qa-a" style="font-size:4.8pt;line-height:1.09;">Stack multiple <em>Aviels</em> on consecutive Clock cards. Each blocks 1 upcoming flip (round end or <em>Time Flies!</em>) &mdash; always pop the leftmost shield before any Clock flips, then return <em>Time Flies!</em> to the box after Kitchen.</div>
    </div>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>7</span></div>
</section>"""

    # Page 8: Back Cover Tabletop Quick Reference
    pages[8] = f"""<section class="page" data-page="8">
  <div class="page-body">
    <h1>Tabletop quick reference</h1>
    <div class="rule-box" style="margin:0.6pt 0 1.2pt 0;padding:1.6pt 2.6pt;">
      <p style="font-size:5.05pt;line-height:1.12;margin-bottom:0.6pt;"><strong>Team wins immediately:</strong> 14th Mission done (any Red count).</p>
      <p style="font-size:5.05pt;line-height:1.12;"><strong>Gremlin wins immediately:</strong> 6 Red Blocked <strong>OR</strong> <em>Shabbat Begins!</em> flips.</p>
    </div>
    <div class="ref-block" style="padding:1.5pt 2.4pt;margin-bottom:1.25pt;">
      <h2 style="font-size:5.5pt;margin-bottom:0.55pt;">Setup &amp; round order (7 Clocks &middot; all 9 sideways)</h2>
      <ul style="margin-bottom:0.15pt;">
        <li style="font-size:4.72pt;line-height:1.08;margin-bottom:0.38pt;"><strong>Start:</strong> Abba TL, <strong>Nael &amp; Mommy BR</strong>, Mekimi BL. 14 Missions (4 row, 10 deck). 2 Ready Tools (max 3). Gremlin draws <strong>3 cards</strong>.</li>
        <li style="font-size:4.72pt;line-height:1.08;margin-bottom:0;"><strong>Round 1+:</strong> Abba &rarr; <strong>G</strong> &rarr; Nael &rarr; <strong>G</strong> &rarr; Mommy &rarr; <strong>G</strong> &rarr; Mekimi &rarr; <strong>G</strong>, then Flip Clock.</li>
      </ul>
    </div>
    <div class="ref-block" style="padding:1.5pt 2.4pt;margin-bottom:1.25pt;">
      <h2 style="font-size:5.5pt;margin-bottom:0.55pt;">Team Shabbat (2 Actions + Free Handoff, same room)</h2>
      <ul class="ref-helpers" style="margin:0.45pt 0 0 0;">
        <li style="font-size:4.72pt;line-height:1.07;margin-bottom:0.6pt;"><img src="{assets['av_abba']}" alt="Abba" style="width:10.5pt;height:10.5pt;"><span><strong>Abba:</strong> Unblocks Red alone. Clutter Guard stops Red flip.</span></li>
        <li style="font-size:4.72pt;line-height:1.07;margin-bottom:0.6pt;"><img src="{assets['av_nael']}" alt="Nael" style="width:10.5pt;height:10.5pt;"><span><strong>Nael:</strong> Team Chores work in Nael&rsquo;s Cluttered room too.</span></li>
        <li style="font-size:4.72pt;line-height:1.07;margin-bottom:0.6pt;"><img src="{assets['av_mommy']}" alt="Mommy" style="width:10.5pt;height:10.5pt;"><span><strong>Mommy:</strong> 1 free Errand/turn (free &amp; 1-Action in Cluttered).</span></li>
        <li style="font-size:4.72pt;line-height:1.07;margin-bottom:0.45pt;"><img src="{assets['av_mekimi']}" alt="Mekimi" style="width:10.5pt;height:10.5pt;"><span><strong>Mekimi:</strong> Turbo Crawl to any room for 1 Action.</span></li>
      </ul>
      <p class="muted" style="margin:0.5pt 0 0 0;font-size:4.45pt;line-height:1.08;"><strong>Team Chore &rarr;</strong> Flip 1 Tool (max 3; reshuffle Tool Discard). Refill row on <em>Errand pick-up &amp; Team Chore done</em>. Free Handoff: any state. <em>Ice Coffee</em> = Cluttered only. <em>Aviel</em> stacks (leftmost pops first), then box.</p>
    </div>
    <div class="ref-block" style="padding:1.5pt 2.4pt;margin-bottom:1.25pt;">
      <h2 style="font-size:5.5pt;margin-bottom:0.55pt;">Gremlin turn (1 card, refill to 3 right away)</h2>
      <ul style="margin-bottom:0.15pt;">
        <li style="font-size:4.68pt;line-height:1.07;margin-bottom:0.35pt;"><strong>Single-Zone:</strong> Pick any non-Blocked room in Zone &rarr; discard.</li>
        <li style="font-size:4.68pt;line-height:1.07;margin-bottom:0.35pt;"><strong>Double Trouble:</strong> Pick 1st Zone; auto-scan 2nd (left&rarr;right, top&rarr;bottom: 1st Cluttered, else 1st Clear; stops at Abba if Cluttered; skip if all Red) &rarr; discard.</li>
        <li style="font-size:4.68pt;line-height:1.07;margin-bottom:0.35pt;"><strong>Time Flies!:</strong> +1 extra Clock Flip, hit Kitchen (if open; Abba cancels if Cluttered), box.</li>
        <li style="font-size:4.68pt;line-height:1.07;margin-bottom:0;"><strong>All Blocked:</strong> Discard, no room hit <em>(Time Flies! still flips &amp; boxes)</em>.</li>
      </ul>
    </div>
    <div class="ref-block" style="padding:1.4pt 2.4pt;margin-bottom:0;">
      <h2 style="font-size:5.4pt;margin-bottom:0.4pt;">Matchup dials (same 7 Clocks &amp; 6 Red)</h2>
      <p style="font-size:4.55pt;line-height:1.12;margin:0;">
        <strong>Standard:</strong> 14 Missions, 4/rd R1+ &middot;
        <strong>Gentle:</strong> 14, skip Abba (3) &middot;
        <strong>R1 Head Start:</strong> 14, skip Setup draw &amp; R1 &middot;
        <strong>Kids:</strong> 14, Nael &amp; Mekimi only (2) &middot;
        <strong>Kid Gremlin:</strong> 15, 4/rd R1+.
      </p>
    </div>
  </div>
  <div class="footer"><span>{footer_brand}</span><span>8</span></div>
</section>"""

    return pages


def build_pocket_html(pages: dict[int, str]) -> str:
    body = "\n".join(pages[i] for i in range(1, 9))
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>The Friday Balagan Gremlin! — Bonus Mode Rulebook (8pp Pocket 2.75x3.75)</title>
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
    """Place a scaled 2.75x3.75in page centered vertically inside an A5 or A6 panel."""
    scaled_h_mm = 95.25 * scale
    top_offset_mm = max(0.0, (panel_h_mm - scaled_h_mm) / 2.0)
    bg_cls = "panel panel-cover" if page_num == 1 else "panel"
    return (
        f'<div class="{bg_cls}" style="width:{panel_w_mm:.3f}mm;height:{panel_h_mm:.3f}mm;">'
        f'<div class="scaler" style="top:{top_offset_mm:.3f}mm;transform:scale({scale:.6f});">'
        f"{page_html}"
        f"</div></div>"
    )


def build_a4_a5_html(pages: dict[int, str]) -> str:
    """2 landscape A4 sheets (4 PDF pages): Flip on Short Edge, fold in half (ZERO cutting)."""
    scale = 148.5 / 69.85
    sheets = []
    for idx, (left_p, right_p) in enumerate(IMPOSITION_8PP, start=1):
        left_html = wrap_panel_content(left_p, pages[left_p], 148.5, 210.0, scale)
        right_html = wrap_panel_content(right_p, pages[right_p], 148.5, 210.0, scale)
        sheets.append(f"""<div class="sheet" data-sheet="{idx}">
  {left_html}
  {right_html}
  <div class="fold-tick" style="top:0;"></div>
  <div class="fold-tick" style="bottom:0;"></div>
</div>""")
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>The Friday Balagan Gremlin! — 8pp Rulebook (A4 Fold-to-A5 Duplex)</title>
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
    background: #26183A;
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
    border-left: 0.45pt solid rgba(92, 88, 83, 0.42);
    pointer-events: none;
  }}
</style>
</head>
<body>
{"".join(sheets)}
</body>
</html>
"""


def build_a4_a6_html(pages: dict[int, str]) -> str:
    """2 portrait A4 sheets (4 PDF pages): Flip on Long Edge, cut horizontally at 148.5mm -> 2x A6."""
    scale = 105.0 / 69.85
    sheets = []
    for idx, (left_p, right_p) in enumerate(IMPOSITION_8PP, start=1):
        left_html = wrap_panel_content(left_p, pages[left_p], 105.0, 148.5, scale)
        right_html = wrap_panel_content(right_p, pages[right_p], 105.0, 148.5, scale)
        sheets.append(f"""<div class="sheet" data-sheet="{idx}">
  <div class="row">{left_html}{right_html}</div>
  <div class="row">{left_html}{right_html}</div>
  <div class="cut-line"></div>
  <span class="cut-label cut-left">&#9986;</span>
  <div class="fold-tick" style="top:0;"></div>
  <div class="fold-tick" style="top:145.5mm;"></div>
  <div class="fold-tick" style="top:148.5mm;"></div>
  <div class="fold-tick" style="bottom:0;"></div>
</div>""")
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>The Friday Balagan Gremlin! — 8pp Rulebook (A4 Cut-and-Fold-to-A6 Duplex)</title>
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
    background: #26183A;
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
    background: transparent;
    padding: 0 0.6mm;
  }}
  .cut-left {{ left: 1.2mm; }}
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
                    dsf: float = 2.0, only_indices: str = "") -> None:
    cmd = [
        "node", RENDER_SCRIPT,
        "--html", html_path,
        "--pdf", pdf_path,
        "--png-selector", png_selector,
        "--png-prefix", png_prefix,
        "--dsf", str(dsf),
    ]
    if png_dir:
        cmd += ["--png-dir", png_dir]
    if only_indices:
        cmd += ["--only-indices", only_indices]
    subprocess.run(cmd, cwd=REPO_ROOT, check=True)


def make_contact_sheet(paths: list[str], out_path: str, cols: int = 4) -> None:
    tile_w = 420
    gutter = 14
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
    os.makedirs(PUBLIC_BOOKLET, exist_ok=True)
    assets = load_visual_assets()
    pages = build_pages(assets)

    pocket_html = os.path.join(PREVIEW_DIR, "gremlin_8pp_pocket.html")
    a5_html = os.path.join(PREVIEW_DIR, "gremlin_8pp_a4_a5.html")
    a6_html = os.path.join(PREVIEW_DIR, "gremlin_8pp_a4_a6.html")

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
        png_selector=".page", png_prefix="gremlin_booklet_page_",
        dsf=3.125,
    )

    grem_pngs = []
    for i in range(1, 9):
        src = os.path.join(raw_png_dir, f"gremlin_booklet_page_{i:02d}.png")
        dst_png = os.path.join(BOOKLET_DIR, f"gremlin_booklet_page_{i:02d}.png")
        dst_webp = os.path.join(PUBLIC_BOOKLET, f"gremlin_booklet_page_{i:02d}.webp")
        im = Image.open(src).convert("RGB")
        if im.size != (825, 1125):
            im = im.resize((825, 1125), Image.Resampling.LANCZOS)
        im.save(dst_png, "PNG")
        im_web = im.resize((750, 1023), Image.Resampling.LANCZOS)
        im_web.save(dst_webp, "WEBP", quality=88)
        grem_pngs.append(dst_png)

    run_node_render(
        a5_html, PDF_A5, png_dir=PREVIEW_DIR,
        png_selector=".sheet", png_prefix="a5_sheet_",
        dsf=1.5, only_indices="",
    )
    run_node_render(
        a6_html, PDF_A6, png_dir=PREVIEW_DIR,
        png_selector=".sheet", png_prefix="a6_sheet_",
        dsf=1.5, only_indices="",
    )

    make_contact_sheet(grem_pngs[:4], os.path.join(PREVIEW_DIR, "gremlin_pages_01_04.png"), cols=4)
    make_contact_sheet(grem_pngs[4:], os.path.join(PREVIEW_DIR, "gremlin_pages_05_08.png"), cols=4)
    print(f"Generated contact sheets & duplex previews in {PREVIEW_DIR}")
    for p in (PDF_POCKET, PDF_A5, PDF_A6):
        n, box = pdf_info(p)
        print(f"  PDF {os.path.basename(p)}: {n} pages, box={box}, {os.path.getsize(p):,} bytes")


def update_manifest(drive_ids: dict[str, str] | None = None) -> None:
    existing = {}
    if os.path.exists(MANIFEST_PATH):
        with open(MANIFEST_PATH, "r", encoding="utf-8") as f:
            existing = json.load(f)

    existing_drive = dict(existing.get("drive_ids", {}))
    if drive_ids:
        existing_drive.update({k: v for k, v in drive_ids.items() if v})

    gremlin_pages = {}
    for i in range(1, 9):
        png_p = os.path.join(BOOKLET_DIR, f"gremlin_booklet_page_{i:02d}.png")
        webp_p = os.path.join(PUBLIC_BOOKLET, f"gremlin_booklet_page_{i:02d}.webp")
        gremlin_pages[f"{i:02d}"] = {
            "png_sha256": sha256_file(png_p) if os.path.exists(png_p) else None,
            "webp_sha256": sha256_file(webp_p) if os.path.exists(webp_p) else None,
            "status": "FINAL_RETAIL_8PP",
        }

    ai = dict(existing.get("ai_weights", {}))
    ai["gremlin_int8_sha256"] = sha256_file(os.path.join(PUBLIC_ASSETS, "ai", "final_gremlin_weights.json"))
    ai["gremlin_float32_checkpoint"] = "champ_l7_gremlin_nwm.bin"
    ai["gremlin_float32_sha256"] = "2ff1f5e798a9535c4d615d8c9b9ef5174e3c8e2076fd328b213681060301cd21"

    commit = subprocess.check_output(["git", "rev-parse", "--short", "HEAD"], cwd=REPO_ROOT, text=True).strip()
    existing["schema_version"] = 2
    existing["updated_at"] = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    existing["rules_version"] = "coop_12pp_editorial_visual_v3+gremlin_all4_m14_b6_c7_nwm_8pp_v2"
    existing["base_commit"] = commit
    existing["printed_deck_frozen"] = True
    existing["gremlin_pdfs"] = {
        "pocket_2p75x3p75": {
            "path": os.path.relpath(PDF_POCKET, REPO_ROOT),
            "sha256": sha256_file(PDF_POCKET),
            "pages": 8,
            "size_pt": [198.0, 270.0],
        },
        "a4_fold_to_a5_duplex": {
            "path": os.path.relpath(PDF_A5, REPO_ROOT),
            "sha256": sha256_file(PDF_A5),
            "pages": 4,
            "size_pt": [841.9, 595.3],
        },
        "a4_cut_fold_to_a6_duplex": {
            "path": os.path.relpath(PDF_A6, REPO_ROOT),
            "sha256": sha256_file(PDF_A6),
            "pages": 4,
            "size_pt": [595.3, 841.9],
        },
    }
    existing["ai_weights"] = ai
    existing["drive_ids"] = existing_drive
    existing["gremlin_booklet_pages"] = gremlin_pages

    with open(MANIFEST_PATH, "w", encoding="utf-8") as f:
        json.dump(existing, f, indent=2)
        f.write("\n")
    print(f"Updated {MANIFEST_PATH}")


def check_all() -> int:
    errors: list[str] = []

    for i in range(1, 9):
        p = os.path.join(BOOKLET_DIR, f"gremlin_booklet_page_{i:02d}.png")
        if not os.path.exists(p):
            errors.append(f"Missing Gremlin PNG: {p}")
        else:
            im = Image.open(p)
            if im.mode != "RGB" or im.size != (825, 1125):
                errors.append(f"Bad Gremlin PNG mode/size for {p}: {im.mode} {im.size}")

        w = os.path.join(PUBLIC_BOOKLET, f"gremlin_booklet_page_{i:02d}.webp")
        if not os.path.exists(w):
            errors.append(f"Missing Gremlin WebP: {w}")
        else:
            im = Image.open(w)
            if im.size != (750, 1023):
                errors.append(f"Bad Gremlin WebP size for {w}: {im.size}")

    pdf_specs = [
        (PDF_POCKET, 8, 198.0, 270.0),
        (PDF_A5, 4, 841.9, 595.3),
        (PDF_A6, 4, 595.3, 841.9),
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
        for key, meta in m.get("gremlin_pdfs", {}).items():
            p = os.path.join(REPO_ROOT, meta["path"])
            if not os.path.exists(p) or sha256_file(p) != meta["sha256"]:
                errors.append(f"Manifest Gremlin PDF SHA mismatch: {key}")
        for num, meta in m.get("gremlin_booklet_pages", {}).items():
            png_p = os.path.join(BOOKLET_DIR, f"gremlin_booklet_page_{num}.png")
            webp_p = os.path.join(PUBLIC_BOOKLET, f"gremlin_booklet_page_{num}.webp")
            if meta.get("png_sha256") and (not os.path.exists(png_p) or sha256_file(png_p) != meta["png_sha256"]):
                errors.append(f"Manifest Gremlin PNG SHA mismatch: page {num}")
            if meta.get("webp_sha256") and (not os.path.exists(webp_p) or sha256_file(webp_p) != meta["webp_sha256"]):
                errors.append(f"Manifest Gremlin WebP SHA mismatch: page {num}")
        ai = m.get("ai_weights", {})
        for label, fname in (("coop_int8_sha256", "final_coop_weights.json"), ("gremlin_int8_sha256", "final_gremlin_weights.json")):
            p = os.path.join(PUBLIC_ASSETS, "ai", fname)
            if ai.get(label) and sha256_file(p) != ai[label]:
                errors.append(f"Manifest AI SHA mismatch: {label}")

    if errors:
        print("GREMLIN SSOT CHECK FAILED:")
        for e in errors:
            print("  -", e)
        return 1
    print("GREMLIN SSOT CHECK PASSED: 8 PNGs, 8 WebPs, 3 PDFs (exact sizes/counts), and manifest SHAs verified.")
    return 0


def main() -> None:
    parser = argparse.ArgumentParser(description="Build & verify the 8-page Mode 2 Balagan Gremlin Rulebook.")
    parser.add_argument("--no-build", action="store_true", help="Skip rendering HTML/PDF/PNGs/WebPs.")
    parser.add_argument("--update-manifest", action="store_true", help="Update Gremlin entries in SSOT_MANIFEST.json.")
    parser.add_argument("--drive-ids-json", default="", help="Optional JSON string of extra drive_ids to merge.")
    parser.add_argument("--check", action="store_true", help="Validate outputs, dimensions, PDFs, and manifest SHAs.")
    args = parser.parse_args()

    if not args.no_build and not (args.check and not args.update_manifest):
        build_all()
    if args.update_manifest:
        extra_drive = json.loads(args.drive_ids_json) if args.drive_ids_json else None
        update_manifest(extra_drive)
    if args.check:
        sys.exit(check_all())


if __name__ == "__main__":
    main()
