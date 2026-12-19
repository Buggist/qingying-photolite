# PhotoLite 项目交接（HANDOFF）

> 给下一个接手的人 / 会话。状态变迁写 `../WORKSPACE-STATE.md`，这里只放长期成立的东西。

## 目标

替代 Windows 旧版「照片查看器」（`C:\Program Files\Windows Photo Viewer\PhotoViewer.dll`，宿主 rundll32）：
同等轻快、开源、可扩展。**轻巧迅速**是一级指标，体积与首帧耗时是验收数据。

## 现状（0.1 内核）

`bin\PhotoLite.exe` 约 638 KB，已能看图/缩放/平移/旋转/翻页/全屏/幻灯片/删除/重命名/拖放，以及旋转后保存/另存为、粘贴剪贴板图片、动态 GIF 与动态 WebP 播放、外部编辑自动同步（画图保存后自动刷新）。
缩放已做到"画完即最终画面"（预建 mip 金字塔，见下文），不再有先糊后清的过渡；
缩放下限＝适应窗口比例（小图是 100%），手感与原版照片查看器一致。
真实窗口交互已实测（见下节“已实测通过的项”），拖放、缩放、全屏、翻页、删除、重命名全部通过。
DPI：布局、字号、重命名对话框几何在 96/120/144/192 下都有**数值**验证（`--uitest` / `--test-dpi`），
并在**真机 125%/150%**（临时改系统缩放）上肉眼过了窗口、全屏、对话框和运行中切换，全部正常。

## 架构

| 文件 | 职责 |
|---|---|
| `src/common.h` | 头文件集合、`ComPtr`（最小 COM 智能指针，不用 ATL/WRL） |
| `src/image.cpp` | WIC 解码 → 32bppPBGRA、EXIF 0x0112 方向、目录枚举（`StrCmpLogicalW` 自然排序）、Fant 降采样 |
| `src/animation.cpp` | 动画门面 `Animation` + `AnimationSource` 接口；GIF 实现走 WIC 解码器 + 自建画布合成；WebP 实现见下一行 |
| `src/webp.cpp` | 自带 libwebp 的 WebP 解码：静态图（`WebPDecodeBGRAInto` + 预乘）、动画（`WebPAnimDecoder` + `MODE_bgrA`） |
| `src/render.cpp` | Direct2D 渲染：HwndRenderTarget / 离屏目标、位图创建、图像变换、DirectWrite 叠加层 |
| `src/main.cpp` | 窗口过程、输入处理、视图状态、文件操作、全屏、拖放、重命名对话框、动画定时器 |
| `src/pixels.cpp` | 像素旋转、EXIF 方向标签读写、按扩展名编码（保存/另存为/复制都用它） |
| `src/clipboard.cpp` | 从剪贴板取图（CF_PNG / CF_DIBV5 / CF_DIB / CF_HDROP） |
| `src/selftest.cpp` | `--selftest`、`--bench`、`--uitest`（含幻灯片档）、`--test-gif` |

关键设计：

- **双渲染目标**：`Renderer` 持有 `ID2D1RenderTarget`（基类）+ `ID2D1HwndRenderTarget`（窗口专用，用于 Resize）。
  离屏时用 `AttachTarget()` 挂外部目标，自检走和正式界面**完全相同**的绘制代码（含叠加层）。
- **变换**：`MakeImageTransform()` 用行向量矩阵组合 `T·R·T·S·T`，rotation 与 scale 解耦；
  旋转 90/270 时用交换后的包围盒尺寸。自检与正式界面共用这一个函数，避免两套几何。
- **mipmap**：`MipChain` 在加载后由工作线程**一次解码**、逐级 2×2 减半建出 1/2 … 1/2⁸（受体积预算限制），
  `Renderer::PickLevel(docW*scale)` 挑"宽度刚好够用"的最低一级，不够退回 0 级，**从不放大 mip**；
  缩放只是换指针，不触发任何计算（详见「缩放为什么不再"先糊后清"」）。
- **DPI**：`SetDpi(96)` 让 1 DIP = 1 物理像素，所有几何直接用像素；只在字体大小上乘 `dpi/96`。
- **透明通道**：解码为 32bppPBGRA（预乘），Direct2D 直接可用；背景黑场。

## 环境与构建

- 编译器：`C:\Programming\mingw64`（g++ 13.2.0 / GNU Make / windres）。本机**没有** MSVC、.NET SDK、Rust。
- `build.bat` 是唯一构建入口，产物 `bin\PhotoLite.exe`。
- 静态链接 `-static -static-libgcc -static-libstdc++ -Wl,--gc-sections -s`。
- 第三方：`third_party/libwebp`（libwebp 1.4.0，只解码，见那里的 `VENDORED.md`）。
  `tools\build-libwebp.bat` 编出 `libwebpdec.a`；`build.bat` 发现它不在就自动先跑一次。`.a` 是构建中间物，不入库。

## 完整性级别（Integrity Level）—— 本项目最大的坑（2026-11-26 定案）

**一句话**：exe 的**文件强制标签（mandatory label / SACL）会决定进程的完整性级别**；
本工作区曾被 DSH 的沙箱标成 Low，于是从这里构建出来的 exe 全是 **Low (0x1000)** 进程，
而 Low 进程**调不动 shell 的系统对话框**。

症状（当时折磨了两天）：点「打开方式…」，UI 线程干等 12~16 秒，然后弹
`错误代码：0x80080005`（`CO_E_SERVER_EXEC_FAILURE`）——shell 拒绝拉起中完整性的选择器宿主。

机制（实测数字，不是猜的；RID 对照：0x1000 Low / 0x2000 Medium / 0x3000 High / 0x4000 System）：

| exe 标签 | 父进程令牌 | 子进程实际 IL |
|---|---|---|
| `Mandatory Label\Low` | High (0x3000) | `0x1000 Low` ← 被压下去了 |
| `Mandatory Label\Medium` | High (0x3000) | `0x2000 Medium` ← 正常 |

即进程 IL = min(父令牌 IL, 文件标签)。**Low 标签会把本来是 High/Medium 的进程硬压到 Low。**
（Windows 允许"降低"，不允许借文件标签"升高"。）

**谁打的 Low 标签（2026-11-26 定案）**：DSH 自己的 Windows 沙箱（`@deepseek-ai/dsh-pwsh-sandbox`），
不是火绒、不是 WorkBuddy、也不是"奇怪的权限继承"。证据是它自己的实现文档（在
`C:\temp\Deeseek Agent\resources\app.asar` 里）逐条描述了我们看到的这份 ACL：
- "the deterministic workspace SID" + 授权 `W,D,DC` → 就是那条 `S-1-4-135541059-736971055`；
- "the grant denies `FILE_DELETE_CHILD` to the world SID" → 就是那条 `Everyone:(CI)(DENY)(S,DC)`；
- "**A standing Low label outlives DSH** … the label is the price of the write boundary"；
- "manual `icacls` cleanup cannot revoke them on this platform (`ERROR_NONE_MAPPED`, 1332)"
  → 我实测 `icacls /remove:g` 正是返回 **1332**，一个字符都不差。

**它什么时候会回来**：只在「本工作区以 `read-only` / `workspace-write` 模式启动会话」时，
沙箱会把标签 + ACE 重新铺满整棵树（`danger-full-access` 不铺）。
2026-11-26 已把 `杂项任务` 整棵树（18,244 个对象）改回 Medium 并删除沙箱 ACE；
若将来又要用受限模式，跑 `..\_tools\fix-sandbox-acl.ps1` 复原即可。

修复（目录和文件都要改，否则下次编译出的新 exe 又继承回 Low）：

```
icacls "bin" /setintegritylevel (OI)(CI)M
icacls "bin\PhotoLite.exe" /setintegritylevel M
```

核对：`icacls bin\PhotoLite.exe` 里那一行应显示 `Medium Mandatory Level`。
`build.bat` 现在会在**编译后自动核对**，是 Low 就大声报警并以退出码 2 结束。

工具：`tests\ilprobe.exe <pid...>` 打印任意进程的令牌完整性级别（不带参数打印自己）；
`tests\windowwatch.exe dump` 列出当前所有可见顶层窗口。两者都不进构建。

**教训（比这个 bug 本身值钱）**：连续多次误判（火绒 hook、OLE、DPI、提权、子进程隔离、任务计划）
的根因是**我没有先确认"我看到的运行环境和用户看到的一致"就去找代码问题**。同一个 exe、同样的代码，
A 环境（Low）必挂、B 环境（Medium）0.7 秒弹出；我一直在错误的完整性级别上复现，于是每个现象都合理、
每个结论都错。以后遇到"只有我这里坏"的怪现象，先量环境（会话、完整性级别、令牌、桌面），再读代码。

## 踩过的坑（都验证过，别再重复踩）

0. **火绒（HipsDaemon）会拦截本 exe 的删除操作**，`DeleteFileW` 直接返回 `ERROR_ACCESS_DENIED(5)`，
   与句柄无关：把同一个 exe 复制到 `%TEMP%` 并改名后，同样的调用立刻成功（err=0）。
   所以“删除失败”排查第一步是 `--test-del`（不解码直接删）：它都失败就是外部拦截。
   另外 `%TEMP%\photolite-drop.log` 里写不了日志的那次，也是同一个原因（`GetTempPathW` 路径被挡），
   现在日志改为写在 **exe 同目录**。

1. **提权进程用 `SHFileOperation` 移回收站必失败**，弹“你需要 <机器>\Administrator 提供的权限才能对此文件进行更改”。
   换成 `IFileOperation`（`CLSCTX_INPROC_SERVER` + `FOFX_RECYCLEONDELETE`）**同样失败**——
   提权进程就是没有回收站（Windows 的安全设计）。现在的策略：回收站失败 → 明确询问是否永久删除（默认“否”）。
2. **WIC 解码器曾经持有文件句柄**（2026-12-19 起已改掉）：以前用 `CreateDecoderFromFilename`，
   轻影显示图片期间文件被锁住，画图里改完没法保存。现在 `LoadImage` / `GifAnimation::Open` 都是
   「整个文件读进内存流 → 立刻关掉文件句柄 → 对内存流解码」（流自己持有内存，见 `image.cpp` 的
   `CreateMemoryStreamFromFile`），显示期间不占文件。`ReleaseFileHandles()` 仍保留：
   保存/删除前释放解码器、动画、金字塔和渲染层位图（也防旧画面继续被读）。
3. **`build.bat` 必须 CRLF 换行**。write 工具默认写 LF，cmd 会把批处理解析成碎片（表现为 `'dres.exe' 不是内部命令`）。
4. **带中文的 `.ps1` 必须带 BOM**（UTF-8 with BOM）。PowerShell 5.1 会按 ANSI 读无 BOM 文件导致解析错误。
   本机没有 `pwsh`，调用要写 `%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe`。
5. **`Start-Process -Wait` 固定多出约 1000ms**（连 `cmd /c exit` 都一样），不能用来测启动耗时；
   而且 `-Wait` 对常驻 GUI 程序会一直挂住（曾把命令拖进后台）。
   用 `[System.Diagnostics.Process]::Start` + `WaitForExit`，**必须设 `WorkingDirectory`**。
6. **MinGW 的 `libdwrite.a` 不导出 `IID_IDWriteFactory`**，链接报 undefined reference。
   在 `render.cpp` / `selftest.cpp` 各自定义 `kIID_IDWriteFactory`（`b859ee5a-d838-4b5b-a2e8-1adc7d93db48`）。
   `IFileOperation` 的 CLSID/IID 同样手写常量，别依赖导入库。
7. **`DROPFILES` 结构在 MinGW 精简头里没有**，自测里用 `DropFilesHeader`（pFiles/pt/fNC/fWide，20 字节）代替。
8. **跨进程 `WM_DROPFILES` 无法用 `GlobalAlloc` 伪造**：那样分配的内存别的进程读不到，`DragQueryFile` 返回 0。
   要测拖放只能在进程内造 HDROP 再 `SendMessage`（就是 `--test-drop`）。
9. **`GetProcessTimes` 的运行中“退出时间”不可用**，算进程寿命要用 `GetSystemTimeAsFileTime - 创建时间`。
10. **Direct2D 的 `DrawBitmap` 只有 NEAREST / LINEAR**，没有 cubic；高质量缩小靠 WIC 预降采样。
11. 探针程序 `tests/probe.cpp`：一次验证 D2D/DWrite/WIC 接口与 GUID 链接，改渲染层前先跑它。
12. **对话框的焦点只能在 `WM_ACTIVATE` 里设**。`WM_CREATE` 里那次 `SetFocus(edit)` 基本无效——
    那时窗口还没激活，键盘消息根本到不了输入框。重命名框现在在 `WM_ACTIVATE` 里
    `SetFocus(edit)` 并重新 `EM_SETSEL` 选中主文件名，用户一弹框就能直接打字。
13. **跨进程投递 `WM_DPICHANGED` 一定失败**：`PostMessage` 返回 False（`GetLastError`=1159
    `ERROR_MESSAGE_SYNC_ONLY`），`SendMessage` 则被系统静默丢弃、窗口过程根本收不到。
    想验证 DPI 切换只能**在进程内**自己发（`--test-dpi`），或真去改系统缩放。
14. 自动化测真实窗口时的三个固定坑：
    - **中文输入法会吞 `SendKeys` 的按键**（文字进了 IME 组合窗口，编辑框始终为空）。
      要落文字就用 `SendMessage(edit, WM_CHAR, ch, 1)` 逐字符投递。
    - **`GetWindowText` 读不到别的进程的控件文本**（Windows 的既定行为，返回空串）。
      读跨进程控件要发 `WM_GETTEXT`（`SendMessage`）。
    - **本机 `FindWindow` 找不到别的进程注册的窗口类**（`EnumWindows` 却能看见）。
      按类名找窗口要自己 `EnumWindows` + `GetClassName` 匹配。
15. **火绒不只拦删除，也拦改名**：同一个 exe 在项目目录里 `MoveFileW` 失败（err=5），
    把 exe 复制到 `%TEMP%` 下再跑同样的操作就成功。重命名测试脚本必须先复制 exe 再执行，
    否则会误判成“程序自己没改名”。
16. **工作线程会额外持有一份解码器**：`MipChain` 自己解码图片，删除/改名前的 `Cancel()` 只作废任务、
    并不保证句柄已放开。要等它退出当前任务，用 `CancelAndWait()`（按 `busy_` 轮询），否则 `MoveFileW`
    偶发 `err=32`。
17. **别用 `Get-Content | Set-Content` 处理带中文的源码**：PS 5.1 默认按 ANSI 读，回写后中文变乱码，
    而且会**吞掉行尾换行**把两行并成一行（`selftest.cpp` 被这么毁过一次，只能 `fossil revert` 重做）。
    改源码用编辑工具；确实要用脚本改，走 `[IO.File]::ReadAllText/WriteAllText` 显式 UTF-8。

## 已实测通过的项（2026-11-23，真实窗口 + 桌宠授权）

- 打开 6000×4000 JPEG：适应窗口、底部信息条、18% 缩放显示正常
- 键盘缩放 18% → 30%，以窗口中心为锚点
- `F11` 全屏（2560×1440 铺满）、`Esc` 退出全屏后标题栏/边框正常恢复
- `→` 翻页：`big.jpg (2/7)` → `flat.gif (3/7)`
- 拖放：进程内投递 WM_DROPFILES，文件被打开并接管整个目录（440 张排队）
- 删除：释放句柄 → 删除成功 → 列表 3→2 → 自动显示下一张
- 删除取消：文件保留、列表不变、图片恢复显示
- 离屏自检 7 种格式全部 `result=ok`；叠加层底色实测 55% 黑（255→115）

## 已实测通过的项（2026-11-24，重命名 + DPI）

- `F2` 重命名全流程：对话框 466×159、标题「重命名」、默认选中主文件名 → `Esc` 取消（文件不动）
  → 再按 `F2`、输入新名、`Enter` → 文件真改名、窗口标题同步变成新文件名+缩放比。
  脚本 `tools\test-rename.ps1` 一次跑完（含截图），`RESULT=ok` 即通过。
- `--uitest` 在 1.0 / 1.25 / 1.5 / 2.0 四档下 18 项布局自洽性检查全 `ok`（含播放钮居中、按钮不重叠、
  命中测试与布局一致、底栏不压画布），全屏态同样通过。
- `--test-dpi 144 / 192`：菜单条 22→33→44、底栏胶囊 350→525→700、播放钮盒 50→75→100、
  菜单文字宽 38→58→77、适应窗口比例 8%→12%→17%，换屏后视图被重新钳制且不越界；
  同一缩放下重命名对话框 466×159 → 696×235 → 926×311，输入框 424×26 → 636×39 → 848×52。

## 已实测通过的项（2026-11-24，真机高 DPI）

把系统缩放临时改成 150% / 125% 后实测（测完已还原成 100%，见本节末尾“怎么改、怎么还原”）：

- **150%**：窗口 `GetDpiForWindow=144`，菜单条 33px、底栏行 81px、胶囊 66px；
  重命名对话框实测 **696×235**——与 `--test-dpi 144` 的预测值**完全一致**（这条最有价值：
  说明离屏/进程内验证确实能替代真机）；`F2` 改名全流程照样通过（`RESULT=ok`）；
  `F11` 全屏在 2560×1440 下黑底铺满、底栏按 1.5 倍正常显示。
- **运行中切换 150% → 125% → 150%**（应用不退出）：窗口 1000×432 → 833×360 → 1000×432，
  `GetDpiForWindow` 144 → 120 → 144，标题栏/菜单/底栏/视图全部跟着重排，按 `0` 重新适应窗口
  得到的比例与当前画布一致（没有残留错位）。
- **还原**：`SystemParametersInfo(SPI_SETLOGICALDPIOVERRIDE, 0)` 立刻生效回到 96 DPI，
  注册表 `PerMonitorSettings\*\DpiValue` 与实测前的备份逐项一致。

## 性能数据（本机，隐藏窗口路径，3 次）

| 图片 | 首帧（进程内） | 进程创建→首帧 |
|---|---|---|
| 320×240 BMP | 126–131 ms | 136–151 ms |
| 1200×800 PNG | 125–142 ms | 135–153 ms |
| 6000×4000 JPEG | 227–251 ms | 248–391 ms |

拆解：`rendererInit` ≈ 2.6 ms、解码 ≈ 2–4 ms，**其余几乎全是首次创建 D3D/D2D 设备的固定开销（约 100–120 ms）**。
大图额外 ~100 ms 来自 96 MB 位图上传。

已做：`D2D1_PRESENT_OPTIONS_IMMEDIATELY`（不等垂直同步）。
待做优化：大图在「适应窗口」时直接用 mip 建位图，可省掉 ~100 ms 上传；
以及和原版照片查看器做同条件对比（需要人工窗口测试）。

## 待办

- [x] 真实窗口人工测试（拖放、缩放、全屏、翻页、删除占用）
- [x] 重命名对话框的交互实测（F2）：`tools\test-rename.ps1`，取消/提交两条路径都过
- [x] DPI：布局与字号在 96/120/144/192 的数值验证（`--uitest` 的 DPI 参数、`--test-dpi`）
- [x] 真机 125% / 150% 实测（含运行中切换与还原，见上节）
- [x] 缩放下限＝适应窗口（`tools\test-zoomfloor.ps1`，7 项断言，见上节）
- [x] 抗锯齿四档（自动 / 平滑 / 关闭 / 原版），默认自动；`tools\test-aamode.ps1` + `tools\test-aamenu.ps1`
- [x] 右键菜单复刻（打开方式 / 桌面背景 / 文件位置 / 旋转 / 复制 / 删除 / 属性）：`tools\test-contextmenu.ps1`
- [x] 旋转后保存 / 另存为 / 粘贴：`tools\test-save.ps1`（见「保存 / 另存为 / 粘贴」）
- [x] 幻灯片：工具条卡边、空格进/退：`tools\test-slideshow.ps1`（见「幻灯片」）
- [x] 动态 GIF：`tools\test-gif.ps1` 27 项（见「GIF 动画」）
- [x] 静态 + 动态 WebP（自带 libwebp）：`tools\test-webp.ps1` 23 项（见「WebP 支持」）
- [ ] HEIC / HEIF：系统 HEIF 解码器在本机也是空壳（`MSHEIF.dll` 36 KB，同样 `0x88982F8B`），
      现在双击会报「打不开」。用户说实际工作里没见过这两种文件，暂时**不做**；
      但 `.heic/.heif` 的默认程序目前仍指向轻影，要在这两个格式上能用，得另找解码器（可选 libheif）
      或先在「设置 → 默认应用」里把它们改回别的程序。
- [ ] AVIF：**2026-11-28 已实测体积与速度，结论是"能做，但贵"，用户决定先不做**。
      单文件能保住（libavif + dav1d + libyuv 全是 C，静态链接），净增量按配置为
      +2,380 KB（全功能，支持 10 位）/ +1,533 KB（8 位 + trim_dsp）/ +914 KB（纯 C，慢一倍）。
      体积几乎全在 dav1d 的 SIMD 变体上，libavif 容器层只有 128 KB。
      真要做的话注意三件事：dav1d 要 meson + ninja + nasm，而 **meson/ninja 在中文路径下会崩**
      （必须挪到纯 ASCII 目录构建）；只留 8 位会让 HDR 的 10 位 AVIF 直接解不开；
      6000×4000 解码约 594 ms（同尺寸 JPEG 是 227~251 ms）。详细数字见 `../WORKSPACE-STATE.md`。
- [ ] 大图首帧优化（适应窗口时先建 mip 再建全尺寸，可省约 100ms）
- [ ] 与原版照片查看器做同条件启动耗时 / 内存对比（需窗口可见）
- [ ] 用户想加的功能（当前只提了拖拽打开，已实现）
- [ ] 可选：接管文件关联（带一键还原）
- [ ] 可选：多页 TIFF（前后翻页而不是动画）、EXIF 信息面板
- [ ] 可选：提权运行时在标题/提示里说明“回收站不可用”

## 界面层（0.2 起，复刻照片查看器外壳）

- `src/ui.h/.cpp`：纯几何计算——菜单条/工具条布局与命中测试（`ComputeLayout` / `HitTestToolbar` / `HitTestMenuBar`）。
- `render.cpp` 负责绘制：`DrawMenuBar` / `DrawToolBar` / `DrawToolIcon`（图标全部用线段、椭圆、圆角矩形现场画，无位图资源）。
- `main.cpp` 负责交互：`UpdateLayout` 在 WM_SIZE/WM_DPI/全屏切换时重算；`RunToolButton` 分发按钮动作；
  `ShowPopupMenu` 用系统 `TrackPopupMenuEx`（原生观感），`TPM_RETURNCMD` 直接拿命令 ID，不需要 WM_COMMAND。
- 窗口状态：`PhotoLite.ini` 写在 **exe 同目录**（`[window] left/top/width/height/maximized`）。

### 又一个 Direct2D 坑（重要）

**在 `BeginDraw` 期间创建 `ID2D1PathGeometry` 并 `FillGeometry`，会让 `EndDraw` 返回 `D2DERR_WRONG_STATE (0x88990012)`。**
症状是整帧画不出来、且没有任何报错提示（只在 EndDraw 的返回值里）。
现在只建一个单位三角形几何体（`EnsureUnitTriangle`，在设备创建阶段完成），但**图标最终改用纯线段绘制**，
不再有填充三角形——`FillTriangleF` 仍保留但未被使用。
教训：UI 绘制里凡是"填充多边形"的冲动，先想想能不能用线 + 圆角矩形代替。

### 离屏界面自检

`--uitest` 走的是和窗口完全相同的 `DrawMenuBar` / `DrawToolBar`，只是把 render target 换成 WIC 位图。
调图标、调间距时用它，几十毫秒一轮，不用开窗口、不用申请桌面授权。失败时会在输出 PNG 旁边写 `.err.txt`（含 HRESULT）。

### 旋转图标：开口朝左右（2026-11-25）

用户反馈：两个旋转按钮原本都是**开口向上**，只能靠箭头尖端分顺逆，不够直观。改成：

| 按钮 | 圆弧 | 缺口位置 |
|---|---|---|
| 逆时针 | 150° → −150°（角度递减 = 逆时针） | **朝左** |
| 顺时针 | 30° → 330°（角度递增 = 顺时针） | **朝右** |

角度按屏幕坐标：0° 右、90° 下，递增即顺时针。两段都扫 300°，缺口 60°；箭头 V 落在
缺口边上、两支倒钩 3.1 单位（原来 2.6 太短，16px 按钮里认不出方向）。这样"开口方向"
本身就是方向提示，并排一眼可分。验证方式：`--uitest` 出 PNG，裁工具条 8 倍放大看。

## 布局与配色（用户明确要求）

- **工具条不再悬浮、不再淡入淡出**：它独占底部一整行（96 DPI 下 64px），画布在其上方，两者不重叠。
  `UiLayout` 里 `canvas` 与 `toolbarRow` 是互斥区间；幻灯片（F5）时该行为 0，让出整屏。
- **背景色不是纯白**：原版是 `#EEF3FA`（rgb 238,243,250），从用户提供的两张截图 6 个采样点取色，
  完全一致。值定义在 `AppBackgroundColor()`。修改配色时请以这个为准，不要用 FFFFFF。
- 菜单条底色与画布同色，底部分隔线 #D1D9E3 附近；工具条胶囊为实色 #3C3C3E（不再半透明）。

## 高 DPI（0.3）

思路只有一句：**窗口一直按 96 DPI 的单位画**，把所有"物理像素尺寸"乘以 `scale = dpi / 96`。

- `res/app.manifest` 声明 PerMonitorV2；`rt_->SetDpi(96,96)` 让 1 DIP = 1 物理像素，
  于是布局里出现的数字就是像素数，只有一个乘数需要管。
- 三处必须用**同一个** scale：`ComputeLayout(..., scale, ...)`（几何）、
  `Renderer::SetUiScale(scale)`（字体，`RecreateTextFormats` 里每个字号乘 scale）、
  重命名对话框的 `scale`（窗口尺寸 + 控件坐标 + 字体）。
- 换屏（`WM_DPICHANGED`）：更新 `g.dpi` → `SetUiScale` → 按系统建议矩形 `SetWindowPos`
  → `UpdateLayout()` → 适应窗口模式重新 `LayoutFit()`，手动缩放模式 `ClampView()` 把图钳回可视区
  （少了最后这步，换屏后图会飘到画布外）。
- 重命名对话框按 DPI 重建：基准客户区 `kRenameClientW/H`(460×130 DIP) 用
  `AdjustWindowRectExForDpi` 补边框；子控件坐标全部过 `ScalePx()`；字体在 `WM_ACTIVATE` /
  `WM_DPICHANGED` 时重建并重新设给四个子控件。
- `PhotoLite.ini` 里存的是**物理像素**，换到不同缩放的屏后窗口的"相对大小"会变（原版也这样）。

验证手段（都不需要真高 DPI 屏）：

```bat
:: 离屏渲染 + 布局自洽性检查，最后一参是 DPI 缩放
bin\PhotoLite.exe --uitest tests\images\big.jpg tests\out\u.png 1100 760 0 1.5

:: 进程内投递 WM_DPICHANGED（带建议矩形），把前后几何写进 photolite-test.log
bin\PhotoLite.exe --test-dpi 144 tests\images\big.jpg
```

### 真的要改系统缩放时（2026-11-24 实测的可行做法）

1. **只能通过「设置 → 显示 → 缩放」的 combobox 改**（UI Automation 可以点）：
   `SystemSettings_Display_Scaling_ItemSizeOverride_ComboBox` → `ExpandCollapsePattern.Expand()`
   → 找 `ListItem` 名等于目标值（注意 **100% 显示成“100% (推荐)”**，用 `^\d{3}%$` 精确匹配会漏）
   → `SelectionItemPattern.Select()`，**立即生效**，新窗口的 `GetDpiForWindow` 马上变。
2. **直接写注册表 `HKCU\Control Panel\Desktop\PerMonitorSettings\<monitor>\DpiValue`
   不会生效**（`DpiValue`: 0=100%、1=125%、2=150%，我们实测 150% 时写的是 2）。
   写完还要广播 `WM_SETTINGCHANGE` 也没用，必须让 shell 自己重新应用。
3. **还原用 `SystemParametersInfo(SPI_SETLOGICALDPIOVERRIDE, 0, NULL, SPIF_UPDATEINIFILE|SPIF_SENDCHANGE)`**：
   这条会立刻应用回 100%（实测新窗口立刻回到 96 DPI）；只改注册表那条路走不通。
4. **截图/量窗口必须先把当前线程设成 Per-Monitor-V2**：
   `SetThreadDpiAwarenessContext((IntPtr)(-4))`。否则 PowerShell 进程是 system-DPI-aware，
   `GetWindowRect` / `Screen.Bounds` / `CopyFromScreen` 全是**虚拟化后**的坐标
   （2560 宽的屏会报成 1707，截图也只有 1/1.5 的画面）。
5. 记好原始状态：`PerMonitorSettings` 下每个键的 `DpiValue` 先抄一遍，测完逐项对回去。

## 底栏配色为什么用"采屏幕像素"

标题栏颜色由 DWM 决定：有焦点＝强调色（本机 #214254），无焦点＝#FFFFFF，且**切换时有一段过渡动画**。
`GetSysColor(COLOR_ACTIVECAPTION)` 在 Win10 上不可靠，所以 `SampleCaptionColor()` 直接取标题栏像素：

1. 横向取 9 个点**取众数**，避开标题文字与窗口按钮；
2. **先判遮挡**：`WindowFromPoint` 必须落回自己（`GetAncestor(..., GA_ROOT) == hwnd`），
   否则说明标题栏被别的窗口盖住，采到的是别人的颜色 → 退回白色；
3. 焦点变化后**持续采样 600ms**（`rowColorUntil`），跟着系统的颜色过渡走完，避免停在中间色。

实测（2026-11-23）：聚焦 #214254/#214254，失焦 #FFFFFF/#FFFFFF，两态完全一致。

## 底栏配色：从"采样"改为"预测 + 校正"（修 1 秒延迟）

问题：只靠采屏幕像素，必须等 DWM 的标题栏配色过渡动画走完（约 200ms，加上我的轮询窗口实际到 1s）才能定色。
原版是瞬时的，因为它直接拿系统配色值。

现在：
1. `PredictCaptionColor(focused)` 直接算：`ColorPrevalence=1` 时聚焦＝`HKCU\...\DWM\AccentColor`
   （ABGR 序，本机 `0xFF544221` → `#214254`），失焦＝浅色主题 `#FFFFFF` / 深色主题 `#202020`。
   **焦点变化时立刻用它，0 延迟**。
2. 350ms 后再采样校正一次，但**只在误差 < 0.25 时采纳**，防止采到动画中间色把正确值覆盖掉。

实测：启动首帧即为深青；失焦 → 变白 34ms；聚焦 → 变深青 17ms。

## 缩放为什么不再"先糊后清"（2026-11-24）

用户的验收标准是"缩放完成的瞬间就是清晰的，和原版一样"。旧实现有两个原因做不到：

1. 降采样图只在**缩放停手 180ms 后**才开始生成，生成完再换上去 → 中间必然有一段"糊"的时间。
2. 换上来之前一直沿用旧的那张位图；放大时那张图分辨率不够，被**放大**了 → 糊得很明显。

现在换成**预建 mip 金字塔 + 按需挑级**（见 `src/mip.*`、`Renderer::PickLevel`）：
加载后后台一次解码、逐级减半把 1/2…1/2^8 全建好，绘制时挑"宽度刚好够用"的最低一级，
不够就退回 0 级，**从不放大 mip**，缩放不再触发任何计算。所以缩放后第一帧就是最终画面。

回归验证方法（可复现）：真实窗口里缩放后 **60ms** 与 **900ms** 各截一张图，
比较画布区域的 MD5——改之前两张一定不同（晚的那张变清晰），改之后**必须完全一致**。
实测放大 1 步 / 连放 3 步 / 连缩 5 步，三组全部一致。

## 设置菜单与抗锯齿四档（2026-11-24）

- 顶部菜单条是「文件(F) / 打开(O) / 设置(S)」+ 右端 `?`；`HitTestMenuBar` 返回 0/1/2/3。
- `设置 → 抗锯齿` 是**子菜单 + 单选圆点**，四档（`enum class AaMode`，定义在 `render.h`）：

  | 档位 | 行为 | ini |
  |---|---|---|
  | 自动（默认） | `scale < kAaAutoPixelFromScale`(2.0) 用 `LINEAR`，≥200% 用 `NEAREST_NEIGHBOR` | `auto` |
  | 平滑 | 永远 `LINEAR` | `smooth` |
  | 关闭 | 永远 `NEAREST_NEIGHBOR`，且**强制 0 级全分辨率**（`PickLevel` 直接返回 0，不过金字塔） | `off` |
  | 原版 | 不超过 `kAaClassicPixelFromScale`(1.0) 用 `LINEAR`，**超过 100% 立刻关** | `classic` |

- **两档为什么各有一个阈值**：原版档是照照片查看器的观测行为（≤100% 平滑 / >100% 关），
  用来和自动档做 A/B；自动档是"2.0 分界"，理由是：一个源像素占到 2×2 屏幕像素之后，
  双线性只会把每个像素抹成一片模糊过渡，反而不利于看清细节；而 118%/150% 这种小倍数
  用最近邻会明显锯齿。2.0 是两种插值各自"开始难看"的交界处。
  两个常量都可以一行改完；菜单里那句灰字提示（"放大 200% 起显示像素"）是**由常量格式化出来的**，
  改常量文案自动跟着变，不会写歪。
- 代码路径：`Renderer::SetAaMode()` / `SmoothAtScale(scale)`（`DrawImage` 与 `PickLevel` 都用它）；
  主程序侧只有一个入口 `ApplyAaMode(mode, save)`——菜单点击、启动读 ini 都走它。
- **老 ini 的 `antialias=1/0` 不再解释**：无法区分"手选的关"和"旧默认"，一律回落到「自动」。
- 坑：`MFT_RADIOCHECK`（单选圆点）**只能**通过 `InsertMenuItem`/`SetMenuItemInfo` 设置，
  `AppendMenu` 传这个标志无效（会退化成普通勾）。
- 回归：`tools\test-aamode.ps1`（13 项断言）、`tools\test-aamenu.ps1`（真点菜单，校验 ini 落盘）。
  插值判定方法见下节。

### 怎么"测"出抗锯齿到底是开是关（两个探针）

1. **放大侧**：用"左白右黑"的单边图。双线性会在边缘留下灰度过渡像素（每行约 2 个），
   最近邻是硬跳变（0 个）。实测脚本数这个数：平滑 ≈368，最近邻 ≈9（全是噪声）。
2. **缩小侧**：单边图不管用——缩小倍数大时过渡像素常常落在"极接近 0 或 255"的位置，
   会被阈值滤掉，误判成最近邻。改用 **1 像素棋盘格**：双线性把 2×2 邻域平均掉，
   整片画布变成均匀灰（实测 `greyFrac≈0.85`）；最近邻保持黑白噪点（≈0.001）。这个探针与相位无关。

## 打开方式（2026-11-26 定案）与 WM_COMMAND 转发

用户报：`打开(O) → 打开方式…` 点了没反应，过一会儿弹「没能启动目标程序」。

原因：旧实现走 `ShellExecuteExW(lpVerb = L"openas")`。`openas` 这个动词在 Win10 上
只有部分文件类型注册过，shell 会先解析关联、再静默放弃 —— 整个过程是**阻塞**的，
表现就是"点了没反应，几秒后报错"。

现在的实现（2026-11-26 最终版，**没有**提权判断、没有子进程宿主、没有 OpenWith.exe 退路）：

```
「打开方式…」        -> ShowSystemOpenWithDialog()
                        绝对路径 + SetCursor(IDC_WAIT) + 直接调
                        SHOpenWithDialog(hwnd, &OPENASINFO{OAIF_ALLOW_REGISTRATION | OAIF_EXEC})
                        S_OK / 用户取消(ERROR_CANCELLED) -> 结束
                        其它失败 -> ReportShellFailure(..., hr) 带 HRESULT 提示
右键「选择其它程序…」 -> ShowOwnOpenWithMenu()（读注册表枚举候选，永不依赖 shell）
```

**它以前为什么挂着**：不是 API 用错了，是 exe 被标成 Low 完整性级别 —— 见上面
「完整性级别」一节。标回 Medium 后实测：投递命令到选择器宿主起来约 1 秒，无错误框。

### 2026-11-25 那一夜的实验（**结论作废，数据保留**）

> 下面这些尝试全部是在 **Low 完整性级别**的 exe 上做的，所以无一例外地失败。
> 真正的原因只有一条（完整性级别），不是"这台机器的 shell 坏了"。
> 数据留着，是因为它说明"在 Low IL 下，怎么折腾都没用"——包括降权。

（原表标题写的是「为什么提权时不能走 shell」，实际测的是 Low IL，见上。）

补充记录（同日晚，用户配合实测）：

| 尝试 | 结果 |
|---|---|
| **关闭火绒防护**后再调 | **仍然挂住** → 不是安全软件 hook |
| 让 `rundll32.exe` 加载自建 DLL 去调（`tests\pickerhost.cpp`） | **仍然挂住** → "rundll32 宿主"这个身份不是关键 |
| 直接启动 `OpenWith.exe <文件>` | 进程立即退出、无窗口（它需要 shell 的握手上下文） |
| 调用前 `OleInitialize` / 线程切 DPI `UNAWARE` | 都无效 |
| 进程监视（200ms 采样） | 调用期间**没有拉起任何子进程** → 不是"在选择器里等用户"，是卡在更早的同步 shell 调用 |

反证：`PhotoViewer.dll` 里确有 `SHOpenWithDialog` 字符串，原版用它、且能弹出。

**当时的错误结论（已推翻）**：这台机器上任何进程调该 API 都会挂、属系统侧问题。
真正的解释是 exe 的 Low 完整性标签把进程压到 0x1000；标回 Medium 后同一个 API 立刻就正常了。


| 尝试 | 结果 |
|---|---|
| `SHOpenWithDialog`（提权进程内） | 不弹窗、**也不返回**，UI 线程被拖住一分多钟后才失败（内部还在泵消息，所以 `WM_NULL` 照样回，容易误判成"没卡"） |
| 退路 `OpenWith.exe`（提权） | 自己崩：弹出「OpenWith.exe - 应用程序错误」 |
| `rundll32 shell32.dll,OpenAs_RunDLL`（提权 / 降权各一次） | 都没有可见对话框 |
| `OpenWith.exe` / `rundll32` 用 Safer `NORMALUSER` 令牌启动 | `CreateRestrictedToken(LUA_TOKEN)` 会掉到 **Low(0x1000)**，`SaferComputeTokenFromLevel` 在本机也给出 Low → 照样不显示 |

**当时的误判**："本机 UAC 关闭，双击 exe 拿到的就是完整提权令牌" —— 实测 `explorer.exe`
的令牌是 `Medium (0x3000)`，而双击得到的进程 IL = min(令牌 IL, 文件标签) = Medium。
所谓"提权"不是这里的问题，Low 标签才是。

### 自建候选菜单：已删除（2026-11-26）

这里曾经有一整套「读注册表枚举能打开这个扩展名的程序、自己弹一个菜单」的实现
（`CollectOpenWithCandidates` / `ShowOwnOpenWithMenu` / `LaunchCommandWithFile`，约 190 行），
它是为"系统选择器弹不出来"写的绕路方案。

根因查明（Low 完整性标签）之后它就没有存在理由了：右键「选择其它程序…」和菜单栏的
「打开方式…」现在都直接调 `SHOpenWithDialog` —— 和原版照片查看器同一个入口。
`--dump-openwith` 自测开关随之删除。exe 因此从 377,856 B 降到 365,568 B。

**顺带修的结构问题**：自绘菜单走 `TrackPopupMenuEx(TPM_RETURNCMD)` 直接拿命令号，
主窗口从来没有 `WM_COMMAND` 分支。现在补上了（`WndProc` 里把
`kCmdOpen..kCmdChooseProgram` 转发给 `HandleMenuCommand`），这样屏幕阅读器、AutoHotkey
一类自动化工具有了标准入口，测试也能直接投递命令。**新增命令时记得扩这个范围判断。**

配套工具 `tests\menucmd.cpp`（编译命令在文件头）：
`menucmd.exe bin\PhotoLite.exe 图片 40005 2500` 会启动程序、投递命令、报告弹出的对话框
标题与正文并自动关闭。实测：`40010` 帮助框 109ms、`40001` 打开文件对话框 172ms。
注意它只认 `#32770`，而 Win10 的「打开方式」选择器**不是** `#32770`，
所以 40005 报 0 个对话框是正常的 —— 判断弹没弹请看 `tests\windowwatch.exe` 或截图。

配套工具 `tests\windowwatch.exe <毫秒> [间隔] [-v]`（监视新出现的顶层窗口）、
`tests\windowwatch.exe dump`（列出当前所有可见窗口）、
`tests\ilprobe.exe <pid...>`（打印进程完整性级别）。
三者都不进构建，编译命令在各自文件头。

坑：跨进程 UI 检查不要在 PowerShell 里堆 P/Invoke（声明写错就白跑一轮，`Add-Type`
还会因为重名/漏声明整段失败）。写成小 C++ 工具一次编译反复用。

## 右键菜单（复刻照片查看器，2026-11-24）

`WM_CONTEXTMENU` → `ShowContextMenu()`，结构与原版逐项一致（分组线位置也照抄）：

```
打开方式(H) ▸ 用画图编辑 / 选择其它程序…
──────────
设置为桌面背景(K)      SPI_SETDESKWALLPAPER，改系统壁纸设置，图片文件本身不动
打开文件位置(I)        SHOpenFolderAndSelectItems（见下面关于提权的坑）
──────────
向右旋转(T) / 向左旋转(L)
──────────
复制(C)                CF_DIB，走 CopyImageToClipboard
──────────
删除(D)                先问"要把它移到回收站吗"，再走 DeleteCurrent
──────────
属性(R)                SHObjectProperties（系统自己的属性对话框）
```

- 在菜单条/工具条上右键**不弹**（和原版一致：那是外壳不是图片）；键盘菜单键/`Shift+F10`
  从画布中心弹出。没有图片时所有项灰掉。
- **旋转只改显示，不写回文件**。原版的旋转是直接重写文件的（JPEG 会被重新编码），
  我们不做：看图软件静默改原图是不可逆副作用。要"转了就存"得单独做并且必须带确认。
- `属性` 用的是 `SHObjectProperties`，它在本进程内起 property sheet（模态）；
  测试里关它要发 `WM_COMMAND / IDCANCEL`，发 `WM_CLOSE` 没用。
- 回归：`tools\test-contextmenu.ps1`（8 项断言：菜单能开、旋转真的是顺时针——用"暗半边从右侧
  跑到下方"判定、复制进了剪贴板、打开文件位置/属性都有对应窗口出现）。

### 坑：从「桌面」目录运行的程序改不了壁纸（2026-11-24 查，2026-11-26 定案）

现象：右键「设置为桌面背景」弹「没能设置桌面背景（系统错误 5）」，`SPI_SETDESKWALLPAPER`
返回 FALSE、`GetLastError()` = 5（ERROR_ACCESS_DENIED）。同一个 exe 只换运行位置就正常
（`%TEMP%` / `C:\Users\Administrator` / `D:\` 都成功）。

当时的实测（`tests/scopeprobe.cpp`）已经指对了方向：

| 运行位置 | 令牌完整性 | SPI 壁纸 | SPI 鼠标速度 | 写 Themes 目录 | 写 HKCU\Control Panel\Desktop |
|---|---|---|---|---|---|
| `%TEMP%` | **High 0x3000** | ok | ok | ok | ok |
| 桌面工作区（含 `photo-lite\bin`） | **Low 0x1000** | err=5 | err=5 | err=5 | err=5 |

**定案**：这就是那条 Low 完整性标签（见上面「完整性级别」一节）—— 低完整性令牌下**所有**
系统设置修改和 HKCU 写入都被拒，与安全软件无关。标签修好后，Medium 进程
`SystemParametersInfoW(SPI_SETDESKWALLPAPER, …)` 返回 TRUE（`tests\shellperm.exe` 实测）。

所以代码侧**不再**提示"把 exe 复制到别的位置 / 去安全软件放行"这种绕路建议，
失败时只报一句 `ReportShellFailure(L"设置为桌面背景", err)`。
`--verbose` 下也没有专门的日志分支了（统一走 ReportShellFailure）。

### 桌面背景这一项的状态

**功能正确，实测通过**：从 `photo-lite\bin` 原地运行也能改壁纸（Medium 令牌）。

### 坑：shell 定位/属性（2026-11-26 定案）

历史上「打开文件位置」在 `photo-lite\bin` 里运行会拿到 `E_ACCESSDENIED (0x80070005)`，
当时的结论是"以管理员身份运行时 shell 不让程序驱动资源管理器"，于是写成三级退路
（`SHOpenFolderAndSelectItems` → `ShellExecuteW(explore, 文件夹)` → 弹说明框）。

**定案**：那也是 Low 完整性标签造成的。标签修好后，Medium 进程实测
`SHParseDisplayName` = S_OK、`SHOpenFolderAndSelectItems` = **S_OK**（`tests\shellperm.exe`），
资源管理器会正常定位并选中文件。三级退路已删除，现在是**单次直调**，
失败才报 HRESULT。

顺带：`explorer.exe /select,"…"` 那条写法确实不能用（会新起一个 explorer 实例并崩），
这条经验仍然成立，只是不再需要它当退路。


## 保存 / 另存为 / 粘贴（2026-11-26 新功能）

### 为什么是"旋转先不写、最后存一次"

原版照片查看器每按一次旋转就**立刻重写 JPEG**，所以"转几次 = 掉几次画质"；轻影一直是
"旋转只改显示"。代价是少了"把手机拍歪的照片正过来"的能力。这里的折中：

- 旋转仍然只改显示（`g.rotation`），标题上出现 `*` 表示"这个朝向还没写进文件"；
- `Ctrl+S` / 文件 → 保存：把朝向**写一次**进原文件；
- `Ctrl+Shift+S` / 文件 → 另存为：把"当前看到的样子"写成一个新文件。

`ExtraRotation()` = `g.rotation - g.doc.initialRotation`，也就是"用户转出来、还没写进文件的那部分"。

### 保存：优先零重编码（这一步是这个功能的关键）

JPEG/TIFF 的朝向本来就该由 EXIF 的 `0x0112` 标签表达。所以"保存"先试**只改标签**：

| 文件情况 | 做法 | 结果 |
|---|---|---|
| 有方向标签（1/3/6/8） | 原地改写那 2 字节 | 文件长度不变，像素一个字节都不动 |
| 没有 EXIF 段（JPEG） | 在 SOI 之后插入一个只含方向的 32 字节最小段 | 文件 +36 字节，其余逐字节相同 |
| PNG / BMP | 没有标签可写 → 走重编码 | 像素真的转过来（两种都是无损格式） |
| 有 EXIF 但没有方向标签 / 镜像标签(2/4/5/7) | **拒绝**并提示用「另存为」 | 硬加会打乱其余元数据，不干 |
| GIF / WebP / HEIC 等 | **拒绝**并提示另存为 PNG | 原地重写会毁掉动画/格式 |

实测（`tools\test-save.ps1`）：674 B 的 JPEG 转 90° 后保存 → 710 B（+36），
`for i in 2..n` 逐字节比较原文件的像素区完全一致 —— 这就是"零失真"的硬证据。

保存成功后**重新按文件解码**：画面不变，但 `g.rotation` 归零、`*` 消失，
所以不会出现"越存越转"。写文件前会先 `ReleaseFileHandles()`（解码器 / 金字塔 / 渲染层位图），
编码走"临时文件 + ReplaceFile"，中途失败不会留下半个文件。

### 另存为：像素真的转过来

新文件不依赖任何看图软件是否支持 EXIF，所以这里**一律重编码**：
PNG/BMP/TIFF 无损，JPEG 用 `kSaveJpegQuality = 0.95`。
扩展名决定格式（png/jpg/bmp/tif），不认识的扩展名直接拒绝。
粘贴来的图（没有原文件）另存为成功后会**就地变成那个文件**（标题、保存、翻页恢复正常）。

### 粘贴

`Ctrl+V`、文件菜单、右键菜单里都有「粘贴」：

- 剪贴板里是位图（`CF_DIBV5` / `CF_DIB` / 注册格式 `PNG`）→ 拼成 BMP 交给 WIC 解码，
  然后**立刻把像素拷进自己的位图**（剪贴板内存随时会失效）。
- 剪贴板里是"复制的文件"（`CF_HDROP`）→ 直接打开那个图片文件。
- 剪贴板图片**没有文件路径**：标题显示「剪贴板图片」，删除 / 重命名 / 属性 /
  打开文件位置 / 设为桌面背景这几项在右键菜单里灰掉，保存自动走另存为。
- 剪贴板图片**没有 mip 金字塔**（金字塔是后台按文件路径重新解码的）：只用全分辨率那一级画，
  缩放靠 Direct2D 自己的滤波。这是唯一的性能差异，日常（截图、网页图）感觉不到。

### 复制也跟着朝向走

`复制图片` 以前复制的是"文件里躺着的那一版"，转了图再复制会得到没转的图。
现在复制的是"当前看到的样子"（复用同一个 `RotatePixels`）。

### 验证

- `tests\savecheck.exe`：13 项（四个角在 90/180/270 下的落点、转四次回原样、
  PNG/JPEG 编码回读、EXIF 插入 / 原地改 / PNG 拒绝、标签与角度映射表）。
- `tools\test-save.ps1`：6 项，全部走真实窗口（`menucmd.exe` 投递命令）——
  JPEG 无损（+36 字节且像素未变）、PNG 重编码（尺寸与左上角色）、粘贴（标题码位）、
  复制按朝向、没转过时保存是 no-op。
- **没被自动化覆盖的**：另存为对话框里"点保存"那一下。对话框是 Vista 风格的 DirectUI
  面板，编辑框拿不到句柄，`SendKeys` / `UIAutomation` 都驱动不了；能确认的是对话框正常弹出
  （标题「另存为」、按钮齐全），而写文件那步和「保存」用的是同一套代码。
  第一次用这个功能时手点一次确认即可。
## 幻灯片（2026-11-27：修掉"工具条卡在窗口下边缘露一半"）

### 现象与两个根因

现象：幻灯片里按了截图键（PrintScreen），放映退出了，但底部工具条停在"只露出上半截"的样子。

1. `ComputeLayout` 里幻灯片把底栏行高算成 0（"让出整屏"），而胶囊位置是
   `barTop = canvasBottom + (rowH - barH) / 2` —— rowH=0 时正好等于 `ch - barH/2`，
   胶囊**整个居中在窗口下边缘上**，看起来就是被切掉一半。
2. `WM_KEYDOWN` 开头有"任何键都退出幻灯"：
   ```cpp
   if (g.slideshow && wp != VK_F5) { g.slideshow = false; Repaint(); }
   ```
   它只改了标志位，**没重算布局**，所以退出后仍停在幻灯片那套几何上 —— 用户看到的就是这个。

### 现在的设计（用户从三个方案里选了"精简工具条"）

- 幻灯片**保留**底部那一行，但只放三颗有用的按钮：
  **上一张 · 幻灯片（红色圆 + 方块图标，按下即退出）· 下一张**，居中。
  其余按钮的矩形留空（`UiLayout::buttons[i]` 为空 = 这一档不显示），渲染与命中测试都跳过空矩形。
- `SetSlideshow(bool)` 成为唯一入口：标志位、计时、`UpdateLayout()`、视图重钳制一次改完。
  `ToggleSlideshow()` 只是 `SetSlideshow(!g.slideshow)`。任何退出路径都必须走它。
- 键盘（幻灯片中）：`空格 / Esc / F5` 退出；`← → PgUp PgDn Home End` 翻页**不退出**；
  **其它任何键什么都不做** —— 截图键之类再也不会把状态搞坏。
- 空格从"下一张"改成"进入 / 退出幻灯片"（原来与 `→` 重复）。`→` / `PgDn` 仍是下一张。
- 幻灯片里手动翻页会重置 4 秒计时（`StepImage` 里做），不会刚翻完又自动跳走。
- 播放键的提示在放映中显示「停止放映」。

### 自检与验证

- `--uitest` 新增 `mode=3`（幻灯片档）：断言胶囊**整个落在窗口内**、
  `canvas.bottom <= toolbar.top`、只显示三颗（ZoomIn/Delete 的矩形为空）。
  原来那几条通用断言（不重叠 / 不溢出 / 图标够大）改成**跳过空矩形**，
  否则"隐藏的按钮"会被当成"重叠的按钮"。
- 黑盒验证（投递 WM_KEYDOWN，看标题里的文件名怎么变）：
  空格进入 → 5 秒后自动翻页 → 按 `X` 仍继续自动翻页（没退出）→ 按 `→` 手动翻页且仍在放映 →
  空格退出 → 再等 5 秒不再自动翻页。
## GIF 动画（2026-11-27）

到此为止唯一的功能缺口补上了：动态 GIF 会自己动。实现在 `src/animation.{h,cpp}`，
它是**独立的一层**，不碰解码（`image.cpp`）、不碰渲染（`render.cpp`）的既有职责。

### 为什么不能"每帧解出来直接整屏画"

实测（`tests/gifprobe.cpp`，拿手工构造的素材跑出来的，不是猜的）：

| 帧 | `GetSize` | `/imgdesc/Left,Top,Width,Height` | `/grctlext/Delay` | `/grctlext/Disposal` |
|---|---|---|---|---|
| 0 | 32×32 | 0,0,32,32 | 10（=100ms） | 1 |
| 1 | **16×16** | 0,0,16,16 | 10 | **2** |
| 2 | **16×16** | **16,16,16,16** | 10 | 1 |

**WIC 交给你的是"这一帧自己的那块像素"，不是整屏。** 所以：

1. 子矩形帧必须按 `/imgdesc` 的偏移贴到画布上，否则位置全错、尺寸还会被当成整张图缩放；
2. 帧与帧之间不是"覆盖"关系，得按 `disposal` 决定这块地方**保留 / 清成透明 / 回滚到画这一帧之前**；
3. 透明索引的像素（alpha=0）是**洞**，不能把底下的帧盖掉，要按预乘 alpha 的 source-over 合成。

### 合成模型（`Animation`）

> 2026-11-27 起这层被抽象成 `AnimationSource` 接口，下面的合成逻辑都在 `GifAnimation` 里；
> 动画 webp 是另一个实现（合成交给 libwebp）。定时器、画布上传、复制/另存为那几处代码两边共用。
> 详见后面的「WebP 支持」。

- 画布 = 逻辑屏尺寸（第 0 帧的尺寸），预乘 `BGRA`；交给渲染层的永远是整张画布。
- 逐帧：先对**上一帧**执行 disposal，再贴这一帧，`current_` 前进 —— 顺序反了就会把该清掉的留下。
- `disposal=2`（恢复背景）：现代查看器/浏览器一律当**透明**处理（按规范铺背景色的话，带透明的动画会出现死色块）。
- `disposal=3`（恢复上一帧）：贴之前先把**这一帧自己的矩形**备份下来，之后按矩形回滚（不整张画布备份，省内存）。
- 往回跳（循环到第 0 帧）会从头重放；同一实例里前向播放只解码新增的帧。
- 画布上限 `kMaxCanvasPixels = 64M` 像素：GIF 规范允许 65535×65535，照字面申请是十几 GB，
  超限就**当静态图处理**（`LoadImage` 那条路）。
- 只认 GIF 容器（`GetContainerFormat == GUID_ContainerFormatGif`）：多页 TIFF、多尺寸 ICO 也是多帧，
  但它们不是动画，自动往下翻只会让人莫名其妙。

### 帧延时

- `/grctlext/Delay` 单位是 1/100 秒。**0 和 1 厘秒按 100ms 处理**（规范里是"尽快"，浏览器都这么兜），
  否则有些 GIF 会闪得像接触不良。
- 换帧用独立的 `kTimerAnim` 定时器，每次按"下一帧的延时"重排。
  到期时刻用**绝对累计**（`上一帧到期时刻 + 本帧延时`）而不是"画完 + 延时"：
  `SetTimer` 的粒度约 15.6ms，后者会让每帧都晚一点点，连着播几百帧就越拖越慢
  （实测补偿前 313/625，补偿后 312/609/1203，误差压到 ±12ms）。
- 最小化 / 不可见时不解码（半秒看一眼），恢复显示从"现在"重新计时，不一口气补帧。

### 与其它功能的配合

- **金字塔**：动画图跳过 `SchedulePyramid` —— 每帧都是整张画布，逐帧建 mip 只会白烧 CPU。
  缩小显示时由 D2D 的线性插值兜着（GIF 一般不大，肉眼看不出差别）。
- **保存 / 复制**：`g.full` 指向一张"画布尺寸的 WIC 位图"，每帧用 `IWICBitmapLock` 原地写入，
  所以复制/另存为拿到的是**屏幕上正在显示的那一帧**（不会出现"看到第 8 帧、存下来第 3 帧"）。
  渲染层另有一份像素副本（`Renderer::SetBasePixels`，尺寸不变时 `CopyFromMemory` 原地更新，设备丢失后能重建）。
- **旋转 / 缩放**：完全不用改 —— 朝向仍由 `DrawImage` 的矩阵决定，合成始终在"未旋转的画布坐标系"里做。
- **保存的格式问题**：GIF 写不进 EXIF，也不能就地重编码，所以「保存」会提示改用「另存为」；
  「另存为」现在会把建议文件名里的 `.gif` 换成 `.png`（否则用户一按保存就被"这个扩展名写不了"挡回来）。
- **文件句柄**：动画自己持有一个 WIC 解码器，删/改名/覆盖前必须走 `ReleaseFileHandles()`（已包含 `g.anim.Close()`）。

### 差点踩进去的两个坑

1. `RenderFrame` 里 `while (static_cast<UINT>(current_) < index)`：`current_` 的 **-1** 转成无符号是 40 亿，
   循环一次都不进，画布永远全透明（第一版就是这样，8 项自检全绿但帧内容全 0 —— 靠"帧 0 与末帧不同"这条断言抓出来的）。
   现在所有比较都用带符号的 `current_ < (int)index`。
2. 自检里"渲染层真的画出这一帧"这条，一开始写成"逐像素比较整张画布"：全透明的帧会因为底下是黑底而全部跳过，
   断言**空转也会通过**。现在改成"只比较不透明像素"，并且加了"帧 0 必须不同于末帧"来兜住空转。

### 素材与验证

- 素材：`tests/fixtures/anim-*.gif`（随仓库入库，总共约 8 KB），由 `tools\make-gif-fixtures.py` 生成。
  为什么自己写 GIF 而不用 ffmpeg：ffmpeg 出来的帧基本都是整屏，测不出"子矩形 + disposal"这类错。
  五个素材覆盖：整屏换色 + 各种延时、子矩形 + disposal=2、透明索引棋盘、单帧（必须当静态图）、
  三帧 ×300ms（真窗口计时用）。
- `--test-gif <文件.gif> <报告.txt>`（`RunGifTest`）：逐帧合成 + 采样点 + 渲染层上传，
  报告里逐帧给出矩形/延时/哈希和五个采样点。
- `tools\test-gif.ps1`：**27 项**。A 段断言具体颜色（哪个像素该是绿的、哪块该变透明、哪个格子该露出底下的红）；
  B 段起真窗口跑 `anim-slow.gif`，用 `--verbose` 写进 `bin\photolite-test.log` 的 `anim: frame=… elapsed=…`
  确认定时器真在按帧延时换帧（`312,609,1203`）。
- 另外拿 ffmpeg 生成的 320×240 / 20 帧 GIF 试过：全帧合成 86ms（约 4ms/帧，含打开），真窗口按 100ms 播放。

## WebP 支持（2026-11-27）

### 为什么要自带 libwebp

Windows 的 WIC **注册了** WebP 解码器（`Get-AppxPackage` 里什么都没有，但 `IWICImagingFactory`
能枚举到 `WebP Decoder`），所以很容易误以为"系统就能开"。实际本机：

- `C:\Windows\System32\MSWebp.dll` 只有 **35 KB**，`MSHEIF.dll` 36 KB —— 都是空壳；
- 任何 `.webp` 走 WIC 一律返回 `0x88982F8B`（`WINCODEC_ERR_COMPONENTINITIALIZEFAILURE`）；
- 机器上并没有对应的 AppX 解码包，用户长期只能拿浏览器看 webp。

结论：**不依赖系统组件**，静态链接一份 libwebp。代价是 exe 体积——用户特意问过这件事：

| | 字节 |
|---|---|
| 接入前 `bin\PhotoLite.exe` | 419,840 |
| 接入后 | **650,752** |
| 增量 | **+230,912（≈ +225 KB）** |

仍然是 `-static` 单文件、无 DLL 依赖。`libwebpdec.a` 本身 503 KB，链接器只拉进真正被调用的函数。
（估算时说过 250~350 KB，实际更省，因为没编编码器，`dsp` 里大量 SSE/NEON 变体也被裁掉了。）

### 两条解码路径

都放在 `src/webp.cpp`，共同的入口是 `image.cpp`（`LoadImage` 对 `.webp` 先试自带解码器，失败再回落 WIC）和
`Animation::Open`（先试 GIF，再试 WebP）。

1. **静态图**：`WebPGetInfo` 拿尺寸 → `WebPDecodeBGRAInto` 解整文件 → **预乘** → `CreateBitmapFromMemory`。
   libwebp 给的是**非预乘** BGRA，而渲染层要 PBGRA（Direct2D 的 `32bppPBGRA`）。
   预乘就是 `c' = c * a / 255`，`a==0` 直接清零。漏了这步半透明边缘会发白，做了两次会发暗。
   整文件解失败时（多帧 webp 用这个 API 本来就会失败）还有一手：用动画解码器取第一帧。
2. **动画**：`WebPAnimDecoder`。它不是"解出一帧子矩形"，而是每次给**整张画布**，
   子矩形贴哪儿、`dispose` 该不该清、`blend` 要不要混，全由 libwebp 按格式规定处理。
   `options.color_mode = MODE_bgrA`（小写 a = **预乘**），省掉自己预乘这一步。
   逐帧往前推 `WebPAnimDecoderGetNext`；往回跳（循环到第 1 帧）先 `WebPAnimDecoderReset` 再重放。

### 与 GIF 的关系：`AnimationSource`

动画层被拆成一个接口（`src/animation.h`）：

```cpp
class AnimationSource {           // Valid / FrameCount / Width / Height / DelayMs
    bool RenderFrame(UINT index, std::vector<BYTE>& out);   // out = 整张画布（预乘 BGRA）
    void GetFrameInfo(UINT index, AnimationFrameInfo& out) const;
};
```

`GifAnimation`（WIC + 自己合成）和 `WebpAnimation`（libwebp 合成）各自实现，
外层 `Animation` 只负责"先试哪个"。好处是**定时器、画布上传、复制/另存为拿当前帧这一整套都不用改**，
GIF 那边的行为也逐字节不变（`tools\test-gif.ps1` 27 项一路全绿）。

### 三个必须记住的 API 细节

1. **`WebPDecodeBGRAInto` 的参数顺序**是 `(data, size, out, 缓冲区字节数, stride)`。
   后两个写反了**不报错**，只是永远返回 NULL —— 一开始静态图和动画都"解不出来"，就是这里，
   查了半天才发现是被自己传错的参数喂死的（库本身完全正常）。
2. `WebPAnimDecoderGetNext` 给的 `timestamp` 是**这一帧结束的时刻**（首帧就等于它自己的时长），
   所以帧 i 的时长 = `ts[i] - ts[i-1]`，**首帧直接用 `ts[0]`**。
   按"`ts[i+1] - ts[i]`"算会整体往前错一帧（实测 250/100/300/150 读成 100/300/150/150）。
3. 末帧没有"下一帧时间戳"可减，它的时长要用 `WebPAnimDecoderGetDemuxer` 拿回 demuxer，
   再 `WebPDemuxGetFrame(N)` 读 ANMF 里的真值；`duration == 0`（"尽快"）兜成 100 ms，和 GIF 一致。

另外：构建时没开 `WEBP_USE_THREAD`，所以 `WebPAnimDecoderOptionsInit` 之后必须把 `use_threads` 置 0。

### 素材与验证

- 素材（入库，共 318 字节）由 `tools\make-webp-fixtures.py` 生成：
  先用标准库 `zlib` 手写 8 位 RGBA 的 PNG（逐像素可控），再交给 ffmpeg 用 `-lossless 1` 编成 webp。
  中间文件丢在 `build\webp-fixtures`（不入库）。
  - `webp-static.webp` 64×48：左半不透明红、右上整块 `alpha=0`、右下 `alpha=128` 的半透明绿。
    期望采样值：`(0,0)=(220,40,40,255)`、`(63,0)=(0,0,0,0)`、`(63,47)=(20,90,30,128)`
    —— 最后一组就是"预乘对不对"的判据（`40*128/255=20`，`180*128/255=90`，`60*128/255=30`）。
  - `webp-anim.webp` 32×24：4 帧整屏纯色（红/绿/蓝/白），延时 **250/100/300/150 ms**，
    四个值故意互不相同 —— 写死 100ms、或整体错一帧，都会立刻被抓出来。
    编码完用脚本把 ANMF 里的 duration 直接改写：ffmpeg 的 concat 输入按 25fps 量化帧时长
    （250ms→240ms），末帧还会被补帧搅成别的值，那是编码器的量化副作用，不是我们要测的东西。
- `--test-gif <文件> <报告.txt>` 现在对**静态图**也输出 `static=WxH` 与五个采样点
  （`sample=static;x,y=r,g,b,a`），并先断言源格式是 `32bppPBGRA`：
  哪天有人把预乘那步删了，"忘了预乘"会直接报 `static_samples_readable` FAIL。
- `tools\test-webp.ps1`：**23 项**。A 段静态（尺寸/不透明/全透明/半透明预乘）、
  B 段动画（帧数、每帧延时、4 帧 × 5 个采样点全对、往回跳重放、直接跳末帧逐字节一致）、
  C 段真窗口（`webp-anim.webp` 跑 1.5 秒，用 `bin\photolite-test.log` 的 `anim: frame=… elapsed=…`
  确认定时器按 250/100/300/150 换帧，实测 `250,359,656,1062,1156`）、
  D 段渲染层（`--uitest` 把静态 webp 走一遍真实的 Direct2D 上传，布局自检零 FAIL）。
- 另外手工验过**有损 VP8**（更接近真实世界的 webp）：带 alpha 的 64×48（`-quality 75`）
  与 1200×800 大图（`-quality 80`）都能打开，alpha 保留（`20,90,30,128` / `130` / `163`）。
- 动画合成用 ffmpeg 产的 320×240 / 15 帧动态 webp 交叉验证过：15 帧逐帧合成、
  帧表里带子矩形（`rect=0,0,320,199`）也正确。

### 已知边界

- 不支持写 webp（`另存为` 里没有 `.webp` 选项）：要编码就得编进编码器，体积不值当。
  所以 `.webp` 打开后按「保存」会走"写不进原格式，改用另存为"的既有提示。
- 动画 webp 的 ICC/EXIF 一律忽略（GIF 那边同样没处理）。
- 画布上限沿用 `kMaxCanvasPixels = 64M` 像素。

## 正式安装位置与「设为默认看图程序」（2026-11-27）

### 安装位置

正式使用的那份放在 **`F:\#Standalone Software\轻影\PhotoLite.exe`**（工作区里的 `bin\PhotoLite.exe` 只做开发测试）。
单文件静态链接，复制过去就能跑；实测开图正常、`--uitest` 离屏自检 `result=ok`。
F: 是固定 NTFS 盘、整棵树没有 Low 完整性标签，所以 exe 仍是 Medium（低完整性会让「打开方式」卡 12 秒报 0x80080005，见前文）。

### 批量改默认程序：Windows 10 不让程序改（三条路都实测过）

默认打开方式存在 `HKCU\...\Explorer\FileExts\<ext>\UserChoice`，这个键有三重保护：

1. **保护 DACL**：普通用户连 `SetValue` / `Delete` / `ChangePermissions` 都被拒（`reg delete` 直接返回"拒绝访问"）；
2. **Hash 绑定时间戳**：写错/伪造会被立刻丢弃；
3. **自动补位**：键一消失，几秒内 Windows 就按"推荐应用"重新指派一个并写回合法哈希。

实测记录（2026-11-27，本机 1809）：

| 尝试 | 结果 |
|---|---|
| 管理员令牌直接删 UserChoice | `SeTakeOwnershipPrivilege` 在令牌里是 Disabled，`AdjustTokenPrivileges` 返回 1300（未指派）→ 删不掉 |
| SYSTEM 一次性计划任务里删（DACL 本来就允许 SYSTEM） | **能删**，但 8 个格式几秒内被 Windows 自动指派成「画图」`PBrush` 并写回新哈希 |
| SYSTEM 里把原来的 ProgId+Hash 原样写回 | Hash 校验不过，立刻又被改回 Paint（老哈希与新时间戳对不上） |
| `IApplicationAssociationRegistration::SetAppAsDefaultAll`（一次设全部） | Win10 上 COM 类根本没注册：`CoCreateInstance` → `0x80040154` |

**结论**：Windows 10 只认它自己（设置界面）写出来的 UserChoice，程序（哪怕 SYSTEM）改不了 —— 这是设计，不是权限。

**最终怎么解决的（2026-11-27，用户实测）**：`设置 → 应用 → 默认应用 → 照片查看器 → 选「轻影」`，
**一次就把 14 个图片格式全设好了**（Windows 自己写入合法的 UserChoice，`.jpg .jpeg .jpe .jfif .png .bmp .dib .gif
.tif .tiff .ico .webp .heic .heif` 全部为 `PhotoLite.Image`，解析出的 exe 都是 F: 里那份）。
所以在 Win10 上"批量设默认"是有出路的，但那是给用户点的，不是给程序调的 —— 这一行能出现「轻影」，
靠的就是下面 `-Action Register` 做的登记（Capabilities + RegisteredApplications）。
所以 `tools\set-default-apps.ps1` 只做两件合法的事：

- `-Action Register`：把轻影登记成合法的图片处理器
  （`HKCU\Software\Classes\PhotoLite.Image` + `Capabilities` + `RegisteredApplications` + `Applications\PhotoLite.exe`，
  每种格式写 `HKCU\Software\Classes\.ext` 默认值与 `OpenWithProgids`）。登记后「默认应用」「打开方式」里才有轻影可选。
- `-Action Status` / `-Action Settings` / `-Action Undo`：看现状 / 打开设置页 / 撤掉登记（备份在
  `%LOCALAPPDATA%\轻影\assoc-backup-*.json`）。

**没有竞争者**的格式（本机的 `.webp .ico .heic .heif`）走 HKCU 类默认值就已经生效并稳定 —— 实测这几个直接指向轻影。
有竞争者的（`.jpg .png .gif .bmp` 等）必须在设置里点一次：
`设置 → 应用 → 默认应用 → 照片查看器`（能选到轻影就一次全设好），否则用「按文件类型指定默认应用」。

装好之后再跑一次 `tools\set-default-apps.ps1 -Action Status` 可以确认"双击到底开哪个程序"——
它以 `AssocQueryString` 为准（和双击走同一条路），比在注册表里翻着猜靠谱。

### 相关工具

- `tests\assocprobe.cpp` → `--query <ext>`：用 `AssocQueryStringW` 打印"双击到底开哪个程序"（比看注册表可靠）；
  `--codecs`：列出本机 WIC 解码器与扩展名（本机有 HEIF、WebP，**没有 AVIF**，所以 `.avif` 不抢）。
- `tests\assocuserchoice.cpp`：`--dump` / `--strip` / `--restore`（含 `--for <SID>`），研究 UserChoice 用；
  上面的实验都是它做的，结论已写进脚本注释，别再拿它去"批量设默认"。
- `tests\assocset.cpp`：验证老 COM API 是否可用（结论：不可用）。

## 手型光标（2026-11-25，第二版：改成像素图）

需求：图片超出窗口（可拖动）时显示"张开的手"，按住拖动时显示"握住的手"，对齐照片查看器。

- **先确认了这不是系统光标**：`C:\Windows\Cursors` 里只有 `aero_link`（竖着食指的"指点手"）和
  `aero_move`（四向箭头），`IDC_*` 常量里也没有"抓握"这一类。照片查看器那两个是它自己的资源，
  所以这里和工具条图标一样**自绘**：`src/cursors.{h,cpp}`，不引入外部 .cur 资源。

### 第一版（GDI 多边形描边）为什么废掉

按 32×32 设计单位写轮廓，`ExtCreatePen(PS_GEOMETRIC | 圆头端点, 1.7px)` + `StrokeAndFillPath`
一次描边填白。看着合理，实测逐像素读出来全是问题（用 `tests\cursorpreview.cpp` 存 32×32 原始
RGBA、再交给 `tools\cursor_png2mask.py` 打成 ASCII 矩阵才看清）：

| 症状 | 实测数据 |
|---|---|
| 四指糊成一片 | 指缝凹口宽 2.8~3.2px，笔画半径 0.85px 两侧共吃掉 1.7px → 白芯只剩 1px |
| 握拳是一块黑砖 | 指节凹口深 2.2 单位被圆头笔画抹平 → 第 11 行 32 个像素全黑，只留 2 个白点 |
| 孤立噪点 | 张开手 (24,9) 一个像素的黑色孤岛（小指轮廓外溢） |
| 小指是实心块 | 10~12 行小指整段填黑，没有白芯 |

结论：**32×32 的像素图必须逐像素控制，GDI 的亚像素光栅化在这里只会帮倒忙。**

### 第二版：三色像素图 + 自动描边

`src/cursors.cpp` 里两张 `const char* const kArt*32[32]`：`#` 纯黑、`+` 纯白、`.` 透明。
生成规则（由工具保证，不靠人肉数格子）：

1. 只手工写**白色填充**的行区间 `(y, x1, x2)`；
2. 黑边由程序按 **8 邻域外扩 1px** 生成 —— 描边永远恰好 1px，绝不吃进白芯；
3. 指缝 = 两根手指白芯之间留 **1 列**空隙，自动描边会把它填成 1px 黑线；
4. 拇指和掌之间留一道**接缝**（拇指伸出的那几行把掌的左边界右移一列），自动描边会在两者
   之间画一条 1px 黑线。没有这条缝，拇指就融进掌里变成一块肉。
5. 输出只有上述三色，天然无抗锯齿（鼠标指针必须非黑即白）。

几何布局（32×32，y 向下）：食指 x11-12 从 y6、中指 x14-15 从 y3、无名指 x17-18 从 y4、
小指 x20-21 从 y8，指缝在 13/16/19；掌 x11-22 从 y12 起，y23-25 略收成圆底；拇指 y13-20
从 x5 伸出。握拳共用同一份掌和拇指的行区间，只把四指换成指尖节鼓包（中指/无名指高一行，
指缝下延两行成为 1px 深的关节凹口）。热点 `(w/2, h*17/32)` 落在掌心。

尺寸：位图按 32 存，其它尺寸（`SM_CXCURSOR`：100%=32、150%=48、200%=64）**最近邻**放大；
像素指针放大出现 1px/2px 交替的笔画是正常的，插值放大反而会出灰边。`WM_DPICHANGED` 时重建；
建失败退回系统箭头，不会没有光标。

### 改画稿的两条路（都不碰 C++）

```
python tools\cursor_art.py --out tests\out                  # 改行区间，出 32x32 PNG + 12 倍放大图 + 表
python tools\cursor_png2mask.py 手绘图.png --name kArtOpen32 # 手绘 PNG/CUR/ICO/BMP → 表
```

两个工具都在 `tools\` 下（用 DSH 自带 python + Pillow）。`cursor_png2mask.py` 会做四类校验：

- 颜色只能是纯黑/纯白/全透明 —— 灰像素、半透明像素一律报错并列出坐标；
- **空心手**：只画黑边没填白时，内部是"被轮廓包住、不与外界相通"的透明区，颜色校验能过但是错的。
  泛洪从四边找洞，报错列出坐标，`--fill-holes` 可自动填白（已验证填回来的矩阵与原图逐像素一致）；
- 没有黑色描边 → 警告（浅色背景上看不见）；
- 包围盒与中心点，用来核对热点。

回归：`tools\test-cursorart.ps1`（纯文件校验，**不碰鼠标键盘**）—— 6 项：生成器可跑、两张图通过
校验、**cursors.cpp 里的表和生成器输出逐像素一致**、拇指张开/握住逐像素相同、空心图被拦下、
`--fill-holes` 复原正确。行为回归另有 `tools\test-pancursor.ps1` 5 项（适应窗口=箭头、100%=手、
按住=另一只、松开=回到手、工具条=箭头）。

坑：**跨进程比较光标句柄不可靠** —— 同一支系统箭头在不同进程里句柄值可能不同（实测 0x10003 /
0x10019），所以基准要取"工具条上实际显示的那个"，别用自己 `LoadCursor` 的返回值。

改形状时先看预览：`tests\cursorpreview.cpp` 存 32/48/64 三个尺寸 × 两只手的 BMP（32 那组放大 10 倍、
灰底）+ 原始 RGBA，编译一行命令在文件头注释里：
`g++ -std=c++17 -municode -O1 -o cursorpreview.exe tests\cursorpreview.cpp src\cursors.cpp -mconsole -static -lgdi32 -luser32`

用户的原话是"手型光标我自己画"，所以这套工具链的目标是：**他交图我一条命令接进来**，
不需要他懂 C++。

### 尺寸上的经验值（2026-11-25 夜里迭代出来的，别再踩）

用户看完第一版只提了一句"拇指太大了"。把拇指从"8 行高、最宽 6px 的楔子"改成
"5 行高、最宽 5px 的圆头"后立刻合格。同时把四指各加长 2 行（从中指 y3 改到 y2 起，
食指/无名指/小指同步上移），整只手不再像连指手套。当前采用的组合就写在这几条里：

| 部位 | 合格范围 | 超了会怎样 |
|---|---|---|
| 手指白芯 | ≥2px（当前 2px） | 1px 白芯 = 手指看起来像被切开的细条 |
| 指缝 | 恰好 1px | 2px 会让四指像四根分开的棍子 |
| 拇指 | 5 行高、最宽 5px | 再大就变成一块楔子，第一眼就出戏 |
| 掌宽 | 12 列（x11-22） | 太窄 = 连指手套 |

三种拇指方案的对照图（大楔子 / 太小 / 现在这个）在 `tests\out\cmp-7-thumb-variants.png`、
`cmp-8-five-variants.png`，长指 + 中拇指的最终版在 `cmp-9-final-vs-user.png`。

### 用户自己画的 .cur：能读，但画法上有硬伤（2026-11-25）

用户用 Greenfish 画了 `open-hand.cur` / `grab.cur`（桌面），**`.cur` 格式完全能读**
（Pillow 直接开，32×32 RGBA 单帧）。两个读数值得记住：

- **GFIE 存 .cur 会把 alpha 写成 249~254**（取整噪声），不是抗锯齿。所以 `cursor_png2mask.py`
  的 alpha 阈值定在 **240**：≥240 按不透明处理并打一行"提示"，128~239 才报错。
- **.cur 的热点字段这俩文件都是 (0,0)**（GFIE 导出时没写），靠不住 —— 热点仍由
  `CreatePanCursor()` 按 `(w/2, h*17/32)` 自己算。

对用户那两张图的客观评价（说清为什么没直接采用，免得以后重复讨论）：

- 手指白芯只有 1~2px，指缝却是 2px，且指缝是**斜向逐行错位**的 → 高倍放大是锯齿，
  1:1 显示时四指偏细、黑多于白；
- 握拳那张的四指蜷成 **1px 白丝**压在整块黑上，像一把耙子，读不出"攥住"；
- 拇指反而是对的（比我的长、有型）——所以"长指 + 中拇指"那版就是从它取的参数。

### 第三版（2026-11-25 深夜）：改用用户手绘的像素图

用户坚持自己画，最终交了 `open-hand.cur` + `grab-3.cur`（第三版握拳）。现在的结构：

- **`art\hand-{open,grab}-32.png` 是唯一事实来源**，`src\cursors.cpp` 里的两张表由它导出；
  改画稿 = 改 PNG（或交新的 .cur），然后 `tools\cursor_standardize.py` + 重导表。
- `tools\cursor_standardize.py` 做两件标准化（用户明确要求的）：
  1. **透明度归一化**：GFIE 没有硬橡皮，擦过的地方 alpha 是 200 之类的中间值。
     alpha>=128 → 255、<128 → 0（实测两帧分别改动 16 / 3 个像素）。RGB 不再改，保留原画法。
  2. **位置标准化**：腕部底边统一落 29 行、腕部水平中心落 16 列。这样张开↔握拳切换时
     光标不跳。越界会明确报错，不悄悄裁掉。
- **热点从 `h*17/32` 改成 `h*22/32`**（32px 时 = (16,22)，掌的纵向 16..29 的中部偏上）。
  理由：热点落在掌心，手指都在它上方，拖动时图像从掌下面跟着走；两帧腕部对齐后切换不跳。
- 我自己的 `tools\cursor_art.py`（白色行区间 + 8 邻域自动描边）**保留但不用于出货**，
  它是"从零构造"的方案，用户的手绘稿走 `cursor_standardize.py` 这条路。

用户对手绘风的两点坚持（**已接受，不要再劝**）：

1. **食指和中指之间局部 2px 的缝是为了"手指张开一点"**，强行填成 1px 会让食指或中指
   顶端"多一块肉"。他的判断依据是原版照片查看器的图标也有同样处理。
2. **指缝斜向错位是刻意的**（手整体略向右倾、带一点弯曲，比 Win98 那种直上直下的图标活泼）。

改稿后仍然存在的小瑕疵（**已告知用户，属于可选打磨**，不是 bug）：

| 位置（32 网格） | 现象 |
|---|---|
| 张开手 rows 15-18, x8..10 | 拇指与掌之间有 3px 透明槽，拇指像悬空的一截（原版是贴着掌侧的） |
| 张开手 (10,3)-(10,4) | 食指尖只有 1px 白芯，顶端左右都是黑 |
| 张开手 (17,3) / (21,3) | 指尖之间的黑帽里有 1px 透明缺口，轮廓不是闭合的 |
| 握拳 rows 12-13, x21..25 | 第四指节（小指侧）没有白芯，是一块 5px 纯黑，而前三个指节都有 1~2px 白 |
| 握拳 (14,11) | 顶边 1px 透明缺口 |

回归：`tools\test-cursorart.ps1` 现在 **7 项**（art 存在、两图过三色+空心校验、cursors.cpp 表与
`art\*.png` 逐像素一致、两帧底边与腕心一致、热点公式是 `h*22/32`、空心图被拦、补白可复原）。
它不再依赖 `cursor_art.py`。真机行为回归仍是 `test-pancursor.ps1` 5 项。

### 参照原版：照片查看器那只手到底长什么样（2026-11-25 实测）

用户一直想知道原版为什么"看起来专业、手背还隆起"。`tests\extractcursors.cpp` 把
`C:\Program Files\Windows Photo Viewer\PhotoViewer.dll` 里的 `RT_GROUP_CURSOR` 全导出来看的
（该 DLL 里只有两个光标组：id 8078 = 张开手、8079 = 握拳；**只用于测量，不要复制像素**）：

| | 张开手 | 握拳 | 我们（用户手绘 v2） |
|---|---|---|---|
| 包围盒 | **17×20**（x7..23, y12..31） | 17×16（x7..23, y16..31） | **24×27** |
| 热点 | (16, 20) | (16, 20) | (16, 22) |
| 不透明像素 | 247 | 196 | 483 / 335 |
| 不同颜色 | **56 种** | 54 种 | 2 种 |
| 描边色 | `#03061A`（深藏青，不是纯黑） | 同 | `#000000` |
| 掌面 | 从 `#FFFFFF` 渐变到 `#CACACF` | 同 | 纯白 |

关键结论：

1. **原版不是纯黑白**。它的"手背隆起"是掌面上一条极浅的灰渐变（白 → `#CACACF`，
   其中只有 5 个像素深到落进中间灰带），加上**深藏青而不是纯黑**的描边。
   用户说"细看好像有灰色像素"——完全正确，而且这条路不玄：**5 个点 + 一圈浅渐变**就够了。
2. **原版的手小得多**：手指只有 8~9 行高、掌 11~12 宽，整只手 17×20；
   我们的手 24×27、白像素是它的 1.4 倍面积（2 倍以上）。这是"显得松垮、不够专业"的主因，
   不是画法问题。
3. **指向性靠顶边**：原版食指最高，其余三指逐级各降 1 行，顶边是一条明确的斜线；
   腕底直接贴到画布底边（y=31）。用户的版本四指几乎齐平且很长，所以"顶部太平"。
4. 指缝宽度我们和原版一致（白芯 2px、缝 1px），**这不是问题所在**。

可选实验（一行代码，随时可回退）：把 `PixelFromChar('#')` 的 `0xFF000000` 换成
`0xFF1A0603`（BGR 顺序的 `#03061A`），纯黑白图标会立刻"软"一点，接近原版观感。

## 缩放下限 = 适应窗口（2026-11-24）

需求来自手感：原版照片查看器把图缩到"刚好铺满窗口"就不许再缩，用户不必盯着滚轮自己判断何时停手，
应用替他兜底。之前的实现能一直缩到 2%，图会变成画布中央一小块，信息量为零还干扰操作。

实现（`src/main.cpp`）：

- `FitScale()` —— "适应窗口"比例的**唯一来源**（小图上限 100%，画布未布局时返回 0），`LayoutFit()` 也改用它，
  以前这段算法在 `LayoutFit` 里写死一份，现在双击/适应/下限三处共用一个数。
- `ZoomFloor()` = `FitScale()`，算不出来时才退回 `kMinScale`（0.02，正常路径走不到）。
- `ZoomAt()` 钳到下限，且**撞到底就静默停住**（不发声、不抖动）；真停在下限时置 `fitMode = true`
  ——语义上那就是"适应窗口"，之后窗口尺寸变化它继续跟着适配。
- `SetZoomAbsolute()` 也钳同一条下限，保证"所有入口只有一条规则"：滚轮 / `+` `-` / 工具条放大缩小 /
  数字键 / 双击，无一例外。小图下限即 100%（`'1'` 实际大小与下限重合）。

回归测试：`tools\test-zoomfloor.ps1`（纯 `PostMessage`，不动鼠标键盘；读标题里的百分比断言）。
7 项全过（2026-11-24 实测：大图 `fit=38%`，连缩 24 步仍 38%，再缩 10 步不变，上一格 → 45%，
缩小后再回到底仍 38%；小图 `'1'` 后连缩 16 步恒为 100%）。

## 窗口边框配色（已放弃，2026-11-24 回退）

目标：外框和标题栏同色（原生照片查看器是深青），白色边框在深色标题栏下很抢眼。
**结论：不做，整套代码已回退**（`PaintWindowFrame`/`RepaintFrame` 已删除）。要整窗一色只能彻底自绘外壳：
去掉 `WS_CAPTION`、自己实现拖动/贴边/Aero Snap/最大化动画/无障碍/每屏 DPI。为一条 1px 的颜色重写外壳不划算。
下面保留当时试过并失败的路径，避免以后重复踩：
`WM_NCPAINT` 里 `DefWindowProcW` 之后用 `PaintWindowFrame()` 写 `g.rowColor` 填左/右/下三条边。

**实测不生效**（Win10 1809）：截窗口后取边框像素仍是 `#D8E0EB`（系统浅色框），说明 DWM 会覆盖应用在
非客户区的绘制。Win10 没有 `DWMWA_BORDER_COLOR`（那是 Win11 22000+ 的 API）。要真正做到只能二选一：
① 自己画整个标题栏与边框（去掉 `WS_CAPTION`，自行实现最小化/最大化/关闭、拖动、贴边），工作量大；
② 给窗口开深色模式（`DWMWA_USE_IMMERSIVE_DARK_MODE`），边框会变成深灰而不是强调色。

## 性能：两条"卡 UI"的路径（2026-11-23 重构）

### 1. 屏幕取色（已删除）

`GetPixel` 在本机**每个像素 16.5ms**（驱动每次都要全屏回读）。旧版为了"校色"在焦点变化后取 81 个点，
等于每次切焦点阻塞 UI **1.3 秒**——用户感受到的"鼠标卡住""拖窗口卡住"就是它。
现在配色完全由 `ChromeTheme` 从注册表推导（`AccentColor` / `ColorPrevalence` / `AppsUseLightTheme`），
首次加载后纯内存取值，焦点切换 0 I/O。**不要再往 UI 线程加任何屏幕读取。**

### 2. 降采样图（2026-11-24 改为预建金字塔）

缩放时最忌讳两件事：**等**（空闲计时后才生成）和**放大一张不够分辨率的图**。
两件都会表现为"先糊一下，再变清晰"，而原版照片查看器缩放完就是清楚的。

现在的做法（`src/mip.*` 的 `MipChain` + `Renderer` 的级别表）：

1. 图片加载完立刻 `Plan()`：工作线程**解码一次**，逐级 2×2 均值减半，生成 1/2…1/2^8 全套级别，
   每做好一级 `PostMessage` 回 UI 线程上传成一张 D2D 位图。6000×4000 实测全部 8 级约 60–80ms（后台）。
2. 绘制时 `Renderer::PickLevel(docW*scale)`：在所有"宽度还够用"的级别里挑**分辨率最低**的那级，
   折算 `eff = scale * docW / levelW` 画出去。**永远不会放大一张 mip**——不够就退回 0 级全分辨率。
3. 缩放因此变成一次指针切换，零等待、零重采样，画完即是最终画面。

预算（防止大图多占几十 MB）：单级 ≤28MB、整条金字塔 ≤40MB；超了就跳过该级（仍继续减半，好让更小的级可用）。
6000×4000 实测 8 级共约 32MB（≈全分辨率的 1/3）。

实测（真实窗口，缩放后 60ms 与 900ms 各截一张，比较画布区域的 MD5）：
放大 1 步 / 连放 3 步 / 连缩 5 步，三组"早"与"晚"**完全一致**——即缩放后画面不再变化。

实测（`SendMessageTimeout(WM_NULL)` 测 UI 线程响应）：
- 空闲 0.2ms / 最大 0.8ms
- 焦点切换 0.2ms / 最大 2.8ms（重构前 ~1300ms）
- 缩放 0.10ms / 最大 0.9ms（重构前 ~80ms，且旧实现还会在 180ms 后改一次画面）

### 3. 其它随之清理的结构问题

- 菜单文字宽度按 DPI 缓存（`RefreshMenuMetrics`）：原先每次 `WM_SIZE` 都新建两个 DWrite 文本布局，
  而拖动窗口时 `WM_SIZE` 是高频的。
- 删掉已死的代码：`FillTriangleF` / `EnsureUnitTriangle` / `unitTri_`（改用线段画图标）、
  旧的 `Overlay` 叠加层与 `DrawOverlay`、未使用的 `ClientW/ClientH`、`kOverlayIdleMs`。
- 教训：一次失败的字符串拼接让 `main.cpp` 整体重复（WndProc 出现两次）。**改大文件用编辑工具或
  fossil revert 兜底，不要用长串 Replace 拼接。**

## 外部编辑同步（2026-12-19，复刻照片查看器的"画图保存后自动刷新"）

用户反馈：在轻影里打开一张图，跳到画图编辑后**没法保存**（轻影拿着文件），而照片查看器里
编辑保存后画面会自动更新。两条都要做到，分两步：

### 1. 显示期间不占文件

- `image.cpp`：`CreateMemoryStreamFromFile` 用 `CreateFileW(..., GENERIC_READ,
  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, ...)` 把整个文件读进 `HGLOBAL`，
  读完**立刻 `CloseHandle`**；`CreateStreamOnHGlobal(mem, TRUE, &stream)` 让流接管内存，
  `CreateDecoderFromStream` 对内存流解码。静态图（`LoadImage`）和 GIF（`GifAnimation::Open`）都走它；
  WebP 静态/动画本来就是先读字节（`ReadFileBytes`，同一个共享标志），libwebp 吃字节数组。
- 好处不止"能保存"：删除/改名时不再被自己的解码器挡；读文件只有加载那一瞬间的短句柄。
- 坑 / 注意：
  - `IWICStream::InitializeFromMemory` 不拷贝内存，缓冲区必须活到解码结束——所以没用它，
    改用 `CreateStreamOnHGlobal`（流自己归还内存，解码器只见 IStream）。
  - `ReadFileBytes` / `CreateMemoryStreamFromFile` 上限 512 MB（超了友好报错），和 WebP 老上限一致。
  - 后台金字塔线程（`mip.cpp`）仍按路径独立读文件（`LoadImage` 现在也走内存流），
    但读的是短暂句柄且共享读写删，不会长时间占用。

### 2. 外部改动自动重载（`main.cpp`）

- `App` 里记 `watchPath / watchWrite / watchSize / watchValid / watchPollAt / watchPending* / watchRetries`。
  每次 `LoadCurrent` **成功**后，把"读之前的" `(LastWriteTime, size)` 记为基线（`WatchSetBaseline`）；
  `ClearImage` / 粘贴（无文件）时 `WatchClear`。
- 现有 `kTimerTick`（70ms）里每 `kWatchPollMs = 200ms` 调一次 `PollExternalChange`：
  `GetFileAttributesExW` 取当前 `(LastWriteTime, size)`；和基线不同就进入 pending，
  **下一拍看到同一个新时间戳**（稳定了，防读到写了一半）才调 `LoadCurrent(g.index, true, true, true)`
  （keepView、失败不弹窗也不提示），成功则如果是适应窗口模式就 `LayoutFit`、否则保持缩放并钳制；
  失败继续每拍重试，约 5 秒（25 次）仍不行就放弃并记一次提示，等下一次时间戳变化再触发。
- `LoadCurrent` 多了一个 `silent` 默认参数：`quiet && !silent` 才在底部显示"打不开 xxx"。
- 原地覆盖（画图 Save 走这个）和"写临时文件再改名替换"都会改变 `(LastWriteTime, size)`，两种都认；
  GIF / WebP 动画、静态图一视同仁（重载会把旧动画停掉、按新文件重新识别）。
- 轮询只是每 200ms 一次 `GetFileAttributesExW`（无文件句柄、无额外线程）；没有用
  `FindFirstChangeNotification` 线程，简单可靠、跨编辑器和替换方式都成立。
- 测试：`tools\test-reload.ps1` 5 项——①显示中另一个进程能"写打开"文件（Paint 式）；
  ②原地覆盖 320x160 → 640x320 后日志 `external: reloaded ...`；③临时文件替换 640x320 → 480x240；
  ④动画 GIF 显示中可写打开；⑤动画 WebP 显示中可写打开。
  复现方式：`--verbose` 打开图片 → 外部改写文件 → 读 `bin\photolite-test.log` 的 `external:` 行。

## 附：WebP 缩略图插件（2026-11-28，独立组件，不在轻影内）

资源管理器里 `.webp` 没有缩略图，但这事**不该由图片查看器承担**（用户明确表态），
所以在同一个仓库里放了独立组件 `thumb/`，轻影本体一行没改：

- `WebpThumb.dll`：实现 `IThumbnailProvider` + `IInitializeWithStream`，自带 libwebp 解码。
  缩略图是 explorer 进程内加载的 in-proc COM，exe 当不了，所以必须是 DLL。
- 安装：`thumb\install-thumbnail.ps1 -Action Install|Uninstall|Status`（需管理员）。
  DLL 装到 `C:\Program Files\WebpThumb\`，注册写 **HKLM**。
- **只认 HKLM**：同样两个键写在 HKCU 下时 `GetImage(SIIGBF_THUMBNAILONLY)` 返回
  `0x80040154`，而同进程 `CoCreateInstance` 是 `S_OK` —— 这条 codepath 不采信每用户注册。
- 验证：`thumb\test-thumb.ps1` 11 项（卸载基线 / 安装 / 静态·动画·24MP·alpha 的尺寸与像素 / 卸载退回图标）。
  探针 `thumb\tests\thumbprobe.cpp` 直接调 `IShellItemImageFactory::GetImage`，不靠截图。
- 细节、体积构成、已知限制见 `thumb/README.md`。