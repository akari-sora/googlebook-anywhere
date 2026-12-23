# 自己构建和运行浏览器模块

[English](BUILD.md) · [繁體中文](BUILD.zh-TW.md) · **简体中文** · [日本語](BUILD.ja.md)

从源代码构建[浏览器模块](README.zh-CN.md)的组件，并在自己的电脑上提供它的页面。只想试用的话，点击[模块页面](README.zh-CN.md)上的按钮就行，不用构建。

## 构建并启动

需要 macOS 或 Linux、Chrome、git、curl、Node.js 24 或更新版本，以及 Docker。可用磁盘空间：构建 15 GB、下载 9 GB、浏览器 11 GB。第一次构建，我们实测用了 26 到 40 分钟。

`--download-recovery` 会从 Google 下载 Google 的恢复文件。请先看 [Google 对它的条款](README.zh-CN.md#google-terms)。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build --download-recovery
```

1. 在同一台电脑的 Chrome 中打开它输出的网址。这个网址会跳过设置向导。
2. 在页面上选择恢复文件，接着按[快速开始](README.zh-CN.md#快速开始)操作。
3. 在终端按 Ctrl-C 即可结束服务器。

如果已经有恢复文件，用它代替下载：

```sh
web/run.sh --build --recovery <recovery.zip>
```

- **我们实测过**：在 Linux（arm64）电脑上构建。
- **尚未测试**：在 macOS 或 x86-64 电脑上构建。

## 选项

| 选项 | 作用 |
|---|---|
| `--build` | 在 Docker 容器里从源代码构建内核、图形组件和启动镜像。第二次运行会沿用已经构建好的文件。 |
| `--recovery FILE` | 校验这个文件是不是我们测试用的那一份。 |
| `--download-recovery` | 先从 Google 下载该文件（7.7 GB）。中断后再运行一次就会继续下载。 |
| `--port N` | 使用 8498 以外的端口。 |
| `--check` | 准备并校验所有文件，但不启动服务器。 |

缓存放在 `~/.cache/googlebook-web`，可以用 `GBOS_WEB_CACHE` 更改位置。

## 磁盘空间

- **构建**：约 15 GB。我们自己的三个组件还没有放进任何发布版，所以要用 Docker 从源代码构建。
- **下载**：约 9 GB，其中 Google 的恢复文件占 7.7 GB。用 `--recovery` 指定的文件只会校验，不会复制。

浏览器需要多少空间，写在[模块页面](README.zh-CN.md#再次访问)。

## 工作原理

`run.sh` 下载或构建开源的部分，按 [`inputs.tsv`](inputs.tsv) 逐一校验 SHA-256，再在 127.0.0.1 上提供页面。服务器不响应其他地址。

页面接下来做的事：[工作原理](README.zh-CN.md#工作原理)。

## 文件与测试

| 路径 | 内容 |
|---|---|
| `run.sh`、`build.sh`、`inputs.tsv` | 启动、从源代码构建，以及所有输入文件和它们的 SHA-256 |
| `page/` | 页面和它的本地服务器 |
| `site/` | 同一个网页，做成可以放在网址上的纯文件，不需要自己的服务器：先运行 `build.sh vendor`，再运行 `build.sh site` |
| `kernel/` | 对 unkernel 和 Linux 的补丁，以及构建脚本 |
| `guest/` | 我们的启动镜像：第一个程序和启动用的文件 |
| `source/` | 构建出的文件所用源代码的清单，以及把它们打包成一个文件的脚本 |
| `bench/` | 测量程序、每一次的结果，以及保存功能的测试 |
| `tools/` | 把 vendor 分区排成正确的顺序、做出放在网址上用的较小版本，并找出恢复文件里需要的部分 |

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

## 构建出的文件的源代码

`web/build.sh source OUT` 会把这些文件的完整源代码打包成一个约 370 MB 的归档文件，放进文件夹 `OUT`；需要 Docker，以及 `web/` 里没有未提交更改的 git checkout。

所有文件的许可证在 [LICENSES.md](LICENSES.md)，构建出的文件需要附带的声明在 [NOTICES.txt](NOTICES.txt)。
