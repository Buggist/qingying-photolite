// shellperm.cpp —— 量一个进程能不能驱动 shell（不依赖人眼看屏幕）
//
// 用法: shellperm.exe <某个文件的完整路径>
// 做三件事，每件都打印结果：
//   1. 打印自己的完整性级别（IL）
//   2. SPI_SETDESKWALLPAPER（用“当前壁纸”自己的路径去设 —— 值不变，屏幕上不会变样，
//      只是为了拿 SystemParametersInfo 的返回值）
//   3. SHParseDisplayName + SHOpenFolderAndSelectItems（“打开文件位置”），
//      再等 1.5 秒数一遍资源管理器窗口，看有没有真的开出/切到目标文件夹
//
// 编译:
//   g++ -std=c++17 -O2 -municode tests\shellperm.cpp -o tests\out\shellperm.exe -mconsole ^
//       -static -lshell32 -lole32 -ladvapi32 -luuid -luser32

#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <sddl.h>

#include <cstdio>
#include <string>
#include <vector>

namespace {

void Emit(const std::wstring& w) {
    std::wstring line = w + L"\n";
    int need = WideCharToMultiByte(CP_UTF8, 0, line.c_str(), (int)line.size(), nullptr, 0, nullptr, nullptr);
    if (need <= 0) return;
    std::string utf8((size_t)need, '\0');
    WideCharToMultiByte(CP_UTF8, 0, line.c_str(), (int)line.size(), &utf8[0], need, nullptr, nullptr);
    fwrite(utf8.data(), 1, utf8.size(), stdout);
    fflush(stdout);
}

std::wstring Fmt(const wchar_t* fmt, ...) {
    wchar_t buf[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, 2048, _TRUNCATE, fmt, ap);
    va_end(ap);
    return buf;
}

DWORD OwnIntegrity() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return 0;
    DWORD size = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
    std::string buf(size, '\0');
    DWORD rid = 0;
    if (GetTokenInformation(token, TokenIntegrityLevel, &buf[0], size, &size)) {
        auto* label = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(&buf[0]);
        rid = *GetSidSubAuthority(label->Label.Sid, (DWORD)(*GetSidSubAuthorityCount(label->Label.Sid) - 1));
    }
    CloseHandle(token);
    return rid;
}

std::wstring ClassOf(HWND h) {
    wchar_t buf[256]{};
    GetClassNameW(h, buf, 255);
    return buf;
}

std::wstring TitleOf(HWND h) {
    wchar_t buf[512]{};
    GetWindowTextW(h, buf, 511);
    return buf;
}

struct WindowCount {
    int cabinets = 0;
    std::vector<std::wstring> titles;
};

BOOL CALLBACK CountProc(HWND h, LPARAM lp) {
    auto* out = reinterpret_cast<WindowCount*>(lp);
    if (!IsWindowVisible(h)) return TRUE;
    if (ClassOf(h) == L"CabinetWClass") {
        ++out->cabinets;
        out->titles.push_back(TitleOf(h));
    }
    return TRUE;
}

WindowCount CountCabinets() {
    WindowCount c;
    EnumWindows(CountProc, reinterpret_cast<LPARAM>(&c));
    return c;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const DWORD rid = OwnIntegrity();
    Emit(Fmt(L"self il=0x%04lX (%ls)", rid,
             rid == 0x1000 ? L"Low" : rid == 0x2000 ? L"Medium" : rid == 0x3000 ? L"High" : L"?"));

    // --- 1. 壁纸（用当前值去设，屏幕不变） ---------------------------------
    wchar_t current[MAX_PATH]{};
    DWORD cb = sizeof(current);
    HKEY key = nullptr;
    std::wstring wallpaper;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", 0, KEY_QUERY_VALUE, &key) ==
        ERROR_SUCCESS) {
        if (RegQueryValueExW(key, L"WallPaper", nullptr, nullptr, reinterpret_cast<LPBYTE>(current), &cb) ==
            ERROR_SUCCESS) {
            wallpaper = current;
        }
        RegCloseKey(key);
    }
    if (wallpaper.empty()) {
        Emit(L"wallpaper: 读不到当前壁纸路径，跳过");
    } else {
        const BOOL ok = SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0,
                                              const_cast<wchar_t*>(wallpaper.c_str()),
                                              SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
        Emit(Fmt(L"SPI_SETDESKWALLPAPER ok=%d err=%lu  (path=%ls)", ok ? 1 : 0, GetLastError(),
                 wallpaper.c_str()));
    }

    if (argc < 2) {
        Emit(L"没有给文件路径，跳过“打开文件位置”");
        return 0;
    }
    const std::wstring target = argv[1];

    // --- 2. 打开文件位置 ---------------------------------------------------
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const WindowCount before = CountCabinets();
    Emit(Fmt(L"before: %d 个资源管理器窗口", before.cabinets));

    PIDLIST_ABSOLUTE pidl = nullptr;
    const HRESULT parse = SHParseDisplayName(target.c_str(), nullptr, &pidl, 0, nullptr);
    Emit(Fmt(L"SHParseDisplayName hr=0x%08lX pidl=%ls", (unsigned long)parse, pidl ? L"ok" : L"null"));
    if (pidl) {
        const HRESULT open = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        Emit(Fmt(L"SHOpenFolderAndSelectItems hr=0x%08lX %ls", (unsigned long)open,
                 SUCCEEDED(open) ? L"(成功)" : L"(失败)"));
        CoTaskMemFree(pidl);
    }

    Sleep(1500);
    const WindowCount after = CountCabinets();
    Emit(Fmt(L"after : %d 个资源管理器窗口", after.cabinets));
    for (const auto& t : after.titles) Emit(L"  cabinet: " + t);
    Emit(Fmt(L"新增窗口数: %d", after.cabinets - before.cabinets));
    CoUninitialize();
    return 0;
}
