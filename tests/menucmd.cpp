// 菜单命令探针：启动 PhotoLite、给主窗口投递一条 WM_COMMAND，然后报告它弹出的对话框。
//
// 为什么不用 PowerShell 干这件事：跨进程 UI 检查要一堆 P/Invoke 声明，写错一个就白跑一轮。
// 这个工具编译一次就能反复用，也是"菜单命令是否真的接到了"的回归手段。
//
// 编译：
//   g++ -std=c++17 -municode -O1 -o tests\out\menucmd.exe tests\menucmd.cpp -mconsole -static -luser32
// 用法：
//   menucmd.exe <PhotoLite.exe> <image> <commandId> [等待毫秒]
//   例：menucmd.exe bin\PhotoLite.exe a.png 40005 1200
// 输出：命中的对话框标题与正文（正文用 WM_GETTEXT 从 Static 控件取），随后自动关闭它们。
// 退出码：0 = 至少出现了一个对话框；1 = 一个都没有。
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

namespace {

struct Found {
    HWND hwnd;
    std::wstring title;
    std::wstring text;
};

std::wstring WindowText(HWND h) {
    wchar_t buf[512]{};
    GetWindowTextW(h, buf, 512);
    return buf;
}

std::wstring ClassOf(HWND h) {
    wchar_t buf[256]{};
    GetClassNameW(h, buf, 256);
    return buf;
}

BOOL CALLBACK CollectProc(HWND h, LPARAM param) {
    auto* out = reinterpret_cast<std::vector<HWND>*>(param);
    out->push_back(h);
    return TRUE;
}

BOOL CALLBACK ChildProc(HWND h, LPARAM param) {
    auto* acc = reinterpret_cast<std::wstring*>(param);
    if (ClassOf(h) == L"Static") {
        wchar_t buf[1024]{};
        SendMessageW(h, WM_GETTEXT, 1024, reinterpret_cast<LPARAM>(buf));
        if (buf[0]) {
            if (!acc->empty()) *acc += L" | ";
            *acc += buf;
        }
    }
    return TRUE;
}

std::vector<Found> DialogsOf(DWORD pid) {
    std::vector<HWND> all;
    EnumWindows(CollectProc, reinterpret_cast<LPARAM>(&all));
    std::vector<Found> dialogs;
    for (HWND h : all) {
        DWORD owner = 0;
        GetWindowThreadProcessId(h, &owner);
        if (owner != pid) continue;
        if (ClassOf(h) != L"#32770") continue;
        Found f;
        f.hwnd = h;
        f.title = WindowText(h);
        EnumChildWindows(h, ChildProc, reinterpret_cast<LPARAM>(&f.text));
        dialogs.push_back(f);
    }
    return dialogs;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 4) {
        wprintf(L"usage: menucmd <PhotoLite.exe> <image> <commandId> [waitMs]\n");
        return 2;
    }
    // 命令号可以用逗号分隔写多条：40016,40018 = 先转再存
    std::vector<UINT> commands;
    {
        std::wstring spec = argv[3];
        size_t start = 0;
        while (start <= spec.size()) {
            const size_t comma = spec.find(L',', start);
            const std::wstring piece =
                spec.substr(start, comma == std::wstring::npos ? std::wstring::npos : comma - start);
            if (!piece.empty()) commands.push_back(static_cast<UINT>(_wtoi(piece.c_str())));
            if (comma == std::wstring::npos) break;
            start = comma + 1;
        }
    }
    const int waitMs = (argc >= 5) ? _wtoi(argv[4]) : 1500;

    std::wstring cmdline = L"\"" + std::wstring(argv[1]) + L"\" \"" + std::wstring(argv[2]) + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        wprintf(L"CreateProcess failed: %lu\n", GetLastError());
        return 3;
    }
    CloseHandle(pi.hThread);

    HWND main = nullptr;
    for (int i = 0; i < 100 && !main; ++i) {
        Sleep(100);
        struct Ctx {
            DWORD pid;
            HWND found;
        } ctx{pi.dwProcessId, nullptr};
        EnumWindows(
            [](HWND h, LPARAM p) -> BOOL {
                auto* c = reinterpret_cast<Ctx*>(p);
                DWORD owner = 0;
                GetWindowThreadProcessId(h, &owner);
                if (owner == c->pid && ClassOf(h) == L"PhotoLiteMain") {
                    c->found = h;
                    return FALSE;
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&ctx));
        main = ctx.found;
    }
    if (!main) {
        wprintf(L"main window not found\n");
        TerminateProcess(pi.hProcess, 1);
        return 3;
    }
    wprintf(L"main window: %ls  (title: %ls)\n", ClassOf(main).c_str(), WindowText(main).c_str());
    Sleep(600);

    const ULONGLONG t0 = GetTickCount64();
    for (size_t i = 0; i < commands.size(); ++i) {
        if (i > 0) Sleep(250);   // 给上一条命令留出完成的时间（保存/另存为都不是瞬间的）
        PostMessageW(main, WM_COMMAND, MAKEWPARAM(commands[i], 0), 0);
    }

    std::vector<Found> dialogs;
    for (int waited = 0; waited < waitMs; waited += 100) {
        Sleep(100);
        dialogs = DialogsOf(pi.dwProcessId);
        if (!dialogs.empty()) break;
    }
    const ULONGLONG elapsed = GetTickCount64() - t0;

    for (UINT command : commands) wprintf(L"command %u ", command);
    wprintf(L"-> %zu dialog(s) after %llu ms\n", dialogs.size(), elapsed);
    for (const Found& d : dialogs) {
        wprintf(L"  title: %ls\n  text : %ls\n", d.title.c_str(), d.text.c_str());
        PostMessageW(d.hwnd, WM_CLOSE, 0, 0);
    }

    const std::wstring finalTitle = WindowText(main);
    wprintf(L"final title: %ls\n", finalTitle.c_str());
    // 控制台的代码页会把中文变成"?"，所以再把标题按 UTF-16 码位打一遍，测试才能断言
    wprintf(L"title-cp:");
    for (const wchar_t* c = finalTitle.c_str(); *c; ++c) wprintf(L" %04X", static_cast<unsigned>(*c));
    wprintf(L"\n");
    Sleep(400);
    TerminateProcess(pi.hProcess, 0);
    CloseHandle(pi.hProcess);
    return dialogs.empty() ? 1 : 0;
}
