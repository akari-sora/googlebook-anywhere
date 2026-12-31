# ![Googlebook Anywhere](showcase/hero.svg)

让 Google 官方的 **Googlebook OS**（Android 17 桌面版），在原本不支持的设备上运行。先到[网站](https://akari-sora.github.io/googlebook-anywhere/zh-CN/)看看。

[English](README.md) · [繁體中文](README.zh-TW.md) · **简体中文** · [日本語](README.ja.md)

[![在浏览器里打开](showcase/button-browser.zh-CN.svg)](https://akari-sora.github.io/gbos-web/) [![安装到电脑](showcase/button-pc.zh-CN.svg)](docs/PC.md#快速開始)

## 四种开始方式

<table>
<tr><td width="40%" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-web-still.webp">![Mac，Chrome 标签页里是 Googlebook OS 的桌面，开着“设置”窗口](showcase/card-web.webp)</picture>

</td><td width="60%" valign="top">

**打开网页**

**新增**。在 Apple M6 的 Mac 上实测

**需要**：电脑上的 Chrome、约 5 GB 可用内存、约 14 GB 磁盘空间（文件 7.7 GB，浏览器里短时间内最多 6 GB）

**还不能用**：联网、声音

**对你的设备**：浏览器以外都不会改变

[怎么打开](web/README.zh-CN.md#快速开始)

</td></tr>
<tr><td width="40%" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-mac-still.webp">![绘制的 Mac mini，App 窗口里是 Googlebook OS 的实际画面，Chrome 开着 iana.org](showcase/card-mac.webp)</picture>

</td><td width="60%" valign="top">

**在 Mac 上运行**

**新增**。在一台 Mac mini M6（macOS 27.0）上实测

**需要**：Apple 芯片的 Mac、macOS 14 或更新版本、约 35 GB 磁盘空间

**对你的设备**：多一个文件夹，不用 sudo。用一个脚本构建 App

[怎么构建](mac/README.zh-CN.md#快速开始)

</td></tr>
<tr><td width="40%" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-app-still.webp">![绘制的 Galaxy Tab S9，屏幕上是 Googlebook 桌面的真机画面，Chrome 开着 iana.org](showcase/card-app.webp)</picture>

</td><td width="60%" valign="top">

**安装 App**

**测试版 0.1.0**。这个安装包目前只在模拟器上跑过；同一份源代码的未公开测试版，在一台 Galaxy Tab S9 上实测过。请不要在里面登录重要的账号

**需要**：一台 Android 平板，8 GB 内存和 11 GB 可用空间

**还不能用**：不接键盘打字

**对你的设备**：多一个 App，不用 root

[怎么安装](tablet/README.zh-CN.md#安装)

</td></tr>
<tr><td width="40%" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-pc-still.webp">![Acer Chromebook Spin 714，从 U 盘启动，屏幕上是设置界面（繁体中文）](showcase/card-pc.webp)</picture>

</td><td width="60%" valign="top">

**安装到电脑**

**已发布 v0.3.8**。之前的版本在一台 Acer Chromebook Spin 714（工程样机）上实测过

**需要**：x86-64 电脑和 U 盘

**对你的设备**：U 盘会被清空，装进内置硬盘时硬盘也会。Spin 714 还要更换固件

**v0.3.8 已修复**：用 v0.2.0 到 v0.3.7 的 `generic-x86`、`rog-ally`、`amd-hx370` 镜像的电脑，整台可能突然死机。正在使用的人请重新构建镜像再更新，只运行 `git pull` 不够。更新之前请经常保存，重要的文件另外留一份在别的地方。[版本说明（繁体中文、英文）](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases/v0.3.8)

[怎么安装（繁体中文）](docs/PC.md#快速開始)

</td></tr>
</table>

设备、浏览器窗口、Mac 的桌面和平板自己的主屏幕是绘制的。上面的 Googlebook OS 画面都是真的：实际的录屏和截图（电脑上显示的是繁体中文）。等待的时间已剪掉，在 Mac 上输入 PIN 的那一段也是。

[![影片，60 秒，没有声音：Googlebook OS 在浏览器标签页、Mac、Android 平板和电脑上打开](showcase/film-poster.zh-CN.webp)](showcase/film.zh-CN.mp4)

[影片，60 秒，没有声音](showcase/film.zh-CN.mp4)。再次访问时，只要文件还在电脑的内存里，浏览器大约 0.3 秒就显示桌面。文件要从磁盘读取时，大约要 0.4 秒（在 Apple M6 上测量）。第一次启动，在没有其他任务的 M6 Mac 上大约需要 70 秒；电脑较慢或正忙时，会更久。

> 这不是 Google 的官方项目。仓库里没有 Google 恢复镜像里的任何文件：系统从 Google 的服务器直接下载到你的电脑。
>
> **Google 对镜像的条款**。Google 的[下载页面](https://developers.google.com/googlebook)写着：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我们的翻译：恢复镜像文件（recovery image）仅供在你个人的、或由组织管理的 Googlebook 设备上使用；除非设备附带的许可条款明确允许，否则不得反汇编、反编译、进行逆向工程、修改或再分发。）同一页还写明，下载和使用这套软件须遵守 [Google 服务条款](https://policies.google.com/terms)和 [Google 隐私权政策](https://policies.google.com/privacy)。本项目不含 Google 恢复镜像里的任何文件，也没有取得 Google 的许可。请自行阅读条款，并判断你是否可以这样使用这个镜像。

## 开始使用

**浏览器**：用 Chrome [打开页面](https://akari-sora.github.io/gbos-web/)，选择 Google 的文件。目前只在 Apple M6 的 Mac 上试过。想自己构建，请看 [web/BUILD.zh-CN.md](web/BUILD.zh-CN.md)。

**Mac**：这会构建 App。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git && cd googlebook-anywhere
mac/setup.sh --download-recovery
```

**电脑**：这会构建 U 盘要用的镜像。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git && cd googlebook-anywhere
install/install.sh --work ~/gbos-work
```

三者各需要一个不同的 Google 文件，7.7 到 7.9 GB。事先要准备什么：[浏览器](web/README.zh-CN.md#快速开始)、[Mac](mac/README.zh-CN.md#快速开始)、[电脑](docs/PC.md#快速開始)。

电脑：[手册（繁体中文）](docs/PC.md) · [下载](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases) · [版本说明](docs/RELEASE-NOTES.md) · [以前的版本](docs/RELEASE-HISTORY.md)

## 速度

| | 本项目 | 比较对象 |
|---|---|---|
| 浏览器：恢复保存的桌面（M6 Mac） | **0.31 秒** | 1.06 秒，[wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) 的手机系统 |
| 浏览器：第一次启动（没有其他任务的 M6 Mac） | **约 70 秒** | 这一项 wasmdroid 明显更快 |
| 平板：Googlebook OS 开机后第一次启动 Chrome（Galaxy Tab S9） | **8.05 秒**；等 Chrome 的消息消失是 **11.5 秒** | 关闭我们的加速设置是 42.3 秒 |
| Mac：从关机到登录画面（M6 Mac，虚拟机 4 GB、1920x1080） | **2.75 秒** | 五项修改全部关闭是 18.06 秒 |

数字都是中位数。测量条件、范围和每一次的结果：[docs/BENCHMARKS.zh-CN.md](docs/BENCHMARKS.zh-CN.md)。

**平板**：这些时间是用较早的测试版本测的，测试版 0.1.0 没有参加这些测试。测试工具在 Googlebook OS 报告开机完成后约 37 秒启动 Chrome，这时系统还在忙着完成自己的启动。打开加速设置时，Googlebook OS 有 24 个后台软件包不会运行；0.1.0 版停用的是 17 个。省下的时间有一部分来自这里：在先前的测试里，单独使用这项设置就让时间大约减半。不靠这一项，其他设置也能让启动快很多。网页完成时，Chrome 有一条因为我们 App 的设置而出现的消息，在打开设置的 12 次启动里都还盖住看得到的最后几行。我们不计算这条消息；如果等到它消失，就是 11.5 秒、3.6 倍速（只舍不入）。

Googlebook OS 报告开机完成 5 分钟后才第一次启动 Chrome，直到网页完成：打开加速设置时，速度是关闭时的 2.6 倍（单组比较为 1.7 到 2.8 倍），关闭时 5.55 秒，打开时 2.08 秒，各 6 次的中位数，使用同一个测试版本。这时系统已经先在后台启动过 Chrome，12 次都是如此。这些时间不能和本页其他启动时间相比。

## 工作原理

![示意图：电脑、浏览器、Mac、平板四个模块里，哪些来自 Google、哪些是本项目、哪些是其他开源项目、哪些是你的设备原有的](showcase/how-it-works.zh-CN.svg)

- **电脑**：脚本把 Google 的镜像改成你的机型能启动的版本，并用你自己的密钥签名。
- **浏览器**：Linux 和一颗 arm64 处理器以 WebAssembly 运行，画面通过 WebGL 由你的显卡绘制。
- **Mac**：虚拟机运行 Google 的分区，只有对应硬件的那一个重新构建；画面由 Mac 的图形芯片绘制。
- **平板**：没有虚拟机，程序直接在平板的处理器上运行。

## 安全须知

- **电脑**：写入 U 盘会清空它；更换固件有可能让 Chromebook 变砖。[安全说明（繁体中文）](docs/SAFETY.md)
- **浏览器**：不会上传任何东西，做过的更改也不会保留。[安全与隐私](web/README.zh-CN.md#安全与隐私)
- **浏览器**：Android 的 SELinux 保护在这里已启用，但启动时的验证不起作用，请不要输入重要的数据。
- **Mac**：虚拟磁盘是普通的文件，密钥由软件保管；Mac 丢失时，保护它的是 FileVault。[详细说明](mac/README.zh-CN.md#安全与隐私)
- **平板**：不需要 root，也不需要解锁 bootloader。
- **平板**：请当作里面的各个 App 之间没有隔离，不要登录重要的账号。[详细说明](tablet/README.zh-CN.md#密钥和密码)

<a id="repo-layout"></a>
## 参与贡献

最需要的是其他机器的测试反馈。请从[参与贡献（繁体中文）](docs/CONTRIBUTING.md)和里面的[适合入门的工作](docs/CONTRIBUTING.md#適合入門的工作)开始。Issue 和 merge request 请提交到 [GitLab](https://gitlab.com/aa22396584/googlebook-anywhere)；[GitHub](https://github.com/akari-sora/googlebook-anywhere) 是只读镜像。最近改了什么：[CHANGELOG.md](CHANGELOG.md)。

## 许可证与致谢

GPL-3.0-or-later，Copyright 2026 ImL1s（[全文](LICENSE)）；例外见 [`tools/minigbm/`](docs/PC.md#授權)、[`web/`](web/LICENSES.md) 和 [`mac/`](mac/LICENSES.md)。浏览器模块基于 Pooya Parsa 的 [unkernel](https://github.com/pithings/unkernel) 和 Aditya Salunkhe 的 [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid)，Mac 模块基于 Skylar Taylor-Barrick 的 [gbos-vm](https://github.com/skylartaylor/gbos-vm)。

Googlebook、Android 和 Chrome 是 Google 产品的名称。本项目与 Google 没有关系。
