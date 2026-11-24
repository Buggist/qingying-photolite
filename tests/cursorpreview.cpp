// 预览工具：把手型光标渲染成 BMP，方便肉眼检查形状（不参与正式构建）
// 编译：
//   g++ -std=c++17 -municode -O1 -o cursorpreview.exe tests\cursorpreview.cpp src\cursors.cpp ^
//       -mconsole -static -lgdi32 -luser32
#include "../src/cursors.h"

#include <cstdio>

static void SaveBmp(const wchar_t* path, const std::vector<DWORD>& px, int w, int h, int scale) {
    const int W = w * scale, H = h * scale;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"wb") != 0 || !f) return;

    BITMAPFILEHEADER bfh{};
    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof(bih);
    bih.biWidth = W;
    bih.biHeight = H;   // 正数 = 底朝下
    bih.biPlanes = 1;
    bih.biBitCount = 32;
    bih.biCompression = BI_RGB;
    const DWORD dataBytes = static_cast<DWORD>(W) * H * 4;
    bfh.bfType = 0x4D42;
    bfh.bfOffBits = sizeof(bfh) + sizeof(bih);
    bfh.bfSize = bfh.bfOffBits + dataBytes;
    fwrite(&bfh, sizeof(bfh), 1, f);
    fwrite(&bih, sizeof(bih), 1, f);

    // BMP 是底朝下；源数据顶朝下，所以逐行倒着写，同时按 scale 放大
    const DWORD bg = 0x00C8C8C8u;   // 浅灰，便于看白手 + 黑边
    for (int y = H - 1; y >= 0; --y) {
        const int sy = y / scale;
        for (int x = 0; x < W; ++x) {
            const int sx = x / scale;
            const DWORD c = px[static_cast<size_t>(sy) * w + sx];
            const DWORD a = c >> 24;
            const DWORD r = ((c >> 16) & 0xFF) * a / 255 + ((bg >> 16) & 0xFF) * (255 - a) / 255;
            const DWORD g = ((c >> 8) & 0xFF) * a / 255 + ((bg >> 8) & 0xFF) * (255 - a) / 255;
            const DWORD b = (c & 0xFF) * a / 255 + (bg & 0xFF) * (255 - a) / 255;
            const DWORD out = (r << 16) | (g << 8) | b;
            fwrite(&out, 4, 1, f);
        }
    }
    fclose(f);
}

// 另存一份 32x32 原始 RGBA（顶朝下、无行首），给 tools\cursor_png2mask.py 做往返校验。
// 这是"当前几何画法的 32x32 位图"，将来换成用户手绘的矩阵时正好拿它对齐比对。
static void SaveRaw(const wchar_t* path, const std::vector<DWORD>& px, int w, int h) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"wb") != 0 || !f) return;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const DWORD c = px[static_cast<size_t>(y) * w + x];
            const BYTE rgba[4] = {
                static_cast<BYTE>((c >> 16) & 0xFF), static_cast<BYTE>((c >> 8) & 0xFF),
                static_cast<BYTE>(c & 0xFF), static_cast<BYTE>(c >> 24),
            };
            fwrite(rgba, 1, 4, f);
        }
    }
    fclose(f);
}

int wmain() {
    // 32 = 100% DPI，48 = 150%，64 = 200%：三个尺寸都出图，顺便检查最近邻放大是否可接受
    for (int size : {32, 48, 64}) {
        for (int pass = 0; pass < 2; ++pass) {
            const bool grabbed = pass == 1;
            HBITMAP bmp = pl::RenderHandBitmap(size, grabbed);
            if (!bmp) return 1;
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi.bmiHeader.biWidth = size;
            bi.bmiHeader.biHeight = -size;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            std::vector<DWORD> px(static_cast<size_t>(size) * size);
            HDC dc = CreateCompatibleDC(nullptr);
            GetDIBits(dc, bmp, 0, static_cast<UINT>(size), px.data(), &bi, DIB_RGB_COLORS);
            DeleteDC(dc);
            DeleteObject(bmp);
            wchar_t nameBmp[64];
            wchar_t nameRaw[64];
            if (size == 32) {
                swprintf_s(nameBmp, L"hand-%ls.bmp", grabbed ? L"grab" : L"open");
                swprintf_s(nameRaw, L"hand-%ls-32.rgba", grabbed ? L"grab" : L"open");
            } else {
                swprintf_s(nameBmp, L"hand-%ls-%d.bmp", grabbed ? L"grab" : L"open", size);
                swprintf_s(nameRaw, L"hand-%ls-%d.rgba", grabbed ? L"grab" : L"open", size);
            }
            SaveBmp(nameBmp, px, size, size, size == 32 ? 10 : 1);
            SaveRaw(nameRaw, px, size, size);
            // 顺便验证光标本身能创建出来
            HICON icon = pl::CreatePanCursor(size, grabbed);
            wprintf(L"%ls@%d icon=%p\n", grabbed ? L"grab" : L"open", size, icon);
            if (icon) DestroyIcon(icon);
        }
    }
    return 0;
}
