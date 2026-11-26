// assocuserchoice.cpp —— 动 Windows 10 的「用户选择」（UserChoice）那一把锁
//
// 背景（查清楚的，不是猜的）：
//   HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\<ext>\UserChoice
//   带一个保护 DACL：普通用户对它的 SetValue / Delete / ChangePermissions 全是拒绝，
//   只有 SYSTEM 有完全控制；里面还有一枚 Hash。Windows 8 以后就是靠这层保护，
//   让程序没法偷偷改你的默认打开方式 —— 所以「批量改默认程序」在系统里没有官方接口。
//   实测：`reg delete` 直接返回"拒绝访问"，普通管理员令牌开不了那扇门。
//
// 这个工具走的是 Windows 自己的那条路：在 SYSTEM 上下文里执行（计划任务一次性拉起），
// DACL 本来就允许 SYSTEM 删，所以不需要改任何安全描述符。
//
//   --dump  <ext>...                         只读：打印 UserChoice 的 ProgId / Hash
//   --strip <ext>...                         删掉 UserChoice（先直接删，不行才接管所有权）
//   --for <SID>                              指定"另一个用户"的 HKEY_USERS\<SID>（SYSTEM 上下文里必须给）
//   --restore <ext> <ProgId> <Hash>          按原值写回（Hash 原样保留，仍然有效）
//
// 删掉 UserChoice 之后，Windows 会回落到 HKCR：HKCU\Software\Classes\.ext 里的默认值说了算。

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <aclapi.h>

#include <cstdio>
#include <string>
#include <vector>

namespace {

const wchar_t* kUserChoiceRel = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\%ls\\UserChoice";

std::string Narrow(const std::wstring& w) {
    if (w.empty()) return "";
    int need = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)need, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], need, nullptr, nullptr);
    return s;
}

// 宽字符 printf 里 %s 是"窄字符串"、%ls 才是宽字符串；这里统一先转 UTF-8 再用 %s
std::wstring PathOf(const std::wstring& ext) {
    wchar_t buf[512];
    swprintf(buf, 512, kUserChoiceRel, ext.c_str());
    return buf;
}

// 操作哪一份 hive：默认当前用户；SYSTEM 上下文里要显式给用户的 SID
struct Root {
    HKEY h = HKEY_CURRENT_USER;
    bool owned = false;
    ~Root() { if (owned && h) RegCloseKey(h); }
};

bool OpenRoot(const std::wstring& sid, Root& root) {
    if (sid.empty()) return true;
    const LONG rc = RegOpenKeyExW(HKEY_USERS, sid.c_str(), 0, KEY_ALL_ACCESS, &root.h);
    if (rc != ERROR_SUCCESS) {
        printf("打开 HKEY_USERS\\%s 失败 err=%ld\n", Narrow(sid).c_str(), rc);
        return false;
    }
    root.owned = true;
    return true;
}

bool EnablePrivilege(const wchar_t* name) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        printf("    打开令牌失败 err=%lu\n", GetLastError());
        return false;
    }
    LUID luid{};
    if (!LookupPrivilegeValueW(nullptr, name, &luid)) {
        printf("    找不到特权 %s err=%lu\n", Narrow(name).c_str(), GetLastError());
        CloseHandle(token);
        return false;
    }
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    SetLastError(0);
    const BOOL ok = AdjustTokenPrivileges(token, FALSE, &tp, sizeof(tp), nullptr, nullptr);
    const DWORD err = GetLastError();
    CloseHandle(token);
    if (!ok || err != ERROR_SUCCESS) {
        printf("    启用特权 %s 失败 err=%lu\n", Narrow(name).c_str(), err);
        return false;
    }
    return true;
}

bool CurrentUserSid(std::vector<BYTE>& buf) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    DWORD len = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &len);
    buf.resize(len);
    const BOOL ok = GetTokenInformation(token, TokenUser, buf.data(), len, &len);
    CloseHandle(token);
    return ok != FALSE;
}

// 把 UserChoice 的所有者改成当前用户（需要 SeTakeOwnershipPrivilege 已启用）。
// 走这条路说明"直接删"被 DACL 拒绝了 —— 只有普通管理员令牌会遇到，SYSTEM 不需要。
bool TakeOwnership(HKEY root, const std::wstring& sub, PSID userSid) {
    HKEY key = nullptr;
    LONG rc = RegOpenKeyExW(root, sub.c_str(), 0, WRITE_OWNER, &key);
    if (rc != ERROR_SUCCESS) {
        printf("    以 WRITE_OWNER 打开失败 err=%ld\n", rc);
        return false;
    }
    SECURITY_DESCRIPTOR sd{};
    if (!InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorOwner(&sd, userSid, FALSE)) {
        printf("    构造安全描述符失败 err=%lu\n", GetLastError());
        RegCloseKey(key);
        return false;
    }
    rc = RegSetKeySecurity(key, OWNER_SECURITY_INFORMATION, &sd);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS) printf("    设置所有者失败 err=%ld\n", rc);
    return rc == ERROR_SUCCESS;
}

bool GrantFullControl(HKEY root, const std::wstring& sub, PSID userSid) {
    HKEY key = nullptr;
    LONG rc = RegOpenKeyExW(root, sub.c_str(), 0, READ_CONTROL | WRITE_DAC, &key);
    if (rc != ERROR_SUCCESS) {
        printf("    以 READ_CONTROL|WRITE_DAC 打开失败 err=%ld\n", rc);
        return false;
    }
    DWORD need = 0;
    RegGetKeySecurity(key, DACL_SECURITY_INFORMATION, nullptr, &need);
    std::vector<BYTE> buf(need ? need : 64);
    PSECURITY_DESCRIPTOR sd = reinterpret_cast<PSECURITY_DESCRIPTOR>(buf.data());
    rc = RegGetKeySecurity(key, DACL_SECURITY_INFORMATION, sd, &need);
    if (rc != ERROR_SUCCESS) {
        printf("    读 DACL 失败 err=%ld\n", rc);
        RegCloseKey(key);
        return false;
    }
    BOOL daclPresent = FALSE;
    BOOL daclDefaulted = FALSE;
    PACL oldAcl = nullptr;
    GetSecurityDescriptorDacl(sd, &daclPresent, &oldAcl, &daclDefaulted);

    EXPLICIT_ACCESSW ea{};
    ea.grfAccessPermissions = KEY_ALL_ACCESS;
    ea.grfAccessMode = GRANT_ACCESS;
    ea.grfInheritance = NO_INHERITANCE;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.TrusteeType = TRUSTEE_IS_USER;
    ea.Trustee.ptstrName = reinterpret_cast<LPWSTR>(userSid);

    PACL newAcl = nullptr;
    rc = SetEntriesInAclW(1, &ea, oldAcl, &newAcl);
    if (rc != ERROR_SUCCESS) {
        printf("    合并 ACE 失败 err=%ld\n", rc);
        RegCloseKey(key);
        return false;
    }
    SECURITY_DESCRIPTOR sd2{};
    InitializeSecurityDescriptor(&sd2, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorDacl(&sd2, TRUE, newAcl, FALSE);
    rc = RegSetKeySecurity(key, DACL_SECURITY_INFORMATION, &sd2);
    LocalFree(newAcl);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS) printf("    写回 DACL 失败 err=%ld\n", rc);
    return rc == ERROR_SUCCESS;
}

bool ReadString(HKEY root, const std::wstring& sub, const wchar_t* value, std::wstring& out) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, sub.c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return false;
    wchar_t buf[512] = {};
    DWORD bytes = sizeof(buf) - sizeof(wchar_t);
    DWORD type = 0;
    const LONG rc = RegQueryValueExW(key, value, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &bytes);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS || type != REG_SZ) return false;
    out = buf;
    return true;
}

int Dump(HKEY root, const std::vector<std::wstring>& exts) {
    for (const std::wstring& ext : exts) {
        const std::wstring sub = PathOf(ext);
        std::wstring progid, hash;
        const bool hasProgId = ReadString(root, sub, L"ProgId", progid);
        const bool hasHash = ReadString(root, sub, L"Hash", hash);
        printf("%-7s | progid=%-34s | hash=%s\n", Narrow(ext).c_str(),
               Narrow(hasProgId ? progid : std::wstring(L"(无)")).c_str(),
               Narrow(hasHash ? hash : std::wstring(L"(无)")).c_str());
    }
    return 0;
}

int Strip(HKEY root, const std::vector<std::wstring>& exts) {
    std::vector<BYTE> sidBuf;
    const bool haveSid = CurrentUserSid(sidBuf);
    PSID selfSid = haveSid ? reinterpret_cast<TOKEN_USER*>(sidBuf.data())->User.Sid : nullptr;

    int failed = 0;
    for (const std::wstring& ext : exts) {
        const std::wstring sub = PathOf(ext);
        HKEY probe = nullptr;
        if (RegOpenKeyExW(root, sub.c_str(), 0, KEY_QUERY_VALUE, &probe) != ERROR_SUCCESS) {
            printf("%-7s | 没有 UserChoice（不用动）\n", Narrow(ext).c_str());
            continue;
        }
        RegCloseKey(probe);

        printf("%-7s | 删除", Narrow(ext).c_str());
        LONG rc = RegDeleteKeyExW(root, sub.c_str(), 0, 0);
        if (rc == ERROR_SUCCESS) {
            printf("  -> 已删除\n");
            continue;
        }

        // DACL 不让删（普通管理员令牌就是这样）。要接管所有权得先有 SeTakeOwnershipPrivilege。
        printf("  -> 直接删被拒 err=%ld，尝试接管所有权…", rc);
        if (!EnablePrivilege(SE_TAKE_OWNERSHIP_NAME)) {
            printf("失败（令牌里没有这个特权）\n");
            ++failed;
            continue;
        }
        if (!haveSid || !TakeOwnership(root, sub, selfSid) || !GrantFullControl(root, sub, selfSid)) {
            printf("失败\n");
            ++failed;
            continue;
        }
        rc = RegDeleteKeyExW(root, sub.c_str(), 0, 0);
        if (rc != ERROR_SUCCESS) {
            printf("拿到所有权后仍删不掉 err=%ld\n", rc);
            ++failed;
            continue;
        }
        printf("  -> 已删除（接管所有权后）\n");
    }
    printf("失败 %d 个\n", failed);
    return failed == 0 ? 0 : 5;
}

int Restore(HKEY root, const std::wstring& ext, const std::wstring& progid, const std::wstring& hash) {
    const std::wstring sub = PathOf(ext);
    // 先把现有的删掉：UserChoice 一旦消失，Windows 会马上自己指派一个"推荐应用"并写回，
    // 所以删除和写回必须在同一个进程里一气呵成（用 SYSTEM 跑这个工具就是为此）。
    LONG rc = RegDeleteKeyExW(root, sub.c_str(), 0, 0);
    if (rc != ERROR_SUCCESS && rc != ERROR_FILE_NOT_FOUND) {
        printf("%-7s | 删除现有 UserChoice 失败 err=%ld\n", Narrow(ext).c_str(), rc);
        return 5;
    }
    HKEY key = nullptr;
    rc = RegCreateKeyExW(root, sub.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (rc != ERROR_SUCCESS) {
        printf("%-7s | 创建失败 err=%ld\n", Narrow(ext).c_str(), rc);
        return 5;
    }
    RegSetValueExW(key, L"ProgId", 0, REG_SZ, reinterpret_cast<const BYTE*>(progid.c_str()),
                   static_cast<DWORD>((progid.size() + 1) * sizeof(wchar_t)));
    RegSetValueExW(key, L"Hash", 0, REG_SZ, reinterpret_cast<const BYTE*>(hash.c_str()),
                   static_cast<DWORD>((hash.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    printf("%-7s | 已写回 progid=%s hash=%s\n", Narrow(ext).c_str(), Narrow(progid).c_str(),
           Narrow(hash).c_str());
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 3) {
        printf("用法:\n  assocuserchoice.exe --dump <ext>...\n"
               "  assocuserchoice.exe --strip <ext>...\n"
               "  assocuserchoice.exe --restore <ext> <ProgId> <Hash>\n"
               "  可加 --for <SID> 指定别的用户（SYSTEM 上下文里必须给）\n");
        return 2;
    }

    std::wstring sid;
    std::vector<std::wstring> args;
    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], L"--for") == 0 && i + 1 < argc) {
            sid = argv[++i];
        } else {
            args.push_back(argv[i]);
        }
    }
    if (args.empty()) return 2;

    Root root;
    if (!OpenRoot(sid, root)) return 3;

    const std::wstring mode = args[0];
    std::vector<std::wstring> exts(args.begin() + 1, args.end());

    if (mode == L"--dump") return Dump(root.h, exts);
    if (mode == L"--strip") return Strip(root.h, exts);
    if (mode == L"--restore") {
        if (exts.size() < 3) {
            printf("--restore 需要 <ext> <ProgId> <Hash>\n");
            return 2;
        }
        return Restore(root.h, exts[0], exts[1], exts[2]);
    }
    printf("未知参数 %s\n", Narrow(mode).c_str());
    return 2;
}
