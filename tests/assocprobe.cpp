// assocprobe.cpp —— 读"双击这个文件会怎样"的权威答案（只读，不改任何东西）
//
// 两个用途：
//   1. --query <扩展名>... ：对每个扩展名调 AssocQueryStringW（ShellExecute 解析关联时用的就是它），
//      打印 ProgId / 可执行文件 / 友好名 / 完整命令行，以及 HKCU 里 UserChoice 指向谁。
//      "双击到底开哪个程序"以这个结果为准，别靠 regedit 里看到的猜。
//   2. --codecs ：列出本机 WIC 注册的全部解码器及其扩展名。
//      要看某个格式是不是真能解，这是权威来源（HEIC / AVIF / WebP 取决于装没装对应扩展）。
//
// 编译（在 photo-lite 目录下）：
//   g++ -std=c++17 -O2 -municode tests\assocprobe.cpp -o tests\out\assocprobe.exe ^
//       -mconsole -static -lshlwapi -lwindowscodecs -lole32 -luuid

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wincodec.h>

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

// 只要 USER 和 MACHINE 两个范围；FLAG 里没有"只读"以外的特别要求
std::wstring AssocString(const wchar_t* ext, ASSOCSTR what, HRESULT& hr) {
    DWORD len = 0;
    hr = AssocQueryStringW(ASSOCF_NONE, what, ext, nullptr, nullptr, &len);
    if (hr != S_FALSE && FAILED(hr)) return std::wstring();
    if (len == 0) return std::wstring();
    std::vector<wchar_t> buf(len + 1, 0);
    hr = AssocQueryStringW(ASSOCF_NONE, what, ext, nullptr, buf.data(), &len);
    if (FAILED(hr)) return std::wstring();
    return std::wstring(buf.data());
}

std::wstring UserChoiceProgId(const wchar_t* ext) {
    std::wstring path = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\";
    path += ext;
    path += L"\\UserChoice";
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return std::wstring();
    }
    wchar_t buf[512] = {};
    DWORD bytes = sizeof(buf) - sizeof(wchar_t);
    DWORD type = 0;
    const LONG rc = RegQueryValueExW(key, L"ProgId", nullptr, &type, reinterpret_cast<LPBYTE>(buf), &bytes);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS) return std::wstring();
    return std::wstring(buf);
}

void QueryOne(const wchar_t* ext) {
    HRESULT hr = S_OK;
    const std::wstring progid = AssocString(ext, ASSOCSTR_PROGID, hr);
    const std::wstring exe = AssocString(ext, ASSOCSTR_EXECUTABLE, hr);
    const std::wstring app = AssocString(ext, ASSOCSTR_FRIENDLYAPPNAME, hr);
    const std::wstring cmd = AssocString(ext, ASSOCSTR_COMMAND, hr);
    const std::wstring choice = UserChoiceProgId(ext);

    printf("%-7s | progid=%-34s | app=%-24s | userchoice=%s\n", Narrow(ext).c_str(),
           Narrow(progid).c_str(), Narrow(app).c_str(),
           choice.empty() ? "(无)" : Narrow(choice).c_str());
    printf("        exe=%s\n", Narrow(exe).c_str());
    printf("        cmd=%s\n", Narrow(cmd).c_str());
}

void ListCodecs() {
    IWICImagingFactory* factory = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IWICImagingFactory, reinterpret_cast<void**>(&factory))) ||
        !factory) {
        printf("WIC 工厂创建失败\n");
        return;
    }
    IEnumUnknown* all = nullptr;
    // 头文件里没有 WICComponentEnumerateAll；"全部" = 默认 + 未签名（含第三方编解码扩展）
    if (FAILED(factory->CreateComponentEnumerator(
                   WICDecoder, WICComponentEnumerateDefault | WICComponentEnumerateUnsigned, &all)) ||
        !all) {
        factory->Release();
        return;
    }
    IUnknown* item = nullptr;
    ULONG fetched = 0;
    while (all->Next(1, &item, &fetched) == S_OK && fetched == 1) {
        IWICBitmapCodecInfo* info = nullptr;
        if (SUCCEEDED(item->QueryInterface(IID_IWICBitmapCodecInfo, reinterpret_cast<void**>(&info))) &&
            info) {
            UINT need = 0;
            std::wstring name, exts, mime;
            info->GetFriendlyName(0, nullptr, &need);
            if (need) { name.resize(need); info->GetFriendlyName(need, &name[0], &need); }
            need = 0;
            info->GetFileExtensions(0, nullptr, &need);
            if (need) { exts.resize(need); info->GetFileExtensions(need, &exts[0], &need); }
            need = 0;
            info->GetMimeTypes(0, nullptr, &need);
            if (need) { mime.resize(need); info->GetMimeTypes(need, &mime[0], &need); }
            while (!name.empty() && name.back() == L'\0') name.pop_back();
            while (!exts.empty() && exts.back() == L'\0') exts.pop_back();
            while (!mime.empty() && mime.back() == L'\0') mime.pop_back();
            printf("%-28s | %s\n", Narrow(name).c_str(), Narrow(exts).c_str());
            info->Release();
        }
        item->Release();
    }
    all->Release();
    factory->Release();
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2) {
        printf("用法:\n  assocprobe.exe --query .jpg .png ...\n  assocprobe.exe --codecs\n");
        return 2;
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 2;

    if (_wcsicmp(argv[1], L"--codecs") == 0) {
        ListCodecs();
    } else if (_wcsicmp(argv[1], L"--query") == 0) {
        for (int i = 2; i < argc; ++i) QueryOne(argv[i]);
    } else {
        printf("未知参数\n");
    }

    CoUninitialize();
    return 0;
}
