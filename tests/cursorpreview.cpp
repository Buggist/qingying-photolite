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

int wmain() {
    for (int pass = 0; pass < 2; ++pass) {
        const bool grabbed = pass == 1;
        HBITMAP bmp = pl::RenderHandBitmap(32, grabbed);
        if (!bmp) return 1;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = 32;
        bi.bmiHeader.biHeight = -32;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        std::vector<DWORD> px(32 * 32);
        HDC dc = CreateCompatibleDC(nullptr);
        GetDIBits(dc, bmp, 0, 32, px.data(), &bi, DIB_RGB_COLORS);
        DeleteDC(dc);
        DeleteObject(bmp);
        SaveBmp(grabbed ? L"hand-grab.bmp" : L"hand-open.bmp", px, 32, 32, 10);
        // 顺便验证光标本身能创建出来
        HICON icon = pl::CreatePanCursor(32, grabbed);
        wprintf(L"%ls icon=%p\n", grabbed ? L"grab" : L"open", icon);
        if (icon) DestroyIcon(icon);
    }
    return 0;
}
