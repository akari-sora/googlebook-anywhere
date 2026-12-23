// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// site.js: copy buttons, the pictures on the machines, and the bars that run at true speed. The page reads the same without it.
"use strict";
const say = document.currentScript.dataset, all = (q, e = document) => [...e.querySelectorAll(q)];

// commands
for (const box of all(".code")) {
	const b = box.querySelector("button") || document.createElement("button"); b.type = "button"; b.textContent = say.copy; b.hidden = false;
	b.onclick = async () => {
		const code = box.querySelector("code");
		try { await navigator.clipboard.writeText(code.textContent.trim()); b.textContent = say.copied; setTimeout(() => (b.textContent = say.copy), 1600); }
		catch { getSelection().selectAllChildren(code); }
	};
	box.append(b);
}

// the language menu closes like any menu
const lang = document.querySelector(".lang");
if (lang) { addEventListener("click", (e) => { if (!lang.contains(e.target)) lang.open = false; }); lang.onkeydown = (e) => { if (e.key === "Escape") { lang.open = false; lang.firstElementChild.focus(); } }; lang.addEventListener("focusout", (e) => { if (e.relatedTarget && !lang.contains(e.relatedTarget)) lang.open = false; }); }

// the screens: they play while one can see them, and stand still when the visitor wants that
const films = all(".glass video"), still = document.querySelector("#still"), seen = new Set();
if (still) {
	let rest = matchMedia("(prefers-reduced-motion: reduce)").matches;
	const act = () => { document.body.classList.toggle("resting", rest); still.textContent = rest ? still.dataset.off : still.dataset.on; for (const v of films) if (!rest && seen.has(v)) v.play().catch(() => {}); else v.pause(); };
	const eye = new IntersectionObserver((es) => { for (const e of es) e.isIntersecting ? seen.add(e.target) : seen.delete(e.target); act(); }, { threshold: 0.2 });
	for (const v of films) {
		const from = +v.dataset.from, start = () => { if (v.currentTime < from) v.currentTime = from; };
		if (v.readyState) start(); else v.addEventListener("loadedmetadata", start, { once: true });
		v.addEventListener("ended", () => setTimeout(() => { v.currentTime = from; act(); }, 1800));
		eye.observe(v);
	}
	still.onclick = () => { rest = !rest; act(); };
	still.hidden = false;
	act();
}

// the short clips in the text: they run while one can see them, until somebody stops them
if (!matchMedia("(prefers-reduced-motion: reduce)").matches) {
	const eye = new IntersectionObserver((es) => { for (const { target: v, isIntersecting: here } of es) if (here && !v.dataset.stopped) v.play().catch(() => {}); else if (!here && !v.paused) { v.dataset.left = 1; v.pause(); } }, { threshold: 0.4 });
	for (const v of all("main video[loop]")) { v.addEventListener("pause", () => { if (v.dataset.left) delete v.dataset.left; else v.dataset.stopped = 1; }); v.addEventListener("play", () => delete v.dataset.stopped); eye.observe(v); }
}

// the waits: every bar grows for exactly as long as it stands for
for (const race of all(".race")) {
	const b = race.querySelector("button"), lanes = all(".lane", race).map((l) => ({ b: l.querySelector("b"), text: l.querySelector("b").textContent, from: +l.dataset.s, to: +(l.dataset.till || l.dataset.s), bar: l.querySelector(".run"), till: l.querySelector(".till") }));
	const max = Math.max(...lanes.map((l) => l.to)), unit = race.dataset.unit, name = b.textContent; let frame = 0;
	const end = () => { cancelAnimationFrame(frame); frame = 0; b.textContent = name; for (const l of lanes) { l.b.textContent = l.text; l.bar.style.transform = ""; if (l.till) l.till.style.transform = ""; } };
	b.onclick = () => {
		if (frame) return end();
		b.textContent = b.dataset.stop; const t0 = performance.now();
		const step = (now) => {
			const t = Math.max(0, (now - t0) / 1000);
			for (const l of lanes) {
				l.bar.style.transform = `scaleX(${Math.min(1, t / l.from)})`; if (l.till) l.till.style.transform = `scaleX(${Math.min(1, t / l.to)})`;
				l.b.textContent = t < l.from ? unit.replace("#", t.toFixed(1)) : l.text;
			}
			if (t < max) frame = requestAnimationFrame(step); else end();
		};
		frame = requestAnimationFrame(step);
	};
	b.hidden = false;
}

// the film: until it plays, its picture is the button, with the mark that is drawn on it. Without this script the video has its controls
for (const p of all(".play")) { const v = p.parentElement.querySelector("video"); p.hidden = false; v.controls = false; p.onclick = () => { p.hidden = true; v.controls = true; v.play().catch(() => {}); v.focus(); }; }

// a page of text: the list of its headings is folded on a narrow window, and shows where one is
const toc = document.querySelector(".headings");
if (toc) {
	const wide = matchMedia("(min-width: 1181px)"), fold = () => (toc.open = wide.matches); fold(); wide.onchange = fold;
	toc.firstElementChild.onclick = (e) => { if (wide.matches) e.preventDefault(); };
	const links = all("a", toc), at = links.map((a) => document.getElementById(decodeURIComponent(a.hash.slice(1)))); let wait = 0;
	const mark = () => { wait = 0; let n = -1; at.forEach((h, i) => { if (h && h.getBoundingClientRect().top < 140) n = i; }); links.forEach((a, i) => (i === n ? a.setAttribute("aria-current", "true") : a.removeAttribute("aria-current"))); };
	addEventListener("scroll", () => { wait ||= requestAnimationFrame(mark); }, { passive: true }); mark();
}
