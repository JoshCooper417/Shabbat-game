#!/usr/bin/env node
/**
 * Render an HTML booklet file to a vector PDF (and optional crisp PNGs) via Playwright Chromium.
 * Enforces document.fonts.ready and zero DOM overflow on every .page-body before saving.
 */
import fs from 'node:fs';
import path from 'node:path';
import { createRequire } from 'node:module';

const require = createRequire(import.meta.url);
const { chromium } = require('@playwright/test');

function parseArgs(argv) {
  const args = {};
  for (let i = 2; i < argv.length; i++) {
    const key = argv[i];
    if (!key.startsWith('--')) continue;
    const val = argv[i + 1];
    if (val === undefined || val.startsWith('--')) {
      args[key.slice(2)] = true;
    } else {
      args[key.slice(2)] = val;
      i++;
    }
  }
  return args;
}

async function main() {
  const args = parseArgs(process.argv);
  if (!args.html || !args.pdf) {
    console.error('Usage: node scripts/render_booklet.mjs --html <in.html> --pdf <out.pdf> [--png-dir <dir> --png-selector <.page> --png-prefix <name> --dsf <3.125> --skip-indices <0>]');
    process.exit(1);
  }

  const htmlPath = path.resolve(args.html);
  const pdfPath = path.resolve(args.pdf);
  const pngDir = args['png-dir'] ? path.resolve(args['png-dir']) : null;
  const pngSelector = args['png-selector'] || '.page';
  const pngPrefix = args['png-prefix'] || 'page_';
  const dsf = args.dsf ? Number(args.dsf) : 2.0;
  const skipIndices = new Set(
    String(args['skip-indices'] || '')
      .split(',')
      .filter(Boolean)
      .map(Number)
  );
  const onlyIndices = args['only-indices']
    ? new Set(String(args['only-indices']).split(',').filter(Boolean).map(Number))
    : null;

  fs.mkdirSync(path.dirname(pdfPath), { recursive: true });
  if (pngDir) fs.mkdirSync(pngDir, { recursive: true });

  const browser = await chromium.launch({
    headless: true,
    args: ['--no-sandbox', '--disable-dev-shm-usage', '--disable-gpu'],
  });

  try {
    const context = await browser.newContext({
      viewport: { width: 1280, height: 1024 },
      deviceScaleFactor: dsf,
    });
    const page = await context.newPage();
    await page.goto(`file://${htmlPath}`, { waitUntil: 'load', timeout: 30000 });
    await page.evaluate(async () => {
      await document.fonts.ready;
    });
    const loadedFonts = await page.evaluate(() =>
      [...new Set([...document.fonts].filter((f) => f.status === 'loaded').map((f) => `${f.family}:${f.weight}:${f.style}`))]
    );
    console.log(`[render] ${path.basename(pdfPath)} loaded fonts:`, loadedFonts.join(', ') || '(fallback)');
    await page.waitForTimeout(500);

    const overflows = await page.evaluate(() => {
      const issues = [];
      const pages = document.querySelectorAll('.page');
      pages.forEach((p, idx) => {
        const body = p.querySelector('.page-body');
        if (body && body.scrollHeight > body.clientHeight + 1) {
          issues.push({
            index: idx + 1,
            pageAttr: p.getAttribute('data-page') || String(idx + 1),
            scrollH: body.scrollHeight,
            clientH: body.clientHeight,
            diff: Number((body.scrollHeight - body.clientHeight).toFixed(2)),
          });
        }
      });
      return issues;
    });

    if (overflows.length > 0) {
      console.error(`[render] OVERFLOW DETECTED in ${path.basename(pdfPath)}:`, JSON.stringify(overflows, null, 2));
      process.exit(2);
    }

    const pageCount = await page.locator(pngSelector).count();
    console.log(`[render] Overflow check PASSED across ${pageCount} '${pngSelector}' elements.`);

    await page.emulateMedia({ media: 'print' });
    await page.pdf({
      path: pdfPath,
      printBackground: true,
      preferCSSPageSize: true,
      displayHeaderFooter: false,
      margin: { top: '0', right: '0', bottom: '0', left: '0' },
    });
    console.log(`[render] Wrote PDF: ${pdfPath} (${fs.statSync(pdfPath).size} bytes)`);

    if (pngDir) {
      await page.emulateMedia({ media: 'screen' });
      const locs = page.locator(pngSelector);
      const count = await locs.count();
      for (let i = 0; i < count; i++) {
        if (skipIndices.has(i)) continue;
        if (onlyIndices && !onlyIndices.has(i)) continue;
        const outFile = path.join(pngDir, `${pngPrefix}${String(i + 1).padStart(2, '0')}.png`);
        await locs.nth(i).screenshot({ path: outFile, animations: 'disabled' });
      }
      console.log(`[render] Wrote PNGs to: ${pngDir}`);
    }
  } finally {
    await browser.close();
  }
}

main().catch((err) => {
  console.error('[render] Fatal error:', err);
  process.exit(1);
});
