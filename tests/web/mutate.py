#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""Mutation check for the guards of web/: each mutation takes one guard out of a temporary copy of web/ - never in place -
and runs the test that covers it against the copy (GBOS_WEB_DIR). A mutation that leaves the test green is a failure of
this check, and so is one whose text is no longer there exactly once (STALE), or a test that ends without a failed check
(NO-FAIL: a crash proves nothing).

usage: tests/web/mutate.py [-j N] [ID ...]      (default: all, 4 in parallel)
"""
import os, shutil, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
WEB = HERE.parent.parent / "web"
RUN, PAGE = ["bash", str(HERE / "run-sh-test.sh")], ["node", "--no-warnings", str(HERE / "page-test.mjs")]
KEYS = ["node", "--no-warnings", str(HERE / "keyboard-test.mjs")]
LIMIT = ["node", "--no-warnings", str(WEB / "bench/snap-limit-test.mjs")]
PACK = ["node", "--no-warnings", str(WEB / "bench/snap-pack-test.mjs")]
SITE = ["node", "--no-warnings", str(HERE / "site-test.mjs")]
SOURCE = ["bash", str(HERE / "source-test.sh")]     # Linux only

# (id, file, original text, mutated text, test)
MUTATIONS = [
    ("part-hash", "run.sh", 'good "$parts/$f.part" "$f" || {', 'good "$parts/$f.part" "$f" || cp "$parts/$f.part" "$parts/$f.part.ok" || {', RUN),
    ("cached-hash", "run.sh", '[ "$(sha "$1")" = "$want" ] || return 1', "true || return 1", RUN),
    ("changed-since-checked", "run.sh", '!= "$want $(stamp "$1")" ] || return 0', '= "" ] || return 0', RUN),
    ("manifest-without-hash", "run.sh", '[[ $want =~ ^[0-9a-f]{64}$ ]] ||', "true ||", RUN),
    ("sdk-hash", "run.sh", '[ "$(tree "$t/js" "$t/files.sha256")" = "$(row sdk 2)" ] ||', "true ||", RUN),
    ("vendor-download-hash", "run.sh", 'good "$served" vendor-served.erofs || { rm', "true || { rm", RUN),
    ("vendor-image-hash", "run.sh", 'good "$CACHE/vendor.erofs.part" vendor.erofs || {', 'cp "$CACHE/vendor.erofs.part" "$CACHE/vendor.erofs.part.ok" || {', RUN),
    ("recovery-hash", "run.sh", 'good "$RECOVERY" recovery.zip || die', "true || die", RUN),
    ("https-only", "run.sh", "--proto '=https' --proto-redir '=https' ", "", RUN),
    ("node-feature", "run.sh", """node -e 'process.exit(typeof require("node:module").stripTypeScriptTypes === "function" ? 0 : 1)' 2>/dev/null""", "true", RUN),
    ("missing-tools", "run.sh", "for c in curl git node; do", "for c in node; do", RUN),
    ("git-that-runs", "run.sh", '"$c" --version >/dev/null 2>&1 || missing', 'command -v "$c" >/dev/null || missing', RUN),
    ("comma-in-cache", "run.sh", 'case "$CACHE" in *,*)', 'case "$CACHE" in *,,*)', RUN),
    ("port-in-use", "run.sh", 'then die "port $PORT is in use', 'then : "port $PORT is in use', RUN),
    ("beside-the-users-file", "run.sh", 'case "$1" in "$CACHE"/*)', 'case "$1" in *)', RUN),
    ("map-is-a-permutation", "tools/unremap.mjs", "if (!(k < chunks) || seen[k])", "if (false)", RUN),
    ("map-is-whole", "tools/unremap.mjs", "if (seen.includes(0))", "if (false)", RUN),
    ("archive-sums", "source/source.sh", '(cd "$s" && sha256sum -c --quiet SHA256SUMS)', "true", SOURCE),
    ("archive-tree", "source/source.sh", '[ "tree $(git -C "$t" write-tree)" = "$(head -1 "$f.commit")" ] ||', "true ||", SOURCE),
    ("archive-commit", "source/source.sh", '[ "$(git -C "$t" hash-object -t commit -w "$f.commit")" = "$commit" ] ||', 'git -C "$t" hash-object -t commit -w "$f.commit" ||', SOURCE),
    ("unkernel-first", "source/source.sh", """grep '^unkernel-' "$s/list.tsv"; grep -Ev '^(#|tool:|unkernel-)'""", "grep -Ev '^(#|tool:)'", SOURCE),
    ("source-download-hash", "source/source.sh", '-o "$f.part" "$u" && is "$sum" "$f.part"; then', '-o "$f.part" "$u"; then', SOURCE),
    ("source-files-hash", "source/source.sh", 'is "$sum" "$t/x.tar" ||', "true ||", SOURCE),
    ("archive-same-bytes", "source/source.sh", "--mtime=@0 ", "", SOURCE),
    ("files-as-committed", "source/source.sh", """echo '* -text -ident -filter -working-tree-encoding' > "$t/.git/info/attributes\"""", ': > "$t/.git/info/attributes"', SOURCE),
    ("site-input-hash", "site/make.mjs", "if (b.length !== r.bytes || sha(b) !== r.sha256) die(", "if (false) die(", SITE),
    ("site-sdk-hash", "site/make.mjs", '!== rows.get("sdk")?.sha256) die(', '=== "") die(', SITE),
    ("site-root-address", "site/make.mjs", "if (bad) die(", "if (false) die(", SITE),
    ("site-empty-folder", "site/make.mjs", "if (existsSync(out) && readdirSync(out).length) die(", "if (false) die(", SITE),
    ("site-source-needed", "site/make.mjs", 'sourceSha = need("source-sha256")', 'sourceSha = A.get("source-sha256") ?? "0".repeat(64)', SITE),
    ("all-processors", "site/site.ts", "gbos.setup=skip kw.smp=boot", "gbos.setup=skip", SITE),
    ("saved-desktop-outlives-a-word", "site/make.mjs", "filter(([p]) => !AROUND.test(p))", "filter(() => true)", SITE),
    ("saved-desktop-belongs-to-its-machine", "page/machine.ts", "|parts)\\.(ts", "|parts|snap)\\.(ts", SITE),
    ("saved-desktop-outlives-gbos", "page/machine.ts", "/^(gbos|", "/^(", SITE),
    ("disks-count-once", "site/make.mjs", "h.update(more)", "h.update(JSON.stringify(config))", SITE),
    ("sw-file-hash", "site/sw.js", ", integrity: `sha256-${FILES[path]}`", "", SITE),
    ("sw-embedder-policy", "site/sw.js", '"Cross-Origin-Embedder-Policy": "require-corp", ', "", SITE),
    ("sw-opener-policy", "site/sw.js", '"Cross-Origin-Opener-Policy": "same-origin", ', "", SITE),
    ("sw-content-policy", "site/sw.js", "connect-src 'self'", "connect-src *", SITE),
    ("sw-own-files-only", "site/sw.js", "if (!Object.hasOwn(FILES, path))", "if (!(path in FILES))", SITE),
    ("sw-later-version-waits", "site/sw.js", "if (!self.registration.active) self.skipWaiting()", "self.skipWaiting()", SITE),
    ("sw-other-tab", "site/sw.js", "if (tabs.length < 2) for", "for", SITE),
    ("sw-other-caches", "site/sw.js", 'if (k.startsWith("gbos-site-") && k !== CACHE)', "if (k !== CACHE)", SITE),
    ("part-piece-hash", "page/parts.ts", "if (hex(await crypto.subtle.digest(\"SHA-256\", b)) !== x.sha256)", "if (false)", SITE),
    ("part-goes-on", "page/parts.ts", "if ((await sizeOf(d, x.sha256)) === x.bytes) add(x.bytes); else todo.push(x);", "todo.push(x);", SITE),
    ("part-one-download", "page/parts.ts", "running ??= ", "running = ", SITE),
    ("check-phone-first", "site/checks.ts", 's.phone ? "phone" : !s.secure', '!s.webgl2 ? "webgl2" : s.phone ? "phone" : !s.secure', SITE),
    ("helper-of-the-whole-host", "site/checks.ts", 'have?.scope === new URL("./", at).href ? have', "have ? have", SITE),
    ("helper-registered-each-time", "site/checks.ts", 'have?.scope === new URL("./", at).href ? have : workers', "workers", SITE),
    ("check-memory64", "site/checks.ts", "!s.memory64 || !s.threads", "!s.threads", SITE),
    ("check-other-brands", "site/checks.ts", 'brands.includes("Chromium") && brands.every(', '!!brands.length || brands.every(', SITE),
    ("check-room", "site/checks.ts", "await w.truncate(bytes); return true;", "return true;", SITE),
    ("check-room-enough", "site/checks.ts", "bytes = 5e9", "bytes = 1e9", SITE),
    ("check-room-leaves-nothing", "site/checks.ts", "await d?.removeEntry(name).catch(() => {});", "", SITE),
    ("check-has-an-end", "site/checks.ts", "setTimeout(res, ms, late)", "0", SITE),
    ("check-has-an-end-in-the-page", "site/site.ts", "within(isolated(), 20000, false)", "isolated()", SITE),
    ("listen-address", "page/serve.mjs", '.listen(port, "127.0.0.1", ', ".listen(port, ", PAGE),
    ("host-header", "page/serve.mjs", "if (q.headers.host !== `127.0.0.1:${port}`) return end(403);", "", PAGE),
    ("served-directories", "page/serve.mjs", 'const p = path.resolve(root, "." + path.posix.normalize("/" + rel)); return p.startsWith(root + path.sep) ? p : null;',
     "return path.join(root, rel);", PAGE),
    ("isolation", "page/serve.mjs", '"Cross-Origin-Embedder-Policy": "require-corp", ', "", PAGE),
    ("header-hash", "page/import-worker.ts", "if (!same(new Uint8Array(await sha(zeroed)), slot.slice(12, 44)))", "if (false)", PAGE),
    ("tables-hash", "page/import-worker.ts", "if (!same(new Uint8Array(await sha(tables)), slot.slice(48, 80)))", "if (false)", PAGE),
    ("piece-inside-super", "page/import-worker.ts", " || at + n > end", "", PAGE),
    ("piece-on-this-device", "page/import-worker.ts", "v.getUint32(x + 20, true) !== 0 || ", "", PAGE),
    ("hash-in-flight", "page/import-worker.ts", "		await Promise.all(busy); // a hash still being made is no hole\n", "", PAGE),
    ("unknown-file-system-is-kept", "page/import-worker.ts", " || s.getUint32(80, true) & ~3) return out;", ") return out;", PAGE),
    ("models-of-a-known-image", "page/import-worker.ts", "o.pack.skip = KNOWN[hex(await sha(b.subarray(0, 4096)))] ?? [];", ";", PAGE),
    ("wrong-list-over-the-inodes", "page/import-worker.ts", "if (k.skip.some(([a, b]) => !skip.some(([x, y]) => x <= a && b <= y))) throw new WrongList();", "", PAGE),
    ("wrong-list-is-not-used-again", "page/import-worker.ts", "return run(e.data, false);", "return run(e.data);", PAGE),
    ("models-go-after-all", "page/import-worker.ts", "if (skip.length && !k.skip.length) {", "if (false) {", PAGE),
    ("zeros-take-no-room", "page/import-worker.ts", "if (!b.some((x) => x)) return; put(this.h", "put(this.h", PAGE),
    ("packed-says-where", "page/import-worker.ts", "...(unused ? { file, map: pack.map } : {})", "", PAGE),
    ("packed-places-are-fixed", "page/import-worker.ts", "e - at, from + a - x); } }", "e - at, from); } }", PAGE),
    ("earlier-names-go", "page/import-worker.ts", "if (!plan.parts.some((p) => fileOf(p) === n)) await dir.removeEntry(n);", ";", PAGE),
    ("only-models-are-dropped", "page/import-worker.ts", 'if (e.name === "preloads") walk(e.nid);', "walk(e.nid);", PAGE),
    ("page-code-hash", "page/serve.mjs", '.update("\\0").update(readFileSync(path.join(root, n)))', "", PAGE),
    ("page-code-around", "page/serve.mjs", ".filter((n) => !AROUND.test(n))", "", PAGE),
    ("list-counts-itself", "page/machine.ts", "|machine|", "|", PAGE),
    ("worker-of-the-save-counts", "page/machine.ts", "|parts)\\.(ts", "|parts|snap-worker)\\.(ts", PAGE),
    ("key-is-what-is-given", "page/gbos.ts", "...machine, gl:", "...machine, sound: true, gl:", PAGE),
    ("key-has-the-options", "page/gbos.ts", "JSON.stringify([FORMAT, ...made, named(machine, stamps)])", "JSON.stringify([FORMAT, ...made, ...stamps])", PAGE),
    ("key-has-the-files", "page/gbos.ts", "JSON.stringify([FORMAT, ...made,", "JSON.stringify([FORMAT,", PAGE),
    ("key-has-the-format", "page/gbos.ts", "JSON.stringify([FORMAT, ...made,", "JSON.stringify([...made,", PAGE),
    ("key-needs-every-stamp", "page/gbos.ts", "nameless = [...made, ...stamps]", "nameless = [...made]", PAGE),
    ("key-has-no-address", "page/machine.ts", "gl: { module, preloaded,", "gl: { preloaded,", PAGE),
    ("key-has-no-place-of-a-disk", "page/machine.ts", "({ kind, url, path,", "({ kind, path,", PAGE),
    ("key-has-the-disks-settings", "page/machine.ts", "({ ...disk, stamp: stamps[i] })", "({ stamp: stamps[i] })", PAGE),
    ("save-of-another-machine", "page/snap.ts", " || !fits(meta.key, key)", "", PAGE),
    ("one-rule-for-the-key", "page/snap.ts", "!fits(meta.key, key)", "meta.key !== key", PAGE),
    ("save-of-another-browser", "page/machine.ts", "!made.some((v) => apart.some(", "made.every((v) => !apart.some(() => true) || apart.some(", PAGE),
    ("version-stays-apart", "page/machine.ts", " && !made.some((v) => apart.some((a) => v.startsWith(`${a}.`)))", "", PAGE),
    ("only-the-version-may-differ", "page/machine.ts", "JSON.stringify(keys[0]) === JSON.stringify(keys[1])", "keys[0].length === keys[1].length", PAGE),
    ("version-is-where-the-key-has-it", "page/machine.ts", "const BROWSER = 2;", "const BROWSER = 3;", PAGE),
    ("silent-desktop-gives-way", "page/gbos.ts", 'if (!yes) return bootInstead("the saved desktop did not answer");', "", PAGE),
    ("dead-kernel-gives-way", "page/gbos.ts", "if (restore) void saved.filled.then(() => answers(() => up,", "if (false) void saved.filled.then(() => answers(() => up,", PAGE),
    ("dead-kernel-after-its-memory", "page/gbos.ts", "void saved.filled.then(() => answers(() => up,", "void Promise.resolve().then(() => answers(() => up,", PAGE),
    ("answer-is-the-screens", "page/gbos.ts", "if (!/^Result: Parcel\\((?!Error)/.test(a))", "if (false)", PAGE),
    ("good-only-when-it-answers", "page/gbos.ts", "if (facts.checked && marks.woken !== undefined) void", "if (facts.checked) void", PAGE),
    ("good-only-when-compared", "page/gbos.ts", "if (facts.checked && marks.woken !== undefined) void", "if (marks.woken !== undefined) void", PAGE),
    ("good-only-with-its-memory", "page/gbos.ts", "void saved.filled.then(() => mind.worked(), () => {}); }", "mind.worked(); }", PAGE),
    ("a-failed-visit-is-not-good", "page/first-start.ts", "if (m.fails && !counted) put", "if (m.fails) put", PAGE),
    ("bad-save-goes-at-once", "page/gbos.ts", "function badOneGoes() { mind.failed(); return goes(); }", "function badOneGoes() { mind.failed(); }", PAGE),
    ("old-save-goes", "page/gbos.ts", "if (saved?.old) { facts.old = true; await goes(); }", "if (saved?.old) facts.old = true;", PAGE),
    ("old-save-is-told", "page/snap.ts", "return { old: true };", "return null;", PAGE),
    ("old-save-is-said", "page/gbos.ts", 'say(saved?.old ? "renewed" : "starting");', 'say("starting");', PAGE),
    ("selinux-enforces", "page/gbos.ts", '"" : "gbos.enforce=real ")', '"" : "")', PAGE),
    ("a-picture-before-the-machine", "page/gbos.ts", 'Q.get("look") === "0" ? undefined : look', "undefined", PAGE),
    ("a-head-as-it-was-saved", "page/snap.ts", "whole && decodeHead(h)", "decodeHead(h)", LIMIT),
    ("a-head-of-this-memory", "page/snap.ts", "head.memoryBytes !== bytes || ", "", LIMIT),
    ("a-head-of-this-width", "page/snap.ts", " || (head.snapshot.memory64 === true) !== wide", "", LIMIT),
    ("no-worker-holds-a-bad-save", "page/snap.ts", "catch (e) { for (const w of ws) w.terminate(); throw e; } // their", "catch (e) { throw e; } // their", LIMIT),
    ("a-picture-of-its-own-save", "page/snap.ts", "m.head, m.look, ", "m.head, ", LIMIT),
    ("a-click-on-the-picture-counts", "page/gbos.ts", "button(true); if (!c.down) button(false);\n", "\n", PAGE),
    ("a-click-comes-up-again", "page/gbos.ts", "if (!c.down) button(false);", "", PAGE),
    ("a-button-still-down", "page/gbos.ts", "if (!c.down) button(false);", "button(false);", PAGE),
    ("no-late-click", "page/gbos.ts", "t() - c.at > 3000 || ", "", PAGE),
    ("a-late-click-is-3-s", "page/gbos.ts", "t() - c.at > 3000", "t() - c.at > 9000", PAGE),
    ("no-click-on-something-else", "page/gbos.ts", " || !alike(c.seen, glance(canvas), c.p)", "", PAGE),
    ("no-click-before-it-draws", "page/gbos.ts", "marks.first_frame === undefined || ", "", PAGE),
    ("the-last-click-only", "page/gbos.ts", "if (!open) { kept?.ring(); kept = {", "if (!open && !kept) { kept = {", PAGE),
    ("a-dropped-click-is-said", "page/gbos.ts", "return c.ring(true);", "return c.ring();", PAGE),
    ("no-end-of-a-dropped-click", "page/gbos.ts", "if (pressed) input(() => button(false));", "input(() => button(false));", PAGE),
    ("no-click-on-nothing", "page/gbos.ts", "if (!open && !keeps) return;", "", PAGE),
    ("no-ring-without-its-desktop", "page/gbos.ts", "else { keeps = false; still()?.ring(); }", "else { keeps = false; still(); }", PAGE),
    ("open-without-a-save", "page/gbos.ts", "if (!auto && !restore) opened(); ", "", PAGE),
    ("running-is-not-answering", "page/gbos.ts", "if (!auto && !restore) opened(); ", "if (!auto || restore) opened(); ", PAGE),
    ("said-when-it-answers", "page/gbos.ts", 'opened(); good(); if (saved.settled) say("restored");', 'opened(); good(); if (false) say("restored");', PAGE),
    ("a-word-while-it-starts", "page/gbos.ts", 'say?.("waking"); }, 800)', "}, 800)", PAGE),
    ("no-word-for-a-moment", "page/gbos.ts", "if (!open && facts.restored !== false) say", "if (facts.restored !== false) say", PAGE),
    ("no-word-for-a-refused-one", "page/gbos.ts", "if (!open && facts.restored !== false) say", "if (!open) say", PAGE),
    ("the-place-of-the-click", "page/first-start.ts", " && near <= 6;", ";", PAGE),
    ("the-rest-of-the-picture", "page/first-start.ts", "all <= 0.03 * W * H && ", "", PAGE),
    ("the-ring-lets-clicks-through", "page/first-start.ts", 'pointerEvents: "none", ', "", PAGE),
    ("a-calm-ring", "page/first-start.ts", "moving = calm ? null : r.animate(", "moving = r.animate(", PAGE),
    ("the-ring-asks", "page/first-start.ts", "if (!again) return gone(r);", "return gone(r);", PAGE),
    ("heard-at-once", "page/first-start.ts", "{ yes = true; heard(); }", "{ yes = true; }", PAGE),
    ("the-wizard-is-skipped", "page/gbos.ts", '"" : "gbos.setup=skip ")', '"" : "")', PAGE),
    ("a-wizard-is-not-saved", "page/gbos.ts", '=== "auto" && !wizard', '=== "auto"', PAGE),
    ("one-more-start-and-no-further", "page/gbos.ts", "if (!again) { void bootInstead(", "if (true) { void bootInstead(", PAGE),
    ("no-save-is-no-new-start", "page/gbos.ts", 'say("failed", e); }', 'void bootInstead("not saved"); }', PAGE),
    ("no-root-console", "page/gbos.ts", 'Q.get("dev") === "1" ? "gbos.exec=1 "', 'true ? "gbos.exec=1 "', PAGE),
    ("a-lost-unlock-line", "page/gbos.ts", " && t() - marks.home_screen_line < 45000)", " && t() - marks.home_screen_line < 45000 || marks.user_unlocked === undefined)", PAGE),
    ("the-unlock-is-waited-for", "page/gbos.ts", "marks.home_screen_line === undefined || (marks.user_unlocked", "marks.home_screen_line === undefined || (false && marks.user_unlocked", PAGE),
    ("three-unlock-lines", "page/gbos.ts", "|ssm_user_unlocked)", ")", PAGE),
    ("a-thread-that-does-not-stop-now", "page/gbos.ts", "/not saved approximately|errno 16\\b/", "/not saved approximately/", PAGE),
    ("asked-again-before-the-save", "page/gbos.ts", "while (!(await whole()));", "while (false);", PAGE),
    ("answers-by-their-word", "page/gbos.ts", "waiting.get(a[1])?.(a[2])", "waiting.get(\"ask\")?.(a[2])", PAGE),
    ("one-line-says-the-same", "page/first-start.ts", 'mDrawState=${x.slice(at + 1)}', 'mDrawState=HAS_DRAWN', PAGE),
    ("place-in-the-file-is-no-other-machine", "page/machine.ts", "httpCache, map, size, stamp,", "httpCache, stamp,", PAGE),
    ("ended-is-no-answer", "page/first-start.ts", "!yes && !ended() && !late()", "!yes && !late()", PAGE),
    ("answer-has-a-limit", "page/first-start.ts", "!yes && !ended() && !late()", "!yes && !ended()", PAGE),
    ("asks-again", "page/first-start.ts", "() => { asked = false; }); }", "() => {}); }", PAGE),
    ("key-in-any-order", "page/machine.ts", "Object.keys(v).sort()", "Object.keys(v)", PAGE),
    ("key-leaves-nothing-out-in-silence", "page/machine.ts", 'if (typeof v !== "object" || Object.getPrototypeOf(v) !== Object.prototype) throw', "if (false) throw", PAGE),
    ("links-to-nothing", "page/serve.mjs", " && existsSync(path.join(root, n))", "", PAGE),
    ("every-text-in-every-language", "page/first-start.ts", 'retry: "もう一度試す"', 'retri: "もう一度試す"', PAGE),
    ("two-failures-stop-it", "page/first-start.ts", 'm.fails >= 2 ? "broken" : ', "", PAGE),
    ("one-failure-per-visit", "page/first-start.ts", "if (!counted) {", "if (true) {", PAGE),
    ("a-good-restore-counts", "page/first-start.ts", "if (m.fails && !counted) put({ fails: 0 });", "", PAGE),
    ("a-slow-disk-is-remembered", "page/first-start.ts", "put({ slow: true });", "", PAGE),
    ("the-choice-is-remembered", "page/first-start.ts", "mind.choose(tick.checked); needs();", "needs();", PAGE),
    ("deleted-stays-deleted", "page/first-start.ts", "mind.choose(false); say", "say", PAGE),
    ("the-redraw-is-waited-for", "page/first-start.ts", "(t - at >= alone || rested.some((r) => same(r, p)))", "true", PAGE),
    ("a-rest-without-redraw-ends", "page/first-start.ts", "t - at >= alone || ", "", PAGE),
    ("no-rest-before-the-desktop", "page/first-start.ts", "Math.max(since, from)", "since", PAGE),
    ("no-desktop-is-not-ready", "page/first-start.ts", "if (none) throw none;", "if (none) return 0;", PAGE),
    ("the-guest-is-asked", "page/first-start.ts", "if (await whole()) return;", "return;", PAGE),
    ("the-wait-for-the-desktop-ends-badly", "page/first-start.ts", "\tthrow Object.assign(new Error(\"Android did not", "\treturn; throw Object.assign(new Error(\"Android did not", PAGE),
    ("a-window-under-way", "page/first-start.ts", 'else if (d && d !== "NO_SURFACE") return false;', "", PAGE),
    ("all-three-windows", "page/first-start.ts", '["Taskbar", "NexusLauncherActivity", "ImageWallpaper"].every(', '["Taskbar", "NexusLauncherActivity", "ImageWallpaper"].some(', PAGE),
    ("the-wallpaper-has-its-picture", "page/first-start.ts", " && wall.length > 0 && wall.every((s) => /^[1-9]\\d*x[1-9]\\d*$/.test(s))", "", PAGE),
    ("the-wallpaper-answers", "page/first-start.ts", " && wall.length > 0", "", PAGE),
    ("the-wallpaper-too", "page/first-start.ts", '"NexusLauncherActivity", "ImageWallpaper"]', '"NexusLauncherActivity"]', PAGE),
    ("a-slow-computer-gets-time", "page/first-start.ts", "ms = 3000 * pace", "ms = 3000", PAGE),
    ("a-touch-ends-the-wait", "page/first-start.ts", "if (over()) return false;", "", PAGE),
    ("work-starts-the-rest-again", "page/first-start.ts", " || !(now[0] - was[0] < share * (now[1] - was[1]))) since = t;", ") since = t;", PAGE),
    ("a-limit-runs-in-sight", "page/timers.ts", "if (seen && sees) left -= t - at;", "left -= t - at;", PAGE),
    ("a-limit-runs", "page/timers.ts", "if (seen && sees) left -= t - at;", "", PAGE),
    ("a-hidden-page-is-woken", "page/timers.ts", "if (document.hidden) wake(id, at);", "", PAGE),
    ("earlier-timers-are-woken", "page/timers.ts", "if (document.hidden) for (const [id, d] of due) wake(id, d.at);", "", PAGE),
    ("a-timer-runs-once", "page/timers.ts", "due.delete(id); stop(id); d.f();", "d.f();", PAGE),
    ("a-stopped-timer-is-stopped", "page/timers.ts", "((id: any) => { due.delete(id); stop(id); })", "((id: any) => { stop(id); })", PAGE),
    ("no-sound-in-sight", "page/timers.ts", "if (!document.hidden) return end();", "", PAGE),
    ("the-sound-is-silence", "page/timers.ts", "g.gain.value = 0;", "", PAGE),
    ("the-sound-ends-with-the-wait", "page/timers.ts", 'document.removeEventListener("visibilitychange", look); end();', "end();", PAGE),
    ("the-title-says-ready", "page/first-start.ts", "document.title = w.ready + was;", "", PAGE),
    ("the-title-goes-back", "page/first-start.ts", "document.title = was;", "", PAGE),
    ("a-failed-second-save-is-remembered", "page/first-start.ts", "noLater(late: boolean) { put({ late }); }", "noLater(late: boolean) { }", PAGE),
    ("the-second-save-needs-a-first", "page/snap.ts", "if (settled && (!fits(was?.key, key) || was.settled)) return null;", "if (settled && was?.settled) return null;", LIMIT),
    ("the-second-save-comes-once", "page/snap.ts", "!fits(was?.key, key) || was.settled)", "!fits(was?.key, key))", LIMIT),
    ("the-second-save-is-marked", "page/snap.ts", "made: Date.now(), settled, look", "made: Date.now(), look", LIMIT),
    ("a-cut-save-goes-first", "page/snap.ts", "await tidy(d).catch(() => {}); // a tab", "// a tab", LIMIT),
    ("deleted-here-is-not-lost", "page/image.ts", "dropImage() { had(false); ", "dropImage() { ", PAGE),
    ("a-late-save-is-not-switched-to", "page/snap.ts", "signal.throwIfAborted(); await write(d, META", "await write(d, META", LIMIT),
    ("a-late-read-is-not-saved", "page/snap.ts", "if (now() - t0 > limit) throw tooSlow(limit);", "", LIMIT),
    ("half-a-save-is-removed", "page/snap.ts", "await tidy(d).catch(() => {}); throw e?.timedOut", "throw e?.timedOut", LIMIT),
    ("the-kernel-for-several", "page/serve.mjs", "(await smpKernelFromBundle(b)) ?? b", "b", PAGE),
    ("compiled-code-may-be-kept", "page/serve.mjs", 'h["Cache-Control"] = "no-cache"; ', "", PAGE),
    ("programs-are-asked-about", "page/serve.mjs", 'h["Cache-Control"] = "no-cache";', 'h["Cache-Control"] = "max-age=86400";', PAGE),
    ("no-bytes-for-the-same-program", "page/serve.mjs", 'if (q.headers["if-none-match"] === etag) return end(304, h);', "", PAGE),
    ("another-kernel-file-is-another", "page/serve.mjs", "const at = `${f}:${etag}`;", "const at = f;", PAGE),
    ("compiled-from-its-address", "page/kernel-worker.ts", "WebAssembly.compileStreaming(fetch(e.data.url))", "WebAssembly.compile(await (await fetch(e.data.url)).arrayBuffer())", PAGE),
    ("the-kernel-worker-stays", "page/gbos.ts", "w.onerror = () => res(kernelUrl); }); // failed", "w.onerror = () => res(kernelUrl); }).finally(() => w.terminate()); // failed", PAGE),
    ("site-kernel-for-several", "site/make.mjs", 'input("android-smp.wasm", "the kernel out of android.wasm", Buffer.from(smp))', 'input("android.wasm", path.join(parts, "android.wasm"))', SITE),
    ("saved-pages-are-compared", "page/snap-worker.ts", 'if (want && z.take() !== want.split("-")[1]) throw wrong(); return {};', "return {};", PAGE),
    ("saved-map-is-compared", "page/snap-worker.ts", 'if (want && z.take() !== want.split("-")[0]) throw wrong();', "z.take();", PAGE),
    ("a-packed-block-is-whole", "page/snap-worker.ts", "if (!z.unpack(here, sizes[b], have)) throw wrong();", "z.unpack(here, sizes[b], have);", PAGE),
    ("noise-is-kept-as-it-is", "page/snap-worker.ts", "if (!k) packed.set(raw.subarray(0, (k = n)));", "if (!k) k = n;", PACK),
    ("a-block-ends-in-zeros", "page/snap-worker.ts", "packed.fill(0, k, even(k)); return k;", "return k;", PACK),
    ("only-a-still-picture", "page/snap.ts", "if (n1 !== n || s1 !== seq) {", "if (false) {", PAGE),
    ("earlier-image-goes-first", "page/import-worker.ts", "try { await root.removeEntry(DIR, { recursive: true }); }", "try { }", PAGE),
    ("no-reading-is-no-rest", "page/first-start.ts", "!(now[0] - was[0] < share * (now[1] - was[1]))", "now[0] - was[0] > share * (now[1] - was[1])", PAGE),
    ("recovery-only-pieces", "page/serve.mjs", ' || !/^bytes=\\d+-\\d+$/.test(q.headers.range ?? "")', "", PAGE),
    ("recovery-for-this-page", "page/serve.mjs", '(q.headers["sec-fetch-site"] ?? "same-origin") !== "same-origin"', "false", PAGE),
    ("recovery-from-one-address", "page/serve.mjs", 'redirect: "error", ', "", PAGE),
    ("recovery-is-a-piece", "page/serve.mjs", "if (a.status !== 206) {", "if (false) {", PAGE),
    ("start-with-the-button", "run.sh", '--disks "$parts/gbos-boot.erofs,,,,$CACHE/vendor.erofs" ${offer[@]+"${offer[@]}"}', '--disks "$parts/gbos-boot.erofs,,,,$CACHE/vendor.erofs"', RUN),
    ("piece-hash", "page/import-worker.ts", "if (hex(await sha(b)) !== w.sums[i]) die(", "if (false) die(", PAGE),
    ("no-thread-is-said", "page/import-worker.ts", "e.preventDefault?.(); end(dead = {", "e.preventDefault?.(); void (dead = {", PAGE),
    ("no-thread-is-remembered", "page/import-worker.ts", "if (dead) return end(dead);", "", PAGE),
    ("a-chunk-that-does-not-fit-on-the-disk", "page/import-worker.ts", "take = () => {}; end({ error: e.message, final: true });", "", PAGE),
    ("piece-goes-on-after-a-break", "page/import-worker.ts", "from.open(w.at + have, w.n - have, stop.signal)", "(have = 0, from.open(w.at, w.n, stop.signal))", PAGE),
    ("damaged-piece-starts-again", "page/import-worker.ts", "if (!bytes) { tell(-w.n); have = 0; bytes = new Uint8Array(w.n); }", "bytes ??= new Uint8Array(w.n);", PAGE),
    ("a-few-bytes-are-no-progress", "page/import-worker.ts", "n = have - before > CHUNK >> 2 ? 1 : n + 1;", "n = have > before ? 1 : n + 1;", PAGE),
    ("piece-not-the-whole-file", "page/import-worker.ts", "if (r.status !== 206 || (all", "if ((all", PAGE),
    ("piece-of-the-same-file", "page/import-worker.ts", " || (all && +all !== size)", "", PAGE),
    ("no-use-in-asking-again", "page/import-worker.ts", "if (e.final || stop.signal.aborted) throw e; n =", "n =", PAGE),
    ("not-asked-for-ever", "page/import-worker.ts", "(n > TRIES ? null : WAIT * 2 ** n)", "WAIT", PAGE),
    ("silent-server", "page/import-worker.ts", 'mute.abort(new Error("the server stopped sending"))', "{}", PAGE),
    ("left-chunks-are-checked", "page/import-worker.ts", "else if (hex(await sha(b)) === w.sums[i - w.first])", "else", PAGE),
    ("left-chunks-are-kept", "page/import-worker.ts", "w.left.delete(i - w.first);", ";", PAGE),
    ("zeros-are-zeros", "page/import-worker.ts", "if (!w) p.pack.write(b.fill(0), i * CHUNK); else", "if (w)", PAGE),
    ("no-image-while-it-is-made", "page/import-worker.ts", "if (!plan.parts.some((p) => fileOf(p) === n))", 'if (n !== "image.json" && !plan.parts.some((p) => fileOf(p) === n))', PAGE),
    ("room-for-a-piece", "page/import-worker.ts", 'return n === false ? give("this browser has no more room for the image") : n;', "return n;", PAGE),
    ("a-full-disk-says-so", "page/import-worker.ts", 'if (e?.name !== "QuotaExceededError") throw e; n = false;', "throw e;", PAGE),
    ("window-of-zeros", "page/import-worker.ts", "start: (c) => c.enqueue(l.out), ", "", PAGE),
    ("bits-of-the-block-before", "page/import-worker.ts", "if (first) b[0] = (b[0] & (0xff << bit)) | l.end;", "", PAGE),
    ("a-piece-ends-whole", "page/import-worker.ts", "last = (at += b.length) === n;", "last = (at += b.length) < 0;", PAGE),
    ("growing-is-waited-for", "page/import-worker.ts", "if (f.size < to) continue;", "", PAGE),
    ("growing-is-another-file", "page/import-worker.ts", "if (f.size > size) give(", "if (false) give(", PAGE),
    ("growing-ends", "page/import-worker.ts", "f.size === size && Date.now() - f.lastModified > SETTLED ? null : 5 * LOOK", "5 * LOOK", PAGE),
    ("growing-has-holes", "page/import-worker.ts", "f.size === size && Date.now() - f.lastModified > SETTLED ? null : 5 * LOOK", "null", PAGE),
    ("held-key-goes-once", "page/keyboard.ts", "if (e.repeat) return true; // Android repeats a held key by itself", "", KEYS),
    ("the-computers-keys", "page/keyboard.ts", " || COMPUTER.test(e.code)", "", KEYS),
    ("the-browsers-keys", "page/keyboard.ts", " || META.test(e.code) || BROWSER.test(e.code)", "", KEYS),
    ("nothing-down-under-command", "page/keyboard.ts", "{ this.release(); return false; }", "return false;", KEYS),
    ("up-with-command", "page/keyboard.ts", "if (META.test(e.code)) for (const k of [...this.#meta]) this.#up(k);", "", KEYS),
    ("modifier-that-came-up-elsewhere", "page/keyboard.ts", "if (!e[flag]) for (const k of both) this.#up(k);", "", KEYS),
    ("altgr-is-one-key", "page/keyboard.ts", 'if (e.code === "AltRight" && e.getModifierState("AltGraph")) this.#up("ControlLeft");', "", KEYS),
    ("caps-lock-switched-elsewhere", "page/keyboard.ts", "if (caps !== this.#caps) {", "if (code === CAPS) {", KEYS),
    ("number-block-as-here", "page/keyboard.ts", "if (/^Numpad([0-9]|Decimal)$/.test(e.code)) {", "if (false) {", KEYS),
    ("pressed-twice", "page/keyboard.ts", "this.#up(e.code); this.#down.set(", "this.#down.set(", KEYS),
    ("way-out-leaves-nothing-down", "page/keyboard.ts", "if (leave) this.release(); return", "return", KEYS),
    ("shortcut-is-no-way-out", "page/keyboard.ts", "this.#leave = this.#down.size === 2 && LEAVE", "this.#leave = LEAVE", KEYS),
    ("small-turn-is-no-tap", "page/keyboard.ts", "static SLIP = 0.012;", "static SLIP = 0;", KEYS),
    ("first-move-is-seen", "page/keyboard.ts", "then(() => this.#step(), Wheel.START)", "then(() => this.#step(), Wheel.STEP)", KEYS),
    ("finger-rests", "page/keyboard.ts", "then(() => this.end(), Wheel.REST)", "then(() => this.end(), 0)", KEYS),
    ("finger-rests-at-the-edge", "page/keyboard.ts", "}, Wheel.TURN);", "}, 0);", KEYS),
    ("finger-glides", "page/keyboard.ts", "Math.max(0.01, Math.min(0.1, far / 2)) / far)", "9)", KEYS),
    ("finger-stays-off-the-edge", "page/keyboard.ts", "inside = (v: number) => Math.min(hi, Math.max(lo, v))", "inside = (v: number) => v", KEYS),
    ("finger-goes-the-whole-way", "page/keyboard.ts", "v - (to[i] - this.#at[i]))", "v - want[i])", KEYS),
    ("turn-has-an-end", "page/keyboard.ts", "Math.min(Wheel.MOST, Math.max(-Wheel.MOST, v - [dx, dy][i]))", "v - [dx, dy][i]", KEYS),
    ("next-turn-same-finger", "page/keyboard.ts", "if (!this.#gliding) { clearTimeout(this.#timer);", "{ this.#lift(); clearTimeout(this.#timer);", KEYS),
    ("tab-goes-past", "page/keyboard.ts", "if (!typing) { if (e.key", "if (false) { if (e.key", KEYS),
    ("other-window-leaves-nothing-down", "page/keyboard.ts", 'canvas.addEventListener("blur", () => { keys.release(); ', 'canvas.addEventListener("blur", () => { ', KEYS),
    ("hidden-page-leaves-nothing-down", "page/keyboard.ts", "if (document.hidden) { keys.release(); wheel.end(); }", "", KEYS),
    ("click-elsewhere-ends-typing", "page/keyboard.ts", "if (document.activeElement !== canvas) typing = false;", "", KEYS),
    ("desktop-not-ready", "page/keyboard.ts", "if (to.ready() && keys.press(e, all))", "if (keys.press(e, all))", KEYS),
    ("page-scrolls-before-a-click", "page/keyboard.ts", "if (!typing || e.ctrlKey || !to.ready()) return;", "if (e.ctrlKey || !to.ready()) return;", KEYS),
    ("ctrl-wheel-is-zoom", "page/keyboard.ts", "if (!typing || e.ctrlKey || !to.ready()) return;", "if (!typing || !to.ready()) return;", KEYS),
    ("keys-only-in-full-screen", "page/keyboard.ts", "if (!document.fullscreenElement) { all = false;", "if (!document.fullscreenElement) {", KEYS),
    ("way-out-of-full-screen", "page/keyboard.ts", "if (document.fullscreenElement) void document.exitFullscreen();", "", KEYS),
    ("focus-is-seen", "page/keyboard.ts", "canvas.style.outline = here ?", "canvas.style.outline = false ?", KEYS),
]


def one(m):
    ident, name, old, new, test = m
    with tempfile.TemporaryDirectory(prefix="gbos-web-mutate.") as tmp:
        copy = Path(tmp) / "web"
        shutil.copytree(WEB, copy)
        text = (copy / name).read_text(encoding="utf-8")
        if text.count(old) != 1:
            return ident, f"STALE ({text.count(old)} times in {name})"
        (copy / name).write_text(text.replace(old, new), encoding="utf-8")
        run = subprocess.run(test, env={**os.environ, "GBOS_WEB_DIR": str(copy), "TMPDIR": tmp}, capture_output=True, text=True)
    failed = [line for line in run.stdout.splitlines() if line.startswith("FAIL ")]
    if run.returncode == 0:
        return ident, "NOT CAUGHT: the test stays green"
    return ident, "" if failed else f"NO-FAIL: exit {run.returncode} without a failed check"


def main():
    args, jobs = sys.argv[1:], 4
    if args[:1] == ["-j"]:
        jobs, args = int(args[1]), args[2:]
    unknown = set(args) - {m[0] for m in MUTATIONS}
    if unknown:
        sys.exit(f"unknown: {', '.join(sorted(unknown))}")
    if sys.platform != "linux":
        print("SKIP the mutations of source/source.sh: Linux only")
    for test in (RUN, PAGE, KEYS, LIMIT, PACK, SITE, SOURCE): # a test that is red already proves nothing
        run = subprocess.run(test, env={**os.environ, "GBOS_WEB_DIR": str(WEB)}, capture_output=True, text=True)
        if run.returncode:
            said = [line for line in run.stdout.splitlines() if line.startswith("FAIL ")] or run.stderr.splitlines()[-5:]
            sys.exit("\n".join([*said, f"{Path(test[-1]).name} fails without a mutation"]))
    todo = [m for m in MUTATIONS if (not args or m[0] in args) and (m[4] is not SOURCE or sys.platform == "linux")]
    with ThreadPoolExecutor(jobs) as pool:
        results = list(pool.map(one, todo))
    for ident, problem in results:
        print(f"{'FAIL' if problem else 'PASS'} {ident}{': ' + problem if problem else ''}")
    bad = sum(1 for _, problem in results if problem)
    print(f"web mutations: {len(results) - bad} caught, {bad} not")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
