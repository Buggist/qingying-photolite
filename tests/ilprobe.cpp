// ilprobe.cpp —— 打印进程令牌的完整性级别（Integrity Level）
// 用法: ilprobe.exe [pid ...]      不带参数则打印当前进程
// 输出: pid <n> <S-1-16-xxxx> <名称>   （Low = 0x1000, Medium = 0x3000, High = 0x4000）
// 用途: 排查"同一个 exe 在谁的上下文里跑、能不能调系统对话框"这类环境差异。

#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sddl.h>
#include <cstdio>
#include <string>

namespace {

void WideToUtf8Line(const std::wstring& w) {
    std::wstring line = w + L"\n";
    int need = WideCharToMultiByte(CP_UTF8, 0, line.c_str(), (int)line.size(), nullptr, 0, nullptr, nullptr);
    if (need <= 0) return;
    std::string out((size_t)need, '\0');
    WideCharToMultiByte(CP_UTF8, 0, line.c_str(), (int)line.size(), &out[0], need, nullptr, nullptr);
    fwrite(out.data(), 1, out.size(), stdout);
}

const wchar_t* LevelName(DWORD rid) {
    switch (rid) {
        case 0x0000: return L"Untrusted";
        case 0x1000: return L"Low";
        case 0x2000: return L"Medium";
        case 0x2100: return L"MediumPlus";
        case 0x3000: return L"High";
        case 0x4000: return L"System";
        case 0x5000: return L"Protected";
        default: return L"?";
    }
}

bool QueryIntegrity(DWORD pid, DWORD& rid, std::wstring& sidText) {
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return false;
    HANDLE token = nullptr;
    if (!OpenProcessToken(proc, TOKEN_QUERY, &token)) {
        CloseHandle(proc);
        return false;
    }
    DWORD size = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
    std::string buf(size, '\0');
    bool ok = GetTokenInformation(token, TokenIntegrityLevel, &buf[0], size, &size) != 0;
    if (ok) {
        auto* label = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(&buf[0]);
        rid = *GetSidSubAuthority(label->Label.Sid, (DWORD)(*GetSidSubAuthorityCount(label->Label.Sid) - 1));
        LPWSTR str = nullptr;
        if (ConvertSidToStringSidW(label->Label.Sid, &str)) {
            sidText = str;
            LocalFree(str);
        }
    }
    CloseHandle(token);
    CloseHandle(proc);
    return ok;
}

std::wstring ImageName(DWORD pid) {
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return L"?";
    wchar_t buf[MAX_PATH] = {};
    DWORD n = MAX_PATH;
    if (!QueryFullProcessImageNameW(proc, 0, buf, &n)) buf[0] = 0;
    CloseHandle(proc);
    std::wstring s = buf;
    size_t slash = s.find_last_of(L"\\/");
    return slash == std::wstring::npos ? s : s.substr(slash + 1);
}

void Probe(DWORD pid) {
    DWORD rid = 0;
    std::wstring sid;
    wchar_t line[512];
    if (QueryIntegrity(pid, rid, sid)) {
        swprintf(line, 512, L"pid %6lu  il=0x%04lX %-12ls %-22ls %ls", pid, rid, LevelName(rid),
                 sid.c_str(), ImageName(pid).c_str());
    } else {
        swprintf(line, 512, L"pid %6lu  <打不开进程令牌> %ls", pid, ImageName(pid).c_str());
    }
    WideToUtf8Line(line);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        Probe(GetCurrentProcessId());
        return 0;
    }
    for (int i = 1; i < argc; ++i) Probe((DWORD)_wtoi(argv[i]));
    return 0;
}
