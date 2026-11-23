// Scope probe: which system-setting operations are denied for an exe sitting in a given folder?
// Run the same binary from two folders and compare. Writes results to a log beside the exe.
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <shlobj.h>
#include <cstdio>
#include <string>
#include <vector>

static FILE* g_log = nullptr;

static void Say(const wchar_t* fmt, ...) {
    if (!g_log) return;
    va_list a;
    va_start(a, fmt);
    vfwprintf(g_log, fmt, a);
    va_end(a);
    fwprintf(g_log, L"\n");
    fflush(g_log);
}

static void ProbeSpi(UINT action, const wchar_t* label, PVOID param) {
    SetLastError(0);
    const BOOL ok = SystemParametersInfoW(action, 0, param, SPIF_UPDATEINIFILE | SPIF_SENDWININICHANGE);
    Say(L"SPI %ls -> ok=%d err=%lu", label, ok, GetLastError());
}

int wmain(int argc, wchar_t** argv) {
    DeleteFileW(L"scope.log");
    _wfopen_s(&g_log, L"scope.log", L"w, ccs=UTF-8");
    if (!g_log) return 2;

    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    Say(L"exe=%ls", self);   // %s is narrow in wprintf

    // 0) who am I, really
    {
        wchar_t user[256] = {}; DWORD un = 256;
        GetUserNameW(user, &un);
        HANDLE tok = nullptr;
        OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok);
        DWORD elev = 0, restricted = 0;
        if (tok) {
            DWORD ret = 0;
            GetTokenInformation(tok, TokenElevation, &elev, sizeof(elev), &ret);
            GetTokenInformation(tok, TokenIsRestricted, &restricted, sizeof(restricted), &ret);
            DWORD il = 0;
            GetTokenInformation(tok, TokenIntegrityLevel, nullptr, 0, &il);
            std::vector<BYTE> buf(il);
            DWORD rid = 0;
            if (il && GetTokenInformation(tok, TokenIntegrityLevel, buf.data(), il, &ret)) {
                auto* label = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buf.data());
                const DWORD n = *GetSidSubAuthorityCount(label->Label.Sid);
                rid = *GetSidSubAuthority(label->Label.Sid, n - 1);
            }
            Say(L"user=%ls elev=%lu restricted=%lu integrityRid=0x%lX", user, elev, restricted, rid);
            CloseHandle(tok);
        }
    }

    // 1) wallpaper
    if (argc >= 2) ProbeSpi(SPI_SETDESKWALLPAPER, L"SETDESKWALLPAPER", argv[1]);

    // 2) mouse speed (an unrelated, harmless system setting)
    int speed = 10;
    SystemParametersInfoW(SPI_GETMOUSESPEED, 0, &speed, 0);
    ProbeSpi(SPI_SETMOUSESPEED, L"SETMOUSESPEED", reinterpret_cast<PVOID>(static_cast<INT_PTR>(speed)));

    // 3) screen saver timeout
    ProbeSpi(SPI_SETSCREENSAVETIMEOUT, L"SETSCREENSAVETIMEOUT",
             reinterpret_cast<PVOID>(static_cast<INT_PTR>(600)));

    // 4) write into the wallpaper transcode folder
    {
        wchar_t dir[MAX_PATH] = {};
        SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, dir);
        const std::wstring p = std::wstring(dir) + L"\\Microsoft\\Windows\\Themes\\pl-probe.tmp";
        SetLastError(0);
        HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_TEMPORARY, nullptr);
        Say(L"create Themes\\pl-probe.tmp -> h=%p err=%lu", h, GetLastError());
        if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); DeleteFileW(p.c_str()); }
    }

    // 5) rewrite the wallpaper registry value with its current content
    {
        HKEY k = nullptr;
        const wchar_t* sub = L"Control Panel\\Desktop";
        LSTATUS st = RegOpenKeyExW(HKEY_CURRENT_USER, sub, 0, KEY_READ | KEY_SET_VALUE, &k);
        Say(L"RegOpenKeyEx(HKCU\\Control Panel\\Desktop) -> %ld", st);
        if (st == ERROR_SUCCESS) {
            wchar_t cur[MAX_PATH] = {};
            DWORD cb = sizeof(cur);
            RegQueryValueExW(k, L"WallPaper", nullptr, nullptr, reinterpret_cast<LPBYTE>(cur), &cb);
            const LSTATUS w = RegSetValueExW(k, L"WallPaper", 0, REG_SZ,
                                             reinterpret_cast<const BYTE*>(cur),
                                             static_cast<DWORD>((wcslen(cur) + 1) * sizeof(wchar_t)));
            Say(L"RegSetValueEx(WallPaper) -> %ld", w);
            RegCloseKey(k);
        }
    }

    // 6) neutral registry write (control for the above)
    {
        HKEY k = nullptr;
        LSTATUS st = RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\PLScopeProbe", 0, nullptr, 0,
                                     KEY_WRITE, nullptr, &k, nullptr);
        Say(L"RegCreateKeyEx(HKCU\\Software\\PLScopeProbe) -> %ld", st);
        if (st == ERROR_SUCCESS) { RegCloseKey(k); RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\PLScopeProbe"); }
    }

    Say(L"done");
    fclose(g_log);
    return 0;
}
