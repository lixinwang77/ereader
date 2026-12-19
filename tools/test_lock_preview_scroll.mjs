#!/usr/bin/env node
/** Headless scroll stability test for lock preview (DPR 2 and 3).
 *
 *   node tools/test_lock_preview_scroll.mjs [IMAGE]
 */
import http from "node:http";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { createRequire } from "node:module";

const require = createRequire(import.meta.url);
let chromium;
try {
  ({ chromium } = require("playwright"));
} catch {
  console.error("playwright not installed");
  process.exit(2);
}

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const htmlPath = path.join(__dirname, "../web/index.html");
const html = fs.readFileSync(htmlPath, "utf8");
// Test image: first argument, or the Kodak sample if you have it locally (not in git).
const imgPath = process.argv[2]
  ? path.resolve(process.argv[2])
  : path.join(__dirname, "kodak/kodim04.png");

const server = http.createServer((req, res) => {
  if (req.url === "/" || req.url === "/index.html") {
    res.writeHead(200, { "Content-Type": "text/html; charset=utf-8" });
    res.end(html);
    return;
  }
  if (req.url === "/api/lockscreen") {
    res.writeHead(200, { "Content-Type": "application/json" });
    res.end(JSON.stringify({ custom: false, bytes: 0, width: 552, height: 768 }));
    return;
  }
  if (req.url === "/api/info") {
    res.writeHead(200, { "Content-Type": "application/json" });
    res.end(JSON.stringify({ protocol: 1, storage_bytes: 1, storage_used: 0 }));
    return;
  }
  if (req.url === "/api/books") {
    res.writeHead(200, { "Content-Type": "application/json" });
    res.end("[]");
    return;
  }
  res.writeHead(404);
  res.end();
});

async function hashCanvas(page) {
  return page.evaluate(() => {
    const c = document.getElementById("lockCanvas");
    const ctx = c.getContext("2d");
    const d = ctx.getImageData(0, 0, c.width, c.height).data;
    let h = 2166136261;
    for (let i = 0; i < d.length; i++) {
      h ^= d[i];
      h = Math.imul(h, 16777619);
    }
    return (h >>> 0).toString(16);
  });
}

async function runCase(dpr) {
  const browser = await chromium.launch({ headless: true });
  const context = await browser.newContext({
    viewport: { width: 390, height: 844 },
    deviceScaleFactor: dpr,
  });
  const page = await context.newPage();
  await page.goto("http://127.0.0.1:8765/", { waitUntil: "networkidle" });
  await page.locator("label[for=lockFile]").click();
  const input = page.locator("#lockFile");
  await input.setInputFiles(imgPath);
  await page.waitForTimeout(500);
  const size = await page.evaluate(() => {
    const c = document.getElementById("lockCanvas");
    return { w: c.width, h: c.height, hidden: c.hidden };
  });
  const h0 = await hashCanvas(page);
  await page.evaluate(() => window.scrollBy(0, 48));
  await page.waitForTimeout(200);
  const h1 = await hashCanvas(page);
  await browser.close();
  return { dpr, size, h0, h1, ok: h0 === h1 };
}

await new Promise((r) => server.listen(8765, r));
try {
  const results = [];
  for (const dpr of [2, 3]) results.push(await runCase(dpr));
  console.log(JSON.stringify(results, null, 2));
  const failed = results.some((x) => !x.ok);
  process.exit(failed ? 1 : 0);
} finally {
  server.close();
}