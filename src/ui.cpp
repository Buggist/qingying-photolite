#include "ui.h"

#include <cmath>

namespace {

constexpr float kMenuBarH = 22.0f;    // 96 DPI 下的菜单条高度
constexpr float kToolbarH = 44.0f;    // 工具条高度
constexpr float kToolbarRowH = 54.0f; // 工具条独占的底部行高（上下留白）
constexpr float kToolbarBtn = 32.0f;  // 普通按钮宽度
constexpr float kToolbarCenter = 50.0f;
constexpr float kToolbarGap = 3.0f;
constexpr float kToolbarPad = 10.0f;
constexpr float kMenuItemPadX = 10.0f;
constexpr float kHelpBtnW = 20.0f;

}  // namespace

UiLayout ComputeLayout(int clientW, int clientH, float scale, bool fullscreen, bool slideshow,
                       float fileW, float openW, float settingsW) {
    UiLayout layout;
    layout.scale = scale > 0.0f ? scale : 1.0f;

    const float s = layout.scale;
    const float cw = static_cast<float>(clientW);
    const float ch = static_cast<float>(clientH);

    float top = 0.0f;
    if (!fullscreen) {
        const float menuH = kMenuBarH * s;
        top = menuH;
        layout.hasMenuBar = true;
        layout.menuBar = RECT{0, 0, static_cast<LONG>(std::lround(cw)),
                              static_cast<LONG>(std::lround(menuH))};

        float x = 0.0f;
        const float padX = kMenuItemPadX * s;
        layout.fileItem = D2D1::RectF(x, 0.0f, x + fileW + padX * 2.0f, menuH);
        x = layout.fileItem.right;
        layout.openItem = D2D1::RectF(x, 0.0f, x + openW + padX * 2.0f, menuH);
        x = layout.openItem.right;
        layout.settingsItem = D2D1::RectF(x, 0.0f, x + settingsW + padX * 2.0f, menuH);

        const float hb = kHelpBtnW * s;
        const float hx = cw - hb - 8.0f * s;
        layout.helpBtn = D2D1::RectF(hx, (menuH - hb) * 0.5f, hx + hb, (menuH + hb) * 0.5f);
    } else {
        layout.hasMenuBar = false;
    }

    // 底部工具条独占一行；幻灯片时也保留这一行，但只放三颗有用的按钮
    const float rowH = kToolbarRowH * s;
    layout.hasToolbarRow = rowH > 0.0f;

    const float canvasBottom = ch - rowH;
    layout.canvas = RECT{0, static_cast<LONG>(std::lround(top)), static_cast<LONG>(std::lround(cw)),
                         static_cast<LONG>(std::lround(canvasBottom))};
    layout.toolbarRow = RECT{0, static_cast<LONG>(std::lround(canvasBottom)),
                             static_cast<LONG>(std::lround(cw)), static_cast<LONG>(std::lround(ch))};

    // 幻灯片只排「上一张 / 幻灯片 / 下一张」，其余按钮留空矩形（不画、也点不到）
    const int kSlideOrder[] = {static_cast<int>(ToolBtn::Prev), static_cast<int>(ToolBtn::Play),
                               static_cast<int>(ToolBtn::Next)};
    int order[static_cast<int>(ToolBtn::Count)];
    int n = 0;
    if (slideshow) {
        for (int i = 0; i < 3; ++i) order[n++] = kSlideOrder[i];
    } else {
        for (int i = 0; i < static_cast<int>(ToolBtn::Count); ++i) order[n++] = i;
    }

    // 胶囊在行内水平居中、垂直居中
    const float barH = kToolbarH * s;
    const float btn = kToolbarBtn * s;
    const float center = kToolbarCenter * s;
    const float gap = kToolbarGap * s;
    const float pad = kToolbarPad * s;

    float total = pad * 2.0f;
    for (int i = 0; i < n; ++i) {
        if (i > 0) total += gap;
        total += (order[i] == static_cast<int>(ToolBtn::Play)) ? center : btn;
    }
    const float left = (cw - total) * 0.5f;
    const float barTop = canvasBottom + (rowH - barH) * 0.5f;

    layout.toolbar = D2D1::RectF(left, barTop, left + total, barTop + barH);

    for (int i = 0; i < static_cast<int>(ToolBtn::Count); ++i) {
        layout.buttons[i] = D2D1::RectF(0.0f, 0.0f, 0.0f, 0.0f);   // 空 = 本次不显示
    }

    float x = left + pad;
    const float cy = barTop + barH * 0.5f;
    for (int i = 0; i < n; ++i) {
        const float w = (order[i] == static_cast<int>(ToolBtn::Play)) ? center : btn;
        layout.buttons[order[i]] = D2D1::RectF(x, cy - w * 0.5f, x + w, cy + w * 0.5f);
        x += w + gap;
    }

    return layout;
}

int HitTestToolbar(const UiLayout& layout, int x, int y) {
    const D2D1_RECT_F& bar = layout.toolbar;
    if (x < bar.left || x > bar.right || y < bar.top || y > bar.bottom) return -1;

    const int count = static_cast<int>(ToolBtn::Count);
    for (int i = 0; i < count; ++i) {
        const D2D1_RECT_F& b = layout.buttons[i];
        if (x >= b.left && x <= b.right && y >= b.top && y <= b.bottom) return i;
    }
    return -1;
}

int HitTestMenuBar(const UiLayout& layout, int x, int y) {
    if (!layout.hasMenuBar) return -1;
    if (y < layout.menuBar.top || y > layout.menuBar.bottom) return -1;

    const float fx = static_cast<float>(x);
    if (fx >= layout.fileItem.left && fx <= layout.fileItem.right) return 0;
    if (fx >= layout.openItem.left && fx <= layout.openItem.right) return 1;
    if (fx >= layout.settingsItem.left && fx <= layout.settingsItem.right) return 2;
    if (fx >= layout.helpBtn.left && fx <= layout.helpBtn.right) return 3;
    return -1;
}

const wchar_t* ToolButtonLabel(int btn, bool fitMode) {
    switch (static_cast<ToolBtn>(btn)) {
        case ToolBtn::ZoomIn: return L"放大";
        case ToolBtn::ZoomOut: return L"缩小";
        case ToolBtn::Fit: return fitMode ? L"实际大小" : L"适应窗口";
        case ToolBtn::Prev: return L"上一张";
        case ToolBtn::Next: return L"下一张";
        case ToolBtn::Play: return L"播放幻灯片";
        case ToolBtn::RotCCW: return L"逆时针旋转";
        case ToolBtn::RotCW: return L"顺时针旋转";
        case ToolBtn::Delete: return L"删除";
        default: return L"";
    }
}
