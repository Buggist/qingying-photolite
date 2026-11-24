// 轻影 PhotoLite —— 手型光标绘制
//
// 画法：**直接给 32x32 三色像素图**（纯黑描边 / 纯白填充 / 全透明）。
//
// 这套像素图是用户本人用 Greenfish Icon Editor 手绘的两张 .cur（open-hand / grab-3），
// 由 `tools/cursor_standardize.py` 标准化后落在 `art\hand-{open,grab}-32.png`：
//   * 透明度归一化：编辑器没有硬橡皮，擦过的地方 alpha 是 200 之类的中间值，
//     统一按 alpha>=128 拉成 255、<128 归零（两帧分别改动 16 / 3 个像素）；
//   * 位置标准化：腕部底边统一落 29 行、腕部水平中心落 16 列 —— 张开/握拳切换时光标不跳。
// `art\*.png` 是**唯一事实来源**，本文件的两张表由它导出；改画稿请改 PNG，别直接改表。
//
// 为什么不回到 GDI 画线（v1、v2 的教训，数字实测于 32x32）：
//   1.7px 圆头笔画会把 2px 宽的指缝整条吃掉，四指白芯只剩 1px，整只手糊成一块黑砖；
//   握拳的指节凹口（深 2.2px）被笔画抹平，第 11 行 32 个像素全黑。像素图必须逐像素控制。
//
// 尺寸：位图按 32 存，其它尺寸（SM_CXCURSOR：100%=32、150%=48、200%=64）最近邻放大 ——
// 像素指针放大时 1px/2px 交替是正常的，插值放大反而会出灰边。
#include "cursors.h"

#include <cstddef>

namespace pl {
namespace {

constexpr int kArtSize = 32;

// 张开的手（用户手绘第二版）：四指朝上、整体略向右倾，拇指从左侧伸出并与掌之间留一道缝。
const char* const kArtOpen32[kArtSize] = {
    "................................",
    "................................",
    "................................",
    "........###.####................",
    ".......##+###++######...........",
    ".......#+++#++++#+++####........",
    ".......#++++#+++#+++##+##.......",
    "........#+++#++++#+++#++#.......",
    "........#++++#+++#+++#++##......",
    "........##+++#+++#+++#+++#......",
    ".........#+++#+++#+++#+++#......",
    ".........#+++##++##++##++#......",
    ".........##+++#+++#+++#++#......",
    "..........#+++#+++#+++#++##.....",
    "..........##+++#++##++#+++#.....",
    "....####...#+++#+++#++++++#.....",
    "....#++#...#++++++++++++++#.....",
    "....#++##..#++++++++++++++#.....",
    "....#+++####++++++++++++++##....",
    "....##+++++++++++++++++++++#....",
    ".....#+++++++++++++++++++++#....",
    ".....##++++++++++++++++++++#....",
    "......#+++++++++++++++++++#.....",
    "......##++++++++++++++++++#.....",
    ".......#+++++++++++++++++##.....",
    "........#+++++++++++++++##......",
    "........#+++++++++++++++#.......",
    "........##++++++++++++###.......",
    ".........###++++#######.........",
    "...........######...............",
    "................................",
    "................................",
};

// 握住的手（用户第三版）：四指蜷成四段指节鼓包，指缝下延一行成为关节凹口。
const char* const kArtGrab32[kArtSize] = {
    "................................",
    "................................",
    "................................",
    "................................",
    "................................",
    "................................",
    "................................",
    "................................",
    "................................",
    "................................",
    "................................",
    "...........###.#######..........",
    "..........##+##+++#++#####......",
    ".........##+++#+++#+++#++##.....",
    ".........#+++++#++##++#+++#.....",
    ".........#+#+++#+++#++#+++#.....",
    ".......#####++++++++++++++#.....",
    ".......#+++#++++++++++++++#.....",
    ".......#+++#++++++++++++++##....",
    ".......#+++##++++++++++++++#....",
    ".......#++###++++++++++++++#....",
    ".......#+++++++++++++++++++#....",
    ".......#++++++++++++++++++#.....",
    ".......#++++++++++++++++++#.....",
    ".......##++++++++++++++++##.....",
    "........#+++++++++++++++##......",
    "........##++++++++++++++#.......",
    ".........#++++++++++++###.......",
    ".........###++++#######.........",
    "...........######...............",
    "................................",
    "................................",
};

// '#' 纯黑描边、'+' 纯白填充、其余（'.'）全透明。像素按 0xAARRGGBB 存。
inline DWORD PixelFromChar(char ch) {
    if (ch == '#') return 0xFF000000u;
    if (ch == '+') return 0xFFFFFFFFu;
    return 0u;
}

}  // namespace

HBITMAP RenderHandBitmap(int sizePx, bool grabbed) {
    if (sizePx < 8) sizePx = 8;
    const char* const* art = grabbed ? kArtGrab32 : kArtOpen32;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = sizePx;
    bi.bmiHeader.biHeight = -sizePx;   // 顶朝下
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        return nullptr;
    }

    DWORD* px = static_cast<DWORD*>(bits);
    for (int y = 0; y < sizePx; ++y) {
        const char* row = art[y * kArtSize / sizePx];            // 最近邻
        for (int x = 0; x < sizePx; ++x) {
            px[static_cast<size_t>(y) * sizePx + x] =
                PixelFromChar(row[x * kArtSize / sizePx]);
        }
    }
    return bmp;
}

HICON CreatePanCursor(int sizePx, bool grabbed) {
    HBITMAP color = RenderHandBitmap(sizePx, grabbed);
    if (!color) return nullptr;

    BITMAP bm{};
    GetObjectW(color, sizeof(bm), &bm);
    const int w = bm.bmWidth;
    const int h = bm.bmHeight;

    std::vector<DWORD> pixels(static_cast<size_t>(w) * h);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC dc = CreateCompatibleDC(nullptr);
    const int got = GetDIBits(dc, color, 0, h, pixels.data(), &bi, DIB_RGB_COLORS);
    DeleteDC(dc);
    if (got != h) {
        DeleteObject(color);
        return nullptr;
    }

    // AND 掩码：alpha < 一半的点算透明（三色像素图里 alpha 只有 0 和 255，
    // 半透明只可能来自最近邻放大的边界，这里一并按不透明处理更稳妥）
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

    // 热点：掌心。32x32 时是 (16, 22) —— 掌的纵向范围约 16..29，取中间偏上，
    // 手指都在热点上方，拖动时图片从掌下面"跟着手走"。
    // 两帧的腕部已被 cursor_standardize.py 对齐，所以张开/握拳切换时热点不跳。
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.xHotspot = static_cast<DWORD>(w / 2);
    ii.yHotspot = static_cast<DWORD>(h * 22 / 32);
    ii.hbmMask = maskBmp;
    ii.hbmColor = color;
    HICON icon = CreateIconIndirect(&ii);

    if (maskBmp) DeleteObject(maskBmp);
    DeleteObject(color);
    return icon;
}

}  // namespace pl
