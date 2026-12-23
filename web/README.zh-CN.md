# 浏览器模块：在浏览器标签页里运行 Googlebook OS

[English](README.md) · [繁體中文](README.zh-TW.md) · **简体中文** · [日本語](README.ja.md)

用你下载的 recovery 文件，在一个 Chrome 标签页里启动 Google 官方的 Googlebook OS（arm64 版）。这是 [Googlebook Anywhere](../README.zh-CN.md) 的一部分。

[![实际速度：恢复保存的桌面，再打开“设置”和“文件”](../showcase/browser-return.webp)](../showcase/browser-return.mp4)

再次访问，实际速度。[视频（1080p）](../showcase/browser-return.mp4)

> 这不是 Google 的官方项目。仓库里没有任何 Google 的文件：官方镜像由你从 Google 下载，并且只留在你的电脑上。
>
> **Google 对镜像的条款。** Google 的[下载页面](https://developers.google.com/googlebook)写着：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我们的翻译：recovery 镜像文件仅供在你个人的、或由组织管理的 Googlebook 设备上使用；除非设备附带的许可条款明确允许，否则不得反汇编、反编译、进行逆向工程、修改或再分发。）本项目不含任何 Google 的文件，也没有取得 Google 的许可。请自行阅读条款，并判断你是否可以这样使用这个镜像。

## 快速开始

需要 macOS 或 Linux、Chrome、git、curl、Node.js 24 或更新版本，以及 Docker。可用磁盘空间：构建 15 GB、下载 9 GB、浏览器 11 GB。第一次构建，我们实测用了 26 到 40 分钟。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build --download-recovery
```

1. 在同一台电脑的 Chrome 中打开它输出的网址。
2. 在页面上选择 recovery 文件，页面只读取一次。
3. 等到画面下方出现**准备好了**，在 Apple M6 上大约要 75 秒。完成之前，点击不会起作用。
4. 再放着大约两分钟不要操作，[只需要这样做一次](#再次访问)。以后每次访问，应用都会打开得更快。

在终端按 Ctrl-C 即可结束服务器。如果已经有 recovery 文件，用它代替下载：

```sh
web/run.sh --build --recovery <recovery.zip>
```

[![首次访问，10 倍速播放：页面读取 recovery 文件、Android 启动、桌面出现](../showcase/browser-first.webp)](../showcase/browser-first.mp4)

首次访问，10 倍速播放。[视频](../showcase/browser-first.mp4)

## 哪些可用，哪些还不行

| | 状态 |
|---|---|
| 桌面、窗口、任务栏 | 可用 |
| 鼠标 | 可用 |
| 触摸 | 已实现，尚未测试 |
| “设置”和“文件” | 第二次保存好之后，3.7 秒和 3.6 秒就能打开；在那之前要 11 到 25 秒 |
| 网络、声音、键盘 | 还没有 |
| 设置向导 | `run.sh` 输出的网址会跳过它 |
| 关闭标签页后的文件和设置 | 不会保留 |

- **我们实测过**：在 Apple M6 的 Mac 上用 Chrome 159 打开页面、在 Linux（arm64）电脑上构建，recovery build 是 16560795。
- **尚未测试**：在 Linux、Windows、其他浏览器或其他处理器上打开页面，以及在 macOS 或 x86-64 电脑上构建。

## 速度

再次访问时，保存的桌面 **0.31 秒**就回到画面上，**0.54 秒**就能响应命令；这是从第二次保存的桌面开始，在 Apple M6 上测得。运行手机系统的 [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid)，我们测到的是 1.06 秒和 1.45 秒。我们的首次访问明显比 wasmdroid 慢。所有条件和每一次的结果：[docs/BENCHMARKS.zh-CN.md](../docs/BENCHMARKS.zh-CN.md#浏览器)。

## 再次访问

第一次启动只需要一次。桌面启动好之后、你还没有操作之前，页面就会把它保存到浏览器里，之后每次访问都从那里开始。

![再次访问时的页面：保存的桌面下方有一行字说明更改不会保留，旁边是两个用来删除的按钮](../showcase/browser-saved.zh-CN.webp)

**第二次保存。** 第一次启动之后，Android 还有工作要完成。等它做完，页面会再保存一次，之后应用就会打开得更快。画面下方那行字会请你等一下，在 Apple M6 上大约两分钟。这段时间请让标签页留在最前面，也不要点击桌面；点击后就会停止等待，下次访问再试一次。

- **在桌面上做的更改不会保留。** 下次访问，还是从同一个保存好的桌面开始。
- 保存的桌面没有加密，只留在这台电脑的这个浏览器里。
- 不想保留的话，取消勾选文件选择框旁边的方框；这样每次访问都要花大约一分钟启动。
- 画面下方的按钮可以删除保存的桌面，或把你的镜像文件一起删除。
- Chrome 或这个页面更新之后，会再做一次第一次启动。
- 保存的桌面连续两次无法启动，或磁盘太慢而保存不下来时，页面会告诉你，并且不再保存。点击**再试一次**就会重新开始保存。

## 选项

| 选项 | 作用 |
|---|---|
| `--build` | 在 Docker 容器里从源代码构建内核、图形组件和启动镜像。第二次运行会沿用已经构建好的文件。 |
| `--recovery FILE` | 校验这个文件是不是我们测试用的那一份。 |
| `--download-recovery` | 先从 Google 下载该文件（7.7 GB）。中断后再运行一次就会继续下载。 |
| `--port N` | 使用 8498 以外的端口。 |
| `--check` | 准备并校验所有文件，但不启动服务器。 |

缓存放在 `~/.cache/googlebook-web`，可以用 `GBOS_WEB_CACHE` 更改位置。

## 磁盘空间与内存

- **构建**：约 15 GB。我们自己的三个组件还没有放进任何发布版，所以要用 Docker 从源代码构建。
- **下载**：约 9 GB，其中 Google 的 recovery 文件占 7.7 GB。用 `--recovery` 指定的文件只会校验，不会复制。
- **浏览器**：11 GB，你的镜像文件最多 8 GB，启动好的桌面最多 3 GB。页面只保留镜像里需要的 3.4 GB。没有空间保存第二次时，就保留第一次保存的桌面。
- **内存**：大约需要 4.4 GB 可用内存。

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
| `kernel/` | 对 unkernel 和 Linux 的补丁，以及构建脚本 |
| `guest/` | 我们的启动镜像：第一个程序和启动用的文件 |
| `source/` | 构建出的文件所用源代码的清单，以及把它们打包成一个文件的脚本 |
| `bench/` | 测量程序、每一次的结果，以及保存功能的测试 |
| `tools/` | 把 vendor 分区排成正确的顺序 |

测试不需要网络、Docker 或浏览器。最后一个会在副本里逐一去掉各项检查，没有测试发现就算失败：

```sh
bash tests/web/run-sh-test.sh
bash tests/web/source-test.sh      # Linux only
node --no-warnings tests/web/page-test.mjs
node --no-warnings web/bench/snap-limit-test.mjs
node --no-warnings web/bench/snap-sum-test.mjs
python3 -I tests/web/mutate.py
```

## 许可证与致谢

这个目录有不止一种许可证，对照表在 [LICENSES.md](LICENSES.md)。我们自己写的程序与整个仓库相同，是 GPL-3.0-or-later：页面、`run.sh`、`build.sh`、测速工具，以及启动镜像里我们自己的程序。控制内核与图形组件构建过程的两个脚本是 GPL-2.0-or-later，因为它们属于那两个 GPL-2.0 作品的源代码。衍生自 unkernel、wasmdroid、Linux 和 virglrenderer 的部分沿用原项目的许可证。构建出的内核整体是 GPL-2.0-only。构建出的文件需要附带的声明在 [NOTICES.txt](NOTICES.txt)。`web/build.sh source OUT` 会把这些文件的完整源代码打包成一个约 370 MB 的归档文件，放进文件夹 `OUT`；需要 Docker，以及 `web/` 里没有未提交更改的 git checkout。

这个模块基于 Pooya Parsa 的 [unkernel](https://github.com/pithings/unkernel) 和 Aditya Salunkhe 的 [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid)。没有他们的成果，就没有这个模块。
