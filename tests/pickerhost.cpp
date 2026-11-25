// 最小 DLL 探针：让 rundll32.exe 帮我们调用 SHOpenWithDialog。
//
// 动机：照片查看器就是跑在 rundll32 里的（PhotoViewer.dll），它的「打开方式」能用；
// 而我们自己的进程里同一个 API 会一直挂住。要验证的假设只有一个：
// **是不是"rundll32 宿主"这个身份让它能工作**。
//
// 编译：
//   g++ -std=c++17 -shared -O1 -o tests\out\pickerhost.dll tests\pickerhost.cpp \
//       -static-libgcc -static-libstdc++ -lole32 -lshell32 -luser32
// 用法：
//   rundll32.exe <完整路径>\pickerhost.dll,ShowPickerW "<文件>"
// 日志：pickerhost.log（当前目录）
#include <windows.h>
#include <shlobj.h>

#include <cstdio>
#include <string>

namespace {

std::wstring g_file;

void Log(const wchar_t* fmt, ...) {
    wchar_t buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
    va_end(ap);
    FILE* f = nullptr;
    if (_wfopen_s(&f, L"pickerhost.log", L"a, ccs=UTF-8") == 0 && f) {
        fwprintf(f, L"%ls\n", buf);
        fclose(f);
    }
}

DWORD WINAPI Worker(LPVOID) {
    Log(L"--- pickerhost (rundll32 hosted) ---");
    Log(L"IsUserAnAdmin=%d", IsUserAnAdmin() ? 1 : 0);
    Log(L"file=%ls", g_file.c_str());
    const HRESULT hrOle = OleInitialize(nullptr);
    Log(L"OleInitialize -> 0x%08lX", static_cast<unsigned long>(hrOle));

    OPENASINFO info{};
    info.pcszFile = g_file.c_str();
    info.pcszClass = nullptr;
    info.oaifInFlags = OAIF_ALLOW_REGISTRATION | OAIF_EXEC;
    Log(L"calling SHOpenWithDialog ...");
    const ULONGLONG t0 = GetTickCount64();
    const HRESULT hr = SHOpenWithDialog(nullptr, &info);
    Log(L"SHOpenWithDialog -> 0x%08lX after %llu ms",
        static_cast<unsigned long>(hr), GetTickCount64() - t0);
    return 0;
}

}  // namespace

extern "C" __declspec(dllexport) void CALLBACK ShowPickerW(HWND, HINSTANCE, LPWSTR cmdLine, int) {
    if (!cmdLine) {
        Log(L"no file argument");
        return;
    }
    g_file = cmdLine;
    // 去掉可能的引号
    if (g_file.size() >= 2 && g_file.front() == L'"' && g_file.back() == L'"') {
        g_file = g_file.substr(1, g_file.size() - 2);
    }
    // rundll32 的入口必须在有消息循环的线程上干活，否则 shell 可能等不到响应
    HANDLE h = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    if (h) {
        WaitForSingleObject(h, 60000);
        CloseHandle(h);
    }
    Log(L"done");
}
