// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// timer-worker.ts: tells the page when a time is over (timers.ts).
self.onmessage = ({ data: [id, ms] }) => { setTimeout(() => self.postMessage(id), ms); };
