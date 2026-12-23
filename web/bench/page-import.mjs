// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// page-import.mjs: give the page a recovery file as a user would (the file chooser) and time the import.
//   node page-import.mjs --chrome BIN --url URL (--file recovery.zip | --button 1: the button that gets it from Google) --profile DIR [--until MARK] [--secs 900] [--shots FILE.png] [--room BYTES: from the home screen on, the browser has only so much more room than it uses] [--untick 1: every visit boots]
// Prints the import's own record (partition sizes, stamps, bytes read, ms) and the page's marks.
import { spawn, execFileSync } from "node:child_process";
import { writeFileSync } from "node:fs";
const A = new Map(); for (let i = 2; i < process.argv.length; i += 2) A.set(process.argv[i].replace(/^--/, ""), process.argv[i + 1]);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms)), port = 21000 + Math.floor(Math.random() * 9000), secs = +(A.get("secs") ?? 900), until = A.get("until") ?? "image_ready";
const ch = spawn(A.get("chrome"), ["--headless=new", "--use-angle=metal", "--enable-gpu", "--ignore-gpu-blocklist", "--no-first-run", "--no-default-browser-check", "--disable-background-networking", "--disable-component-update", "--disable-sync", "--mute-audio", "--window-size=1920,1200", `--remote-debugging-port=${port}`, `--user-data-dir=${A.get("profile")}`, "about:blank"], { stdio: "ignore" });
for (const k of ["SIGALRM", "SIGTERM", "SIGINT"]) process.on(k, () => { ch.kill("SIGKILL"); process.exit(1); }); // a browser left behind would hold the profile
let code = 1;
try {
	let t; for (let k = 0; k < 200 && !t; k++) { await sleep(100); try { t = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find((x) => x.type === "page"); } catch {} }
	const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; }); let id = 0; const pend = new Map();
	ws.onmessage = (m) => { const d = JSON.parse(m.data); if (d.id) { pend.get(d.id)?.(d); pend.delete(d.id); } if (d.method === "Runtime.exceptionThrown") console.log("page error", JSON.stringify(d.params.exceptionDetails).slice(0, 400)); };
	const send = (method, params = {}) => new Promise((r) => { pend.set(++id, r); ws.send(JSON.stringify({ id, method, params })); }), ev = async (e) => (await send("Runtime.evaluate", { expression: e, returnByValue: true, awaitPromise: true })).result?.result?.value;
	await send("Runtime.enable"); await send("Page.enable"); await send("DOM.enable"); await send("Page.navigate", { url: A.get("url") });
	const t0 = performance.now(); let given = false, last = "", peak = 0;
	while (performance.now() - t0 < secs * 1000) {
		await sleep(250); const was = given, asks = await ev("(()=>{const b=document.getElementById('bring'),f=document.getElementById('file');return !!b&&!b.hidden&&!f.disabled})()");
		if (asks && !given) { given = true; if (A.get("untick")) await ev('document.querySelector("#keep input").click()'); if (A.get("button")) { await ev("document.getElementById('get').click()"); console.log("button pressed"); continue; } const root = (await send("DOM.getDocument")).result.root.nodeId, n = (await send("DOM.querySelector", { nodeId: root, selector: "#file" })).result.nodeId; await send("DOM.setFileInputFiles", { nodeId: n, files: [A.get("file")] }); console.log("file given"); }
		const s = (await ev("window.android?JSON.stringify({s:window.android.state,m:window.android.marks,n:document.getElementById('note').textContent}):''")) ?? ""; const o = s ? JSON.parse(s) : { m: {} };
		if (o.s?.import && o.s.import !== last && /[05] %$|done|not/.test(o.s.import)) { last = o.s.import; const rss = execFileSync("ps", ["-axo", "rss=,command="], { encoding: "utf8", maxBuffer: 1 << 26 }).split("\n").filter((l) => l.includes(A.get("profile"))).reduce((a, l) => a + Number(l.trim().split(/\s+/)[0]), 0); peak = Math.max(peak, rss / 1024); console.log(Math.round((performance.now() - t0) / 1000) + " s", last, Math.round(rss / 1024) + " MiB rss"); }
		if (A.get("room") && o.m.home_screen_line !== undefined) { const origin = new URL(A.get("url")).origin, { usage } = (await send("Storage.getUsageAndQuota", { origin })).result; await send("Storage.overrideQuotaForOrigin", { origin, quotaSize: usage + +A.get("room") }); console.log("in use", usage, "bytes; room for", A.get("room"), "more"); A.delete("room"); }
		if (was && asks) { console.log("asked again:", o.n); break; }
		if (o.m[until] !== undefined) { code = 0; break; }
	}
	console.log(await ev("JSON.stringify({image:window.android.facts.image,saved:window.android.facts.saved,unsaved:window.android.facts.unsaved,nosave:window.android.facts.nosave,restored:window.android.facts.restored,said:document.getElementById(\"first\")?.innerText,marks:window.android.marks,state:window.android.state})"));
	if (A.get("shots")) writeFileSync(A.get("shots"), Buffer.from((await send("Page.captureScreenshot", { format: "png" })).result.data, "base64"));
} finally { ch.kill(); await Promise.race([new Promise((r) => ch.once("exit", r)), sleep(4000)]); }
process.exit(code);
