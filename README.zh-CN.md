# 轻影 PhotoLite

用 Win32 + Direct2D 写的轻量看图软件，目标是替代 Windows 自带的旧版「照片查看器」：
**同样轻快，但源码开放，可以随便加功能。**

**[English](README.md)** · [开发笔记（中文，80 KB）](HANDOFF.md) · MIT 许可 · 作者：Zihe Liu（[@buggist](https://github.com/buggist)）

![轻影窗口](docs/screenshot-window.png)

## 为什么还要做一个看图软件

Windows 10/11 自带的「照片」是 UWP 应用，几百 MB、启动慢；旧版「照片查看器」是闭源的
`PhotoViewer.dll`，想加个功能都无从下手。轻影就是照着它的手感做的，但只有一个文件、没有运行时依赖、
源码可以改：

| | 轻影 0.6 | 照片查看器（Win7/8.1） | Windows「照片」 |
|---|---|---|---|
| 磁盘占用 | **单文件 638 KB** | 1.73 MB + rundll32 宿主 | 几百 MB（AppX） |
| 运行时依赖 | 无（全静态链接） | 系统自带 | .NET / UWP 栈 |
| 源码可得 | **有（MIT）** | 没有 | 没有 |
| 动态 GIF / WebP | 都支持 | 只支持 GIF | 都支持 |
| 自己写注册表 | 从不 | 从不 | 很多 |

## 功能

- **快**：Direct2D GPU 渲染、预建 mip 金字塔，缩放没有"先糊后清"的过渡。
  6000×4000 的 JPEG 首帧约 230 ms（其中约 100 ms 是 D3D 设备创建）。
- **缩放**：1%–3200%，滚轮以光标为中心；适应窗口 / 1:1 / 双击切换。缩小的下限就是"适应窗口"，
  小图不会强行放大——和原版一致。
- **多图浏览**：自动排同目录的图，自然排序（`图2` 在 `图10` 前），方向键 / PgUp / PgDn / Home / End。
- **朝向**：`R` / `Shift+R` 旋转 90°，打开时自动套用 EXIF 方向；保存 / 另存为 / 复制都跟着朝向走。
- **幻灯片**（`F5`，4 秒一张）、**全屏**（`F11`）、**重命名**（`F2`）、**删除到回收站**（`Delete`）。
- **拖拽打开**：图片或文件夹直接拖进窗口（原版没有这个功能）。
- **动态 GIF 与动态 WebP**：逐帧延时、子矩形、disposal、blend 全部按规范合成。
- **保存 / 另存为 / 粘贴**：能不重编码就不重编码；旋转后保存会把朝向写进像素。
- **外部编辑同步**：显示图片期间不占着文件——在画图等编辑器里改完直接保存，轻影会自动重新读入并刷新画面
  （原地覆盖、临时文件替换都认，动画图也会换）。和原版照片查看器一样，不用手动重新打开。
- **高 DPI**：布局、字号、对话框几何在 96/120/144/192 下逐项验证，真机 125%/150%（含运行中切换）实测通过。
- **抗锯齿四档**（自动 / 平滑 / 关闭 / 原版）、右键菜单、「打开方式」、自绘手型光标。

| 能看 | 说明 |
|---|---|
| JPEG、PNG、BMP、ICO、TIFF | |
| GIF | 动态，完整合成 |
| WebP | 静态 + 动态，**解码器自带**（见下） |
| HEIC / AVIF | 仅当系统装了可用的 WIC 解码器——Windows 通常没有 |

保存支持 WIC 能编码的格式（JPEG/PNG/BMP/TIFF/GIF）；动态图只能另存为单帧。

## 为什么要自带 WebP 解码器

Windows 的 WIC 里虽然注册了 WebP 解码器，但很多机器上 `MSWebp.dll` 只有 35 KB 是个空壳：
不装微软的「Webp Image Extensions」的话，任何 `.webp` 都返回 `0x88982F8B`。
所以轻影静态链接了一份只含解码的 [libwebp 1.4.0](third_party/libwebp/VENDORED.md)，
代价是 **+225 KB**（419 KB → 636 KB），不增加任何文件。

## 快捷键

| 键 | 作用 |
|---|---|
| `←` / `→`、`PageUp` / `PageDown` | 上一张 / 下一张 |
| `Home` / `End` | 第一张 / 最后一张 |
| 滚轮 | 以光标为中心缩放 |
| `+` / `-` | 以窗口中心缩放（按住 `Ctrl` 为微调） |
| `0` | 适应窗口 |
| `1` | 100%（一个图像像素对一个屏幕像素） |
| 双击 | 在「适应窗口」和 100% 之间切换 |
| `R` / `Shift+R` | 顺时针 / 逆时针旋转 90° |
| `F5` | 幻灯片（放映中空格切换） |
| `F11` | 全屏（`Esc` 退出） |
| `F2` | 重命名 |
| `Delete` | 移到回收站（确认） |
| `Ctrl+Delete` | 直接移到回收站 |
| `Ctrl+O` | 打开文件 |
| `Ctrl+S` / `Ctrl+Shift+S` | 保存 / 另存为 |
| `Ctrl+V` | 粘贴剪贴板里的图 |
| `Esc` | 退出全屏 / 关闭窗口 |

## 构建

需要 **MinGW-w64 g++（13.x）**，不需要 MSVC / CMake / SDK。

```bat
set MINGW=C:\path\to\mingw64\bin      :: 可选；不给就用 PATH 里的，再不行用 C:\Programming\mingw64
build.bat
```

产物：`bin\PhotoLite.exe`（单文件）。首次构建会自动编 `third_party\libwebp`。

## 自检与测试

能自动验的都自动验了。每个脚本都用离屏/隐藏窗口模式跑真实渲染，然后对**具体像素**做断言：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-gif.ps1         # 27 项
powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-webp.ps1        # 23 项
powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-slideshow.ps1   # 10 项
powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-save.ps1        #  6 项
powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-reload.ps1      #  5 项
```

内置的无头入口：`--selftest`（离屏渲染成 PNG）、`--bench`（隐藏窗口首帧耗时）、
`--uitest`（界面布局断言，可指定 DPI 缩放）、`--test-gif`（动画逐帧合成）。
报告都是纯文本（`result=ok` / `check=FAIL …`），CI 里可以直接 grep。

### 开发用的内部开关

```bat
:: 把渲染结果输出成 PNG，并写同名 .txt 报告
bin\PhotoLite.exe --selftest 图片路径 输出.png [宽] [高] [缩放百分比] [旋转角度] [mipK]

:: 用隐藏窗口跑一次真实 HwndRenderTarget 渲染，报告首帧耗时
bin\PhotoLite.exe --bench 图片路径 报告.txt [宽] [高]

:: 界面离屏渲染 + 布局自检（第 9 个参数 notip = 不画悬停提示，用来截干净的图）
bin\PhotoLite.exe --uitest 图片路径 输出.png 1100 760 0 1.0 notip

:: 在进程内投递 WM_DROPFILES / 验证换 DPI / 测删除链路
bin\PhotoLite.exe --test-drop 图片路径
bin\PhotoLite.exe --test-dpi 144 图片路径
bin\PhotoLite.exe --test-delete 图片路径 raw
```

## 资源管理器缩略图（可选，独立组件）

资源管理器显示不了 `.webp` 的缩略图，因为系统缺少按扩展名注册的缩略图解码器。
仓库里带了一个**独立**的 shell 扩展 [`thumb/`](thumb/README.md)：`WebpThumb.dll` 实现
`IThumbnailProvider`，自带 libwebp。

它**不是轻影的一部分**：`PhotoLite.exe` 不会加载它、也不会调用它；装好之后即使删掉轻影，
缩略图照样能用。安装需要管理员权限（实测这条扩展点只认 HKLM，详见 `thumb/README.md`）。

## 已知限制

- **只支持 x64。**
- **界面只有中文**（还没做 i18n）。
- **不自带 HEIC / AVIF 解码器**：两者都需要大型解码器；AVIF 实测体积 +2.3 MB，
  构建链还要 meson/ninja，所以没做。
- 多页 TIFF 只看第一页；不支持 WMF/EMF。
- 默认不接管文件关联（绿色版设计）；`tools\set-default-apps.ps1` 可以把自己登记成候选，
  但 Windows 只允许**用户自己**在设置里改默认应用。
- EXIF 方向里带镜像的两种（5/7）只按旋转处理，不翻转。
- **exe 没有代码签名**，首次运行会有 SmartScreen 提示；介意就直接从源码构建。
- 某些安全软件（开发机上是火绒）会拦新建 exe 的删除/改名，换目录或加白名单即可。

## 排障

删除文件提示「删除失败，文件可能正被其它程序占用」时，先看是不是**安全软件**在拦：
火绒、360 等 HIPS 会按程序路径/文件名拦截。把 exe 换个位置或加白名单。
用 `--test-del 图片路径` 可以快速区分：如果"不解码直接删"也失败，那是外部拦截，不是程序问题。

以管理员身份运行时**没有回收站**（Windows 的既定限制）：此时按 `Delete` 会说明原因并询问是否永久删除（默认"否"）。

## 目录

```
src/            源码（main / render / image / animation / webp / ui / pixels / selftest）
res/            图标、清单、资源脚本
third_party/    vendored libwebp（只解码，见 VENDORED.md）
thumb/          WebP 缩略图插件（独立组件，不属于 exe）
tools/          构建与测试脚本
tests/          测试素材生成脚本、夹具、自检输出（输出不入库）
docs/           截图
HANDOFF.md      开发笔记：架构、踩过的坑、实测数据
CONTRIBUTING.md 贡献指南（含 DCO 署名要求）
TRADEMARK.md    项目名与图标的使用说明
```

## 许可与商标

MIT，见 [LICENSE](LICENSE)。随附的 libwebp 是 BSD-3-Clause，见
[third_party/libwebp/COPYING](third_party/libwebp/COPYING) 与 [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)。

MIT 只覆盖**代码**：项目名（轻影 / PhotoLite）和应用图标**不随许可授予**。
欢迎分支再发布，但请换个名字和图标，别让人误以为是上游官方版本——理由见 [TRADEMARK.md](TRADEMARK.md)。

想参与开发请看 [CONTRIBUTING.md](CONTRIBUTING.md)；提交请带一行 `Signed-off-by`（采用 DCO，不需要签 CLA）。
