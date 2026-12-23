# ![Googlebook Anywhere](showcase/hero.svg)

让 Google 官方的 **Googlebook OS**（Android 17 桌面版）在原本不支持的设备上运行：电脑、浏览器标签页、Mac，以及仍在开发中的 Android 平板。

[English](README.md) · [繁體中文](README.zh-TW.md) · **简体中文** · [日本語](README.ja.md)

![浏览器标签页里的 Googlebook OS，实际速度：打开页面约 0.3 秒后，之前保存的桌面就出现，接着打开“设置”和“文件”](showcase/browser-return.webp)

浏览器标签页，实际速度：再次访问时，直接从保存好的桌面开始（之前已放着等过一次，大约两分钟），接着打开“设置”和“文件”。首次使用花的时间明显更长。[完整视频（1080p）](showcase/browser-return.mp4) · 看不到图片时，请到[项目页面](https://gitlab.com/aa22396584/googlebook-anywhere)。

> 这不是 Google 的官方项目。仓库里没有任何 Google 的文件：官方镜像由你自己从 Google 下载，或由脚本在你的电脑上下载，构建和存放也都在你这边。
>
> **Google 对镜像的条款。** Google 的[下载页面](https://developers.google.com/googlebook)写着：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我们的翻译：recovery 镜像文件仅供在你个人的、或由组织管理的 Googlebook 设备上使用；除非设备附带的许可条款明确允许，否则不得反汇编、反编译、进行逆向工程、修改或再分发。）本项目不含任何 Google 的文件，也没有取得 Google 的许可。请自行阅读条款，并判断你是否可以这样使用这个镜像。

## 四种运行方式

| 电脑 | 浏览器 | Mac | 平板 |
|---|---|---|---|
| ![Acer Chromebook Spin 714 真机的欢迎界面（繁体中文）](showcase/module-pc.webp) | ![浏览器标签页里的桌面，开着“设置”和“文件”两个窗口](showcase/module-browser.webp) | ![Mac 虚拟机里的 Googlebook OS 桌面，没有登录账号](showcase/module-mac.webp) | ![在 Android 平板上用 Chrome 打开网页](showcase/module-tablet.webp) |
| **已发布，v0.3.6** | **新增** | **新增** | **开发中** |

- **电脑**：用 U 盘或内置硬盘，让 x86-64 电脑启动进入 Googlebook OS。我们在一台 Acer Chromebook Spin 714（KANO）工程样机上实测过。[快速开始](#电脑) · [完整手册（繁体中文）](docs/PC.md)
- **浏览器**：用你选择的镜像文件，在一个浏览器标签页里启动 arm64 版。我们用 Chrome 159 在 Apple 芯片的 Mac 上实测过。[快速开始](#浏览器) · [详细说明](web/README.zh-CN.md)
- **Mac**：在虚拟机里运行 arm64 版，显示在自己的窗口里，由你的 Mac 从源代码构建。我们在一台 Mac mini M6（macOS 27.0）上实测过。[快速开始](#mac) · [详细说明](mac/README.zh-CN.md)
- **平板**：以 App 的形式运行 arm64 版，与平板原有的 Android 并存，不需要 root，也不需要解锁 bootloader。暂无下载。我们在一台 Galaxy Tab S9 上实测过。[当前进展](tablet/README.zh-CN.md)

## 快速开始

### 电脑

需要一台 Linux x86-64 电脑（或 Windows 加 WSL2、macOS 加 Docker）、80 GB 可用磁盘空间和一个 U 盘。需要下载 7.7 GB，构建大约 10 到 30 分钟。`install/install.sh --check-host` 会检查这台电脑是否具备构建所需的一切，并列出缺少的软件包，不会下载任何东西。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
install/install.sh --work ~/gbos-work
sudo install/write-usb.sh ~/gbos-work/build/image/googlebook-kano.img /dev/disk/by-id/usb-<你的U盘>
```

最后一行会清空 U 盘。Spin 714 需要先刷入 [UEFI 固件](docs/FIRMWARE.md)，这一步有可能让机器变砖。其他电脑请先阅读[其他 x86-64 电脑](docs/PC.md#其他-x86-64-電腦實驗性v02)：对应的机型配置还处于实验阶段。

| 真机（KANO）欢迎界面 | 真机（KANO）设置向导 | QEMU，`generic-x86` 配置 |
|---|---|---|
| ![KANO 真机的欢迎界面](docs/images/kano-welcome.png) | ![KANO 真机的设置向导](docs/images/kano-setup.png) | ![QEMU 中 generic-x86 镜像的欢迎界面](docs/images/generic-x86-qemu.png) |

- 下载与版本说明：[GitLab Releases](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases)（当前版本：[版本说明](docs/RELEASE-NOTES.md)，以前的版本：[版本记录](docs/RELEASE-HISTORY.md)）
- 完整手册在 [docs/PC.md](docs/PC.md)（繁体中文）：[概览](docs/PC.md#一眼看懂) · [截图](docs/PC.md#畫面) · [真机现状](docs/PC.md#現況kano-實機) · [安装步骤](docs/PC.md#安裝步驟) · [其他 x86-64 电脑](docs/PC.md#其他-x86-64-電腦實驗性v02) · [反馈你的机器](docs/PC.md#回報你的機器) · [全部文档](docs/PC.md#文件) · [开发者](docs/PC.md#開發者)

### 浏览器

需要 macOS 或 Linux、Chrome、git、curl、Node.js 24 或更新版本，以及 Docker。我们自己的三个组件还没有随任何版本发布，所以要用 Docker 从源代码构建。第一次构建，我们实测用了 26 到 40 分钟。构建约需 15 GB 磁盘空间，下载约需 9 GB，其中 Google 的文件就有 7.7 GB；另外要给浏览器留 11 GB。

目前测试过的是：在 Linux（arm64）电脑上构建，以及在 Apple 芯片的 Mac 上用 Chrome 159 打开页面。尚未测试：在 macOS 或 x86-64 电脑上构建，以及在 Linux、Windows 或其他浏览器上打开页面。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build --download-recovery
```

在同一台电脑的 Chrome 中打开它输出的网址，再在页面上选择 recovery 文件。桌面准备好之后，再放着大约两分钟不要操作，只需要这样做一次；以后每次访问，应用都会打开得更快。浏览器会为下次访问保留什么、全部选项以及目前的限制，见 [web/README.zh-CN.md](web/README.zh-CN.md)。

### Mac

需要一台 Apple 芯片的 Mac、macOS 14 或更新版本、Apple 的 Command Line Tools（`xcode-select --install`），以及约 35 GB 可用磁盘空间。下载量约 10.7 GB，其中 Google 的文件占 7.9 GB。构建在 M5 Ultra 上用了 8 到 10 分钟。没有做好的 App 可以下载，全部都在你的 Mac 上构建。

目前测试过的是：在 M5 Ultra 上构建，以及在 Mac mini M6（macOS 27.0）上运行虚拟机。它以 macOS 14 及以上为目标构建，但还没有在其他版本上运行过。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
mac/setup.sh --check
mac/setup.sh --download-recovery
```

完成后会输出打开 App 的命令。从关机状态打开 App，2.78 秒后出现登录画面。关闭窗口会暂停虚拟机，再打开 App 只要 0.20 秒就回到锁屏画面。虚拟机没有安全芯片，所以密钥以软件存储。选项、限制和每个数字的来源：[mac/README.zh-CN.md](mac/README.zh-CN.md)。它建立在 Skylar Taylor-Barrick 的 [gbos-vm](https://github.com/skylartaylor/gbos-vm) 之上。

### 平板

开发中，目前没有可以下载的内容。我们的 App 把官方 arm64 镜像里的程序作为普通进程启动，并把画面显示在自己的窗口里；平板原有的 Android 一直在底层运行。目前还没有声音。

![在平板上用 Chrome 打开网页，修改前后并排，4 倍速播放：41.5 秒与 8.6 秒](showcase/tablet-chrome.webp)

启动后第一次打开 Chrome，**速度是原来的 3.5 到 4.8 倍**：2026 年 12 月 20 日从 41.5 秒降到 8.6 秒，12 月 22 日换了版本再测，从 32.0 秒降到 9.25 秒。都在同一台 Galaxy Tab S9 上，各测 3 次取中位数；12 月 22 日修改后的单次结果在 5.8 到 13.5 秒之间。12 月 23 日用更新的版本又测了两组，6 种设置共启动 72 次，中位数在 8.6 到 11.6 秒之间，其中 2 次网页没有出现；那天没有重测修改前的版本，所以没有倍数可比。视频是 12 月 20 日的测试。[完整视频](showcase/tablet-chrome.mp4)

这些倍数有两个前提：Android 对后台进程数量的限制当时没有生效，而且那台平板上的 Chrome 已经编译好。限制生效时启动 12 次，速度和没有限制时差不多（中位数 11.6 与 11.1 秒），也没有进程因为这项限制而被结束。另外测过一次：所有东西都开着，在后台放了 21 分钟，同样没有进程因为这项限制而结束；桌面只花 0.7 秒就回到画面上，网页、触控、按键和文件都正常。不过 Android 因为内存不足，结束了里面的一些程序，包括开着 shell 的“终端”。App 在后台时会被 Android 暂停，里面的程序这段时间不会继续运行。每一次的结果和目前的限制：[tablet/README.zh-CN.md](tablet/README.zh-CN.md)。

## 实测结果

| 测量项目 | 本项目 | 比较对象 | 次数 |
|---|---|---|---|
| 浏览器，再次访问：到第一个画面 | **0.31 秒** | 1.06 秒，[wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) | 10 轮，交替运行 |
| 浏览器，再次访问：到恢复的系统响应一条命令 | **0.54 秒** | 1.45 秒，wasmdroid | 同样这 10 轮 |
| 平板，第一次打开 Chrome：到网页出现 | **8.6 到 11.6 秒**，四组测试的中位数 | 32.0 与 41.5 秒，我们修改之前，前两组 | 前两组各 3 次，后两组每种设置 11 或 12 次 |
| Mac，虚拟机从关机状态启动：到登录画面 | **2.38 秒** | 17.76 秒，关闭我们的修改 | 4 次与 5 次 |

浏览器两行的测量条件：一台 Apple 芯片（M6）的 Mac、无头模式的 Chromium 159；两边的文件都从同一台电脑读取，而且已经在文件缓存里；系统和屏幕大小不同；每 50 毫秒采样一次画面。我们的桌面是页面第二次保存的那一份，也就是放着大约两分钟不操作之后保存的；从第一次保存的桌面开始时，响应命令的时间大约是两倍。数字是中位数，以 `web/` 的 commit `6de22d8` 测得。[每一次的结果](web/bench/results/2026-12-23-return-visit.json)

平板那一行的测量条件：一台 Galaxy Tab S9，上面的 Chrome 已经编译好，Android 的后台进程数量限制只在 12 月 23 日六种设置中的两种生效（中位数 11.6 与 10.4 秒）。[每一次的结果](tablet/README.zh-CN.md)

Mac 那一行的测量条件：一台 M6 芯片的 Mac；虚拟机从关机状态启动，没有使用保存的状态；虚拟机的磁盘事先设置过（完成设置向导、设好 PIN）；文件已经在 Mac 的缓存里。两种版本交替运行，数字是中位数。我们的第五次因为 Mac 内存不足而不计入；算进去的话，中位数是 2.39 秒。以上数字是由测试工具启动 App 测得。由 macOS 打开（和双击相同）时，到登录画面是 2.78 秒，再次打开到锁屏画面是 0.20 秒（均为 6 次的中位数）。每一次的结果：[冷启动](showcase/results/2026-12-23-mac-start.json)、[App](showcase/results/2026-12-23-mac-app.json)

![再次访问并排比较：本项目 0.31 秒后显示桌面，wasmdroid 1.06 秒后显示手机画面](showcase/browser-race.webp)

实际速度，在同一台电脑上分别运行，两边各取最接近中位数的一次：0.31 秒与 1.06 秒。[完整视频](showcase/browser-race.mp4)

- **两个浏览器项目运行的是不同的系统。** 我们用的是官方桌面版镜像，分辨率 1920x1080、8 个虚拟处理器；wasmdroid 是手机屏幕大小的 LineageOS，4 个虚拟处理器。这些数字只比较保存的系统恢复得有多快。
- **第一个画面就是完整的桌面**，任务栏、图标和日历卡片都在，只有时钟还停在保存的那一刻；出现的速度是 wasmdroid 的 3.4 倍（中位数分别是 314.5 与 1064.5 毫秒）。
- **两边都从头启动系统时，我们的首次访问明显比 wasmdroid 慢**，而且在那之前要先读取一次 Google 的文件。wasmdroid 平常的首次访问，是从它的服务器载入一份已经保存好的手机系统；我们不能提供这种文件，因为里面会包含 Google 的代码。正式的测量数字之后补上，会计时到图标都出现、点击有反应为止。
- 电脑真机上哪些功能可用、分别是怎么确认的，见[电脑手册的现状表](docs/PC.md#現況kano-實機)。

## 工作原理

![示意图：电脑、浏览器、平板三个模块里，哪些来自 Google、哪些是本项目、哪些是其他开源项目、哪些是你的设备原有的](showcase/how-it-works.zh-CN.svg)

- **电脑**：脚本把官方镜像改成可以从 UEFI 启动的镜像，换上适配机型的 vendor 分区，并用你自己的密钥签名。
- **浏览器**：Linux 和一颗 arm64 处理器以 WebAssembly 运行。官方分区不做任何修改，只供读取；画面通过 WebGL 交给你的显卡绘制。
- **Mac**：QEMU 在虚拟机里运行官方分区，属于硬件的部分重新构建；画面通过 Mesa 和 virglrenderer 交给 Metal 绘制。
- **平板**：没有虚拟机。镜像里的程序直接在平板的处理器和内核上运行。

## 安全须知

- **电脑**：写入 U 盘会清空它；要安装到内置硬盘，请看[专门的说明](docs/INSTALL-INTERNAL.md)。更换 Chromebook 的固件有可能让机器无法启动。镜像已移除已知的固件更新程序；[拦截了什么、还有哪些问题没有解决](docs/SAFETY.md)。
- **浏览器**：服务器只响应你自己的电脑（127.0.0.1）。Google 的文件和保存的桌面都放在浏览器的私有存储空间里，不会上传。Android 的 SELinux 保护在这里只记录、不拦截，所以不要在里面输入重要的数据。在桌面上做的更改不会保留。
- **Mac**：虚拟磁盘是普通的文件，密钥由软件保管；Mac 丢失时，保护它的是 FileVault。关闭窗口后暂停的虚拟机最多保留内存 30 分钟，其中包括密钥。[详细说明](mac/README.zh-CN.md#安全与隐私)
- **平板**：不需要 root，也不需要解锁 bootloader。

## 常见问题

**应该先试哪一个？** 先试浏览器，它不会动你的硬盘和固件。电脑模块适合想在真机上真正使用 Googlebook OS 的人。

**我的电脑能用吗？** 我们只实测过一个机型。[其他 x86-64 电脑](docs/PC.md#其他-x86-64-電腦實驗性v02)还处于实验阶段；最旧可以用哪些处理器，见[兼容性说明](docs/COMPATIBILITY.md)。其他机器的反馈对我们帮助最大。

**操作系统是从哪里来的？** 从 Google 自己的下载服务器，直接到你的电脑。这个仓库只有脚本、补丁和文档，没有 Google 的文件。

**浏览器版有网络、声音和键盘吗？** 还没有。鼠标可以用。平板版目前也还没有声音。

**平板 App 什么时候可以下载？** 还没有日期。

## 目录属于哪个模块

<a id="repo-layout"></a>

| 模块 | 目录 |
|---|---|
| 电脑 | `install/`、`base/`、`builder/`、`profiles/`、`tools/`、`tests/`（[各目录的内容](docs/PC.md#repo-結構)） |
| 浏览器 | [`web/`](web/README.zh-CN.md)、`tests/web/` |
| Mac | [`mac/`](mac/README.zh-CN.md)、`tests/mac/` |
| 平板 | [`tablet/`](tablet/README.zh-CN.md)：目前只有说明页，代码还不在这个仓库里 |
| 共用 | `docs/`、`showcase/`（图片与视频，以及生成它们的脚本） |

## 参与贡献

其他机器的测试反馈、错误报告和 merge request 请提交到 [GitLab](https://gitlab.com/aa22396584/googlebook-anywhere)。[GitHub 上的副本](https://github.com/akari-sora/googlebook-anywhere)是只读镜像。请先看[贡献说明（繁体中文）](docs/CONTRIBUTING.md)。

## 许可证

GPL-3.0-or-later，Copyright 2026 ImL1s（[全文](LICENSE)）。例外：`tools/minigbm/` 的部分文件（[清单](docs/PC.md#授權)），以及 `web/` 和 `mac/`，其中衍生自其他项目的文件沿用原项目的许可证（清单：[web](web/LICENSES.md)、[mac](mac/LICENSES.md)）。浏览器模块基于 Pooya Parsa 的 [unkernel](https://github.com/pithings/unkernel) 和 Aditya Salunkhe 的 [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid)。图片中的文字使用 SIL Open Font License 许可的字体绘制。

Googlebook、Android 和 Chrome 是 Google 产品的名称。本项目与 Google 没有关系。
