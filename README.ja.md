# ![Googlebook Anywhere](showcase/hero.svg)

Google 公式の **Googlebook OS**（Android 17 のデスクトップ版）を、本来は対応していない機器で動かします。詳しくは[ウェブサイト](https://akari-sora.github.io/googlebook-anywhere/ja/)へ。

[English](README.md) · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · **日本語**

[![ブラウザーで開く](showcase/button-browser.ja.svg)](https://akari-sora.github.io/gbos-web/) [![PC にインストール](showcase/button-pc.ja.svg)](docs/PC.en.md#quick-start)

## 四つの始め方

<table>
<tr><td width="40%" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-web-still.webp">![Mac。Chrome のタブに Googlebook OS のデスクトップと「設定」のウィンドウ](showcase/card-web.webp)</picture>

</td><td width="60%" valign="top">

**ウェブページを開く**

**新規追加**。Apple M6 の Mac で確認

**必要なもの**：パソコンの Chrome、空きメモリー約 5 GB、空きディスク約 14 GB（ファイルが 7.7 GB、ブラウザー内に一時的に最大 6 GB）

**まだ使えないもの**：インターネット、音

**お使いの機器**：ブラウザーの外は変わりません

[開き方](web/README.ja.md#クイックスタート)

</td></tr>
<tr><td width="40%" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-mac-still.webp">![Mac mini の絵に、アプリのウィンドウで動く Googlebook OS の実際の画面。Chrome が iana.org を表示](showcase/card-mac.webp)</picture>

</td><td width="60%" valign="top">

**Mac で動かす**

**新規追加**。Mac mini M6（macOS 27.0、1 台）で確認

**必要なもの**：Apple シリコンの Mac、macOS 14 以降、空きディスク約 35 GB

**お使いの機器**：フォルダーが一つ増えます。sudo は不要。スクリプト一つでアプリを作ります

[作り方](mac/README.ja.md#クイックスタート)

</td></tr>
<tr><td width="40%" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-app-still.webp">![Galaxy Tab S9 の絵に、実機の Googlebook デスクトップの画面。Chrome が iana.org を表示](showcase/card-app.webp)</picture>

</td><td width="60%" valign="top">

**アプリを入れる**

**テスト版 0.1.0**。このパッケージは、まだエミュレーターでの確認だけです。同じソースの非公開テスト用ビルドは Galaxy Tab S9（1 台）で確認。大切なアカウントでログインしないでください

**必要なもの**：Android タブレット、メモリー 8 GB、空き容量 11 GB

**まだできないこと**：キーボードなしでの文字の入力

**お使いの機器**：アプリが一つ増えます。root は不要です

[インストールの方法](tablet/README.ja.md#インストール)

</td></tr>
<tr><td width="40%" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-pc-still.webp">![Acer Chromebook Spin 714。USB メモリーから起動し、設定画面を表示（中国語）](showcase/card-pc.webp)</picture>

</td><td width="60%" valign="top">

**PC にインストール**

**公開済み v0.3.8**。以前のバージョンを Acer Chromebook Spin 714（試作機 1 台）で確認

**必要なもの**：x86-64 の PC と USB メモリー

**お使いの機器**：USB メモリーと、インストール先の内蔵ディスクの中身は消えます。Spin 714 はファームウェアの入れ替えも必要です

**v0.3.8 で修正**：v0.2.0〜v0.3.7 の `generic-x86`、`rog-ally`、`amd-hx370` のイメージでは、PC 全体が突然フリーズすることがあります。お使いの方は、イメージを作り直してから更新してください。`git pull` だけでは直りません。更新するまでは、こまめに保存し、大切なファイルは別の場所にもコピーしてください。[リリースノート（英語・中国語）](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases/v0.3.8)

[入れ方（英語）](docs/PC.en.md#quick-start)

</td></tr>
</table>

デバイス、ブラウザーのウィンドウ、Mac のデスクトップ、タブレット自体のホーム画面は絵です。その中の Googlebook OS の画面は本物で、録画とスクリーンショットです（PC の画面は中国語）。待ち時間と、Mac で PIN を入力する部分は省いています。

[![動画、60 秒、音声なし：ブラウザーのタブ、Mac、Android タブレット、PC で開く Googlebook OS](showcase/film-poster.ja.webp)](showcase/film.ja.mp4)

[動画、60 秒、音声なし](showcase/film.ja.mp4)。2 回目以降、ファイルが PC のメモリーに残っていれば、ブラウザーは約 0.3 秒でデスクトップを表示します。ディスクから読むときは、約 0.4 秒かかります（Apple M6 で測定）。初回の起動は、ほかの作業をしていない M6 Mac で約 70 秒です。遅い PC や作業中の PC では、もっとかかります。

> Google の公式プロジェクトではありません。このリポジトリに、Google のリカバリーイメージのファイルは含まれていません。システムは Google のサーバーから直接自分の PC に届きます。
>
> **イメージについての Google の規約**。Google の[ダウンロードページ](https://developers.google.com/googlebook)には次のように書かれています。“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（このプロジェクトによる訳：リカバリーイメージファイルは、個人の、または組織が管理する Googlebook デバイスで使用する目的に限って提供されます。デバイスに付属するライセンス条項で明示的に許可されている場合を除き、逆アセンブル、逆コンパイル、リバースエンジニアリング、改変、再配布を行うことはできません。）同じページには、ソフトウェアのダウンロードと使用には [Google 利用規約](https://policies.google.com/terms)と [Google プライバシー ポリシー](https://policies.google.com/privacy)が適用されるとも書かれています。このプロジェクトは Google のリカバリーイメージのファイルを含まず、Google の許可も得ていません。規約を読み、イメージをこのように使ってよいかどうかをご自身で判断してください。

## 使い始める

**ブラウザー**：Chrome で[ページを開き](https://akari-sora.github.io/gbos-web/)、Google のファイルを選びます。これまで Apple M6 の Mac でしか試していません。自分でビルドする場合は [web/BUILD.ja.md](web/BUILD.ja.md) をご覧ください。

**Mac**：次のコマンドでアプリを作ります。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git && cd googlebook-anywhere
mac/setup.sh --download-recovery
```

**PC**：次のコマンドで USB メモリー用のイメージを作ります。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git && cd googlebook-anywhere
install/install.sh --work ~/gbos-work
```

それぞれ別の Google のファイル（7.7〜7.9 GB）が必要です。先に必要なもの：[ブラウザー](web/README.ja.md#クイックスタート)、[Mac](mac/README.ja.md#クイックスタート)、[PC](docs/PC.en.md#quick-start)。

PC：[マニュアル（英語）](docs/PC.en.md) · [ダウンロード](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases) · [リリースノート](docs/RELEASE-NOTES.md) · [以前のバージョン](docs/RELEASE-HISTORY.md)

## 速さ

| | 本プロジェクト | 比較対象 |
|---|---|---|
| ブラウザー：保存したデスクトップが戻るまで（M6 Mac） | **0.31 秒** | 1.06 秒、[wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) のスマートフォン用システム |
| ブラウザー：初回の起動（ほかの作業をしていない M6 Mac） | **約 70 秒** | ここでは wasmdroid のほうが明らかに速い |
| タブレット：Googlebook OS の起動後、最初の Chrome の起動（Galaxy Tab S9） | **8.05 秒**、Chrome のメッセージが消えるまでは **11.5 秒** | 高速化の設定をオフにすると 42.3 秒 |
| Mac：電源オフからログイン画面まで（M6 Mac、仮想マシン 4 GB、1920x1080） | **2.75 秒** | 五つの変更をすべてオフにすると 18.06 秒 |

数字は中央値です。測定条件、範囲、すべての結果：[docs/BENCHMARKS.ja.md](docs/BENCHMARKS.ja.md)。

**タブレット**：以前のテスト用ビルドで測ったもので、テスト版 0.1.0 はこの測定に含まれていません。テスト用のツールは、Googlebook OS が起動の完了を知らせてから約 37 秒後に Chrome を起動します。このとき、システムはまだ自身の起動処理を続けています。高速化の設定オンでは、Googlebook OS のバックグラウンド用パッケージ 24 個が動きません（バージョン 0.1.0 が無効にするのは 17 個）。短くなった時間の一部はその分です。以前の測定では、この設定だけで時間がおよそ半分になりました。この設定がなくても、ほかの設定だけで起動はかなり速くなります。ページが完成した時点で、このアプリの設定が原因で出る Chrome のメッセージが、設定オンの 12 回すべてで、見えている範囲のいちばん下の数行にまだ重なっています。このメッセージは数えていません。消えるまで待つと 11.5 秒、3.6 倍の速さ（切り捨て）です。

Googlebook OS が起動の完了を知らせてから 5 分後に初めて Chrome を起動した場合、高速化の設定をオンにすると、ページが完成するまでの速さはオフのときの 2.6 倍です（オフとオンの起動を一組ずつ比べると 1.7〜2.8 倍）。設定オフで 5.55 秒、オンで 2.08 秒、どちらも同じテスト用ビルドで 6 回ずつ測った中央値です。12 回とも、このときまでにシステム自身がすでにバックグラウンドで Chrome を起動していました。このページのほかの起動時間とは比べられません。

## 仕組み

![図：PC、ブラウザー、Mac、タブレットのそれぞれで、Google のもの、このプロジェクトのもの、ほかのオープンソースのもの、手元の機器にもともとあるもの](showcase/how-it-works.ja.svg)

- **PC**：スクリプトが Google のイメージを自分の機種で起動できるように作り替え、自分の鍵で署名します。
- **ブラウザー**：Linux と arm64 プロセッサーが WebAssembly として動き、手元の GPU が WebGL で描画します。
- **Mac**：仮想マシンが Google のパーティションを動かします。作り直すのはハードウェア用の一つだけです。描画は Mac の GPU が行います。
- **タブレット**：仮想マシンは使いません。プログラムはタブレットのプロセッサーで直接動きます。

## 安全について

- **PC**：USB メモリーに書き込むと中身は消えます。ファームウェアの書き換えで Chromebook が起動しなくなるおそれがあります。[安全についての説明（英語）](docs/SAFETY.en.md)
- **ブラウザー**：アップロードはされず、変更した内容も残りません。[安全とプライバシー](web/README.ja.md#安全とプライバシー)
- **ブラウザー**：ここでも Android の SELinux による保護は有効ですが、確認付きブートは働いていません。大切な情報は入力しないでください。
- **Mac**：仮想ディスクは普通のファイルで、鍵はソフトウェアが保管します。Mac をなくしたときに守るのは FileVault です。[詳しい説明](mac/README.ja.md#安全とプライバシー)
- **タブレット**：root もブートローダーのロック解除も不要です。
- **タブレット**：中のアプリどうしは、分離されていないものとして扱ってください。大切なアカウントでログインしないでください。[詳しい説明](tablet/README.ja.md#鍵とパスワード)

<a id="repo-layout"></a>
## 参加するには

ほかの機種での報告がいちばん助けになります。[参加ガイド（英語）](docs/CONTRIBUTING.en.md)と、その中の[はじめての人向けの作業](docs/CONTRIBUTING.en.md#good-first-tasks)をご覧ください。Issue とマージリクエストは [GitLab](https://gitlab.com/aa22396584/googlebook-anywhere) へ。[GitHub](https://github.com/akari-sora/googlebook-anywhere) は読み取り専用のミラーです。変更点：[CHANGELOG.md](CHANGELOG.md)。

## ライセンスと謝辞

GPL-3.0-or-later、Copyright 2026 ImL1s（[全文](LICENSE)）。例外は [`tools/minigbm/`](docs/PC.en.md#license)、[`web/`](web/LICENSES.md)、[`mac/`](mac/LICENSES.md) にあります。ブラウザーモジュールは、Pooya Parsa の [unkernel](https://github.com/pithings/unkernel) と Aditya Salunkhe の [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) を土台にしています。Mac モジュールの土台は、Skylar Taylor-Barrick の [gbos-vm](https://github.com/skylartaylor/gbos-vm) です。

Googlebook、Android、Chrome は Google の製品名です。このプロジェクトは Google とは関係ありません。
