// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// early.js: runs before the page is painted. Someone who has an image here goes straight to the desktop, without a glimpse of the start page.
{ const h = document.documentElement; h.dataset.view = "start"; try { if (localStorage.getItem("gbos-had-image")) h.dataset.view = "desktop"; } catch {} h.dataset.words = "wait"; setTimeout(() => { delete h.dataset.words; }, 1500); }
