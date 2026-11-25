// 用"降权令牌"启动一个子进程，并报告子进程的完整性级别与弹出的对话框。
//
// 背景：PhotoLite 在提权（High 完整性）进程里调 SHOpenWithDialog 会卡死不返回，
// 退路 OpenWith.exe 也会崩。Windows 上让"提权进程去用 shell 的 UI"的标准做法不是
// 直接调，而是**用降权令牌把真正的宿主拉起来**，让它在中完整性级别里干活。
//
// 这个探针只验证这件事能不能成，验证完再决定 PhotoLite 怎么用。
//
// 编译：
//   g++ -std=c++17 -municode -O1 -o tests\out\medium-launch.exe tests\medium-launch.cpp \
//       -mconsole -static -ladvapi32 -luser32
// 用法：
//   medium-launch.exe <exe> [参数...]
// 输出：CreateProcessAsUser 结果、子进程 pid、子进程令牌的 TokenElevation / 完整性 RID、
//       2.5 秒内该进程有没有冒出 #32770 窗口（对话框）。
#include <windows.h>
#include <winsafer.h>

// MinGW 的 winsafer.h 少了这个常量（MSDN: SaferCreateLevel 的 dwOpenFlags）
#ifndef SAFER_OPEN_NORESTRICTIONS
#define SAFER_OPEN_NORESTRICTIONS 0x00010000
#endif

#include <cstdio>
#include <string>
#include <vector>

namespace {

std::wstring ClassOf(HWND h) {
    wchar_t buf[256]{};
    GetClassNameW(h, buf, 256);
    return buf;
}

std::wstring TitleOf(HWND h) {
    wchar_t buf[512]{};
    GetWindowTextW(h, buf, 512);
    return buf;
}

BOOL CALLBACK EnumProc(HWND h, LPARAM p) {
    auto* rows = reinterpret_cast<std::vector<std::wstring>*>(p);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    rows->push_back(std::to_wstring(pid) + L"|" + ClassOf(h) + L"|" + TitleOf(h));
    return TRUE;
}

// 读进程令牌的"提权与否"和完整性 RID
void ReportToken(DWORD pid) {
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) {
        wprintf(L"  OpenProcess failed: %lu\n", GetLastError());
        return;
    }
    HANDLE tok = nullptr;
    if (!OpenProcessToken(proc, TOKEN_QUERY, &tok)) {
        wprintf(L"  OpenProcessToken failed: %lu\n", GetLastError());
        CloseHandle(proc);
        return;
    }
    TOKEN_ELEVATION elev{};
    DWORD len = 0;
    if (GetTokenInformation(tok, TokenElevation, &elev, sizeof(elev), &len)) {
        wprintf(L"  TokenElevation = %lu\n", elev.TokenIsElevated);
    }
    BYTE buf[256]{};
    if (GetTokenInformation(tok, TokenIntegrityLevel, buf, sizeof(buf), &len)) {
        auto* tml = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buf);
        DWORD rid = *GetSidSubAuthority(
            tml->Label.Sid, static_cast<DWORD>(*GetSidSubAuthorityCount(tml->Label.Sid) - 1));
        wprintf(L"  integrity RID = %lu (0x%lX)\n", rid, rid);
    }
    CloseHandle(tok);
    CloseHandle(proc);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        wprintf(L"usage: medium-launch <exe> [args...]\n");
        return 2;
    }

    std::wstring cmdline;
    for (int i = 1; i < argc; ++i) {
        if (i > 1) cmdline += L' ';
        const std::wstring a = argv[i];
        const bool needsQuote = a.find(L' ') != std::wstring::npos;
        cmdline += needsQuote ? (L"\"" + a + L"\"") : a;
    }

    HANDLE self = GetCurrentProcess();
    HANDLE tok = nullptr;

    // 优先用 Safer 的 NORMALUSER 级别：它给的是"UAC 过滤后的普通用户令牌"（完整性=中）。
    // 注意 CreateRestrictedToken(LUA_TOKEN) 在 High 令牌上会掉到 **Low**(0x1000)，
    // 那个级别连 shell 的对话框都用不了 —— 第一次就是这么失败的。
    SAFER_LEVEL_HANDLE level = nullptr;
    const BOOL saferOk =
        SaferCreateLevel(SAFER_SCOPEID_USER, SAFER_LEVELID_NORMALUSER, SAFER_OPEN_NORESTRICTIONS,
                         &level, nullptr) &&
        SaferComputeTokenFromLevel(level, nullptr, &tok, 0, nullptr);
    if (saferOk && tok) {
        wprintf(L"token: Safer NORMALUSER\n");
    } else {
        wprintf(L"Safer failed (%lu), falling back to CreateRestrictedToken\n", GetLastError());
        if (tok) CloseHandle(tok);
        if (level) SaferCloseLevel(level);
        level = nullptr;
        if (!OpenProcessToken(self, TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &tok)) {
            wprintf(L"OpenProcessToken failed: %lu\n", GetLastError());
            return 1;
        }
        HANDLE restricted = nullptr;
        if (!CreateRestrictedToken(tok, LUA_TOKEN | DISABLE_MAX_PRIVILEGE, 0, nullptr, 0, nullptr, 0,
                                   nullptr, &restricted)) {
            wprintf(L"CreateRestrictedToken failed: %lu\n", GetLastError());
            CloseHandle(tok);
            return 1;
        }
        CloseHandle(tok);
        tok = restricted;
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> mutableCmd(cmdline.begin(), cmdline.end());
    mutableCmd.push_back(L'\0');

    BOOL ok = CreateProcessAsUserW(tok, nullptr, mutableCmd.data(), nullptr, nullptr, FALSE,
                                   CREATE_UNICODE_ENVIRONMENT, nullptr, nullptr, &si, &pi);
    DWORD err = GetLastError();
    if (!ok) {
        // 有些环境缺 SE_ASSIGNPRIMARYTOKEN，退到 CreateProcessWithTokenW（要 SE_IMPERSONATE）
        wprintf(L"CreateProcessAsUser failed: %lu, trying CreateProcessWithTokenW\n", err);
        ok = CreateProcessWithTokenW(tok, LOGON_WITH_PROFILE, nullptr, mutableCmd.data(), 0, nullptr,
                                     nullptr, &si, &pi);
        err = GetLastError();
    }
    CloseHandle(tok);
    if (level) SaferCloseLevel(level);

    if (!ok) {
        wprintf(L"launch FAILED: %lu\n", err);
        return 1;
    }
    wprintf(L"child pid = %lu\n", pi.dwProcessId);
    ReportToken(pi.dwProcessId);

    // 给对话框 2.5 秒出现
    std::vector<std::wstring> dialogs;
    for (int i = 0; i < 25; ++i) {
        Sleep(100);
        std::vector<std::wstring> all;
        EnumWindows(EnumProc, reinterpret_cast<LPARAM>(&all));
        dialogs.clear();
        const std::wstring prefix = std::to_wstring(pi.dwProcessId) + L"|#32770|";
        for (const auto& row : all) {
            if (row.rfind(prefix, 0) == 0) dialogs.push_back(row);
        }
        if (!dialogs.empty()) break;
    }

    wprintf(L"dialogs: %zu\n", dialogs.size());
    for (const auto& d : dialogs) {
        wprintf(L"  %ls\n", d.c_str());
        // 只关自己拉起来的这套，别动用户别的窗口
        HWND target = nullptr;
        auto ctx = std::make_pair(pi.dwProcessId, &target);
        EnumWindows(
            [](HWND h, LPARAM p) -> BOOL {
                auto* c = reinterpret_cast<std::pair<DWORD, HWND*>*>(p);
                DWORD pid = 0;
                GetWindowThreadProcessId(h, &pid);
                if (pid == c->first && ClassOf(h) == L"#32770") {
                    *c->second = h;
                    return FALSE;
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&ctx));
        if (target) PostMessageW(target, WM_CLOSE, 0, 0);
    }

    WaitForSingleObject(pi.hProcess, 1500);
    TerminateProcess(pi.hProcess, 0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return dialogs.empty() ? 1 : 0;
}
