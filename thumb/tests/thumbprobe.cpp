// thumbprobe.cpp —— 用资源管理器自己的那条管线要缩略图，验证 provider 到底有没有生效
//
// 原理：IShellItemImageFactory::GetImage 就是 explorer 画缩略图时走的接口。
// 传 SIIGBF_THUMBNAILONLY 时，shell 只会去问"注册的缩略图提供程序"；
// 如果没有提供程序、或者提供程序失败，它返回失败（而不是悄悄退回图标）。
// 所以：
//   thumbonly 失败 + icononly 成功  → 当前没有可用的提供程序（只有图标）
//   thumbonly 成功 + 尺寸/像素正常   → 提供程序生效了
//
// 输出全部 ASCII，方便脚本断言。

#include <windows.h>
#include <objbase.h>
#include <shobjidl.h>
#include <shlwapi.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

// mingw 的导入库里可能没有这个 IID 符号，自己给一份（值取自 shobjidl_core.h）
static const IID kIIDThumbnailProvider = {0xe357fccd, 0xa995, 0x4576, {0xb0, 0x1f, 0x23, 0x46, 0x30, 0x15, 0x4e, 0x96}};
static const IID kIIDShellItemImageFactory = {0xbcc18b79,
                                              0xba16,
                                              0x442f,
                                              {0x80, 0xc4, 0x8a, 0x59, 0xc3, 0x0c, 0x46, 0x3b}};

static unsigned long long HashPixels(const BYTE* px, size_t bytes) {
    unsigned long long v = 1469598103934665603ull;
    for (size_t i = 0; i < bytes; ++i) {
        v ^= px[i];
        v *= 1099511628211ull;   // 采样太多没意义，但整张只有几百 KB，直接全算
    }
    return v;
}

// 把 HBITMAP 读成 32bpp 顶朝下的 BGRA
static bool ReadBitmap(HBITMAP bmp, std::vector<BYTE>& out, UINT& w, UINT& h) {
    BITMAP bm{};
    if (!GetObjectW(bmp, sizeof(bm), &bm)) return false;
    w = static_cast<UINT>(bm.bmWidth);
    h = static_cast<UINT>(bm.bmHeight);
    if (w == 0 || h == 0) return false;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = static_cast<LONG>(w);
    bi.bmiHeader.biHeight = -static_cast<LONG>(h);
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    out.assign(static_cast<size_t>(w) * h * 4u, 0);
    HDC dc = GetDC(nullptr);
    const int lines = GetDIBits(dc, bmp, 0, h, out.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    return lines == static_cast<int>(h);
}

static void Report(const char* tag, HBITMAP bmp) {
    std::vector<BYTE> px;
    UINT w = 0;
    UINT h = 0;
    if (!bmp) {
        printf("%s=none\n", tag);
        return;
    }
    if (!ReadBitmap(bmp, px, w, h)) {
        printf("%s=unreadable w=%u h=%u\n", tag, w, h);
        return;
    }
    const size_t mid = (static_cast<size_t>(h / 2) * w + w / 2) * 4u;
    const size_t tl = 0;
    printf("%s=ok w=%u h=%u tl=%u,%u,%u,%u mid=%u,%u,%u,%u hash=%016llx\n", tag, w, h, px[tl + 2],
           px[tl + 1], px[tl], px[tl + 3], px[mid + 2], px[mid + 1], px[mid], px[mid + 3],
           HashPixels(px.data(), px.size()));
}

// ---- 诊断：COM 注册到底能不能用 ----
static void DiagnoseCom() {
    const CLSID clsid = {0x8f2a6c4e, 0x5b17, 0x4e3d, {0x9a, 0x21, 0x7c, 0x4f, 0x0d, 0x5a, 0x9b, 0x63}};
    IUnknown* p = nullptr;
    HRESULT hr = CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, IID_IUnknown, (void**)&p);
    printf("cocreate_iunknown_hr=0x%08lX\n", (unsigned long)hr);
    if (p) p->Release();
    p = nullptr;
    hr = CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, kIIDThumbnailProvider, (void**)&p);
    printf("cocreate_thumbprovider_hr=0x%08lX\n", (unsigned long)hr);
    if (p) p->Release();

    // 直接从 DLL 取类工厂，绕开注册表，验证 DLL 本身是好的
    WCHAR path[MAX_PATH] = {0};
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT,
                      L"CLSID\\{8F2A6C4E-5B17-4E3D-9A21-7C4F0D5A9B63}\\InprocServer32", 0, KEY_READ,
                      &key) == ERROR_SUCCESS) {
        DWORD cb = sizeof(path) - sizeof(WCHAR);
        RegQueryValueW(key, nullptr, path, (LONG*)&cb);
        RegCloseKey(key);
    }
    printf("dll_from_registry=%d\n", path[0] ? 1 : 0);
    if (path[0]) {
        HMODULE mod = LoadLibraryW(path);
        printf("loadlibrary_hr=0x%08lX\n", (unsigned long)(mod ? 0 : HRESULT_FROM_WIN32(GetLastError())));
        if (mod) {
            auto getClassObject = (HRESULT(__stdcall*)(REFCLSID, REFIID, void**))GetProcAddress(mod, "DllGetClassObject");
            printf("dllgetclassobject_found=%d\n", getClassObject ? 1 : 0);
            if (getClassObject) {
                IClassFactory* f = nullptr;
                HRESULT hr2 = getClassObject(clsid, IID_IClassFactory, (void**)&f);
                printf("dllgetclassobject_hr=0x%08lX factory=%d\n", (unsigned long)hr2, f ? 1 : 0);
                if (f) f->Release();
            }
        }
    }
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        printf("usage: thumbprobe <file> [size]\n");
        return 2;
    }
    const UINT size = (argc >= 3) ? static_cast<UINT>(_wtoi(argv[2])) : 256u;

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    DiagnoseCom();

    IShellItemImageFactory* factory = nullptr;
    HRESULT hr = SHCreateItemFromParsingName(argv[1], nullptr, kIIDShellItemImageFactory,
                                            reinterpret_cast<void**>(&factory));
    printf("create=0x%08lX\n", static_cast<unsigned long>(hr));
    if (FAILED(hr) || !factory) {
        CoUninitialize();
        return 1;
    }

    printf("file_ok=1\n");
    SIZE want{static_cast<LONG>(size), static_cast<LONG>(size)};

    HBITMAP thumb = nullptr;
    hr = factory->GetImage(want, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &thumb);
    printf("thumbonly_hr=0x%08lX\n", static_cast<unsigned long>(hr));
    Report("thumbonly", thumb);
    if (thumb) DeleteObject(thumb);

    HBITMAP icon = nullptr;
    hr = factory->GetImage(want, SIIGBF_ICONONLY, &icon);
    printf("icononly_hr=0x%08lX\n", static_cast<unsigned long>(hr));
    Report("icononly", icon);
    if (icon) DeleteObject(icon);

    HBITMAP any = nullptr;
    hr = factory->GetImage(want, SIIGBF_BIGGERSIZEOK, &any);
    printf("any_hr=0x%08lX\n", static_cast<unsigned long>(hr));
    Report("any", any);
    if (any) DeleteObject(any);

    factory->Release();
    CoUninitialize();
    return 0;
}
