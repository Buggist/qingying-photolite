// assocset.cpp —— 试试 Windows 自己的「设为默认」COM 接口还能不能用（Win7 时代的老 API）
//
// IApplicationAssociationRegistration::SetAppAsDefaultAll 一次就能把某个应用注册过的所有格式
// 都设成默认 —— 这正是"批量设默认"最想要的接口。Windows 8 以后微软说它被废弃了，
// 但"被废弃"和"完全无效"是两件事，得实测（返回值 + 之后的真实解析结果）。
//
// 编译：
//   g++ -std=c++17 -O2 -municode tests\assocset.cpp -o tests\out\assocset.exe ^
//       -mconsole -static -lole32 -luuid -lshlwapi
// 用法：
//   assocset.exe --all <RegisteredApplications 里的名字>
//   assocset.exe --ext <名字> .jpg
//   assocset.exe --query .jpg        （顺手打印设置前后的真实解析，用的是 AssocQueryString）

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <cstdio>
#include <string>
#include <vector>

namespace {

std::string Narrow(const std::wstring& w) {
    if (w.empty()) return "";
    int need = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)need, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], need, nullptr, nullptr);
    return s;
}

void PrintResolved(const wchar_t* ext) {
    DWORD len = 0;
    HRESULT hr = AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_PROGID, ext, nullptr, nullptr, &len);
    std::wstring progid;
    if (len) {
        progid.resize(len + 1);
        hr = AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_PROGID, ext, nullptr, &progid[0], &len);
        progid.resize(wcslen(progid.c_str()));
    }
    len = 0;
    std::wstring exe;
    if (AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_EXECUTABLE, ext, nullptr, nullptr, &len) == S_FALSE ||
        len) {
        exe.resize(len + 1);
        if (SUCCEEDED(AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_EXECUTABLE, ext, nullptr, &exe[0], &len))) {
            exe.resize(wcslen(exe.c_str()));
        }
    }
    printf("    %-7s -> progid=%s  exe=%s\n", Narrow(ext).c_str(), Narrow(progid).c_str(),
           Narrow(exe).c_str());
}

const GUID kClsidAssocReg = {0x591209c7, 0x767b, 0x42b2, {0x9f, 0xba, 0x44, 0xee, 0x2c, 0x04, 0xc6, 0x76}};
const GUID kIidAssocReg = {0xa2cd8948, 0x6f4a, 0x4a90, {0x9f, 0xdd, 0x2b, 0x2c, 0x5b, 0x96, 0x35, 0x88}};

}  // namespace

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 3) {
        printf("用法: assocset.exe --all <名字> | --ext <名字> <扩展名> | --query <扩展名>...\n");
        return 2;
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 2;

    if (_wcsicmp(argv[1], L"--query") == 0) {
        for (int i = 2; i < argc; ++i) PrintResolved(argv[i]);
        CoUninitialize();
        return 0;
    }

    IApplicationAssociationRegistration* reg = nullptr;
    HRESULT hr = CoCreateInstance(kClsidAssocReg, nullptr, CLSCTX_INPROC_SERVER, kIidAssocReg,
                                  reinterpret_cast<void**>(&reg));
    if (FAILED(hr) || !reg) {
        printf("创建 IApplicationAssociationRegistration 失败 hr=0x%08lX\n", (unsigned long)hr);
        CoUninitialize();
        return 3;
    }

    if (_wcsicmp(argv[1], L"--all") == 0) {
        hr = reg->SetAppAsDefaultAll(argv[2]);
        printf("SetAppAsDefaultAll(%s) -> hr=0x%08lX\n", Narrow(argv[2]).c_str(), (unsigned long)hr);
    } else if (_wcsicmp(argv[1], L"--ext") == 0 && argc >= 4) {
        PrintResolved(argv[3]);
        hr = reg->SetAppAsDefault(argv[2], argv[3], AT_FILEEXTENSION);
        printf("SetAppAsDefault(%s, %s) -> hr=0x%08lX\n", Narrow(argv[2]).c_str(),
               Narrow(argv[3]).c_str(), (unsigned long)hr);
        PrintResolved(argv[3]);
    } else {
        printf("参数不认识\n");
    }

    reg->Release();
    CoUninitialize();
    return 0;
}
