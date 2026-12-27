#!/usr/bin/env python3
"""Makes docs/Arcade-Games-Development-Plan.pdf from docs/ALPHA-4-HANDOFF.md, in the look Yuri gave it.

    python3 scripts/make_plan_pdf.py            from any folder; needs Chrome or Edge, nothing else

Change the plan in the .md, run this, commit both. Each chapter (##) starts a new page; a long one goes on over several.
The font is Inter when the PC has it, else Segoe UI."""
import html, os, pathlib, re, subprocess, sys, tempfile

root = pathlib.Path(__file__).resolve().parent.parent
source, target = root / "docs/ALPHA-4-HANDOFF.md", root / "docs/Arcade-Games-Development-Plan.pdf"
github = "https://github.com/YuriBoyka-web47/ArcadeRecomp/blob/yuri/alpha-4/"
small_titles = {  # the red line above a chapter's title
    "Start here: build once, play again": "Development plan / Handoff", "What works today": "Project history / Evidence",
    "Developer setup": "Windows build / UCRT64", "First assignment: repeat play": "Test plan / 04A.1-B",
    "How ZIP-only play works": "Code map / Offline pilot", "Next games and automatic setup": "Implementation / 04A.1-C to H",
    "Launcher and design backlog": "Design / Original task references", "Multiplayer and release gates": "Validation / Approval required",
    "Every machine in one launcher": "Machines / New in 1.6", "Engines that still need our menu and look": "Request / For Yuri / New in 1.8",
    "The main goal: one engine for every game": "Direction / M1 to M8 / New in 1.6",
    "Speed plan": "Optimization / S1 to S7 / New in 1.6", "Size plan": "Size management / Z1 to Z6 / New in 1.6"}

def anchor(title):
    return re.sub(r"[^\w\- ]", "", title.lower()).replace(" ", "-")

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

def blocks(text):
    lines, out, i = text.split("\n"), [], 0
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
        if l.startswith("## "):
            t = l[3:]; small = " &nbsp;&nbsp;/&nbsp;&nbsp; ".join(html.escape(x.strip()) for x in small_titles.get(t, "Development plan").split("/"))
            out.append(f'<div class="title"><p class="small">{small}</p><h2 id="{anchor(t)}">{inline(t)}</h2></div>')
        elif l.startswith("#### "): out.append(f'<h4 id="{anchor(l[5:])}">{inline(l[5:])}</h4>')
        elif l.startswith("### "): out.append(f'<h3 id="{anchor(l[4:])}">{inline(l[4:])}</h3>')
        elif l.startswith("> "): out.append(f'<p class="lead">{inline(l[2:])}</p>')
        elif l.strip(): out.append(f"<p>{inline(l)}</p>")
        i += 1
    return out

text = source.read_text(encoding="utf-8")
revision, date = re.search(r"Revision ([\d.]+) · (.+)", text).groups()
day, month, year = date.strip().split()
top, body = text.split("\n## ", 1)
new = [inline(p) for p in top.split("\n") if p.startswith("**")]     # what is new: under the first chapter's lead
parts = blocks("## " + body)
parts[2:2] = [f'<p class="new">{p}</p>' for p in new]

style = """
@page { size: A4; margin: 0 } * { box-sizing: border-box } html, body { margin: 0; -webkit-print-color-adjust: exact; print-color-adjust: exact }
body { font: 11.4pt/16.6pt Inter, "Segoe UI", sans-serif; color: #203832 }
.sheet { position: relative; width: 210mm; height: 296.9mm; overflow: hidden; break-after: page } .sheet:last-child { break-after: auto }
.band { height: 54pt; background: #0F2822; color: #fff; padding: 0 39pt; display: flex; align-items: center; justify-content: space-between; font-weight: 700; font-size: 14.4pt }
.band span:first-child::before { content: ""; display: inline-block; width: 5pt; height: 18pt; background: #FF3F52; margin-right: 8pt; vertical-align: -3pt } .band span:last-child { font-size: 9pt; color: #D8EFE6 }
.page { position: absolute; left: 39pt; right: 39pt; top: 67pt; height: 726pt; overflow: hidden }
.foot { position: absolute; left: 39pt; right: 39pt; bottom: 18pt; border-top: .6pt solid #BCD0C7; padding-top: 7pt; display: grid; grid-template-columns: 1fr 1fr 1fr; font-size: 8.8pt; font-weight: 700; color: #526962 }
.foot a { text-align: center; text-decoration: none } .foot span:last-child { text-align: right; color: #0F2822 }
.small { margin: 0; color: #D6283F; font-weight: 700; font-size: 8.6pt; text-transform: uppercase } h2 { margin: 2pt 0 9pt; font-size: 24pt; line-height: 30pt; color: #0F2822 }
.go-on { margin: 0 0 6pt; color: #D6283F; font-weight: 700; font-size: 8.6pt; text-transform: uppercase }
.lead { margin: 0 0 13pt; padding: 10pt 14pt 11pt 12pt; background: #E9F4EF; border-left: 3pt solid #00654F; font-size: 11.6pt; line-height: 16.8pt }
.new { font-size: 10pt; line-height: 14.2pt; margin: 0 0 11pt } h3 { margin: 13pt 0 6pt; padding-left: 7pt; border-left: 3pt solid #D6283F; font-size: 14.4pt; line-height: 13pt; color: #0F2822 } h4 { margin: 11pt 0 4pt; font-size: 11.4pt; line-height: 14pt; color: #0F2822 }
p { margin: 0 0 9.4pt } b { color: #0A4538 } a { color: #00654F } code { font: 10.2pt "DejaVu Sans Mono", Consolas, monospace; color: #004D40 }
pre { margin: 2pt 0 12pt; padding: 9pt 12pt; background: #0F2822; color: #fff; font: 9.4pt/14.4pt "DejaVu Sans Mono", Consolas, monospace; white-space: pre-wrap }
table { width: 100%; border-collapse: collapse; margin: 2pt 0 10pt; font-size: 9.4pt; line-height: 12.2pt } th { background: #0F2822; color: #fff; text-align: left; font-weight: 700 }
th, td { padding: 3.2pt 7pt; vertical-align: top } td { border-bottom: .6pt solid #BCD0C7 } tr:nth-child(even) td { background: #F4FAF7 } td:first-child { font-weight: 600; color: #0F2822 } td code { font-size: 8.8pt }
.c2 td:first-child { width: 38% }
"""
# puts the blocks on sheets: a chapter on a new one, no heading alone at the bottom, long tables go on with their first line
script = """
const from = document.getElementById('all'), sheets = [], el = (t, c) => { const e = document.createElement(t); e.className = c || ''; return e };
let page, chapter = '';
const sheet = () => { const s = el('div', 'sheet'); s.innerHTML = BAND; page = el('div', 'page'); s.append(page); document.body.append(s); sheets.push(s) };
const full = () => page.lastElementChild.getBoundingClientRect().bottom > page.getBoundingClientRect().bottom - 2;
const next = () => { const last = page.lastElementChild, take = last && /^H[34]$/.test(last.tagName) ? last : null; sheet(); const g = el('p', 'go-on'); g.textContent = chapter + ' / continued'; page.append(g); if (take) page.append(take) };
for (const b of [...from.children]) {
  if (b.className === 'title') { chapter = b.querySelector('h2').textContent; sheet() }
  if (b.tagName !== 'TABLE') { page.append(b); if (full()) { b.remove(); next(); page.append(b) } continue }
  const rows = [...b.tBodies[0].rows]; let t; const start = () => { t = b.cloneNode(true); t.tBodies[0].replaceChildren(); page.append(t) }; start();
  for (const r of rows) { t.tBodies[0].append(r); if (full()) { r.remove(); if (!t.tBodies[0].rows.length) t.remove(); next(); start(); t.tBodies[0].append(r) } }
}
from.remove();
sheets.forEach((s, i) => { const f = el('div', 'foot'), n = x => String(x).padStart(2, '0'); f.innerHTML = FOOT + '<span>' + n(i + 1) + ' &nbsp;/&nbsp; ' + n(sheets.length) + '</span>'; s.append(f) });
"""
band = '<div class="band"><span>ARCADE GAMES</span><span>VERSION 3 &nbsp;&nbsp;/&nbsp;&nbsp; ALPHA 4 &nbsp;&nbsp;/&nbsp;&nbsp; WINDOWS x64</span></div>'
foot = f'<span>REV {revision} &nbsp;&nbsp;/&nbsp;&nbsp; {day} {month[:3].upper()} {year}</span><a href="{github}docs/ALPHA-4-HANDOFF.md">GitHub handoff &nbsp;&gt;</a>'
page = f"""<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><title>Arcade Games development plan | Version 3 · Alpha 4 · Revision {revision}</title><style>{style}</style></head>
<body><div id="all">{"".join(parts)}</div><script>const BAND = {band!r}, FOOT = {foot!r};{script}</script></body></html>"""

browser = next((p for p in (pathlib.Path(os.environ.get(v, "C:/none")) / b for v in ("ProgramFiles", "ProgramFiles(x86)", "LOCALAPPDATA")
                            for b in ("Google/Chrome/Application/chrome.exe", "Microsoft/Edge/Application/msedge.exe")) if p.is_file()), None)
if not browser:
    sys.exit("STOP: Chrome or Edge is needed.")
with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as work:
    work = pathlib.Path(work)
    (work / "plan.html").write_text(page, encoding="utf-8")
    subprocess.run([str(browser), "--headless=new", "--disable-gpu", "--no-first-run", f"--user-data-dir={work / 'browser'}", "--no-pdf-header-footer",
                    "--generate-pdf-document-outline", "--virtual-time-budget=8000", f"--print-to-pdf={work / 'plan.pdf'}", (work / "plan.html").as_uri()],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)
    made = (work / "plan.pdf").read_bytes()
if not made.startswith(b"%PDF"):
    sys.exit("STOP: the browser made no PDF.")
target.write_bytes(made)
print(f"{target.name}: revision {revision}, {len(re.findall(rb'/Type ?/Page[^s]', made))} pages, {len(made) // 1024} KB")
