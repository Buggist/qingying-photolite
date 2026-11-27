# WebP 缩略图插件（独立组件）

资源管理器里 `.webp` 只显示通用图标，是因为 **Windows 没有给 webp 配缩略图解码器**：

- 画缩略图的是 `explorer.exe`，但**解码**不是它做的。它按扩展名去找注册的 `IThumbnailProvider`；
- `.jpg/.png` 由系统自带的 `PhotoMetadataHandler.dll`（内部走 WIC）代劳；
- `.webp` 在这台机器上既没有注册任何提供程序（`HKCR\.webp\ShellEx\{E357FCCD-…}` 是空的），
  WIC 里的 WebP 解码器又只是个 35 KB 的空壳（任何 webp 都返回 `0x88982F8B`）；
- 微软官方的 "Webp Image Extensions" 没装，而且这台机器没有 Store 客户端，装不了。

所以这里提供一个**独立的 shell 扩展**，自带 libwebp，不依赖系统任何 WebP 组件。

> **它不是轻影的一部分。** `PhotoLite.exe` 不参与缩略图：不加载它、也不被它调用。
> 装好之后即使把轻影删掉，缩略图照旧能用。轻影的源码和构建脚本一行都没为它改过。

## 为什么不塞进 exe

缩略图提供程序会被 **explorer.exe 进程内加载**（in-proc COM），这是 Windows 的硬性要求：
exe 当不了提供程序，`DllSurrogate` 那套也不适用于缩略图。所以必须是一个 DLL，
被系统"长期引用"，得放在一个不会被清理的稳定位置。

## 为什么注册到 HKLM（实测结论，别改回去）

一开始按"每用户、不改系统"的思路写在 `HKCU\Software\Classes` 下，结果：

| 注册位置 | `IShellItemImageFactory::GetImage(SIIGBF_THUMBNAILONLY)` |
|---|---|
| `HKCU\Software\Classes`（同样两个键、同一个 CLSID） | `0x80040154` = `REGDB_E_CLASSNOTREG` |
| `HKLM\SOFTWARE\Classes` | `S_OK` + 正确缩略图 |

同一进程里 `CoCreateInstance` 直接调那个 CLSID 是 `S_OK` 的，说明 DLL 和注册本身都没问题，
是**这条 shell codepath 不采信每用户注册**。所以：注册写 HKLM（需要管理员），
DLL 放 `C:\Program Files\WebpThumb\`。

## 构建

```bat
cd photo-lite
thumb\build.bat
```

- 产物：`thumb\bin\WebpThumb.dll`
- 依赖 `third_party\libwebp\libwebpdec.a`（与轻影共用同一份 vendored libwebp；
  缺了会自动调 `tools\build-libwebp.bat`）
- 纯 x64：32 位的 shell 宿主不会认（本机全是 64 位，不影响）

## 安装 / 卸载 / 状态

```powershell
# 需要管理员；HKLM 注册
powershell -NoProfile -ExecutionPolicy Bypass -File thumb\install-thumbnail.ps1 -Action Install
powershell -NoProfile -ExecutionPolicy Bypass -File thumb\install-thumbnail.ps1 -Action Status
powershell -NoProfile -ExecutionPolicy Bypass -File thumb\install-thumbnail.ps1 -Action Uninstall
```

- `-DllDir <目录>` 可以改安装位置（默认 `%ProgramFiles%\WebpThumb`）
- 如果 `.webp` 的缩略图提供程序已经被别的软件占用，安装会被拒绝；确认要替换再加 `-Force`
- 升级时若旧 DLL 正被 explorer 加载（文件锁），会自动装成 `WebpThumb-<哈希>.dll` 并把注册指向它，
  旧文件等资源管理器重启后才能删
- 装完**不需要重启 explorer.exe**：新开或按 F5 刷新文件夹即可；已缓存成图标的条目可能要多刷一次

### 已经显示成图标的旧文件：要清一次缩略图缓存（重要）

这是实测踩到的坑：**资源管理器会把"图标"也缓存进 `thumbcache`**。所以在我们装上插件之前
就已经浏览过的文件夹，里面的 `.webp` 文件仍然显示图标 —— 它不是没生效，是根本没再去问插件。

实测证据：同一份 `000.webp`，在原路径返回 `thumbonly=none`，
用同样的内容另存到新路径则立刻返回 `thumbonly=ok w=256 h=143`（说明插件和文件都没问题）。

```powershell
# 结束 explorer → 删除 %LOCALAPPDATA%\Microsoft\Windows\Explorer\thumbcache_*.db → 重启 explorer
powershell -NoProfile -ExecutionPolicy Bypass -File thumb\install-thumbnail.ps1 -Action ClearCache
```

代价：桌面和任务栏会闪一下（约 2 秒），所有格式的缩略图缓存都会重建（第一次浏览稍慢）。
新文件不受影响（没有旧缓存），会自动正常出缩略图。

## 验证（不靠肉眼）

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File thumb\test-thumb.ps1   # 11 项
```

测试直接问"资源管理器自己的那条管线"要缩略图，也就是 `IShellItemImageFactory::GetImage`。
`thumb\tests\thumbprobe.cpp` 把它封装成可断言的文本：

```
thumbonly=ok w=64 h=48 tl=220,40,40,255 mid=40,180,60,128   ← 有提供程序且解出来了
thumbonly=none / thumbonly_hr=0x80040154                    ← 没有提供程序（退回图标）
icononly=ok  w=256 h=256 …                                  ← 对照：图标一直都有
```

`test-thumb.ps1` 覆盖：卸载态基线（webp 无缩略图 / png 仍正常）→ 安装 → 四类素材
（静态、动画、24MP 照片、带 alpha）的尺寸与像素 → 注册表指向的 DLL 存在 → 卸载后恢复图标。
每次都用**新拷贝的文件**（新目录+新文件名），避免命中 `thumbcache` 里的旧结果。

实测结果（2026-11-28）：

| 素材 | 缩略图 | 断言到的像素 |
|---|---|---|
| 64×48 静态（红/透明/半透明绿） | 64×48（不放大，原尺寸） | tl=`220,40,40,255`、mid=`40,180,60,128` |
| 32×24 动态 4 帧 | 32×24，第一帧 | tl=`220,40,40,255` |
| 6000×4000 有损照片 | 256×170（按比例缩小） | 中心色与源一致 |
| 64×48 有损 + alpha | 64×48 | mid 的 alpha=`128` 原样保留 |
| 对照 `alpha.png` | 256×171 | 系统提供程序不受影响 |

## 体积

`WebpThumb.dll` = **396,800 字节**（约 387 KB）。构成：

- libwebp 解码（含 demux，用于动画 webp 的第一帧）：约 225 KB
- 静态链接的 libstdc++（只用了 `std::vector`）：约 170 KB

试过 `-Os`（只省 1.5 KB）和 `-fno-exceptions -fno-rtti`（省 4.6 KB）——真正的开销是 libwebp 本体，
要压到 ~230 KB 得把 DLL 改成纯 C（不用 STL）。它不进 exe，397 KB 可以接受，暂时不动。

## 已知限制

- 只处理 `.webp`。AVIF/HEIC 没有解码器（见 `../HANDOFF.md` 的「待办」）。
- 动画 webp 的缩略图是**第一帧**（不是动图预览，资源管理器也不支持）。
- 比请求尺寸小的图**不放大**（返回原尺寸，由 shell 自己放大显示）。
- 缩略图缓存：被缓存过的文件不会重新询问插件（装上插件前就已显示图标的文件夹要跑一次 `-Action ClearCache`）。
- 损坏的 webp 会返回失败，shell 自动退回图标（不会画半张图）。
