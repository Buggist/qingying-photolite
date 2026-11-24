// 轻影 PhotoLite —— 手型光标绘制
//
// 画法要点（改过一版：上一版用"胶囊拼手"，指缝的黑边被相邻胶囊的白面盖掉，手指会糊成一片）：
//   * 手是**一个多边形轮廓**，指缝是轮廓上的 V 形凹口 —— 描边只出现在外轮廓上，
//     手指之间天然有黑线，不会再连成一片。
//   * 用 BeginPath/EndPath + StrokeAndFillPath：一次调用同时描边和填白，交界处不会互相覆盖。
//   * 4 倍超采样后盒式缩小：GDI 不做抗锯齿，靠这一步得到平滑边缘（alpha = 覆盖率）。
#include "cursors.h"

#include <cmath>

namespace pl {
namespace {

// 所有几何都写在 32x32 的"设计单位"里，y 轴向下。
constexpr int kDesign = 32;
constexpr int kSuper = 4;   // 超采样倍数

struct P {
    float x, y;
};

// 张开的手：四指朝上，指缝凹口切到 y=12，所以四根手指彼此分开；拇指从左侧伸出。
const P kOpenHand[] = {
    {9.0f, 29.0f},   {9.0f, 21.0f},                                          // 掌根左侧
    {6.2f, 21.0f},   {4.0f, 19.0f},  {4.2f, 16.2f},  {6.4f, 14.6f},  {9.0f, 15.6f},  // 拇指
    {9.0f, 12.0f},                                                           // 回到掌侧
    {9.0f, 6.5f},    {12.4f, 6.5f},  {12.4f, 12.0f},                        // 食指 + 指缝 1
    {13.6f, 12.0f},  {13.6f, 4.0f},  {17.0f, 4.0f},   {17.0f, 12.0f},        // 中指 + 指缝 2
    {18.2f, 12.0f},  {18.2f, 5.5f},  {21.4f, 5.5f},   {21.4f, 12.0f},        // 无名指 + 指缝 3
    {22.6f, 12.0f},  {22.6f, 9.5f},  {24.2f, 9.5f},                          // 小指
    {24.2f, 20.0f},  {24.2f, 26.0f}, {21.0f, 29.0f},                        // 掌根右侧
};

// 握住的手：上面四个圆鼓（蜷起的手指背）+ 三道浅凹口，拇指另画一条横在掌前。
const P kFist[] = {
    {10.0f, 28.0f},  {10.0f, 12.5f},
    {10.0f, 10.0f},  {12.6f, 10.0f}, {12.6f, 12.6f},                        // 指节 1 + 凹口
    {14.0f, 12.6f},  {14.0f, 9.4f},  {16.6f, 9.4f},   {16.6f, 12.6f},        // 指节 2
    {18.0f, 12.6f},  {18.0f, 9.6f},  {20.6f, 9.6f},   {20.6f, 12.6f},        // 指节 3
    {22.0f, 12.6f},  {22.0f, 11.2f}, {24.0f, 11.2f},                        // 指节 4
    {24.0f, 25.2f},  {22.2f, 27.6f}, {12.2f, 27.6f},  {10.0f, 26.0f},      // 圆一点的手掌底
};

// 拇指：横在掌前的一根胶囊，用 RoundRect 叠在拳头之上（它自带一圈黑边，所以看得见）
constexpr float kFistThumbX1 = 9.0f;
constexpr float kFistThumbY1 = 19.2f;
constexpr float kFistThumbX2 = 18.8f;
constexpr float kFistThumbY2 = 22.6f;
constexpr float kFistThumbRadius = 2.5f;

inline int R(float v) { return static_cast<int>(std::lround(v)); }

void DrawPolygonPath(HDC dc, HPEN pen, HBRUSH brush, const P* pts, size_t count, float s) {
    BeginPath(dc);
    MoveToEx(dc, R(pts[0].x * s), R(pts[0].y * s), nullptr);
    for (size_t i = 1; i < count; ++i) LineTo(dc, R(pts[i].x * s), R(pts[i].y * s));
    CloseFigure(dc);
    EndPath(dc);
    StrokeAndFillPath(dc);
}

void DrawRoundRectPath(HDC dc, float x1, float y1, float x2, float y2, float radius, float s) {
    BeginPath(dc);
    RoundRect(dc, R(x1 * s), R(y1 * s), R(x2 * s), R(y2 * s), R(radius * s), R(radius * s));
    EndPath(dc);
    StrokeAndFillPath(dc);
}

}  // namespace

HBITMAP RenderHandBitmap(int sizePx, bool grabbed) {
    if (sizePx < 8) sizePx = 8;

    const int big = sizePx * kSuper;
    const float s = static_cast<float>(big) / static_cast<float>(kDesign);

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = big;
    bi.bmiHeader.biHeight = -big;   // 顶朝下
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bigBits = nullptr;
    HBITMAP bigBmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bigBits, nullptr, 0);
    if (!bigBmp || !bigBits) {
        if (bigBmp) DeleteObject(bigBmp);
        return nullptr;
    }
    DWORD* bigPx = static_cast<DWORD*>(bigBits);
    const size_t bigTotal = static_cast<size_t>(big) * big;
    for (size_t i = 0; i < bigTotal; ++i) bigPx[i] = 0x00FF00FFu;   // 洋红背景，之后做色键

    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ oldBmp = SelectObject(dc, bigBmp);
    SetBkMode(dc, TRANSPARENT);

    LOGBRUSH lbBlack{};
    lbBlack.lbStyle = BS_SOLID;
    lbBlack.lbColor = RGB(0, 0, 0);
    const int penWidth = std::max(1, R(1.7f * s));   // 设计单位 1.7 ≈ 最终 1.7px
    HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND, penWidth,
                            &lbBlack, 0, nullptr);
    HBRUSH white = CreateSolidBrush(RGB(255, 255, 255));

    if (pen && white) {
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, white);
        if (grabbed) {
            DrawPolygonPath(dc, pen, white, kFist, sizeof(kFist) / sizeof(kFist[0]), s);
            DrawRoundRectPath(dc, kFistThumbX1, kFistThumbY1, kFistThumbX2, kFistThumbY2,
                              kFistThumbRadius, s);
        } else {
            DrawPolygonPath(dc, pen, white, kOpenHand, sizeof(kOpenHand) / sizeof(kOpenHand[0]), s);
        }
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
    }
    if (white) DeleteObject(white);
    if (pen) DeleteObject(pen);
    SelectObject(dc, oldBmp);
    DeleteDC(dc);

    // 盒式缩小 kSuper×kSuper；alpha = 覆盖率，颜色只对"非背景"子像素求平均（否则边缘会泛洋红）
    BITMAPINFO sbi{};
    sbi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    sbi.bmiHeader.biWidth = sizePx;
    sbi.bmiHeader.biHeight = -sizePx;
    sbi.bmiHeader.biPlanes = 1;
    sbi.bmiHeader.biBitCount = 32;
    sbi.bmiHeader.biCompression = BI_RGB;
    void* outBits = nullptr;
    HBITMAP out = CreateDIBSection(nullptr, &sbi, DIB_RGB_COLORS, &outBits, nullptr, 0);
    if (!out || !outBits) {
        DeleteObject(bigBmp);
        if (out) DeleteObject(out);
        return nullptr;
    }
    DWORD* outPx = static_cast<DWORD*>(outBits);
    const int samples = kSuper * kSuper;
    for (int y = 0; y < sizePx; ++y) {
        for (int x = 0; x < sizePx; ++x) {
            int rs = 0, gs = 0, bs = 0, cover = 0;
            for (int dy = 0; dy < kSuper; ++dy) {
                for (int dx = 0; dx < kSuper; ++dx) {
                    const DWORD c = bigPx[static_cast<size_t>(y * kSuper + dy) * big + (x * kSuper + dx)];
                    if ((c & 0x00FFFFFFu) == 0x00FF00FFu) continue;
                    rs += static_cast<int>((c >> 16) & 0xFF);
                    gs += static_cast<int>((c >> 8) & 0xFF);
                    bs += static_cast<int>(c & 0xFF);
                    ++cover;
                }
            }
            if (cover == 0) {
                outPx[static_cast<size_t>(y) * sizePx + x] = 0;
                continue;
            }
            const DWORD a = static_cast<DWORD>(cover * 255 / samples);
            const DWORD r = static_cast<DWORD>(rs / cover);
            const DWORD g = static_cast<DWORD>(gs / cover);
            const DWORD b = static_cast<DWORD>(bs / cover);
            outPx[static_cast<size_t>(y) * sizePx + x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    DeleteObject(bigBmp);
    return out;
}

HICON CreatePanCursor(int sizePx, bool grabbed) {
    HBITMAP color = RenderHandBitmap(sizePx, grabbed);
    if (!color) return nullptr;

    BITMAP bm{};
    GetObjectW(color, sizeof(bm), &bm);
    const int w = bm.bmWidth;
    const int h = bm.bmHeight;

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

    // AND 掩码：alpha < 一半的点算透明（半透明边缘交给 alpha 通道混合）
    const int stride = ((w + 15) / 16) * 2;
    std::vector<BYTE> mask(static_cast<size_t>(stride) * h, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if ((pixels[static_cast<size_t>(y) * w + x] >> 24) < 128) {
                mask[static_cast<size_t>(y) * stride + (x / 8)] |= static_cast<BYTE>(0x80 >> (x % 8));
            }
        }
    }
    HBITMAP maskBmp = CreateBitmap(w, h, 1, 1, mask.data());

    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.xHotspot = static_cast<DWORD>(w / 2);
    ii.yHotspot = static_cast<DWORD>(h * 17 / 32);
    ii.hbmMask = maskBmp;
    ii.hbmColor = color;
    HICON icon = CreateIconIndirect(&ii);

    if (maskBmp) DeleteObject(maskBmp);
    DeleteObject(color);
    return icon;
}

}  // namespace pl
