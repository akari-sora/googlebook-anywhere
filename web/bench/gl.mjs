// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// gl.mjs: what the browser of a bench tool draws with: the processor, unless the run names the graphics chip (--gl chip, or GL=chip for the
// scripts). On a computer that others use too, the chip may belong to somebody. A time that is to be published says which one it was.
const FLAGS = { software: ["--use-angle=swiftshader", "--enable-unsafe-swiftshader"], chip: ["--use-angle=metal", "--enable-gpu", "--ignore-gpu-blocklist"] };
/** Chrome's flags for `how`; says on stderr what it is. */
export function gl(how = process.env.GL || "software") { if (!Object.hasOwn(FLAGS, how)) throw new Error(`--gl is software or chip, not ${how}`); console.error(`drawn by the ${how === "chip" ? "graphics chip" : "processor"}`); return FLAGS[how]; }
