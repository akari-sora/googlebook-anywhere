# Mac 模块：在 Mac 的窗口里运行 Googlebook OS

[English](README.md) · [繁體中文](README.zh-TW.md) · **简体中文** · [日本語](README.ja.md)

用你下载的 recovery 文件，在 Apple 芯片 Mac 的虚拟机里运行 Google 官方的 Googlebook OS（arm64 版）。这是 [Googlebook Anywhere](../README.zh-CN.md) 的一部分。

![虚拟机里的 Googlebook OS 桌面，开着“设置”和“文件”，没有登录任何账号](../showcase/module-mac.webp)

> 这不是 Google 的官方项目。仓库里没有 Google 恢复镜像里的任何文件：系统从 Google 的服务器直接下载到你的电脑。
>
> **Google 对镜像的条款**。Google 的[下载页面](https://developers.google.com/googlebook)写着：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我们的翻译：recovery 镜像文件仅供在你个人的、或由组织管理的 Googlebook 设备上使用；除非设备附带的许可条款明确允许，否则不得反汇编、反编译、进行逆向工程、修改或再分发。）同一页还写明，下载和使用这套软件须遵守 [Google 服务条款](https://policies.google.com/terms)和 [Google 隐私权政策](https://policies.google.com/privacy)。本项目不含 Google 恢复镜像里的任何文件，也没有取得 Google 的许可。请自行阅读条款，并判断你是否可以这样使用这个镜像。

**这个模块建立在 Skylar Taylor-Barrick 的 [gbos-vm](https://github.com/skylartaylor/gbos-vm) 之上**。那是一个独立的项目，在这个模块出现之前就已经能在 Mac 上运行 Googlebook OS。这里用了它的镜像构建工具、图形路径和 App 的基础。我们做的是：更快的启动、关闭窗口后让虚拟机待命、支持当前的 recovery 版本，以及不需要 Homebrew、每个下载都会校验的构建流程。

## 快速开始

需要准备：

- 一台 Apple 芯片的 Mac。我们用 24 GB 内存的机器运行；虚拟机默认占用 4 GB。
- macOS 14 或更新版本。**以 macOS 14 及以上为目标构建，但目前只在 macOS 27.0（M6）上使用过。** 在 M5 Ultra（macOS 27.2.1）上只启动过一次，用来测试网络。 我们的程序用到的组件最高只要求 macOS 14。UTM.app 另外带有一个给 Windows 游戏用的库（D3DMetal），要求 15.4；在我们检查的那次运行中没有加载它。
- Apple 的 Command Line Tools：`xcode-select --install`。不需要 Homebrew，也不用 sudo。
- 约 35 GB 可用磁盘空间。下载量约 10.4 GB，其中 Google 的 recovery 文件占 7.9 GB。
- Google 的 Android 工具：`setup.sh` 会下载 Android NDK 和 adb。请先阅读适用于它们的 [Android SDK 许可协议](https://developer.android.com/studio/terms)。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
mac/setup.sh --check
mac/setup.sh --download-recovery
```

最后一行会用 Google 的文件和开源组件，在你的 Mac 上构建 App 和它的磁盘。其中 QEMU（含它的库）和 Cuttlefish 的组件是现成的（[工作原理](#工作原理)）。我们在 M5 Ultra 上用了 8 到 12 分钟，包含下载；较小的 Mac 或较慢的网络会更久。完成后会输出打开 App 的命令：

```sh
open "$HOME/googlebook-mac/gbos-vm/work/host/Googlebook VM.app"
```

第一次启动到 Android 设置画面出现用了 14 秒（M6，n=3，较早版本的 App），因为虚拟硬盘和程序对这台 Mac 都是新的。之后的启动比较快，见下方实测结果。如果你已经有 Google 的 build 17068098 文件，可以用它代替下载。脚本只会读取它。浏览器版和电脑版用的是另外的文件，`setup.sh` 不接受：

```sh
mac/setup.sh --recovery <recovery.zip>
```

| 选项 | 作用 |
|---|---|
| `--check` | 说明这台 Mac 还缺什么。不下载任何东西。 |
| `--recovery FILE` | 使用你手上的 Google `recovery.zip`。 |
| `--download-recovery` | 从 Google 读取同一个文件，只保存需要的部分。 |
| `GBOS_MAC_ROOT=DIR` | 改用 `~/googlebook-mac` 以外的文件夹：必须是新的或空的，路径最长 43 个字节。所有内容都在里面构建和保存。 |
| `GBOS_JOBS=N` | 同时编译的任务数，默认 8。 |

中断之后再运行一次，就会从停下的地方继续。`git pull` 之后也请再运行一次 `mac/setup.sh`：它会重新构建有变动的部分，以及用到这些部分的东西。你自己的虚拟磁盘只会创建一次，不会被替换，所以里面的 Android 会保持原来的版本；如果新构建的更新，`setup.sh` 会告诉你。你的虚拟磁盘就是文件夹 `gbos-vm/work/image`。要备份时，先把虚拟机关机，再把这个文件夹复制到 `googlebook-mac` 以外的地方，因为 `setup.sh` 重新构建之前会清掉里面的其他文件夹。要全部删除时，先把虚拟机关机，再删除文件夹。App 的设置由 macOS 保存，用 `defaults delete local.googlebook.viewer` 删除。

## 日常使用

- **关闭窗口**时，如果 Android 有 PIN 或密码就会先锁定，然后暂停虚拟机。再打开 App，约 0.2 秒就回来。虚拟机会保留 30 分钟，或到 macOS 内存不足为止；之后 Android 会正常关机。在那之前它会一直占用内存。设置里可以关掉这个功能。
- **Mac 进入睡眠**时，会先暂停虚拟机。Mac 唤醒后，虚拟机会继续运行并重新对时；窗口已经关闭的话，就保持暂停。目前只用模拟的 macOS 通知测试过，还没有在真的睡眠过的 Mac 上试过。
- **Android 的屏幕变暗**时，它的处理器会保持唤醒，这样键盘和鼠标才能唤醒屏幕。还没有人反馈在运行中的虚拟机里测试过，也没有测量这样会多用多少电。
- App 菜单的 **Shut Down and Quit** 会立刻将 Android 关机。
- **鼠标**：点击一下就会锁进窗口，按 Control-Option 释放。Mac 和 Android 不共用剪贴板。
- **按键**：Command 在 Android 里是它自己的功能键，Command-C 会打开日历。在 Android 里复制和粘贴，请用 Control-C 和 Control-V。
- **窗口**：形状和虚拟机的屏幕相同。Settings > Resolution 从下一次启动开始生效。
- **本地网络**：Android 进行设置时，macOS 会询问是否允许“Googlebook VM”查找本地网络上的设备。**不回答也能上网**，由路由器提供 DNS 时（多数家庭是这样）也一样：在使用路由器当 DNS 的 Mac 上（M5 Ultra，macOS 27.2.1），询问还开着的时候，查询域名和打开网页 3 次全部成功；我们的 M6 使用互联网上的 DNS 服务器，也一切正常。[Apple 的说明文档也写了 DNS 的这个例外](https://developer.apple.com/documentation/technotes/tn3179-understanding-local-network-privacy)。这段时间连不到家里网络上的其他设备（两台 Mac 共 12 次尝试，成功 0 次）。**没有测试**：点“允许”或“不允许”之后的情况。点了“允许”，请当作每个 Android 应用都连得到你家里网络上的设备。之后可以在“系统设置 > 隐私与安全性 > 本地网络”更改。
- **启动失败时**：如果内核模块没有加载，App 会说明，并改用 Android 原本较慢的方式再启动一次。如果又提前结束，就不会再试。屏幕会出现“Googlebook VM couldn't start”消息，写明原因和日志的路径，点 OK 后 App 就退出。第二次启动如果卡住，4 分钟后也会这样结束。日志是 `~/googlebook-mac/gbos-vm/work/logs/` 下最新文件夹里的 `serial.log`。那是 Android 自己的启动日志，转给别人之前请先看过。

## 哪些可用，哪些还不行

| | 状态 |
|---|---|
| 设置向导、PIN、桌面、窗口、应用 | 可用。没有登录账号时，桌面上 Google Tips App 的小组件过了 5 分钟仍在转圈，原因不明 |
| 图形 | OpenGL ES 和 Vulkan，由 Mac 的图形芯片处理。最高每秒 60 帧。少数 WebGL 页面可能选错颜色（flat shading） |
| 视频 | 把视频当成纹理来画的 App 不会再自己退出，例如 Magic Pointer 的第一页。那一页由 YeiSimon 在 M5 的 Mac 上手动确认过（[pull request 1](https://github.com/akari-sora/googlebook-anywhere/pull/1)），我们自己还没试过。按我们的计算，宽 720 像素的视频（手机竖拍常见的尺寸）还是不能这样画 |
| 声音、网络、键盘、鼠标 | 可用。没有测试麦克风 |
| 蓝牙 | 只有虚拟的无线电，而且要装了 Android 模拟器才有。不能配对真实的设备 |
| 密钥存储 | 以软件处理。没有安全芯片，所以 Android 里的任何东西都不能依赖硬件安全，虽然 Android 自己把这种存储方式称为“可信执行环境”（trusted environment） |
| 全屏 | 可用。虚拟机的屏幕形状和 Mac 不同时，两侧或上下会有黑边 |
| 设置 > 电池 | 显示“Charging to 90%”，因为虚拟机报告自己接着底座供电。它没有电池 |
| 相机、指纹、传感器 | 没有 |
| 把 App 拿到另一台 Mac | 请在那台上重新构建。App 没有 Apple 开发者签名。在自己的 Mac 上构建的可以正常打开；如果带有“从网络下载”的标记，macOS 不会打开它，会说 Apple 无法验证这个 App，只提供“完成”和“移到废纸篓” |

尚未测试或测量：M6 加 macOS 27.0 以外的任何 Mac（在 M5 Ultra 上启动的那一次除外）、Mac 重启后的第一次启动、Mac 真的进入睡眠（不论虚拟机正在运行或已经暂停），以及在比 M5 Ultra 小的机器上构建。暂停一小时的测试成功过一次，用的是较旧的镜像。

## 实测结果

| 测量项目 | 这个项目 | 关闭我们的修改 | 次数 |
|---|---|---|---|
| 从关机状态启动：从打开 App 到登录画面 | **2.75 秒**（2.73 到 2.84） | 18.06 秒（17.91 到 18.30） | 5 次与 5 次 |
| 虚拟机暂停时打开 App：到锁屏画面 | **0.20 秒**（0.18 到 0.21） | 0.20 秒：这些修改只影响启动 | 5 次与 5 次 |
| 同上，暂停 45 秒之后，以及 10 分钟之后 | 0.19 秒与 0.18 秒 | 未测量 | 5 次与 1 次 |
| 接着从输入 PIN 到桌面 | 0.72 秒（0.52 到 0.73） | 未测量 | 5 次 |

- **条件**：2026 年 12 月 23 日，一台 Mac mini M6（24 GB 内存、macOS 27.0）。App 就是 `setup.sh` 构建出来的那一个，用它自己的默认值：4 GB 内存、6 个处理器、Mac 的分辨率（1920x1080）。App 在一台 M5 Ultra 上构建，再复制到 M6；它的磁盘是在 M6 上制作的，系统文件的哈希值相同。由 macOS 打开 App，和双击相同。数字是中位数，括号里是范围。这里的启动是真正从关机开始，没有使用保存的状态。磁盘事先设置过（完成设置、设好 PIN），再用同样的设置启动过三次，文件已经在 Mac 的缓存里。两种版本交替运行：同一个 App，差别只在下面五个开关。如果某一次运行期间 macOS 压缩或解压超过 100 MiB 内存，那一次就不计入；这次一次都没有发生。
- **在这些测量之后**，App 又改了一次：和 Command 一起按的键，以及 macOS 本地网络询问里的说明文字。再测一次：刚复制过去的 App 第一次启动 5.70 秒，之后 2.70 到 2.75 秒（n=3）；再次打开 0.19 到 0.22 秒（n=4）。有一轮按照上面的规则不计入。
- **较早版本的 App** 测得的有：最后两行（由测试工具启动，虚拟机有 6 GB 内存、1280x800 的屏幕）、上面提到的第一次启动，以及下面两点里的时间。之后我们移除了一个剪贴板端口、一个节省内存的选项和软件安全芯片，也改了窗口，以及失败后的第二次启动。用同样的工具和设置，现在的版本从关机启动是 2.39 秒（2.34 到 2.40 秒，n=4，另有一次按上面的标准不计入）；当时是 2.38 秒对 17.76 秒（n=4 与 5）。
- “**登录画面**”是指画面从那一帧开始就不再改变，只有最上方显示时钟的那一行例外：在三次有录像的启动里，那一行晚了 0.3 到 0.4 秒才完整出现。时间依据的是 App 自己对每一帧的记录（[`bench/visible.py`](bench/visible.py)）。对 Mac 屏幕连续拍照的结果，都在那之后 0.2 秒以内出现。
- **再次打开后**，最先看到的是关闭窗口当时的锁定画面。Android 自己画的下一帧（时间已更新）在打开后 1.17 秒出现（0.20 至 1.19，n=6）。
- 每一次的结果：[App 的默认值，以及每项修改单独的影响](../showcase/results/2026-12-23-mac-default-settings.json)；较早版本的[启动](../showcase/results/2026-12-23-mac-start.json)，以及[暂停和检查](../showcase/results/2026-12-23-mac-app.json)。

## 为什么启动更快

18.06 秒里，大部分都在等虚拟机没有的东西。每项修改都有开关可以还原；“花费”是只关掉那一项时，启动多花的时间（各 n=3）。有些等待是同时进行的：五项加起来是 17.4 秒，五项一起则省下 15.3 秒。

| 原因 | 花费 | 还原 |
|---|---|---|
| Android 在等一颗不存在的安全芯片 | 9.9 秒 | `GB_HVF_TPM0_PLACEHOLDER=0` |
| 系统已经准备好了，开机动画还要播完 | 3.8 秒 | `GB_HVF_NO_BOOTANIM=0` |
| Android 会等每一块比它更早存在的 USB 声卡 | 2.2 秒 | `GB_HVF_SOUND_BUS=0` |
| 太晚报告接了电源，Android 播放插上充电器的动画 | 1.3 秒 | `GB_HVF_EARLY_POWER=0` |
| Android 在等 111 个内核模块、六项磁盘设置和键盘 | 0.2 秒 | `GB_HVF_FAST_INIT=0` |

替代品只是一个空的文件夹，放在芯片原本该在的位置，唯一的作用是结束等待。想使用它的程序还是会得到错误，只是错误信息不同。不论有没有它，密钥都由软件保管。内核模块现在和其他工作同时加载，全部就绪之后 Android 才会打开你的数据。如果 10 秒内没有加载，虚拟机会在碰到你的数据之前停下来。

## 工作原理

1. `setup.sh` 获取开源的部分，并按照 [`inputs.tsv`](inputs.tsv) 校验每个文件的 SHA-256。它把 Google 的文件读过一次，原样留下虚拟机需要的分区。
2. 属于硬件的那个分区会为虚拟机重新构建：显示、声音、蓝牙和密钥存储来自 Android 自己的虚拟设备 Cuttlefish，取自 Android 公开构建页面的 build 16373615。如果 Google 移除那个 build，在这个项目换用另一个之前，`setup.sh` 就无法完成。
3. [UTM](https://github.com/utmapp/UTM) 的 QEMU 通过 Apple 的 Hypervisor 运行虚拟机。虚拟机里的 Mesa 和 Mac 上的 virglrenderer 把图形交给 Metal。
4. App 负责显示画面，以及启动和暂停虚拟机。

最后，`setup.sh` 会用哈希值比对构建出来的镜像和我们测试过的是否相同。

## 安全与隐私

- **虚拟磁盘是普通的文件。** Android 会加密自己的数据，但保管密钥的是同一台虚拟机里的程序，不是芯片。拿到这个文件的人有可能猜出短的 PIN。请开启 FileVault：Mac 丢失时，真正保护虚拟机的是它。
- **暂停中的虚拟机会保留它的内存**，包括存储空间的密钥，即使屏幕已经锁定。macOS 会加密换出到磁盘的内容。
- 每次安装都会生成自己的调试密钥（adb），并把公开的那一半放进自己的镜像。没有任何端口通往虚拟机里面，除非你用 `--adb-port` 启动 `gbos-run`，而那也只在 127.0.0.1 上监听。
- **往外的路是开着的。** 能上网的 Android 应用都可以通过地址 10.0.2.2，连到在你的 Mac 自己的 127.0.0.1 上监听的程序；macOS 不会为此询问。家里网络上的设备则取决于本地网络的那个询问（见上文）。如果你的 Mac 用路由器当 DNS，路由器不受这个询问限制：询问还开着的时候，Android 就能连上它的设置页面。
- 如果装了 Android 模拟器，虚拟蓝牙只会在 Mac 自己的本机地址（loopback）上监听（用它的 1.0.29 版看到的），没有密码；Mac 上的其他程序，或 Android 里的应用，都有可能加入。不想要的话，请在 App 的设置里关掉蓝牙。
- 重新构建的分区没有 Google 的签名，所以虚拟机启动时没有 Android 的启动验证（verified boot）。
- Google 的文件、由它做出的镜像和 App 都留在你的 Mac 上。请不要转给别人。

## 文件与测试

| 路径 | 内容 |
|---|---|
| `setup.sh`、`inputs.tsv` | 构建脚本，以及所有下载项目和 SHA-256 的清单 |
| `build/` | 工具、源代码、Mac 端和 Android 端 |
| `disk/` | 读取 Google 的文件，构建硬件分区和磁盘；`reset-disk.py` 可以恢复成出厂状态 |
| `host/` | App、运行程序，以及 QEMU 的启动程序 |
| `patches/` | 我们对 gbos-vm、virglrenderer、Mesa 和 CocoaSpice 的修改 |
| `bench/` | 上面的时间是怎么测的 |

这些测试不需要网络、Google 的文件或虚拟机。最后一个会在副本里逐一拿掉检查，如果没有测试发现就算失败：

```sh
bash tests/mac/setup-test.sh
bash tests/mac/run-test.sh          # 需要 Apple 的 Command Line Tools
python3 -I tests/mac/disk-test.py
python3 -I tests/mac/window-test.py # 也需要 Command Line Tools
python3 -I tests/mac/mutate.py
```

`tests/mac/guest-yv12-test.sh` 不在其中：它在已经启动的虚拟机里运行，检查四种尺寸的视频画面颜色对不对。预计 720x1280 不会通过。

## 许可证与致谢

衍生自 gbos-vm 的部分和 gbos-vm 一样是 MIT；我们自己的脚本和整个仓库相同，是 GPL-3.0-or-later。对照表在 [LICENSES.md](LICENSES.md)，也列出在你的 Mac 上构建的每个部分的来源和许可证。

感谢 [gbos-vm](https://github.com/skylartaylor/gbos-vm)，以及 [UTM](https://github.com/utmapp/UTM) 和它的 QEMU、virglrenderer、CocoaSpice 版本，还有 [Mesa](https://mesa3d.org)、[MoltenVK](https://github.com/KhronosGroup/MoltenVK)、[QEMU](https://www.qemu.org) 和 Android Cuttlefish 团队。
