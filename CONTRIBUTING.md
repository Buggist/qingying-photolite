# 参与贡献（Contributing）

先谢谢你愿意花时间。这个项目是个人维护的 Windows 桌面程序（C++ / Win32 / Direct2D），
没有构建系统框架、没有第三方依赖注入，改起来门槛不高。

## 提交前

1. **能编过**：`build.bat` 要能成功，输出以 `Built: bin\PhotoLite.exe` 结束；
   如果看到 `Integrity: … Low Mandatory Level` 的警告，先按提示修（低完整性会让「打开方式」坏掉）。
2. **测试别退**：能跑的套件都跑一遍，最后一行必须是 `RESULT=ok`：

   ```powershell
   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-gif.ps1
   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-webp.ps1
   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-slideshow.ps1
   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-save.ps1
   ```

3. **别引入大依赖**：这个项目的一条硬指标是"单文件、无运行时依赖、体积可控"。
   想加解码器（例如 AVIF）请先开 issue 谈体积代价，不要直接 vendor 进来。

## 代码风格

- 4 空格缩进，行宽尽量 ≤ 100；
- 注释写**为什么**，不写"这行在做什么"（`HANDOFF.md` 里有大量此类先例）；
- 中文注释没问题，这个项目的注释一直是中文；
- 新增文件记得同时更新 `HANDOFF.md` 里对应的章节（它是这个项目最有价值的文档）。

## 提交信息

- 第一行是"做了什么"，不要在 50 个字里塞三个主题；
- 多行用 `-M 文件`（fossil）或 `-F 文件`（git）；
- **不要让提交信息里出现 `<`**：fossil 会把它当成 ticket 引用而报错（这个坑踩过）。

## 开发者原创声明（DCO）—— 请带上 Sign-off

本项目采用 **DCO**（Developer Certificate of Origin，见 <https://developercertificate.org/>），
**不要求**签署 CLA。也就是说，你只要在每次提交的信息末尾加一行：

```
Signed-off-by: 你的名字 <your@email>
```

就等于声明：这个提交是你写的，或者你有权按本项目的许可提交它。

**为什么加这一行**：它让我以后有可能在保留你署名权的前提下**调整许可证**
（例如为某个下游用户提供商业授权）。没有这一行，理论上我需要逐个问过每一位贡献者才能换许可；
个人项目最怕的就是这种"想换但换不动"的局面。加一行字，成本几乎为零。

### git

```bash
git commit -s -m "你的提交信息"
# -s 会自动加 Signed-off-by
```

如果忘了加，可以用 `git commit --amend -s --no-edit` 补上。

### fossil（本项目的主仓库）

fossil 没有 `-s`，直接把这一行写进提交信息即可：

```bat
echo Signed-off-by: 你的名字 ^<your@email^> >> 说明.txt
fossil commit -M 说明.txt
```

（注意 `<` 在 cmd 里要转义成 `^<`，或者直接用文本编辑器写这个文件。）`n例如：`Signed-off-by: Zihe Liu ^<poropie@foxmail.com^>`

## 报 bug 的话，附上这些

- Windows 版本（`winver`）、是否管理员运行、显示缩放比例；
- 能不能用 `--uitest` 复现（离屏渲染，不需要你截屏）：

  ```bat
  bin\PhotoLite.exe --uitest 出问题的图片.png tests\out\bug.png 1100 760 0 1.0
  ```

  同目录会生成 `bug.png.txt`，里面有布局数值和 `check=FAIL` 明细，直接贴上来即可。

## 不想写代码也能帮上忙

- 试不同来源的图片（尤其是别人发来的 webp / 动图 / 带透明或 EXIF 方向的），反馈哪里不对；
- 帮忙改进中文文案（要和旧版「照片查看器」的用词一致，这是本项目刻意追求的一点）；
- 在别的 Windows 版本上跑一遍（目前只在 Win10 1809 上做过完整实测）。
