#pragma once

#include "common.h"

// 离屏自检：把一张图按给定画布与缩放渲染成 PNG，并写同名 .txt 报告
// mipK > 0 时强制使用 1/2^mipK 的降采样副本，用于验证缩放折算
int RunSelfTest(const std::wstring& inPath, const std::wstring& outPath, int canvasW, int canvasH,
                float zoomPercent, int rotationDeg, int mipK);

// 首帧性能测试：用隐藏窗口 + HwndRenderTarget 完整走一遍真实渲染路径
int RunBench(const std::wstring& imagePath, const std::wstring& reportPath, int canvasW, int canvasH);

// 界面离屏渲染：把菜单条 + 工具条 + 图片画到 PNG，用来核对 UI（mode=0 窗口态，1 全屏态）
int RunUiTest(const std::wstring& imagePath, const std::wstring& outPath, int canvasW, int canvasH,
              int mode);
