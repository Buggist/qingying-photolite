#pragma once

#include "common.h"

// 离屏自检：把一张图按给定画布与缩放渲染成 PNG，并写同名 .txt 报告
// mipK > 0 时强制使用 1/2^mipK 的降采样副本，用于验证缩放折算
int RunSelfTest(const std::wstring& inPath, const std::wstring& outPath, int canvasW, int canvasH,
                float zoomPercent, int rotationDeg, int mipK);

// 首帧性能测试：用隐藏窗口 + HwndRenderTarget 完整走一遍真实渲染路径
int RunBench(const std::wstring& imagePath, const std::wstring& reportPath, int canvasW, int canvasH);

// 界面离屏渲染：把菜单条 + 工具条 + 图片画到 PNG，用来核对 UI（mode=0 窗口态，1 全屏态）
// uiScale 模拟目标 DPI：1.0=96 DPI、1.25=120、1.5=144、2.0=192。
// 布局与字体按同一个 scale 缩放，走的正是真实窗口那条路，所以这里通过就等于真机通过。
// 除 PNG 外还会写同名 .txt（布局数值 + 一组自洽性检查）。
int RunUiTest(const std::wstring& imagePath, const std::wstring& outPath, int canvasW, int canvasH,
              int mode, float uiScale, bool showTip = true);

// GIF 动画自检：逐帧合成（子矩形 / disposal / 透明）是否正确，渲染层是否真把这一帧画出来。
// 报告写成 UTF-16 文本，逐帧给出矩形、延时与采样点；文件相关的颜色断言在 tools\test-gif.ps1 里。
int RunGifTest(const std::wstring& gifPath, const std::wstring& outPath);
