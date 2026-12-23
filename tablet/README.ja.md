# Android タブレットのアプリとして動く Googlebook OS

[English](README.md) · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · **日本語**

Google 公式の Googlebook OS（arm64 版）をアプリとして、タブレット本来の Android と並べて動かします。[Googlebook Anywhere](../README.ja.md) の一部です。

**開発中です**。ダウンロードできるものはまだなく、時期も決まっていません。コードはまだこのリポジトリにありません。

[![アプリを入れる：Galaxy Tab S9 の絵に、実機の Googlebook デスクトップのスクリーンショット。Chrome が iana.org を表示](../showcase/way-app.ja.webp)](../showcase/way-app.ja.mp4)

この録画から省いたもの：ログイン、待ち時間、そして Chrome が「ファイルから設定を読み込んでいる」と表示する約 9 秒間。設定の一つは、このアプリが入れているものです。

> Google の公式プロジェクトではありません。
>
> **イメージについての Google の規約**。Google の[ダウンロードページ](https://developers.google.com/googlebook)には次のように書かれています。“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（このプロジェクトによる訳：リカバリーイメージファイルは、個人の、または組織が管理する Googlebook デバイスで使用する目的に限って提供されます。デバイスに付属するライセンス条項で明示的に許可されている場合を除き、逆アセンブル、逆コンパイル、リバースエンジニアリング、改変、再配布を行うことはできません。）同じページには、ソフトウェアのダウンロードと使用には [Google 利用規約](https://policies.google.com/terms)と [Google プライバシー ポリシー](https://policies.google.com/privacy)が適用されるとも書かれています。このプロジェクトは Google のリカバリーイメージのファイルを含まず、Google の許可も得ていません。規約を読み、イメージをこのように使ってよいかどうかをご自身で判断してください。

## できること、まだできないこと

| | 状態 |
|---|---|
| デスクトップ、ウィンドウ、タスクバー | 私たちのテストでは動作 |
| Chrome | ウェブページを開ける |
| Chrome が表示する 1 行 | "Chrome is loading flags from a command-line file. Stability and security may be affected."（Chrome はコマンドラインファイルからフラグを読み込んでいます。安定性とセキュリティに影響する可能性があります。）このアプリが Chrome の設定を一つ入れているためです（`--javaless-renderers=disabled`） |
| Android のバックグラウンドプロセス数の制限 | 有効のままでよい：起動 12 回と、21 分間のバックグラウンド 1 回で確認 |
| バックグラウンド | Android がアプリを一時停止し、中のプログラム（開いたままの「ターミナル」など）を終了させることもある |
| 音 | まだ出ない |
| Google の録音アプリ「Recorder」 | 起動の約 1 秒後に自分で終了する（1 回確認）。実行環境を確かめているためと思われ、そこには手を加えない |
| ダウンロード | まだない |

Galaxy Tab S9（1 台）で確認しました。ほかのタブレットでは、まだ試していません。

## 速さ

[![タブレットの Chrome でページを開く様子。高速化の設定オフとオンを並べて 4 倍速で再生：41.5 秒と 8.6 秒](../showcase/tablet-chrome.webp)](../showcase/tablet-chrome.mp4)

左は高速化の設定をオフ、右はオンにしたもので、4 倍速で再生しています（2026 年 12 月 20 日）。[動画](../showcase/tablet-chrome.mp4)

Googlebook OS の起動後、最初に Chrome を起動したときの、起動コマンドからページが表示し終わるまでの時間です。数字はすべて中央値で、同じ 1 台の Galaxy Tab S9 で測りました。Chrome はコンパイル済みでした。起動コマンドはテスト用のツールが送っています。どの行も、二つの列はアプリの同じビルドです。

| | 高速化の設定オフ | 高速化の設定オン |
|---|---|---|
| 12 月 20 日 | 41.5 秒 | **8.6 秒**、4.8 倍の速さ |
| 12 月 22 日 | 32.0 秒 | **9.25 秒**、3.5 倍の速さ |
| 12 月 22 日の夜から 23 日 | 37.1 秒 | **8.85 秒**、4.2 倍の速さ |
| 12 月 23 日、6 通りの設定 | 測っていない | **8.6〜11.6 秒** |

高速化の設定オフの側では、Googlebook OS を起動するたびに、私たち自身の起動スクリプトが Chrome とほかの六つのアプリをコンパイルし直していました。これは 12 月 10 日に私たちが自分で加えた処理で、高速化の設定の一つがこれを止めます。こちらの側はそのぶん遅くなっていた可能性があります。

**最新の設定、12 月 23 日**。起動後、最初の Chrome の起動。起動コマンドから example.com のページが表示し終わるまでの中央値は、以前の自分たちの設定と比べて 12.4 秒 → 6.95 秒、2 回 1 組の測定を 20 組。最初の文字が画面に出るまでは 11.8 秒 → 6.9 秒で、20 組のうち 19 組で速くなりました。

6 通りの設定での 72 回の起動のうち、2 回はページが出ませんでした。比べられるのは同じ行の中だけです。すべての起動と条件：[docs/BENCHMARKS.ja.md](../docs/BENCHMARKS.ja.md#タブレット)。

## 仕組み

1. アプリが公式 arm64 イメージ内のプログラムを普通のプロセスとして起動します。仮想マシンは使わず、タブレットのプロセッサーとカーネルの上で直接動きます。
2. その画面をアプリ自身のウィンドウに表示します。描画には、このタブレットの GPU 用ドライバーである Mesa の Turnip を使います。
3. タブレット本来の Android はそのままで、その下で動き続けます。root もブートローダーのロック解除も不要です。
