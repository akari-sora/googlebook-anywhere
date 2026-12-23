# 以 App 在 Android 平板上运行 Googlebook OS

[English](README.md) · [繁體中文](README.zh-TW.md) · **简体中文** · [日本語](README.ja.md)

以 App 的形式运行 Google 官方的 Googlebook OS（arm64 版），与平板原有的 Android 并存。这是 [Googlebook Anywhere](../README.zh-CN.md) 的一部分。

**开发中**。目前没有可以下载的内容，也还没有日期。代码还不在这个仓库里。

[![安装 App：绘制的 Galaxy Tab S9，屏幕上是 Googlebook 桌面的真机截图，Chrome 开着 iana.org](../showcase/way-app.zh-CN.webp)](../showcase/way-app.zh-CN.mp4)

这段录屏剪掉了：登录、等待的时间，以及大约 9 秒，这段时间 Chrome 会显示它从文件加载设置。其中一项是我们的 App 设置的。

> 这不是 Google 的官方项目。
>
> **Google 对镜像的条款**。Google 的[下载页面](https://developers.google.com/googlebook)写着：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我们的翻译：恢复镜像文件（recovery image）仅供在你个人的、或由组织管理的 Googlebook 设备上使用；除非设备附带的许可条款明确允许，否则不得反汇编、反编译、进行逆向工程、修改或再分发。）同一页还写明，下载和使用这套软件须遵守 [Google 服务条款](https://policies.google.com/terms)和 [Google 隐私权政策](https://policies.google.com/privacy)。本项目不含 Google 恢复镜像里的任何文件，也没有取得 Google 的许可。请自行阅读条款，并判断你是否可以这样使用这个镜像。

## 哪些可用，哪些还不行

| | 状态 |
|---|---|
| 桌面、窗口、任务栏 | 我们测试时可用 |
| Chrome | 可以打开网页 |
| Chrome 会显示的一行字 | "Chrome is loading flags from a command-line file. Stability and security may be affected."（Chrome 正从命令行文件加载标志，稳定性和安全性可能受影响。）原因是我们的 App 设置了一个 Chrome 选项（`--javaless-renderers=disabled`） |
| Android 的后台进程数量限制 | 可以保持开启：测过启动 12 次，以及一次在后台放 21 分钟 |
| 放在后台 | Android 会暂停这个 App，也可能结束里面的程序，例如开着的“终端” |
| 我们为了加快启动而停用的部分 | Googlebook OS 的 25 个后台软件包。所以少了这些功能：语音识别和朗读、App 要求选择的证书（密钥链）、健康数据共享、Android Switch、跨设备服务、AI 壁纸，以及部分系统列表的更新。我们没有逐一试过。这里列出的启动中，凡是打开加速设置的，打印也是停用的；最新的版本不再停用打印，但我们还没有试过打印。[完整名单](../docs/BENCHMARKS.zh-CN.md#平板) |
| 声音 | 还没有 |
| Google 的录音应用“Recorder” | 启动后大约两秒内就自己关闭。Googlebook OS 开机后也会自己启动它；12 月 23 日的 24 次开机里，有 14 次看到它关闭。可能是它会检查运行环境，这部分我们不改动 |
| 安装和更新 App | 在 Googlebook OS 里安装或更新的 App，如果是为 Android 14 或更新版本制作的，目前还无法启动。内置 App 的更新也一样：Chrome 更新之后就打不开。联网一段时间后，即使没有人登录，Play 商店也会更新自己和 Google Play 服务，之后两者都不能用。镜像里原本的 App 不受影响。这是在 Android 模拟器上看到的，在平板上没有看到；正在处理 |
| App 之间的隔离 | 还没有：Googlebook OS 里的 App 可以读到另一个 App 的私有文件。请不要在里面登录重要的账号。这是在 Android 模拟器上看到的；正在处理 |
| 下载 | 还没有 |

我们在一台 Galaxy Tab S9 上实测过。其他平板都还没有测试过。

## 速度

[![在平板上用 Chrome 打开网页，关闭和打开我们的加速设置并排，4 倍速播放：41.5 秒与 8.6 秒](../showcase/tablet-chrome.webp)](../showcase/tablet-chrome.mp4)

左边关闭我们的加速设置，右边打开，4 倍速播放（2026 年 12 月 20 日）。[视频](../showcase/tablet-chrome.mp4)

Googlebook OS 开机后第一次启动 Chrome，从发出启动命令到网页完整显示。数字都是中位数，在同一台 Galaxy Tab S9 上测得，上面的 Chrome 已经编译好。启动命令由测试工具发出。每一行的两列都是我们 App 的同一个版本。

| | 关闭加速设置 | 打开加速设置 |
|---|---|---|
| 12 月 20 日 | 41.5 秒 | **8.6 秒**，4.8 倍速 |
| 12 月 22 日 | 32.0 秒 | **9.25 秒**，3.5 倍速 |
| 12 月 22 日深夜到 23 日 | 37.1 秒 | **8.85 秒**，4.2 倍速 |
| 12 月 23 日，6 种设置 | 没有测 | **8.6 到 11.6 秒** |

关闭加速设置的那一边，我们自己的启动脚本在每次开机后，还会把 Chrome 和另外六个 App 重新编译一遍。这个步骤是我们自己在 12 月 10 日加的，其中一项加速设置会把它关掉。这一边可能因此比较慢。

省下的时间，有很大一部分来自不再运行的程序：其中一项加速设置会停用上面列出的 25 个软件包。12 月 20 日较早的一组测试，中位数是：全部关闭 46.0 秒，只打开这一项 24.6 秒，其他设置也打开 9.0 秒。不靠这一项，其他设置也能省下很多时间，两者的效果有重叠：[详细说明](../docs/BENCHMARKS.zh-CN.md#平板)。

**最新的设置，12 月 23 日**。开机后第一次启动 Chrome，从发出启动命令到 example.com 网页完整显示：和我们自己先前的设置相比，中位数 12.4 秒 → 6.95 秒，成对测试 20 次。画面上出现第一段文字：11.8 秒 → 6.9 秒，20 次里有 19 次更快。

那 6 种设置的 72 次启动里，有 2 次网页没有出现。只适合在同一行里比较。每一次启动的时间和所有条件：[docs/BENCHMARKS.zh-CN.md](../docs/BENCHMARKS.zh-CN.md#平板)。

## 工作原理

1. App 把官方 arm64 镜像里的程序作为普通进程启动。没有虚拟机，这些程序直接在平板的处理器和内核上运行。
2. 它们的画面显示在 App 自己的窗口里，绘图经由 Mesa 项目的 Turnip，也就是这台平板图形芯片的驱动程序。
3. 平板原有的 Android 保持原样，一直在底层运行。App 不需要 root，也不需要解锁 bootloader。
