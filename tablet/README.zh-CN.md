# 以 App 在 Android 平板上运行 Googlebook OS

[English](README.md) · [繁體中文](README.zh-TW.md) · **简体中文** · [日本語](README.ja.md)

以 App 的形式运行 Google 官方的 Googlebook OS（arm64 版），与平板原有的 Android 并存。这是 [Googlebook Anywhere](../README.zh-CN.md) 的一部分。

**开发中**。目前没有可以下载的内容，也还没有日期。等 App 之间隔离的修复通过我们的全部测试，就会推出第一个测试版。代码还不在这个仓库里。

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
| 放在后台 | Android 会暂停这个 App，也可能结束里面的程序，包括还开着的 |
| 我们为了加快启动而停用的部分 | Googlebook OS 的 24 个后台软件包。所以少了这些功能：语音识别和朗读、App 要求选择的证书（密钥链）、健康数据共享、Android Switch、跨设备服务、AI 壁纸，以及部分系统列表的更新。我们没有逐一试过。先前几组测试里，凡是打开加速设置的，打印也是停用的；现在不再停用。12 月 24 日我们用较新的测试版本第一次试着打印，没有成功：打印窗口里看得到网页，但存成 PDF 时出现错误。我们正在找原因。[完整名单](../docs/BENCHMARKS.zh-CN.md#平板) |
| 声音 | 还没有 |
| 用实体键盘打字 | 刚点进文本框就打字，字可能会晚一秒左右才出现；在点下去的同一瞬间打字，经常会出错。Chrome 刚启动的片刻，地址栏可能又会取消刚才的点按，打的字就没了，这时请再点一次、重新输入。这是在 Android 模拟器上看到的，平板上还没有检查过。[测试次数](../docs/BENCHMARKS.zh-CN.md#late-keys) |
| 屏幕键盘 | 屏幕上不会出现可以点的字母（在模拟器上看到的），所以目前打字需要实体键盘：就算没有接，我们的 App 也会告诉 Googlebook OS 已经接上了。12 月 23 日在平板上用较旧的版本、关闭这项设置时，可以在屏幕上打字。我们正在处理 |
| Google 的录音应用“Recorder” | 启动后大约两秒内就自己关闭。Googlebook OS 开机后也会自己启动它；12 月 23 日的 24 次开机里，有 14 次看到它关闭。可能是它会检查运行环境，这部分我们不改动 |
| 安装和更新 App | 在 Googlebook OS 里安装或更新的 App，如果是为 Android 14 或更新版本制作的，目前还无法启动。内置 App 的更新也一样：Chrome 更新之后就打不开。联网一段时间后，即使没有人登录，Play 商店也会更新自己和 Google Play 服务，之后两者都不能用。镜像里原本的 App 不受影响。这是在 Android 模拟器上看到的，在平板上没有看到；正在处理 |
| App 之间的隔离 | 还没有：Googlebook OS 里的 App 可以读到另一个 App 的私有文件。请不要在里面登录重要的账号。这是在 Android 模拟器上看到的。修复已经写好，正在测试，测试没有全部通过就不会推出 App。这个修复由项目所有者认可，没有经过独立的第三方检查 |
| 下载 | 还没有 |

我们在一台 Galaxy Tab S9 上实测过。其他平板都还没有测试过。

## 速度

[![平板上 Googlebook OS 开机后第一次启动 Chrome，关闭和打开我们的加速设置并排，以实际速度播放。关闭时，计时停在 42.37 秒；打开时，网页在 8.07 秒完成，计时到 Chrome 的消息消失才停，是 11.51 秒](../showcase/tablet-chrome.webp)](../showcase/tablet-chrome.mp4)

左边关闭我们的加速设置，右边打开，两边都以实际速度播放（12 月 23 日）；0 秒时的粉红色画面，是测试工具发出启动命令的记号。视频选的是每一边最接近中位数的那一次，两次同样接近时取较早的：关闭时的第 4 次（AA4），42.37 秒；打开时的第 4 次（AB4），8.07 秒。画面里 Chrome 的消息“Chrome is loading flags from a command-line file …”来自我们 App 的 renderer 设置，两边都有。到 8.07 秒，右边的网页已经完成，但消息还盖住看得到的最后几行；计时继续，到消息消失才停，这一次是 11.51 秒。[视频](../showcase/tablet-chrome.mp4)

Googlebook OS 开机后第一次启动 Chrome，从发出启动命令到 example.com 网页完整显示：各启动 12 次（第二个表格各 20 次）的中位数，在一台 Galaxy Tab S9 上测得。两列都是我们 App 的同一个测试版本。测试工具在 Googlebook OS 报告开机完成后约 37 秒启动 Chrome，这时系统还在忙着完成自己的启动。

| 12 月 23 日 | 关闭加速设置 | 打开加速设置 |
|---|---|---|
| 网页完成 | 42.3 秒 | **8.05 秒**，5.2 倍速（95% 置信区间 4.9 到 6.6 倍） |
| 网页完成，消息也消失 | 42.3 秒 | **11.5 秒**，3.6 倍速（95% 置信区间 3.5 到 4.0 倍） |

这条消息由 Chrome 显示，是我们 App 的设置引起的。打开设置的 12 次启动，网页完成时它都还盖住看得到的最后几行。两个倍数都只舍不入。12 月 20 日用较旧的版本测试时，每一次启动都没有出现这条消息：关闭设置是 41.5 秒，打开设置是 8.6 秒。但两边各只有 3 次，录制方式也不同，而且我们自己加的一个步骤可能让 41.5 秒变长（[详细说明](../docs/BENCHMARKS.zh-CN.md#平板)）。

打开设置时，上面列出的 24 个后台软件包不会运行。省下的时间有一部分来自这里：在先前的测试里，单独使用这项设置就让时间大约减半。不靠这一项，其他设置也能让启动快很多。以下是同样的测试，但不使用这项设置，两边各启动 20 次：

| 12 月 23 日深夜到 24 日 | 关闭加速设置 | 打开其他加速设置 |
|---|---|---|
| 网页完成 | 44.8 秒 | **14.5 秒**，3.1 倍速（95% 置信区间 2.8 到 3.3 倍） |
| 网页完成，消息也消失 | 44.8 秒 | **15.1 秒**，2.9 倍速（95% 置信区间 2.7 到 3.1 倍） |

这个结果请当作大约三倍速来看；这里的倍数同样只舍不入。打开其他设置的 20 次启动里，有 18 次在网页完成时，消息还盖住看得到的最后几行。没看到完整网页的启动：关闭设置时 1 次，打开其他设置时 0 次。这项设置和其他设置各占多少，不能用这两个表格算出来。先前的测试结果：[详细说明](../docs/BENCHMARKS.zh-CN.md#平板)。

Googlebook OS 报告开机完成 5 分钟后才第一次启动 Chrome，直到网页完成：打开加速设置时，速度是关闭时的 2.6 倍（单组比较为 1.7 到 2.8 倍），关闭时 5.55 秒，打开时 2.08 秒，各 6 次的中位数，使用同一个测试版本。这时系统已经先在后台启动过 Chrome，12 次都是如此。这几次都没有看到 Chrome 自己的消息，所以没有第二个数字。这是 12 月 24 日下午另外一组测试，不能和本页其他启动时间相比。打开加速设置时，有 24 个后台软件包是停用的。

启动命令由测试工具发出，Chrome 先前已经编译好。视频里是两边各一次的启动，表格里是中位数。每一次启动的时间、所有条件和先前的测试：[docs/BENCHMARKS.zh-CN.md](../docs/BENCHMARKS.zh-CN.md#平板)。

## 工作原理

1. App 把官方 arm64 镜像里的程序作为普通进程启动。没有虚拟机，这些程序直接在平板的处理器和内核上运行。
2. 它们的画面显示在 App 自己的窗口里，绘图经由 Mesa 项目的 Turnip，也就是这台平板图形芯片的驱动程序。
3. 平板原有的 Android 保持原样，一直在底层运行。App 不需要 root，也不需要解锁 bootloader。
