#include "theme.h"

namespace {

struct RegDword {
    bool ok = false;
    DWORD value = 0;
};

RegDword ReadDword(const wchar_t* subKey, const wchar_t* name) {
    RegDword result;

    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_READ, &key) != ERROR_SUCCESS) return result;

    DWORD type = 0;
    DWORD size = sizeof(DWORD);
    DWORD data = 0;
    if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(&data), &size) ==
            ERROR_SUCCESS &&
        type == REG_DWORD && size == sizeof(DWORD)) {
        result.ok = true;
        result.value = data;
    }

    RegCloseKey(key);
    return result;
}

D2D1_COLOR_F Rgb(unsigned r, unsigned g, unsigned b) {
    D2D1_COLOR_F c;
    c.r = static_cast<float>(r) / 255.0f;
    c.g = static_cast<float>(g) / 255.0f;
    c.b = static_cast<float>(b) / 255.0f;
    c.a = 1.0f;
    return c;
}

const wchar_t* kDwmKey = L"Software\\Microsoft\\Windows\\DWM";
const wchar_t* kPersonalizeKey =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

}  // namespace

void ChromeTheme::Invalidate() { loaded_ = false; }

D2D1_COLOR_F ChromeTheme::CaptionColor(bool focused) {
    if (!loaded_) Load();
    return focused ? active_ : inactive_;
}

void ChromeTheme::Load() {
    loaded_ = true;

    const RegDword accent = ReadDword(kDwmKey, L"AccentColor");
    const RegDword prevalence = ReadDword(kDwmKey, L"ColorPrevalence");
    const RegDword light = ReadDword(kPersonalizeKey, L"AppsUseLightTheme");

    // 缺省值与 Windows 默认一致：标题栏用强调色、浅色主题
    const bool accentOnTitleBar = !prevalence.ok || prevalence.value != 0;
    const bool lightTheme = !light.ok || light.value != 0;

    const D2D1_COLOR_F base = lightTheme ? Rgb(255, 255, 255) : Rgb(0x20, 0x20, 0x20);
    inactive_ = base;

    if (accentOnTitleBar && accent.ok) {
        // AccentColor 是 ABGR 序：0xAABBGGRR
        active_ = Rgb(accent.value & 0xFF, (accent.value >> 8) & 0xFF, (accent.value >> 16) & 0xFF);
    } else {
        active_ = base;
    }
}
