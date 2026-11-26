// 轻影 PhotoLite —— 界面布局与命中测试（纯几何，不涉及绘制）
#pragma once

#include "common.h"

#include <d2d1.h>

// 浮动工具条上的按钮（顺序即显示顺序：播放居中，左边 4 个、右边 4 个）
enum class ToolBtn : int {
    ZoomIn = 0,
    ZoomOut,
    Fit,
    Prev,
    Play,
    Next,
    RotCCW,
    RotCW,
    Delete,
    Count
};

struct UiModel {
    bool fullscreen = false;
    bool slideshow = false;
    bool hasImage = false;

    float toolbarAlpha = 1.0f;   // 0..1 淡出用
    int hoverBtn = -1;           // ToolBtn
    int pressedBtn = -1;         // ToolBtn
    int hoverMenu = -1;          // 0 文件, 1 打开, 2 帮助
    int tipBtn = -1;             // 正在显示提示的按钮

    bool canPrev = false;
    bool canNext = false;
    bool canDelete = false;
    bool fitMode = true;         // true=适应窗口，false=实际大小
};

struct UiLayout {
    float scale = 1.0f;
    bool hasMenuBar = false;
    bool hasToolbarRow = false;

    RECT menuBar{};
    RECT canvas{};
    RECT toolbarRow{};

    D2D1_RECT_F fileItem{};
    D2D1_RECT_F openItem{};
    D2D1_RECT_F settingsItem{};
    D2D1_RECT_F helpBtn{};

    D2D1_RECT_F toolbar{};
    D2D1_RECT_F buttons[static_cast<int>(ToolBtn::Count)]{};
};

// fileW/openW/settingsW 是菜单文字实测宽度（由渲染层测量后传入）
// 工具条独占底部一行，不覆盖图片；幻灯片时这一行只放「上一张 / 幻灯片 / 下一张」，
// 其余按钮的矩形留空（渲染与命中测试都会跳过空矩形）。
UiLayout ComputeLayout(int clientW, int clientH, float scale, bool fullscreen, bool slideshow,
                       float fileW, float openW, float settingsW);

// 返回 ToolBtn 或 -1
int HitTestToolbar(const UiLayout& layout, int x, int y);

// 返回 0 文件 / 1 打开 / 2 设置 / 3 帮助 / -1
int HitTestMenuBar(const UiLayout& layout, int x, int y);

// 工具条按钮的中文名（提示用）
const wchar_t* ToolButtonLabel(int btn, bool fitMode);
