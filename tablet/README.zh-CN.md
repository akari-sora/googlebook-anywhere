# 以 App 在 Android 平板上运行 Googlebook OS

[English](README.md) · [繁體中文](README.zh-TW.md) · **简体中文** · [日本語](README.ja.md)

> **这是测试版（0.1.0）。**
>
> - **请不要在里面登录重要的账号。**
> - 请当作里面的各个 App 之间没有隔离。我们对隔离的修复由项目所有者认可，没有经过独立的第三方检查。
> - 这个安装包目前只在模拟器上跑过，我们还没有在平板上启动过它。2027 年 1 月 1 日，我们用同一份源代码的两个未公开测试版（开关设置和公开的安装包不同），在一台 Samsung Galaxy Tab S9 上做了两次短测试，一共启动 8 次。所有点按都由测试程序发出，没有人动手。每次都进到桌面；“文件”两次都打开；用图标打开 Chrome，四次里成功三次；用屏幕键盘输入一个网址，先短暂出现错误页，之后网页才打开。
> - 这不是 Google 的官方项目。
>
> **Google 对镜像的条款**。Google 的[下载页面](https://developers.google.com/googlebook)写着：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我们的翻译：恢复镜像文件（recovery image）仅供在你个人的、或由组织管理的 Googlebook 设备上使用；除非设备附带的许可条款明确允许，否则不得反汇编、反编译、进行逆向工程、修改或再分发。）同一页还写明，下载和使用这套软件须遵守 [Google 服务条款](https://policies.google.com/terms)和 [Google 隐私权政策](https://policies.google.com/privacy)。本项目不含 Google 恢复镜像里的任何文件，也没有取得 Google 的许可。请自行阅读条款，并判断你是否可以这样使用这个镜像。

以 App 的形式运行 Google 官方的 Googlebook OS（arm64 版），与平板原有的 Android 并存。这是 [Googlebook Anywhere](../README.zh-CN.md) 的一部分。

**[下载测试版 0.1.0](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases/tablet-v0.1.0)** · [安装步骤](#安装) · [已知问题](#已知问题)

[![安装 App：绘制的 Galaxy Tab S9，屏幕上是 Googlebook 桌面的真机截图，Chrome 开着 iana.org](../showcase/way-app.zh-CN.webp)](../showcase/way-app.zh-CN.mp4)

这段视频是用较早的测试版本录的，剪掉了：登录、等待的时间，以及大约 9 秒，这段时间 Chrome 会显示它从文件加载设置。其中一项是我们的 App 设置的。

## 需要准备什么

- **一台 Galaxy Tab S9，系统是 Android 16**。我们只在一台 Galaxy Tab S9 上测试过，其他平板都没有。App 可以安装在 Android 15 或更新的版本上，需要 64 位 ARM 处理器和 8 GB 内存。如果它知道自己在你的设备上运行不了，会直接告诉你。
- **11 GB 的可用空间**。其中 2.8 GB 是从 Google 下载的文件。
- **Wi-Fi 和充电器**。电量低于 15% 时，要接上充电器才能开始设置。
- **键盘**。目前打字需要接键盘。

不需要 root，不用解锁 bootloader，也不用 Google 账号。

## 安装

1. 在平板上打开[发布页面](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases/tablet-v0.1.0)，下载 `googlebook-tablet-0.1.0.apk`。校验和在旁边的 `.sha256` 文件里。
2. 打开下载好的文件。Android 会问，是否允许你用来打开文件的 App（例如浏览器）安装未知应用。选择允许，然后安装。装好之后可以再把这个权限关掉。
3. 在平板的应用列表里打开 **Googlebook Anywhere**。这个 App 不含 Google 的文件。它会先显示 Google 的条款，请读完。
4. 如果你决定继续，就点“我已阅读条款：从 Google 下载（2.8 GB）”。App 会从 Google 自己的服务器（dl.google.com）下载恢复镜像，逐一检查每个文件，再解开。连接中断的话，重新开始就好，检查过的部分会保留。如果你已经有这个镜像，就点“我已阅读条款：使用我已有的 recovery.zip”。
5. 接着 Googlebook OS 会自己启动，进入 Google 的设置流程。不登录 Google 账号也能走完，我们就是这样做的。

Samsung 的 Auto Blocker 可能会拦下不是从商店来的 App，Google Play 保护机制（Play Protect）也可能会问你要不要检查这个 App。这两种情况，我们还没有用这个版本试过。

如果 App 显示“Google 更换了这个应用所用的文件”，请找这个 App 的新版本。

**离开和回来**：按主屏幕键离开 App，回来时会接着刚才的地方。如果把它从最近使用的 App 里划掉，或关掉它的窗口，下次整个系统会重新启动。

## 更新和卸载

- **更新**：从[发布页面](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases)下载新的 APK，打开它。不要先卸载旧版本，否则里面的东西会全部删除。这个 App 不会自己更新。
- **更新做不到的事**：更新这个 App，没办法换掉已安装系统里的每一个部分。如果之后的版本修正了其中某个部分，系统就要重新安装，存在里面的东西会全部消失。
- **卸载**：和其他 App 一样卸载。Googlebook OS 连同里面所有的 App、文件、设置和密钥都会删除。清除这个 App 的数据也一样。没有备份。

## 哪些可用

| | 状态 |
|---|---|
| 桌面、窗口、任务栏 | 我们测试时可用 |
| Chrome | 可以打开网页 |
| 声音 | 在平板上听到过 |
| 鼠标 | 在平板上，用 Android 自己的测试工具做出来的鼠标：移动光标可以用。滚轮、选中文字和右键在录屏里看得到有作用，但我们的测试没有把它们算进去。打开、移动、缩放和关闭窗口是用命令测的，可以用，没有经过鼠标设备。没有试过：真的鼠标，不管是接线或蓝牙 |
| App | 为 Android 14 或更新版本制作的 App 也能启动（在模拟器上看到的）。我们从来没有登录过 Google 账号，所以没有试过从 Google Play 获取 App |
| Android 的后台进程数量限制 | 可以保持开启：用较早的测试版本测过启动 12 次，以及一次在后台放 21 分钟 |
| 放在后台 | Android 会暂停这个 App，也可能结束里面的程序，包括还开着的 |

我们用更早的测试版本在一台 Galaxy Tab S9 上实测过，这一页写到“平板上”指的都是那些版本。其他平板都还没有测试过。这一页写到“模拟器”的地方，是在模拟器上看到的，不是在平板上。

## 已知问题

### 文件和 Google 的程序

| | 会发生什么 |
|---|---|
| 保存文件 | 文件还不能保存到“下载”；打印成 PDF 时看得到预览，但存不下来。 |
| Google 的更新 | 这个版本里，Googlebook OS 内的 Google 程序不会更新，安全更新也包括在内。Google Play 会试着更新，然后放弃。 |
| 录音应用 | Google 的录音应用“Recorder”打不开。它有自己的保护，会防范被改动过的系统，这部分我们不改动。 |
| 终端 | 这个版本里，终端还不能用。 |
| 少了四个 App | Google 的四个 App 不在应用列表里：iOS hub、Tips，以及两个工厂测试工具。它们需要蓝牙适配器，或只有真正的设备才有的服务，一打开就会关闭。 |
| 只用 Wi-Fi 下载 | 里面的系统把网络当成按流量计费的连接。设置成“仅限 Wi-Fi”的下载可能会一直等下去（在模拟器上用终端时看到的）。 |
| 关于设备 | “关于设备”显示“Model: unknown”（型号：未知）。这是我们特意保留的：镜像里原本的值会是一台真实电脑的名称。 |

### 打字、Chrome 和窗口

| | 会发生什么 |
|---|---|
| 打字 | 目前打字需要接键盘。 |
| 地址栏的第一个字母 | 接着键盘时，如果在点下地址栏的同一瞬间开始打字，Chrome 地址栏可能会漏掉第一个字母。在模拟器上，完全不停顿时 16 个网址没有一个完整，停顿 0.06 秒以上时 48 个全部完整；还没有人在平板上数过。 |
| 刚启动时的地址栏 | Chrome 刚启动后，光标可能又会离开地址栏。这时打的字会不见，最多是整个网址（在模拟器上，点下去后 0.8 秒内开始打的字都看到过）。请再点一次地址栏，重新输入。 |
| 标签页很多时 | 标签页开得很多，或接连打开好几个程序时，回到较早的标签页，Chrome 可能会重新加载。已经打在那个标签页里的字会不见。 |
| 后面的窗口 | 前面窗口后方的网页可能会被结束，就算窗口还看得到（在模拟器上看到的）。 |
| Chrome 的消息 | Chrome 会显示一条和命令行文件有关的消息。那是我们的设置：它让网页留在 App 里面运行，Android 就不会结束它们。 |
| “下载链接” | 对着指向网页的链接，请不要使用“下载链接”（Download link）：Chrome 之后会在几分钟内自己关闭好几次。有一次测试里，大约关闭五次后就不再发生。打开 Chrome，按 Ctrl+J，再点那条下载旁边的 X，就会立刻停止。 |
| 窗口不见了 | 把全屏大小的窗口往下拉，又刚好在原来的位置放开，窗口可能会不见。打开概览界面，点一下它，就回来了。 |

### 声音

| | 会发生什么 |
|---|---|
| 闹钟和计时器 | 闹钟和计时器时间到了会显示卡片，但没有声音。 |
| 其他声音 | 铃声、通知音，以及使用 Android 标准播放器的 App，都没有声音。 |
| 麦克风 | Googlebook OS 里没有麦克风可用。 |
| 切换到其他 App | 这个 App 不在屏幕上时，声音会停。 |
| 两个视频 | 如果离开 App 时有两个视频同时在播，回来后只有一个会继续，而且不一定是前面那一个（在模拟器上看到的）。 |

### 启动和运行

| | 会发生什么 |
|---|---|
| 快捷设置 | 快捷设置面板在收起时可能会卡住：面板不见了，但点桌面和窗口都没有反应，任务栏还能用。解决方法：关掉我们的 App（在平板最近使用的 App 里把它划掉），再打开一次，选你的用户。我们只在模拟器上看到过，40 次启动里有一次。平板上会不会发生，还不知道。 |
| 第一次启动 | 刚装好后第一次启动时，部分或全部的后台程序还开着；从第二次启动开始就会停用。 |
| 整夜充电 | 没有试过：关着屏幕充电一整夜。在模拟器上，Android 夜间的清理删掉了 App 里系统的文件，之后就无法启动；这个版本把这些文件移到清理不到的地方。 |
| 多位用户 | 这个版本停用了添加用户和访客模式。“设置”会因此显示“Blocked by work policy”（被工作政策阻止）；那是这个 App 造成的，不是你的公司。 |

### 我们停用的部分

为了加快启动，App 停用了 Googlebook OS 的 17 个后台软件包。用户要用到其中一个时会怎样，还没有人试过。你可能会少了这六项：

| 软件包 | 少了什么 |
|---|---|
| Android System Intelligence | 实时字幕、翻译屏幕上的文字、建议的 App 和回复、概览信息、会动的壁纸效果 |
| Android Switch | 从旧设备复制 App、数据和设置，设置流程里的也一样 |
| AI 壁纸 | 用文字描述生成壁纸 |
| Health Connect | App 要求健康数据时的页面；少了它，App 拿不到任何健康数据 |
| Ad Privacy | “设置”里的广告主题页面。App 也拿不到广告主题 |
| Search Engine Selector | 设置流程里选浏览器和搜索引擎的问题。两者之后都可以改 |

<details>
<summary>17 个软件包的名称</summary>

上面的六个：

- `com.google.android.as`
- `com.google.android.apps.restore`
- `com.google.android.apps.aiwallpapers`
- `com.google.android.healthconnect.controller`
- `com.google.android.adservices.api`
- `com.google.android.apps.setupwizard.searchselector`

另外十一个在后台做的事，在这个 App 里用不到：

- `com.google.android.as.oss`
- `com.google.android.federatedcompute`
- `com.google.android.ondevicepersonalization.services`
- `com.google.android.partnersetup`
- `com.android.providers.partnerbookmarks`
- `com.android.devicelockcontroller`
- `com.google.android.desktop.repairmode`
- `com.android.devicediagnostics`
- `com.android.dynsystem`
- `com.android.traceur`
- `com.android.localtransport`

</details>

## 密钥和密码

**如果某样东西不能丢失，或不能被别人看到，就不要放在 Googlebook OS 里。**

- **里面没有屏幕锁**。目前还不能设置屏幕的 PIN、图案或密码。“设置”会让你输入 PIN，看起来也像设置好了，其实什么都没有设置。保护桌面的是平板自身的屏幕锁：谁能用解锁后的平板，谁就能用这个桌面。
- **只有软件保护**。里面的密钥和密码没有平板安全硬件的保护。主密钥是固定的值，就写在 Android 公开的源代码里。谁拿到这个 App 私有文件的副本，谁就能读出存在里面的密钥和登录数据。
- **平板上的其他 App**。Android 不让它们读到这些文件。在 root 过的平板上就没有这层保护。
- **Googlebook OS 里的 App**。请当作它们之间没有隔离：这个修复没有经过独立的第三方检查。请只安装你信任的 App。
- **银行 App**，以及其他要求安全硬件的 App，可能无法使用。

## 速度

以下数字来自较早的测试版本，当时停用了 24 个后台软件包（[完整名单](../docs/BENCHMARKS.zh-CN.md#平板)）。0.1.0 版停用的是 17 个，没有参加这些测试。

[![平板上 Googlebook OS 开机后第一次启动 Chrome，关闭和打开我们的加速设置并排，以实际速度播放。关闭时，计时停在 42.37 秒；打开时，网页在 8.07 秒完成，计时到 Chrome 的消息消失才停，是 11.51 秒](../showcase/tablet-chrome.webp)](../showcase/tablet-chrome.mp4)

左边关闭我们的加速设置，右边打开，两边都以实际速度播放（12 月 23 日）；0 秒时的粉红色画面，是测试工具发出启动命令的记号。视频选的是每一边最接近中位数的那一次，两次同样接近时取较早的：关闭时的第 4 次（AA4），42.37 秒；打开时的第 4 次（AB4），8.07 秒。画面里 Chrome 的消息“Chrome is loading flags from a command-line file …”来自我们 App 的 renderer 设置，两边都有。到 8.07 秒，右边的网页已经完成，但消息还盖住看得到的最后几行；计时继续，到消息消失才停，这一次是 11.51 秒。[视频](../showcase/tablet-chrome.mp4)

Googlebook OS 开机后第一次启动 Chrome，从发出启动命令到 example.com 网页完整显示：各启动 12 次（第二个表格各 20 次）的中位数，在一台 Galaxy Tab S9 上测得。两列都是我们 App 的同一个测试版本。测试工具在 Googlebook OS 报告开机完成后约 37 秒启动 Chrome，这时系统还在忙着完成自己的启动。

| 12 月 23 日 | 关闭加速设置 | 打开加速设置 |
|---|---|---|
| 网页完成 | 42.3 秒 | **8.05 秒**，5.2 倍速（95% 置信区间 4.9 到 6.6 倍） |
| 网页完成，消息也消失 | 42.3 秒 | **11.5 秒**，3.6 倍速（95% 置信区间 3.5 到 4.0 倍） |

这条消息由 Chrome 显示，是我们 App 的设置引起的。打开设置的 12 次启动，网页完成时它都还盖住看得到的最后几行。两个倍数都只舍不入。12 月 20 日用较旧的版本测试时，每一次启动都没有出现这条消息：关闭设置是 41.5 秒，打开设置是 8.6 秒。但两边各只有 3 次，录制方式也不同，而且我们自己加的一个步骤可能让 41.5 秒变长（[详细说明](../docs/BENCHMARKS.zh-CN.md#平板)）。

打开设置时，这 24 个后台软件包不会运行。省下的时间有一部分来自这里：在先前的测试里，单独使用这项设置就让时间大约减半。不靠这一项，其他设置也能让启动快很多。以下是同样的测试，但不使用这项设置，两边各启动 20 次：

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

## 源代码和许可证

- [发布页面](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases/tablet-v0.1.0)上有 App、校验和、我们的源代码，以及 erofs-utils、lz4、zstd 和密钥存储程序的源代码压缩包。
- App 的“许可证”页面列出所有组成部分的许可证。
- 我们还没有一次就从原始来源构建所有输入文件；每个输入文件都用 sha256 核对。
