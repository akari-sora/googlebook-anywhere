# ブラウザーモジュールを自分でビルドして動かす

[English](BUILD.md) · [繁體中文](BUILD.zh-TW.md) · [简体中文](BUILD.zh-CN.md) · **日本語**

[ブラウザーモジュール](README.ja.md)のうち、このプロジェクト独自の部品をソースからビルドし、残りはダウンロードして、自分の PC でページを配信します。試すだけなら、[モジュールのページ](README.ja.md)のボタンから開けます。ビルドは要りません。

## ビルドと起動

macOS または Linux、Chrome、git、curl、Node.js 24 以降、そして Docker が必要です。ディスクの空きは、ビルドに 15 GB、ダウンロードに 1 GB、ブラウザー用に最大 6 GB です。最初のビルドには、私たちの環境で 26〜40 分かかりました。

ビルドのあと、ページが Google のリカバリーイメージから必要な部分を取得します。先に [Google の規約](README.ja.md#google-terms)をお読みください。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build
```

1. 表示されたアドレスを、同じ PC の Chrome で開きます。このアドレスでは初期設定が省略されます。
2. ページのボタンを押します。自分の PC で動いているサーバーを通して、全体の 7.7 GB ではなく、必要な 2.95 GB だけを Google から取得します。サーバーには何も残りません。中断したときは、もう一度押すと続きから始まります。
3. 初回の起動が終わるまで待ちます（[クイックスタート](README.ja.md#クイックスタート)と同じです）。
4. ターミナルで Ctrl-C を押すとサーバーが終了します。

リカバリーイメージをすでに持っている場合や、全体をダウンロードしたい場合は、次のどちらかを使います。このときページはボタンを表示せず、ファイルの選択を求めます：

```sh
web/run.sh --build --recovery <recovery.zip>
web/run.sh --build --download-recovery
```

- **確認済み**：Linux（arm64）の PC でのビルド。
- **未確認**：macOS や x86-64 でのビルド。

## オプション

| オプション | 内容 |
|---|---|
| `--build` | カーネル、描画部品、起動イメージを Docker コンテナー内でソースからビルドします。2 回目はビルド済みのものを使います。 |
| `--recovery FILE` | すでに持っているリカバリーイメージを使います。テストに使ったものと同じかどうかを確認し、そのあとページ上で選びます。 |
| `--download-recovery` | 先にファイル全体を Google からキャッシュへダウンロードします（7.7 GB）。中断したら、もう一度実行すると続きから始まります。 |
| `--port N` | 8498 以外のポートを使います。 |
| `--check` | すべてを用意して確認しますが、サーバーは起動しません。 |

キャッシュは `~/.cache/googlebook-web` にあります。場所は `GBOS_WEB_CACHE` で変えられます。

## ディスクの空き

- **ビルド**：約 15 GB。このプロジェクト独自の三つの部品はまだどのリリースにも含まれていないため、Docker を使ってソースからビルドします。
- **ダウンロード**：約 1 GB。`--download-recovery` を付けると、さらに 7.7 GB です。ボタンで取得したものは直接ブラウザーに入ります。`--recovery` で指定したファイルは確認するだけで、コピーはしません。

ブラウザー用に必要な空きは、[モジュールのページ](README.ja.md#2-回目以降)にあります。別のビルドのリカバリーイメージは、先に全体を展開するため、最大 8 GB が必要です。

## 仕組み

`run.sh` がオープンソースの部分をダウンロードまたはビルドし、[`inputs.tsv`](inputs.tsv) の SHA-256 と一つずつ照合してから、127.0.0.1 でページを公開します。サーバーはほかのアドレスには応答しません。

そのあとページがすること：[仕組み](README.ja.md#仕組み)。

## ファイルとテスト

| パス | 内容 |
|---|---|
| `run.sh`、`build.sh`、`inputs.tsv` | 起動、ソースからのビルド、すべての入力とその SHA-256 |
| `page/` | ページとローカルサーバー |
| `site/` | 同じページを、専用のサーバーなしでウェブアドレスに置けるファイルにしたもの。`build.sh vendor` のあとに `build.sh site` を実行します |
| `kernel/` | unkernel と Linux へのパッチ、ビルドスクリプト |
| `guest/` | 起動イメージ：最初のプログラムと起動用のファイル |
| `source/` | ビルドしたファイルのソースコードの一覧と、一つのアーカイブにまとめるスクリプト |
| `bench/` | 測定に使ったプログラム、すべての結果、保存機能のテスト |
| `tools/` | vendor パーティションを正しい順序に並べ替え、ウェブアドレス用の小さい版を作り、リカバリーイメージの必要な部分を見つける道具 |

テストにはネットワークも Docker もブラウザーも要りません。最後のテストは、コピーからチェックを一つずつ外し、どのテストも気づかなければ失敗します：

```sh
bash tests/web/run-sh-test.sh
bash tests/web/source-test.sh      # Linux only
node --no-warnings tests/web/page-test.mjs
node --no-warnings tests/web/keyboard-test.mjs
node --no-warnings tests/web/site-test.mjs
node --no-warnings web/bench/snap-limit-test.mjs
node --no-warnings web/bench/snap-pack-test.mjs
python3 -I tests/web/mutate.py
```

## ビルドしたファイルのソースコード

`web/build.sh source OUT` は、これらのファイルの完全なソースコードを約 370 MB の一つのアーカイブにまとめ、フォルダー `OUT` に置きます。Docker と、`web/` に未コミットの変更がない git checkout が必要です。

2026 年 12 月 23 日に公開したページに付いているアーカイブ（SHA-256 `00b1ef2da6eded820acb5a71261ebbc534e5f8820a03668de38074b0d7bd8564`）を確認しました。コンパイラーを入れたあとはネットワークを切り、このアーカイブだけからビルドしたところ、四つのファイル（`gbos-boot.erofs`、`virgl.mjs`、`virgl.wasm`、`android.wasm`）はすべて、公開したものとバイト単位で一致しました。環境は arm64 の Linux の PC と、2026 年 12 月 23 日時点の Debian のコンパイラーのパッケージです。新しい Debian では結果が変わることがあります。x86-64 では試していません。

すべてのファイルのライセンスは [LICENSES.md](LICENSES.md) に、ビルドしたファイルに添える表示は [NOTICES.txt](NOTICES.txt) にあります。
