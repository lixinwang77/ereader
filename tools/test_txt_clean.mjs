#!/usr/bin/env node
/** TXT clean-up and font-file checks of web/index.html, without a browser:
 *
 *   node tools/test_txt_clean.mjs
 *
 * Runs the page's <txt-clean> and <font-file> blocks as plain JS. Also cleans every
 * tools/sample_books/*.txt: no text may be lost, and cleaning twice changes nothing.
 */
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const html = fs.readFileSync(path.join(__dirname, "../web/index.html"), "utf8");

function block(name) {
  const m = new RegExp("/\\* <" + name + ">[\\s\\S]*?\\*/([\\s\\S]*?)/\\* </" + name + "> \\*/").exec(html);
  if (!m) throw new Error("web/index.html has no <" + name + "> block");
  return m[1];
}
const { cleanTxt, parseFontHeader } = new Function(
  block("txt-clean") + block("font-file") + "return { cleanTxt, parseFontHeader };")();

let failures = 0;
let checks = 0;
function check(cond, msg) {
  checks++;
  if (!cond) {
    failures++;
    console.error("FAIL: " + msg);
  }
}
function eq(got, want, msg) {
  check(got === want, msg + "\n  got:  " + JSON.stringify(got) + "\n  want: " + JSON.stringify(want));
}

/* ---------- line breaks, BOM, trailing spaces ---------- */
eq(cleanTxt("\uFEFF第一回\r\n　　甲乙。\r\n　　丙丁。\r\n"), "第一回\n　　甲乙。\n　　丙丁。", "CRLF + BOM");
eq(cleanTxt("a\rb\r\rc"), "a\nb\n\nc", "old Mac CR line breaks");
eq(cleanTxt("a\u2028b\fc"), "a\nb\nc", "Unicode line / form feed separators");
eq(cleanTxt("　　甲乙。　 \t\n　　丙丁。\u3000"), "　　甲乙。\n　　丙丁。", "trailing spaces and 　 go");
eq(cleanTxt("  lead stays\n\t\ttab stays"), "  lead stays\n\t\ttab stays", "leading spaces stay (paragraph marks)");
eq(cleanTxt("\n\n \n　\n正文\n\n\n"), "正文", "blank lines at the start and end go");
eq(cleanTxt(""), "", "empty text");
eq(cleanTxt("一行"), "一行", "one line");

/* ---------- one-paragraph-per-line books spaced with blank lines ---------- */
eq(cleanTxt("　　第一段。\n\n　　第二段。\n\n　　第三段。\n\n　　第四段。"),
  "　　第一段。\n　　第二段。\n　　第三段。\n　　第四段。",
  "blank lines that only space out paragraphs go");
eq(cleanTxt("　　一。\r\n\r\n　　二。\r\n \r\n　　三。\r\n\u3000\r\n　　四。\r\n"),
  "　　一。\n　　二。\n　　三。\n　　四。",
  "spacing lines with spaces / 　 in them count as blank");
eq(cleanTxt("第一章\n\n　　一。\n\n　　二。\n\n　　三。\n\n\n\n第二章\n\n　　四。\n\n　　五。"),
  "第一章\n　　一。\n　　二。\n　　三。\n\n第二章\n　　四。\n　　五。",
  "a wider gap (chapter / scene break) keeps one blank line");
eq(cleanTxt("一。\n\n\n二。\n\n\n三。\n\n\n四。\n\n\n\n\n\n五。"),
  "一。\n二。\n三。\n四。\n\n五。",
  "double-spaced book: usual gap 2 goes, wider gap keeps one");

/* ---------- hard-wrapped books: blank lines are the paragraph marks ---------- */
eq(cleanTxt("話說天下大勢，分久必\n合，合久必分。\n\n\n\n周末七國分爭，并\n入於秦。\n\n及秦滅之後，楚"),
  "話說天下大勢，分久必\n合，合久必分。\n\n周末七國分爭，并\n入於秦。\n\n及秦滅之後，楚",
  "hard-wrapped paragraphs keep one blank line between them");
eq(cleanTxt("甲\n乙\n丙\n丁"), "甲\n乙\n丙\n丁", "no blank lines: nothing to do");
eq(cleanTxt("　　一。\n\n　　二。\n\n三行\n的一\n段"), "　　一。\n\n　　二。\n\n三行\n的一\n段",
  "mixed one-line and multi-line paragraphs: blank lines kept (one per gap)");

/* ---------- sample books: no text lost, idempotent ---------- */
const books = path.join(__dirname, "sample_books");
for (const name of fs.readdirSync(books).filter((n) => n.endsWith(".txt")).sort()) {
  const raw = fs.readFileSync(path.join(books, name), "utf8");
  for (const [label, text] of [["LF", raw], ["CRLF", raw.replace(/\n/g, "\r\n")]]) {
    const out = cleanTxt(text);
    const ink = (s) => s.replace(/[\s\u3000\uFEFF]+/g, "");
    eq(ink(out).length, ink(text).length, name + " (" + label + "): every visible character kept");
    check(ink(out) === ink(text), name + " (" + label + "): text unchanged apart from spacing");
    check(out.indexOf("\r") < 0, name + " (" + label + "): no CR left");
    check(!/\n\n\n/.test(out), name + " (" + label + "): never two blank lines in a row");
    eq(cleanTxt(out), out, name + " (" + label + "): cleaning again changes nothing");
  }
  /* hard-wrapped Gutenberg books: every text line stays a line */
  const textLines = (s) => s.split("\n").filter((l) => l.trim() !== "").length;
  eq(textLines(cleanTxt(raw)), textLines(raw), name + ": text lines unchanged");
}

/* ---------- font files (f<px>.bin, EFN1) ---------- */
function font(px, count, opts) {
  const o = opts || {};
  const rb = o.rowBytes != null ? o.rowBytes : (px + 7) >> 3;
  const len = 16 + count * 4 + count * rb * px + (o.extra || 0);
  const b = new Uint8Array(len);
  b.set([0x45, 0x46, 0x4e, 0x31]);
  b[4] = px & 0xff; b[5] = px >> 8;
  b[6] = rb & 0xff; b[7] = rb >> 8;
  b[8] = count & 0xff; b[9] = (count >> 8) & 0xff; b[10] = (count >> 16) & 0xff; b[11] = count >>> 24;
  if (o.magic) b[0] = 0x58;
  return b;
}
function throws(fn, re, msg) {
  try {
    fn();
    check(false, msg + " (no error)");
  } catch (e) {
    check(re.test(e.message), msg + " (message: " + e.message + ")");
  }
}
{
  const h = parseFontHeader(font(36, 100), "f36.bin");
  check(h.px === 36 && h.glyphs === 100, "f36.bin header read");
  check(parseFontHeader(font(24, 3), "my-font.bin").px === 24, "any file name works when it does not say a size");
  check(parseFontHeader(font(40, 3), "C:\\fonts\\f40.bin").px === 40, "path in the name is ignored");
  throws(() => parseFontHeader(font(36, 100, { magic: true }), "f36.bin"), /不是字库文件/, "wrong magic");
  throws(() => parseFontHeader(new Uint8Array(8), "f36.bin"), /不是字库文件/, "too short");
  throws(() => parseFontHeader(font(36, 100, { extra: -1 }), "f36.bin"), /不完整/, "truncated");
  throws(() => parseFontHeader(font(36, 100, { extra: 3 }), "f36.bin"), /不完整/, "trailing bytes");
  throws(() => parseFontHeader(font(32, 10), "f36.bin"), /36 px.*32 px/, "name says 36, content 32");
  throws(() => parseFontHeader(font(70, 1), "f70.bin"), /字号不对/, "70 px is too large for the firmware");
  throws(() => parseFontHeader(font(36, 1, { rowBytes: 4 }), "f36.bin"), /字号不对/, "bad row bytes");
  throws(() => parseFontHeader(font(36, 0), "f36.bin"), /字数不对/, "no glyphs");
}

console.log("txt clean / font file: " + checks + " checks, " + failures + " failed");
process.exit(failures ? 1 : 0);
