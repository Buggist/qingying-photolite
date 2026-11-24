// 把某个 DLL/EXE 里的光标资源（RT_GROUP_CURSOR）全部导出成 32x32 RGBA，用于"参照原版"。
//
// 用途：测量 Windows 照片查看器那只手型光标到底多大、有没有灰像素。
// **只用来测量和对照，不复制它的像素进项目**（那是微软的资源，版权归它）。
//
// 编译：
//   g++ -std=c++17 -municode -O1 -o extractcursors.exe tests\extractcursors.cpp -mconsole -static -luser32 -lgdi32
// 用法：
//   extractcursors.exe "C:\Program Files\Windows Photo Viewer\PhotoViewer.dll" tests\out\wpv
// 输出：<prefix>-<id>-<size>.rgba（顶朝下 RGBA）、<prefix>-report.txt（尺寸/热点/黑白灰统计）
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

namespace {

struct Stats {
    int black = 0, white = 0, gray = 0, clear = 0;
};

Stats Analyze(const std::vector<DWORD>& px, int w, int h) {
    Stats s;
    for (int i = 0; i < w * h; ++i) {
        const DWORD c = px[i];
        const DWORD a = c >> 24;
        if (a < 128) { ++s.clear; continue; }
        const int r = static_cast<int>((c >> 16) & 0xFF);
        const int g = static_cast<int>((c >> 8) & 0xFF);
        const int b = static_cast<int>(c & 0xFF);
        const int lum = (r * 299 + g * 587 + b * 114) / 1000;
        if (lum <= 64) ++s.black;
        else if (lum >= 192) ++s.white;
        else ++s.gray;
    }
    return s;
}

bool DumpCursor(HICON icon, const wchar_t* prefix, int id) {
    ICONINFO ii{};
    if (!GetIconInfo(icon, &ii)) return false;

    BITMAP bm{};
    GetObjectW(ii.hbmColor, sizeof(bm), &bm);
    const int w = bm.bmWidth;
    const int h = bm.bmHeight;

    std::vector<DWORD> px(static_cast<size_t>(w) * h);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC dc = CreateCompatibleDC(nullptr);
    const int got = GetDIBits(dc, ii.hbmColor, 0, h, px.data(), &bi, DIB_RGB_COLORS);
    DeleteDC(dc);

    const Stats st = Analyze(px, w, h);

    wchar_t path[512];
    swprintf_s(path, L"%s-%d-%dx%d.rgba", prefix, id, w, h);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"wb") == 0 && f) {
        for (int i = 0; i < w * h; ++i) {
            const DWORD c = px[i];
            const BYTE o[4] = {static_cast<BYTE>((c >> 16) & 0xFF), static_cast<BYTE>((c >> 8) & 0xFF),
                               static_cast<BYTE>(c & 0xFF), static_cast<BYTE>(c >> 24)};
            fwrite(o, 1, 4, f);
        }
        fclose(f);
    }

    wchar_t rep[512];
    swprintf_s(rep, L"%s-report.txt", prefix);
    if (_wfopen_s(&f, rep, L"a, ccs=UTF-8") == 0 && f) {
        fwprintf(f, L"id=%d  %dx%d  hotspot=(%ld,%ld)  黑=%d 白=%d 灰=%d 透明=%d  got=%d\n",
                 id, w, h, ii.xHotspot, ii.yHotspot, st.black, st.white, st.gray, st.clear, got);
        fclose(f);
    }

    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    return true;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        wprintf(L"usage: extractcursors <dll-or-exe> <out-prefix>\n");
        return 2;
    }
    HMODULE mod = LoadLibraryExW(argv[1], nullptr, LOAD_LIBRARY_AS_DATAFILE);
    if (!mod) {
        wprintf(L"LoadLibraryEx failed: %lu\n", GetLastError());
        return 1;
    }

    struct Ctx {
        HMODULE mod;
        const wchar_t* prefix;
        int count;
    } ctx{mod, argv[2], 0};

    wchar_t rep[512];
    swprintf_s(rep, L"%s-report.txt", argv[2]);
    FILE* f = nullptr;
    if (_wfopen_s(&f, rep, L"w, ccs=UTF-8") == 0 && f) {
        fwprintf(f, L"source=%ls\n", argv[1]);
        fclose(f);
    }

    EnumResourceNamesW(mod, RT_GROUP_CURSOR, [](HMODULE, LPCWSTR, LPWSTR name, LONG_PTR param) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(param);
        // 名字可能是数字 id（用 LOWORD 表示），也可能是字符串
        const wchar_t* idPtr = name;
        wchar_t numeric[32];
        if (reinterpret_cast<ULONG_PTR>(name) < 0x10000) {
            swprintf_s(numeric, L"%llu", static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(name)));
            idPtr = numeric;
        }
        HICON icon = static_cast<HICON>(LoadImageW(c->mod, reinterpret_cast<LPCWSTR>(name),
                                                   IMAGE_CURSOR, 0, 0, LR_DEFAULTCOLOR));
        if (!icon) {
            wchar_t rep2[512];
            swprintf_s(rep2, L"%s-report.txt", c->prefix);
            FILE* f2 = nullptr;
            if (_wfopen_s(&f2, rep2, L"a, ccs=UTF-8") == 0 && f2) {
                fwprintf(f2, L"id=%ls  LoadImage FAILED err=%lu\n", idPtr, GetLastError());
                fclose(f2);
            }
            return TRUE;
        }
        DumpCursor(icon, c->prefix, _wtoi(idPtr) ? _wtoi(idPtr) : c->count);
        DestroyIcon(icon);
        ++c->count;
        return TRUE;
    }, reinterpret_cast<LONG_PTR>(&ctx));

    wprintf(L"cursor groups found: %d\n", ctx.count);
    FreeLibrary(mod);
    return 0;
}
