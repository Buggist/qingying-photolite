# 这里放的是什么

轻影自带一份 **libwebp 1.4.0**，只用来**解码**（静态图 + 动画）。

上游：https://chromium.googlesource.com/webp（1.4.0 tarball）
许可：BSD 3-Clause，见同目录 `COPYING`（分发时可执行文件里也带着这份声明）

## 为什么要自带

Windows 10/11 的 WIC 虽然有 `MSWebp.dll`，但在很多机器上只是个空壳（本机上 35,736 字节，
任何 `.webp` 都返回 `0x88982F8B` = `WINCODEC_ERR_COMPONENTINITIALIZEFAILURE`），
而且系统里并没有装对应的 AppX 解码包。用系统解码器意味着"用户机器上有就有、没有就打不开"，
所以直接静态链接一份进来。

## 为什么只有这些目录

| 目录 | 内容 | 说明 |
|---|---|---|
| `src/dec` | VP8 / VP8L / 容器解析 | 真正解出像素的地方 |
| `src/dsp` | 颜色转换、alpha、上采样 | dec 依赖它 |
| `src/utils` | 位流、内存、颜色缓存 | dec 依赖它 |
| `src/demux` | RIFF / ANMF 解析 + `WebPAnimDecoder` | 动态 webp 的画布合成 |
| `src/enc` | **只有头文件** | `dsp/lossless.h` 要 `src/enc/histogram_enc.h`，编不过才补的；`.c` 已删，因为从不编译 |
| `src/webp/*.h` | 公开头文件 | `#include <webp/decode.h>` 用 |

编码器（`WebPEncode` 那套）**没有**编进来：轻影只需要看图，不需要写 webp。
被链接器裁完之后实际进 exe 的只有用到的那些函数，exe 总增量约 225 KB。

## 怎么重新构建静态库

```bat
tools\build-libwebp.bat
```

产物 `libwebpdec.a` 是构建中间物（**不入库**，已在 ignore-glob 里），
`build.bat` 发现它不存在会自动调一次上面那个脚本。

## 坑

- 编译源码时必须同时给 `-Ithird_party\libwebp` 和 `-Ithird_party\libwebp\src`：
  源码内部写的是 `#include "src/dec/xxx.h"`。
- 构建脚本必须**纯 ASCII**：`cmd.exe` 按 OEM 码页读 `.bat`，中文会被当成命令。
- 没开 `WEBP_USE_THREAD`，所以调用 `WebPAnimDecoderOptionsInit` 之后要把 `use_threads` 置 0。
- `WebPDecodeBGRAInto` 的参数顺序是 `(data, size, out, 缓冲区字节数, stride)`，
  后两个反了会静默返回 NULL（我们踩过，浪费了半天）。
