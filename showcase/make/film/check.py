#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""Do the film's words and numbers still agree with the front pages? No packages needed; film.sh runs it first.

- every number in numbers.json that comes from a README stands on the front page, the benchmarks page or the page of the browser module, in all four languages, and in the raw results it names
- every number that comes from the start page of the version on the web stands there, if its words are in this repository
- the time of that page before its update, which the film shows, stands in the section about it on the benchmarks page
- the licence on the end card is the one in the licence section of each front page
- the texts of all languages have the same entries, and no digits of their own except in product names
"""
import json, re, sys
from pathlib import Path
here = Path(__file__).resolve().parent; root = here.parents[2]; bad = []
N = json.loads((here / "numbers.json").read_text()); V = N["values"]
T = {lang: json.loads((here / f"text.{lang}.json").read_text()) for lang in ("en", "zh-TW", "zh-CN", "ja")}
at = lambda name, lang: root / (f"{name}.md" if lang == "en" else f"{name}.{lang}.md")
pages = {lang: "\n".join(at(n, lang).read_text() for n in ("README", "docs/BENCHMARKS", "web/README") if at(n, lang).exists()) for lang in T}
unit = {"en": " s", "zh-TW": " 秒", "zh-CN": " 秒", "ja": " 秒"}
compared = {k: v for k, v in V.items() if "README.md" in v["from"] or "the same row" in v["from"]}
for k, v in compared.items():
    for lang, page in pages.items():
        want = f"{v['value']}{unit[lang]}" if v.get("unit") == "s" else str(v["value"])
        if want not in page: bad.append(f"{k}: '{want}' is on none of the {lang} pages")
words = root / "web/site/words.ts"; hosted = {k: v for k, v in V.items() if "web/site/words.ts" in v["from"]} if words.exists() else {}
for k, v in hosted.items():
    page = words.read_text()
    for want in (f"{v['value']} seconds", f"{v['value']} 秒", f"{v['value']}秒"):
        if want not in page: bad.append(f"{k}: '{want}' is not on the start page of the version on the web")
before = {k: v for k, v in V.items() if "#published-page" in v["from"]} if words.exists() else {} # the anchor is the same in all languages, and it stays when the title changes
for k, v in before.items():
    for lang in T:
        page = at("docs/BENCHMARKS", lang); section = re.search(r'^<a id="published-page"></a>\n#+ .*\n((?:(?!#|<a id=).*\n?)*)', page.read_text(), re.M)
        if not section or not re.search(rf"(?<![\d.]){re.escape(str(v['value']))}{unit[lang]}", section[1]): bad.append(f"{k}: '{v['value']}{unit[lang]}' is not in the section published-page of {page.name}")
raw = json.loads((root / "web/bench/results/2026-12-23-return-visit.json").read_text())["statistics"]
for who, first, answer in (("this ", "first", "answer"), ("wasmdroid ", "first_other", "answer_other")):
    line = next(s for s in raw if s.startswith(who)); ms = re.search(r"first ([\d.]+) .*?n=(\d+) answer ([\d.]+) .*?n=(\d+)", line)
    for key, got in ((first, ms[1]), (answer, ms[3])):
        if abs(V[key]["value"] * 1000 - float(got)) > 5: bad.append(f"{key}: {V[key]['value']} s, but the median in the results is {got} ms")
    if {int(ms[2]), int(ms[4])} != {V["runs"]["value"]}: bad.append(f"runs: {V['runs']['value']}, but the results have {ms[2]} and {ms[4]}")
if N["repository"] not in pages["en"]: bad.append(f"address {N['repository']} is not in the front page")
for lang, page in pages.items():
    card = {s.split("-or-later")[0] for k in ("small", "smallSquare") for s in T[lang]["end"][k][:1]}; section = re.search(r"^## (?:License|授權|许可|ライセンス).*?\n+(\S+?)-or-later", page, re.M)
    if not section or card != {section[1]}: bad.append(f"{lang}: the end card says {card}, the front page {section and section[1]}")
NAMES = r"Android 17|Spin 714|Tab S9|M6|GPL-3\.0|\b2 回目|1 台"  # the last two are Japanese words, not measurements
LATER = {"hosted", "content"}  # lines that only appear when their number is there
OPTIONAL = {"size", "squareSize", "doSize", "lastSize", "rowSize", "imageSize", "square"}
def walk(node, where=""):
    if isinstance(node, dict):
        for k, v in node.items(): yield from walk(v, f"{where}.{k}")
    else: yield where, node
keys = {lang: {w for w, _ in walk(t) if w.split(".")[-1] not in OPTIONAL} for lang, t in T.items()}
for lang, t in T.items():
    for w in sorted(keys["en"] ^ keys[lang]): bad.append(f"{lang}: {w} is only in one of en and {lang}")
    for w, v in walk(t):
        for s in v if isinstance(v, list) else [v]:
            if not isinstance(s, str): continue
            if re.search(r"\d", re.sub(NAMES, "", s)): bad.append(f"{lang}{w}: a number that is not in numbers.json: {s}")
            for ref in re.findall(r"\{(\w+)\}", s):
                if ref not in V and ref not in LATER: bad.append(f"{lang}{w}: numbers.json has no {ref}")
print("\n".join(bad) if bad else f"film texts: {len(T)} languages, {len(compared) + len(hosted) + len(before)} numbers, all as on the pages"); sys.exit(bool(bad))
