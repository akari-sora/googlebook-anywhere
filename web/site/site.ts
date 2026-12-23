// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// site.ts: the page around the machine when it comes from a web address. It says what is needed, asks the browser before anyone
// downloads 7.7 GB, gets the page "cross-origin isolated" through sw.js (one reload, on the first visit only), and then starts gbos.ts.
import { helper, type Finding, look, roomy, verdict, within } from "/checks.ts";
import { end, play } from "/recording.ts";
import { language } from "/first-start.ts";
import { have, hear } from "/parts.ts";
import { type Key, WORDS } from "/words.ts";
const root = document.documentElement, by = (id: string) => document.getElementById(id)!, bring = by("bring"), pick = by("file") as HTMLInputElement;
const kept = (k: string, v?: string | null, store: Storage = localStorage) => { try { if (v === undefined) return store.getItem(k); if (v === null) store.removeItem(k); else store.setItem(k, v); } catch {} return null; }, TERMS = "https://developers.google.com/googlebook";

// --- the words
let lang = kept("gbos-lang") ?? language(navigator.languages); if (!Object.hasOwn(WORDS, lang)) lang = "en";
let said: [Key, Record<string, string>][] = [["checking", {}]], tone = "";
const word = (k: Key, fill: Record<string, string> = {}) => WORDS[lang][k].replace(/\{(\w+)\}/g, (_, n) => fill[n] ?? "");
function write() {
	root.lang = lang; document.title = word("pageTitle"); Object.defineProperty(navigator, "languages", { configurable: true, get: () => [lang] }); // first-start.ts asks there
	for (const e of document.querySelectorAll<HTMLElement>("[data-w]")) {
		const [text, rest] = word(e.dataset.w as Key, { link: "\0" }).split("\0"); e.textContent = text; // {link}: the way to Google's own page with the terms
		if (rest !== undefined) e.append(Object.assign(document.createElement("a"), { href: TERMS, target: "_blank", rel: "noopener noreferrer", textContent: word("termsLink") }), rest);
	}
	for (const e of document.querySelectorAll<HTMLElement>("[data-n]")) e.textContent = word("seconds", { n: e.dataset.n! });
	by("film").setAttribute("aria-label", word("filmLabel")); by("langs").setAttribute("aria-label", word("language"));
	for (const b of document.querySelectorAll<HTMLElement>("#langs button")) b.setAttribute("aria-pressed", String(b.dataset.lang === lang));
	const fit = by("fit"); fit.dataset.tone = tone; fit.replaceChildren(...said.map(([k, f]) => Object.assign(document.createElement("p"), { textContent: word(k, f) }))); delete root.dataset.words;
}
const tell = (how: "good" | "care" | "stop", ...what: (Key | [Key, Record<string, string>])[]) => { tone = how; said = what.map((w) => (typeof w === "string" ? [w, {}] : w)); write(); };
by("langs").addEventListener("click", (e) => {
	const to = (e.target as HTMLElement).dataset.lang; if (!to || to === lang) return; kept("gbos-lang", to); lang = to;
	if (started && !pick.disabled) location.reload(); else write(); // the words beside the chooser are set once: a page that has not begun to read the file can start again
});

// --- the machine's own files, fetched while the visitor still waits for Google's
const here = (name: string) => new URL(`./${name}`, import.meta.url), why = (e: any) => `${String(e?.message ?? e).replace(/[.\s]*$/, "")}. `;
let early: Promise<void> | null = null;
function ahead() {
	early ??= (async () => { const cfg = await (await fetch(here("config.json"))).json(); await Promise.all([have(cfg.parts, document.baseURI), ...["kernel.wasm", "virgl/virgl.wasm"].map(async (f) => { await (await fetch(here(f))).arrayBuffer(); })]); })();
	early.catch(() => { early = null; }); // gbos.ts asks for them again, and says why it does not work
}

/**
 * Said under the picture on every visit that has to load something, but only when there is nothing else to wait for: how much is there of the disks
 * (parts.ts) and of the big files that sw.js loads. A file can be asked for twice at the same time: the one that is further counts. And the number
 * never goes back, also when one more file joins in.
 */
let most = 0; const come = new Map<string, [got: number, of: number]>(), fetching = () => {
	const p = by("parts"), sum = (i: 0 | 1) => [...come.values()].reduce((n, x) => n + x[i], 0), got = sum(0), of = sum(1); p.hidden = got >= of || !bring.hidden; most = p.hidden ? 0 : Math.max(most, Math.floor((got / of) * 100)); if (!p.hidden) p.textContent = word("parts", { p: String(most) });
}, comes = (what: string, got: number, of: number) => { come.set(what, [what === "" ? got : Math.max(got, come.get(what)?.[0] ?? 0), of]); fetching(); };
hear((_, got, of) => comes("", got, of)); navigator.serviceWorker?.addEventListener("message", (e) => { if (e.data?.of) comes(e.data.path, e.data.got, e.data.of); });

// --- the page
/** The three steps: one is open, those before it are done. */
const step = (id: "get" | "choose") => { let past = true; for (const li of document.querySelectorAll("#steps > li")) { if (li.id === id) past = false; li.className = li.id === id ? "now" : past ? "done" : ""; } };
let started = false;
const view = () => { root.dataset.view = started && bring.hidden && kept("gbos-had-image") ? "desktop" : "start"; if (root.dataset.view === "desktop") end(); fetching(); };
function stop(no: Finding | "helper") { tell("stop", no); root.dataset.view = "start"; root.dataset.fit = "no"; void play(); }

/** True when the page may use shared memory. Else the service worker is made ready, which sends the headers for it, and the page loads once more. */
async function isolated() {
	const reg = await helper(navigator.serviceWorker, location.href);
	if (reg.waiting && navigator.serviceWorker.controller && tries() < 2) { // a newer version of the page, fetched on an earlier visit: taken now, before a machine runs
		const taken = new Promise((r) => { navigator.serviceWorker.addEventListener("controllerchange", r, { once: true }); setTimeout(r, 5000); }); reg.waiting.postMessage("now"); await taken; return again();
	}
	if (globalThis.crossOriginIsolated) return true;
	await navigator.serviceWorker.ready; return tries() < 3 ? again() : false; // ready: it is active, and the next load goes through it
}
/**
 * How often in a row the page has loaded itself again, so that a browser in which it does not help is not reloaded for ever. It is in the address
 * (`go`, dropped when the page starts) and not in sessionStorage: the page with shared memory and the one without live in two processes, and Chrome 159
 * was seen to show one of them what the other had removed. After an update and a reload without the cache, the page then took itself for tried and stopped.
 */
const tries = () => +new URLSearchParams(location.search).get("go")! || 0;
/**
 * Loads the page once more; false when that did not happen. Under another address, in place of this one in the tab's history, and not with
 * location.reload(): Chrome 159 would keep this document, which is not isolated, in its back/forward cache under the same history entry, and
 * bring it back when the visitor reloads. On the third time the page stayed like that, and beside a running machine a reload did nothing.
 */
async function again() { const u = new URL(location.href); u.searchParams.set("go", String(tries() + 1)); location.replace(u); await new Promise((r) => setTimeout(r, 10000)); return false; }

async function main() {
	write(); const { no, care } = verdict(look()); if (no) return stop(no);
	// A time limit, because `ready` never comes when the service worker cannot be installed: for some minutes after an update a host may still give out the old
	// index.html beside the new sw.js. If it is only slow, the page still loads itself again when it is there.
	if (!(await within(isolated(), 20000, false).catch(() => false))) return stop("helper");
	if (!kept("gbos-had-image") && !(await roomy(navigator.storage))) return stop("storage"); // asked before the download only: later the files are there
	tell(care.length ? "care" : "good", care.length ? care[0] : "fine", ...care.slice(1), "needs"); root.dataset.fit = "yes";
	// What the machine is started with; a test (dev=1) may say otherwise. `go` was only for again().
	const given = new URLSearchParams(location.search), q = new URLSearchParams(given.get("dev") === "1" ? given : undefined), set = (k: string, v: string) => { if (!q.has(k)) q.set(k, v); };
	// kw.smp=boot: else the kernel starts its other processors when the first one rests. With every disk in this browser it never waits for
	// one, so it never rests: the whole first start ran on one processor and took 4.5 times as long.
	q.delete("go"); set("image", "own"); set("cpus", navigator.hardwareConcurrency >= 8 ? "8" : "4"); set("add", "gbos.setup=skip kw.smp=boot"); set("snap", "auto"); for (const k of ["why", "times"]) if (given.has(k)) q.set(k, given.get(k)!); history.replaceState(null, "", `?${q}`);
	new MutationObserver(view).observe(bring, { attributes: true, attributeFilter: ["hidden"] }); started = true; if (root.dataset.view === "start") void play();
	by("google").addEventListener("click", () => { ahead(); setTimeout(step, 400, "choose"); }); by("have").addEventListener("click", () => { ahead(); step("choose"); pick.focus(); }); by("need").addEventListener("click", () => { step("get"); by("google").focus(); });
	pick.addEventListener("change", () => { ahead(); step("choose"); });
	for (const k of ["dragover", "drop"]) addEventListener(k, (e: any) => { e.preventDefault(); if (k !== "drop" || bring.hidden || pick.disabled || !e.dataTransfer?.files.length) return; pick.files = e.dataTransfer.files; pick.dispatchEvent(new Event("change")); });
	await import("/gbos.ts");
}
by("host").textContent = location.host; by("path").textContent = location.pathname.replace(/\/(index\.html)?$/, ""); // in the drawn window
by("full").addEventListener("click", () => by("typing").hidden && void by("s").requestFullscreen({ navigationUI: "hide" }).then(() => by("s").focus(), () => {})); // later the button is keyboard.ts's
main().catch((e) => { root.dataset.view = "start"; tell("stop", [/^parts\//.test(e?.message) ? "partsFailed" : "broken", { why: why(e) }]); });
