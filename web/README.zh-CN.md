# 在浏览器标签页里打开 Googlebook OS

[English](README.md) · [繁體中文](README.zh-TW.md) · **简体中文** · [日本語](README.ja.md)

[![在浏览器里打开](../showcase/button-browser.zh-CN.svg)](https://akari-sora.github.io/gbos-web/)

目前只在 Apple M6 的 Mac 上试过。

用你从 Google 下载的恢复镜像文件（recovery），在一个 Chrome 标签页里启动 Google 官方的 Googlebook OS（arm64 版）。不用安装，也不用构建。这是 [Googlebook Anywhere](../README.zh-CN.md) 的一部分。目前还不能联网，也没有声音。

[![浏览器标签页里的桌面，开着“设置”窗口](../showcase/way-web.zh-CN.webp)](../showcase/way-web.zh-CN.mp4)

## 快速开始

需要一台电脑和 Chrome、大约 5 GB 可用内存，以及可用磁盘空间：文件 7.7 GB；浏览器短时间内最多 6 GB，之后是 4.7 GB。

1. **从 Google 下载系统文件**。一个文件，[recovery.zip](https://dl.google.com/device/recovery/quartz-user/16560795/recovery.zip)，7.7 GB，直接从 Google 下载。Google 的服务器不让其他网页读取它，我们也不分发它，所以要由你自己下载一次。请先读过 [Google 的条款](https://developers.google.com/googlebook)。
2. **在页面上选择文件**。页面只读取一次。请用普通窗口，不要用无痕窗口。
3. **等 1 到 3 分钟，只有第一次**。只有这个页面的某些更新之后，才要再做一次。第一次启动，在没有其他任务的 M6 Mac 上大约需要 70 秒；电脑较慢或正忙时，会更久。这段时间可以去看别的标签页，准备好时，这个标签页的标题会告诉你。画面下方出现**准备好了**之后，点击才会起作用。[再次访问](#再次访问)时，只要文件还在电脑的内存里，0.3 秒就能看到桌面。文件要从磁盘读时，会久一点。

> 这不是 Google 的官方项目。仓库和页面里都没有 Google 恢复镜像里的文件：镜像由你从 Google 下载，并且只留在你的电脑上。
>
> <a id="google-terms"></a>**Google 对镜像的条款**。Google 的[下载页面](https://developers.google.com/googlebook)写着：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我们的翻译：恢复镜像文件（recovery image）仅供在你个人的、或由组织管理的 Googlebook 设备上使用；除非设备附带的许可条款明确允许，否则不得反汇编、反编译、进行逆向工程、修改或再分发。）同一页还写明，下载和使用这套软件须遵守 [Google 服务条款](https://policies.google.com/terms)和 [Google 隐私权政策](https://policies.google.com/privacy)。本项目不含 Google 恢复镜像里的任何文件，也没有取得 Google 的许可。请自行阅读条款，并判断你是否可以这样使用这个镜像。

## 哪些可用，哪些还不行

| | 状态 |
|---|---|
| 桌面、窗口、任务栏 | 可用 |
| 鼠标 | 可用 |
| 触摸 | 已实现，尚未测试 |
| “设置”和“文件” | [第二次保存](#second-save)好之后，点下去大约 5 秒看到内容；在那之前是 14.0 秒（中位数；13.3 到 15.1 秒） |
| 键盘 | 可用，一律以美式键盘为准；还不能输入中文或日文 |
| 网络、声音 | 还没有 |
| 设置向导 | 会跳过 |
| 关闭标签页后的文件和设置 | 不会保留 |

- **我们实测过**：在 Apple M6 的 Mac 上用 Chrome 159 打开页面，页面由同一台电脑提供，recovery build 是 16560795。
- **尚未测试**：在 Linux、Windows、其他浏览器或其他处理器上打开页面。
- **如果出现 Android 的登录画面**（“User”、“Use as guest”），表示它的图形服务停止后又自己恢复了。点一下 **User**，就会回到桌面。
- **Android 启动时有两种少见的问题**，原因都还不清楚：Android 停住不动，或是它的一个系统服务（apexd）停止，启动因此中断。页面会自己重新启动 Android：前一种是三分钟没有进展之后，后一种是立刻。这时画面下方会写：上一次启动没有成功，正在从头再启动一次。
- **换成新版本的页面时，空间已经满了**：如果这时浏览器的存储空间完全满了，页面会删除新版本不能用的旧桌面，自己准备新的桌面，并说明旧的桌面不能再用。如果空间还是不够，或是新版本还能用那个桌面，页面就会停下来，并告诉你空间已满。请先在磁盘上腾出空间，再重新打开这个页面。这是在限制浏览器存储空间的情况下测试的，还没有用真的满了的磁盘试过。

## 速度

[![实际速度：恢复保存的桌面，再打开“设置”和“文件”](../showcase/browser-return.webp)](../showcase/browser-return.mp4)

再次访问，实际速度。[视频（1080p）](../showcase/browser-return.mp4)

再次访问时，保存的桌面 **0.31 秒**就回到画面上，**0.54 秒**就能响应命令；这是从第二次保存的桌面开始，在 Apple M6 上测得，页面由同一台电脑提供，文件还在内存里。运行手机系统的 [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid)，我们测到的是 1.06 秒和 1.45 秒。我们的首次访问明显比 wasmdroid 慢。

正式网址上的页面，在同一款芯片上单独测过。紧接着上一次访问，0.29 秒看到运行中的桌面，0.39 秒可以点击；这次更新之前是 0.26 秒和 0.43 秒。文件要从磁盘读时，0.36 秒看到桌面，0.48 秒可以点击；更新之前是 0.55 秒和 0.77 秒。这是先把文件移出电脑的内存再测的，没有测过真的重启。保存的桌面会先以一张图片出现，只要 0.1 秒。

所有条件和每一次的结果：[docs/BENCHMARKS.zh-CN.md](../docs/BENCHMARKS.zh-CN.md#浏览器)。

## 再次访问

第一次启动只需要一次；只有这个页面的某些更新之后，才要再做一次，那时页面会告诉你，你的镜像文件也会留着。桌面启动好之后、你还没有操作之前，页面就会把它保存到浏览器里，之后每次访问都从那里开始。

[![首次访问，10 倍速播放：页面读取恢复镜像文件、Android 启动、桌面出现](../showcase/browser-first.webp)](../showcase/browser-first.mp4)

首次访问，10 倍速播放。[视频](../showcase/browser-first.mp4)

![再次访问时的页面：保存的桌面下方有一行字说明更改不会保留，旁边是两个用来删除的按钮](../showcase/browser-saved.zh-CN.webp)

<a id="second-save"></a>**第二次保存**。第一次启动之后，Android 还有工作要完成。等它做完，页面会再保存一次，之后应用就会打开得更快。画面下方那行字会请你等一下，在 Apple M6 上大约两分钟。这段时间可以去看别的标签页，但不要点击桌面；点击后就会停止等待，下次访问再试一次。

- **在桌面上做的更改不会保留**。下次访问，还是从同一个保存好的桌面开始。
- 保存的桌面没有加密，只留在这台电脑的这个浏览器里。
- 不想保留的话，取消勾选文件选择框旁边的方框；这样每次访问都要花大约一分钟启动。
- 画面下方的按钮可以删除保存的桌面，或把你的镜像文件一起删除。
- 启动中途结束或停住时，页面会自己重新启动：中途结束最多重试两次，三分钟没有进展则重试一次。还是不行，页面会告诉你。
- 保存的桌面连续两次无法启动，或磁盘太慢而保存不下来时，页面会告诉你，并且不再保存。点击**再试一次**就会重新开始保存。
- Chrome 更新之后，保存的桌面仍然可以用：用 Chrome 159 保存的，在 160 可以恢复，反过来也可以。万一启动不了，页面会从头启动一次，再保存一个新的。
- **这个页面的更新**，会在你还在用原来的版本时先下载好，下一次访问就是新版本。什么时候开始下载由 Chrome 决定：我们测试时，最快是页面打开后 4 秒，最慢大约 1 分钟。目前已知的限制：如果下载到一半就关掉标签页，最大的文件，也就是内核（14 MB），下次要从头下载。开源的磁盘镜像如果有变更，也会一起先下载；如果没能及时下载完（标签页关掉了、空间不够，或整个更新超过 4 分钟），第一次打开新版本时会补上缺少的部分，页面会显示进度。
- 浏览器短时间内最多需要 6 GB 磁盘空间，之后是 4.7 GB：你的镜像文件占 3.4 GB，压缩存放的桌面最多 1.3 GB。没有空间保存第二次时，就保留第一次保存的桌面。

## 工作原理

1. 页面带来开源的部分，共 54 MB：内核、图形组件、我们的启动镜像和驱动程序，没有一个来自 Google 的恢复镜像。
2. 页面只读取 Google 文件里需要的 2.95 GB，不必读完 7.7 GB，再解出三个分区（system、system_ext、product），放进浏览器的私有存储空间。内容不做任何修改，只供读取。另外从第四个分区 system_b 保留应用预先编译好的代码，不保留大型 AI 模型文件。
3. [unkernel](https://github.com/pithings/unkernel) 以 WebAssembly 运行 Linux 和一颗 arm64 处理器。我们的小型启动镜像会启动官方分区里 Android 自己的第一个程序。首次访问时，还会用镜像自己的工具编译 SELinux 策略，结果留在浏览器里。
4. 系统中与硬件有关的部分，来自 wasmdroid 发布版附带的 LineageOS 虚拟机镜像。
5. Android 的画面通过 virglrenderer 和 WebGL 2，在你的显卡上绘制。
6. 第一次启动之后，页面会把运行中系统的内存和画面数据写入浏览器的存储空间，等 Android 没有工作要做时再保存一次；下次访问直接载入，不必重新启动。

## 安全与隐私

- 页面只和提供它的那个地址通信。不会上传任何东西。
- Google 的分区和保存的桌面都放在这个浏览器的私有存储空间里。保存的桌面没有加密。要删除时，点击画面下方的按钮即可。
- Android 的 SELinux 保护已开启，规则里有我们自己添加的部分；Android 的启动时验证则不起作用。不要在里面输入重要的数据。

## 自己构建和运行

也可以用 Docker 从源代码构建所有组件，在自己的电脑上提供页面。命令、选项、文件和测试：[BUILD.zh-CN.md](BUILD.zh-CN.md)。

## 许可证与致谢

这个目录有不止一种许可证，对照表在 [LICENSES.md](LICENSES.md)。我们自己写的程序与整个仓库相同，是 GPL-3.0-or-later：页面、`run.sh`、`build.sh`、测速工具，以及启动镜像里我们自己的程序。控制内核与图形组件构建过程的两个脚本是 GPL-2.0-or-later，因为它们属于那两个 GPL-2.0 作品的源代码。衍生自 unkernel、wasmdroid、Linux 和 virglrenderer 的部分沿用原项目的许可证。构建出的内核整体是 GPL-2.0-only。构建出的文件需要附带的声明在 [NOTICES.txt](NOTICES.txt)。

这个模块基于 Pooya Parsa 的 [unkernel](https://github.com/pithings/unkernel) 和 Aditya Salunkhe 的 [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid)。没有他们的成果，就没有这个模块。
