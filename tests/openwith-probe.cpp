// SHOpenWithDialog 探针：只回答一个问题 —— 在本机上这个 API 会不会弹出"打开方式"对话框、返回什么。
//
// 为什么需要它：PhotoLite 里点「打开方式…」在提权环境下没反应。SHOpenWithDialog 的行为
// 依进程完整性级别而变，而"提权进程调 shell 对话框"这件事本来就容易被拒，所以要把 HRESULT
// 拿到手，别猜。
//
// 编译：
//   g++ -std=c++17 -municode -O1 -o tests\out\openwith-probe.exe tests\openwith-probe.cpp \
//       -mconsole -static -lole32 -lshell32 -luser32 -lgdi32
// 用法：
//   openwith-probe.exe "C:\path\to\file.png" [日志文件]
// 输出：CoInitialize 与 SHOpenWithDialog 的 HRESULT；同时写进日志文件（默认 .\openwith-probe.log）
//
// 注意：探针带真实消息循环（隐藏窗口 + SetTimer），否则 SHOpenWithDialog 可能一直不返回
// —— 这是第一次探测时踩的坑（进程挂住 30 秒以上）。
#include <windows.h>
#include <shlobj.h>

#include <cstdarg>
#include <cstdio>
#include <string>

namespace {

const UINT_PTR kTimerId = 1;
const UINT kTimerMs = 400;
std::wstring g_file;
std::wstring g_log;
HRESULT g_hr = E_FAIL;

void Log(const wchar_t* fmt, ...) {
    wchar_t buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
    va_end(ap);
    wprintf(L"%ls\n", buf);
    fflush(stdout);
    if (!g_log.empty()) {
        FILE* f = nullptr;
        if (_wfopen_s(&f, g_log.c_str(), L"a, ccs=UTF-8") == 0 && f) {
            fwprintf(f, L"%ls\n", buf);
            fclose(f);
        }
    }
}

LRESULT CALLBACK ProbeProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_TIMER:
            if (wp == kTimerId) {
                KillTimer(hwnd, kTimerId);
                OPENASINFO info{};
                info.pcszFile = g_file.c_str();
                info.pcszClass = nullptr;
                info.oaifInFlags = OAIF_ALLOW_REGISTRATION | OAIF_EXEC;
                // 关键实验：把调用线程的 DPI 感知临时切成 UNAWARE。我们的清单是 PerMonitorV2，
                // 而 rundll32（照片查看器的宿主）是 system-aware —— XAML 选择器在 PMv2 里可能卡住。
                SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_UNAWARE);
                Log(L"caller DPI context -> UNAWARE");
                Log(L"calling SHOpenWithDialog(\"%ls\") ...", g_file.c_str());
                const ULONGLONG t0 = GetTickCount64();
                g_hr = SHOpenWithDialog(hwnd, &info);
                Log(L"SHOpenWithDialog -> 0x%08lX  (took %llu ms)",
                    static_cast<unsigned long>(g_hr), GetTickCount64() - t0);
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            }
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        wprintf(L"usage: openwith-probe <file> [logfile]\n");
        return 2;
    }
    g_file = argv[1];
    g_log = (argc >= 3) ? argv[2] : L"openwith-probe.log";

    Log(L"--- openwith-probe ---");
    BOOL admin = IsUserAnAdmin();
    Log(L"IsUserAnAdmin = %d", admin ? 1 : 0);

    const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const HRESULT hrOle = OleInitialize(nullptr);
    Log(L"OleInitialize -> 0x%08lX", static_cast<unsigned long>(hrOle));
    Log(L"CoInitializeEx -> 0x%08lX", static_cast<unsigned long>(hrInit));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = ProbeProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"PhotoLiteOpenWithProbe";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"probe", WS_OVERLAPPEDWINDOW, 100, 100, 300, 200,
                               nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) {
        Log(L"CreateWindow FAILED err=%lu", GetLastError());
        return 1;
    }
    SetTimer(hwnd, kTimerId, kTimerMs, nullptr);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    Log(L"result: 0x%08lX%s", static_cast<unsigned long>(g_hr),
        SUCCEEDED(g_hr) ? L"  (SUCCEEDED)" : L"  (FAILED)");
    if (hrInit == S_OK || hrInit == S_FALSE) CoUninitialize();
    return SUCCEEDED(g_hr) ? 0 : 1;
}
