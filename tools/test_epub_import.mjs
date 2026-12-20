#!/usr/bin/env node
/** EPUB import and chapter detection checks for web/index.html.
 *
 *   python3 tools/make_test_epubs.py /tmp/epubs
 *   node tools/test_epub_import.mjs /tmp/epubs
 *
 * Runs the page in headless Chromium (Playwright). Without a Playwright browser it falls
 * back to jsdom with Node's own DecompressionStream / TextDecoder, if jsdom is installed;
 * the confirm-screen test needs Chromium and is skipped there.
 * Extra .epub files in the folder (any real book) must import without error.
 */
import http from "node:http";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { createRequire } from "node:module";

const require = createRequire(import.meta.url);
const __dirname = path.dirname(fileURLToPath(import.meta.url));
const html = fs.readFileSync(path.join(__dirname, "../web/index.html"), "utf8");
const dir = process.argv[2];
if (!dir) {
  console.error("usage: node tools/test_epub_import.mjs EPUB_DIR");
  process.exit(2);
}

let failures = 0;
function check(cond, msg) {
  if (cond) return;
  failures++;
  console.error("FAIL: " + msg);
}

/* ---------- page runner: Chromium, else jsdom ---------- */
const server = http.createServer((req, res) => {
  const json = (o) => { res.writeHead(200, { "Content-Type": "application/json" }); res.end(JSON.stringify(o)); };
  if (req.url === "/" || req.url === "/index.html") {
    res.writeHead(200, { "Content-Type": "text/html; charset=utf-8" });
    res.end(html);
  } else if (req.url === "/api/info") json({ protocol: 1, storage_bytes: 1 << 30, storage_used: 0 });
  else if (req.url === "/api/books") json([]);
  else if (req.url === "/api/lockscreen") json({ custom: false });
  else { res.writeHead(404); res.end(); }
});

async function openPage() {
  try {
    const { chromium } = require("playwright");
    const browser = await chromium.launch();
    await new Promise((r) => server.listen(0, "127.0.0.1", r));
    const page = await browser.newPage();
    page.on("pageerror", (e) => check(false, "page error: " + e.message));
    await page.goto(`http://127.0.0.1:${server.address().port}/`);
    return {
      kind: "chromium",
      page,
      evaluate: (fn, ...args) => page.evaluate(fn, args),
      close: async () => { await browser.close(); server.close(); },
    };
  } catch (e) {
    let JSDOM;
    try {
      ({ JSDOM } = require("jsdom"));
    } catch {
      console.error("needs playwright with Chromium, or jsdom (" + e.message.split("\n")[0] + ")");
      process.exit(2);
    }
    const dom = new JSDOM(html, {
      runScripts: "dangerously",
      url: "http://127.0.0.1/",
      beforeParse(w) {
        Object.assign(w, { TextDecoder, TextEncoder, DecompressionStream, Response, Blob });
        w.fetch = () => Promise.reject(new Error("offline"));
      },
    });
    return {
      kind: "jsdom",
      evaluate: async (fn, ...args) => {
        const f = dom.window.eval("(" + fn.toString() + ")");
        return JSON.parse(JSON.stringify(await f(args)));
      },
      close: async () => dom.window.close(),
    };
  }
}

/* runs inside the page */
async function importInPage([b64, name]) {
  const bin = atob(b64);
  const buf = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) buf[i] = bin.charCodeAt(i);
  try {
    const b = await epubToBook(buf, name);
    const ebk = packEbk(b.title, b.text, b.chapters, b.author);
    const meta = parseEbkMeta(ebk);
    const starts = b.chapters.offsets.map((o) => b.text.slice(o, o + 30));
    return {
      ok: true, title: b.title, author: b.author, source: b.chapterSource, autoSplit: b.autoSplit,
      titles: b.chapters.titles, offsets: b.chapters.offsets, starts, text: b.text,
      ebkTitles: meta.chapters.titles, ebkTitle: meta.title, ebkTextLen: meta.textLen,
      textBytes: new TextEncoder().encode(b.text).length,
    };
  } catch (e) {
    return { ok: false, epubError: e instanceof EpubError, message: String(e && e.message) };
  }
}

function load(file) {
  return fs.readFileSync(path.join(dir, file)).toString("base64");
}

const EXPECT = {
  "hongloumeng-epub3.epub": (r) => {
    check(r.ok, "hongloumeng imports: " + r.message);
    if (!r.ok) return;
    check(r.title === "红楼梦" && r.author === "曹雪芹", "title/author from OPF: " + r.title + " / " + r.author);
    check(r.source === "toc", "chapters from nav, got " + r.source);
    check(r.titles.length === 20, "20 chapters from nav, got " + r.titles.length);
    check(/^第一卷 第一回/.test(r.titles[0]), "part heading folded into first chapter: " + r.titles[0]);
    check(/^第二卷 第十一回/.test(r.titles[10]), "second part heading: " + r.titles[10]);
    check(!r.titles.some((t) => /封面/.test(t)), "image-only cover page dropped from chapters");
    check(r.starts.every((s) => /^第[一二三四五六七八九十]+回/.test(s)), "every chapter starts at its heading");
    check(r.text.startsWith("红楼梦\n曹雪芹 著\n"), "title page kept before chapter 1");
    check(r.text.includes("故將真事隱去，而借"), "hard-wrapped Chinese lines joined without a gap");
    check(r.text.includes("[1]") && /\n\[1\] 石頭記：/.test(r.text), "footnote marker and note text");
    check(!r.text.includes("↩"), "footnote backlink dropped");
    check(!r.text.includes("jiǎ"), "ruby annotation dropped");
    check(!/\n3[^\d]/.test(r.text), "page-break number dropped");
    check(r.text.includes("…"), "&hellip; in a page without DTD decoded");
    check(!/\n[\u00a0 ]/.test(r.text), "no leading spaces on paragraphs");
    check(JSON.stringify(r.ebkTitles) === JSON.stringify(r.titles), "ebk TOC round-trips");
    check(r.ebkTextLen === r.textBytes, "ebk text length matches UTF-8 bytes");
  },
  "kuangrenriji-epub2-gbk.epub": (r) => {
    check(r.ok, "kuangrenriji imports: " + r.message);
    if (!r.ok) return;
    check(r.author === "魯迅", "author " + r.author);
    check(r.source === "toc", "chapters from NCX, got " + r.source);
    check(r.titles.length === 15 && r.titles[0] === "序" && r.titles[2] === "一" && r.titles[14] === "十三",
      "NCX entries incl. anchors inside one file: " + r.titles.join(","));
    check(r.text.includes("某君昆仲"), "UTF-16 page decoded");
    check(r.text.includes("今天晚上，很好的月光。"), "GBK page decoded");
    check(r.starts[2].startsWith("一\n今天晚上"), "anchor offset lands on section heading: " + r.starts[2]);
    check(r.starts[14].startsWith("十三\n"), "last anchor: " + r.starts[14]);
  },
  "doupeng-no-toc.epub": (r) => {
    check(r.ok, "doupeng imports: " + r.message);
    if (!r.ok) return;
    check(r.source === "heading", "chapters from file headings, got " + r.source);
    check(r.titles.length === 7, "6 chapters + non-linear notes page, got " + r.titles.length);
    check(r.titles[0] === "第一則 介之推火封妒婦", "heading title cleaned: " + r.titles[0]);
    check(r.titles[6] === "附注", "non-linear page goes last: " + r.titles[6]);
    check(/\n\[1\] 西施：春秋時越國美女。/.test(r.text), "Duokan footnote with image marker");
  },
  "special-sections.epub": (r) => {
    check(r.ok, "special-sections imports: " + r.message);
    if (!r.ok) return;
    check(r.source === "text", "chapters from text, got " + r.source);
    check(JSON.stringify(r.titles) === JSON.stringify(["楔子", "第一章 归来", "第二章 夜雨", "番外一：旧事", "后记"]),
      "楔子 / 番外 / 后记 detected, sentence starting with 尾声 not: " + r.titles.join(","));
    check(r.title === "章节测试" && r.author === "", "empty creator ok");
    check(r.text.includes("Alice was beginning to get very tired"), "Latin line wrap becomes a space");
    check(r.text.includes("床前明月光，\n疑是地上霜。"), "<br> starts a new line");
  },
  "xiyouji-gutenberg-like.epub": (r) => {
    check(r.ok, "Gutenberg-style 西遊記 imports: " + r.message);
    if (!r.ok) return;
    const hui = r.titles.filter((t) => /^第[一二三四五六七八九十〇]+回/.test(t));
    check(r.source === "text", "chapters from 第X回 lines, not the licence-only NCX, got " + r.source);
    check(hui.length >= 95, "about 100 回 found, got " + hui.length);
    check(r.titles[0] === "The Project Gutenberg eBook of 西遊記", "front matter heading kept: " + r.titles[0]);
    check(/^第一回 靈根育孕源流出/.test(r.titles[1]), "first 回: " + r.titles[1]);
    check(r.titles[r.titles.length - 1] === "THE FULL PROJECT GUTENBERG™ LICENSE", "licence entry kept once, last: " +
      r.titles.slice(-2).join(" | "));
    check(r.titles.filter((t) => /LICENSE/.test(t)).length === 1, "licence not listed twice");
    check(r.starts.every((s, i) => i === 0 || s.startsWith(r.titles[i].split(" ")[0])), "every entry starts at its line");
    check(r.text.includes("混沌未分天地亂，茫茫渺渺無人見。\n自從盤古破鴻濛"), "<pre> poem keeps its lines");
  },
  "font-obfuscated.epub": (r) => {
    check(r.ok, "font obfuscation is not DRM: " + r.message);
    if (r.ok) check(r.titles[0] === "第一章 开始", "single-file chapter: " + r.titles.join(","));
  },
  "drm.epub": (r) => check(!r.ok && r.epubError && /DRM/.test(r.message), "DRM refused clearly: " + r.message),
  "images-only.epub": (r) => check(!r.ok && r.epubError && /没有可显示的文字/.test(r.message), "image-only book: " + r.message),
  "not-a-zip.epub": (r) => check(!r.ok && r.epubError && /不是有效的 EPUB/.test(r.message), "not a zip: " + r.message),
};

/* Book ids: a batch of Chinese titles of the same length must never share an id (the
 * device would keep only the last one), and ids already on the reader are avoided. */
async function checkBookIds(rt) {
  const r = await rt.evaluate(() => {
    shelfBooks = [{ id: "___-00000000" }];
    const names = ["西游记", "红楼梦", "水浒传", "三国演义", "聊斋志异"];
    const ids = [];
    for (let i = 0; i < 400; i++) ids.push(makeId(names[i % names.length]));
    shelfBooks = [];
    return ids;
  });
  check(new Set(r).size === r.length, "400 book ids in one batch are all different");
  check(r.every((id) => /^[A-Za-z0-9_-]{1,63}$/.test(id)), "ids use only the characters the device accepts");
  check(r.every((id) => /-[0-9a-f]{8}$/.test(id)), "ids end in 8 hex digits: " + r.slice(0, 3).join(","));
  check(!r.includes("___-00000000"), "id already on the reader is not reused");
}

/* Empty and over-16 MB books are turned away on the confirm screen with a reason,
 * instead of failing on the reader ("正文过大" for an empty book, "begin_failed"). */
async function checkDraftLimits(rt) {
  const r = await rt.evaluate(async () => {
    /* File-like objects: jsdom's File has no arrayBuffer() */
    const file = (name, text) => ({ name, arrayBuffer: async () => new TextEncoder().encode(text).buffer });
    const big = "字".repeat(6 * 1024 * 1024); /* 18 MB of UTF-8 */
    const files = [
      file("empty.txt", ""),
      file("blank.txt", "  \n\n　　\n"),
      file("huge.txt", big),
      file("ok.txt", "第一章 开始\n正文。\n"),
    ];
    const drafts = await prepareDrafts(files);
    return { ok: drafts.map((d) => d.fileName), failed: drafts.failed };
  });
  check(JSON.stringify(r.ok) === JSON.stringify(["ok.txt"]), "only the real book is kept: " + r.ok.join(","));
  const why = (n) => (r.failed.find((f) => f.name === n) || {}).reason || "";
  check(/空/.test(why("empty.txt")), "empty TXT gets a reason: " + why("empty.txt"));
  check(/空/.test(why("blank.txt")), "whitespace-only TXT gets a reason: " + why("blank.txt"));
  check(/16 MB/.test(why("huge.txt")), "over-16 MB TXT gets a reason: " + why("huge.txt"));
}

async function checkTxtChapters(rt) {
  const r = await rt.evaluate(([t]) => detectChapters(t).titles, [
    "序章 风起\n正文。\n楔子\n正文。\n第一章 开始\n尾声渐渐消失在远处，这是一句很长的正文而不是标题，所以不应该被当成章节。\n" +
    "番外篇：旧梦\n正文。\n番外二\n正文。\n尾聲\n正文。\n後記\n正文。\n后记得很清楚这一句也不是\n引子：一\n完本感言\n",
  ].join(""));
  check(JSON.stringify(r) === JSON.stringify(["序章 风起", "楔子", "第一章 开始", "番外篇：旧梦", "番外二", "尾聲", "後記", "引子：一", "完本感言"]),
    "TXT special sections: " + JSON.stringify(r));
}

async function checkConfirmScreen(rt) {
  const page = rt.page;
  await page.setInputFiles("#file", [path.join(dir, "hongloumeng-epub3.epub"), path.join(dir, "drm.epub")]);
  await page.waitForSelector("#screen-confirm.active", { timeout: 30000 });
  const info = await page.evaluate(() => ({
    fail: document.querySelector(".fail-card") && document.querySelector(".fail-card").textContent,
    badges: Array.from(document.querySelectorAll(".import-card .badge")).map((b) => b.textContent),
    title: document.querySelector(".title-input").value,
    cards: document.querySelectorAll(".import-card").length,
    upload: document.getElementById("confirmUpload").textContent,
  }));
  check(info.cards === 1 && info.title === "红楼梦", "one importable card titled from OPF");
  check(info.fail && /drm\.epub/.test(info.fail) && /DRM/.test(info.fail), "DRM file listed as not imported");
  check(info.badges.includes("EPUB") && info.badges.includes("曹雪芹") && info.badges.includes("按书中目录分为 20 回"),
    "badges: " + info.badges.join(" | "));
  check(/上传 1 本/.test(info.upload), "upload button counts the one good book");
  await page.click(".chap-all summary");
  /* the details "toggle" event fires asynchronously after the click */
  await page.waitForSelector(".chap-full li", { timeout: 5000 }).catch(() => {});
  const n = await page.evaluate(() => document.querySelectorAll(".chap-full li").length);
  check(n === 20, "full chapter list opens with all 20 chapters, got " + n);
}

const rt = await openPage();
console.log("runner: " + rt.kind);
const files = fs.readdirSync(dir).filter((f) => f.endsWith(".epub")).sort();
for (const f of Object.keys(EXPECT)) check(files.includes(f), "fixture missing: " + f);
for (const f of files) {
  const t0 = Date.now();
  const r = await rt.evaluate(importInPage, load(f), f);
  const ms = Date.now() - t0;
  if (EXPECT[f]) EXPECT[f](r);
  else check(r.ok && r.titles.length >= 1, f + " imports: " + (r.message || ""));
  console.log(`${f}: ${r.ok ? `${r.source} ${r.titles.length} chapters, ${r.text.length} chars` : "error: " + r.message} (${ms} ms)`);
  if (r.ok && !EXPECT[f]) console.log("  " + r.titles.slice(0, 6).join(" | "));
}
await checkTxtChapters(rt);
await checkBookIds(rt);
await checkDraftLimits(rt);
if (rt.kind === "chromium") await checkConfirmScreen(rt);
else console.log("confirm-screen test skipped (needs Chromium)");
await rt.close();
if (failures) {
  console.error(failures + " check(s) failed");
  process.exit(1);
}
console.log("all EPUB checks passed");
