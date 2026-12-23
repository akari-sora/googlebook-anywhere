# 浏览器模块：在浏览器标签页里运行 Googlebook OS

[English](README.md) · [繁體中文](README.zh-TW.md) · **简体中文** · [日本語](README.ja.md)

用你下载的 recovery 文件，在一个 Chrome 标签页里启动 Google 官方的 Googlebook OS（arm64 版）。这是 [Googlebook Anywhere](../README.zh-CN.md) 的一部分。

![实际速度：恢复保存的桌面，再打开“设置”和“文件”](../showcase/browser-return.webp)

实际速度：再次访问时从保存好的桌面开始（之前已按[下面的说明](#下次直接从启动好的桌面开始)放着等过一次），接着打开“设置”和“文件”。[完整视频（1080p）](../showcase/browser-return.mp4)

> 这不是 Google 的官方项目。仓库里没有任何 Google 的文件：官方镜像由你从 Google 下载，并且只留在你的电脑上。
>
> **Google 对镜像的条款。** Google 的[下载页面](https://developers.google.com/googlebook)写着：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我们的翻译：recovery 镜像文件仅供在你个人的、或由组织管理的 Googlebook 设备上使用；除非设备附带的许可条款明确允许，否则不得反汇编、反编译、进行逆向工程、修改或再分发。）本项目不含任何 Google 的文件，也没有取得 Google 的许可。请自行阅读条款，并判断你是否可以这样使用这个镜像。

## 快速开始

需要准备：

- macOS 或 Linux（用普通用户运行），以及 Chrome。
- git、curl 和 Node.js 24 或更新版本。
- Docker，用来从源代码构建我们自己的三个组件。目前没有任何发布版附带这些文件，所以这一步还不能省略。第一次构建，我们实测用了 26 到 40 分钟。
- 磁盘空间：构建约 15 GB，下载约 9 GB，其中 Google 的 recovery 文件占 7.7 GB。
- 浏览器：另外需要 11 GB 可用磁盘空间，你的镜像文件最多 8 GB，启动好的桌面最多 3 GB；运行时大约需要 4.4 GB 可用内存。如果没有空间保存第二次，就保留第一次保存的桌面。

目前测试过的是：在 Linux（arm64）电脑上构建，以及在 Apple 芯片的 Mac 上用 Chrome 159 打开页面。尚未测试：在 macOS 或 x86-64 电脑上构建，以及在 Linux、Windows 或其他浏览器上打开页面。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build --download-recovery
```

1. 在同一台电脑的 Chrome 中打开它输出的网址。
2. 在页面上选择 recovery 文件。页面只读取一次，之后把需要的部分（3.4 GB）留在浏览器里。
3. 等到画面下方出现**准备好了**。第一次启动在 Apple M6 上大约要 75 秒，完成之前点击不会起作用。
4. 再放着大约两分钟不要操作，只需要这样做一次；以后每次访问，应用都会打开得更快。在终端按 Ctrl-C 即可结束服务器。

![首次访问，10 倍速播放：页面读取 recovery 文件、Android 启动、桌面出现](../showcase/browser-first.webp)

首次访问，10 倍速播放。[完整视频](../showcase/browser-first.mp4)

如果已经有这个文件，用 `--recovery` 代替下载。脚本只校验文件，不会复制：

```sh
web/run.sh --build --recovery <recovery.zip>
```

## 下次直接从启动好的桌面开始

第一次启动只需要一次。桌面准备好之后、你还没有操作之前，页面就会把它保存到浏览器里。之后每次访问，都从这个保存好的桌面开始。

**再放着大约两分钟不要操作，只需要这样做一次。** 这时 Android 还在完成第一次启动的工作。等它做完，页面会再保存一次桌面，以后每次访问，应用都会打开得更快；在那之前，画面下方那行字会请你先等一下。这段时间请让标签页留在最前面，也不要点击桌面：点击后就会停止等待，下次访问再试一次。两分钟是在 Apple M6 上的时间。

![再次访问时的页面：保存的桌面下方有一行字说明更改不会保留，旁边是两个用来删除的按钮](../showcase/browser-saved.zh-CN.webp)

- **在桌面上做的更改不会保留。** 下次访问，还是从同一个保存好的桌面开始。
- 保存的桌面没有加密，只留在这台电脑的这个浏览器里。
- 不想保留的话，取消勾选文件选择框旁边的方框；这样每次访问都从头启动，大约一分钟。
- 画面下方的按钮可以删除保存的桌面，或把你的镜像文件一起删除。
- Chrome 或这个页面更新之后，会再做一次第一次启动，并保存新的桌面。
- 保存的桌面连续两次无法启动，或磁盘太慢而保存不下来时，页面每次都会从头启动，并告诉你原因。点击**再试一次**就会重新开始保留。

## 选项

| 选项 | 作用 |
|---|---|
| `--build` | 在 Docker 容器里从源代码构建内核、图形组件和启动镜像。第二次运行会沿用已经构建好的文件。 |
| `--recovery FILE` | 校验这个文件是不是我们测试用的那一份。 |
| `--download-recovery` | 先从 Google 下载该文件（7.7 GB）。中断后再运行一次就会继续下载。 |
| `--port N` | 使用 8498 以外的端口。 |
| `--check` | 准备并校验所有文件，但不启动服务器。 |

缓存放在 `~/.cache/googlebook-web`，可以用 `GBOS_WEB_CACHE` 更改位置。

## 哪些可用，哪些还不行

| | 状态 |
|---|---|
| 桌面、窗口、任务栏 | 可用 |
| 鼠标与触摸 | 鼠标我们实测过；触摸已实现，尚未测试 |
| 打开应用 | “设置”和“文件”我们实测过。页面第二次保存好之后，点击后 3.7 秒（设置）和 3.6 秒（文件）就能看到完整的窗口；在那之前要 11 到 25 秒 |
| 设置向导 | `run.sh` 输出的网址会跳过它 |
| 网络、声音、键盘 | 还没有 |
| 关闭标签页后的文件和设置 | 不会保留：每次访问都从同一个桌面开始 |

我们实测的条件：recovery build 16560795、Chrome 159、Apple M6 的 Mac。尚未测试：Linux、Windows、其他浏览器和其他处理器。

## 实测结果

| 测量项目 | 本项目 | wasmdroid | 次数 |
|---|---|---|---|
| 再次访问：到第一个画面 | **0.31 秒** | 1.06 秒 | 10 轮，交替运行 |
| 再次访问：到恢复的系统响应一条命令 | **0.54 秒** | 1.45 秒 | 同样这 10 轮 |

![再次访问并排比较：本项目 0.31 秒后显示桌面，wasmdroid 1.06 秒后显示手机画面](../showcase/browser-race.webp)

实际速度，在同一台电脑上分别运行，两边各取最接近中位数的一次：0.31 秒与 1.06 秒。[完整视频](../showcase/browser-race.mp4)

- **两边的系统不同。** 我们用的是官方桌面版镜像，分辨率 1920x1080、8 个虚拟处理器；[wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) 是手机屏幕大小的 LineageOS，4 个虚拟处理器。
- **第一个画面就是完整的桌面**，任务栏、图标和日历卡片都在，只有时钟还停在保存的那一刻；出现的速度是 wasmdroid 的 3.4 倍（中位数分别是 314.5 与 1064.5 毫秒）。
- **两边都从头启动系统时，我们的首次访问明显比 wasmdroid 慢**，而且在那之前要先读取一次 Google 的文件。wasmdroid 平常的首次访问，是从它的服务器载入一份已经保存好的手机系统；我们不能提供这种文件，因为里面会包含 Google 的代码。正式的测量数字之后补上，会计时到图标都出现、点击有反应为止。
- **测量条件**：数字是中位数，在一台 Apple M6 的 Mac 上用无头模式的 Chromium 159 测得；两边的文件都从同一台电脑读取，而且已经在文件缓存里；每 50 毫秒采样一次画面。我们的桌面是页面自己第二次保存的那一份，如上文所述；从第一次保存的桌面开始时，响应命令的时间大约是两倍。版本：commit `6de22d8`。
- **内存**：整个浏览器在最高点，本项目用了 4.4 GB；wasmdroid 在同一天的两组测量（各 10 次）里，介于 3.9 和 4.7 GB 之间；两组的版本和设置都相同，我们还不知道原因。
- **打开应用**是另外测的，数字在上面的状态表：第一个画面出现 1.5 秒后点击一次，没有同时录屏，计时到窗口里最后一次变化为止。第二次保存好之后的时间是中位数，两个应用各 8 次访问，来自四份保存好的桌面、每份 2 次；范围是“设置”3.5 到 4.6 秒、“文件”2.7 到 4.7 秒。在那之前的时间每次差别很大，所以只列出所有访问的范围。页面开头的视频是另外录下的一次访问，花的时间稍长。[每一次的结果](bench/results/2026-12-23-app-times.json)
- 每一次的结果、噪声检查（本项目和自己比）和所用文件的校验值，都在 [`bench/results/`](bench/results/2026-12-23-return-visit.json)。
- 测量规则写在正式测量之前，后来改过一处；规则和那次修改都写在 [`bench/ab.mjs`](bench/ab.mjs) 开头。

## 工作原理

1. `run.sh` 下载或构建开源的部分，按 [`inputs.tsv`](inputs.tsv) 逐一校验 SHA-256，再在 127.0.0.1 上提供页面。
2. 页面从 Google 的文件中解出三个分区（system、system_ext、product），放进浏览器的私有存储空间。内容不做任何修改，只供读取。另外从第四个分区 system_b 保留应用预先编译好的代码，不保留大型 AI 模型文件。
3. [unkernel](https://github.com/pithings/unkernel) 以 WebAssembly 运行 Linux 和一颗 arm64 处理器。我们的小型启动镜像会启动官方分区里 Android 自己的第一个程序。首次访问时，还会用镜像自己的工具编译 SELinux 策略，结果留在浏览器里。
4. 系统中与硬件有关的部分，来自 wasmdroid 发布版附带的 LineageOS 虚拟机镜像。
5. Android 的画面通过 virglrenderer 和 WebGL 2，在你的显卡上绘制。
6. 第一次启动之后，页面会把运行中系统的内存和画面数据写入浏览器的存储空间，等 Android 没有工作要做时再保存一次；下次访问直接载入，不必重新启动。

## 安全与隐私

- 服务器只在 127.0.0.1 上接受连接，不响应其他地址。不会上传任何东西。
- Google 的分区和保存的桌面都放在这个浏览器的私有存储空间里。保存的桌面没有加密。要删除时，点击画面下方的按钮即可。
- Android 的 SELinux 保护在这个模块里只记录、不拦截。不要在里面输入重要的数据。

## 文件与测试

| 路径 | 内容 |
|---|---|
| `run.sh`、`build.sh`、`inputs.tsv` | 启动、从源代码构建，以及所有输入文件和它们的 SHA-256 |
| `page/` | 页面和它的本地服务器 |
| `site/` | 同一个网页，做成可以放在网址上的纯文件，不需要自己的服务器：先运行 `build.sh vendor`，再运行 `build.sh site` |
| `kernel/` | 对 unkernel 和 Linux 的补丁，以及构建脚本 |
| `guest/` | 我们的启动镜像：第一个程序和启动用的文件 |
| `source/` | 构建出的文件所用源代码的清单，以及把它们打包成一个文件的脚本 |
| `bench/` | 上面用到的测量程序、每一次的结果，以及保存功能的测试 |
| `tools/` | 把 vendor 分区排成正确的顺序 |

测试不需要网络、Docker 或浏览器。最后一个会在副本里逐一去掉各项检查，没有测试发现就算失败：

```sh
bash tests/web/run-sh-test.sh
bash tests/web/source-test.sh      # Linux only
node --no-warnings tests/web/page-test.mjs
node --no-warnings tests/web/site-test.mjs
node --no-warnings web/bench/snap-limit-test.mjs
node --no-warnings web/bench/snap-sum-test.mjs
python3 -I tests/web/mutate.py
```

## 许可证与致谢

这个目录有不止一种许可证，对照表在 [LICENSES.md](LICENSES.md)。我们自己写的程序与整个仓库相同，是 GPL-3.0-or-later：页面、`run.sh`、`build.sh`、测速工具，以及启动镜像里我们自己的程序。控制内核与图形组件构建过程的两个脚本是 GPL-2.0-or-later，因为它们属于那两个 GPL-2.0 作品的源代码。衍生自 unkernel、wasmdroid、Linux 和 virglrenderer 的部分沿用原项目的许可证。构建出的内核整体是 GPL-2.0-only。构建出的文件需要附带的声明在 [NOTICES.txt](NOTICES.txt)。`web/build.sh source OUT` 会把这些文件的完整源代码打包成一个约 370 MB 的归档文件，放进文件夹 `OUT`；需要 Docker，以及 `web/` 里没有未提交更改的 git checkout。

这个模块基于 Pooya Parsa 的 [unkernel](https://github.com/pithings/unkernel) 和 Aditya Salunkhe 的 [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid)。没有他们的成果，就没有这个模块。
