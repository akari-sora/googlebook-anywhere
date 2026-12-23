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
| 起動を速くするために無効にしたもの | Googlebook OS のバックグラウンド用パッケージ 24 個。そのため、次の機能がない：音声認識と読み上げ、アプリが選択を求める証明書（キーチェーン）、ヘルスコネクト、Android Switch、複数デバイス間サービス、AI 壁紙、システムの一部のリストの更新。一つずつは試していない。以前の測定のうち、高速化の設定がオンのものでは印刷も無効だった。今は無効にしないが、印刷はまだ試していない。[すべての名前](../docs/BENCHMARKS.ja.md#タブレット) |
| 音 | まだ出ない |
| Google の録音アプリ「Recorder」 | 起動から約 2 秒以内に自分で終了する。Googlebook OS も起動後に自動でこのアプリを起動し、12 月 23 日は 24 回の OS の起動のうち 14 回で終了を確認した。実行環境を確かめているためと思われ、そこには手を加えない |
| アプリのインストールと更新 | Googlebook OS の中でインストールまたは更新したアプリは、Android 14 以降向けに作られたものだと、まだ起動しない。内蔵アプリの更新も同じで、Chrome を更新すると開かなくなる。インターネットにつながってしばらくすると、ログインしていなくても、Play ストアが自分自身と Google Play 開発者サービスを更新し、どちらも使えなくなる。イメージに最初から入っているままのアプリには影響しない。Android エミュレーターで確認したもので、タブレットでは見られなかった。対応中 |
| アプリどうしの分離 | まだない。Googlebook OS の中のアプリは、ほかのアプリの非公開ファイルを読める。大切なアカウントでログインしないこと。Android エミュレーターで確認したもの。対応中 |
| ダウンロード | まだない |

Galaxy Tab S9（1 台）で確認しました。ほかのタブレットでは、まだ試していません。

## 速さ

[![タブレットで Googlebook OS の起動後、最初に Chrome を起動する様子。高速化の設定オフとオンを並べて実際の速さで再生：42.37 秒と 8.07 秒](../showcase/tablet-chrome.webp)](../showcase/tablet-chrome.mp4)

左は高速化の設定をオフ、右はオンにしたもので、どちらも実際の速さで再生しています（12 月 23 日）。0 秒のときのピンクの画面は、テスト用のツールが起動コマンドを送る目印です。それぞれの側で中央値にいちばん近い回を選び、同じ近さなら早いほうにしました：オフの 4 回目（AA4）、42.37 秒と、オンの 4 回目（AB4）、8.07 秒。画面に出る Chrome のメッセージ「Chrome is loading flags from a command-line file …」は、このアプリが入れるレンダラーの設定によるもので、どちらの側にも出ます。[動画](../showcase/tablet-chrome.mp4)

Googlebook OS の起動後、最初に Chrome を起動したときの、起動コマンドから example.com のページが表示し終わるまでの時間です。Galaxy Tab S9 1 台で 12 回ずつ測った中央値で、二つの列はアプリの同じテスト用ビルドです。

| | 高速化の設定オフ | 高速化の設定オン |
|---|---|---|
| 12 月 23 日 | 42.3 秒 | **8.05 秒**、5.2 倍の速さ（95% 信頼区間 4.9〜6.6 倍） |

設定オンでは、上の表にあるバックグラウンド用パッケージ 24 個が動きません。短くなった時間の多くはその分ですが、この設定がなくても、ほかの設定だけで起動はかなり速くなります。それぞれがどのくらいを占めるかは、この組からは分かりません。以前の測定の結果：[詳しい説明](../docs/BENCHMARKS.ja.md#タブレット)。

起動コマンドはテスト用のツールが送り、Chrome は以前からコンパイル済みでした。動画は両側それぞれ 1 回の起動で、表の数字は中央値です。すべての起動、条件、以前の測定：[docs/BENCHMARKS.ja.md](../docs/BENCHMARKS.ja.md#タブレット)。

## 仕組み

1. アプリが公式 arm64 イメージ内のプログラムを普通のプロセスとして起動します。仮想マシンは使わず、タブレットのプロセッサーとカーネルの上で直接動きます。
2. その画面をアプリ自身のウィンドウに表示します。描画には、このタブレットの GPU 用ドライバーである Mesa の Turnip を使います。
3. タブレット本来の Android はそのままで、その下で動き続けます。root もブートローダーのロック解除も不要です。
