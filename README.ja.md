# ![Googlebook Anywhere](showcase/hero.svg)

Google 公式の **Googlebook OS**（Android 17 のデスクトップ版）を、本来は対応していない環境で動かすプロジェクトです。対象は PC、ブラウザーのタブ、Mac、そして開発中の Android タブレットです。

[English](README.md) · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · **日本語**

![ブラウザーのタブで動く Googlebook OS（実際の速度）：ページを開いて約 0.3 秒で保存済みのデスクトップが表示され、続けて「設定」と「ファイル」を開く](showcase/browser-return.webp)

ブラウザーのタブでの実際の速度です。2 回目以降は、保存済みのデスクトップ（一度、約 2 分間そのまま待ったもの）から始まり、続けて「設定」と「ファイル」を開きます。初めて使うときは、これより明らかに時間がかかります。[動画全編（1080p）](showcase/browser-return.mp4) · 画像が出ない場合は[プロジェクトのページ](https://gitlab.com/aa22396584/googlebook-anywhere)へ。

> Google の公式プロジェクトではありません。このリポジトリに Google のファイルは含まれていません。公式イメージは自分で Google からダウンロードするか、スクリプトが自分の PC 上でダウンロードします。作成も保存もすべて手元で行います。
>
> **イメージについての Google の規約。** Google の[ダウンロードページ](https://developers.google.com/googlebook)には次のように書かれています。“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（このプロジェクトによる訳：リカバリーイメージファイルは、個人の、または組織が管理する Googlebook デバイスで使用する目的に限って提供されます。デバイスに付属するライセンス条項で明示的に許可されている場合を除き、逆アセンブル、逆コンパイル、リバースエンジニアリング、改変、再配布を行うことはできません。）このプロジェクトは Google のファイルを含まず、Google の許可も得ていません。規約を読み、イメージをこのように使ってよいかどうかをご自身で判断してください。

## 四つの動かし方

| PC | ブラウザー | Mac | タブレット |
|---|---|---|---|
| ![Acer Chromebook Spin 714 実機のようこそ画面（中国語表示）](showcase/module-pc.webp) | ![ブラウザーのタブに表示されたデスクトップ。「設定」と「ファイル」のウィンドウが開いている](showcase/module-browser.webp) | ![Mac の仮想マシンで動く Googlebook OS のデスクトップ。アカウントは未登録](showcase/module-mac.webp) | ![Android タブレットの Chrome で開いたウェブページ](showcase/module-tablet.webp) |
| **公開済み、v0.3.6** | **新規追加** | **新規追加** | **開発中** |

- **PC**：USB メモリーまたは内蔵ディスクから、x86-64 の PC で Googlebook OS を起動します。Acer Chromebook Spin 714（KANO）の試作機 1 台で確認済み。[クイックスタート](#pc) · [マニュアル（英語）](docs/PC.en.md)
- **ブラウザー**：自分で選んだイメージファイルから、arm64 版をブラウザーのタブ一つで起動します。Apple シリコンの Mac と Chrome 159 で確認済み。[クイックスタート](#ブラウザー) · [詳しい説明](web/README.ja.md)
- **Mac**：arm64 版を仮想マシンで動かし、専用のウィンドウに表示します。自分の Mac でソースから作成します。Mac mini M6 1 台（macOS 27.0）で確認済み。[クイックスタート](#mac) · [詳しい説明](mac/README.ja.md)
- **タブレット**：arm64 版をアプリとして、タブレット本来の Android と並べて動かします。root もブートローダーのロック解除も不要です。ダウンロードはまだありません。Galaxy Tab S9 1 台で確認済み。[現在の状況](tablet/README.ja.md)

## クイックスタート

### PC

Linux の x86-64 PC（または WSL2 を入れた Windows、Docker を入れた macOS）、80 GB の空きディスク、USB メモリーが必要です。ダウンロードは 7.7 GB、作成には 10〜30 分かかります。 `install/install.sh --check-host` を実行すると、作成に必要なものがこの PC にそろっているかを確認し、足りないパッケージを表示します。ダウンロードは行いません。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
install/install.sh --work ~/gbos-work
sudo install/write-usb.sh ~/gbos-work/build/image/googlebook-kano.img /dev/disk/by-id/usb-<USBメモリー>
```

最後の行を実行すると、USB メモリーの中身は消えます。Spin 714 では先に [UEFI ファームウェア](docs/FIRMWARE.en.md)への書き換えが必要で、この作業で本体が起動しなくなるおそれがあります。ほかの PC では、先に[ほかの x86-64 PC](docs/PC.en.md#other-x86-64-computers-experimental-v02) を読んでください。そのプロファイルはまだ実験段階です。

| 実機（KANO）、ようこそ画面 | 実機（KANO）、初期設定 | QEMU、`generic-x86` プロファイル |
|---|---|---|
| ![KANO 実機のようこそ画面（中国語表示）](docs/images/kano-welcome.png) | ![KANO 実機の初期設定（中国語表示）](docs/images/kano-setup.png) | ![QEMU 上の generic-x86 イメージのようこそ画面](docs/images/generic-x86-qemu.png) |

- ダウンロードとリリースノート：[GitLab Releases](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases)（現在のバージョン：[リリースノート](docs/RELEASE-NOTES.md)、以前のバージョン：[履歴](docs/RELEASE-HISTORY.md)）
- マニュアル全文は [docs/PC.en.md](docs/PC.en.md)（英語）にあります：[概要](docs/PC.en.md#at-a-glance) · [スクリーンショット](docs/PC.en.md#screenshots) · [実機での状況](docs/PC.en.md#status-kano-hardware) · [インストール](docs/PC.en.md#installation) · [ほかの x86-64 PC](docs/PC.en.md#other-x86-64-computers-experimental-v02) · [動作報告](docs/PC.en.md#report-your-machine) · [すべての文書](docs/PC.en.md#documentation) · [開発者向け](docs/PC.en.md#developers)

### ブラウザー

macOS または Linux、Chrome、git、curl、Node.js 24 以降、そして Docker が必要です。このプロジェクト独自の三つの部品はまだリリースに含まれていないため、Docker を使ってソースから作成します。最初の作成には、私たちの環境で 26〜40 分かかりました。作成に約 15 GB、ダウンロードに約 9 GB のディスクが必要で、そのうち 7.7 GB は Google のファイルです。ブラウザー用にも 11 GB の空きを残してください。

これまでに確認したのは、Linux（arm64）の PC での作成と、Apple シリコンの Mac の Chrome 159 でページを開くことです。macOS や x86-64 での作成と、Linux、Windows、ほかのブラウザーでページを開くことは未確認です。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build --download-recovery
```

表示されたアドレスを同じ PC の Chrome で開き、ページ上でリカバリーファイルを選びます。デスクトップの準備ができたら、一度だけ、そのままあと約 2 分間操作しないでおくと、次回からアプリが速く開きます。次回のためにブラウザーに残るもの、すべてのオプション、現在の制限は [web/README.ja.md](web/README.ja.md) にあります。

### Mac

Apple シリコンの Mac、macOS 14 以降、Apple の Command Line Tools（`xcode-select --install`）、約 35 GB のディスクの空きが必要です。ダウンロードは約 10.7 GB で、そのうち 7.9 GB は Google のファイルです。作成には M5 Ultra で 8～10 分かかりました。完成したアプリの配布はなく、すべて自分の Mac で作成します。

これまでに確認したのは、M5 Ultra での作成と、Mac mini M6（macOS 27.0）での仮想マシンの動作です。macOS 14 以降向けに作成していますが、ほかの版ではまだ動かしていません。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
mac/setup.sh --check
mac/setup.sh --download-recovery
```

終わると、アプリを開くコマンドが表示されます。電源オフの状態からアプリを開くと、2.78 秒でログイン画面が出ます。ウィンドウを閉じると仮想マシンは一時停止し、アプリをもう一度開いてから 0.20 秒でロック画面が出ます。仮想マシンにはセキュリティチップがないため、鍵はソフトウェアで保管します。オプション、制限、すべての数字：[mac/README.ja.md](mac/README.ja.md)。Skylar Taylor-Barrick さんの [gbos-vm](https://github.com/skylartaylor/gbos-vm) をもとにしています。

### タブレット

開発中で、ダウンロードできるものはまだありません。アプリが公式 arm64 イメージ内のプログラムを普通のプロセスとして起動し、その画面を自分のウィンドウに表示します。タブレット本来の Android はその下で動き続けます。音はまだ出ません。

![タブレットの Chrome でページを開く様子。変更前と変更後を並べて 4 倍速で再生：41.5 秒と 8.6 秒](showcase/tablet-chrome.webp)

起動後に初めて Chrome を開くときの速さは、**以前の 3.5〜4.8 倍**になりました。2026 年 12 月 20 日は 41.5 秒から 8.6 秒に、別のビルドで測った 12 月 22 日は 32.0 秒から 9.25 秒に縮まりました。どちらも同じ Galaxy Tab S9 1 台で各 3 回測った中央値です。12 月 22 日の変更後は、1 回ごとに 5.8〜13.5 秒の幅がありました。12 月 23 日には、さらに新しいビルドで 2 組を測りました。6 通りの設定で 72 回起動し、中央値は 8.6〜11.6 秒、2 回はページが表示されませんでした。この日は変更前のビルドを測り直していないため、何倍とは言えません。動画は 12 月 20 日のものです。[動画全編](showcase/tablet-chrome.mp4)

この倍率には前提が二つあります。Android のバックグラウンドプロセス数の制限が働いていなかったことと、そのタブレットの Chrome がコンパイル済みだったことです。制限ありでの 12 回の起動は、制限なしとほぼ同じ速さで（中央値 11.6 秒と 11.1 秒）、この制限で終了したプロセスはありませんでした。ほかに 1 回、すべてを開いたまま 21 分間バックグラウンドに置くテストもしました。このときも、この制限で終了したプロセスはなく、デスクトップは 0.7 秒で画面に戻り、ページ、タッチ、キー、ファイルも動きました。ただし Android はメモリー不足のため、中のプログラムをいくつか終了させていました。シェルを開いたままの「ターミナル」もその一つです。バックグラウンドにある間は Android がアプリを一時停止するため、中のプログラムは進みません。すべての結果と現在の制限：[tablet/README.ja.md](tablet/README.ja.md)。

## 測定結果

| 測定項目 | 本プロジェクト | 比較対象 | 回数 |
|---|---|---|---|
| ブラウザー、2 回目以降：最初の画面が出るまで | **0.31 秒** | 1.06 秒、[wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) | 交互に 10 回ずつ |
| ブラウザー、2 回目以降：呼び戻したシステムがコマンドに応答するまで | **0.54 秒** | 1.45 秒、wasmdroid | 同じ 10 回 |
| タブレット、最初に Chrome を開くとき：ページが出るまで | **8.6〜11.6 秒**、4 組の中央値 | 32.0 秒と 41.5 秒、変更前、最初の 2 組 | 最初の 2 組は各 3 回、あとの 2 組は設定ごとに 11 回か 12 回 |
| Mac、仮想マシンを電源オフから起動：ログイン画面が出るまで | **2.38 秒** | 17.76 秒、変更をすべて無効にした場合 | 4 回と 5 回 |

ブラウザーの 2 行の測定条件：Apple シリコン（M6）の Mac 1 台、ヘッドレスの Chromium 159。どちらのファイルも同じ PC から読み、すでにファイルキャッシュに載っています。システムと画面の大きさは異なります。画面は 50 ミリ秒ごとに調べました。こちらのデスクトップは、約 2 分間操作せずに待ったあと、ページが 2 回目に保存したものです。最初に保存したものから始めると、コマンドへの応答には約 2 倍の時間がかかります。数字は中央値で、`web/` のコミット `6de22d8` で測りました。[すべての結果](web/bench/results/2026-12-23-return-visit.json)

タブレットの行の測定条件：Galaxy Tab S9 1 台、Chrome はコンパイル済み、Android のバックグラウンドプロセス数の制限が働いていたのは、12 月 23 日の 6 通りの設定のうち二つだけ（中央値 11.6 秒と 10.4 秒）。[すべての結果](tablet/README.ja.md)

Mac の行の測定条件：M6 チップの Mac 1 台。仮想マシンは電源オフから起動し、保存した状態は使っていません。仮想マシンのディスクは設定済みです（セットアップウィザード完了、PIN 設定済み）。ファイルはすでに Mac のキャッシュに載っています。二つの版を交互に動かしました。数字は中央値です。変更後の 5 回目は Mac のメモリーが不足したため除きました。含めた場合の中央値は 2.39 秒です。これらの数字は、テスト用のツールがアプリを起動して測りました。ダブルクリックと同じように macOS が開いた場合は、ログイン画面まで 2.78 秒、もう一度開いたときのロック画面まで 0.20 秒でした（どちらも 6 回の中央値）。すべての結果：[コールドスタート](showcase/results/2026-12-23-mac-start.json)、[アプリ](showcase/results/2026-12-23-mac-app.json)

![2 回目以降の表示を並べて比較：このプロジェクトは 0.31 秒でデスクトップを、wasmdroid は 1.06 秒でスマートフォン画面を表示](showcase/browser-race.webp)

実際の速度です。同じ PC で別々に実行したうち、それぞれ中央値にいちばん近い回を並べています：0.31 秒と 1.06 秒。[動画全編](showcase/browser-race.mp4)

- **二つのブラウザー用プロジェクトは、動かしているシステムが違います。** こちらは公式のデスクトップ版イメージで、1920x1080、仮想プロセッサー 8 個です。wasmdroid はスマートフォン画面の LineageOS で、仮想プロセッサーは 4 個です。この数字が比べているのは、保存したシステムが戻るまでの速さだけです。
- **最初の画面が、そのまま完全なデスクトップです。** タスクバーもアイコンもカレンダーのカードも表示されていて、時計だけが保存したときの時刻のままです。wasmdroid の 3.4 倍の速さです（中央値は 314.5 ミリ秒と 1064.5 ミリ秒）。
- **どちらもシステムを一から起動する場合、初回は wasmdroid より明らかに遅いです。** さらにその前に、Google のファイルを一度読み込む必要があります。wasmdroid の通常の初回は、保存済みのスマートフォン環境をサーバーから読み込みます。こちらでは提供できません。Google のコードが含まれてしまうためです。正式な測定値は後日載せます。アイコンがそろい、クリックに反応するまでを測ります。
- PC の実機で何が動くか、それぞれどう確認したかは、[PC マニュアルの状況表](docs/PC.en.md#status-kano-hardware)にあります。

## 仕組み

![図：PC、ブラウザー、タブレットのそれぞれで、Google のもの、このプロジェクトのもの、ほかのオープンソースのもの、手元の機器にもともとあるもの](showcase/how-it-works.ja.svg)

- **PC**：スクリプトが公式イメージを UEFI から起動できるイメージに作り替え、機種に合わせた vendor パーティションを入れ、自分の鍵で署名します。
- **ブラウザー**：Linux と arm64 プロセッサーが WebAssembly として動きます。公式のパーティションは変更せず、読み取るだけです。描画は WebGL を通して手元の GPU で行います。
- **Mac**：QEMU が仮想マシンで公式のパーティションを動かします。ハードウェア用の部分だけを作り直しています。描画は Mesa と virglrenderer を通して Metal で行います。
- **タブレット**：仮想マシンは使いません。イメージ内のプログラムが、タブレットのプロセッサーとカーネルの上で直接動きます。

## 安全について

- **PC**：USB メモリーに書き込むと中身は消えます。内蔵ディスクへのインストールには[専用の手順](docs/INSTALL-INTERNAL.en.md)があります。Chromebook のファームウェアを書き換えると、起動しなくなるおそれがあります。既知のファームウェア更新プログラムはイメージから取り除いてあります。[何を止めているか、何が未解決か](docs/SAFETY.en.md)。
- **ブラウザー**：サーバーは自分の PC（127.0.0.1）にだけ応答します。Google のファイルと保存したデスクトップはブラウザーの専用領域に置かれ、アップロードはされません。ここでは Android の SELinux は記録するだけで、止めはしません。大切な情報は入力しないでください。デスクトップで変更した内容は残りません。
- **Mac**：仮想ディスクは普通のファイルで、鍵はソフトウェアが保管します。Mac をなくしたときに守るのは FileVault です。ウィンドウを閉じて一時停止した仮想マシンは、最長 30 分間、鍵を含むメモリーを保持します。[詳しい説明](mac/README.ja.md#安全とプライバシー)
- **タブレット**：root もブートローダーのロック解除も不要です。

## よくある質問

**最初に試すならどれ？** ブラウザーです。ディスクにもファームウェアにも触れません。PC モジュールは、実機で Googlebook OS を本格的に使いたい人のためのものです。

**自分の PC で動きますか？** 確認済みの機種は一つだけです。[ほかの x86-64 PC](docs/PC.en.md#other-x86-64-computers-experimental-v02) は実験段階です。どの世代のプロセッサーから使えるかは[互換性のページ](docs/COMPATIBILITY.en.md)にあります。ほかの機種での報告がいちばん助けになります。

**OS はどこから来るのですか？** Google のダウンロードサーバーから、直接自分の PC に届きます。このリポジトリにあるのはスクリプト、パッチ、文書だけで、Google のファイルはありません。

**ブラウザー版でインターネット、音、キーボードは使えますか？** まだ使えません。マウスは使えます。タブレット版も、音はまだ出ません。

**タブレット用アプリはいつ手に入りますか？** 日程は決まっていません。

## どのディレクトリがどのモジュールか

<a id="repo-layout"></a>

| モジュール | ディレクトリ |
|---|---|
| PC | `install/`、`base/`、`builder/`、`profiles/`、`tools/`、`tests/`（[それぞれの内容](docs/PC.en.md#repo-layout)） |
| ブラウザー | [`web/`](web/README.ja.md)、`tests/web/` |
| Mac | [`mac/`](mac/README.ja.md)、`tests/mac/` |
| タブレット | [`tablet/`](tablet/README.ja.md)：いまは説明ページだけで、コードはまだこのリポジトリにありません |
| 共通 | `docs/`、`showcase/`（画像と動画、それを作るスクリプト） |

## 参加するには

ほかの機種での報告、不具合の報告、マージリクエストは [GitLab](https://gitlab.com/aa22396584/googlebook-anywhere) へお願いします。[GitHub のコピー](https://github.com/akari-sora/googlebook-anywhere)は読み取り専用のミラーです。まず[参加ガイド（英語）](docs/CONTRIBUTING.en.md)をご覧ください。

## ライセンス

GPL-3.0-or-later、Copyright 2026 ImL1s（[全文](LICENSE)）。例外は `tools/minigbm/` の一部のファイル（[一覧](docs/PC.en.md#license)）と `web/`、`mac/` です。`web/` と `mac/` のうち、ほかのプロジェクトをもとにしたファイルは、そのライセンスを引き継ぎます（一覧：[web](web/LICENSES.md)、[mac](mac/LICENSES.md)）。ブラウザーモジュールは、Pooya Parsa の [unkernel](https://github.com/pithings/unkernel) と Aditya Salunkhe の [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) を土台にしています。画像の文字は SIL Open Font License のフォントで描いています。

Googlebook、Android、Chrome は Google の製品名です。このプロジェクトは Google とは関係ありません。
