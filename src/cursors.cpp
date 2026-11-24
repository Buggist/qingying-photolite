// 轻影 PhotoLite —— 手型光标绘制
//
// 现在的画法：**直接给像素图**（32x32，只有纯黑 / 纯白 / 透明）。
//
// 为什么不再用 GDI 多边形描边（v1、v2 的教训，数字实测于 32x32）：
//   * 原来按 32x32 设计单位画轮廓 + 1.7px 圆头笔画，笔画会把 2px 宽的指缝吃掉，
//     四根手指的白芯只剩 1px 宽，整只手糊成一块黑砖；
//   * 握住的拳头更糟：指节的凹口深 2.2 单位，被笔画抹平，第 11 行整行 32 个像素全黑；
//   * 还出现零散单像素（例：张开手 (24,9) 有个孤立黑点）和实心黑块（小指 10~12 行）。
//   像素图这活儿必须逐像素控制，GDI 的亚像素光栅化在这里帮倒忙。
//
// 像素图的规则（由工具保证，不靠手工数格子）：
//   * 只写"白色填充"的行区间，黑边由程序按 8 邻域外扩 1px 自动生成 —— 描边永远恰好 1px；
//   * 指缝 = 两根手指白芯之间留 1 列空隙，自动描边会把它填成 1px 黑线；
//   * 输出只有上述三种像素，天然没有抗锯齿（鼠标指针要"非黑即白"）。
//
// 尺寸上的经验值（都是试出来的，别随意加）：
//   * 手指白芯至少 2px、指缝 1px —— 指缝 2px 会让四指看起来像四根被切开的条；
//   * 拇指只要 5 行高、最宽 5px：再大就变成一块"楔子"，用户第一眼就会指出来；
//   * 掌别太窄，手指别太短，否则像连指手套。
//
// 重新生成 / 改画稿的两条路：
//   python tools\cursor_art.py --out tests\out            # 改行区间，出图和表
//   python tools\cursor_png2mask.py 手绘图.cur --name kArtOpen32   # 手绘 PNG/CUR/ICO/BMP 转表
// 两个工具都会校验"只有纯黑/纯白/全透明"、查"空心手"，并出 12 倍放大图供肉眼确认。
#include "cursors.h"

#include <cstddef>

namespace pl {
namespace {

// 设计网格。光标位图一律按这张网格存，其它尺寸（48/64…）由最近邻放大得到 ——
// 像素指针放大时出现 1px/2px 交替的笔画是正常的，插值放大反而会出灰边。
constexpr int kArtSize = 32;

// 张开的手：四指朝上（中指最高），拇指从左侧伸出，掌与拇指之间有一道 1px 接缝。
const char* const kArtOpen32[kArtSize] = {
    "................................",
    ".............####...............",
    ".............#++####............",
    "..........####++#++#............",
    "..........#++#++#++#............",
    "..........#++#++#++####.........",
    "..........#++#++#++#++#.........",
    "..........#++#++#++#++#.........",
    "..........#++#++#++#++#.........",
    "..........#++#++#++#++#.........",
    "..........#++#++#++#++#.........",
    "..........#++#++#++#++##........",
    "..........#++++++++++++#........",
    "........###++++++++++++#........",
    "......###++++++++++++++#........",
    ".....##++++#+++++++++++#........",
    ".....#+++++#+++++++++++#........",
    ".....#+++++#+++++++++++#........",
    ".....##++++#+++++++++++#........",
    "......#####++++++++++++#........",
    "..........#++++++++++++#........",
    "..........#++++++++++++#........",
    "..........#++++++++++++#........",
    "..........#+++++++++++##........",
    "..........#+++++++++++#.........",
    "..........##+++++++++##.........",
    "...........###########..........",
    "................................",
    "................................",
    "................................",
    "................................",
    "................................",
};

// 握住的手：四指蜷起成四段指节鼓包，指缝下延两行成为关节凹口。
// 拇指沿用张开手的那一段（同一批行列，逐像素相同）—— 抓握只靠四指的变化表达，
// 不做透视、也不把拇指横叠到手背上（那样看着像一根香肠）。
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
    ".............#######............",
    "..........####++#++####.........",
    "..........#++#++#++#++#.........",
    "........###++#++#++#++##........",
    "......###++++++++++++++#........",
    ".....##++++#+++++++++++#........",
    ".....#+++++#+++++++++++#........",
    ".....#+++++#+++++++++++#........",
    ".....##++++#+++++++++++#........",
    "......#####++++++++++++#........",
    "..........#++++++++++++#........",
    "..........#++++++++++++#........",
    "..........#++++++++++++#........",
    "..........#+++++++++++##........",
    "..........#+++++++++++#.........",
    "..........##+++++++++##.........",
    "...........###########..........",
    "................................",
    "................................",
    "................................",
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
    const int got = GetDIBits(dc, color, 0, static_cast<UINT>(h), pixels.data(), &bi, DIB_RGB_COLORS);
    DeleteDC(dc);
    if (got != h) {
        DeleteObject(color);
        return nullptr;
    }

    // AND 掩码：alpha < 一半的点算透明（三色像素图里 alpha 只有 0 和 255，
    // 半透明边只可能来自最近邻放大的边界，这里一并按不透明处理更稳妥）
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
    ii.xHotspot = static_cast<DWORD>(w / 2);      // 落在掌心，拖动时图片跟手
    ii.yHotspot = static_cast<DWORD>(h * 17 / 32);
    ii.hbmMask = maskBmp;
    ii.hbmColor = color;
    HICON icon = CreateIconIndirect(&ii);

    if (maskBmp) DeleteObject(maskBmp);
    DeleteObject(color);
    return icon;
}

}  // namespace pl
