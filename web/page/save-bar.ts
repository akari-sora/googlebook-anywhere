// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// save-bar.ts: the button "Save this desktop" under the picture and what it says, in four languages. gbos.ts shows it when
// there is a desktop to save, and does the saving.
type Words = Record<"save" | "saving" | "saved" | "failed" | "still" | "room", string>;
export const TEXT: Record<string, Words> = {
	en: {
		save: "Save this desktop", saving: "Saving as soon as nothing moves in the picture. This can take a minute.", saved: "Saved, {size}. Open this address again and you are back here.",
		failed: "Not saved: {why}", still: "the picture kept moving. Wait until nothing moves, then try again.", room: "the browser has no more room on this disk.",
	},
	"zh-TW": {
		save: "儲存這個桌面", saving: "等畫面不動了就會儲存，最多大約一分鐘。", saved: "已儲存，{size}。再開啟這個網址，就會回到這裡。",
		failed: "沒有存成：{why}", still: "畫面一直在動。等畫面不動了再試一次。", room: "這個磁碟已經沒有空間給瀏覽器用了。",
	},
	"zh-CN": {
		save: "保存这个桌面", saving: "等画面不动了就会保存，最多大约一分钟。", saved: "已保存，{size}。再打开这个网址，就会回到这里。",
		failed: "没有保存成功：{why}", still: "画面一直在动。等画面不动了再试一次。", room: "这个磁盘已经没有空间给浏览器用了。",
	},
	ja: {
		save: "このデスクトップを保存", saving: "画面の動きが止まりしだい保存します。1分ほどかかることがあります。", saved: "保存しました（{size}）。このアドレスをもう一度開くと、ここに戻ります。",
		failed: "保存できませんでした。{why}", still: "画面が動き続けています。動きが止まってから、もう一度お試しください。", room: "このディスクには、ブラウザーが使える空きがもうありません。",
	},
};

/** The first of the visitor's languages that there are words for; else English. */
export function language(wanted: readonly string[]): string {
	for (const w of wanted) {
		const l = w.toLowerCase();
		if (/^zh\b/.test(l)) return /hant|-(tw|hk|mo)\b/.test(l) ? "zh-TW" : "zh-CN";
		for (const k of ["en", "ja"]) if (l === k || l.startsWith(`${k}-`)) return k;
	}
	return "en";
}

const why = (e: any, w: Words) => (e?.name === "NotStillError" ? w.still : e?.name === "QuotaExceededError" || /no more room/.test(e?.message) ? w.room : String(e?.message ?? e));

/** `save` resolves with the bytes it wrote. The button stays focused while it works (aria-disabled), and a press then does nothing. */
export function saveBar(bar: HTMLElement, button: HTMLElement, said: HTMLElement, save: () => Promise<number>, wanted: readonly string[] = navigator.languages) {
	const lang = language(wanted), w = TEXT[lang]; let busy = false; bar.lang = lang; button.textContent = w.save;
	const say = (state: string, text: string) => { busy = state === "saving"; button.setAttribute("aria-disabled", String(busy)); bar.dataset.state = state; said.textContent = text; };
	button.addEventListener("click", async () => {
		if (busy) return; say("saving", w.saving);
		try { const n = await save(); say("saved", w.saved.replace("{size}", () => `${(n / 1e9).toFixed(1)} GB`)); } catch (e) { say("failed", w.failed.replace("{why}", () => why(e, w))); }
	});
	return { show(on: boolean) { bar.hidden = !on; } };
}
