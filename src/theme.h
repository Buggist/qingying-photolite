// 轻影 PhotoLite —— 窗口配色（标题栏 / 底栏共用的系统配色）
#pragma once

#include "common.h"

#include <d2d1.h>

// 标题栏配色只能从系统设置推出来：
//   GetSysColor 在 Win10 上对 DWM 标题栏无效（实测返回 0），
//   屏幕取色又极贵（本机 GetPixel 16.5ms/像素，81 个点卡死 UI 1.3 秒）。
//   而 HKCU\...\DWM\AccentColor + ColorPrevalence + AppsUseLightTheme 能精确还原：
//     标题栏用强调色时 → 聚焦＝强调色（ABGR），失焦＝主题底色
//     不用强调色时     → 聚焦/失焦都等于主题底色
// 读取只发生在首次访问与主题变化之后，焦点切换是纯内存取值。
class ChromeTheme {
public:
    // 主题、强调色、明暗模式变化后调用
    void Invalidate();

    // 当前应当使用的标题栏颜色（focused 决定取哪一组）
    D2D1_COLOR_F CaptionColor(bool focused);

private:
    void Load();

    bool loaded_ = false;
    D2D1_COLOR_F active_{};
    D2D1_COLOR_F inactive_{};
};
