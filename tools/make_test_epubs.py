#!/usr/bin/env python3
"""Build small test EPUBs for tools/test_epub_import.mjs.

    python3 tools/make_test_epubs.py OUTDIR

Text comes from the public-domain books in tools/sample_books. Each file exercises a
different EPUB shape: EPUB 3 nav with nested headings, EPUB 2 NCX with anchors inside
one file, GBK / UTF-16 content, stored (uncompressed) entries, no table of contents,
Duokan-style and EPUB 3 footnotes, a Project Gutenberg plain-text conversion whose
TOC lists only the licence, DRM, font obfuscation, image-only books.
"""
import re
import sys
import zipfile
from pathlib import Path
from xml.sax.saxutils import escape

ROOT = Path(__file__).resolve().parent
BOOKS = ROOT / "sample_books"

# 1x1 white PNG
PNG = bytes.fromhex(
    "89504e470d0a1a0a0000000d4948445200000001000000010806000000"
    "1f15c4890000000d49444154789c63f8ffff3f0005fe02fea7d6a4c8000000"
    "0049454e44ae426082"
)

CONTAINER = """<?xml version="1.0" encoding="UTF-8"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
  <rootfiles><rootfile full-path="{opf}" media-type="application/oebps-package+xml"/></rootfiles>
</container>"""


def xhtml(title, body, enc="utf-8", decl=True, doctype=True):
    head = f'<?xml version="1.0" encoding="{enc}"?>\n' if decl else ""
    if doctype:
        head += "<!DOCTYPE html>\n"
    return (
        head
        + '<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops">\n'
        + f"<head><title>{escape(title)}</title></head>\n<body>\n{body}\n</body></html>\n"
    )


def write_epub(path, files, opf_path, stored=False):
    """files: list of (name, bytes|str). mimetype always first and stored."""
    with zipfile.ZipFile(path, "w") as z:
        z.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip", zipfile.ZIP_STORED)
        z.writestr("META-INF/container.xml", CONTAINER.format(opf=opf_path), zipfile.ZIP_DEFLATED)
        for name, data in files:
            if isinstance(data, str):
                data = data.encode("utf-8")
            z.writestr(name, data, zipfile.ZIP_STORED if stored else zipfile.ZIP_DEFLATED)


def opf(title, author, items, spine, version="3.0", toc_id=None, extra_meta=""):
    man = "\n".join(
        f'    <item id="{i}" href="{h}" media-type="{t}"' + (f' properties="{p}"' if p else "") + "/>"
        for i, h, t, p in items
    )
    sp = "\n".join(
        f'    <itemref idref="{i}"{"" if lin else " linear=\"no\""}/>' for i, lin in spine
    )
    toc_attr = f' toc="{toc_id}"' if toc_id else ""
    return f"""<?xml version="1.0" encoding="UTF-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="{version}" unique-identifier="id">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
    <dc:identifier id="id">test-{escape(title)}</dc:identifier>
    <dc:title>{escape(title)}</dc:title>
    <dc:creator>{escape(author)}</dc:creator>
    <dc:language>zh</dc:language>{extra_meta}
  </metadata>
  <manifest>
{man}
  </manifest>
  <spine{toc_attr}>
{sp}
  </spine>
</package>"""


def chapters_of(text, pattern):
    """Split text at lines matching pattern: [(title, [paragraph lines])]."""
    out = []
    for line in text.splitlines():
        if re.match(pattern, line):
            out.append((line.strip(), []))
        elif out:
            out[-1][1].append(line)
    return out


def paras(lines, group=0):
    """Blank-line separated paragraphs; with group>0, every `group` lines form one
    paragraph and keep their hard line breaks (the importer must join them)."""
    if group:
        lines = [l for l in lines if l.strip() and not l.startswith("---")]
        return ["\n".join(lines[i:i + group]) for i in range(0, len(lines), group)]
    out, cur = [], []
    for l in lines:
        if l.strip():
            cur.append(l.strip())
        elif cur:
            out.append("".join(cur))
            cur = []
    if cur:
        out.append("".join(cur))
    return out


def hongloumeng(out):
    """EPUB 3: nav with label-only part headings, cover image page, footnote, ruby,
    page-break markers, &nbsp; without a DTD, hard-wrapped paragraphs, Chinese file names."""
    text = (BOOKS / "hongloumeng.txt").read_text("utf-8")
    chaps = chapters_of(text, r"^第[一二三四五六七八九十百]+回(?:[\s\u3000]|$)")[:20]
    files, items, spine, nav_li = [], [], [], []
    files.append(("OEBPS/images/cover.png", PNG))
    files.append(("OEBPS/cover.xhtml", xhtml("封面", '<div><img src="images/cover.png" alt="封面"/></div>')))
    items += [("cover-img", "images/cover.png", "image/png", "cover-image"),
              ("cover", "cover.xhtml", "application/xhtml+xml", None)]
    spine.append(("cover", True))
    files.append(("OEBPS/title.xhtml", xhtml("红楼梦", "<h1>红楼梦</h1><p>曹雪芹 著</p>")))
    items.append(("title", "title.xhtml", "application/xhtml+xml", None))
    spine.append(("title", True))
    for n, (title, lines) in enumerate(chaps, 1):
        body = [f"<h2>{escape(title)}</h2>"]
        for i, p in enumerate(paras(lines, group=4)):
            p = escape(p)
            if n == 1 and i == 0:
                p += '<a epub:type="noteref" href="#fn1" id="r1">1</a>'
            if n == 2 and i == 0:
                p = "<ruby>賈<rt>jiǎ</rt></ruby>" + p
            if n == 3 and i == 1:
                p = '<span epub:type="pagebreak" id="pg3" title="3">3</span>' + p
            if n == 4 and i == 0:
                p = "&nbsp;&nbsp;" + p + "&hellip;"
            body.append(f"<p>{p}</p>")
        if n == 1:
            body.append('<aside epub:type="footnote" id="fn1"><p><a epub:type="backlink" '
                        'href="#r1">↩</a>石頭記：紅樓夢的原名。</p></aside>')
        name = f"text/第{n:03d}回.xhtml"
        page = xhtml(title, "\n".join(body))
        if n == 4:  # HTML entities without a DTD are not well-formed XML
            page = page.replace("<!DOCTYPE html>\n", "")
        files.append(("OEBPS/" + name, page))
        items.append((f"c{n}", name.replace("第", "%E7%AC%AC").replace("回", "%E5%9B%9E"),
                      "application/xhtml+xml", None))
        spine.append((f"c{n}", True))
        li = f'<li><a href="{escape(items[-1][1])}">{escape(title)}</a></li>'
        if n == 1:
            nav_li.append('<li><span>第一卷</span><ol>' + li)
        elif n == 11:
            nav_li.append('</ol></li><li><span>第二卷</span><ol>' + li)
        else:
            nav_li.append(li)
    nav_li.append("</ol></li>")
    nav = xhtml("目录", '<nav epub:type="toc"><h1>目录</h1><ol>'
                '<li><a href="cover.xhtml">封面</a></li>' + "".join(nav_li) + "</ol></nav>"
                '<nav epub:type="landmarks"><ol><li><a href="title.xhtml">书名页</a></li></ol></nav>')
    files.append(("OEBPS/nav.xhtml", nav))
    items.append(("nav", "nav.xhtml", "application/xhtml+xml", "nav"))
    files.append(("OEBPS/content.opf", opf("红楼梦", "曹雪芹", items, spine)))
    write_epub(out / "hongloumeng-epub3.epub", files, "OEBPS/content.opf")


def kuangren(out):
    """EPUB 2: NCX only, all sections in one GBK file with anchors, one UTF-16 file,
    every entry stored (no compression)."""
    text = (BOOKS / "kuangrenriji.txt").read_text("utf-8")
    secs = chapters_of(text, r"^[一二三四五六七八九十]+$")
    body = ["<h1>狂人日記</h1>"]
    nav = []
    for n, (title, lines) in enumerate(secs, 1):
        body.append(f'<h2 id="s{n}">{title}</h2>')
        body += [f"<p>{escape(p)}</p>" for p in paras(lines)]
        nav.append(f'<navPoint id="n{n}" playOrder="{n + 1}"><navLabel><text>{title}</text></navLabel>'
                   f'<content src="text/main.xhtml#s{n}"/></navPoint>')
    main = xhtml("狂人日記", "\n".join(body), enc="GBK").encode("gbk", errors="xmlcharrefreplace")
    pre = xhtml("序", "<p>某君昆仲，今隱其名，皆余昔日在中學校時良友；分隔多年，消息漸闕。</p>",
                enc="UTF-16").encode("utf-16")
    ncx = f"""<?xml version="1.0" encoding="UTF-8"?>
<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">
<head><meta name="dtb:uid" content="test"/></head>
<docTitle><text>狂人日記</text></docTitle>
<navMap>
<navPoint id="pre" playOrder="1"><navLabel><text>序</text></navLabel><content src="text/pre.xhtml"/></navPoint>
<navPoint id="main" playOrder="2"><navLabel><text>正文</text></navLabel><content src="text/main.xhtml"/>
{"".join(nav)}
</navPoint>
</navMap></ncx>"""
    items = [("pre", "text/pre.xhtml", "application/xhtml+xml", None),
             ("main", "text/main.xhtml", "application/xhtml+xml", None),
             ("ncx", "toc.ncx", "application/x-dtbncx+xml", None)]
    files = [("OPS/text/pre.xhtml", pre), ("OPS/text/main.xhtml", main), ("OPS/toc.ncx", ncx),
             ("OPS/book.opf", opf("狂人日記", "魯迅", items, [("pre", True), ("main", True)],
                                  version="2.0", toc_id="ncx"))]
    write_epub(out / "kuangrenriji-epub2-gbk.epub", files, "OPS/book.opf", stored=True)


def doupeng(out):
    """No nav, no NCX: chapters come from each file's heading. Duokan footnotes,
    an image-only page and a non-linear notes page at the end of the spine."""
    text = (BOOKS / "doupengxianhua.txt").read_text("utf-8")
    chaps = chapters_of(text, r"^第[一二三四五六七八九十]+則")[:6]
    files, items, spine = [], [], []
    files.append(("images/p.png", PNG))
    files.append(("img.xhtml", xhtml("插图", '<div class="illus"><img src="images/p.png"/></div>')))
    items += [("p", "images/p.png", "image/png", None), ("img", "img.xhtml", "application/xhtml+xml", None)]
    spine.append(("img", True))
    for n, (title, lines) in enumerate(chaps, 1):
        ps = [f"<p>{escape(p)}</p>" for p in paras(lines)]
        if n == 2:
            ps[0] = ps[0].replace("</p>", '<a class="duokan-footnote" epub:type="noteref" href="#dk1">'
                                  '<img src="images/p.png"/></a></p>')
            ps.append('<aside epub:type="footnote" id="dk1"><ol class="duokan-footnote-content">'
                      '<li class="duokan-footnote-item"><p>西施：春秋時越國美女。</p></li></ol></aside>')
        files.append((f"c{n}.html", xhtml(title, f"<h1>{escape(title)}</h1>\n" + "\n".join(ps), decl=False)))
        items.append((f"c{n}", f"c{n}.html", "application/xhtml+xml", None))
        spine.append((f"c{n}", True))
    files.append(("notes.xhtml", xhtml("附注", "<h1>附注</h1><p>本書為清初白話短篇小說集。</p>")))
    items.append(("notes", "notes.xhtml", "application/xhtml+xml", None))
    spine.append(("notes", False))
    files.append(("content.opf", opf("豆棚閑話", "艾衲居士", items, spine, version="2.0")))
    write_epub(out / "doupeng-no-toc.epub", files, "content.opf")


def special_sections(out):
    """One file, no TOC, no headings: chapters from the text (楔子 / 第X章 / 番外 / 后记)."""
    secs = ["楔子", "第一章 归来", "第二章 夜雨", "番外一：旧事", "后记"]
    body = []
    for s in secs:
        body.append(f"<p>{s}</p>")
        body.append("<p>这是一段正文，用来测试按文字识别章节。</p>")
        body.append("<p>尾声渐渐消失在远处，这句话不是章节标题，因为它是一整句话。</p>")
    body.append("<p>Alice was beginning\n      to get very tired</p><p>床前明月光，<br/>疑是地上霜。</p>")
    files = [("t.xhtml", xhtml("测试", "\n".join(body)))]
    items = [("t", "t.xhtml", "application/xhtml+xml", None)]
    files.append(("p.opf", opf("章节测试", "", items, [("t", True)])))
    write_epub(out / "special-sections.epub", files, "p.opf")


def drm(out):
    files = [("c.xhtml", b"\x8f\x12\xa0binary-cipher-text\x00\x01"),
             ("p.opf", opf("加密书", "某人", [("c", "c.xhtml", "application/xhtml+xml", None)], [("c", True)])),
             ("META-INF/encryption.xml", """<?xml version="1.0"?>
<encryption xmlns="urn:oasis:names:tc:opendocument:xmlns:container"
 xmlns:enc="http://www.w3.org/2001/04/xmlenc#">
<enc:EncryptedData><enc:EncryptionMethod Algorithm="http://www.w3.org/2001/04/xmlenc#aes128-cbc"/>
<enc:CipherData><enc:CipherReference URI="c.xhtml"/></enc:CipherData></enc:EncryptedData>
</encryption>""")]
    write_epub(out / "drm.epub", files, "p.opf")


def font_obfuscated(out):
    """Obfuscated font and an encrypted image: the text is readable, so it imports."""
    files = [("c.xhtml", xhtml("正文", "<h1>第一章 开始</h1><p>字体混淆不是版权保护，正文可以读。</p>")),
             ("f.otf", b"\x00\x01obfuscated-font"),
             ("p.opf", opf("字体混淆", "", [("c", "c.xhtml", "application/xhtml+xml", None),
                                          ("f", "f.otf", "font/otf", None)], [("c", True)])),
             ("META-INF/encryption.xml", """<?xml version="1.0"?>
<encryption xmlns="urn:oasis:names:tc:opendocument:xmlns:container"
 xmlns:enc="http://www.w3.org/2001/04/xmlenc#">
<enc:EncryptedData><enc:EncryptionMethod Algorithm="http://www.idpf.org/2008/embedding"/>
<enc:CipherData><enc:CipherReference URI="f.otf"/></enc:CipherData></enc:EncryptedData>
<enc:EncryptedData><enc:EncryptionMethod Algorithm="http://www.w3.org/2001/04/xmlenc#aes128-cbc"/>
<enc:CipherData><enc:CipherReference URI="i.png"/></enc:CipherData></enc:EncryptedData>
</encryption>"""), ("i.png", b"\x8f\x12locked-image")]
    write_epub(out / "font-obfuscated.epub", files, "p.opf")


def images_only(out):
    files = [("i.png", PNG), ("c.xhtml", xhtml("1", '<div><img src="i.png"/></div>')),
             ("p.opf", opf("漫画", "", [("c", "c.xhtml", "application/xhtml+xml", None),
                                        ("i", "i.png", "image/png", None)], [("c", True)]))]
    write_epub(out / "images-only.epub", files, "p.opf")


def gutenberg_like(out):
    """Mimics Project Gutenberg's EPUB of a plain-text book (ebook 23962, 西遊記): the text
    cut into ~200 KB files at arbitrary paragraphs, hard-wrapped <p> lines, chapter lines
    as plain <p>, a <pre> poem, and an NCX / nav that lists only the licence."""
    text = (BOOKS / "xiyouji.txt").read_text("utf-8")
    blocks = [b for b in re.split(r"\n\s*\n", text) if b.strip()]
    ps = ['<h1>The Project Gutenberg eBook of 西遊記</h1>',
          "<p>Title: 西遊記</p><p>*** START OF THE PROJECT GUTENBERG EBOOK 西遊記 ***</p>"]
    for i, b in enumerate(blocks):
        b = b.strip("\n")
        if i == 2 and b.startswith("\u3000"):  # the opening poem, as preformatted text
            ps.append(f"<pre>{escape(b)}</pre>")
        elif re.match(r"^第.{1,4}回", b):
            ps.append(f'<p id="id{i:05d}" style="margin-top: 5em">{escape(b)}</p>')
        else:
            ps.append(f'<p id="id{i:05d}">{escape(b)}</p>')
    ps.append("<p>*** END OF THE PROJECT GUTENBERG EBOOK 西遊記 ***</p>")
    ps.append('<h2 id="pg-footer-heading">THE FULL PROJECT GUTENBERG™ LICENSE</h2>'
              "<p>To protect the Project Gutenberg™ mission of promoting the free distribution "
              "of electronic works, by using or distributing this work you agree to comply with "
              "all the terms of the Full Project Gutenberg™ License.</p>")
    chunks, cur, size = [], [], 0
    for p in ps:
        cur.append(p)
        size += len(p.encode("utf-8"))
        if size > 200_000:
            chunks.append(cur)
            cur, size = [], 0
    chunks.append(cur)
    files, items, spine = [], [], []
    files.append(("OEBPS/wrap0000.xhtml", xhtml("Cover", '<div><img src="cover.png" alt=""/></div>')))
    files.append(("OEBPS/cover.png", PNG))
    items += [("cover", "cover.png", "image/png", "cover-image"),
              ("wrap", "wrap0000.xhtml", "application/xhtml+xml", None)]
    spine.append(("wrap", False))
    last = ""
    for n, c in enumerate(chunks):
        name = f"6073477240045244516_23962-0-{n}.txt.xhtml"
        files.append(("OEBPS/" + name, xhtml("The Project Gutenberg eBook of 西遊記", "\n".join(c))))
        items.append((f"item{n}", name, "application/xhtml+xml", None))
        spine.append((f"item{n}", True))
        last = name
    ncx = f"""<?xml version='1.0' encoding='UTF-8'?>
<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1" xml:lang="zh">
<head><meta name="dtb:uid" content="http://www.gutenberg.org/23962"/></head>
<docTitle><text>西遊記</text></docTitle>
<navMap><navPoint id="np-1" playOrder="1"><navLabel><text>THE FULL PROJECT GUTENBERG™ LICENSE</text></navLabel>
<content src="{last}#pg-footer-heading"/></navPoint></navMap></ncx>"""
    nav = xhtml("目录", f'<nav epub:type="toc"><ol><li><a href="{last}#pg-footer-heading">'
                "THE FULL PROJECT GUTENBERG™ LICENSE</a></li></ol></nav>")
    files += [("OEBPS/toc.ncx", ncx), ("OEBPS/toc.xhtml", nav)]
    items += [("ncx", "toc.ncx", "application/x-dtbncx+xml", None),
              ("nav", "toc.xhtml", "application/xhtml+xml", "nav")]
    files.append(("OEBPS/content.opf", opf("西遊記", "吳承恩", items, spine, toc_id="ncx")))
    write_epub(out / "xiyouji-gutenberg-like.epub", files, "OEBPS/content.opf")


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    for fn in (hongloumeng, kuangren, doupeng, special_sections, gutenberg_like, drm, font_obfuscated,
               images_only):
        fn(out)
    (out / "not-a-zip.epub").write_text("这不是压缩包", "utf-8")
    print("wrote", len(list(out.glob("*.epub"))), "EPUBs to", out)


if __name__ == "__main__":
    main()
