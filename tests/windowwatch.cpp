// windowwatch.cpp —— 监视新出现的顶层窗口（用于验证 shell 对话框是否弹出）
// 用法: windowwatch.exe <观察毫秒> [采样间隔毫秒] [-v]
//       windowwatch.exe dump          立刻列出当前所有可见顶层窗口（含 class/pid/进程名/标题）
// 输出: 每个新窗口一行 [t=毫秒] hwnd pid class proc title（UTF-8）
// 只观察，不干扰目标进程。
//
// 用法要点（都踩过）：
//   * Win10 的「打开方式」选择器**不是 #32770**，别用"有没有 #32770"判断它弹没弹；
//   * 把本工具放进 Start-Job 里跑时，有时看不到其它进程新建的窗口；
//     测 shell 弹窗的稳妥做法是：本工具在前台跑，用 Start-Job 去投递命令；
//   * 只想确认"进程起来没有"时，直接轮询进程名比看窗口更可靠。

#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>
#include <set>
#include <vector>
#include <cstdio>
#include <cwchar>

namespace {

std::set<HWND> g_seen;
std::vector<std::wstring> g_lines;
int g_newCount = 0;
const int kMaxReport = 80;

std::wstring ClassOf(HWND h) {
    wchar_t buf[256] = {};
    GetClassNameW(h, buf, 255);
    return buf;
}

std::wstring TitleOf(HWND h) {
    wchar_t buf[512] = {};
    GetWindowTextW(h, buf, 511);
    return buf;
}

std::wstring ProcOf(DWORD pid) {
    std::wstring path;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (p) {
        wchar_t buf[MAX_PATH] = {};
        DWORD n = MAX_PATH;
        if (QueryFullProcessImageNameW(p, 0, buf, &n)) path.assign(buf, n);
        CloseHandle(p);
    }
    size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos) path = path.substr(slash + 1);
    return path.empty() ? L"?" : path;
}

void Emit(const std::wstring& w) {
    std::wstring line = w + L"\n";
    int need = WideCharToMultiByte(CP_UTF8, 0, line.c_str(), (int)line.size(), nullptr, 0, nullptr, nullptr);
    if (need <= 0) return;
    std::string utf8((size_t)need, '\0');
    WideCharToMultiByte(CP_UTF8, 0, line.c_str(), (int)line.size(), &utf8[0], need, nullptr, nullptr);
    fwrite(utf8.data(), 1, utf8.size(), stdout);
}

int g_enumTotal = 0;
int g_enumVisible = 0;

BOOL CALLBACK EnumProc(HWND h, LPARAM lp) {
    const int elapsed = (int)lp;
    ++g_enumTotal;
    if (IsWindowVisible(h)) ++g_enumVisible;
    if (g_seen.count(h)) return TRUE;
    g_seen.insert(h);
    if (elapsed < 0) return TRUE;  // 预登记阶段，静默
    if (!IsWindowVisible(h)) return TRUE;
    if (g_newCount >= kMaxReport) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    wchar_t buf[1400];
    std::wstring title = TitleOf(h);
    swprintf(buf, 1400, L"[t=%5dms] hwnd=0x%p pid=%5lu class=%-30ls proc=%-22ls title=%ls",
             elapsed, (void*)h, pid, ClassOf(h).c_str(), ProcOf(pid).c_str(),
             title.empty() ? L"-" : title.c_str());
    g_lines.push_back(buf);
    ++g_newCount;
    return TRUE;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    int total = 10000, step = 250;
    if (argc > 1) total = _wtoi(argv[1]);
    if (argc > 2) step = _wtoi(argv[2]);
    if (step < 50) step = 50;

    if (argc > 1 && std::wstring(argv[1]) == L"dump") {
        EnumWindows(
            [](HWND h, LPARAM) -> BOOL {
                if (!IsWindowVisible(h)) return TRUE;
                DWORD pid = 0;
                GetWindowThreadProcessId(h, &pid);
                wchar_t buf[1400];
                std::wstring title = TitleOf(h);
                swprintf(buf, 1400, L"hwnd=0x%p pid=%5lu class=%-30ls proc=%-22ls title=%ls",
                         (void*)h, pid, ClassOf(h).c_str(), ProcOf(pid).c_str(),
                         title.empty() ? L"-" : title.c_str());
                Emit(buf);
                return TRUE;
            },
            (LPARAM)0);
        Emit(L"[done] dump");
        return 0;
    }

    EnumWindows(EnumProc, (LPARAM)-1);  // 预登记现有窗口

    const bool verbose = (argc > 3 && std::wstring(argv[3]) == L"-v");
    for (int t = 0; t <= total; t += step) {
        const int before = g_enumTotal;
        const int beforeVisible = g_enumVisible;
        EnumWindows(EnumProc, (LPARAM)t);
        for (auto& s : g_lines) Emit(s);
        g_lines.clear();
        if (verbose) {
            wchar_t dbg[256];
            swprintf(dbg, 256, L"[tick t=%d] enum=+%d vis=+%d new=%d", t, g_enumTotal - before,
                     g_enumVisible - beforeVisible, g_newCount);
            Emit(dbg);
        }
        fflush(stdout);
        Sleep((DWORD)step);
    }
    wchar_t tail[256];
    swprintf(tail, 256, L"[done] new visible windows: %d  (enumerated %d windows, %d visible)",
             g_newCount, g_enumTotal, g_enumVisible);
    Emit(tail);
    return 0;
}
