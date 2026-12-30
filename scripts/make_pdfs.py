#!/usr/bin/env python3
"""Makes the PDFs in docs/ from the guides beside them, in the look Yuri gave the development plan.

    python3 scripts/make_pdfs.py            all of them, from any folder; needs Chrome or Edge, nothing else
    python3 scripts/make_pdfs.py yuri       only those with this word in their name
    AG_PDF_HTML=<folder>                    also keeps the pages as .html there, to look at them

Change the .md, run this, commit both. In the plan each chapter (##) starts a new page; in the others they follow one another.
The font is Inter when the PC has it, else Segoe UI."""
import html, os, pathlib, re, subprocess, sys, tempfile

root = pathlib.Path(__file__).resolve().parent.parent
github = "https://github.com/anskun7-alt/ArcadeRecomp/blob/ans/joined/"      # where a link to another guide leads
books = {  # the guide, its PDF, the small red line above its title
    "FOR-YURI.md": ("Arcade-Games-For-Yuri.pdf", "For Yuri / Version 0.9"),
    "STEPS-FOR-ASTRA.md": ("Arcade-Games-Steps-For-Astra.pdf", "For Yuri's AI / What remains"),
    "WHAT-CHANGED.md": ("Arcade-Games-What-Changed.pdf", "History / Versions 0.1 to 0.9"),
    "ALPHA-4-HANDOFF.md": ("Arcade-Games-Development-Plan.pdf", ""),
    "TESTING-GUIDE.md": ("Arcade-Games-Testing-Guide.pdf", "For testers / Version 0.9"),
    "TEST-ADD-AND-PLAY.md": ("Arcade-Games-Test-Results.pdf", "Evidence / What was run, and how it went"),
}
small_titles = {  # the red line above a chapter of the plan
    "Start here: build once, play again": "Development plan / Handoff", "What works today": "Project history / Evidence",
    "Developer setup": "Windows build / UCRT64", "First assignment: repeat play": "Test plan / 04A.1-B",
    "How ZIP-only play works": "Code map / Offline pilot", "Next games and automatic setup": "Implementation / 04A.1-C to H",
    "Launcher and design backlog": "Design / Original task references", "Multiplayer and release gates": "Validation / Approval required",
    "What comes next": "Direction / New in 1.10",
    "Every machine in one launcher": "Machines / New in 1.6", "Engines that still need our menu and look": "Request / For Yuri / New in 1.8",
    "The main goal: one engine for every game": "Direction / M1 to M8 / New in 1.6",
    "Speed plan": "Optimization / S1 to S7 / New in 1.6", "Size plan": "Size management / Z1 to Z6 / New in 1.6"}

def anchor(title):
    return re.sub(r"[^\w\- ]", "", title.lower()).replace(" ", "-")

def small(t):
    return " &nbsp;&nbsp;/&nbsp;&nbsp; ".join(html.escape(x.strip()) for x in t.split("/"))

def link(m):
    text, to = m.groups()
    if not re.match(r"https?://|#", to):
        to = github + os.path.normpath("docs/" + to).replace(os.sep, "/")
    return f'<a href="{to}">{text}</a>'

def inline(s):
    code = []
    s = re.sub(r"`([^`]+)`", lambda m: code.append(m[1]) or f"\0{len(code) - 1}\0", s)
    s = html.escape(s, quote=False)
    s = re.sub(r"\[([^\]]+)\]\(([^)]+)\)", link, s)
    s = re.sub(r"\*\*(.+?)\*\*", r"<b>\1</b>", s)
    return re.sub("\0(\\d+)\0", lambda m: "<code>" + html.escape(code[int(m[1])], quote=False) + "</code>", s)

def figure(m):
    return f'<figure><img src="{(root / "docs" / m[2]).as_uri()}"><figcaption>{inline(m[1])}</figcaption></figure>'

begins = re.compile(r"\s*([-*] |\d+\. |#+ |\||> |```|!\[)")       # a line that is a block of its own, not the rest of the one before

def blocks(text, plan):
    lines, out, i = text.split("\n"), [], 0
    def whole(i):       # a paragraph or a point of a list may go on over several lines
        j = i + 1
        while j < len(lines) and lines[j].strip() and not begins.match(lines[j]): j += 1
        return " ".join(x.strip() for x in lines[i:j]), j
    while i < len(lines):
        l = lines[i]
        if l.startswith("```"):
            j = next(k for k in range(i + 1, len(lines)) if lines[k].startswith("```"))
            out.append("<pre>" + html.escape("\n".join(lines[i + 1:j]), quote=False) + "</pre>"); i = j + 1; continue
        if l.startswith("|"):
            rows = []
            while i < len(lines) and lines[i].startswith("|"):
                rows.append([inline(c.strip()) for c in lines[i].strip().strip("|").split("|")]); i += 1
            row = lambda cells, t: "<tr>" + "".join(f"<{t}>{c}</{t}>" for c in cells) + "</tr>"
            out.append(f'<table class="c{len(rows[0])}"><thead>{row(rows[0], "th")}</thead><tbody>' + "".join(row(r, "td") for r in rows[2:]) + "</tbody></table>"); continue
        if l.startswith("!["):
            shots = [figure(m) for m in re.finditer(r"!\[([^\]]*)\]\(([^)]+)\)", l)]
            out.append(f'<div class="shots n{len(shots)}">{"".join(shots)}</div>'); i += 1; continue
        point = re.match(r"(\s*)([-*]|\d+\.) (.*)", l)
        if point:
            t, i = whole(i); mark = point[2] if point[2][0].isdigit() else "•"
            t = t.strip()[len(point[2]) + 1:]
            out.append(f'<div class="point{" in" if len(point[1]) > 1 else ""}"><i>{mark}</i><div>{inline(t)}</div></div>'); continue
        if l.startswith("## "):
            t = l[3:]
            if plan: out.append(f'<div class="title"><p class="small">{small(small_titles.get(t, "Development plan"))}</p><h2 id="{anchor(t)}">{inline(t)}</h2></div>')
            else: out.append(f'<div class="title flow"><h2 id="{anchor(t)}">{inline(t)}</h2></div>')
        elif l.startswith("#### "): out.append(f'<h4 id="{anchor(l[5:])}">{inline(l[5:])}</h4>')
        elif l.startswith("### "): out.append(f'<h3 id="{anchor(l[4:])}">{inline(l[4:])}</h3>')
        elif l.startswith("> "): out.append(f'<p class="lead">{inline(l[2:])}</p>')
        elif l.strip():
            t, i = whole(i); out.append(f"<p>{inline(t)}</p>"); continue
        i += 1
    return out

style = """
@page { size: A4; margin: 0 } * { box-sizing: border-box } html, body { margin: 0; -webkit-print-color-adjust: exact; print-color-adjust: exact }
body { font: 11.4pt/16.6pt Inter, "Segoe UI", sans-serif; color: #203832 } body.flow { font-size: 10.5pt; line-height: 15pt }
.sheet { position: relative; width: 210mm; height: 296.9mm; overflow: hidden; break-after: page } .sheet:last-child { break-after: auto }
.band { height: 54pt; background: #0F2822; color: #fff; padding: 0 39pt; display: flex; align-items: center; justify-content: space-between; font-weight: 700; font-size: 14.4pt }
.band span:first-child::before { content: ""; display: inline-block; width: 5pt; height: 18pt; background: #FF3F52; margin-right: 8pt; vertical-align: -3pt } .band span:last-child { font-size: 9pt; color: #D8EFE6 }
.page { position: absolute; left: 39pt; right: 39pt; top: 67pt; height: 726pt; overflow: hidden }
.foot { position: absolute; left: 39pt; right: 39pt; bottom: 18pt; border-top: .6pt solid #BCD0C7; padding-top: 7pt; display: grid; grid-template-columns: 1fr 1fr 1fr; font-size: 8.8pt; font-weight: 700; color: #526962 }
.foot a { text-align: center; text-decoration: none } .foot span:last-child { text-align: right; color: #0F2822 }
.small { margin: 0; color: #D6283F; font-weight: 700; font-size: 8.6pt; text-transform: uppercase } h1, h2 { margin: 2pt 0 9pt; font-size: 24pt; line-height: 30pt; color: #0F2822 }
.title.flow { margin-top: 15pt } .title.flow:first-child { margin-top: 0 } .title.flow h2 { font-size: 18pt; line-height: 23pt; margin: 0 0 7pt }
.go-on { margin: 0 0 6pt; color: #D6283F; font-weight: 700; font-size: 8.6pt; text-transform: uppercase }
.lead { margin: 0 0 13pt; padding: 10pt 14pt 11pt 12pt; background: #E9F4EF; border-left: 3pt solid #00654F; font-size: 11.6pt; line-height: 16.8pt }
.new { font-size: 10pt; line-height: 14.2pt; margin: 0 0 11pt } h3 { margin: 13pt 0 6pt; padding-left: 7pt; border-left: 3pt solid #D6283F; font-size: 14.4pt; line-height: 13pt; color: #0F2822 } h4 { margin: 11pt 0 4pt; font-size: 11.4pt; line-height: 14pt; color: #0F2822 }
.flow h3 { font-size: 12.6pt }
p { margin: 0 0 9.4pt } b { color: #0A4538 } a { color: #00654F } code { font: 10.2pt "DejaVu Sans Mono", Consolas, monospace; color: #004D40 } .flow code { font-size: 9.6pt }
.point { display: flex; margin: 0 0 4.6pt } .point i { flex: none; width: 15pt; font-style: normal; font-weight: 700; color: #D6283F } .point.in { margin-left: 15pt } .point + p { margin-top: 9.4pt }
pre { margin: 2pt 0 12pt; padding: 9pt 12pt; background: #0F2822; color: #fff; font: 9.4pt/14.4pt "DejaVu Sans Mono", Consolas, monospace; white-space: pre-wrap }
table { width: 100%; border-collapse: collapse; margin: 2pt 0 10pt; font-size: 9.4pt; line-height: 12.2pt } th { background: #0F2822; color: #fff; text-align: left; font-weight: 700 }
th, td { padding: 3.2pt 7pt; vertical-align: top } td code, td a { overflow-wrap: anywhere } td { border-bottom: .6pt solid #BCD0C7 } tr:nth-child(even) td { background: #F4FAF7 } td:first-child { font-weight: 600; color: #0F2822 } td code { font-size: 8.8pt }
.c2 td:first-child { width: 38% } .flow .c2 td:first-child { width: 47% }
.shots { display: grid; gap: 12pt; margin: 4pt 0 10pt } .n2 { grid-template-columns: 1fr 1fr } figure { margin: 0 } img { display: block; width: 100%; aspect-ratio: 16 / 9; border: .6pt solid #BCD0C7 } figcaption { margin-top: 3pt; font-size: 8.8pt; line-height: 12pt; color: #526962 }
"""
# puts the blocks on sheets: a chapter of the plan on a new one, no heading alone at the bottom, long tables go on with their first line
script = """
const from = document.getElementById('all'), sheets = [], el = (t, c) => { const e = document.createElement(t); e.className = c || ''; return e };
let page, chapter = '';
const sheet = () => { const s = el('div', 'sheet'); s.innerHTML = BAND; page = el('div', 'page'); s.append(page); document.body.append(s); sheets.push(s) };
const bottom = () => page.getBoundingClientRect().bottom - page.lastElementChild.getBoundingClientRect().bottom, full = () => bottom() < 2;
const heading = e => e && (/^H[34]$/.test(e.tagName) || e.classList.contains('title'));
const next = () => {
  const take = []; while (page.children.length > 1 && heading(page.lastElementChild)) { take.unshift(page.lastElementChild); page.lastElementChild.remove() }
  sheet(); if (!take.length || !take[0].classList.contains('title')) { const g = el('p', 'go-on'); g.textContent = chapter + ' / continued'; page.append(g) } page.append(...take);
};
for (const b of [...from.children]) {
  if (b.classList.contains('title')) {
    chapter = b.querySelector('h1, h2').textContent;
    if (!page || !b.classList.contains('flow')) sheet();
    page.append(b); if (page.children.length > 1 && bottom() < 90) { b.remove(); sheet(); page.append(b) } continue;
  }
  if (b.tagName !== 'TABLE') { page.append(b); if (full()) { b.remove(); next(); page.append(b) } continue }
  const rows = [...b.tBodies[0].rows]; let t; const start = () => { t = b.cloneNode(true); t.tBodies[0].replaceChildren(); page.append(t) }; start();
  for (const r of rows) { t.tBodies[0].append(r); if (full()) { r.remove(); if (!t.tBodies[0].rows.length) t.remove(); next(); start(); t.tBodies[0].append(r) } }
}
from.remove();
sheets.forEach((s, i) => { const f = el('div', 'foot'), n = x => String(x).padStart(2, '0'); f.innerHTML = FOOT + '<span>' + n(i + 1) + ' &nbsp;/&nbsp; ' + n(sheets.length) + '</span>'; s.append(f) });
"""

def page_of(source, red):
    """The whole book as one page, and what its first lines say about its version."""
    text, plan = (root / "docs" / source).read_text(encoding="utf-8"), source == "ALPHA-4-HANDOFF.md"
    title = re.match(r"# (.+)", text)[1]
    day, month, year = re.search(r"(\d{1,2}) (January|February|March|April|May|June|July|August|September|October|November|December) (\d{4})", text).groups()
    top, body = text.split("\n## ", 1)
    if plan:
        version = "REV " + re.search(r"Revision ([\d.]+) · ", text)[1]
        parts = blocks("## " + body, True)
        parts[2:2] = [f'<p class="new">{inline(p)}</p>' for p in top.split("\n") if p.startswith("**")]     # what is new: under the first chapter's lead
    else:
        version = "VERSION 0.9"
        parts = [f'<div class="title"><p class="small">{small(red)}</p><h1>{inline(title)}</h1></div>'] + blocks(top.split("\n", 1)[1], False) + blocks("## " + body, False)
    band = '<div class="band"><span>ARCADE GAMES</span><span>VERSION 3 &nbsp;&nbsp;/&nbsp;&nbsp; ALPHA 4 &nbsp;&nbsp;/&nbsp;&nbsp; WINDOWS x64</span></div>'
    foot = f'<span>{version} &nbsp;&nbsp;/&nbsp;&nbsp; {day} {month[:3].upper()} {year}</span><a href="{github}docs/{source}">This page on GitHub &nbsp;&gt;</a>'
    return f"""<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><title>{html.escape(title)} | {version.capitalize()}</title><style>{style}</style></head>
<body class="{'plan' if plan else 'flow'}"><div id="all">{"".join(parts)}</div><script>const BAND = {band!r}, FOOT = {foot!r};{script}</script></body></html>""", version

browser = next((p for p in (pathlib.Path(os.environ.get(v, "C:/none")) / b for v in ("ProgramFiles", "ProgramFiles(x86)", "LOCALAPPDATA")
                            for b in ("Google/Chrome/Application/chrome.exe", "Microsoft/Edge/Application/msedge.exe")) if p.is_file()), None)
if not browser:
    sys.exit("STOP: Chrome or Edge is needed.")
word = (sys.argv[1] if len(sys.argv) > 1 else "").lower()
for source, (target, red) in books.items():
    if word not in target.lower():
        continue
    page, version = page_of(source, red)
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as work:
        work = pathlib.Path(work)
        (work / "page.html").write_text(page, encoding="utf-8")
        if os.environ.get("AG_PDF_HTML"):
            (pathlib.Path(os.environ["AG_PDF_HTML"]) / (target[:-4] + ".html")).write_text(page, encoding="utf-8")
        subprocess.run([str(browser), "--headless=new", "--disable-gpu", "--no-first-run", f"--user-data-dir={work / 'browser'}", "--no-pdf-header-footer",
                        "--generate-pdf-document-outline", "--virtual-time-budget=8000", f"--print-to-pdf={work / 'page.pdf'}", (work / "page.html").as_uri()],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)
        made = (work / "page.pdf").read_bytes()
    if not made.startswith(b"%PDF"):
        sys.exit(f"STOP: the browser made no PDF of {source}.")
    (root / "docs" / target).write_bytes(made)
    print(f"{target}: {version.lower()}, {len(re.findall(rb'/Type ?/Page[^s]', made))} pages, {len(made) // 1024} KB")
