# The film, the loops and the cards

[film.sh](../film.sh) draws them from the scenes in this folder: `film.js` and `ways.js`, the machines in `devices.js`, the words in `text.LANG.json`, the numbers in `numbers.json`. The recordings that they show are in `in/`; [inputs.sh](inputs.sh) makes them from the raw screen recordings.

The start of the Mac app in the film is one of seven, chosen by a rule that was fixed before: [the rule and every start](../../results/2026-12-24-mac-film-starts.json).

Not in this repository:

| File | What it is | Why it is not here |
|---|---|---|
| `in/tablet-start.mp4` | The first seconds of the app on the tablet, with the start picture of Google's system | We show that picture only where "Not an official Google project" stands beside it, and never as a file of its own. `inputs.sh` makes the file from a screen recording of the tablet that shows the app from its start to the desktop |
| The whole recording that `in/mac-start.mp4` was cut from | One start of the Mac app, the whole screen | It also shows the rest of that Mac's screen, so it was deleted after the cut. `in/mac-start.mp4` is what is left of it: 6.4 s from second 2.572 on |

Without the first one, `film.sh` cannot draw the film and `way-app`. The finished ones are in [showcase/](../..).
