# Preparing for Shabbat — Cooper Family Edition

A 1–4 player cooperative family card game (**Ages 6+ · 15–20 Minutes**) built with 72 illustrated poker cards, 4 family Helpers (**Abba**, **Nael**, **Mommy**, **Mekimi**), 2-Action turns, and an interactive web app featuring all of the official artwork.

- **Cooperative Mode Status:** **Clean House, Zero Crunch** (live in app, `RULES.md`, and the 12-page unslopped Co-op Rulebook).
- **1-versus-3 Shabbat Gremlin Mode Status:** Unchanged draft rules (2-page tab in the web Rulebook viewer; dedicated tuning next).
- **Interactive Co-op Variant Mind Map (Waves 1–6):** [Live Mind Map](https://joshcooper417.github.io/Shabbat-game/coop-variant-mindmap.html) · [Markdown Summary](docs/coop_variant_mindmap.md)

## Repository Contents

- [`RULES.md`](RULES.md) — Canonical game rules (**Clean House, Zero Crunch** Cooperative mode + Mode 2 Gremlin draft) and full 72-card inventory.
- [`SSOT_MANIFEST.json`](SSOT_MANIFEST.json) — SHA-256 parity manifest linking rulebook PNGs, web WebPs, compiled PDFs, AI weights, and Drive backup IDs.
- [`print-pack/`](print-pack/) — 300-DPI print-ready assets:
  - `01_Cards_Fronts/` — Frozen 72-card deck front PNGs (`825×1125` px full bleed)
  - `02_Cards_Backs/` — Frozen 12 red Blocked room backs + 4 shared deck backs
  - `03_Tuck_Box_90/` — Frozen 90-card Poker Tuck Box full-bleed wrap (`2775×2100` px)
  - `04_Small_Booklet/` — 12-page Cooperative-Only Rulebook PNGs (`coop_booklet_page_01..12.png`) + 3 print PDFs (`Pocket 2.75"×3.75"`, `A4 Fold-to-A5 Duplex`, `A4 Cut-and-Fold-to-A6 Duplex`)
- **Web App (`src/`, `public/`)** — React + TypeScript + Vite playable tabletop app with trimmed card artwork, the 12-page Co-op Rulebook + 2-page Gremlin Draft viewer, and trained Co-op / Gremlin AI workers.
- **Design Loop Docs (`docs/`, `sim/docs/`)** — Variant mind map (`docs/coop_variant_mindmap.md`) and archived historical drafts (`sim/docs/`).

## Rebuilding the Co-op Rulebook & Web Assets

```bash
python3 scripts/build_coop_rulebook.py
python3 scripts/build-web-assets.py
python3 scripts/build_coop_rulebook.py --no-build --update-manifest --check
```

## Testing & Building

```bash
npm test
npm run build
npm run test:e2e
```
