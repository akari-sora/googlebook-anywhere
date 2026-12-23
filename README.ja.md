# ![Googlebook Anywhere](showcase/hero.svg)

Google 公式の **Googlebook OS**（Android 17 のデスクトップ版）を、本来は対応していない機器で動かします。詳しくは[ウェブサイト](https://akari-sora.github.io/googlebook-anywhere/ja/)へ。

[English](README.md) · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · **日本語**

[![ブラウザーで開く](showcase/button-browser.ja.svg)](https://akari-sora.github.io/gbos-web/) [![PC にインストール](showcase/button-pc.ja.svg)](docs/PC.en.md#quick-start)

## 三つの始め方

<table align="left"><tr><th width="262">ウェブページを開く</th></tr><tr><td width="262" height="520" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-web-still.webp">![Mac。Chrome のタブに Googlebook OS のデスクトップと「設定」のウィンドウ](showcase/card-web.webp)</picture>

**新規追加**。Apple M6 の Mac で確認

**必要なもの**：パソコンの Chrome、空きメモリー約 4.4 GB、空きディスク（ダウンロード 7.7 GB、ブラウザー最大 7 GB。Windows では推定 11 GB）

**まだ使えないもの**：インターネット、音、文字入力

**お使いの機器**：ブラウザーの外は何も変わりません

</td></tr><tr><td>

[開き方](web/README.ja.md#クイックスタート)

</td></tr></table>

<table align="left"><tr><th width="262">アプリを入れる</th></tr><tr><td width="262" height="520" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-app-still.webp">![Galaxy Tab S9 の絵に、実機の Googlebook デスクトップの画面。Chrome が iana.org を表示](showcase/card-app.webp)</picture>

**開発中**。まだダウンロードできません。Galaxy Tab S9（1 台）で確認

**必要なもの**：Android タブレット

**お使いの機器**：アプリが一つ増えます。root は不要です

</td></tr><tr><td>

[現在の状況](tablet/README.ja.md)

</td></tr></table>

<table align="left"><tr><th width="262">PC にインストール</th></tr><tr><td width="262" height="520" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-pc-still.webp">![Acer Chromebook Spin 714。USB メモリーから起動し、設定画面を表示（中国語）](showcase/card-pc.webp)</picture>

**公開済み v0.3.6**。Acer Chromebook Spin 714（試作機 1 台）で確認

**必要なもの**：x86-64 の PC と USB メモリー

**お使いの機器**：USB メモリーと、インストール先の内蔵ディスクの中身は消えます。Spin 714 はファームウェアの入れ替えも必要です

</td></tr><tr><td>

[入れ方（英語）](docs/PC.en.md#quick-start)

</td></tr></table>

<br clear="all">

デバイス、ブラウザーのウィンドウ、タブレット自体のホーム画面は絵です。その中の Googlebook OS の画面は本物で、録画とスクリーンショットです（PC の画面は中国語）。待ち時間は省いています。

Mac 用のアプリも開発中で、こちらもまだダウンロードできません。

[![動画、60 秒、音声なし：ブラウザーのタブ、PC、Android タブレットで開く Googlebook OS](showcase/film-poster.ja.webp)](showcase/film.ja.mp4)

[動画、60 秒、音声なし](showcase/film.ja.mp4)。2 回目以降、ブラウザーは約 0.3 秒でデスクトップを表示します。PC を再起動したあとは、もう少しかかります。初回の起動は、ほかの作業をしていない M6 Mac で約 70 秒です。遅い PC や作業中の PC では、もっとかかります。

> Google の公式プロジェクトではありません。このリポジトリに、Google のリカバリーイメージのファイルは含まれていません。システムは Google のサーバーから直接自分の PC に届きます。
>
> **イメージについての Google の規約**。Google の[ダウンロードページ](https://developers.google.com/googlebook)には次のように書かれています。“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（このプロジェクトによる訳：リカバリーイメージファイルは、個人の、または組織が管理する Googlebook デバイスで使用する目的に限って提供されます。デバイスに付属するライセンス条項で明示的に許可されている場合を除き、逆アセンブル、逆コンパイル、リバースエンジニアリング、改変、再配布を行うことはできません。）同じページには、ソフトウェアのダウンロードと使用には [Google 利用規約](https://policies.google.com/terms)と [Google プライバシー ポリシー](https://policies.google.com/privacy)が適用されるとも書かれています。このプロジェクトは Google のリカバリーイメージのファイルを含まず、Google の許可も得ていません。規約を読み、イメージをこのように使ってよいかどうかをご自身で判断してください。

## 使い始める

**ブラウザー**：Chrome で[ページを開き](https://akari-sora.github.io/gbos-web/)、Google のファイルを選びます。これまで Apple M6 の Mac でしか試していません。自分でビルドする場合は [web/BUILD.ja.md](web/BUILD.ja.md) をご覧ください。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git && cd googlebook-anywhere
install/install.sh --work ~/gbos-work     # PC：USB メモリー用のイメージを作成
```

どちらにも Google のファイル（7.7 GB）が必要です。先に必要なもの：[ブラウザー](web/README.ja.md#クイックスタート)、[PC](docs/PC.en.md#quick-start)。

PC：[マニュアル（英語）](docs/PC.en.md) · [ダウンロード](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases) · [リリースノート](docs/RELEASE-NOTES.md) · [以前のバージョン](docs/RELEASE-HISTORY.md)

## 速さ

| | 本プロジェクト | 比較対象 |
|---|---|---|
| ブラウザー：保存したデスクトップが戻るまで（M6 Mac） | **0.31 秒** | 1.06 秒、[wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) のスマートフォン用システム |
| ブラウザー：初回の起動（ほかの作業をしていない M6 Mac） | **約 70 秒** | ここでは wasmdroid のほうが明らかに速い |
| タブレット：Googlebook OS の起動後、最初の Chrome の起動（Galaxy Tab S9、3 組） | **8.6〜9.25 秒** | 高速化の設定をオフにすると 32.0〜41.5 秒 |
| Mac：電源オフからログイン画面まで（M6 Mac、仮想マシン 6 GB、1280x800） | **2.38 秒** | 変更を加えない場合は 17.76 秒 |

数字は中央値です。測定条件、範囲、すべての結果：[docs/BENCHMARKS.ja.md](docs/BENCHMARKS.ja.md)。

## 仕組み

![図：PC、ブラウザー、タブレットのそれぞれで、Google のもの、このプロジェクトのもの、ほかのオープンソースのもの、手元の機器にもともとあるもの](showcase/how-it-works.ja.svg)

- **PC**：スクリプトが Google のイメージを自分の機種で起動できるように作り替え、自分の鍵で署名します。
- **ブラウザー**：Linux と arm64 プロセッサーが WebAssembly として動き、手元の GPU が WebGL で描画します。
- **タブレット**：仮想マシンは使いません。プログラムはタブレットのプロセッサーで直接動きます。

## 安全について

- **PC**：USB メモリーに書き込むと中身は消えます。ファームウェアの書き換えで Chromebook が起動しなくなるおそれがあります。[安全についての説明（英語）](docs/SAFETY.en.md)
- **ブラウザー**：アップロードはされず、変更した内容も残りません。[安全とプライバシー](web/README.ja.md#安全とプライバシー)
- **ブラウザー**：ここでは Android の SELinux は記録するだけで、止めはしません。大切な情報は入力しないでください。
- **タブレット**：root もブートローダーのロック解除も不要です。[詳しい説明](tablet/README.ja.md#仕組み)

<a id="repo-layout"></a>
## 参加するには

ほかの機種での報告がいちばん助けになります。[参加ガイド（英語）](docs/CONTRIBUTING.en.md)と、その中の[はじめての人向けの作業](docs/CONTRIBUTING.en.md#good-first-tasks)をご覧ください。Issue とマージリクエストは [GitLab](https://gitlab.com/aa22396584/googlebook-anywhere) へ。[GitHub](https://github.com/akari-sora/googlebook-anywhere) は読み取り専用のミラーです。変更点：[CHANGELOG.md](CHANGELOG.md)。

## ライセンスと謝辞

GPL-3.0-or-later、Copyright 2026 ImL1s（[全文](LICENSE)）。例外は [`tools/minigbm/`](docs/PC.en.md#license) と [`web/`](web/LICENSES.md) にあります。ブラウザーモジュールは、Pooya Parsa の [unkernel](https://github.com/pithings/unkernel) と Aditya Salunkhe の [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) を土台にしています。

Googlebook、Android、Chrome は Google の製品名です。このプロジェクトは Google とは関係ありません。
