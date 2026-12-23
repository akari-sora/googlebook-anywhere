// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// first-start.ts: the choice beside the file chooser, what the page says around the first start (?snap=auto, the default), and what this browser
// remembers of both. The import ends with a started desktop, saved in this browser before anyone has touched it; every later visit
// goes on from that one. It is saved once more when it has nothing left to do, so that apps open quickly. Unticked, or after it failed twice in a row, every visit boots. gbos.ts does the work.
import { patience } from "/timers.ts";
type Words = Record<"fetch" | "terms" | "decide" | "getting" | "reading" | "nofile" | "noget" | "full" | "damaged" | "strange" | "offline" | "file" | "keep" | "before" | "without" | "starting" | "renewed" | "anew" | "ready" | "saved" | "waking" | "click" | "restored" | "leave" | "failed" | "room" | "slow" | "bare" | "dead" | "off" | "broken" | "slowdisk" | "again" | "retry" | "forget" | "forgotten" | "drop" | "dropped" | "lost" | "busy" | "other", string>;
export const TEXT: Record<string, Words> = {
	en: {
		fetch: "Get the image from Google now (about 3 GB)", terms: "Google's terms for it:",
		decide: "This project has no permission from Google. Read the terms and decide for yourself whether you may use the image this way.",
		getting: "Getting your image from Google: {n} %", reading: "Reading your image: {n} %",
		nofile: "That file did not work: {why} Choose the recovery file again.", noget: "That did not work: {why} What has arrived stays here, so try again.",
		full: "This disk does not have enough free space: the image needs about 3.5 GB. Free some space and try again.", damaged: "it is damaged or incomplete.", strange: "it is not a Googlebook OS recovery file.", offline: "the connection to Google failed.",
		file: "Choose your Googlebook OS recovery file (the .zip you downloaded from Google). It stays in this browser.",
		keep: "Keep the started desktop for quick visits. It is saved before you touch anything, and it is not encrypted.",
		before: "The first start happens once; only some updates of this page need it again. It takes one to three minutes: about 70 seconds on an Apple M6 with nothing else running. After that the desktop is there in 0.3 seconds while its files are still in the computer's memory. When they have to be read from the disk, it takes longer. For a moment this needs up to 6 GB of free space on this disk, afterwards 4.7 GB: your image takes 3.4 GB and the started desktop up to 1.3 GB, and the desktop is saved a second time before the first copy goes. All of it stays in this browser and can be deleted here. What you change on the desktop is not kept.",
		without: "Every visit then starts from the beginning, which takes a minute or more. This needs up to 4 GB of free space on this disk for your image. It stays in this browser and can be deleted here. What you change on the desktop is not kept.",
		starting: "First start. It takes one to three minutes; later visits do not need it. You can use other tabs meanwhile. Clicks count only when it is done. Saving it needs up to 2.6 GB of free space.",
		renewed: "This page has a new version, and the desktop saved with the old one does not fit it. So the desktop is set up once more, which takes one to three minutes. There is nothing to choose or download again: your image from Google is still in this browser. You can use other tabs meanwhile. Clicks count only when it is done.",
		anew: "The last start of Googlebook OS did not work, so this page starts it again by itself, from the beginning. That takes one to three minutes. There is nothing to choose or download again. You can use other tabs meanwhile. Until it is done, clicks may do nothing.",
		ready: "Ready: ", saved: "Ready. This desktop is now saved in this browser, unencrypted, on this computer only. Every visit starts from it, so what you change is not kept.",
		waking: "This is your saved desktop. The system behind it is still starting.", click: "Please click again.",
		restored: "This is your saved desktop. What you change is not kept.", leave: " Leave it alone for about two more minutes, just once, and apps will open faster on every later visit.",
		failed: "Your image is ready, but the started desktop could not be saved: {why} The next visit starts from the beginning.", room: "the browser has no more room on this disk.", slow: "this disk took longer than two minutes.", bare: "Googlebook OS did not finish drawing its desktop.",
		dead: "Googlebook OS did not start, although this page tried more than once. Your image is still in this browser.",
		off: "The started desktop is not kept: every visit starts from the beginning. Keeping it needs up to 2.6 GB of free space and is not encrypted. What you change is never kept.", again: "Start again and keep the started desktop",
		broken: "Quick start does not work in this browser, so every visit starts from the beginning. What you change is not kept.", retry: "Try again",
		slowdisk: "This disk was too slow to save the started desktop, so every visit starts from the beginning. What you change is not kept.",
		forget: "Delete the saved desktop", forgotten: "The saved desktop is deleted. Your image stays; every visit now starts from the beginning.",
		drop: "Delete the image and the saved desktop", dropped: "The image and the saved desktop are deleted.", lost: "Your image is no longer in this browser. A browser deletes such files by itself when the disk gets full. Please choose the recovery file again.", busy: "Another tab still uses them. Close it and try again.", other: "Another tab with this page is preparing your image and does not get any further. Close that tab; this one then goes on by itself.",
	},
	"zh-TW": {
		fetch: "現在就從 Google 下載映像檔（約 3 GB）", terms: "Google 對映像檔的條款：",
		decide: "我們的翻譯：復原映像檔僅供在你個人的、或由組織管理的 Googlebook 裝置上使用；除非裝置隨附的授權條款明文允許，否則不得反組譯、反編譯、進行逆向工程、修改或再散布。本專案沒有取得 Google 的許可。請自行閱讀條款，並判斷你是否可以這樣使用這個映像檔。",
		getting: "正在從 Google 下載映像檔：{n} %", reading: "正在讀取你的映像檔：{n} %",
		nofile: "這個檔案不能用：{why}請再選一次復原映像檔。", noget: "沒有成功：{why}已經下載的部分會保留，請再試一次。",
		full: "這個磁碟的空間不夠：映像檔大約需要 3.5 GB。請先騰出空間，再試一次。", damaged: "檔案已損壞或不完整。", strange: "它不是 Googlebook OS 的復原映像檔。", offline: "無法連線到 Google。",
		file: "選擇你的 Googlebook OS 復原映像檔（從 Google 下載的 .zip）。它只會留在這個瀏覽器裡。",
		keep: "保留啟動好的桌面，下次很快就能打開。它在你操作之前就存好，沒有加密。",
		before: "第一次啟動只需要一次；這個網頁有些更新之後，才要再來一次。它要 1 到 3 分鐘：在沒有其他工作的 Apple M6 上大約 70 秒。之後只要檔案還在電腦的記憶體裡，0.3 秒就能看到桌面。檔案要從磁碟讀時，會久一點。這個磁碟短時間內最多需要 6 GB 的空間，之後是 4.7 GB：你的映像檔占 3.4 GB，啟動好的桌面最多 1.3 GB；桌面會再存一次，新的存好之後才刪掉舊的。全部只存在這個瀏覽器裡，也可以在這裡刪除。你在桌面上做的變更不會保留。",
		without: "這樣每次都會從頭啟動，要一分鐘以上。這個磁碟最多需要 4 GB 的空間存放你的映像檔。它只存在這個瀏覽器裡，也可以在這裡刪除。你在桌面上做的變更不會保留。",
		starting: "第一次啟動，要 1 到 3 分鐘；之後打開不用再等這麼久。這段時間可以去看別的分頁。完成之前，點擊不會有作用。存下來最多需要 2.6 GB 的空間。",
		renewed: "這個網頁有新版本，用舊版存下的桌面不能再用，所以要重新準備一次桌面，需要 1 到 3 分鐘。不用重新選檔案，也不用重新下載：Google 的映像檔還在這個瀏覽器裡。這段時間可以去看別的分頁。完成之前，點擊不會有作用。",
		anew: "上一次啟動 Googlebook OS 沒有成功，所以這個網頁自己從頭再啟動一次，需要 1 到 3 分鐘。不用重新選檔案，也不用重新下載。這段時間可以去看別的分頁。完成之前，點擊可能不會有作用。",
		ready: "準備好了：", saved: "準備好了。這個桌面已存在這個瀏覽器裡，沒有加密，只在這台電腦上。每次開啟都從這裡開始，所以你做的變更不會保留。",
		waking: "這是你存好的桌面，背後的系統還在啟動。", click: "請再點一次。",
		restored: "這是你存好的桌面。你做的變更不會保留。", leave: "再放著大約兩分鐘不要操作，之後每次造訪，應用程式都會開得更快；只需要這樣做一次。",
		failed: "你的映像檔已經可以用，但啟動好的桌面沒有存成：{why}下次會從頭啟動。", room: "這個磁碟已經沒有空間給瀏覽器用了。", slow: "這個磁碟太慢，兩分鐘內寫不完。", bare: "Googlebook OS 沒有把桌面畫完。",
		dead: "Googlebook OS 沒有啟動成功，這個網頁已經試了不只一次。你的映像檔還在這個瀏覽器裡。",
		off: "沒有保留啟動好的桌面，每次都會從頭啟動。保留它最多需要 2.6 GB 的空間，而且沒有加密。你做的變更都不會保留。", again: "重新啟動並保留桌面",
		broken: "快速啟動在這個瀏覽器裡無法使用，所以每次都會從頭啟動。你做的變更不會保留。", retry: "再試一次",
		slowdisk: "這個磁碟太慢，存不下啟動好的桌面，所以每次都會從頭啟動。你做的變更不會保留。",
		forget: "刪除存好的桌面", forgotten: "存好的桌面已刪除。你的映像檔還在，之後每次都會從頭啟動。",
		drop: "刪除映像檔和存好的桌面", dropped: "映像檔和存好的桌面都已刪除。", lost: "你的映像檔已經不在這個瀏覽器裡。磁碟空間不足時，瀏覽器會自己刪除這類檔案。請再選一次復原映像檔。", busy: "另一個分頁還在使用。請先關閉它，再試一次。", other: "另一個分頁正在準備你的映像檔，但一直沒有完成。請關閉那個分頁，這裡就會自己接著做。",
	},
	"zh-CN": {
		fetch: "现在就从 Google 下载镜像文件（约 3 GB）", terms: "Google 对镜像文件的条款：",
		decide: "我们的翻译：恢复镜像文件仅供在你个人的、或由组织管理的 Googlebook 设备上使用；除非设备附带的许可条款明确允许，否则不得反汇编、反编译、进行逆向工程、修改或再分发。本项目没有取得 Google 的许可。请自行阅读条款，并判断你是否可以这样使用这个镜像文件。",
		getting: "正在从 Google 下载镜像文件：{n} %", reading: "正在读取你的镜像文件：{n} %",
		nofile: "这个文件不能用：{why}请再选一次恢复镜像文件。", noget: "没有成功：{why}已经下载的部分会保留，请再试一次。",
		full: "这个磁盘的空间不够：镜像文件大约需要 3.5 GB。请先腾出空间，再试一次。", damaged: "文件已损坏或不完整。", strange: "它不是 Googlebook OS 的恢复镜像文件。", offline: "无法连接到 Google。",
		file: "选择你的 Googlebook OS 恢复镜像文件（从 Google 下载的 .zip）。它只会留在这个浏览器里。",
		keep: "保留启动好的桌面，下次很快就能打开。它在你操作之前就保存好，没有加密。",
		before: "第一次启动只需要一次；这个网页有些更新之后，才要再来一次。它要 1 到 3 分钟：在没有其他任务的 Apple M6 上大约 70 秒。之后只要文件还在电脑的内存里，0.3 秒就能看到桌面。文件要从磁盘读时，会久一点。这个磁盘短时间内最多需要 6 GB 的空间，之后是 4.7 GB：你的镜像文件占 3.4 GB，启动好的桌面最多 1.3 GB；桌面会再保存一次，新的保存好之后才删除旧的。全部只保存在这个浏览器里，也可以在这里删除。你在桌面上做的更改不会保留。",
		without: "这样每次都会从头启动，要一分钟以上。这个磁盘最多需要 4 GB 的空间存放你的镜像文件。它只保存在这个浏览器里，也可以在这里删除。你在桌面上做的更改不会保留。",
		starting: "第一次启动，要 1 到 3 分钟；之后打开不用再等这么久。这段时间可以去看别的标签页。完成之前，点击不会起作用。保存最多需要 2.6 GB 的空间。",
		renewed: "这个网页有新版本，用旧版保存的桌面不能再用，所以要重新准备一次桌面，需要 1 到 3 分钟。不用重新选文件，也不用重新下载：Google 的镜像文件还在这个浏览器里。这段时间可以去看别的标签页。完成之前，点击不会起作用。",
		anew: "上一次启动 Googlebook OS 没有成功，所以这个网页自己从头再启动一次，需要 1 到 3 分钟。不用重新选文件，也不用重新下载。这段时间可以去看别的标签页。完成之前，点击可能不会起作用。",
		ready: "准备好了：", saved: "准备好了。这个桌面已保存在这个浏览器里，没有加密，只在这台电脑上。每次打开都从这里开始，所以你做的更改不会保留。",
		waking: "这是你保存的桌面，背后的系统还在启动。", click: "请再点击一次。",
		restored: "这是你保存的桌面。你做的更改不会保留。", leave: "再放着大约两分钟不要操作，以后每次访问，应用都会打开得更快；只需要这样做一次。",
		failed: "你的镜像文件已经可以用，但启动好的桌面没有保存成功：{why}下次会从头启动。", room: "这个磁盘已经没有空间给浏览器用了。", slow: "这个磁盘太慢，两分钟内写不完。", bare: "Googlebook OS 没有把桌面画完。",
		dead: "Googlebook OS 没有启动成功，这个网页已经试了不止一次。你的镜像文件还在这个浏览器里。",
		off: "没有保留启动好的桌面，每次都会从头启动。保留它最多需要 2.6 GB 的空间，而且没有加密。你做的更改都不会保留。", again: "重新启动并保留桌面",
		broken: "快速启动在这个浏览器里无法使用，所以每次都会从头启动。你做的更改不会保留。", retry: "再试一次",
		slowdisk: "这个磁盘太慢，保存不了启动好的桌面，所以每次都会从头启动。你做的更改不会保留。",
		forget: "删除保存的桌面", forgotten: "保存的桌面已删除。你的镜像文件还在，之后每次都会从头启动。",
		drop: "删除镜像文件和保存的桌面", dropped: "镜像文件和保存的桌面都已删除。", lost: "你的镜像文件已经不在这个浏览器里。磁盘空间不足时，浏览器会自己删除这类文件。请再选一次恢复镜像文件。", busy: "另一个标签页还在使用。请先关闭它，再试一次。", other: "另一个标签页正在准备你的镜像文件，但一直没有完成。请关闭那个标签页，这里就会自己接着做。",
	},
	ja: {
		fetch: "イメージを今すぐ Google から取得する（約 3 GB）", terms: "イメージについての Google の規約：",
		decide: "このプロジェクトによる訳：リカバリーイメージは、個人の、または組織が管理する Googlebook デバイスで使用する目的に限って提供されます。デバイスに付属するライセンス条項で明示的に許可されている場合を除き、逆アセンブル、逆コンパイル、リバースエンジニアリング、改変、再配布を行うことはできません。このプロジェクトは Google の許可を得ていません。規約を読み、イメージをこのように使ってよいかどうかをご自身で判断してください。",
		getting: "Google からイメージを取得しています：{n} %", reading: "イメージを読み込んでいます：{n} %",
		nofile: "このファイルは使えませんでした。{why}リカバリーイメージをもう一度選んでください。", noget: "取得できませんでした。{why}届いた部分は残っているので、もう一度試してください。",
		full: "このディスクの空きが足りません。イメージには約 3.5 GB が必要です。空きを増やしてから、もう一度試してください。", damaged: "ファイルが壊れているか、不完全です。", strange: "Googlebook OS のリカバリーイメージではありません。", offline: "Google に接続できませんでした。",
		file: "Googlebook OS のリカバリーイメージ（Google からダウンロードした .zip）を選んでください。このブラウザーの中だけに保存されます。",
		keep: "起動したデスクトップを残して、次回からすばやく開きます。操作する前の状態で保存され、暗号化はされません。",
		before: "初回の起動は一度だけです。このページの更新によっては、もう一度必要になることがあります。1〜3分かかります（ほかの作業をしていない Apple M6 で約70秒）。次回からは、ファイルがコンピューターのメモリーに残っている間は0.3秒でデスクトップが表示されます。ディスクから読むときは、もう少しかかります。このディスクに、一時的に最大 6 GB、その後は 4.7 GB の空きが必要です。イメージに 3.4 GB、起動したデスクトップに最大 1.3 GB を使います。デスクトップはもう一度保存され、新しいほうができてから古いほうが削除されます。すべてこのブラウザーの中だけに保存され、ここで削除できます。デスクトップで変更した内容は残りません。",
		without: "毎回最初から起動し、1分以上かかります。イメージのために、このディスクに最大 4 GB の空きが必要です。このブラウザーの中だけに保存され、ここで削除できます。デスクトップで変更した内容は残りません。",
		starting: "初回の起動です。1〜3分かかりますが、次回からは必要ありません。待つ間はほかのタブを使えます。終わるまでクリックは反映されません。保存には最大 2.6 GB の空きが必要です。",
		renewed: "このページが新しくなり、前の版で保存したデスクトップは使えなくなりました。そのため、デスクトップをもう一度だけ準備します。1〜3分かかります。Google のイメージはこのブラウザーに残っているので、ファイルを選び直したり、ダウンロードし直したりする必要はありません。待つ間はほかのタブを使えます。終わるまでクリックは反映されません。",
		anew: "前回の Googlebook OS の起動がうまくいかなかったため、このページが最初から起動し直しています。1〜3分かかります。ファイルを選び直したり、ダウンロードし直したりする必要はありません。待つ間はほかのタブを使えます。終わるまで、クリックが反映されないことがあります。",
		ready: "準備完了：", saved: "準備ができました。このデスクトップは、このブラウザーの中に暗号化せずに、このコンピューターにだけ保存されました。毎回ここから始まるため、変更した内容は残りません。",
		waking: "保存したデスクトップです。中のシステムはまだ起動中です。", click: "もう一度クリックしてください。",
		restored: "保存したデスクトップです。変更した内容は残りません。", leave: "一度だけ、このままあと約2分間操作しないでおくと、次回からアプリが速く開きます。",
		failed: "イメージは使えますが、起動したデスクトップを保存できませんでした。{why}次回は最初から起動します。", room: "このディスクには、ブラウザーが使える空きがもうありません。", slow: "このディスクでは2分以内に書き込めませんでした。", bare: "Googlebook OS のデスクトップの表示が終わりませんでした。",
		dead: "Googlebook OS が起動しませんでした。このページは2回以上試しました。イメージはこのブラウザーに残っています。",
		off: "起動したデスクトップは残していないため、毎回最初から起動します。残すには最大 2.6 GB の空きが必要で、暗号化はされません。変更した内容はどちらの場合も残りません。", again: "もう一度起動してデスクトップを残す",
		broken: "このブラウザーではクイック起動を使えないため、毎回最初から起動します。変更した内容は残りません。", retry: "もう一度試す",
		slowdisk: "このディスクは遅く、起動したデスクトップを保存できなかったため、毎回最初から起動します。変更した内容は残りません。",
		forget: "保存したデスクトップを削除", forgotten: "保存したデスクトップを削除しました。イメージは残っています。これからは毎回最初から起動します。",
		drop: "イメージと保存したデスクトップを削除", dropped: "イメージと保存したデスクトップを削除しました。", lost: "イメージはもうこのブラウザーにありません。ディスクの空きが少なくなると、ブラウザーがこのようなファイルを自動で削除することがあります。リカバリーイメージをもう一度選んでください。", busy: "別のタブがまだ使っています。閉じてから、もう一度試してください。", other: "別のタブがイメージを準備していますが、終わりません。そのタブを閉じると、このタブが自動で続きを行います。",
	},
};
export const language = (wanted: readonly string[]) => { for (const x of wanted) { const l = x.toLowerCase(); if (/^zh\b/.test(l)) return /hant|-(tw|hk|mo)\b/.test(l) ? "zh-TW" : "zh-CN"; for (const k of ["en", "ja"]) if (l === k || l.startsWith(`${k}-`)) return k; } return "en"; };

/**
 * What this browser remembers: the visitor's choice (`keep`), restores that failed since the last good one, and a disk that was too
 * slow for a save, and a second save that did not work (`late`: not tried again). `stop`: why no desktop is kept or used, or null. After two failed restores in a row a browser would boot and write
 * gigabytes on every visit, and a slow disk would hold every visitor for two minutes: both stop until the visitor says "try again".
 */
export function remembered(store: Pick<Storage, "getItem" | "setItem"> = localStorage) {
	const m = { keep: true, fails: 0, slow: false, late: false }; try { const was = JSON.parse(store.getItem("gbos-first") ?? "{}"); m.keep = was.keep !== false; m.fails = Number(was.fails) || 0; m.slow = was.slow === true; m.late = was.late === true; } catch {} // unreadable: as on a first visit
	const put = (c: Partial<typeof m>) => { Object.assign(m, c); try { store.setItem("gbos-first", JSON.stringify(m)); } catch {} }; let counted = false;
	return {
		get keep() { return m.keep; }, get stop(): "off" | "broken" | "slowdisk" | null { return !m.keep ? "off" : m.fails >= 2 ? "broken" : m.slow ? "slowdisk" : null; },
		get late() { return m.late; }, noLater(late: boolean) { put({ late }); },
		choose(keep: boolean) { put({ keep }); }, /** This visit's saved desktop did not start (however often that is heard: one failure). */ failed() { if (!counted) { counted = true; put({ fails: m.fails + 1 }); } },
		/** It did, by every check. After failed() it says nothing: one check may find it good after another found it bad. */ worked() { if (m.fails && !counted) put({ fails: 0 }); }, tooSlow() { put({ slow: true }); }, again() { put({ keep: true, fails: 0, slow: false, late: false }); }, /** The image goes too: only the choice stays. */ fresh() { put({ fails: 0, slow: false, late: false }); },
	};
}

/** The button that fetches the image, and Google's terms for it, which stand there in Google's own words. */
export function offer(box: HTMLElement, wanted: readonly string[] = navigator.languages) { const w = TEXT[box.lang = language(wanted)], [terms, decide] = box.querySelectorAll("span"); box.querySelector("button")!.textContent = w.fetch; terms.textContent = w.terms; decide.textContent = w.decide; }

/** What stands under the file chooser while the image comes in (`got`: from Google, not from the visitor's file), and when it did not. */
export function importing(wanted: readonly string[] = navigator.languages) {
	const w = TEXT[language(wanted)], why = (m: string) => (/damaged|ends early/.test(m) ? w.damaged : /neither a zip|zip file is empty|no partition table|"super"|this image has no|not the (file|one) this page/.test(m) ? w.strange : /connection|server/.test(m) ? w.offline : `${m}.`);
	return { progress: (part: number, got: boolean) => (got ? w.getting : w.reading).replace("{n}", String(Math.round(part * 100))), failed: (e: any, got: boolean) => { const m = String(e?.message ?? e); return e?.name === "QuotaExceededError" || /no more room/.test(m) ? w.full : (got ? w.noget : w.nofile).replace("{why}", () => why(m)); } };
}

/** The browser had no more room for what it should keep: in its own words, in Chrome's for a full disk, or in ours. */
export const full = (e: any) => e?.name === "QuotaExceededError" || /no more room|no space available/i.test(e?.message);

/**
 * What asks for the file (`ask`), the choice beside it (`choice`), the line under the picture (`box`) and its buttons, which delete the saved desktop
 * (`forget`), delete the image with it (`drop`), or start again and keep the desktop (`restart`). `say(state)`: one of the words above; `leave`: with the wish to leave the desktop alone.
 */
export function firstStart(box: HTMLElement, ask: HTMLElement, choice: HTMLElement, mind: ReturnType<typeof remembered>, forget: () => Promise<void>, drop: () => void, restart: () => void, wanted: readonly string[] = navigator.languages) {
	const lang = language(wanted), w = TEXT[lang], line = box.querySelector("span")!, [one, all, more] = box.querySelectorAll("button"); box.lang = ask.lang = choice.lang = lang; ask.textContent = w.file; one.textContent = w.forget; all.textContent = w.drop;
	const tick = choice.querySelector("input")!, room = choice.querySelector("p")!, needs = () => { room.textContent = tick.checked ? w.before : w.without; }; choice.querySelector("span")!.textContent = w.keep; tick.checked = mind.keep; needs();
	tick.addEventListener("change", () => { mind.choose(tick.checked); needs(); });
	const say = (state: "starting" | "renewed" | "anew" | "saved" | "waking" | "restored" | "failed" | "dead" | "off" | "broken" | "slowdisk" | "forgotten" | "dropped" | "lost" | "busy" | "other", e?: any, leave = false) => {
		box.hidden = false; box.dataset.state = state; one.hidden = state !== "saved" && state !== "restored"; all.hidden = ["starting", "renewed", "anew", "waking", "dropped", "lost", "other"].includes(state); more.hidden = !["dead", "off", "broken", "slowdisk", "forgotten"].includes(state); more.textContent = ["dead", "broken", "slowdisk"].includes(state) ? w.retry : w.again;
		line.textContent = w[state].replace("{why}", () => (full(e) ? w.room : e?.name === "SaveTooSlowError" ? w.slow : e?.name === "NoDesktopError" ? w.bare : `${String(e?.message ?? e)}.`)) + (leave ? w.leave : "");
		if (state === "saved" && document.hidden && !document.title.startsWith(w.ready)) { const was = document.title; document.title = w.ready + was; document.addEventListener("visibilitychange", () => { document.title = was; }, { once: true }); } // seen from another tab
	};
	// Deleted is deleted: without this the next visit would write the gigabytes again.
	one.addEventListener("click", () => void forget().then(() => { mind.choose(false); say("forgotten"); }, (e) => { line.textContent = String(e?.message ?? e); })); all.addEventListener("click", drop); more.addEventListener("click", () => { if (box.dataset.state !== "dead") mind.again(); restart(); }); // a start that failed says nothing about keeping a desktop: that choice stays
	return say;
}

/** The guest's answer to "desk" (guest/add/usr/lib/gbos/ask.sh), as the lines dumpsys has it in: what complete() reads. */
export function windows(answer: string) {
	const [list, wall = ""] = answer.split("|"), line = (x: string, i: number) => { const at = x.lastIndexOf(":"); return `Window #${i} Window{0 u10 ${x.slice(0, at)}}:\n mDrawState=${x.slice(at + 1)}`; };
	return [...list.split(" ").filter(Boolean).map(line), ...wall.split(" ").filter(Boolean).map((x) => `bitmap dimensions=${x}`)].join("\n");
}
/**
 * Is the desktop whole? Its three windows (taskbar, launcher, wallpaper) have drawn, and no window is waiting for its first picture.
 * Each of these is needed: the launcher's window has already drawn when it shows nothing but a loading ring, and the taskbar is there
 * for a moment before the launcher makes all of it anew. The wallpaper's window says "drawn" before there is a picture in it: a slow
 * computer was black there for more than a minute. So the wallpaper itself is asked too (-1x-1 until its picture is loaded).
 */
export function complete(windows: string) {
	const drawn = new Set<string>(); let name = "";
	for (const l of windows.split("\n")) { const w = /Window #\d+ Window\{(.*)\}/.exec(l), d = /mDrawState=(\w+)/.exec(l)?.[1]; if (w) name = w[1].split(/[ ./]/).at(-1)!; if (d === "HAS_DRAWN") drawn.add(name); else if (d && d !== "NO_SURFACE") return false; }
	const wall = [...windows.matchAll(/bitmap dimensions=(\S+)/g)].map((m) => m[1]);
	return ["Taskbar", "NexusLauncherActivity", "ImageWallpaper"].every((n) => drawn.has(n)) && wall.length > 0 && wall.every((s) => /^[1-9]\d*x[1-9]\d*$/.test(s));
}

/**
 * Waits until `whole` says so. The next question comes `every` ms after the last answer, so a slow machine is asked less often. Rejects
 * when `late` says so: a start without a desktop is not a finished one.
 */
export async function desktop(whole: () => Promise<boolean>, late: () => boolean, every = 2000) {
	for (; !late(); await new Promise((r) => setTimeout(r, every))) if (await whole()) return;
	throw Object.assign(new Error("Android did not finish its desktop"), { name: "NoDesktopError" });
}

/**
 * Waits until the desktop is finished: by its picture, once `there` says that all of it is drawn. Rest before that does not count: on a
 * slow start the launcher's loading ring turned on a black screen for longer than any rest asked for here, and a saved ring is what
 * every later visit would open with. "The same" leaves out a spot of up to 1 % (this desktop has a small moving one, and that ring is
 * one too). While it is being built it rests for up to 2.4 s at a time. Then it looks finished, and
 * 2 to 9 s later the launcher draws all of it once more (10 starts looked at, every one): saved before that, the icons would go away
 * and come back on every later visit. So: a picture that rested, went and came back has to rest for `ms`; one that never went, for
 * `alone`. These times are from a computer that needs 40 s to the unlocked user; a slower one (`pace` times that) rests longer in
 * between, so all of them are multiplied. Returns when that rest began (performance.now()), or null when the visitor has
 * looked at the page for `most` ms after `there`. Rejects when `there` does.
 */
export async function settled(canvas: HTMLCanvasElement, there: Promise<void>, pace = 1, ms = 3000 * pace, alone = 12000 * pace, most = 90000 * pace) {
	const c = document.createElement("canvas"), W = 54, H = 96; c.width = W; c.height = H; const x = c.getContext("2d", { willReadFrequently: true }), rested: number[][] = []; let ref: number[] | null = null, since = 0, from = Infinity, late = () => false, none: any = null; there.then(() => { from = performance.now(); late = patience(most); }, (e) => { none = e; });
	const same = (a: number[], b: number[]) => a.reduce((n, v, i) => n + +(v !== b[i]), 0) <= 0.01 * a.length;
	for (;;) {
		if (none) throw none;
		x.drawImage(canvas, 0, 0, W, H); const d = x.getImageData(0, 0, W, H).data, p = Array.from({ length: W * H }, (_, i) => (d[4 * i] >> 5) * 4 + (d[4 * i + 1] >> 6)), t = performance.now();
		if (!ref || !same(p, ref)) { if (ref && t - since >= 1000 * pace) rested.push(ref); ref = p; since = t; } else { const at = Math.max(since, from); if (t - at >= ms && (t - at >= alone || rested.some((r) => same(r, p)))) return Math.round(at); }
		if (late()) return null; await new Promise((r) => setTimeout(r, 200));
	}
}

/**
 * Waits until the machine has nothing left to do, for the second save: for `rest` ms its CPUs were busy for no more than `share` of
 * their time. `ticks` says how long they were busy and how much time there was, both since its start. Seen on an Apple M6: busy for 95 to 99 % during the first 90 s, then for 1 to 5 %. After `most` ms in sight it need not rest any more. False as soon as `over` says so: the desktop was touched, or it ended.
 */
export async function resting(ticks: () => Promise<[number, number]>, over: () => boolean, rest = 20000, share = 0.1, most = 600000, every = 5000) {
	const enough = patience(most); let was: [number, number] | null = null, since = 0;
	for (;;) {
		const now = await ticks(), t = performance.now(); if (over()) return false;
		if (!was || !(now[0] - was[0] < share * (now[1] - was[1]))) since = t; // looked at from here on; an answer without numbers is no rest
		else if (t - since >= rest) return true;
		if (enough()) return true; was = now; await new Promise((r) => setTimeout(r, every));
	}
}

/** A machine that came back may be dead behind a good picture. Asks it until it answers; false: it ended, or nothing came for `ms` in the visitor's sight. */
export async function answers(ask: () => Promise<unknown>, ended: () => boolean, ms: number, every = 200) {
	const late = patience(ms); let yes = false, asked = false, heard = () => {}; const word = new Promise<void>((r) => { heard = r; });
	for (; !yes && !ended() && !late(); await Promise.race([word, new Promise((r) => setTimeout(r, every))])) if (!asked) { asked = true; void ask().then(() => { yes = true; heard(); }, () => { asked = false; }); }
	return yes;
}

/** The picture in small, for `alike`: whether two of them show the same to somebody who clicked at (x, y), parts of the picture. The clock may differ, and a cell or two at the place itself. */
export function glance(canvas: HTMLCanvasElement) { const c = document.createElement("canvas"), W = 96, H = 54; c.width = W; c.height = H; const k = c.getContext("2d", { willReadFrequently: true })!; k.imageSmoothingQuality = "high"; k.drawImage(canvas, 0, 0, W, H); return k.getImageData(0, 0, W, H).data; }
export function alike(a: ArrayLike<number>, b: ArrayLike<number>, [x, y]: number[], W = 96, H = 54) {
	let all = 0, near = 0; for (let i = 0; i < W * H; i++) if ([0, 1, 2].reduce((n, k) => n + Math.abs(a[4 * i + k] - b[4 * i + k]), 0) > 48) { all++; if (Math.hypot((i % W) + 0.5 - x * W, Math.floor(i / W) + 0.5 - y * H) < 6) near++; }
	return all <= 0.03 * W * H && near <= 6;
}

/** A click that waits for the machine shows a ring where it was made, at (x, y) of the window. The function that comes back ends it; `again`: with the words that ask for another click. */
export function ring(x: number, y: number, wanted: readonly string[] = navigator.languages) {
	const put = (tag: string, style: object, text = "") => { const e = document.createElement(tag); Object.assign(e.style, { position: "fixed", pointerEvents: "none", zIndex: "9", ...style }); e.textContent = text; document.body.append(e); return e; };
	const r = put("div", { left: `${x - 18}px`, top: `${y - 18}px`, width: "36px", height: "36px", boxSizing: "border-box", border: "3px solid #fff", borderRadius: "50%", boxShadow: "0 0 0 1px #0009, inset 0 0 0 1px #0009" });
	const calm = matchMedia("(prefers-reduced-motion: reduce)").matches, moving = calm ? null : r.animate([{ transform: "scale(.45)" }, { transform: "scale(1)" }], { duration: 600, iterations: Infinity, direction: "alternate", easing: "ease-in-out" });
	return (again = false) => {
		moving?.cancel(); const gone = (e: HTMLElement) => { const end = () => e.remove(); if (calm) end(); else void e.animate([{ opacity: 1 }, { opacity: 0 }], 250).finished.then(end, end); }; if (!again) return gone(r);
		const lang = language(wanted), w = put("div", { left: `${Math.min(innerWidth - 130, Math.max(130, x))}px`, top: `${y > innerHeight - 80 ? y - 58 : y + 26}px`, transform: "translateX(-50%)", padding: "4px 12px", borderRadius: "6px", background: "#000d", color: "#fff", font: "14px/1.5 system-ui, sans-serif", whiteSpace: "nowrap" }, TEXT[lang].click); w.lang = lang; w.setAttribute("role", "alert");
		setTimeout(() => { gone(r); gone(w); }, 3000);
	};
}
