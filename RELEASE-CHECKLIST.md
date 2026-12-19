# 发布检查清单（RELEASE-CHECKLIST）

发版前按顺序过一遍。全部打勾再 push / 上传。

## 1. 版本号

- [ ] `res/app.rc` 里的 `FILEVERSION` / `PRODUCTVERSION` / 两个字符串版本号已改
- [ ] `bin\PhotoLite.exe` → 属性 → 详细信息，版本与 `FileDescription` 正确
- [ ] README（中英两份）里的版本号、体积数字与实际一致

## 2. 干净构建

```bat
:: 从零构建：删掉缓存库和产物，确认没有隐藏依赖
del /q third_party\libwebp\libwebpdec.a
rmdir /s /q build bin
build.bat
```

- [ ] 输出 `Built: bin\PhotoLite.exe`
- [ ] `Integrity: … Medium Mandatory Level`（不是 Low！Low 会让「打开方式」报 0x80080005）
- [ ] 记录体积与 SHA256：

```powershell
Get-Item bin\PhotoLite.exe | Select-Object Length
(Get-FileHash bin\PhotoLite.exe -Algorithm SHA256).Hash
```

## 3. 测试全绿

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-gif.ps1         # 27
powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-webp.ps1        # 23
powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-slideshow.ps1   # 10
powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-save.ps1        #  6
powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-reload.ps1      #  5
powershell -NoProfile -ExecutionPolicy Bypass -File thumb\test-thumb.ps1       # 11（管理员）
```

- [ ] 每个脚本最后一行都是 `RESULT=ok`
- [ ] 失败时先看 `tests\out\*.txt` 里的 `check=FAIL`，不要带着红的发版

## 4. 文档与许可

- [ ] `README.md`（英文）与 `README.zh-CN.md` 的功能/体积/限制没有过时
- [ ] `docs/` 里截图是最新的（改界面就要重截，见第 6 节）
- [ ] `LICENSE`、`THIRD-PARTY-NOTICES.md`、`third_party/libwebp/COPYING` 都在
- [ ] `HANDOFF.md` 里新增的坑都记了

## 5. 没有本机私有路径泄漏

```powershell
# 应该只剩构建脚本里那个"默认安装位置"兜底路径
fossil ls | Select-String '\.(cpp|h|bat|ps1|py|md)$' |
  Out-Null
Select-String -Path (fossil ls | Where-Object { $_ -match '\.(cpp|h|bat|ps1|py|md)$' }) `
  -Pattern 'C:\\Users\\|F:\\#Standalone' | Select-Object Path, LineNumber, Line
```

- [ ] 结果为空，或只出现在 README/脚本注释里作为"可选默认值"

## 6. 重截界面图（改了 UI 才需要）

```powershell
bin\PhotoLite.exe --uitest tests\out\demo-photo.jpg docs\screenshot-window.png 1100 760 0 1.0 notip
bin\PhotoLite.exe --uitest tests\out\demo-photo.jpg docs\screenshot-fullscreen.png 1280 800 1 1.0 notip
bin\PhotoLite.exe --uitest tests\out\demo-photo.jpg docs\screenshot-slideshow.png 1100 760 3 1.0 notip
```

- [ ] 三张图里没有 tooltip、没有半截窗口、没有黑边
- [ ] `notip` 只影响截图，不加它自检行为不变

## 7. 提交与 tag

```bat
fossil commit -M 发布说明.txt
fossil tag add v0.6.0 trunk --propagate
```

- [ ] 提交信息里写清这一版新增了什么（别写 "update"）
- [ ] tag 用的是 `vX.Y.Z`，和 `app.rc` 一致

## 8. 导出 git 并推送

```powershell
# 在 photo-lite 的上一级目录执行；photo-lite-git 不能放在工作副本里面
fossil -R photo-lite\photo-lite.fossil git export ..\photo-lite-git --force --autopush
cd ..\photo-lite-git
git status --short          # 应该干净：bin/ build/ tests/out/ thumb/bin/ 都被 .gitignore 挡住
# 若显示出 M：那是 fast-import 只挪了 ref、没更新索引，不是真改动 → git reset --hard HEAD
git log --oneline -3
# 本机直连 github.com 会超时（DNS 解析到的 IP 不可达），必须走本地代理；
# 端口以「Internet 选项 → 局域网设置」里的 ProxyServer 为准（2026-12 实测 127.0.0.1:7892）
git -c http.proxy=http://127.0.0.1:7892 push origin master
```

- [ ] `git status` 干净，没有 exe / dll / a / out 之类的产物混进去
- [ ] 远端能看到 tag

## 9. GitHub Release

- [ ] 上传 `PhotoLite.exe`（单文件），附 SHA256
- [ ] 缩略图插件作为**另一个**附件：`WebpThumb.dll` + `install-thumbnail.ps1`
      （少了脚本用户装不上，它要写 HKLM，需要管理员）
- [ ] Release 说明里写清：
  - 未签名 → SmartScreen 会提示；介意就从源码构建
  - 支持范围（x64 / Win10 1809+ / 中文界面）
  - 不支持 AVIF / HEIC 的原因（体积 +2.3 MB）
  - 怎么卸载缩略图插件（`install-thumbnail.ps1 -Action Uninstall`）
