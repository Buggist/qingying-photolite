// 轻影 PhotoLite —— 手型光标绘制
#include "cursors.h"

#include <cmath>

namespace pl {
namespace {

// 所有几何都写在 32x32 的"设计单位"里，实际尺寸按 sizePx/32 等比放大。
constexpr float kDesign = 32.0f;

// 画图时用的背景色：画完按它做"色键"，量化出 alpha（GDI 画线不做抗锯齿，所以色键是精确的）
constexpr DWORD kKey = 0x00FF00FFu;   // 洋红

struct Line {
    float x1, y1, x2, y2, w;   // 圆头粗线 = 一根手指 / 一块手掌
};

// 张开的手：四指在上，掌在下面，拇指从左侧伸出
const Line kOpenHand[] = {
    {16.0f, 16.0f, 16.0f, 23.0f, 13.0f},   // 手掌
    {11.0f, 8.5f, 11.0f, 20.0f, 3.4f},     // 食指
    {14.6f, 6.0f, 14.6f, 20.0f, 3.4f},     // 中指
    {18.2f, 7.0f, 18.2f, 20.0f, 3.4f},     // 无名指
    {21.8f, 9.5f, 21.8f, 20.0f, 3.4f},     // 小指
    {10.5f, 20.5f, 5.8f, 15.8f, 4.2f},     // 拇指
};

// 握住的手：三根蜷起的手指横着叠在掌上，拇指斜压在前面
const Line kGrabHand[] = {
    {16.0f, 17.0f, 16.0f, 23.0f, 14.0f},   // 手掌
    {12.0f, 11.5f, 21.0f, 11.5f, 3.4f},    // 指节 1
    {11.2f, 15.0f, 21.4f, 15.0f, 3.4f},    // 指节 2
    {11.4f, 18.6f, 21.4f, 18.6f, 3.4f},    // 指节 3
    {11.0f, 21.0f, 6.4f, 17.4f, 4.4f},     // 拇指
};

// 握拳时补两道"指缝"，否则整只手会糊成一团（只有轮廓，看不出是攥起来的）
const Line kGrabDetail[] = {
    {14.0f, 9.6f, 14.0f, 13.4f, 1.0f},
    {17.8f, 9.6f, 17.8f, 13.4f, 1.0f},
};

// 圆头粗线：ExtCreatePen 的圆头端点画出来就是"胶囊"，不用自己拼贝塞尔
void StrokeLine(HDC dc, const Line& l, float s, COLORREF color, float width) {
    LOGBRUSH lb{};
    lb.lbStyle = BS_SOLID;
    lb.lbColor = color;
    const int penWidth = width < 1.0f ? 1 : static_cast<int>(std::lround(width));
    HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND, penWidth,
                            &lb, 0, nullptr);
    if (!pen) return;
    HGDIOBJ old = SelectObject(dc, pen);
    MoveToEx(dc, static_cast<int>(std::lround(l.x1 * s)), static_cast<int>(std::lround(l.y1 * s)),
             nullptr);
    LineTo(dc, static_cast<int>(std::lround(l.x2 * s)), static_cast<int>(std::lround(l.y2 * s)));
    SelectObject(dc, old);
    DeleteObject(pen);
}

}  // namespace

HBITMAP RenderHandBitmap(int sizePx, bool grabbed) {
    if (sizePx < 8) sizePx = 8;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = sizePx;
    bi.bmiHeader.biHeight = -sizePx;   // 顶朝下
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP color = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!color || !bits) {
        if (color) DeleteObject(color);
        return nullptr;
    }
    const size_t total = static_cast<size_t>(sizePx) * sizePx;
    DWORD* px = static_cast<DWORD*>(bits);
    for (size_t i = 0; i < total; ++i) px[i] = kKey;

    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ oldBmp = SelectObject(dc, color);
    SetBkMode(dc, TRANSPARENT);

    const float s = static_cast<float>(sizePx) / kDesign;
    const Line* shape = grabbed ? kGrabHand : kOpenHand;
    const size_t count = grabbed ? (sizeof(kGrabHand) / sizeof(kGrabHand[0]))
                                 : (sizeof(kOpenHand) / sizeof(kOpenHand[0]));

    // 先整体描黑边、再整体填白：两遍分开画，交界处才不会被互相盖掉
    const float outline = 1.15f * s;
    for (size_t i = 0; i < count; ++i) {
        StrokeLine(dc, shape[i], s, RGB(0, 0, 0), shape[i].w * s + outline * 2.0f);
    }
    for (size_t i = 0; i < count; ++i) {
        StrokeLine(dc, shape[i], s, RGB(255, 255, 255), shape[i].w * s);
    }
    if (grabbed) {
        for (const Line& d : kGrabDetail) StrokeLine(dc, d, s, RGB(0, 0, 0), d.w * s);
    }

    SelectObject(dc, oldBmp);
    DeleteDC(dc);

    // 色键 → alpha。描边像素是纯黑(0x000000)，和透明像素区分得开，所以不会误伤。
    for (size_t i = 0; i < total; ++i) {
        if ((px[i] & 0x00FFFFFFu) == kKey) {
            px[i] = 0;
        } else {
            px[i] |= 0xFF000000u;
        }
    }
    return color;
}

HICON CreatePanCursor(int sizePx, bool grabbed) {
    HBITMAP color = RenderHandBitmap(sizePx, grabbed);
    if (!color) return nullptr;

    BITMAP bm{};
    GetObjectW(color, sizeof(bm), &bm);
    const int w = bm.bmWidth;
    const int h = bm.bmHeight;

    // 取回像素（alpha 已量化好），据此生成 AND 掩码：alpha=0 → 1（透明）
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    std::vector<DWORD> pixels(static_cast<size_t>(w) * h);
    HDC dc = CreateCompatibleDC(nullptr);
    const int got = GetDIBits(dc, color, 0, static_cast<UINT>(h), pixels.data(), &bi, DIB_RGB_COLORS);
    DeleteDC(dc);
    if (got != h) {
        DeleteObject(color);
        return nullptr;
    }

    const int stride = ((w + 15) / 16) * 2;   // 1bpp 每行按 16 位对齐
    std::vector<BYTE> mask(static_cast<size_t>(stride) * h, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if ((pixels[static_cast<size_t>(y) * w + x] >> 24) == 0) {
                mask[static_cast<size_t>(y) * stride + (x / 8)] |= static_cast<BYTE>(0x80 >> (x % 8));
            }
        }
    }
    HBITMAP maskBmp = CreateBitmap(w, h, 1, 1, mask.data());

    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.xHotspot = static_cast<DWORD>(w / 2);
    ii.yHotspot = static_cast<DWORD>(h * 17 / 32);   // 掌心中心，对应设计单位里的 (16,17)
    ii.hbmMask = maskBmp;
    ii.hbmColor = color;
    HICON icon = CreateIconIndirect(&ii);

    if (maskBmp) DeleteObject(maskBmp);
    DeleteObject(color);
    return icon;
}

}  // namespace pl
