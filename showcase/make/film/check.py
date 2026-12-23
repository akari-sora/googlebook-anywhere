#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""Do the film's words and numbers still agree with the front pages? No packages needed; film.sh runs it first.

- every number in numbers.json that comes from a README stands on the front page, the benchmarks page or the page of the browser module, in all four languages
- the recording of the Mac app is the start that its results file names, with its time
- the start on the Mac stands on the page of that module in one row with the number of its runs, in all four languages
- every number that comes from the start page of the version on the web stands there in each language, if its words are in this repository
- the time of the recording in the first scene is, rounded, the one that the film names for the page on the web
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
stands = lambda number, page: re.search(rf"(?<![\d.]){re.escape(number)}(?!\.?\d)", page)  # not as a part of a longer number: 15 seconds are not 5, and 100 rounds are not 10
compared = {k: v for k, v in V.items() if "README.md" in v["from"] and k != "mac_runs"}
for k, v in compared.items():
    for lang, page in pages.items():
        want = f"{v['value']}{unit[lang]}" if v.get("unit") == "s" else str(v["value"])
        if not stands(want, page): bad.append(f"{k}: '{want}' is on none of the {lang} pages")
if round(V["clock"]["value"], 1) != V["hosted"]["value"]: bad.append(f"clock: the recording has {V['clock']['value']} s, but the film says about {V['hosted']['value']} s")
words = root / "web/site/words.ts"; hosted = {k: v for k, v in V.items() if "web/site/words.ts" in v["from"]} if words.exists() else {}
unit_there = {"en": " seconds", "zh-TW": " 秒", "zh-CN": " 秒", "ja": "秒"}
for lang in T if hosted else ():
    page = re.search(rf'^\t"?{lang}"?: \{{\n(.*?)^\t\}}', words.read_text(), re.M | re.S)
    for k, v in hosted.items():
        want = f"{v['value']}{unit_there[lang]}"
        if not page or not stands(want, page[1]): bad.append(f"{k}: '{want}' is not on the {lang} start page of the version on the web")
for lang in T:
    rows = [r.split("|") for r in at("mac/README", lang).read_text().splitlines() if r.startswith("|") and stands(f"{V['mac_start']['value']}{unit[lang]}", r)]
    if len(rows) != 1 or not stands(str(V["mac_runs"]["value"]), rows[0][-2]): bad.append(f"mac_start: no row of the {lang} page of the Mac has {V['mac_start']['value']} s with {V['mac_runs']['value']} runs")
starts = json.loads((root / "showcase/results/2026-12-24-mac-film-starts.json").read_text()); shown = [s for s in starts["starts"] if s["in_the_film"]]
if [s["start"] for s in shown] != [starts["in_the_film"]] or round(shown[0]["login_screen_s"], 2) != V["mac_shown"]["value"]: bad.append(f"mac_shown: the film says {V['mac_shown']['value']} s, the results file {[s['login_screen_s'] for s in shown]}")
if N["repository"] not in pages["en"]: bad.append(f"address {N['repository']} is not in the front page")
for lang, page in pages.items():
    card = {s.split("-or-later")[0] for k in ("small", "smallSquare") for s in T[lang]["end"][k][:1]}; section = re.search(r"^## (?:License|授權|许可|ライセンス).*?\n+(\S+?)-or-later", page, re.M)
    if not section or card != {section[1]}: bad.append(f"{lang}: the end card says {card}, the front page {section and section[1]}")
NAMES = r"Android 17|Spin 714|Tab S9|M6|GPL-3\.0|\b2 回目|1 台|起動 1 回"  # the last three are Japanese words, not measurements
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
print("\n".join(bad) if bad else f"film texts: {len(T)} languages, {len(compared) + len(hosted)} numbers, all as on the pages"); sys.exit(bool(bad))
