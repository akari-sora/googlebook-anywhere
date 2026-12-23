# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""The parts of the start page that are more than words: the drawn machines, the waits as bars, and the table of the layers."""
import json
from pathlib import Path

MACHINES = json.loads((Path(__file__).resolve().parent / "machines.json").read_text(encoding="utf-8"))
ON_PAGE = {"browser": ("monitor", "browser-poster.webp"), "mac": ("mac", "mac-poster.webp"), "pc": ("laptop", "pc-welcome.webp"), "tablet": ("tablet", "tablet-poster.webp")}


def place(name):
    """Where the screen of a machine is, as a style."""
    m = MACHINES[name]
    return f'left:{m["x"]:.3f}%;top:{m["y"]:.3f}%;width:{m["w"]:.3f}%;height:{m["h"]:.3f}%'


def device(page, up):
    """The machine beside the title of a page."""
    if page not in ON_PAGE:
        return ""
    name, picture = ON_PAGE[page]
    shape = "glass round" if name == "tablet" else "glass"
    return f'<div class="machine">{MACHINES[name]["svg"]}<div class="{shape}" style="{place(name)}"><img src="{up}assets/{picture}" alt=""></div></div>'


def races(words, numbers):
    """The waits side by side; site.js lets each bar run at its true speed. The words have a # where a time goes."""
    out = []
    for race, times in zip(words["races"], numbers):
        longest = max(float(time) for lane in times for time in lane)
        lanes, where = "", race["where"]
        for time in (time for lane in times for time in lane):
            where = where.replace("#", time, 1)
        for i, ((name, text), lane) in enumerate(zip(race["lanes"], times)):
            for time in lane:
                text = text.replace("#", time, 1)
            seconds, till = float(lane[0]), float(lane[-1]) if len(lane) > 1 else None
            more = f'<i class="till" style="width:{till / longest * 100:.2f}%"></i>' if till else ""
            lanes += (f'<div class="lane{" ours" if i < len(times) - 1 else ""}" data-s="{seconds}"' + (f' data-till="{till}"' if till else "") + f"><p><span>{name}</span><b>{text}</b></p>"
                      f'<div class="track">{more}<i class="run" style="width:{seconds / longest * 100:.2f}%"></i></div></div>')
        button = race["do"].replace("#", str(round(longest)))
        notes = "".join(f"<li>{note}</li>" for note in race.get("notes", ()))
        out.append(f'<div class="race" data-unit="{words["unit"]}"><div><h3>{race["h"]}</h3><p class="where">{where}</p>'
                   f'<button type="button" data-stop="{words["stop"]}" hidden>{button}</button></div><div class="lanes">{lanes}' + (f'<ul class="notes">{notes}</ul>' if notes else "") + "</div></div>")
    return "\n".join(out)


def layers(table):
    """Who made which layer, for each way."""
    kinds = ("google", "here", "others", "there")
    out = '<div class="layers"><div class="labels" aria-hidden="true"><span class="of"></span>' + "".join(f'<p class="of">{row[0]}</p>' for row in table["rows"]) + "</div>"
    for column, head in enumerate(table["heads"]):
        cells = "".join(f'<p class="{kind}"><b>{row[0].splitlines()[0]}</b>{row[1][column]}</p>' for kind, row in zip(kinds, table["rows"]))
        out += f"\n<div><h3>{head}</h3>{cells}</div>"
    return out + "</div>"


def slots(words, numbers):
    out = {"races": races(words, numbers["races"]), "layers": layers(words["layers"])}
    for name, machine in MACHINES.items():
        out.update({name: machine["svg"], f"{name}_at": place(name)})
    return out
