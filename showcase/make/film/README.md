# The film, the loops and the cards

[film.sh](../film.sh) draws them from the scenes in this folder: `film.js` and `ways.js`, the machines in `devices.js`, the words in `text.LANG.json`, the numbers in `numbers.json`. The recordings that they show are in `in/`; [inputs.sh](inputs.sh) makes them from the raw screen recordings.

Not in this repository:

| File | What it is | Why it is not here |
|---|---|---|
| `in/tablet-start.mp4` | The first seconds of the app on the tablet, with the start picture of Google's system | We show that picture only where "Not an official Google project" stands beside it, and never as a file of its own. `inputs.sh` makes the file from a screen recording of the tablet that shows the app from its start to the desktop |
| `in/start-page.LANG.webp` | The start page of the browser version, in four languages | It comes when that page is online |

Without the first file, `film.sh` cannot draw the film and `way-app`; without the second, the film and `way-web`. The finished ones are in [showcase/](../..).
