// 轻影 PhotoLite —— 主程序：窗口、输入、文件操作
#include "common.h"
#include "image.h"
#include "cursors.h"
#include "mip.h"
#include "render.h"
#include "theme.h"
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

const int kSlideMs = 4000;
const ULONGLONG kTooltipDelayMs = 550;   // 悬停多久出提示

// 缩放下限由 ZoomFloor() 给出（= 适应窗口的比例，小图则是 100%）。
// kMinScale 只是画布尺寸还没算出来时的兜底，正常路径走不到它。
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
    kCmdAAAuto,      // 设置 → 抗锯齿：四档（自动 / 平滑 / 关闭 / 原版）
    kCmdAASmooth,
    kCmdAAOff,
    kCmdAAClassic,
    kCmdHelp,
    // 右键菜单专用（其余项复用上面的命令）
    kCmdWallpaper,
    kCmdShowInFolder,
    kCmdProperties,
    kCmdDeleteImage,
    kCmdRotateCW,
    kCmdRotateCCW,
    kCmdChooseProgram,   // 右键「选择其它程序…」：轻影自己的候选菜单，不依赖 shell
};

struct App {
    HINSTANCE inst = nullptr;
    HWND hwnd = nullptr;
    UINT dpi = 96;

    ComPtr<IWICImagingFactory> wic;
    Renderer renderer;
    MipChain pyramid;           // 1/2^k 各级降采样图，加载后在后台一次建好

    ImageDoc doc;
    ComPtr<IWICFormatConverter> full;
    int pyramidLevels = 0;      // 已上传到渲染层的级别数（诊断用）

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
    ChromeTheme theme;         // 标题栏/底栏配色（注册表推导，焦点切换零开销）
    D2D1_COLOR_F rowColor{};   // 当前底栏颜色
    UINT menuMetricsDpi = 0;   // 菜单文字宽度按 DPI 缓存，避免拖动窗口时反复测量
    float menuFileW = 0.0f;
    float menuOpenW = 0.0f;
    float menuSettingsW = 0.0f;
    AaMode aaMode = AaMode::Auto;   // 设置 → 抗锯齿（四档，写进 ini）

    // 手型光标（自绘，见 cursors.h）：图片可拖动时张开，拖动中握住
    HICON cursorPan = nullptr;
    HICON cursorGrab = nullptr;
    UINT cursorDpi = 0;
};

App g;

void SavePrefs();   // 定义在 ini 段落（窗口状态附近）

// 测试用：跳过“无法回收站，是否永久删除”的确认框
bool gAutoConfirmDelete = false;
// 测试用：不做回收站尝试，直接永久删除
bool gSkipRecycle = false;
// 测试模式才写诊断日志
bool gVerbose = false;

// ---------- 基础帮助 ----------

ULONGLONG NowMs() { return GetTickCount64(); }

// 诊断日志：只在测试模式下写，平时零开销。文件放在 exe 同目录（%TEMP% 会被安全软件挡）。
void AppendLog(const wchar_t* fileName, const std::wstring& text) {
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring path = exePath;
    const size_t slash = path.find_last_of(L'\\');
    if (slash != std::wstring::npos) path.resize(slash + 1);
    path += fileName;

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

// 拖放诊断日志（只在拖放时写，平时零开销）
void LogDropEvent(const std::wstring& text) { AppendLog(L"photolite-drop.log", text); }

// 测试日志：DPI 切换等自检结果
void LogTest(const std::wstring& text) { AppendLog(L"photolite-test.log", text); }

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


float CanvasW() { const RECT c = CanvasRect(); return static_cast<float>(c.right - c.left); }
float CanvasH() { const RECT c = CanvasRect(); return static_cast<float>(c.bottom - c.top); }
float CanvasLeft() { return static_cast<float>(CanvasRect().left); }
float CanvasTop() { return static_cast<float>(CanvasRect().top); }

// 菜单文字宽度只在 DPI 变化后重新测量；窗口拖动时 WM_SIZE 会高频触发，不能每次都建文本布局
void RefreshMenuMetrics() {
    if (g.menuMetricsDpi == g.dpi && g.menuFileW > 0.0f && g.menuOpenW > 0.0f &&
        g.menuSettingsW > 0.0f) {
        return;
    }
    const float fileW = g.renderer.MeasureText(L"文件(F)", UiFont::Menu);
    const float openW = g.renderer.MeasureText(L"打开(O)", UiFont::Menu);
    const float settingsW = g.renderer.MeasureText(L"设置(S)", UiFont::Menu);
    if (fileW <= 0.0f || openW <= 0.0f || settingsW <= 0.0f) return;   // 渲染层尚未就绪
    g.menuFileW = fileW;
    g.menuOpenW = openW;
    g.menuSettingsW = settingsW;
    g.menuMetricsDpi = g.dpi;
}

void UpdateLayout() {
    const RECT rc = ClientRect();
    const float s = (g.dpi > 0) ? static_cast<float>(g.dpi) / 96.0f : 1.0f;
    RefreshMenuMetrics();
    g.layout = ComputeLayout(rc.right - rc.left, rc.bottom - rc.top, s, g.fullscreen, g.slideshow,
                             g.menuFileW, g.menuOpenW, g.menuSettingsW);
}

// 布局快照：测试模式下把关键几何打成一行，用来对比 DPI 切换前后的变化
std::wstring LayoutSummary() {
    const UiLayout& l = g.layout;
    const RECT rc = ClientRect();
    const int play = static_cast<int>(ToolBtn::Play);
    const auto r = [](float v) { return static_cast<int>(std::lround(v)); };
    wchar_t buf[512];
    swprintf(buf, 512,
             L"dpi=%u client=%ldx%ld menuH=%ld canvas=%ld,%ld,%ld,%ld row=%ld,%ld,%ld,%ld "
             L"bar=%d,%d,%d,%d playBox=%d,%d,%d,%d fileW=%d",
             g.dpi, rc.right - rc.left, rc.bottom - rc.top, l.menuBar.bottom, l.canvas.left,
             l.canvas.top, l.canvas.right, l.canvas.bottom, l.toolbarRow.left, l.toolbarRow.top,
             l.toolbarRow.right, l.toolbarRow.bottom, r(l.toolbar.left), r(l.toolbar.top),
             r(l.toolbar.right), r(l.toolbar.bottom), r(l.buttons[play].left),
             r(l.buttons[play].top), r(l.buttons[play].right), r(l.buttons[play].bottom),
             r(g.menuFileW));
    return buf;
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

void MarkViewChanged() {
    const ULONGLONG now = NowMs();
    g.lastViewChange = now;
    g.lastInput = now;
    g.titleDirty = true;
    Repaint();
}

// "适应窗口"的比例：小图不放大（上限 100%），画布还没布局好时返回 0。
// 它是三个地方的唯一来源——适应窗口、缩放下限、双击切换的判断。
float FitScale() {
    if (!HasImage()) return 0.0f;
    const float cw = CanvasW();
    const float ch = CanvasH();
    const float iw = EffectiveW();
    const float ih = EffectiveH();
    if (cw <= 0.0f || ch <= 0.0f || iw <= 0.0f || ih <= 0.0f) return 0.0f;
    float s = std::min(cw / iw, ch / ih);
    if (s > 1.0f) s = 1.0f;   // 小图不放大，和原版一致
    return s;
}

// 缩放下限 = 适应窗口的比例（追平照片查看器的手感）。
// 图片缩到"刚好铺满画布"之后，再缩小不会多看到任何内容，只会把它变成画布中央
// 一小块——信息量为零，却让"闭眼甩滚轮"变成"得盯着看"。给一个确定的止动点，
// 由应用兜底，比让用户自己判断何时停手更舒服。
// 小图的下限因此是 100%：它本来就不该被放大，也不该被压成看不清的缩略图。
float ZoomFloor() {
    const float s = FitScale();
    return s > 0.0f ? s : kMinScale;   // 画布尺寸还没算出来时退回硬地板
}

void LayoutFit() {
    const float s = FitScale();
    if (s <= 0.0f) return;
    const float cw = CanvasW();
    const float ch = CanvasH();
    const float iw = EffectiveW();
    const float ih = EffectiveH();

    g.view.scale = s;
    g.view.tx = CanvasLeft() + (cw - iw * s) * 0.5f;
    g.view.ty = CanvasTop() + (ch - ih * s) * 0.5f;
    g.view.fitMode = true;
    MarkViewChanged();
}

void ZoomAt(float mx, float my, float factor) {
    if (!HasImage()) return;
    const float oldS = g.view.scale;
    const float floorS = ZoomFloor();
    float ns = oldS * factor;
    if (ns > kMaxScale) ns = kMaxScale;
    // 缩到下限就静默停住（照片查看器也是静默的，撞到底不该有提示音）
    const bool atFloor = ns <= floorS + 1e-6f;
    if (atFloor) ns = floorS;
    if (std::fabs(ns - oldS) < 1e-6f) return;   // 已经在下限上：原样返回，不重排

    const float ix = (mx - g.view.tx) / oldS;
    const float iy = (my - g.view.ty) / oldS;

    g.view.scale = ns;
    g.view.tx = mx - ix * ns;
    g.view.ty = my - iy * ns;
    // 停在下限时语义上就是"适应窗口"：之后窗口再变，它也继续跟着适配
    g.view.fitMode = atFloor;
    ClampView();
    MarkViewChanged();
}

void ZoomCenter(float factor) {
    ZoomAt(CanvasLeft() + CanvasW() * 0.5f, CanvasTop() + CanvasH() * 0.5f, factor);
}

void SetZoomAbsolute(float scale) {
    if (!HasImage()) return;
    if (scale <= 0.0f) return;
    const float floorS = ZoomFloor();
    if (scale < floorS) scale = floorS;   // 所有缩放入口共用同一条下限
    if (scale > kMaxScale) scale = kMaxScale;
    const float cx = CanvasLeft() + CanvasW() * 0.5f;
    const float cy = CanvasTop() + CanvasH() * 0.5f;
    const float oldS = g.view.scale;
    const float ix = (cx - g.view.tx) / oldS;
    const float iy = (cy - g.view.ty) / oldS;
    g.view.scale = scale;
    g.view.tx = cx - ix * g.view.scale;
    g.view.ty = cy - iy * g.view.scale;
    g.view.fitMode = false;
    ClampView();
    MarkViewChanged();
}

// 换图后立刻规划整套金字塔：从 1/2 一直到 1/2^8（受体积预算限制）。
// 之后缩放只是"换用哪一级"，不需要再计算、更不需要等待。
void SchedulePyramid() {
    if (!HasImage()) return;
    g.pyramidLevels = 0;
    g.pyramid.Plan(g.doc.path, g.doc.width, g.doc.height, MipChain::kMaxPlanLevel);
}

// 交给渲染层的是"全分辨率"这一级；金字塔各级在后台陆续补上
void SetFullSourceToRenderer() {
    g.renderer.ClearLevels();
    g.renderer.SetBaseSource(g.full.Get());
}

void ClearImage() {
    g.index = -1;
    g.files.clear();
    g.doc = ImageDoc{};
    g.full.Reset();
    g.pyramid.Cancel();
    g.pyramidLevels = 0;
    g.renderer.ClearLevels();
    g.renderer.SetBaseSource(nullptr);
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
    g.pyramid.Cancel();
    SetFullSourceToRenderer();

    if (keepView) {
        ClampView();
        MarkViewChanged();
    } else {
        LayoutFit();
    }
    SchedulePyramid();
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

    // 正在显示的图片持有文件句柄：解码器和后台金字塔的解码器都要先放掉
    g.full.Reset();
    g.pyramid.CancelAndWait();
    g.pyramidLevels = 0;
    g.renderer.ClearLevels();
    g.renderer.SetBaseSource(nullptr);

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

// ---------- 重命名对话框 ----------
// PerMonitorV2 进程里系统不做 DPI 虚拟化，所以这个自绘模态框必须自己按目标 DPI 等比布局：
// 窗口尺寸、子控件矩形、字体一起缩。不缩的话 150% 屏上会明显偏小、字也发虚。
constexpr float kRenameClientW = 460.0f;   // 96 DPI 下的客户区基准尺寸
constexpr float kRenameClientH = 130.0f;
constexpr float kRenameFontSize = 13.0f;
const wchar_t* kRenameFontFamily = L"Microsoft YaHei UI";   // 与主界面同族

struct RenameUi {
    std::wstring initial;
    std::wstring result;
    bool ok = false;
    HWND edit = nullptr;
    HWND label = nullptr;
    HWND okBtn = nullptr;
    HWND cancelBtn = nullptr;
    HFONT font = nullptr;
    float scale = 1.0f;
};

int ScalePx(float v, float s) { return static_cast<int>(std::lround(v * s)); }

// 字体与子控件都随 DPI 重建；WM_CREATE 与 WM_DPICHANGED 共用这一份
void ApplyRenameFont(RenameUi* ui) {
    if (!ui) return;
    if (ui->font) DeleteObject(ui->font);
    LOGFONTW lf{};
    lf.lfHeight = -ScalePx(kRenameFontSize, ui->scale);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    lstrcpynW(lf.lfFaceName, kRenameFontFamily, LF_FACESIZE);
    ui->font = CreateFontIndirectW(&lf);
    if (!ui->font) ui->font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));

    for (HWND child : {ui->label, ui->edit, ui->okBtn, ui->cancelBtn}) {
        if (child) SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(ui->font), TRUE);
    }
}

void LayoutRenameChildren(RenameUi* ui) {
    if (!ui) return;
    const float s = ui->scale;
    if (ui->label) MoveWindow(ui->label, ScalePx(18.0f, s), ScalePx(16.0f, s), ScalePx(300.0f, s),
                              ScalePx(18.0f, s), TRUE);
    if (ui->edit) MoveWindow(ui->edit, ScalePx(18.0f, s), ScalePx(40.0f, s), ScalePx(424.0f, s),
                             ScalePx(26.0f, s), TRUE);
    if (ui->okBtn) MoveWindow(ui->okBtn, ScalePx(258.0f, s), ScalePx(82.0f, s), ScalePx(88.0f, s),
                              ScalePx(28.0f, s), TRUE);
    if (ui->cancelBtn) MoveWindow(ui->cancelBtn, ScalePx(354.0f, s), ScalePx(82.0f, s), ScalePx(88.0f, s),
                                  ScalePx(28.0f, s), TRUE);
}

// 按 DPI 把窗口客户区放大到基准尺寸（多出来的部分由标题栏/边框按系统度量补上）
void SizeRenameWindow(HWND hwnd, float s) {
    RECT rc{0, 0, ScalePx(kRenameClientW, s), ScalePx(kRenameClientH, s)};
    AdjustWindowRectExForDpi(&rc, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME,
                             static_cast<UINT>(ScalePx(96.0f, s)));
    SetWindowPos(hwnd, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

LRESULT CALLBACK RenameProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    RenameUi* ui = reinterpret_cast<RenameUi*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CREATE: {
            CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            ui = static_cast<RenameUi*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ui));

            // 位置与尺寸一律交给 LayoutRenameChildren，这里只建控件
            ui->label = CreateWindowExW(0, L"STATIC", L"新文件名", WS_CHILD | WS_VISIBLE, 0, 0, 0, 0,
                                        hwnd, nullptr, g.inst, nullptr);
            ui->edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 0, 0,
                                       hwnd, reinterpret_cast<HMENU>(100), g.inst, nullptr);
            ui->okBtn = CreateWindowExW(0, L"BUTTON", L"确定",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 0, 0, 0,
                                        hwnd, reinterpret_cast<HMENU>(IDOK), g.inst, nullptr);
            ui->cancelBtn = CreateWindowExW(0, L"BUTTON", L"取消",
                                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0, 0,
                                            hwnd, reinterpret_cast<HMENU>(IDCANCEL), g.inst, nullptr);

            ApplyRenameFont(ui);
            LayoutRenameChildren(ui);

            SetWindowTextW(ui->edit, ui->initial.c_str());

            // 默认选中主文件名（不含扩展名）
            const int dot = static_cast<int>(ui->initial.find_last_of(L'.'));
            const int selEnd = (dot > 0) ? dot : static_cast<int>(ui->initial.size());
            SendMessageW(ui->edit, EM_SETSEL, 0, selEnd);
            SetFocus(ui->edit);
            return 0;
        }
        // 对话框被激活时把焦点放到输入框。
        // WM_CREATE 里那次 SetFocus 是靠不住的：那时窗口还没激活，焦点设不进去，
        // 结果就是"弹出对话框但打字没反应"。WM_ACTIVATE 才是可靠的时机。
        case WM_ACTIVATE:
            if (LOWORD(wp) != WA_INACTIVE && ui && ui->edit) {
                SetFocus(ui->edit);
                const int dot = static_cast<int>(ui->initial.find_last_of(L'.'));
                const int selEnd = (dot > 0) ? dot : static_cast<int>(ui->initial.size());
                SendMessageW(ui->edit, EM_SETSEL, 0, selEnd);
            }
            return 0;
        // 对话框被拖到别的 DPI 屏：按建议矩形重建尺寸，字体与控件一起重排
        case WM_DPICHANGED: {
            if (!ui) break;
            const RECT* suggested = reinterpret_cast<const RECT*>(lp);
            ui->scale = static_cast<float>(HIWORD(wp)) / 96.0f;
            ApplyRenameFont(ui);
            if (suggested) {
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left, suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            } else {
                SizeRenameWindow(hwnd, ui->scale);
            }
            LayoutRenameChildren(ui);
            return 0;
        }
        case WM_NCDESTROY:
            if (ui && ui->font) {
                DeleteObject(ui->font);
                ui->font = nullptr;
            }
            break;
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

void RegisterRenameClass() {
    static bool registered = false;
    if (registered) return;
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

// 建对话框窗口本身（不含模态循环、不定位）。scale 决定窗口尺寸、控件位置与字号。
// 单独拆出来是为了让 --test-dpi 能在任意缩放下检查这套布局，而不必真的改系统 DPI。
HWND CreateRenameWindow(HWND owner, const std::wstring& current, RenameUi& ui, float scale, int x,
                        int y) {
    RegisterRenameClass();
    ui.initial = current;
    ui.scale = (scale > 0.0f) ? scale : 1.0f;

    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    const DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_TOPMOST;
    RECT wrc{0, 0, ScalePx(kRenameClientW, ui.scale), ScalePx(kRenameClientH, ui.scale)};
    AdjustWindowRectExForDpi(&wrc, style, FALSE, exStyle, static_cast<UINT>(ScalePx(96.0f, ui.scale)));
    return CreateWindowExW(exStyle, L"PhotoLiteRename", L"重命名", style, x, y, wrc.right - wrc.left,
                           wrc.bottom - wrc.top, owner, nullptr, g.inst, &ui);
}

// 对话框几何快照（测试日志用）：窗口尺寸 + 各子控件尺寸与相对位置
std::wstring RenameGeometry(HWND dlg, const RenameUi& ui) {
    RECT dr{};
    GetWindowRect(dlg, &dr);
    const auto part = [&](HWND h) {
        RECT r{};
        if (h) GetWindowRect(h, &r);
        return std::to_wstring(r.right - r.left) + L"x" + std::to_wstring(r.bottom - r.top) + L"@" +
               std::to_wstring(r.left - dr.left) + L"," + std::to_wstring(r.top - dr.top);
    };
    return std::to_wstring(dr.right - dr.left) + L"x" + std::to_wstring(dr.bottom - dr.top) +
           L" label=" + part(ui.label) + L" edit=" + part(ui.edit) + L" ok=" + part(ui.okBtn) +
           L" cancel=" + part(ui.cancelBtn);
}

bool PromptRename(HWND owner, const std::wstring& current, std::wstring& out) {
    RenameUi ui;
    const UINT dpi = owner ? GetDpiForWindow(owner) : 96;
    const float scale = (dpi > 0) ? static_cast<float>(dpi) / 96.0f : 1.0f;

    HWND dlg = CreateRenameWindow(owner, current, ui, scale, 0, 0);
    if (!dlg) {
        LogTest(L"rename: CreateWindowExW failed err=" + std::to_wstring(GetLastError()) + L" scale=" +
                std::to_wstring(scale));
        return false;
    }

    // 居中到主窗口
    RECT dr{};
    RECT orc{};
    GetWindowRect(dlg, &dr);
    GetWindowRect(owner, &orc);
    const int w = dr.right - dr.left;
    const int h = dr.bottom - dr.top;
    SetWindowPos(dlg, nullptr, orc.left + ((orc.right - orc.left) - w) / 2,
                 orc.top + ((orc.bottom - orc.top) - h) / 2, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);

    ShowWindow(dlg, SW_SHOW);
    SetForegroundWindow(dlg);   // 让 WM_ACTIVATE 走到，焦点才会落到输入框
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

    // 同样要先放掉文件句柄（解码器 + 后台金字塔的解码器），否则改名会失败
    g.full.Reset();
    g.pyramid.CancelAndWait();
    g.pyramidLevels = 0;
    g.renderer.ClearLevels();
    g.renderer.SetBaseSource(nullptr);

    if (!MoveFileW(oldPath.c_str(), newPath.c_str())) {
        const DWORD e = GetLastError();
        // 失败原因写进日志：err=5(拒绝访问) 多为安全软件拦截，err=32 才是真的文件被占用
        LogTest(L"rename: MoveFileW failed err=" + std::to_wstring(e) + L" from=[" + oldPath + L"] to=[" +
                newPath + L"]");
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

    if (g.renderer.HasDrawable() && HasImage()) {
        g.renderer.DrawImage(g.view.scale, g.view.tx, g.view.ty, g.rotation);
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

// 把 shell 操作的失败原因说清楚：光说"没能启动"用户没法行动。
void ReportShellFailure(const wchar_t* what, unsigned long code) {
    wchar_t detail[512];
    if (code == 0) {
        swprintf_s(detail, L"没能%s。\n\n系统没有给出错误码。", what);
    } else {
        swprintf_s(detail, L"没能%s。\n\n错误代码：0x%08lX", what, code);
    }
    std::wstring text = detail;
    if (IsUserAnAdmin()) {
        text += L"\n\n提示：轻影正以管理员身份运行。以管理员启动的程序，系统会限制它调用"
                L"其它程序的对话框与关联设置；用普通身份启动轻影通常就能成功。";
    }
    MessageBoxW(g.hwnd, text.c_str(), PL_APP_NAME, MB_ICONWARNING | MB_OK);
}

// ---------------------------------------------------------------------------
// 「打开方式」的自建候选列表
//
// 为什么需要：系统的「打开方式」对话框（SHOpenWithDialog / OpenWith.exe / OpenAs_RunDLL）
// 在**提权进程**里一概用不了 —— 前两个会卡死或崩溃，第三个干脆不显示（2026-11-25 实测）。
// 而本机 UAC 关掉之后，双击 exe 拿到的就是完整的提权令牌，等于所有人都撞上这个限制。
// 所以提权时改走自己这条路：从注册表把"能打开这个扩展名的程序"枚举出来，弹一个原生菜单。
// 这条路不依赖 shell 的 UI，任何完整性级别都有效。
// ---------------------------------------------------------------------------

struct OpenWithCandidate {
    std::wstring name;
    std::wstring command;
};

std::wstring RegDefaultString(HKEY root, const std::wstring& subkey) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, subkey.c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return {};
    wchar_t buf[1024]{};
    DWORD bytes = sizeof(buf) - sizeof(wchar_t);
    DWORD type = 0;
    std::wstring out;
    if (RegQueryValueExW(key, nullptr, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &bytes) ==
            ERROR_SUCCESS &&
        type == REG_SZ) {
        buf[bytes / sizeof(wchar_t)] = L'\0';
        out = buf;
    }
    RegCloseKey(key);
    return out;
}

// HKCR\.ext\OpenWithProgids 的值名就是一堆 ProgID（数据是空的）
void EnumerateOpenWithProgids(const std::wstring& ext, std::vector<std::wstring>& out) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, (ext + L"\\OpenWithProgids").c_str(), 0, KEY_QUERY_VALUE,
                      &key) != ERROR_SUCCESS) {
        return;
    }
    for (DWORD i = 0;; ++i) {
        wchar_t name[256]{};
        DWORD cch = 256;
        DWORD type = 0;
        BYTE data[16]{};
        DWORD cbData = sizeof(data);
        const LONG rc = RegEnumValueW(key, i, name, &cch, nullptr, &type, data, &cbData);
        if (rc == ERROR_NO_MORE_ITEMS) break;
        if (rc != ERROR_SUCCESS) continue;
        if (name[0]) out.push_back(name);
    }
    RegCloseKey(key);
}

// 从命令行里抠出 exe 的文件名（"C:\a\b.exe" "%1" 或 C:\a\b.exe %1），用来给菜单做说明后缀
std::wstring ExeBaseName(const std::wstring& cmd) {
    std::wstring path;
    if (!cmd.empty() && cmd[0] == L'"') {
        const size_t end = cmd.find(L'"', 1);
        path = cmd.substr(1, end == std::wstring::npos ? std::wstring::npos : end - 1);
    } else {
        const size_t space = cmd.find(L' ');
        path = cmd.substr(0, space == std::wstring::npos ? cmd.size() : space);
    }
    const size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos) path = path.substr(slash + 1);
    return path;
}

std::vector<OpenWithCandidate> CollectOpenWithCandidates(const std::wstring& path) {
    std::vector<std::wstring> progids;
    const size_t dot = path.find_last_of(L'.');
    const std::wstring ext = (dot == std::wstring::npos) ? std::wstring() : path.substr(dot);
    if (!ext.empty()) {
        const std::wstring def = RegDefaultString(HKEY_CLASSES_ROOT, ext);
        if (!def.empty()) progids.push_back(def);
        EnumerateOpenWithProgids(ext, progids);
    }

    std::vector<OpenWithCandidate> out;
    std::vector<std::wstring> seen;
    for (const std::wstring& progid : progids) {
        std::wstring cmd = RegDefaultString(HKEY_CLASSES_ROOT, progid + L"\\shell\\open\\command");
        if (cmd.empty()) continue;
        std::wstring lower = cmd;
        for (wchar_t& ch : lower) ch = static_cast<wchar_t>(towlower(ch));
        if (lower.find(L"photolite.exe") != std::wstring::npos) continue;   // 别把自己列出来
        if (std::find(seen.begin(), seen.end(), lower) != seen.end()) continue;
        seen.push_back(lower);

        std::wstring name = RegDefaultString(HKEY_CLASSES_ROOT, progid);
        if (name.empty()) name = RegDefaultString(HKEY_CLASSES_ROOT, progid + L"\\shell\\open");
        if (name.empty()) name = progid;
        // 注册表里的名字常常是"类型名"（"可移植网络图形 (PNG) 文件"），看不出是哪个程序，
        // 所以把 exe 文件名缀在后面 —— 用户要选的是"用哪个程序打开"。
        const std::wstring exe = ExeBaseName(cmd);
        if (!exe.empty() && name.find(exe) == std::wstring::npos) {
            name += L"　—　" + exe;
        }
        out.push_back(OpenWithCandidate{name, cmd});
    }
    return out;
}

// 把命令里的 %1 / %L 替换成加引号的文件路径；没有占位符就追加
bool LaunchCommandWithFile(std::wstring cmd, const std::wstring& path) {
    const std::wstring quoted = L"\"" + path + L"\"";
    size_t pos = cmd.find(L"%1");
    if (pos == std::wstring::npos) pos = cmd.find(L"%L");
    if (pos != std::wstring::npos) {
        cmd.replace(pos, 2, quoted);
    } else {
        cmd += L' ';
        cmd += quoted;
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// 提权时的「打开方式」：自己弹一个候选程序菜单
void ShowInFolder();          // 定义在后面（资源管理器定位，菜单里的兜底出口）
bool LaunchOpenWithHost();    // 定义在后面（拉起子进程去弹系统选择器）

void ShowOwnOpenWithMenu() {
    const std::vector<OpenWithCandidate> cands = CollectOpenWithCandidates(g.doc.path);

    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    for (size_t i = 0; i < cands.size(); ++i) {
        AppendMenuW(menu, MF_STRING, 1 + static_cast<UINT>(i), cands[i].name.c_str());
    }
    // 注册表里一个都没有时的兜底出口：去资源管理器里右键，那条路的「打开方式」不受限制
    if (!cands.empty()) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    constexpr UINT kCmdSystemPicker = 1001;
    AppendMenuW(menu, MF_STRING, kCmdSystemPicker, L"用系统的「打开方式」对话框…");
    constexpr UINT kCmdReveal = 1000;
    AppendMenuW(menu, MF_STRING, kCmdReveal, L"在资源管理器中显示…");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(g.hwnd);
    const UINT picked = TrackPopupMenuEx(menu,
                                         TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN |
                                             TPM_RIGHTBUTTON,
                                         pt.x, pt.y, g.hwnd, nullptr);
    DestroyMenu(menu);

    if (picked == kCmdReveal) {
        ShowInFolder();
        return;
    }
    if (picked == kCmdSystemPicker) {
        if (!LaunchOpenWithHost()) ShowInFolder();
        return;
    }
    if (picked >= 1 && picked <= cands.size()) {
        if (!LaunchCommandWithFile(cands[picked - 1].command, g.doc.path)) {
            ReportShellFailure(L"启动目标程序", GetLastError());
        }
    }
}

// 把系统「打开方式」对话框交给**子进程**去弹。
//
// 为什么不直接在主进程里调（这是踩过的坑）：实测本机（Win10 1809，High 完整性）
// SHOpenWithDialog 会长时间不返回，UI 线程跟着卡死；而照片查看器能正常弹出，说明
// API 本身没问题，差别在"由谁、在什么进程里调用"。放到子进程里，最坏情况只是子进程
// 悬着，主窗口照常响应；正常环境下用户看到的就是原生选择器（和原版一致）。
HANDLE g_openWithHost = nullptr;
ULONGLONG g_openWithStart = 0;

bool LaunchOpenWithHost() {
    wchar_t self[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, self, MAX_PATH)) return false;
    const std::wstring cmd =
        L"\"" + std::wstring(self) + L"\" --openwith-host \"" + g.doc.path + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        nullptr, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    g_openWithHost = pi.hProcess;
    g_openWithStart = GetTickCount64();
    return true;
}

// 每 100ms 由主定时器调用一次：子进程结束且报告"对话框没弹出来"时，退到自建候选菜单
void PollOpenWithHost() {
    if (!g_openWithHost) return;
    if (WaitForSingleObject(g_openWithHost, 0) == WAIT_OBJECT_0) {
        DWORD code = 0;
        GetExitCodeProcess(g_openWithHost, &code);
        CloseHandle(g_openWithHost);
        g_openWithHost = nullptr;
        if (code == 2) ShowOwnOpenWithMenu();
        return;
    }
    // 30 秒还没结束：绝大多数情况是对话框正开着等用户点，不再盯着它
    if (GetTickCount64() - g_openWithStart > 30000) {
        CloseHandle(g_openWithHost);
        g_openWithHost = nullptr;
    }
}

void OpenCurrentWith(const wchar_t* app, bool useOpenWithDialog) {
    if (!HasImage()) return;

    if (useOpenWithDialog) {
        // 先给可靠的那条：自建候选菜单（读注册表，不依赖 shell UI）。点一下必有反应。
        // 系统原生选择器仍在同一菜单的最后一项 —— 实测在部分环境（本机就是）里
        // SHOpenWithDialog 会一直挂着不返回，所以不能把它放在第一顺位，
        // 否则用户看到的就是"点了没反应"。
        ShowOwnOpenWithMenu();
        return;
    }

    if (app) {
        std::wstring quoted = L"\"" + g.doc.path + L"\"";
        HINSTANCE rc = ShellExecuteW(g.hwnd, L"open", app, quoted.c_str(), nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(rc) > 32) return;
        ReportShellFailure(L"启动目标程序", static_cast<unsigned long>(reinterpret_cast<INT_PTR>(rc)));
        return;
    }

    ReportShellFailure(L"启动目标程序", 0);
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

// 抗锯齿四档的唯一入口：菜单、启动读配置都走这里，保证"渲染器 / ini / 重绘"三处一致。
void ApplyAaMode(AaMode mode, bool save) {
    g.aaMode = mode;
    g.renderer.SetAaMode(mode);
    if (save) SavePrefs();
    Repaint();
}

// 旋转只改"显示的朝向"，不写回文件。
// 原版照片查看器的旋转是直接改文件的（JPEG 会被重写），我们不这么做：看图软件改动原图
// 是不可逆的副作用，用户想要"转了就存"时再单独做，并且必须带确认。
void RotateBy(int degrees) {
    if (!HasImage()) return;
    g.rotation = (g.rotation + degrees) % 360;
    if (g.view.fitMode) {
        LayoutFit();
    } else {
        ClampView();
        MarkViewChanged();
    }
    Repaint();
}

// 删除前问一句。Delete 键与右键菜单共用；工具条上的删除按钮仍是"一键走"（和原版一致）。
void ConfirmAndDelete() {
    if (!HasImage()) return;
    const int answer = MessageBoxW(g.hwnd, L"要把它移到回收站吗？", PL_APP_NAME,
                                   MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2);
    if (answer == IDYES) DeleteCurrent();
}

// 设置为桌面背景：走和原版相同的系统 API，改的是壁纸设置，图片文件本身不动。
//
// 实测坑（2026-11-24，本机装有火绒）：如果程序本身放在「桌面」目录下运行，这一步会被
// 直接拒绝成 ERROR_ACCESS_DENIED(5)；把同一个 exe 复制到 %TEMP% / C:\Users\Administrator /
// D:\ 再跑就成功。同一个环境下 IDesktopWallpaper 的 COM 接口也会一起被拒（0x80070005），
// 所以不是 API 选型问题，是这个"位置"被安全软件整体封了。失败提示里要把这条讲出来，
// 否则用户只会看到"系统拒绝了"这种没法行动的话。
void SetAsWallpaper() {
    if (!HasImage() || g.doc.path.empty()) return;

    SetLastError(0);
    if (SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, const_cast<wchar_t*>(g.doc.path.c_str()),
                              SPIF_UPDATEINIFILE | SPIF_SENDWININICHANGE)) {
        return;
    }
    const DWORD err = GetLastError();
    if (gVerbose) {
        LogTest(L"SetAsWallpaper failed err=" + std::to_wstring(err) + L" path=" + g.doc.path);
    }
    wchar_t msg[768];
    swprintf(msg, 768,
             L"没能设置桌面背景（系统错误 %lu）。\n\n"
             L"如果轻影正放在「桌面」目录下运行，安全软件会拒绝这次修改——"
             L"把 PhotoLite.exe 复制到别的位置（例如 D:\\轻影\\）再试，"
             L"或者在安全软件里给它放行。",
             static_cast<unsigned long>(err));
    MessageBoxW(g.hwnd, msg, PL_APP_NAME, MB_ICONWARNING | MB_OK);
}

// 打开文件位置：优先用 shell 自己的接口去"打开所在文件夹并选中该文件"。
// 不用 explorer.exe 命令行：那样在提权运行时新起一个 explorer 实例，实测会崩在启动阶段。
// 但 shell 的 DDE/COM 通道不接受跨完整性级别的请求，所以提权运行时这里会拿到
// E_ACCESSDENIED —— 这时退一步只打开所在文件夹，再不行就明确告诉用户是"管理员身份"的限制。
void ShowInFolder() {
    if (!HasImage() || g.doc.path.empty()) return;

    PIDLIST_ABSOLUTE pidl = nullptr;
    if (SUCCEEDED(SHParseDisplayName(g.doc.path.c_str(), nullptr, &pidl, 0, nullptr)) && pidl) {
        const HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        CoTaskMemFree(pidl);
        if (SUCCEEDED(hr)) return;
        if (gVerbose) LogTest(L"ShowInFolder shell denied hr=0x" +
                              std::to_wstring(static_cast<unsigned long>(hr)));
    }

    const size_t slash = g.doc.path.find_last_of(L'\\');
    if (slash != std::wstring::npos) {
        const std::wstring folder = g.doc.path.substr(0, slash);
        if (reinterpret_cast<INT_PTR>(
                ShellExecuteW(g.hwnd, L"explore", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32) {
            return;
        }
    }
    MessageBoxW(g.hwnd,
                L"没能打开文件位置。\n\n"
                L"以管理员身份运行时，系统不允许程序驱动资源管理器窗口；"
                L"用普通身份打开轻影即可正常定位。",
                PL_APP_NAME, MB_ICONINFORMATION | MB_OK);
}

// 属性：调系统自己的文件属性对话框（和原版点"属性"弹出来的是同一个）
void ShowFileProperties() {
    if (!HasImage() || g.doc.path.empty()) return;
    if (!SHObjectProperties(g.hwnd, SHOP_FILEPATH, g.doc.path.c_str(), nullptr)) {
        MessageBoxW(g.hwnd, L"没能打开文件属性。", PL_APP_NAME, MB_ICONWARNING | MB_OK);
    }
}
UINT ShowPopupMenu(int which) {    HMENU menu = CreatePopupMenu();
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
    } else if (which == 2) {
        // 抗锯齿做成三档（子菜单 + 单选圆点）：自动 / 平滑 / 关闭
        HMENU aa = CreatePopupMenu();
        if (aa) {
            struct AaItem {
                AaMode mode;
                UINT cmd;
                const wchar_t* text;
            };
            const AaItem items[] = {
                {AaMode::Auto, kCmdAAAuto, L"自动（默认）"},
                {AaMode::Smooth, kCmdAASmooth, L"平滑"},
                {AaMode::Off, kCmdAAOff, L"关闭（始终看像素）"},
                {AaMode::Classic, kCmdAAClassic, L"原版（超过 100% 看像素）"},
            };
            for (int i = 0; i < 4; ++i) {
                MENUITEMINFOW mi{};
                mi.cbSize = sizeof(mi);
                mi.fMask = MIIM_ID | MIIM_STRING | MIIM_FTYPE | MIIM_STATE;
                mi.wID = items[i].cmd;
                // MFT_RADIOCHECK 只能通过 InsertMenuItem/SetMenuItemInfo 设置，AppendMenu 无效
                mi.fType = MFT_RADIOCHECK;
                mi.fState = (g.aaMode == items[i].mode) ? MFS_CHECKED : MFS_UNCHECKED;
                mi.dwTypeData = const_cast<wchar_t*>(items[i].text);
                InsertMenuItemW(aa, static_cast<UINT>(i), TRUE, &mi);
            }
            AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(aa), L"抗锯齿(A)");
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        wchar_t hint[128];
        swprintf(hint, 128, L"（自动：缩小时平滑，放大 %d%% 起显示像素）",
                 static_cast<int>(std::lround(kAaAutoPixelFromScale * 100.0f)));
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, hint);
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
    } else if (which == 2) {
        pt.x = static_cast<LONG>(g.layout.settingsItem.left);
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
        // 右键里的「选择其它程序…」走轻影自己的候选菜单：系统选择器在某些环境里
        // 弹不出来（见 LaunchOpenWithHost 注释），这条是永远可用的兜底入口。
        case kCmdChooseProgram: ShowOwnOpenWithMenu(); break;
        case kCmdAAAuto: ApplyAaMode(AaMode::Auto, true); break;
        case kCmdAASmooth: ApplyAaMode(AaMode::Smooth, true); break;
        case kCmdAAOff: ApplyAaMode(AaMode::Off, true); break;
        case kCmdAAClassic: ApplyAaMode(AaMode::Classic, true); break;
        case kCmdWallpaper: SetAsWallpaper(); break;
        case kCmdShowInFolder: ShowInFolder(); break;
        case kCmdProperties: ShowFileProperties(); break;
        case kCmdDeleteImage: ConfirmAndDelete(); break;
        case kCmdRotateCW: RotateBy(90); break;
        case kCmdRotateCCW: RotateBy(270); break;
        case kCmdHelp: ShowHelpDialog(); break;
        default: break;
    }
}

// 右键菜单：逐项对齐照片查看器的上下文菜单（打开方式 / 设为桌面背景 / 打开文件位置 /
// 旋转 / 复制 / 删除 / 属性）。分组里的分隔线位置也照原版来。
void ShowContextMenu(int x, int y) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    const bool has = HasImage();
    const UINT enable = has ? MF_ENABLED : MF_GRAYED;

    // 打开方式 ▸（原版这里是系统枚举出来的"推荐程序"列表；我们自己实现同样的入口：
    // 固定给画图，再给系统的"打开方式"对话框）
    HMENU openWith = CreatePopupMenu();
    if (openWith) {
        AppendMenuW(openWith, MF_STRING | enable, kCmdOpenPaint, L"用画图编辑");
        AppendMenuW(openWith, MF_STRING | enable, kCmdChooseProgram, L"选择其它程序...");
        AppendMenuW(menu, MF_POPUP | enable, reinterpret_cast<UINT_PTR>(openWith), L"打开方式(H)");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | enable, kCmdWallpaper, L"设置为桌面背景(K)");
    AppendMenuW(menu, MF_STRING | enable, kCmdShowInFolder, L"打开文件位置(I)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | enable, kCmdRotateCW, L"向右旋转(T)");
    AppendMenuW(menu, MF_STRING | enable, kCmdRotateCCW, L"向左旋转(L)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | enable, kCmdCopyImage, L"复制(C)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | enable, kCmdDeleteImage, L"删除(D)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | enable, kCmdProperties, L"属性(R)");

    POINT pt{x, y};
    ClientToScreen(g.hwnd, &pt);
    g.menuOpen = true;
    const UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON,
                                      pt.x, pt.y, g.hwnd, nullptr);
    g.menuOpen = false;
    DestroyMenu(menu);
    Repaint();
    if (cmd) HandleMenuCommand(cmd);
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
            RotateBy(btn == static_cast<int>(ToolBtn::RotCW) ? 90 : 270);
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

int ReadIniIntIn(const wchar_t* section, const wchar_t* key, int fallback) {
    wchar_t buf[64] = {};
    const std::wstring ini = ConfigPath();
    GetPrivateProfileStringW(section, key, L"", buf, 64, ini.c_str());
    if (buf[0] == 0) return fallback;
    return _wtoi(buf);
}

// 三档的 ini 写法：auto / smooth / off（比 0/1 可读，也比数字更容易加档）
const wchar_t* AaModeToIni(AaMode mode) {
    switch (mode) {
        case AaMode::Smooth: return L"smooth";
        case AaMode::Off: return L"off";
        case AaMode::Classic: return L"classic";
        default: return L"auto";
    }
}

// 两档时代的 antialias=1/0 不再解释（无法区分"手选的关"和"旧的默认"），
// 一律回落到新的默认值"自动"——这正是这次改档想要的结果。
AaMode AaModeFromIni(const wchar_t* value) {
    if (wcscmp(value, L"smooth") == 0) return AaMode::Smooth;
    if (wcscmp(value, L"off") == 0) return AaMode::Off;
    if (wcscmp(value, L"classic") == 0) return AaMode::Classic;
    return AaMode::Auto;
}

// 视图相关偏好（[view]）：目前只有抗锯齿档位
void SavePrefs() {
    const std::wstring ini = ConfigPath();
    WritePrivateProfileStringW(L"view", L"antialias", AaModeToIni(g.aaMode), ini.c_str());
}

void LoadPrefs() {
    wchar_t buf[32] = {};
    const std::wstring ini = ConfigPath();
    GetPrivateProfileStringW(L"view", L"antialias", L"auto", buf, 32, ini.c_str());
    ApplyAaMode(AaModeFromIni(buf), false);
}

int ReadIniInt(const wchar_t* key, int fallback) {
    return ReadIniIntIn(L"window", key, fallback);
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

// 说明（2026-11-24 实测）：Win10 的系统边框由 DWM 合成，应用在 WM_NCPAINT 里画的内容
// 会被覆盖；改边框色的官方属性 DWMWA_BORDER_COLOR 只有 Win11 才有。所以这里不再尝试
// 自绘边框——要做成"整窗一色"只能彻底自绘外壳（不值得），保留系统浅灰边框。

// ---------- 手型光标（图片可拖动时张开的手 / 拖动中握住的手）----------

// 图片比画布大（任一维）才谈得上拖动；和 ClampView 用同一条口径，避免"看着能拖却没手型"
bool CanPanImage() {
    if (!HasImage()) return false;
    return EffectiveW() * g.view.scale > CanvasW() + 0.5f ||
           EffectiveH() * g.view.scale > CanvasH() + 0.5f;
}

void DestroyCursors() {
    if (g.cursorPan) { DestroyIcon(g.cursorPan); g.cursorPan = nullptr; }
    if (g.cursorGrab) { DestroyIcon(g.cursorGrab); g.cursorGrab = nullptr; }
    g.cursorDpi = 0;
}

// 光标像素尺寸由 SM_CXCURSOR 决定，随 DPI 变（100%%=32，150%%=48，200%%=64），所以要按 DPI 重建
void EnsureCursors() {
    if (g.cursorPan && g.cursorGrab && g.cursorDpi == g.dpi) return;
    DestroyCursors();
    UINT size = 32;
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        using GetMetricsForDpiFn = int(WINAPI*)(int, UINT);
        auto fn = reinterpret_cast<GetMetricsForDpiFn>(reinterpret_cast<void*>(GetProcAddress(user32, "GetSystemMetricsForDpi")));
        if (fn) {
            const int px = fn(SM_CXCURSOR, g.dpi);
            if (px > 0) size = static_cast<UINT>(px);
        }
    }
    g.cursorPan = pl::CreatePanCursor(static_cast<int>(size), false);
    g.cursorGrab = pl::CreatePanCursor(static_cast<int>(size), true);
    g.cursorDpi = g.dpi;
}

// 光标状态机：拖动中 = 握住的手；按着按钮/菜单在外壳上 = 箭头；图能拖 = 张开的手；否则箭头
void UpdateCursor() {
    if (!g.hwnd) return;
    if (g.dragging) {
        SetCursor(g.cursorGrab ? g.cursorGrab : LoadCursorW(nullptr, IDC_SIZEALL));
        return;
    }
    POINT pt{};
    GetCursorPos(&pt);
    ScreenToClient(g.hwnd, &pt);
    const bool overChrome = HitTestMenuBar(g.layout, pt.x, pt.y) >= 0 ||
                            HitTestToolbar(g.layout, pt.x, pt.y) >= 0;
    if (g.ui.pressedBtn >= 0 || g.menuOpen || overChrome || !CanPanImage()) {
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        return;
    }
    SetCursor(g.cursorPan ? g.cursorPan : LoadCursorW(nullptr, IDC_ARROW));
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE:
            g.hwnd = hwnd;
            g.pyramid.Init(hwnd);
            DragAcceptFiles(hwnd, TRUE);
            // 提权进程也能接收拖放
            ChangeWindowMessageFilterEx(hwnd, WM_DROPFILES, MSGFLT_ALLOW, nullptr);
            ChangeWindowMessageFilterEx(hwnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
            ChangeWindowMessageFilterEx(hwnd, 0x0049 /*WM_COPYGLOBALDATA*/, MSGFLT_ALLOW, nullptr);
            g.dpi = GetDpiForWindow(hwnd);
            return 0;

        // 菜单命令转发。自绘菜单走 TrackPopupMenuEx(TPM_RETURNCMD) 直接拿到命令号，
        // 所以平时不会有 WM_COMMAND 进来；但把它接上是有意义的：
        // 屏幕阅读器、AutoHotkey 一类的自动化工具、以及我们的测试都是靠 WM_COMMAND 发命令的。
        case WM_COMMAND: {
            const UINT cmd = LOWORD(wp);
            if (cmd >= kCmdOpen && cmd <= kCmdChooseProgram) {
                HandleMenuCommand(cmd);
                return 0;
            }
            break;
        }

        // 焦点或主题变化 → 重新取标题栏颜色（底栏要跟着变）
        case WM_ACTIVATE:
        case WM_NCACTIVATE:
            // 先按系统配色公式立刻定色（0 延迟），350ms 后再采样校正一次
            g.rowColor = g.theme.CaptionColor(wp != 0);
            Repaint();
            break;

        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
        case 0x0320:   // WM_DWMCOLORIZATIONCOLORCHANGED
            g.theme.Invalidate();
            g.rowColor = g.theme.CaptionColor(GetForegroundWindow() == hwnd);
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
            EnsureCursors();   // 光标按 SM_CXCURSOR 取尺寸，随 DPI 重建
            const RECT* suggested = reinterpret_cast<const RECT*>(lp);
            if (suggested) {
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left, suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            UpdateLayout();
            // 换屏后画布尺寸变了：适应模式重新适配，手动缩放模式至少要把图钳回可视区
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

        case WM_ERASEBKGND:
            return 1;

        // 后台送来一级降采样图：上传成位图，之后缩放就能直接瞬切到它
        case MipChain::kLevelReady: {
            if (!HasImage() || lp == 0) return 0;

            int level = 0;
            UINT w = 0;
            UINT h = 0;
            std::vector<BYTE> pixels;
            if (!g.pyramid.Take(level, pixels, w, h)) return 0;

            if (g.renderer.SetLevelPixels(level, std::move(pixels), w, h)) {
                ++g.pyramidLevels;
                if (gVerbose) {
                    LogTest(L"pyramid: level " + std::to_wstring(level) + L" ready " +
                            std::to_wstring(w) + L"x" + std::to_wstring(h) + L" (#" +
                            std::to_wstring(g.pyramidLevels) + L")");
                }
                Repaint();
            }
            return 0;
        }

        case WM_PAINT:
            OnPaint();
            return 0;

        case WM_TIMER:
            if (wp == kTimerTick) {
                const ULONGLONG now = NowMs();

                // 「打开方式」宿主子进程的收尾（见 LaunchOpenWithHost）
                PollOpenWithHost();

                if (g.slideshow && now - g.slideStart >= kSlideMs) {
                    g.slideStart = now;
                    StepImage(1, true);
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
            UpdateCursor();   // 缩放到"可拖动/不可拖动"的边界时，光标要立刻跟着变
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
            UpdateCursor();   // 按住即"握住的手"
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
                UpdateCursor();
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

        case WM_CONTEXTMENU: {
            if (g.menuOpen) return 0;
            int x = GET_X_LPARAM(lp);
            int y = GET_Y_LPARAM(lp);
            if (x == -1 && y == -1) {
                // 键盘唤出（菜单键 / Shift+F10）：菜单从画布中心弹出
                x = static_cast<int>(CanvasLeft() + CanvasW() * 0.5f);
                y = static_cast<int>(CanvasTop() + CanvasH() * 0.5f);
            } else {
                POINT pt{x, y};
                ScreenToClient(hwnd, &pt);
                x = pt.x;
                y = pt.y;
                // 在菜单条/工具条上右键不弹：那是外壳，和原版一样只对图片区响应
                if (HitTestMenuBar(g.layout, x, y) >= 0 || HitTestToolbar(g.layout, x, y) >= 0) return 0;
            }
            ShowContextMenu(x, y);
            return 0;
        }

        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                UpdateCursor();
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
                    RotateBy(shift ? 270 : 90);
                    return 0;

                case VK_F2:
                    RenameCurrent();
                    return 0;

                case VK_DELETE:
                    if (HasImage()) {
                        if (ctrl) {
                            DeleteCurrent();
                        } else {
                            ConfirmAndDelete();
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
            DestroyCursors();
            KillTimer(hwnd, kTimerTick);
            g.pyramid.Shutdown();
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

    // 界面离屏渲染：--uitest <图片|空> <输出.png> [宽] [高] [0窗口态|1全屏态] [DPI 缩放]
    if (argc >= 4 && _wcsicmp(argv[1], L"--uitest") == 0) {
        int cw = 1100;
        int ch = 760;
        int mode = 0;
        float uiScale = 1.0f;
        if (argc >= 6) {
            cw = _wtoi(argv[4]);
            ch = _wtoi(argv[5]);
        }
        if (argc >= 7) mode = _wtoi(argv[6]);
        if (argc >= 8) uiScale = static_cast<float>(_wtof(argv[7]));
        const int rc = RunUiTest(argv[2], argv[3], cw, ch, mode, uiScale);
        LocalFree(argv);
        g.wic.Reset();
        CoUninitialize();
        return rc;
    }

    // 「打开方式」宿主：独立进程，只负责弹系统的选择程序对话框（详见 LaunchOpenWithHost）。
    if (argc >= 3 && _wcsicmp(argv[1], L"--openwith-host") == 0) {
        static std::wstring target;
        static int exitCode = 2;
        target = argv[2];

        WNDCLASSEXW hostClass{};
        hostClass.cbSize = sizeof(hostClass);
        hostClass.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
            if (m == WM_TIMER) {
                KillTimer(h, 1);
                OPENASINFO info{};
                info.pcszFile = target.c_str();
                info.pcszClass = nullptr;
                info.oaifInFlags = OAIF_ALLOW_REGISTRATION | OAIF_EXEC;
                const HRESULT hr = SHOpenWithDialog(h, &info);
                // 用户点了取消也算"对话框成功弹出来了"，不该再退到自建菜单
                exitCode = (SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) ? 0 : 2;
                PostMessageW(h, WM_CLOSE, 0, 0);
                return 0;
            }
            if (m == WM_CLOSE) {
                DestroyWindow(h);
                return 0;
            }
            if (m == WM_DESTROY) {
                PostQuitMessage(0);
                return 0;
            }
            return DefWindowProcW(h, m, w, l);
        };
        hostClass.hInstance = inst;
        hostClass.lpszClassName = L"PhotoLiteOpenWithHost";
        RegisterClassExW(&hostClass);
        HWND host = CreateWindowExW(0, hostClass.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr,
                                    nullptr, inst, nullptr);
        if (!host) {
            LocalFree(argv);
            g.wic.Reset();
            CoUninitialize();
            return 2;
        }
        SetTimer(host, 1, 250, nullptr);
        MSG hostMsg{};
        while (GetMessageW(&hostMsg, nullptr, 0, 0) > 0) {
            TranslateMessage(&hostMsg);
            DispatchMessageW(&hostMsg);
        }
        LocalFree(argv);
        g.wic.Reset();
        CoUninitialize();
        return exitCode;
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
    g.rowColor = g.theme.CaptionColor(true);
    LoadPrefs();
    EnsureCursors();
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

    // 「打开方式」候选列表自测：--dump-openwith <图片> <输出.txt>
    // 只读注册表、不弹 UI，方便在没有桌面授权的情况下验证枚举结果。
    if (argc >= 4 && _wcsicmp(argv[1], L"--dump-openwith") == 0) {
        const std::wstring file = argv[2];
        const std::vector<OpenWithCandidate> cands = CollectOpenWithCandidates(file);
        FILE* f = nullptr;
        if (_wfopen_s(&f, argv[3], L"w, ccs=UTF-8") == 0 && f) {
            fwprintf(f, L"file=%ls\nIsUserAnAdmin=%d\ncandidates=%zu\n", file.c_str(),
                     IsUserAnAdmin() ? 1 : 0, cands.size());
            for (size_t i = 0; i < cands.size(); ++i) {
                fwprintf(f, L"  [%zu] %ls  ->  %ls\n", i + 1, cands[i].name.c_str(),
                         cands[i].command.c_str());
            }
            fclose(f);
        }
        DestroyWindow(hwnd);
        return 0;
    }

    // DPI 切换自测：--test-dpi <目标DPI> <图片>
    // 真实换屏要改系统缩放，代价大也没法自动化。这里按 OS 的契约自己投递 WM_DPICHANGED
    // （带建议矩形），覆盖 SetUiScale / UpdateLayout / 视图重钳制这一整条路径，
    // 再用 photolite-test.log 里的前后快照验证几何确实按比例变了。
    if (argc >= 4 && _wcsicmp(argv[1], L"--test-dpi") == 0) {
        gVerbose = true;
        const int targetDpi = _wtoi(argv[2]);
        OpenPath(argv[3]);
        const std::wstring before = LayoutSummary();
        const float beforeFileW = g.menuFileW;
        const UINT fromDpi = g.dpi > 0 ? g.dpi : 96;
        const float ratio = static_cast<float>(targetDpi) / static_cast<float>(fromDpi);

        RECT wr{};
        GetWindowRect(hwnd, &wr);
        RECT suggested{};
        suggested.left = wr.left;
        suggested.top = wr.top;
        suggested.right = wr.left + static_cast<LONG>(std::lround((wr.right - wr.left) * ratio));
        suggested.bottom = wr.top + static_cast<LONG>(std::lround((wr.bottom - wr.top) * ratio));

        SendMessageW(hwnd, WM_DPICHANGED, MAKELONG(targetDpi, targetDpi),
                     reinterpret_cast<LPARAM>(&suggested));
        const std::wstring after = LayoutSummary();

        LogTest(L"test-dpi " + std::to_wstring(targetDpi) + L"  before: " + before);
        LogTest(L"test-dpi " + std::to_wstring(targetDpi) + L"  after : " + after);
        LogTest(L"test-dpi " + std::to_wstring(targetDpi) + L"  menuTextW=" +
                std::to_wstring(static_cast<int>(std::lround(beforeFileW))) + L"->" +
                std::to_wstring(static_cast<int>(std::lround(g.menuFileW))) + L"  viewScale=" +
                std::to_wstring(static_cast<int>(std::lround(g.view.scale * 100.0f))) + L"%  fit=" +
                std::to_wstring(g.view.fitMode ? 1 : 0));

        // 同一个缩放下建一个重命名对话框检查它的 DPI 布局（建完即销毁，不跑模态循环）。
        // 系统不允许跨进程投递 WM_DPICHANGED，所以这条路径只能这样验证。
        RenameUi tui;
        const float dialogScale = static_cast<float>(targetDpi) / 96.0f;
        HWND dlg = CreateRenameWindow(hwnd, L"示例文件名.jpg", tui, dialogScale, 0, 0);
        if (dlg) {
            LogTest(L"test-dpi " + std::to_wstring(targetDpi) + L"  renameDialog: " +
                    RenameGeometry(dlg, tui));
            DestroyWindow(dlg);
        } else {
            LogTest(L"test-dpi " + std::to_wstring(targetDpi) + L"  renameDialog: create-failed err=" +
                    std::to_wstring(GetLastError()));
        }
        Repaint();
    }

    // --verbose：把诊断写进 photolite-test.log（正常使用不写）。
    // 任何非 - 开头的参数都当作要打开的图片/目录，位置不限于第一个。
    if (argc > 1) {
        for (int i = 1; i < argc; ++i) {
            if (_wcsicmp(argv[i], L"--verbose") == 0) {
                gVerbose = true;
            }
        }
    }

    if (argv) {
        for (int i = 1; i < argc; ++i) {
            if (argv[i][0] != L'-') {
                OpenPath(argv[i]);
                break;
            }
        }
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
