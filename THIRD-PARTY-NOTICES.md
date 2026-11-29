# 第三方组件与许可

轻影本体（`src/`、`res/`、`thumb/`）以 **MIT** 发布，见 [LICENSE](LICENSE)。
下面这些第三方组件随二进制一起分发，各自的许可如下。

## libwebp 1.4.0

- 位置：`third_party/libwebp/`（只 vendor 了解码所需目录，见 `VENDORED.md`）
- 用途：静态链接进 `PhotoLite.exe` 与 `thumb/bin/WebpThumb.dll`，用于解码 WebP
- 许可：**BSD 3-Clause**，全文在 `third_party/libwebp/COPYING`
- 版权：Copyright (c) 2010, Google Inc. All rights reserved.

> 分发二进制时无需附加额外条件，但保留 `COPYING` 即可满足署名要求；
> 本仓库同时保留了其源码，因此发布源码时许可自然附带。

## libwebp 内置的第三方代码

libwebp 的 `src/dsp/` 里有基于以下项目的 SIMD 实现，均为 BSD 许可，
原文与署名保留在 `third_party/libwebp/COPYING` 与对应源文件头部：

- libvpx (Google, BSD-3)
- x264 (Loren Merritt 等, GPL-2.0 的**部分文件**已由 libwebp 以 BSD 重新许可，见源文件头)
- libjpeg-turbo / x86 SIMD 辅助宏

## MinGW-w64 运行时（静态链接）

`PhotoLite.exe` 静态链接了 `libgcc`、`libstdc++`、`libwinpthread`。
这些库采用 **GPL-3.0 with GCC Runtime Library Exception**；
该例外条款明确允许把运行时静态链接进非 GPL 程序，且不要求该程序以 GPL 发布。
详见 <https://www.gnu.org/licenses/gcc-exception-3.1.html>。

## 图标与光标

`res/app.ico`、`art/hand-*.png` 为本项目自制（或按用户手绘稿生成），随 MIT 发布。
未使用任何 Microsoft 的图标、光标或位图资源；界面是照着旧版照片查看器的布局**手写复刻**，
不含任何微软二进制内容。

## 测试素材

`tests/fixtures/` 下的 GIF / WebP 由仓库内的脚本生成（`tools/make-gif-fixtures.py`、
`tools/make-webp-fixtures.py`），随 MIT 发布。
`tests/images/` 是运行时生成的合成图，不入库。
