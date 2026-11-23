# 轻影 PhotoLite

一个用 Win32 + Direct2D 写的轻量看图软件，目标是替代 Windows 自带的旧版「照片查看器」：
**同样轻快，但源码开放，可以随便加功能。**

- 单文件绿色版，**约 290 KB**（原版 `PhotoViewer.dll` 是 1.73 MB）
- 无运行时依赖：静态链接，拷到别的 Win10/11 机器直接跑
- 原生 GPU 渲染（Direct2D），大图缩放平移不卡
- 文件不关联、不写注册表、不产生配置文件

## 当前版本：0.1（核心看图）

已实现：

| 功能 | 说明 |
|---|---|
| 打开图片 | 双击 exe 拖图进来、命令行带路径、`Ctrl+O` 选择文件 |
| **拖拽打开** | 把图片或文件夹直接拖进窗口（原版没有的功能） |
| 缩放 | 滚轮以鼠标位置为中心缩放，1%–3200% |
| 平移 | 按住左键拖动 |
| 适应窗口 / 1:1 | 打开时自动适应（小图不放大，与原版一致） |
| 多图浏览 | 同目录自动排队，自然排序（`图2` 在 `图10` 前） |
| 旋转 | `R` 顺时针 90°，`Shift+R` 逆时针；自动识别 EXIF 方向 |
| 全屏 | `F11` 进入/退出，退出用 `Esc` |
| 幻灯片 | `F5` 开始/停止，4 秒一张，循环播放 |
| 删除 | 移到回收站（`Delete` 会先问一声，`Ctrl+Delete` 直接删） |
| 重命名 | `F2` |
| 高质量缩小 | 缩小显示时自动生成降采样副本（Fant 重采样），避免细密纹理出现摩尔纹 |

支持格式：JPEG、PNG、BMP、GIF（首帧）、TIFF（首页）、ICO、WEBP，以及系统装了扩展时的 HEIC/AVIF。

## 快捷键

| 键 | 作用 |
|---|---|
| `←` / `→`、`PageUp` / `PageDown`、空格 | 上一张 / 下一张 |
| `Home` / `End` | 第一张 / 最后一张 |
| 滚轮 | 以光标为中心缩放 |
| `+` / `-` | 以窗口中心缩放（按住 `Ctrl` 为微调） |
| `0` | 适应窗口 |
| `1` | 100%（一个图像像素对一个屏幕像素） |
| 双击 | 在「适应窗口」和 100% 之间切换 |
| `R` / `Shift+R` | 顺时针 / 逆时针旋转 90° |
| `F5` | 幻灯片 |
| `F11` | 全屏 |
| `F2` | 重命名 |
| `Delete` | 移到回收站（确认） |
| `Ctrl+Delete` | 直接移到回收站 |
| `Ctrl+O` | 打开文件 |
| `Esc` | 退出全屏 / 关闭窗口 |

## 构建

需要 MinGW-w64（本机在 `C:\Programming\mingw64`）：

```bat
build.bat
```

产物：`bin\PhotoLite.exe`。

## 自检与性能测试

程序内置两个不需要开窗口的模式，方便自动化验证：

```bat
:: 把渲染结果输出成 PNG，并写同名 .txt 报告
bin\PhotoLite.exe --selftest 图片路径 输出.png [宽] [高] [缩放百分比] [旋转角度] [mipK]

:: 用隐藏窗口跑一次真实 HwndRenderTarget 渲染，报告首帧耗时
bin\PhotoLite.exe --bench 图片路径 报告.txt [宽] [高]
```

例：

```bat
bin\PhotoLite.exe --selftest tests\images\big.jpg tests\out\big.png 1100 760
bin\PhotoLite.exe --bench tests\images\big.jpg tests\out\bench.txt
```

另有几个内部测试开关（会往 exe 同目录写 `photolite-drop.log` / `photolite-test.log`，正常使用不会写）：

```bat
:: 在进程内投递 WM_DROPFILES，验证拖放链路
bin\PhotoLite.exe --test-drop 图片路径

:: 验证“先释放解码器再删文件”的链路；raw = 直接永久删除（跳过回收站尝试）
bin\PhotoLite.exe --test-delete 图片路径 raw

:: 不解码直接删，用于区分“程序持有句柄”还是“外部软件拦截”
bin\PhotoLite.exe --test-del 图片路径

:: 模拟换到目标 DPI 的显示器：投递 WM_DPICHANGED（带建议矩形），
:: 把布局/字号/视图重钳制的前后快照写进 photolite-test.log
bin\PhotoLite.exe --test-dpi 144 图片路径
```

重命名（F2）对话框是真实窗口交互，自动化脚本在 `tools\test-rename.ps1`：

```bat
powershell -STA -ExecutionPolicy Bypass -File tools\test-rename.ps1 ^
    -Exe "%TEMP%\photolite-bin\PhotoLite.exe" -SrcImage tests\images\small.bmp
```

它会：开窗口 → F2 → 截图 → Esc（应取消且不动文件）→ F2 → 输入新名 → 回车 → 断言文件改名且标题更新。
**注意**：exe 必须先从 `bin\` 复制到别处再跑（火绒会拦本 exe 在项目目录里的改名/删除，见“排障”）。

## 已知限制

- **以管理员身份运行时无法使用回收站**（Windows 的既定限制）。此时按 `Delete` 会说明原因并询问是否永久删除（默认“否”）。
- GIF 只显示第一帧，**不做动画**；多页 TIFF 只显示第一页
- 不支持 WMF/EMF（Windows 元文件），原版支持
- HEIC/AVIF 取决于系统是否装了对应 WIC 解码扩展
- EXIF 方向中带镜像的两种（5/7）只按旋转处理，不做翻转
- 尚未接管系统文件关联（当前是绿色版，可后续加开关）
- 高 DPI 已验证：布局/字号/对话框几何在 96/120/144/192 下数值自洽，并在真机 125%/150%
  （含运行中切换）实测通过；`--uitest ... [DPI 缩放]` 与 `--test-dpi <DPI>` 可随时复跑

## 排障

删除文件提示“删除失败，文件可能正被其它程序占用”时，先看是不是**安全软件**在拦：
火绒、360 等 HIPS 会按程序路径/文件名拦截删除。把 exe 换个位置或加白名单即可。
用 `--test-del` 可以快速判断：如果“不解码直接删”也失败，那就是外部拦截，不是程序问题。

## 目录

```
src/            源码（main / render / image / selftest）
res/            图标、清单、资源脚本
tests/          测试图生成脚本与自检输出
tools/          图标生成脚本、重命名交互测试脚本
build.bat       构建脚本
photo-lite.fossil  版本库
```

## 界面（0.2 起）

复刻 Windows 照片查看器的外壳：

- **白底画布**（窗口态）/ **黑底无边框**（F11 全屏、幻灯片）
- 顶部菜单条：`文件(F)`、`打开(O)`，右端 `?` 帮助按钮
- 底部浮动胶囊工具条（9 个矢量图标，悬停高亮 + 中文提示，鼠标静止 2.2 秒自动淡出）
  - 放大 / 缩小 / 实际大小·适应窗口 / 上一张 / 下一张 / 播放幻灯片 / 逆时针 / 顺时针 / 删除
- 窗口大小与位置记忆在 exe 同目录的 `PhotoLite.ini`

菜单项：`文件` → 打开、复制图片、退出；`打开` → 用画图编辑、打开方式...；`?` → 帮助。
按用户要求未实现打印、电子邮件、刻录。

界面可以用离屏模式单独渲染核对，不弹窗口；最后一个参数是 DPI 缩放（默认 1.0，可给 1.25 / 1.5 / 2.0）：

```bat
bin\PhotoLite.exe --uitest 图片路径 输出.png [宽] [高] [0窗口态|1全屏态] [DPI 缩放]
```

它除了写 PNG，还会写同名 `.txt`：布局数值 + 一组自洽性检查（底栏不压画布、按钮不重叠、
命中测试与布局一致、播放钮居中……）。`result=ok` 才算通过——不用靠肉眼看截图。

