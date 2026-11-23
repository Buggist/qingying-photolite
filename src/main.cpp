// 轻影 PhotoLite —— 主程序：窗口、输入、文件操作
#include "common.h"
#include "image.h"
#include "render.h"
#include "selftest.h"

#include <commdlg.h>
#include <d2d1.h>
#include <dwrite.h>
#include <shobjidl.h>
#include <wincodec.h>

#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <cstdio>

namespace {

const wchar_t* kClassName = L"PhotoLiteMain";
const UINT_PTR kTimerTick = 1;
const UINT kTickMs = 70;

const ULONGLONG kOverlayIdleMs = 2200;   // 鼠标静止多久后工具条开始淡出
const ULONGLONG kMipIdleMs = 180;        // 缩放停手多久后生成高质量降采样图
const int kSlideMs = 4000;
const ULONGLONG kTooltipDelayMs = 550;   // 悬停多久出提示

const float kMinScale = 0.02f;
const float kMaxScale = 32.0f;

const int kIconId = 101;

// 菜单命令 ID
enum : UINT {
    kCmdOpen = 40001,
    kCmdCopyImage,
    kCmdExit,
    kCmdOpenPaint,
    kCmdOpenWith,
    kCmdHelp,
};

struct App {
    HINSTANCE inst = nullptr;
    HWND hwnd = nullptr;
    UINT dpi = 96;

    ComPtr<IWICImagingFactory> wic;
    Renderer renderer;

    ImageDoc doc;
    ComPtr<IWICFormatConverter> full;
    ComPtr<IWICFormatConverter> mip;
    int mipK = 0;
    int wantMipK = 0;

    View view;
    int rotation = 0;

    std::vector<std::wstring> files;
    int index = -1;

    bool fullscreen = false;
    RECT savedRect{};
    LONG_PTR savedStyle = 0;

    bool slideshow = false;
    ULONGLONG slideStart = 0;

    bool dragging = false;
    int dragStartX = 0;
    int dragStartY = 0;
    float dragStartTx = 0.0f;
    float dragStartTy = 0.0f;

    // 界面状态
    UiLayout layout;
    UiModel ui;
    ULONGLONG lastInput = 0;
    ULONGLONG lastMouseMove = 0;
    ULONGLONG hoverSince = 0;
    ULONGLONG lastViewChange = 0;
    bool trackingLeave = false;
    bool menuOpen = false;
    bool titleDirty = false;
    D2D1_COLOR_F rowColor{};   // 底栏颜色跟随标题栏（含聚焦/失焦切换）
    ULONGLONG rowColorRefineAt = 0;  // 预测之后延迟一次采样做修正
};

App g;

// 测试用：跳过“无法回收站，是否永久删除”的确认框
bool gAutoConfirmDelete = false;
// 测试用：不做回收站尝试，直接永久删除
bool gSkipRecycle = false;
// 测试模式才写诊断日志
bool gVerbose = false;

// ---------- 基础帮助 ----------

ULONGLONG NowMs() { return GetTickCount64(); }

// 拖放诊断日志（只在拖放时写，平时零开销）
void LogDropEvent(const std::wstring& text) {
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring path = exePath;
    const size_t slash = path.find_last_of(L'\\');
    if (slash != std::wstring::npos) path.resize(slash + 1);
    path += L"photolite-drop.log";

    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;

    std::string utf8;
    const int len = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                        nullptr, 0, nullptr, nullptr);
    if (len > 0) {
        utf8.resize(static_cast<size_t>(len));
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), &utf8[0], len,
                            nullptr, nullptr);
    }
    utf8 += "\r\n";

    DWORD written = 0;
    WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    CloseHandle(h);
}

bool HasImage() { return static_cast<bool>(g.full); }

float EffectiveW() {
    return (g.rotation % 180) ? static_cast<float>(g.doc.height) : static_cast<float>(g.doc.width);
}
float EffectiveH() {
    return (g.rotation % 180) ? static_cast<float>(g.doc.width) : static_cast<float>(g.doc.height);
}

void Repaint() {
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}

RECT ClientRect() {
    RECT rc{};
    GetClientRect(g.hwnd, &rc);
    return rc;
}

// 图片可绘制区域（窗口态要扣掉顶部菜单条）
RECT CanvasRect() { return g.layout.canvas; }

float ClientW() { const RECT rc = ClientRect(); return static_cast<float>(rc.right - rc.left); }
float ClientH() { const RECT rc = ClientRect(); return static_cast<float>(rc.bottom - rc.top); }

float CanvasW() { const RECT c = CanvasRect(); return static_cast<float>(c.right - c.left); }
float CanvasH() { const RECT c = CanvasRect(); return static_cast<float>(c.bottom - c.top); }
float CanvasLeft() { return static_cast<float>(CanvasRect().left); }
float CanvasTop() { return static_cast<float>(CanvasRect().top); }

// 取窗口标题栏的真实颜色：标题栏在有焦点/无焦点、不同主题下的配色都不同，
// 直接采屏幕像素比读系统设置更保真（取 9 个点的众数，避开图标和按钮）。
D2D1_COLOR_F SampleCaptionColor() {
    RECT rc{};
    if (!g.hwnd || !GetWindowRect(g.hwnd, &rc)) return AppBackgroundColor();
    const int width = rc.right - rc.left;
    if (width <= 0) return AppBackgroundColor();

    // 自己的标题栏必须没被别的窗口挡住，否则采到的是别人的颜色
    POINT probe{};
    probe.x = rc.left + width / 2;
    probe.y = rc.top + 8;
    const HWND atPoint = WindowFromPoint(probe);
    if (!atPoint || GetAncestor(atPoint, GA_ROOT) != g.hwnd) {
        D2D1_COLOR_F white;
        white.r = 1.0f; white.g = 1.0f; white.b = 1.0f; white.a = 1.0f;  // 系统非活动标题栏默认色
        return white;
    }

    HDC screen = GetDC(nullptr);
    if (!screen) return AppBackgroundColor();

    const int y = rc.top + 8;
    COLORREF best = CLR_INVALID;
    int bestCount = 0;
    for (int i = 1; i <= 9; ++i) {
        const int x = rc.left + width * i / 10;
        const COLORREF c = GetPixel(screen, x, y);
        if (c == CLR_INVALID) continue;
        int n = 0;
        for (int j = 1; j <= 9; ++j) {
            if (GetPixel(screen, rc.left + width * j / 10, y) == c) ++n;
        }
        if (n > bestCount) {
            bestCount = n;
            best = c;
        }
    }
    ReleaseDC(nullptr, screen);

    if (best == CLR_INVALID || bestCount < 3) return AppBackgroundColor();

    D2D1_COLOR_F color;
    color.r = GetRValue(best) / 255.0f;
    color.g = GetGValue(best) / 255.0f;
    color.b = GetBValue(best) / 255.0f;
    color.a = 1.0f;
    return color;
}

// 直接算出标题栏配色（瞬时，不等 DWM 的过渡动画）：
// ColorPrevalence=1 时，聚焦＝强调色（AccentColor 是 ABGR），失焦＝浅色主题白/深色主题深灰。
D2D1_COLOR_F PredictCaptionColor(bool focused) {
    DWORD colorPrevalence = 1;
    DWORD accentRaw = 0;
    bool haveAccent = false;

    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", 0, KEY_READ, &key) ==
        ERROR_SUCCESS) {
        DWORD type = 0;
        DWORD size = sizeof(DWORD);
        if (RegQueryValueExW(key, L"ColorPrevalence", nullptr, &type,
                             reinterpret_cast<LPBYTE>(&colorPrevalence), &size) != ERROR_SUCCESS) {
            colorPrevalence = 1;
        }
        size = sizeof(DWORD);
        type = 0;
        if (RegQueryValueExW(key, L"AccentColor", nullptr, &type, reinterpret_cast<LPBYTE>(&accentRaw),
                             &size) == ERROR_SUCCESS && type == REG_DWORD) {
            haveAccent = true;
        }
        RegCloseKey(key);
    }

    DWORD lightTheme = 1;
    key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0,
                      KEY_READ, &key) == ERROR_SUCCESS) {
        DWORD type = 0;
        DWORD size = sizeof(DWORD);
        if (RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, &type,
                             reinterpret_cast<LPBYTE>(&lightTheme), &size) != ERROR_SUCCESS) {
            lightTheme = 1;
        }
        RegCloseKey(key);
    }

    D2D1_COLOR_F c;
    c.a = 1.0f;
    if (focused && colorPrevalence == 1 && haveAccent) {
        c.r = (accentRaw & 0xFF) / 255.0f;
        c.g = ((accentRaw >> 8) & 0xFF) / 255.0f;
        c.b = ((accentRaw >> 16) & 0xFF) / 255.0f;
        return c;
    }
    const float v = (lightTheme != 0) ? 1.0f : (0x20 / 255.0f);
    c.r = v;
    c.g = v;
    c.b = v;
    return c;
}

void UpdateLayout() {
    const RECT rc = ClientRect();
    const float s = (g.dpi > 0) ? static_cast<float>(g.dpi) / 96.0f : 1.0f;
    const float wFile = g.renderer.MeasureText(L"文件(F)", UiFont::Menu);
    const float wOpen = g.renderer.MeasureText(L"打开(O)", UiFont::Menu);
    g.layout = ComputeLayout(rc.right - rc.left, rc.bottom - rc.top, s, g.fullscreen, g.slideshow, wFile, wOpen);
}

void RefreshUiModel() {
    g.ui.fullscreen = g.fullscreen;
    g.ui.slideshow = g.slideshow;
    g.ui.hasImage = HasImage();
    g.ui.canPrev = g.index > 0;
    g.ui.canNext = g.index >= 0 && g.index + 1 < static_cast<int>(g.files.size());
    g.ui.canDelete = HasImage();
    g.ui.fitMode = g.view.fitMode;
}

void UpdateTitle() {
    std::wstring title = PL_APP_NAME;
    if (HasImage() && !g.doc.path.empty()) {
        title = FileNameOf(g.doc.path);
        title += L"  (";
        title += std::to_wstring(static_cast<int>(std::lround(g.view.scale * 100.0f)));
        title += L"%)";
        title += L" - ";
        title += PL_APP_NAME;
    }
    SetWindowTextW(g.hwnd, title.c_str());
}

void ClampView() {
    if (!HasImage()) return;
    const float cw = CanvasW();
    const float ch = CanvasH();
    const float left = CanvasLeft();
    const float top = CanvasTop();
    const float iw = EffectiveW() * g.view.scale;
    const float ih = EffectiveH() * g.view.scale;

    if (iw <= cw) {
        g.view.tx = left + (cw - iw) * 0.5f;
    } else {
        if (g.view.tx > left) g.view.tx = left;
        if (g.view.tx < left + cw - iw) g.view.tx = left + cw - iw;
    }
    if (ih <= ch) {
        g.view.ty = top + (ch - ih) * 0.5f;
    } else {
        if (g.view.ty > top) g.view.ty = top;
        if (g.view.ty < top + ch - ih) g.view.ty = top + ch - ih;
    }
}

void UpdateWantMip() {
    int k = 0;
    const float s = g.view.scale;
    if (s > 0.0f && s < 1.0f) {
        k = static_cast<int>(std::lround(-std::log2(static_cast<double>(s))));
        if (k < 0) k = 0;
        if (k > 6) k = 6;
    }
    g.wantMipK = HasImage() ? k : 0;
}

void MarkViewChanged() {
    const ULONGLONG now = NowMs();
    g.lastViewChange = now;
    g.lastInput = now;
    g.titleDirty = true;
    UpdateWantMip();
    Repaint();
}

void LayoutFit() {
    if (!HasImage()) return;
    const float cw = CanvasW();
    const float ch = CanvasH();
    const float iw = EffectiveW();
    const float ih = EffectiveH();
    if (cw <= 0.0f || ch <= 0.0f || iw <= 0.0f || ih <= 0.0f) return;

    float s = std::min(cw / iw, ch / ih);
    if (s > 1.0f) s = 1.0f;   // 小图不放大，和原版一致
    g.view.scale = s;
    g.view.tx = CanvasLeft() + (cw - iw * s) * 0.5f;
    g.view.ty = CanvasTop() + (ch - ih * s) * 0.5f;
    g.view.fitMode = true;
    MarkViewChanged();
}

void ZoomAt(float mx, float my, float factor) {
    if (!HasImage()) return;
    const float oldS = g.view.scale;
    float ns = oldS * factor;
    if (ns < kMinScale) ns = kMinScale;
    if (ns > kMaxScale) ns = kMaxScale;
    if (std::fabs(ns - oldS) < 1e-6f) return;

    const float ix = (mx - g.view.tx) / oldS;
    const float iy = (my - g.view.ty) / oldS;

    g.view.scale = ns;
    g.view.tx = mx - ix * ns;
    g.view.ty = my - iy * ns;
    g.view.fitMode = false;
    ClampView();
    MarkViewChanged();
}

void ZoomCenter(float factor) {
    ZoomAt(CanvasLeft() + CanvasW() * 0.5f, CanvasTop() + CanvasH() * 0.5f, factor);
}

void SetZoomAbsolute(float scale) {
    if (!HasImage()) return;
    if (scale <= 0.0f) return;
    const float cx = CanvasLeft() + CanvasW() * 0.5f;
    const float cy = CanvasTop() + CanvasH() * 0.5f;
    const float oldS = g.view.scale;
    const float ix = (cx - g.view.tx) / oldS;
    const float iy = (cy - g.view.ty) / oldS;
    g.view.scale = std::min(kMaxScale, std::max(kMinScale, scale));
    g.view.tx = cx - ix * g.view.scale;
    g.view.ty = cy - iy * g.view.scale;
    g.view.fitMode = false;
    ClampView();
    MarkViewChanged();
}

void ApplyMipIfDue() {
    if (!HasImage()) return;
    if (g.wantMipK == g.mipK) return;

    if (g.wantMipK == 0) {
        g.mip.Reset();
        g.mipK = 0;
        g.renderer.SetSource(g.full.Get(), nullptr, 0, 0);
        Repaint();
        return;
    }

    const UINT w = static_cast<UINT>(std::max<long>(1, static_cast<long>(g.doc.width) >> g.wantMipK));
    const UINT h = static_cast<UINT>(std::max<long>(1, static_cast<long>(g.doc.height) >> g.wantMipK));

    ComPtr<IWICFormatConverter> scaled;
    if (ScaleImage(g.wic.Get(), g.full.Get(), w, h, scaled)) {
        g.mip = std::move(scaled);
        g.mipK = g.wantMipK;
        g.renderer.SetSource(g.full.Get(), g.mip.Get(), w, h);
        Repaint();
    }
}

void ClearImage() {
    g.index = -1;
    g.files.clear();
    g.doc = ImageDoc{};
    g.full.Reset();
    g.mip.Reset();
    g.mipK = 0;
    g.wantMipK = 0;
    g.renderer.SetSource(nullptr, nullptr, 0, 0);
    UpdateTitle();
    Repaint();
}

bool LoadCurrent(int idx, bool keepView, bool quiet) {
    if (idx < 0 || idx >= static_cast<int>(g.files.size())) return false;

    ImageDoc doc;
    ComPtr<IWICFormatConverter> pixels;
    std::wstring err;
    if (!LoadImage(g.wic.Get(), g.files[idx], doc, pixels, err)) {
        if (!quiet) {
            const std::wstring msg = L"无法打开这张图片：\n" + g.files[idx] + L"\n\n" + err;
            MessageBoxW(g.hwnd, msg.c_str(), PL_APP_NAME, MB_ICONWARNING | MB_OK);
        }
        return false;
    }

    g.index = idx;
    g.doc = doc;
    g.full = std::move(pixels);
    g.rotation = doc.initialRotation;
    g.mip.Reset();
    g.mipK = 0;
    g.wantMipK = 0;
    g.renderer.SetSource(g.full.Get(), nullptr, 0, 0);

    if (keepView) {
        ClampView();
        MarkViewChanged();
    } else {
        LayoutFit();
    }
    UpdateTitle();
    Repaint();
    return true;
}

bool StepImage(int delta, bool wrap) {
    const int n = static_cast<int>(g.files.size());
    if (n == 0 || g.index < 0) return false;
    for (int step = 1; step <= n; ++step) {
        int ni = g.index + delta * step;
        if (wrap) {
            ni %= n;
            if (ni < 0) ni += n;
        } else {
            if (ni < 0 || ni >= n) return false;
        }
        if (ni == g.index) return false;
        if (LoadCurrent(ni, false, step != 1)) return true;
    }
    return false;
}

void OpenPath(const std::wstring& rawPath) {
    if (rawPath.empty()) return;
    std::wstring path = rawPath;

    if (IsDirectoryPath(path)) {
        std::vector<std::wstring> list = ListImagesInFolder(path);
        if (list.empty()) {
            MessageBoxW(g.hwnd, L"这个文件夹里没有可以查看的图片。", PL_APP_NAME, MB_ICONINFORMATION | MB_OK);
            return;
        }
        g.files = std::move(list);
        g.index = -1;
        LoadCurrent(0, false, false);
        return;
    }

    g.files = ListImagesInFolder(DirNameOf(path));
    int idx = -1;
    for (int i = 0; i < static_cast<int>(g.files.size()); ++i) {
        if (StrCmpIW(g.files[i].c_str(), path.c_str()) == 0) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        g.files.insert(g.files.begin(), path);
        idx = 0;
    }
    g.index = -1;
    LoadCurrent(idx, false, false);
}

void ShowOpenDialog() {
    wchar_t buf[MAX_PATH * 4] = {};
    if (!g.doc.path.empty()) {
        wcsncpy(buf, g.doc.path.c_str(), MAX_PATH * 4 - 1);
    }
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g.hwnd;
    ofn.lpstrFilter = L"图片文件\0*.jpg;*.jpeg;*.png;*.bmp;*.gif;*.tif;*.tiff;*.ico;*.webp\0所有文件\0*.*\0\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH * 4;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_HIDEREADONLY;
    if (GetOpenFileNameW(&ofn)) OpenPath(buf);
}

// ---------- 全屏 ----------

void ToggleFullscreen() {
    if (!g.fullscreen) {
        g.savedStyle = GetWindowLongPtrW(g.hwnd, GWL_STYLE);
        GetWindowRect(g.hwnd, &g.savedRect);

        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTONEAREST), &mi);

        SetWindowLongPtrW(g.hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(g.hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_NOZORDER);
        g.fullscreen = true;
    } else {
        SetWindowLongPtrW(g.hwnd, GWL_STYLE, g.savedStyle);
        SetWindowPos(g.hwnd, nullptr, g.savedRect.left, g.savedRect.top,
                     g.savedRect.right - g.savedRect.left, g.savedRect.bottom - g.savedRect.top,
                     SWP_FRAMECHANGED | SWP_NOZORDER);
        g.fullscreen = false;
    }

    RECT rc;
    GetClientRect(g.hwnd, &rc);
    g.renderer.Resize(static_cast<UINT>(rc.right), static_cast<UINT>(rc.bottom));
    UpdateLayout();
    if (g.view.fitMode) {
        LayoutFit();
    } else {
        ClampView();
        MarkViewChanged();
    }
    Repaint();
}

// ---------- 删除 / 重命名 ----------

// 提到回收站。注意：提权（管理员）进程无法用 SHFileOperation 回收站，
// 会弹出“你需要权限才能更改此文件”。IFileOperation 在本进程内完成，提权下可用。
bool RecycleFile(const std::wstring& path) {
    static const GUID kClsidFileOperation = {
        0x3ad05575, 0x8857, 0x4850, {0x92, 0x77, 0x11, 0xb8, 0x5b, 0xdb, 0x8e, 0x09}};
    static const IID kIidFileOperation = {
        0x947aab5f, 0x0a5c, 0x4c13, {0xb4, 0xd6, 0x4b, 0xf7, 0x83, 0x6f, 0xc9, 0xf8}};
    static const IID kIidShellItem = {
        0x43826d1e, 0xe718, 0x42ee, {0xbc, 0x55, 0xa1, 0xe2, 0x61, 0xc3, 0x7b, 0xfe}};

    ComPtr<IFileOperation> op;
    if (FAILED(CoCreateInstance(kClsidFileOperation, nullptr, CLSCTX_INPROC_SERVER, kIidFileOperation,
                                op.PutVoid())) ||
        !op) {
        return false;
    }

    op->SetOperationFlags(FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI |
                          FOFX_RECYCLEONDELETE);

    ComPtr<IShellItem> item;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, kIidShellItem, item.PutVoid())) || !item) {
        return false;
    }
    if (FAILED(op->DeleteItem(item.Get(), nullptr))) return false;
    if (FAILED(op->PerformOperations())) return false;

    BOOL aborted = FALSE;
    op->GetAnyOperationsAborted(&aborted);
    return aborted == FALSE;
}

void DeleteCurrent() {
    if (g.index < 0 || g.index >= static_cast<int>(g.files.size())) return;

    const std::wstring path = g.files[g.index];

    // 正在显示的图片持有文件句柄，删之前必须释放解码器
    g.full.Reset();
    g.mip.Reset();
    g.mipK = 0;
    g.wantMipK = 0;
    g.renderer.SetSource(nullptr, nullptr, 0, 0);

    bool removedOk = gSkipRecycle ? false : RecycleFile(path);
    if (!removedOk && !gAutoConfirmDelete) {
        const int answer = MessageBoxW(
            g.hwnd,
            L"无法把这个文件移到回收站。\n\n"
            L"常见原因：程序以管理员身份运行、或该位置不允许回收站。\n\n"
            L"要永久删除它吗？（不可恢复）",
            PL_APP_NAME, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
        if (answer != IDYES) {
            LoadCurrent(g.index, false, true);  // 用户放弃，把图恢复出来
            return;
        }
    }
    if (!removedOk) {
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
        if (!DeleteFileW(path.c_str())) {
            if (gVerbose) LogDropEvent(L"DeleteFileW failed, err=" + std::to_wstring(GetLastError()));
            LoadCurrent(g.index, false, true);
            MessageBoxW(g.hwnd, L"删除失败，文件可能正被其它程序占用。", PL_APP_NAME, MB_ICONWARNING | MB_OK);
            return;
        }
        if (gVerbose) LogDropEvent(L"DeleteFileW ok");
    }

    const int removed = g.index;
    g.files.erase(g.files.begin() + removed);
    if (g.files.empty()) {
        ClearImage();
        return;
    }
    const int next = std::min(removed, static_cast<int>(g.files.size()) - 1);
    g.index = -1;
    LoadCurrent(next, false, false);
}

struct RenameUi {
    std::wstring initial;
    std::wstring result;
    bool ok = false;
    HWND edit = nullptr;
};

LRESULT CALLBACK RenameProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    RenameUi* ui = reinterpret_cast<RenameUi*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CREATE: {
            CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            ui = static_cast<RenameUi*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ui));

            HWND label = CreateWindowExW(0, L"STATIC", L"新文件名", WS_CHILD | WS_VISIBLE, 18, 16, 300, 18,
                                         hwnd, nullptr, g.inst, nullptr);
            HWND edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 18, 40, 424, 26,
                                        hwnd, reinterpret_cast<HMENU>(100), g.inst, nullptr);
            HWND okBtn = CreateWindowExW(0, L"BUTTON", L"确定",
                                         WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 258, 82, 88, 28,
                                         hwnd, reinterpret_cast<HMENU>(IDOK), g.inst, nullptr);
            HWND cancelBtn = CreateWindowExW(0, L"BUTTON", L"取消",
                                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 354, 82, 88, 28,
                                             hwnd, reinterpret_cast<HMENU>(IDCANCEL), g.inst, nullptr);

            HFONT font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
            for (HWND child : {label, edit, okBtn, cancelBtn}) {
                SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            }

            SetWindowTextW(edit, ui->initial.c_str());
            ui->edit = edit;

            // 默认选中主文件名（不含扩展名）
            const int dot = static_cast<int>(ui->initial.find_last_of(L'.'));
            const int selEnd = (dot > 0) ? dot : static_cast<int>(ui->initial.size());
            SendMessageW(edit, EM_SETSEL, 0, selEnd);
            SetFocus(edit);
            return 0;
        }
        case WM_COMMAND: {
            if (!ui) return 0;
            const int id = LOWORD(wp);
            if (id == IDOK) {
                wchar_t buf[MAX_PATH] = {};
                GetWindowTextW(ui->edit, buf, MAX_PATH);
                std::wstring name = buf;
                while (!name.empty() && iswspace(name.front())) name.erase(name.begin());
                while (!name.empty() && iswspace(name.back())) name.pop_back();
                if (name.empty()) {
                    MessageBeep(MB_ICONWARNING);
                    SetFocus(ui->edit);
                    return 0;
                }
                ui->result = name;
                ui->ok = true;
                DestroyWindow(hwnd);
            } else if (id == IDCANCEL) {
                DestroyWindow(hwnd);
            }
            return 0;
        }
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool PromptRename(HWND owner, const std::wstring& current, std::wstring& out) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = RenameProc;
        wc.hInstance = g.inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"PhotoLiteRename";
        RegisterClassExW(&wc);
        registered = true;
    }

    RenameUi ui;
    ui.initial = current;

    RECT orc;
    GetWindowRect(owner, &orc);
    const int w = 460;
    const int h = 160;
    const int x = orc.left + ((orc.right - orc.left) - w) / 2;
    const int y = orc.top + ((orc.bottom - orc.top) - h) / 2;

    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_TOPMOST, L"PhotoLiteRename", L"重命名",
                               WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, w, h, owner, nullptr, g.inst, &ui);
    if (!dlg) return false;

    ShowWindow(dlg, SW_SHOW);
    EnableWindow(owner, FALSE);

    MSG msg;
    while (IsWindow(dlg) && GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    EnableWindow(owner, TRUE);
    SetActiveWindow(owner);
    SetForegroundWindow(owner);

    out = ui.result;
    return ui.ok;
}

void RenameCurrent() {
    if (g.index < 0) return;
    const std::wstring oldPath = g.files[g.index];
    const std::wstring oldName = FileNameOf(oldPath);

    std::wstring newName;
    if (!PromptRename(g.hwnd, oldName, newName)) return;
    if (newName == oldName) return;

    const std::wstring dir = DirNameOf(oldPath);
    const std::wstring newPath = dir.empty() ? newName : (dir + L"\\" + newName);

    // 同样要先放掉文件句柄，否则改名会失败
    g.full.Reset();
    g.mip.Reset();
    g.mipK = 0;
    g.wantMipK = 0;
    g.renderer.SetSource(nullptr, nullptr, 0, 0);

    if (!MoveFileW(oldPath.c_str(), newPath.c_str())) {
        const DWORD e = GetLastError();
        LoadCurrent(g.index, false, true);  // 恢复显示
        if (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS) {
            MessageBoxW(g.hwnd, L"这个文件名已经存在了。", PL_APP_NAME, MB_ICONWARNING | MB_OK);
        } else {
            MessageBoxW(g.hwnd, L"重命名失败，文件可能正被其它程序占用。", PL_APP_NAME,
                        MB_ICONWARNING | MB_OK);
        }
        return;
    }

    g.files[g.index] = newPath;
    LoadCurrent(g.index, false, false);  // 从新路径重新解码，同时刷新标题
}

// ---------- 绘制 ----------

void OnPaint() {
    PAINTSTRUCT ps;
    BeginPaint(g.hwnd, &ps);

    RefreshUiModel();

    if (!g.renderer.Begin()) {
        EndPaint(g.hwnd, &ps);
        return;
    }

    const bool dark = g.fullscreen || g.slideshow;
    g.renderer.Clear(dark ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f)
                          : AppBackgroundColor());

    if (g.renderer.HasBitmap() && HasImage()) {
        float eff = g.view.scale;
        const UINT bw = g.renderer.BitmapWidth();
        if (bw > 0) eff = g.view.scale * static_cast<float>(g.doc.width) / static_cast<float>(bw);
        g.renderer.DrawImage(eff, g.view.tx, g.view.ty, g.rotation);
    } else {
        const RECT c = CanvasRect();
        g.renderer.DrawHint(L"把图片拖到这里\n\n或按 Ctrl+O 打开文件", static_cast<float>(c.right),
                            static_cast<float>(c.bottom));
    }

    if (!g.fullscreen) g.renderer.DrawMenuBar(g.ui, g.layout);

    // 底栏底色 ＝ 标题栏颜色（聚焦/失焦自动跟随）
    if (g.layout.hasToolbarRow) {
        const RECT row = g.layout.toolbarRow;
        g.renderer.FillRectF(
            D2D1::RectF(static_cast<float>(row.left), static_cast<float>(row.top),
                        static_cast<float>(row.right), static_cast<float>(row.bottom)),
            g.rowColor);
    }
    g.renderer.DrawToolBar(g.ui, g.layout);

    const HRESULT hr = g.renderer.End();
    EndPaint(g.hwnd, &ps);

    if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) Repaint();
}

// ---------- 拖放 ----------

void HandleDrop(HDROP drop) {
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    if (count == 0) return;
    if (count == 1) {
        wchar_t buf[MAX_PATH * 4] = {};
        DragQueryFileW(drop, 0, buf, MAX_PATH * 4);
        OpenPath(buf);
        return;
    }

    std::vector<std::wstring> dropped;
    for (UINT i = 0; i < count; ++i) {
        wchar_t buf[MAX_PATH * 4] = {};
        if (DragQueryFileW(drop, i, buf, MAX_PATH * 4) == 0) continue;
        if (IsDirectoryPath(buf)) {
            for (auto& p : ListImagesInFolder(buf)) dropped.push_back(p);
        } else if (IsImagePath(buf)) {
            dropped.push_back(buf);
        }
    }
    if (dropped.empty()) return;

    g.files = std::move(dropped);
    g.index = -1;
    LoadCurrent(0, false, false);
}

// 拖放自测：在进程内构造 HDROP（与资源管理器投递的结构一致）
// 注：MinGW 精简头里没有导出 DROPFILES，按 Win32 定义手工声明（布局固定：20 字节）
struct DropFilesHeader {
    DWORD pFiles;
    POINT pt;
    BOOL fNC;
    BOOL fWide;
};

HDROP BuildDropHandle(const std::vector<std::wstring>& files) {
    if (files.empty()) return nullptr;

    size_t listBytes = sizeof(wchar_t);  // 结尾双 null
    for (const auto& f : files) listBytes += (f.size() + 1) * sizeof(wchar_t);

    const size_t structSize = sizeof(DropFilesHeader);
    HGLOBAL mem = GlobalAlloc(GHND, structSize + listBytes);
    if (!mem) return nullptr;

    DropFilesHeader* df = static_cast<DropFilesHeader*>(GlobalLock(mem));
    if (!df) {
        GlobalFree(mem);
        return nullptr;
    }
    df->pFiles = static_cast<DWORD>(structSize);
    df->fWide = TRUE;

    wchar_t* cursor = reinterpret_cast<wchar_t*>(reinterpret_cast<BYTE*>(df) + structSize);
    for (const auto& f : files) {
        memcpy(cursor, f.c_str(), (f.size() + 1) * sizeof(wchar_t));
        cursor += f.size() + 1;
    }
    *cursor = 0;
    GlobalUnlock(mem);
    return reinterpret_cast<HDROP>(mem);
}

// ---------- 菜单命令 ----------

bool CopyImageToClipboard() {
    if (!HasImage() || !g.doc.width || !g.doc.height) return false;

    ComPtr<IWICFormatConverter> straight;
    if (FAILED(g.wic->CreateFormatConverter(straight.Put())) || !straight) return false;
    if (FAILED(straight->Initialize(g.full.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                    nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }

    const UINT w = g.doc.width;
    const UINT h = g.doc.height;
    const UINT stride = w * 4;
    const UINT imageBytes = stride * h;

    std::vector<BYTE> pixels(imageBytes);
    if (FAILED(straight->CopyPixels(nullptr, stride, imageBytes, pixels.data()))) return false;

    const UINT headerBytes = sizeof(BITMAPINFOHEADER);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, headerBytes + imageBytes);
    if (!mem) return false;

    BITMAPINFOHEADER* bih = static_cast<BITMAPINFOHEADER*>(GlobalLock(mem));
    if (!bih) {
        GlobalFree(mem);
        return false;
    }
    ZeroMemory(bih, headerBytes);
    bih->biSize = headerBytes;
    bih->biWidth = static_cast<LONG>(w);
    bih->biHeight = static_cast<LONG>(h);   // 正数 = 自下而上，CF_DIB 惯例
    bih->biPlanes = 1;
    bih->biBitCount = 32;
    bih->biCompression = BI_RGB;
    bih->biSizeImage = imageBytes;

    BYTE* dst = reinterpret_cast<BYTE*>(bih) + headerBytes;
    for (UINT row = 0; row < h; ++row) {
        memcpy(dst + static_cast<size_t>(row) * stride,
               pixels.data() + static_cast<size_t>(h - 1 - row) * stride, stride);
    }
    GlobalUnlock(mem);

    if (!OpenClipboard(g.hwnd)) {
        GlobalFree(mem);
        return false;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_DIB, mem)) {
        CloseClipboard();
        GlobalFree(mem);
        return false;
    }
    CloseClipboard();
    return true;
}

void OpenCurrentWith(const wchar_t* app, bool useOpenWithDialog) {
    if (!HasImage()) return;

    if (useOpenWithDialog) {
        // “打开方式”对话框走 shell 的 openas 动词
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_FLAG_NO_UI;
        sei.hwnd = g.hwnd;
        sei.lpVerb = L"openas";
        sei.lpFile = g.doc.path.c_str();
        sei.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&sei)) return;
    } else if (app) {
        std::wstring quoted = L"\"" + g.doc.path + L"\"";
        HINSTANCE rc = ShellExecuteW(g.hwnd, L"open", app, quoted.c_str(), nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(rc) > 32) return;
    }

    MessageBoxW(g.hwnd, L"没能启动目标程序。", PL_APP_NAME, MB_ICONWARNING | MB_OK);
}

void ShowHelpDialog() {
    MessageBoxW(g.hwnd,
                L"轻影 PhotoLite —— 轻量看图\n\n"
                L"滚轮：以光标为中心缩放\n"
                L"左键拖动：平移\n"
                L"双击：在「适应窗口」和「实际大小」之间切换\n"
                L"R / Shift+R：顺时针 / 逆时针旋转\n"
                L"← →：上一张 / 下一张\n"
                L"F11：全屏　F5：幻灯片　F2：重命名　Delete：删除\n"
                L"Ctrl+O：打开文件　Ctrl+C：复制图片\n\n"
                L"把图片或文件夹直接拖进窗口也可以打开。",
                L"轻影 帮助", MB_ICONINFORMATION | MB_OK);
}

UINT ShowPopupMenu(int which) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return 0;

    if (which == 0) {
        AppendMenuW(menu, MF_STRING, kCmdOpen, L"打开(O)...\tCtrl+O");
        AppendMenuW(menu, MF_STRING | (HasImage() ? MF_ENABLED : MF_GRAYED), kCmdCopyImage,
                    L"复制图片(C)\tCtrl+C");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kCmdExit, L"退出(X)");
    } else if (which == 1) {
        AppendMenuW(menu, MF_STRING | (HasImage() ? MF_ENABLED : MF_GRAYED), kCmdOpenPaint,
                    L"用画图编辑");
        AppendMenuW(menu, MF_STRING | (HasImage() ? MF_ENABLED : MF_GRAYED), kCmdOpenWith,
                    L"打开方式...");
    } else {
        AppendMenuW(menu, MF_STRING, kCmdHelp, L"帮助(H)");
    }

    POINT pt{};
    if (which == 0) {
        pt.x = static_cast<LONG>(g.layout.fileItem.left);
        pt.y = g.layout.menuBar.bottom;
    } else if (which == 1) {
        pt.x = static_cast<LONG>(g.layout.openItem.left);
        pt.y = g.layout.menuBar.bottom;
    } else {
        pt.x = static_cast<LONG>(g.layout.helpBtn.left);
        pt.y = g.layout.menuBar.bottom;
    }
    ClientToScreen(g.hwnd, &pt);

    g.menuOpen = true;
    const UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON,
                                      pt.x, pt.y, g.hwnd, nullptr);
    g.menuOpen = false;
    DestroyMenu(menu);
    Repaint();
    return cmd;
}

void HandleMenuCommand(UINT cmd) {
    switch (cmd) {
        case kCmdOpen: ShowOpenDialog(); break;
        case kCmdCopyImage:
            if (!CopyImageToClipboard()) {
                MessageBoxW(g.hwnd, L"复制失败。", PL_APP_NAME, MB_ICONWARNING | MB_OK);
            }
            break;
        case kCmdExit: PostMessageW(g.hwnd, WM_CLOSE, 0, 0); break;
        case kCmdOpenPaint: OpenCurrentWith(L"mspaint.exe", false); break;
        case kCmdOpenWith: OpenCurrentWith(nullptr, true); break;
        case kCmdHelp: ShowHelpDialog(); break;
        default: break;
    }
}

void ToggleSlideshow() {
    if (!HasImage()) return;
    g.slideshow = !g.slideshow;
    g.slideStart = NowMs();
    UpdateLayout();
    if (g.view.fitMode) {
        LayoutFit();
    } else {
        ClampView();
        MarkViewChanged();
    }
    Repaint();
}
// 工具条按钮动作
void RunToolButton(int btn) {
    switch (static_cast<ToolBtn>(btn)) {
        case ToolBtn::ZoomIn: ZoomCenter(1.18f); break;
        case ToolBtn::ZoomOut: ZoomCenter(1.0f / 1.18f); break;
        case ToolBtn::Fit:
            if (g.view.fitMode) {
                SetZoomAbsolute(1.0f);
            } else {
                LayoutFit();
            }
            break;
        case ToolBtn::Prev: StepImage(-1, false); break;
        case ToolBtn::Next: StepImage(1, false); break;
        case ToolBtn::Play:
            ToggleSlideshow();
            break;
        case ToolBtn::RotCCW:
        case ToolBtn::RotCW:
            if (HasImage()) {
                g.rotation = (g.rotation + (btn == static_cast<int>(ToolBtn::RotCW) ? 90 : 270)) % 360;
                if (g.view.fitMode) {
                    LayoutFit();
                } else {
                    ClampView();
                    MarkViewChanged();
                }
            }
            break;
        case ToolBtn::Delete: DeleteCurrent(); break;
        default: break;
    }
}

// ---------- 窗口状态记忆（exe 同目录 ini，保持绿色版） ----------

std::wstring ConfigPath() {
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring path = exePath;
    const size_t slash = path.find_last_of(L'\\');
    if (slash != std::wstring::npos) path.resize(slash + 1);
    path += L"PhotoLite.ini";
    return path;
}

int ReadIniInt(const wchar_t* key, int fallback) {
    wchar_t buf[64] = {};
    const std::wstring ini = ConfigPath();
    GetPrivateProfileStringW(L"window", key, L"", buf, 64, ini.c_str());
    if (buf[0] == 0) return fallback;
    return _wtoi(buf);
}

void SaveWindowState() {
    if (!g.hwnd) return;
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (!GetWindowPlacement(g.hwnd, &wp)) return;

    const RECT r = wp.rcNormalPosition;
    const std::wstring ini = ConfigPath();
    auto put = [&](const wchar_t* key, int value) {
        WritePrivateProfileStringW(L"window", key, std::to_wstring(value).c_str(), ini.c_str());
    };
    put(L"left", r.left);
    put(L"top", r.top);
    put(L"width", r.right - r.left);
    put(L"height", r.bottom - r.top);
    put(L"maximized", (wp.showCmd == SW_SHOWMAXIMIZED) ? 1 : 0);
}

void LoadWindowState(int& x, int& y, int& w, int& h, bool& maximized) {
    w = ReadIniInt(L"width", 1000);
    h = ReadIniInt(L"height", 700);
    x = ReadIniInt(L"left", CW_USEDEFAULT);
    y = ReadIniInt(L"top", CW_USEDEFAULT);
    maximized = ReadIniInt(L"maximized", 0) != 0;

    if (w < 360) w = 360;
    if (h < 260) h = 260;

    // 校验窗口是否还在可见区域内（显示器可能变过）
    if (x != CW_USEDEFAULT && y != CW_USEDEFAULT) {
        const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
        const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        const bool visible = (x + 80 > vx) && (x < vx + vw - 40) && (y >= vy - 10) &&
                             (y < vy + vh - 40);
        if (!visible) {
            x = CW_USEDEFAULT;
            y = CW_USEDEFAULT;
        }
    }
}

// ---------- 窗口过程 ----------

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE:
            g.hwnd = hwnd;
            DragAcceptFiles(hwnd, TRUE);
            // 提权进程也能接收拖放
            ChangeWindowMessageFilterEx(hwnd, WM_DROPFILES, MSGFLT_ALLOW, nullptr);
            ChangeWindowMessageFilterEx(hwnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
            ChangeWindowMessageFilterEx(hwnd, 0x0049 /*WM_COPYGLOBALDATA*/, MSGFLT_ALLOW, nullptr);
            g.dpi = GetDpiForWindow(hwnd);
            return 0;

        // 焦点或主题变化 → 重新取标题栏颜色（底栏要跟着变）
        case WM_ACTIVATE:
        case WM_NCACTIVATE:
            // 先按系统配色公式立刻定色（0 延迟），350ms 后再采样校正一次
            g.rowColor = PredictCaptionColor(wp != 0);
            g.rowColorRefineAt = NowMs() + 350;
            Repaint();
            break;

        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
        case 0x0320:   // WM_DWMCOLORIZATIONCOLORCHANGED
            g.rowColor = PredictCaptionColor(GetForegroundWindow() == hwnd);
            g.rowColorRefineAt = NowMs() + 350;
            Repaint();
            break;

        case WM_SIZE: {
            const UINT w = LOWORD(lp);
            const UINT h = HIWORD(lp);
            g.renderer.Resize(w, h);
            UpdateLayout();
            if (HasImage()) {
                if (g.view.fitMode) {
                    LayoutFit();
                } else {
                    ClampView();
                    MarkViewChanged();
                }
            }
            Repaint();
            return 0;
        }

        case WM_DPICHANGED: {
            g.dpi = HIWORD(wp);
            g.renderer.SetUiScale(static_cast<float>(g.dpi) / 96.0f);
            const RECT* suggested = reinterpret_cast<const RECT*>(lp);
            if (suggested) {
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left, suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            UpdateLayout();
            if (g.view.fitMode) LayoutFit();
            Repaint();
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            OnPaint();
            return 0;

        case WM_TIMER:
            if (wp == kTimerTick) {
                const ULONGLONG now = NowMs();

                if (g.slideshow && now - g.slideStart >= kSlideMs) {
                    g.slideStart = now;
                    StepImage(1, true);
                }

                if (HasImage() && g.wantMipK != g.mipK && now - g.lastViewChange >= kMipIdleMs) {
                    ApplyMipIfDue();
                }


                // 悬停提示延迟出现
                int tip = -1;
                if (g.ui.hoverBtn >= 0 &&
                    now - g.hoverSince >= kTooltipDelayMs) {
                    tip = g.ui.hoverBtn;
                }
                if (tip != g.ui.tipBtn) {
                    g.ui.tipBtn = tip;
                    Repaint();
                }

                // 缩放停手后再更新标题里的百分比，避免拖动时狂刷标题
                if (g.titleDirty && now - g.lastViewChange >= 150) {
                    g.titleDirty = false;
                    UpdateTitle();
                }

                // 焦点/主题变化后重新采样标题栏颜色（延迟一拍，等 DWM 重绘完）
                if (g.rowColorRefineAt && now >= g.rowColorRefineAt) {
                    g.rowColorRefineAt = 0;
                    // 校正值只在"与预测接近"时采纳：否则可能采到过渡动画的中间色
                    const D2D1_COLOR_F sampled = SampleCaptionColor();
                    const D2D1_COLOR_F predicted =
                        PredictCaptionColor(GetForegroundWindow() == g.hwnd);
                    if (std::fabs(sampled.r - predicted.r) < 0.25f &&
                        std::fabs(sampled.g - predicted.g) < 0.25f &&
                        std::fabs(sampled.b - predicted.b) < 0.25f) {
                        g.rowColor = sampled;
                        Repaint();
                    }
                }
            }
            return 0;

        case WM_MOUSEWHEEL: {
            if (!HasImage()) return 0;
            const int delta = GET_WHEEL_DELTA_WPARAM(wp);
            if (delta == 0) return 0;
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            const float factor = std::pow(1.18f, static_cast<float>(delta) / 120.0f);
            ZoomAt(static_cast<float>(pt.x), static_cast<float>(pt.y), factor);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            const int mx = GET_X_LPARAM(lp);
            const int my = GET_Y_LPARAM(lp);
            SetFocus(hwnd);

            // 菜单条优先
            const int menuHit = HitTestMenuBar(g.layout, mx, my);
            if (menuHit >= 0) {
                HandleMenuCommand(ShowPopupMenu(menuHit));
                return 0;
            }

            // 工具条
            const int btn = HitTestToolbar(g.layout, mx, my);
            if (btn >= 0) {
                bool enabled = true;
                if (static_cast<ToolBtn>(btn) == ToolBtn::Prev) enabled = g.ui.canPrev;
                if (static_cast<ToolBtn>(btn) == ToolBtn::Next) enabled = g.ui.canNext;
                if (static_cast<ToolBtn>(btn) == ToolBtn::Delete) enabled = g.ui.canDelete;
                if (enabled) {
                    g.ui.pressedBtn = btn;
                    SetCapture(hwnd);
                    Repaint();
                }
                return 0;
            }

            if (!HasImage()) return 0;
            SetCapture(hwnd);
            g.dragging = true;
            g.dragStartX = mx;
            g.dragStartY = my;
            g.dragStartTx = g.view.tx;
            g.dragStartTy = g.view.ty;
            g.lastInput = NowMs();
            SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            return 0;
        }

        case WM_LBUTTONUP: {
            if (g.ui.pressedBtn >= 0) {
                const int btn = g.ui.pressedBtn;
                g.ui.pressedBtn = -1;
                ReleaseCapture();
                const int mx = GET_X_LPARAM(lp);
                const int my = GET_Y_LPARAM(lp);
                if (HitTestToolbar(g.layout, mx, my) == btn) RunToolButton(btn);
                Repaint();
                return 0;
            }
            if (g.dragging) {
                g.dragging = false;
                ReleaseCapture();
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                Repaint();
            }
            return 0;
        }

        case WM_MOUSEMOVE: {
            const ULONGLONG now = NowMs();
            g.lastInput = now;
            g.lastMouseMove = now;
            if (!g.trackingLeave) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
                g.trackingLeave = true;
            }

            const int mx = GET_X_LPARAM(lp);
            const int my = GET_Y_LPARAM(lp);

            if (g.dragging) {
                const int dx = mx - g.dragStartX;
                const int dy = my - g.dragStartY;
                g.view.tx = g.dragStartTx + static_cast<float>(dx);
                g.view.ty = g.dragStartTy + static_cast<float>(dy);
                g.view.fitMode = false;
                ClampView();
                MarkViewChanged();
                return 0;
            }

            const int menuHit = HitTestMenuBar(g.layout, mx, my);
            int btnHit = -1;
            if (menuHit < 0) {
                btnHit = HitTestToolbar(g.layout, mx, my);
            }

            bool changed = false;
            if (menuHit != g.ui.hoverMenu) {
                g.ui.hoverMenu = menuHit;
                changed = true;
            }
            if (btnHit != g.ui.hoverBtn) {
                g.ui.hoverBtn = btnHit;
                g.hoverSince = now;
                g.ui.tipBtn = -1;
                changed = true;
            }
            if (changed) Repaint();
            return 0;
        }

        case WM_MOUSELEAVE:
            g.trackingLeave = false;
            g.ui.hoverBtn = -1;
            g.ui.hoverMenu = -1;
            g.ui.tipBtn = -1;
            if (!g.dragging) g.lastMouseMove = NowMs() - kOverlayIdleMs - 400;
            Repaint();
            return 0;

        case WM_LBUTTONDBLCLK: {
            if (!HasImage()) return 0;
            if (g.ui.pressedBtn >= 0) return 0;
            // 第一次点击已经进入拖拽状态，这里要收尾，否则双击后鼠标一直被捕获
            if (g.dragging) {
                g.dragging = false;
                ReleaseCapture();
            }
            if (g.view.fitMode || g.view.scale < 0.999f) {
                SetZoomAbsolute(1.0f);
            } else {
                LayoutFit();
            }
            return 0;
        }

        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                const bool overChrome = HitTestMenuBar(g.layout, pt.x, pt.y) >= 0 ||
                                        HitTestToolbar(g.layout, pt.x, pt.y) >= 0;
                if (overChrome) {
                    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                } else {
                    SetCursor(LoadCursorW(nullptr, g.dragging ? IDC_SIZEALL : IDC_ARROW));
                }
                return TRUE;
            }
            break;

        case WM_DROPFILES: {
            HDROP drop = reinterpret_cast<HDROP>(wp);
            if (gVerbose) {
                wchar_t diag[128] = {};
                swprintf(diag, 128, L"WM_DROPFILES count=%u",
                         DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0));
                LogDropEvent(diag);
            }
            HandleDrop(drop);
            DragFinish(drop);
            SetForegroundWindow(hwnd);
            return 0;
        }

        case WM_KEYDOWN: {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            g.lastInput = NowMs();

            if (g.slideshow && wp != VK_F5) {
                g.slideshow = false;
                Repaint();
            }

            switch (wp) {
                case VK_ESCAPE:
                    if (g.fullscreen) {
                        ToggleFullscreen();
                    } else {
                        PostMessageW(hwnd, WM_CLOSE, 0, 0);
                    }
                    return 0;

                case VK_LEFT:
                case VK_PRIOR:
                    StepImage(-1, false);
                    return 0;

                case VK_RIGHT:
                case VK_SPACE:
                case VK_NEXT:
                    StepImage(1, false);
                    return 0;

                case VK_HOME:
                    LoadCurrent(0, false, false);
                    return 0;

                case VK_END:
                    if (!g.files.empty()) LoadCurrent(static_cast<int>(g.files.size()) - 1, false, false);
                    return 0;

                case VK_OEM_PLUS:
                case VK_ADD:
                    ZoomCenter(ctrl ? 1.06f : 1.18f);
                    return 0;

                case VK_OEM_MINUS:
                case VK_SUBTRACT:
                    ZoomCenter(ctrl ? 1.0f / 1.06f : 1.0f / 1.18f);
                    return 0;

                case '0':
                case VK_NUMPAD0:
                    LayoutFit();
                    return 0;

                case '1':
                case VK_NUMPAD1:
                    SetZoomAbsolute(1.0f);
                    return 0;

                case 'R':
                    if (HasImage()) {
                        g.rotation = (g.rotation + (shift ? 270 : 90)) % 360;
                        if (g.view.fitMode) {
                            LayoutFit();
                        } else {
                            ClampView();
                            MarkViewChanged();
                        }
                    }
                    return 0;

                case VK_F2:
                    RenameCurrent();
                    return 0;

                case VK_DELETE:
                    if (HasImage()) {
                        if (ctrl) {
                            DeleteCurrent();
                        } else {
                            const int answer = MessageBoxW(g.hwnd, L"要把它移到回收站吗？", PL_APP_NAME,
                                                           MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
                            if (answer == IDYES) DeleteCurrent();
                        }
                    }
                    return 0;

                case VK_F5:
                    ToggleSlideshow();
                    return 0;

                case VK_F1:
                    ShowHelpDialog();
                    return 0;

                case 'C':
                    if (ctrl) {
                        if (!CopyImageToClipboard()) {
                            MessageBoxW(g.hwnd, L"复制失败。", PL_APP_NAME, MB_ICONWARNING | MB_OK);
                        }
                    }
                    return 0;

                case VK_F11:
                    ToggleFullscreen();
                    return 0;

                case 'O':
                    if (ctrl) ShowOpenDialog();
                    return 0;

                default:
                    break;
            }
            return 0;
        }

        case WM_GETMINMAXINFO: {
            MINMAXINFO* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            mmi->ptMinTrackSize.x = 360;
            mmi->ptMinTrackSize.y = 260;
            return 0;
        }

        case WM_CLOSE:
            SaveWindowState();
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, kTimerTick);
            DragAcceptFiles(hwnd, FALSE);
            PostQuitMessage(0);
            return 0;

        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR, int) {
    g.inst = inst;

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory,
                     g.wic.PutVoid());

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    // 离屏自检模式：不创建窗口，渲染结果写 PNG
    if (argc >= 4 && _wcsicmp(argv[1], L"--selftest") == 0) {
        int cw = 1100;
        int ch = 760;
        float zoom = 0.0f;
        int rot = 0;
        int mipK = 0;
        if (argc >= 6) {
            cw = _wtoi(argv[4]);
            ch = _wtoi(argv[5]);
        }
        if (argc >= 7) zoom = static_cast<float>(_wtof(argv[6]));
        if (argc >= 8) rot = _wtoi(argv[7]);
        if (argc >= 9) mipK = _wtoi(argv[8]);

        const int rc = RunSelfTest(argv[2], argv[3], cw, ch, zoom, rot, mipK);
        LocalFree(argv);
        g.wic.Reset();
        CoUninitialize();
        return rc;
    }

    // 首帧性能测试模式：隐藏窗口，不显示界面
    if (argc >= 4 && _wcsicmp(argv[1], L"--bench") == 0) {
        int cw = 1100;
        int ch = 760;
        if (argc >= 6) {
            cw = _wtoi(argv[4]);
            ch = _wtoi(argv[5]);
        }
        const int rc = RunBench(argv[2], argv[3], cw, ch);
        LocalFree(argv);
        g.wic.Reset();
        CoUninitialize();
        return rc;
    }

    // 界面离屏渲染：--uitest <图片|空> <输出.png> [宽] [高] [0窗口态|1全屏态]
    if (argc >= 4 && _wcsicmp(argv[1], L"--uitest") == 0) {
        int cw = 1100;
        int ch = 760;
        int mode = 0;
        if (argc >= 6) {
            cw = _wtoi(argv[4]);
            ch = _wtoi(argv[5]);
        }
        if (argc >= 7) mode = _wtoi(argv[6]);
        const int rc = RunUiTest(argv[2], argv[3], cw, ch, mode);
        LocalFree(argv);
        g.wic.Reset();
        CoUninitialize();
        return rc;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = kClassName;
    HICON icon = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(kIconId), IMAGE_ICON, 0, 0,
                                               LR_DEFAULTSIZE));
    if (!icon) icon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIcon = icon;
    wc.hIconSm = icon;

    if (!RegisterClassExW(&wc)) return 1;

    int winW = 1000;
    int winH = 700;
    int x = CW_USEDEFAULT;
    int y = CW_USEDEFAULT;
    bool startMaximized = false;
    LoadWindowState(x, y, winW, winH, startMaximized);

    if (x == CW_USEDEFAULT || y == CW_USEDEFAULT) {
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        if (work.right - work.left < winW) winW = work.right - work.left;
        if (work.bottom - work.top < winH) winH = work.bottom - work.top;
        x = work.left + ((work.right - work.left) - winW) / 2;
        y = work.top + ((work.bottom - work.top) - winH) / 2;
    }

    HWND hwnd = CreateWindowExW(0, kClassName, PL_APP_NAME, WS_OVERLAPPEDWINDOW | WS_VISIBLE, x, y,
                                winW, winH, nullptr, nullptr, inst, nullptr);
    if (!hwnd) return 1;

    if (!g.renderer.Init(hwnd)) {
        MessageBoxW(hwnd, L"Direct2D 初始化失败，无法创建窗口。", PL_APP_NAME, MB_ICONERROR | MB_OK);
        return 1;
    }

    UpdateLayout();
    g.rowColor = PredictCaptionColor(true);
    g.rowColorRefineAt = NowMs() + 350;
    if (startMaximized) ShowWindow(hwnd, SW_MAXIMIZE);

    SetTimer(hwnd, kTimerTick, kTickMs, nullptr);
    UpdateTitle();

    // 拖放自测模式：--test-drop <文件> 在进程内投递 WM_DROPFILES，验证整条拖放链路
    if (argc >= 3 && _wcsicmp(argv[1], L"--test-drop") == 0) {
        gVerbose = true;
        std::vector<std::wstring> dropped;
        dropped.push_back(argv[2]);
        HDROP drop = BuildDropHandle(dropped);
        if (drop) {
            SendMessageW(hwnd, WM_DROPFILES, reinterpret_cast<WPARAM>(drop), 0);
        }
        LogDropEvent(L"test-drop -> current=" + g.doc.path + L"  files=" +
                     std::to_wstring(g.files.size()) + L"  index=" + std::to_wstring(g.index));
        Repaint();
    }

    // 句柄诊断：不解码直接删，用来区分“程序持有”还是“环境拦截”
    if (argc >= 3 && _wcsicmp(argv[1], L"--test-del") == 0) {
        gVerbose = true;
        SetFileAttributesW(argv[2], FILE_ATTRIBUTE_NORMAL);
        const bool deleted = DeleteFileW(argv[2]) != 0;
        LogDropEvent(L"test-del(不解码): deleted=" + std::to_wstring(deleted) + L" err=" +
                     std::to_wstring(deleted ? 0 : GetLastError()));
    }

    // 删除自测：--test-delete <文件> [yes|raw] 验证“先释放解码器再删文件”这条链路
    if (argc >= 3 && _wcsicmp(argv[1], L"--test-delete") == 0) {
        gVerbose = true;
        if (argc >= 4 && _wcsicmp(argv[3], L"yes") == 0) gAutoConfirmDelete = true;
        if (argc >= 4 && _wcsicmp(argv[3], L"raw") == 0) {
            gAutoConfirmDelete = true;
            gSkipRecycle = true;
        }
        OpenPath(argv[2]);
        const std::wstring target = g.doc.path;
        const size_t before = g.files.size();
        DeleteCurrent();
        const bool stillThere = GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES;
        LogDropEvent(L"test-delete -> 文件仍在=" + std::wstring(stillThere ? L"是" : L"否") +
                     L"  列表前=" + std::to_wstring(before) + L"  列表后=" +
                     std::to_wstring(g.files.size()) + L"  当前=" + g.doc.path);
        Repaint();
    }

    if (argv) {
        if (argc > 1 && argv[1][0] != L'-') OpenPath(argv[1]);
        LocalFree(argv);
        argv = nullptr;
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g.renderer.Shutdown();
    g.wic.Reset();
    CoUninitialize();
    return 0;
}
