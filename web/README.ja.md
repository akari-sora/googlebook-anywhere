# ブラウザーモジュール：ブラウザーのタブで動く Googlebook OS

[English](README.md) · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · **日本語**

自分でダウンロードしたリカバリーファイルから、Google 公式の Googlebook OS（arm64 版）を Chrome のタブ一つで起動します。[Googlebook Anywhere](../README.ja.md) の一部です。

[![実際の速度：保存したデスクトップを呼び戻し、「設定」と「ファイル」を開く](../showcase/browser-return.webp)](../showcase/browser-return.mp4)

2 回目以降の表示で、実際の速度です。[動画（1080p）](../showcase/browser-return.mp4)

> Google の公式プロジェクトではありません。このリポジトリに Google のファイルは含まれていません。公式イメージは自分で Google からダウンロードし、自分の PC の外には出ません。
>
> **イメージについての Google の規約。** Google の[ダウンロードページ](https://developers.google.com/googlebook)には次のように書かれています。“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（このプロジェクトによる訳：リカバリーイメージファイルは、個人の、または組織が管理する Googlebook デバイスで使用する目的に限って提供されます。デバイスに付属するライセンス条項で明示的に許可されている場合を除き、逆アセンブル、逆コンパイル、リバースエンジニアリング、改変、再配布を行うことはできません。）このプロジェクトは Google のファイルを含まず、Google の許可も得ていません。規約を読み、イメージをこのように使ってよいかどうかをご自身で判断してください。

## クイックスタート

macOS または Linux、Chrome、git、curl、Node.js 24 以降、そして Docker が必要です。ディスクの空きは、作成に 15 GB、ダウンロードに 9 GB、ブラウザー用に 11 GB です。最初の作成には、私たちの環境で 26〜40 分かかりました。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build --download-recovery
```

1. 表示されたアドレスを、同じ PC の Chrome で開きます。
2. ページ上でリカバリーファイルを選びます。読み込みは一度だけです。
3. 画面の下に**準備ができました**と表示されるまで待ちます。Apple M6 で約 75 秒です。終わるまでクリックは反映されません。
4. [一度だけ](#2-回目以降)、このままあと約 2 分間操作しないでおきます。次回からアプリが速く開きます。

ターミナルで Ctrl-C を押すとサーバーが終了します。リカバリーファイルをすでに持っている場合は、ダウンロードの代わりにそれを使います：

```sh
web/run.sh --build --recovery <recovery.zip>
```

[![初回の表示を 10 倍速で再生：ページがリカバリーファイルを読み、Android が起動し、デスクトップが表示される](../showcase/browser-first.webp)](../showcase/browser-first.mp4)

初回の表示を 10 倍速で再生しています。[動画](../showcase/browser-first.mp4)

## 動くもの、まだ動かないもの

| | 状態 |
|---|---|
| デスクトップ、ウィンドウ、タスクバー | 動きます |
| マウス | 動きます |
| タッチ | 実装済みですが、未確認です |
| 「設定」と「ファイル」 | 2 回目の保存のあとは 3.7 秒と 3.6 秒で開きます。その前は 11〜25 秒かかります |
| インターネット、音、キーボード | まだありません |
| 初期設定 | `run.sh` が表示するアドレスでは省略されます |
| タブを閉じたあとのファイルと設定 | 残りません |

- **確認済み**：Apple M6 の Mac の Chrome 159 でページを開くこと、Linux（arm64）の PC での作成、リカバリーの build 16560795。
- **未確認**：Linux、Windows、ほかのブラウザー、ほかのプロセッサーでページを開くことと、macOS や x86-64 での作成。

## 速さ

2 回目以降は、保存したデスクトップが **0.31 秒**で画面に戻り、**0.54 秒**でコマンドに応答します。2 回目に保存したデスクトップから始めて、Apple M6 で測りました。スマートフォン用システムを動かす [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) は、私たちの測定で 1.06 秒と 1.45 秒でした。初回は wasmdroid より明らかに遅いです。すべての条件と結果：[docs/BENCHMARKS.ja.md](../docs/BENCHMARKS.ja.md#ブラウザー)。

## 2 回目以降

初回の起動は一度だけです。デスクトップが起動すると、操作を始める前に、ページがそれをブラウザーに保存します。次回からは毎回そこから始まります。

![2 回目以降のページ：保存済みのデスクトップの下に、変更した内容が残らないことを示す行と、削除用のボタンが二つ表示されている](../showcase/browser-saved.ja.webp)

**2 回目の保存。** 初回の起動のあとも、Android にはまだ作業が残っています。それが終わるとページがもう一度保存し、以後はアプリが速く開きます。画面の下の行に、待つようにという案内が出ます。Apple M6 で約 2 分です。その間はタブを前面に出したまま、デスクトップをクリックしないでください。クリックすると待つのをやめ、次回にもう一度試します。

- **デスクトップで変更した内容は残りません。** 次回も、同じ保存済みのデスクトップから始まります。
- 保存したデスクトップは暗号化されません。この PC のこのブラウザーの中だけに残ります。
- 残したくない場合は、ファイル選択欄の横のチェックを外します。その場合は毎回、起動に約 1 分かかります。
- 画面の下のボタンで、保存したデスクトップだけを、またはイメージも一緒に削除できます。
- Chrome またはこのページが更新されたあとは、初回の起動をもう一度行います。
- 保存したデスクトップが 2 回続けて起動しなかったときや、ディスクが遅くて保存できなかったときは、ページがそれを知らせ、保存をやめます。**もう一度試す**を押すと、また保存するようになります。

## オプション

| オプション | 内容 |
|---|---|
| `--build` | カーネル、描画部品、起動イメージを Docker コンテナー内でソースから作成します。2 回目は作成済みのものを使います。 |
| `--recovery FILE` | テストに使ったものと同じファイルかどうかを確認します。 |
| `--download-recovery` | そのファイルを先に Google からダウンロードします（7.7 GB）。中断したら、もう一度実行すると続きから始まります。 |
| `--port N` | 8498 以外のポートを使います。 |
| `--check` | すべてを用意して確認しますが、サーバーは起動しません。 |

キャッシュは `~/.cache/googlebook-web` にあります。場所は `GBOS_WEB_CACHE` で変えられます。

## ディスクの空きとメモリー

- **作成**：約 15 GB。このプロジェクト独自の三つの部品はまだどのリリースにも含まれていないため、Docker を使ってソースから作成します。
- **ダウンロード**：約 9 GB。そのうち 7.7 GB は Google のリカバリーファイルです。`--recovery` で指定したファイルは確認するだけで、コピーはしません。
- **ブラウザー**：11 GB。イメージに最大 8 GB、起動したデスクトップに最大 3 GB です。ページがイメージから残すのは、必要な 3.4 GB だけです。2 回目の保存に必要な空きがなければ、最初に保存したものがそのまま残ります。
- **メモリー**：約 4.4 GB の空きが必要です。

## 仕組み

1. `run.sh` がオープンソースの部分をダウンロードまたは作成し、[`inputs.tsv`](inputs.tsv) の SHA-256 と一つずつ照合してから、127.0.0.1 でページを公開します。
2. ページが Google のファイルから三つのパーティション（system、system_ext、product）を取り出し、ブラウザーの専用領域に置きます。内容は変更せず、読み取るだけです。四つ目の system_b からは、アプリのコンパイル済みコードだけを残し、大きな AI モデルのファイルは残しません。
3. [unkernel](https://github.com/pithings/unkernel) が Linux と arm64 プロセッサーを WebAssembly として動かします。このプロジェクトの小さな起動イメージが、公式パーティションにある Android 自身の最初のプログラムを起動します。初回には、イメージ付属のツールで SELinux ポリシーもコンパイルし、結果をブラウザーに残します。
4. ハードウェアに関わる部分には、wasmdroid のリリースに含まれる、仮想マシン用の LineageOS イメージを使います。
5. Android の画面は、virglrenderer と WebGL 2 を通して手元の GPU で描画します。
6. 初回の起動が終わると、動作中のシステムのメモリーと描画データを、ページがブラウザーの領域に書き込み、Android の作業がなくなったところでもう一度保存します。次回は起動し直さず、それを読み込みます。

## 安全とプライバシー

- サーバーは 127.0.0.1 だけで待ち受け、ほかのアドレスには応答しません。アップロードはされません。
- Google のパーティションと保存したデスクトップは、このブラウザーの専用領域に残ります。保存したデスクトップは暗号化されません。画面の下のボタンで削除できます。
- このモジュールでは、Android の SELinux は記録するだけで、止めはしません。大切な情報は入力しないでください。

## ファイルとテスト

| パス | 内容 |
|---|---|
| `run.sh`、`build.sh`、`inputs.tsv` | 起動、ソースからの作成、すべての入力とその SHA-256 |
| `page/` | ページとローカルサーバー |
| `kernel/` | unkernel と Linux へのパッチ、作成スクリプト |
| `guest/` | 起動イメージ：最初のプログラムと起動用のファイル |
| `source/` | 作成したファイルのソースコードの一覧と、一つのアーカイブにまとめるスクリプト |
| `bench/` | 測定に使ったプログラム、すべての結果、保存機能のテスト |
| `tools/` | vendor パーティションを正しい順序に並べ替える道具 |

テストにはネットワークも Docker もブラウザーも要りません。最後のテストは、コピーからチェックを一つずつ外し、どのテストも気づかなければ失敗します：

```sh
bash tests/web/run-sh-test.sh
bash tests/web/source-test.sh      # Linux only
node --no-warnings tests/web/page-test.mjs
node --no-warnings web/bench/snap-limit-test.mjs
node --no-warnings web/bench/snap-sum-test.mjs
python3 -I tests/web/mutate.py
```

## ライセンスと謝辞

このディレクトリには複数のライセンスがあり、対応表は [LICENSES.md](LICENSES.md) にあります。自分たちで書いたコードは、リポジトリ全体と同じ GPL-3.0-or-later です。ページ、`run.sh`、`build.sh`、測定用プログラム、起動イメージに入れた自作のプログラムがこれにあたります。カーネルと描画部品の作成を制御する二つのスクリプトは GPL-2.0-or-later です。それぞれの GPL-2.0 の成果物のソースに含まれるためです。unkernel、wasmdroid、Linux、virglrenderer をもとにした部分は、元のプロジェクトのライセンスを引き継ぎます。作成したカーネルは、全体として GPL-2.0-only です。作成したファイルに添える表示は [NOTICES.txt](NOTICES.txt) にあります。`web/build.sh source OUT` は、これらのファイルの完全なソースコードを約 370 MB の一つのアーカイブにまとめ、フォルダー `OUT` に置きます。Docker と、`web/` に未コミットの変更がない git checkout が必要です。

このモジュールは、Pooya Parsa の [unkernel](https://github.com/pithings/unkernel) と Aditya Salunkhe の [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) を土台にしています。二人の仕事がなければ、このモジュールはありませんでした。
