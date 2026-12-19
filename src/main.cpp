// 轻影 PhotoLite —— 主程序：窗口、输入、文件操作
#include "common.h"
#include "image.h"
#include "animation.h"
#include "cursors.h"
#include "mip.h"
#include "pixels.h"
#include "clipboard.h"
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
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <cstdio>

namespace {

const wchar_t* kClassName = L"PhotoLiteMain";
const UINT_PTR kTimerTick = 1;
const UINT kTickMs = 70;
const UINT_PTR kTimerAnim = 2;   // GIF 逐帧播放（按帧自己的延时重排）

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
    kCmdChooseProgram,   // 右键「选择其它程序…」：和菜单栏的「打开方式…」同一个系统对话框
    // 保存 / 粘贴（追加在末尾，前面这些编号是测试工具用惯的，不要动）
    kCmdSave,
    kCmdSaveAs,
    kCmdPaste,
};

struct App {
    HINSTANCE inst = nullptr;
    HWND hwnd = nullptr;
    UINT dpi = 96;

    ComPtr<IWICImagingFactory> wic;
    Renderer renderer;
    MipChain pyramid;           // 1/2^k 各级降采样图，加载后在后台一次建好

    ImageDoc doc;
    ComPtr<IWICBitmapSource> full;      // 当前显示的像素来源（静态图是解码器，动画是一张画布位图）
    int pyramidLevels = 0;      // 已上传到渲染层的级别数（诊断用）

    // 多帧 GIF
    Animation anim;
    ComPtr<IWICBitmap> animCanvas;      // 当前帧（画布尺寸）；保存 / 复制直接读它
    UINT animIndex = 0;
    bool animTimer = false;
    ULONGLONG animStart = 0;
    ULONGLONG animShownAt = 0;          // 这一帧是什么时候真正画出来的（算下一帧的到期时刻用）
    ULONGLONG animDue = 0;              // 这一帧应该在什么时候换掉（绝对时刻，用来抵消定时器粒度）

    View view;
    int rotation = 0;

    std::vector<std::wstring> files;
    int index = -1;

    // 外部修改同步（在画图等程序里保存后自动刷新）：
    // 记录当前文件加载时的 (修改时间, 大小)，定时比对，变了就重读
    std::wstring watchPath;
    ULONGLONG watchWrite = 0;        // FILETIME（100ns）
    ULONGLONG watchSize = 0;
    bool watchValid = false;
    ULONGLONG watchPollAt = 0;       // 下一次检查的绝对时刻
    bool watchPending = false;       // 已经看到变化、等文件稳定
    ULONGLONG watchPendingWrite = 0;
    ULONGLONG watchPendingSize = 0;
    int watchRetries = 0;            // 变了但一时读不出来时的连续重试次数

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
    std::wstring hintText;      // 底部一过性提示（非模态）
    ULONGLONG hintUntil = 0;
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
void ReleaseFileHandles();   // 定义在保存段落：删/改名前必须先放掉自己的解码器

// 测试用：跳过“无法回收站，是否永久删除”的确认框
bool gAutoConfirmDelete = false;
// 测试用：不做回收站尝试，直接永久删除
bool gSkipRecycle = false;
// 测试模式才写诊断日志
bool gVerbose = false;

// ---------- 基础帮助 ----------

ULONGLONG NowMs() { return GetTickCount64(); }

// 诊断日志：只在测试模式下写，平时零开销。文件放在 exe 同目录，方便和构建产物一起看。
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

// 用户转出来、但还没写进文件的那部分角度（0/90/180/270）。
// 图片在解码时已经按 EXIF 摆正过一次，所以"要保存的角度"= 当前角度 - 文件自带的角度。
int ExtraRotation() {
    if (!HasImage()) return 0;
    int extra = (g.rotation - g.doc.initialRotation) % 360;
    return (extra + 360) % 360;
}

bool HasUnsavedRotation() { return HasImage() && ExtraRotation() != 0; }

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

// 底部一过性提示：不打断操作，2.5 秒后自己消失（打不开某个文件时用它代替弹窗）
void ShowHint(const std::wstring& text) {
    g.hintText = text;
    g.hintUntil = NowMs() + 2500;
    Repaint();
}

void UpdateTitle() {
    std::wstring title = PL_APP_NAME;
    if (HasImage()) {
        title.clear();
        if (HasUnsavedRotation()) title = L"* ";   // 这个朝向还没写进文件
        title += g.doc.path.empty() ? L"剪贴板图片" : FileNameOf(g.doc.path);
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

// ---------- GIF 动画 ----------

void StopAnimation() {
    if (g.animTimer) {
        KillTimer(g.hwnd, kTimerAnim);
        g.animTimer = false;
    }
}

// 把这一帧同步进 g.animCanvas —— 保存 / 复制读的就是它；同时推给渲染层。
// 两处必须是同一份像素，否则会"看到第 8 帧、存下来第 3 帧"。
bool SyncAnimCanvas(const std::vector<BYTE>& pixels, UINT w, UINT h) {
    const UINT stride = w * 4u;
    if (!g.animCanvas) {
        g.wic->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad,
                            g.animCanvas.Put());
    }
    if (g.animCanvas) {
        WICRect rc{0, 0, static_cast<INT>(w), static_cast<INT>(h)};
        ComPtr<IWICBitmapLock> lock;
        if (SUCCEEDED(g.animCanvas->Lock(&rc, WICBitmapLockWrite, lock.Put())) && lock) {
            BYTE* dst = nullptr;
            UINT cap = 0;
            UINT lockStride = 0;
            if (SUCCEEDED(lock->GetDataPointer(&cap, &dst)) && dst &&
                SUCCEEDED(lock->GetStride(&lockStride)) && lockStride >= stride) {
                for (UINT y = 0; y < h; ++y) {
                    memcpy(dst + static_cast<size_t>(y) * lockStride,
                           pixels.data() + static_cast<size_t>(y) * stride, stride);
                }
                return true;
            }
        }
        g.animCanvas.Reset();   // 锁不上就整张重建，绝不留下"画的和存的不一样"
    }
    return SUCCEEDED(g.wic->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppPBGRA, stride,
                                                   static_cast<UINT>(pixels.size()),
                                                   const_cast<BYTE*>(pixels.data()),
                                                   g.animCanvas.Put()));
}

bool ShowAnimationFrame(UINT index) {
    std::vector<BYTE> pixels;
    if (!g.anim.RenderFrame(index, pixels)) return false;

    const UINT w = g.anim.Width();
    const UINT h = g.anim.Height();
    if (!SyncAnimCanvas(pixels, w, h)) return false;

    g.animIndex = index;
    g.full.Set(g.animCanvas.Get());
    g.renderer.SetBasePixels(std::move(pixels), w, h);
    g.animShownAt = NowMs();   // 这一帧从这一刻起算停留时间

    if (gVerbose && index > 0) {
        LogTest(L"anim: frame=" + std::to_wstring(index) + L"/" +
                std::to_wstring(g.anim.FrameCount()) + L" delay=" +
                std::to_wstring(g.anim.DelayMs(index)) + L" elapsed=" +
                std::to_wstring(NowMs() - g.animStart));
    }
    Repaint();
    return true;
}

// 下一次换帧的等待时间 = 到期时刻 - 现在。
// 到期时刻是"上一帧的到期时刻 + 这一帧的延时"，而不是"画完这一帧的时刻 + 延时"：
// SetTimer 的粒度（约 15.6ms）会让每次换帧都晚一点点，用绝对时刻累计就不会越播越慢。
void ArmAnimTimer(UINT delayMs) {
    const ULONGLONG now = NowMs();
    const ULONGLONG base = (g.animDue != 0) ? g.animDue : now;
    ULONGLONG due = base + delayMs;
    if (due <= now) due = now + delayMs;   // 落后太多（最小化过、机器卡过）就不补帧，从现在重新起算
    g.animDue = due;
    const UINT wait = (due > now) ? static_cast<UINT>(due - now) : 1u;
    SetTimer(g.hwnd, kTimerAnim, wait, nullptr);
    g.animTimer = true;
}

// 起表：先等第 0 帧自己的延时，之后每换一帧都按那一帧的延时重排
void StartAnimation() {
    StopAnimation();
    g.animIndex = 0;
    g.animStart = NowMs();
    if (!g.anim.Valid() || !HasImage() || !g.hwnd) return;
    g.animDue = g.animShownAt != 0 ? g.animShownAt : g.animStart;
    ArmAnimTimer(g.anim.DelayMs(0));
}

// 换图后立刻规划整套金字塔：从 1/2 一直到 1/2^8（受体积预算限制）。
// 之后缩放只是"换用哪一级"，不需要再计算、更不需要等待。
void SchedulePyramid() {
    if (!HasImage()) return;
    if (g.doc.path.empty()) return;   // 从剪贴板粘贴来的图没有文件可读，只用全分辨率那一级
    if (g.anim.Valid()) return;       // 动画每帧都是整张画布，逐帧建金字塔只会白烧 CPU
    g.pyramidLevels = 0;
    g.pyramid.Plan(g.doc.path, g.doc.width, g.doc.height, MipChain::kMaxPlanLevel);
}

// 交给渲染层的是"全分辨率"这一级；金字塔各级在后台陆续补上
void SetFullSourceToRenderer() {
    g.renderer.ClearLevels();
    g.renderer.SetBaseSource(g.full.Get());
}

// ---------- 外部修改同步（画图等程序保存 → 自动刷新） ----------

const UINT kWatchPollMs = 200;

struct FileStamp {
    ULONGLONG writeTime = 0;   // FILETIME（100ns）
    ULONGLONG size = 0;
    bool valid = false;
};

FileStamp ReadFileStamp(const std::wstring& path) {
    FileStamp st;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return st;
    st.valid = true;
    st.writeTime = (static_cast<ULONGLONG>(fad.ftLastWriteTime.dwHighDateTime) << 32) |
                   fad.ftLastWriteTime.dwLowDateTime;
    st.size = (static_cast<ULONGLONG>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
    return st;
}

void WatchClear() {
    g.watchPath.clear();
    g.watchWrite = 0;
    g.watchSize = 0;
    g.watchValid = false;
    g.watchPending = false;
    g.watchPendingWrite = 0;
    g.watchPendingSize = 0;
    g.watchRetries = 0;
}

void WatchSetBaseline(const std::wstring& path, const FileStamp& st) {
    g.watchPath = path;
    g.watchWrite = st.writeTime;
    g.watchSize = st.size;
    g.watchValid = st.valid;
    g.watchPending = false;
    g.watchPendingWrite = 0;
    g.watchPendingSize = 0;
    g.watchRetries = 0;
}

void ClearImage() {
    g.index = -1;
    g.files.clear();
    WatchClear();
    StopAnimation();
    g.anim.Close();
    g.animCanvas.Reset();
    g.doc = ImageDoc{};
    g.full.Reset();
    g.pyramid.Cancel();
    g.pyramidLevels = 0;
    g.renderer.ClearLevels();
    g.renderer.SetBaseSource(nullptr);
    UpdateTitle();
    Repaint();
}

bool LoadCurrent(int idx, bool keepView, bool quiet, bool silent = false) {
    if (idx < 0 || idx >= static_cast<int>(g.files.size())) return false;

    // 读之前先记下文件的时间戳/大小：读完若文件又被改了，下一拍检查会发现并再刷一次
    const FileStamp stampBefore = ReadFileStamp(g.files[idx]);

    // 先把新图完整读出来，成了再换掉屏幕上的内容 —— 中途失败不能把正在看的图弄没
    ImageDoc doc;
    ComPtr<IWICBitmapSource> pixels;
    std::wstring err;

    // GIF 先按"多帧"试一次：确实是动画就走合成路径，第 0 帧由合成本身给出，
    // 不必先整帧解码一遍再丢掉。
    Animation opening;
    const bool animated = opening.Open(g.wic.Get(), g.files[idx]);
    if (animated) {
        doc.path = g.files[idx];
        doc.exifOrientation = 1;     // GIF 没有 EXIF 方向
        doc.initialRotation = 0;
        doc.width = opening.Width();
        doc.height = opening.Height();
    } else if (!LoadImage(g.wic.Get(), g.files[idx], doc, pixels, err)) {
        if (quiet) {
            // 翻页遇到打不开的文件：底部提示一句就过去，别用模态框打断浏览。
            // 外部改动的自动重载（silent）连提示都不要：文件可能正写到一半，下一拍会再试。
            if (!silent) ShowHint(L"打不开 " + FileNameOf(g.files[idx]));
        } else {
            const std::wstring msg = L"无法打开这张图片：\n" + g.files[idx] + L"\n\n" + err;
            MessageBoxW(g.hwnd, msg.c_str(), PL_APP_NAME, MB_ICONWARNING | MB_OK);
        }
        return false;
    }

    StopAnimation();
    g.anim = std::move(opening);
    g.index = idx;
    g.doc = doc;
    g.rotation = doc.initialRotation;
    g.pyramid.Cancel();
    g.pyramidLevels = 0;

    if (g.anim.Valid()) {
        g.full.Reset();
        g.animCanvas.Reset();
        g.renderer.ClearLevels();
        g.renderer.SetBaseSource(nullptr);
        if (!ShowAnimationFrame(0)) {
            ShowHint(L"这段动画放不出来：" + FileNameOf(g.files[idx]));
        }
    } else {
        g.anim.Close();
        g.animCanvas.Reset();
        g.full.Set(pixels.Get());
        SetFullSourceToRenderer();
    }

    if (keepView) {
        ClampView();
        MarkViewChanged();
    } else {
        LayoutFit();
    }
    SchedulePyramid();
    StartAnimation();
    UpdateTitle();
    Repaint();
    WatchSetBaseline(g.files[idx], stampBefore);
    return true;
}

// 定时检查当前文件有没有被别的程序（画图等）改过；变了就在写入稳定后重读。
// 只改显示，不改文件；读失败（正写到一半 / 暂时被占用）不弹提示，下一拍再试。
// 连续约 5 秒仍读不出来就放弃这一轮，等下一次时间戳变化再触发。
void PollExternalChange() {
    if (g.doc.path.empty()) return;
    if (g.watchPath != g.doc.path) {
        // 兜底：正常加载成功时都会记基线，这里只把现状记下来，不强行重载
        WatchSetBaseline(g.doc.path, ReadFileStamp(g.doc.path));
        return;
    }
    const FileStamp now = ReadFileStamp(g.doc.path);
    if (!now.valid) return;   // 文件暂时不在（正在被替换 / 删除）：保留当前画面
    const bool changed = !g.watchValid || now.writeTime != g.watchWrite || now.size != g.watchSize;
    if (!changed) {
        g.watchPending = false;
        g.watchRetries = 0;
        return;
    }

    // 第一次看到新时间戳：先等一拍，确认写入已经稳定（别读到半个文件）
    if (!g.watchPending || now.writeTime != g.watchPendingWrite || now.size != g.watchPendingSize) {
        g.watchPending = true;
        g.watchPendingWrite = now.writeTime;
        g.watchPendingSize = now.size;
        g.watchRetries = 0;
        return;
    }

    const UINT oldW = g.doc.width;
    const UINT oldH = g.doc.height;
    const bool wasFit = g.view.fitMode;
    const std::wstring path = g.doc.path;
    if (LoadCurrent(g.index, true, true, true)) {
        if (wasFit) LayoutFit();
        if (gVerbose) {
            LogTest(L"external: reloaded " + g.doc.path + L"  " + std::to_wstring(oldW) + L"x" +
                    std::to_wstring(oldH) + L" -> " + std::to_wstring(g.doc.width) + L"x" +
                    std::to_wstring(g.doc.height));
        }
        return;
    }

    ++g.watchRetries;
    if (g.watchRetries >= 25) {   // 约 5 秒还读不出来：不再反复试，等下一次变化
        WatchSetBaseline(path, now);
        if (gVerbose) LogTest(L"external: gave up " + path);
        ShowHint(L"文件已被修改，但读不出新内容");
    }
}

bool StepImage(int delta, bool wrap) {
    const int n = static_cast<int>(g.files.size());
    if (n == 0 || g.index < 0) return false;
    if (g.slideshow) g.slideStart = NowMs();   // 手动翻页后重新计时
    for (int step = 1; step <= n; ++step) {
        int ni = g.index + delta * step;
        if (wrap) {
            ni %= n;
            if (ni < 0) ni += n;
        } else {
            if (ni < 0 || ni >= n) return false;
        }
        if (ni == g.index) return false;
        if (LoadCurrent(ni, false, true)) return true;   // 翻页时打不开就跳过，只用提示条
    }
    return false;
}

void OpenPath(const std::wstring& rawPath) {
    if (rawPath.empty()) return;
    // 统一成绝对路径：标题、重命名、删除、壁纸、「打开方式」都直接用它，不必各自再转一次。
    wchar_t full[MAX_PATH * 4];
    const DWORD fullLen = GetFullPathNameW(rawPath.c_str(), MAX_PATH * 4, full, nullptr);
    std::wstring path = (fullLen > 0 && fullLen < MAX_PATH * 4) ? std::wstring(full, fullLen) : rawPath;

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

// 送到回收站：IFileOperation + FOFX_RECYCLEONDELETE，这是回收站的现代接口
// （本进程内完成；老式 SHFileOperation 会另起 shell 线程并弹"你需要权限"）。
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
    if (g.doc.path.empty()) return;   // 剪贴板来的图没有文件可删
    if (g.index < 0 || g.index >= static_cast<int>(g.files.size())) return;

    const std::wstring path = g.files[g.index];

    // 正在显示的图片持有文件句柄：解码器（含动画那一份）和后台金字塔的解码器都要先放掉
    ReleaseFileHandles();

    bool removedOk = gSkipRecycle ? false : RecycleFile(path);
    if (!removedOk && !gAutoConfirmDelete) {
        const int answer = MessageBoxW(
            g.hwnd,
            L"无法把这个文件移到回收站。\n\n"
            L"常见原因：文件在网络位置或可移动磁盘上、或回收站被关闭。\n\n"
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
    if (g.doc.path.empty()) return;   // 剪贴板来的图没有文件名可改
    if (g.index < 0) return;
    const std::wstring oldPath = g.files[g.index];
    const std::wstring oldName = FileNameOf(oldPath);

    std::wstring newName;
    if (!PromptRename(g.hwnd, oldName, newName)) return;
    if (newName == oldName) return;

    const std::wstring dir = DirNameOf(oldPath);
    const std::wstring newPath = dir.empty() ? newName : (dir + L"\\" + newName);

    // 同样要先放掉文件句柄（解码器 + 后台金字塔的解码器），否则改名会失败
    ReleaseFileHandles();

    if (!MoveFileW(oldPath.c_str(), newPath.c_str())) {
        const DWORD e = GetLastError();
        // 失败原因写进日志：err=32 是文件被占用，err=5 是权限/被安全软件拦住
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

    if (!g.hintText.empty() && NowMs() < g.hintUntil) {
        const RECT c = CanvasRect();
        g.renderer.DrawToast(g.hintText, static_cast<float>(c.right), static_cast<float>(c.bottom));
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

    UINT w = g.doc.width;
    UINT h = g.doc.height;
    const UINT srcStride = w * 4;
    const UINT imageBytes = srcStride * h;

    std::vector<BYTE> pixels(imageBytes);
    if (FAILED(straight->CopyPixels(nullptr, srcStride, imageBytes, pixels.data()))) return false;

    // 复制的应该是"看到的朝向"，而不是文件里躺着的那一版
    if (g.rotation != 0) {
        std::vector<BYTE> rotated;
        UINT rw = 0;
        UINT rh = 0;
        if (!RotatePixels(pixels, w, h, g.rotation, rotated, rw, rh)) return false;
        pixels.swap(rotated);
        w = rw;
        h = rh;
    }

    const UINT stride = w * 4;
    const UINT outBytes = stride * h;
    const UINT headerBytes = sizeof(BITMAPINFOHEADER);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, headerBytes + outBytes);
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
    bih->biSizeImage = outBytes;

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
    MessageBoxW(g.hwnd, text.c_str(), PL_APP_NAME, MB_ICONWARNING | MB_OK);
}

// 「打开方式」：交给系统的选择器。SHOpenWithDialog 要绝对路径，OpenPath 已经保证这一点。
void ShowSystemOpenWithDialog() {
    if (!HasImage()) return;

    OPENASINFO info{};
    info.pcszFile = g.doc.path.c_str();
    info.pcszClass = nullptr;
    info.oaifInFlags = OAIF_ALLOW_REGISTRATION | OAIF_EXEC;

    const HRESULT hr = SHOpenWithDialog(g.hwnd, &info);
    if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        ReportShellFailure(L"打开系统“打开方式”对话框", static_cast<unsigned long>(hr));
    }
}

// 用指定的程序打开当前图片（右键「用画图编辑」走这里）。
void OpenCurrentWith(const wchar_t* app) {
    if (!HasImage() || !app) return;

    const std::wstring quoted = L"\"" + g.doc.path + L"\"";
    const HINSTANCE rc = ShellExecuteW(g.hwnd, L"open", app, quoted.c_str(), nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(rc) > 32) return;
    ReportShellFailure(L"启动目标程序", static_cast<unsigned long>(reinterpret_cast<INT_PTR>(rc)));
}

void ShowHelpDialog() {
    MessageBoxW(g.hwnd,
                L"轻影 PhotoLite —— 轻量看图\n\n"
                L"滚轮：以光标为中心缩放\n"
                L"左键拖动：平移\n"
                L"双击：在「适应窗口」和「实际大小」之间切换\n"
                L"R / Shift+R：顺时针 / 逆时针旋转\n"
                L"← →：上一张 / 下一张\n"
                L"F11：全屏　空格 / F5：进入或退出幻灯片　F2：重命名　Delete：删除\n"
                L"幻灯片中：← → 翻页，空格 / Esc 退出（别的键不会打断放映）\n"
                L"Ctrl+O：打开文件　Ctrl+C：复制图片　Ctrl+V：粘贴剪贴板里的图片\n"
                L"Ctrl+S：保存（把转过的朝向写进文件，尽量不重新编码）\n"
                L"Ctrl+Shift+S：另存为\n\n"
                L"把图片或文件夹直接拖进窗口也可以打开。\n\n"
                L"作者：Zihe Liu（GitHub @buggist）\n"
                L"MIT 许可：可自由使用、修改与再分发（保留版权声明即可）\n"
                L"项目名与图标不随代码许可一并授予（见 TRADEMARK.md）",
                L"轻影 帮助", MB_ICONINFORMATION | MB_OK);
}

// 抗锯齿四档的唯一入口：菜单、启动读配置都走这里，保证"渲染器 / ini / 重绘"三处一致。
void ApplyAaMode(AaMode mode, bool save) {
    g.aaMode = mode;
    g.renderer.SetAaMode(mode);
    if (save) SavePrefs();
    Repaint();
}

// 旋转只改"显示的朝向"，不写回文件。要写回去用「保存」—— 这样反复转到满意为止，
// 文件只被写一次，不会出现原版照片查看器那种"转一次损一次"的问题。
void RotateBy(int degrees) {
    if (!HasImage()) return;
    g.rotation = (g.rotation + degrees) % 360;
    if (g.view.fitMode) {
        LayoutFit();
    } else {
        ClampView();
        MarkViewChanged();
    }
    UpdateTitle();   // 标题上的 * 表示"这个朝向还没写进文件"
    Repaint();
}

// ---------- 保存 / 另存为 / 粘贴 ----------

// 放掉我们自己对文件的占用：静态图解码器（g.full）、动画解码器、后台金字塔的解码器、
// 渲染层里的位图。写文件、替换文件、删文件、改名之前必须调用，否则会被自己的句柄挡住。
void ReleaseFileHandles() {
    StopAnimation();
    g.anim.Close();
    g.animCanvas.Reset();
    g.full.Reset();
    g.pyramid.CancelAndWait();
    g.pyramidLevels = 0;
    g.renderer.ClearLevels();
    g.renderer.SetBaseSource(nullptr);
}

// 重新按文件解码（保存之后调用：显示不变，但 g.rotation 归零、标题的 * 消失）
void ReloadCurrent() {
    if (g.index >= 0 && g.index < static_cast<int>(g.files.size())) {
        LoadCurrent(g.index, true, true);
    } else {
        UpdateTitle();
        Repaint();
    }
}

// 只能重编码时的保存：先把像素读进内存（之后要放掉文件句柄才能写），旋转，编码写回。
bool ReencodeSave(const std::wstring& path) {
    std::vector<BYTE> pixels;
    if (!ReadAllPixels(g.wic.Get(), g.full.Get(), g.doc.width, g.doc.height, pixels)) {
        MessageBoxW(g.hwnd, L"读不出这张图的像素，没法保存。", PL_APP_NAME, MB_ICONWARNING | MB_OK);
        return false;
    }

    std::vector<BYTE> rotated;
    UINT rw = 0;
    UINT rh = 0;
    if (!RotatePixels(pixels, g.doc.width, g.doc.height, g.rotation, rotated, rw, rh)) {
        MessageBoxW(g.hwnd, L"旋转这一步算不出来（角度不是 90 的整数倍？）。", PL_APP_NAME,
                    MB_ICONWARNING | MB_OK);
        return false;
    }

    ReleaseFileHandles();
    std::wstring err;
    const bool ok = EncodePixelsToFile(g.wic.Get(), path, rotated, rw, rh, err);
    ReloadCurrent();   // 不管成功没成功，都要把画面恢复出来
    if (!ok) {
        MessageBoxW(g.hwnd, (L"保存失败：\n" + err).c_str(), PL_APP_NAME, MB_ICONWARNING | MB_OK);
    }
    return ok;
}

// 保存：把当前朝向写进原文件。
// 优先"零重编码"—— JPEG/TIFF 只改 EXIF 方向标签，像素一个字节都不动；
// 做不到时才真的把像素转过来重新编码一次。
void SaveImageAs();   // 定义在下面（没有原文件的图，保存就等于另存为）

void SaveImage() {
    if (!HasImage()) return;

    if (g.doc.path.empty()) {   // 剪贴板来的图没有原文件 → 等于另存为
        SaveImageAs();
        return;
    }
    if (!HasUnsavedRotation()) return;   // 已经是文件里的朝向，没什么可存

    const std::wstring path = g.doc.path;
    const int extra = ExtraRotation();

    // ---- 无损路径 ----
    // tag=0 表示"文件里没有方向标签"，等价于正立（1）—— 这时是"插入一个最小 EXIF 段"。
    // 只有在能带 EXIF 的格式上才试，免得对 PNG 白做一次写入尝试。
    const int tagNow = ReadExifOrientation(path);
    const int shownNow = (tagNow == 0) ? 0 : RotationOfExifOrientation(tagNow);
    if (CanHoldExif(path) && shownNow >= 0) {
        const int wantTag = ExifOrientationOfRotation((shownNow + extra) % 360);
        if (wantTag > 0) {
            const bool hadPixels = HasImage();
            ReleaseFileHandles();
            std::wstring err;
            const ExifWriteResult result = WriteExifOrientation(path, wantTag, err);
            if (result == ExifWriteResult::Patched || result == ExifWriteResult::Inserted) {
                ReloadCurrent();   // 按新标签重新解码：看到的画面不变，* 消失
                return;
            }
            if (hadPixels) ReloadCurrent();
            if (result == ExifWriteResult::Failed) {
                MessageBoxW(g.hwnd, (L"保存失败：\n" + err).c_str(), PL_APP_NAME,
                            MB_ICONWARNING | MB_OK);
                return;
            }
            // Unsupported：交给下面的重编码路径
        }
    }

    // ---- 重编码路径（只有 PNG/BMP/JPEG/TIFF 能原地重写）----
    if (!CanEncodeExtension(path)) {
        MessageBoxW(g.hwnd,
                    L"这个格式没法就地保存成转正的样子。\n\n"
                    L"用「另存为」存成 PNG 或 JPEG 即可（PNG 完全无损，JPEG 会重新编码一次）。",
                    PL_APP_NAME, MB_ICONINFORMATION | MB_OK);
        return;
    }
    ReencodeSave(path);
}

// 另存为：把"当前看到的样子"写成一个新文件（像素真的转过来，任何看图工具都认）。
void SaveImageAs() {
    if (!HasImage()) return;

    const bool pasted = g.doc.path.empty();
    std::wstring suggested = pasted ? std::wstring(L"剪贴板图片.png") : FileNameOf(g.doc.path);

    wchar_t fileBuf[MAX_PATH * 2] = {};
    wcsncpy(fileBuf, suggested.c_str(), MAX_PATH * 2 - 1);

    const wchar_t* filters =
        L"PNG 图片 (*.png)\0*.png\0"
        L"JPEG 图片 (*.jpg)\0*.jpg;*.jpeg\0"
        L"BMP 图片 (*.bmp)\0*.bmp\0"
        L"TIFF 图片 (*.tif)\0*.tif;*.tiff\0";

    // 按当前格式选默认过滤器：能写的照搬，写不了的（GIF / WebP / HEIC…）默认 PNG。
    // 建议文件名也跟着换扩展名，否则用户一按"保存"就会被"这个扩展名写不了"挡回来。
    const int dot = static_cast<int>(suggested.find_last_of(L'.'));
    std::wstring ext = dot >= 0 ? suggested.substr(dot) : std::wstring();
    for (wchar_t& c : ext) c = static_cast<wchar_t>(towlower(c));
    DWORD filterIndex = 1;
    if (ext == L".jpg" || ext == L".jpeg" || ext == L".jpe" || ext == L".jfif") {
        filterIndex = 2;
    } else if (ext == L".bmp" || ext == L".dib") {
        filterIndex = 3;
    } else if (ext == L".tif" || ext == L".tiff") {
        filterIndex = 4;
    } else if (!CanEncodeExtension(ext)) {
        filterIndex = 1;
        ext = L".png";
        std::wstring name = fileBuf;
        const size_t lastDot = name.find_last_of(L'.');
        const size_t lastSep = name.find_last_of(L"\\/");
        if (lastDot != std::wstring::npos && (lastSep == std::wstring::npos || lastDot > lastSep)) {
            name.resize(lastDot);
        }
        name += L".png";
        wcsncpy(fileBuf, name.c_str(), MAX_PATH * 2 - 1);
    }

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g.hwnd;
    ofn.lpstrFilter = filters;
    ofn.nFilterIndex = filterIndex;
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrDefExt = ext.empty() ? L"png" : ext.c_str() + 1;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return;

    std::wstring out = fileBuf;
    if (!CanEncodeExtension(out)) {   // 用户手输了不支持的扩展名
        MessageBoxW(g.hwnd,
                    L"只能存成 PNG / JPEG / BMP / TIFF。\n\n"
                    L"PNG 是无损的，推荐用它。",
                    PL_APP_NAME, MB_ICONINFORMATION | MB_OK);
        return;
    }

    std::vector<BYTE> pixels;
    if (!ReadAllPixels(g.wic.Get(), g.full.Get(), g.doc.width, g.doc.height, pixels)) {
        MessageBoxW(g.hwnd, L"读不出这张图的像素，没法另存。", PL_APP_NAME, MB_ICONWARNING | MB_OK);
        return;
    }
    std::vector<BYTE> rotated;
    UINT rw = 0;
    UINT rh = 0;
    if (!RotatePixels(pixels, g.doc.width, g.doc.height, g.rotation, rotated, rw, rh)) {
        MessageBoxW(g.hwnd, L"旋转这一步算不出来。", PL_APP_NAME, MB_ICONWARNING | MB_OK);
        return;
    }

    std::wstring err;
    if (!EncodePixelsToFile(g.wic.Get(), out, rotated, rw, rh, err)) {
        MessageBoxW(g.hwnd, (L"另存为失败：\n" + err).c_str(), PL_APP_NAME, MB_ICONWARNING | MB_OK);
        return;
    }

    // 粘贴来的图：存好之后就直接把它当成正常文件打开（标题、保存、翻页都恢复正常）
    if (pasted) OpenPath(out);
}

// 粘贴：剪贴板里是图片就当场显示；是"复制的图片文件"就直接打开那个文件。
void PasteFromClipboard() {
    const std::wstring copiedFile = ClipboardImageFilePath();
    if (!copiedFile.empty()) {
        OpenPath(copiedFile);
        return;
    }

    if (!ClipboardHasImage()) {
        MessageBoxW(g.hwnd, L"剪贴板里没有图片。", PL_APP_NAME, MB_ICONINFORMATION | MB_OK);
        return;
    }

    ImageDoc doc;
    ComPtr<IWICFormatConverter> pixels;
    std::wstring err;
    if (!LoadClipboardImage(g.wic.Get(), doc, pixels, err)) {
        MessageBoxW(g.hwnd, (L"粘贴失败：\n" + err).c_str(), PL_APP_NAME, MB_ICONWARNING | MB_OK);
        return;
    }

    // 剪贴板图片没有对应的文件：清空文件列表，标题显示"剪贴板图片"，保存走另存为
    StopAnimation();
    g.anim.Close();
    g.animCanvas.Reset();
    WatchClear();
    g.files.clear();
    g.index = -1;
    g.doc = doc;
    g.full.Set(pixels.Get());
    g.rotation = 0;
    g.pyramid.Cancel();
    g.pyramidLevels = 0;
    SetFullSourceToRenderer();
    LayoutFit();
    UpdateTitle();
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
void SetAsWallpaper() {
    if (!HasImage() || g.doc.path.empty()) return;

    SetLastError(0);
    if (SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, const_cast<wchar_t*>(g.doc.path.c_str()),
                              SPIF_UPDATEINIFILE | SPIF_SENDWININICHANGE)) {
        return;
    }
    ReportShellFailure(L"设置为桌面背景", GetLastError());
}

// 打开文件位置：让资源管理器定位到这张图并选中它。
void ShowInFolder() {
    if (!HasImage() || g.doc.path.empty()) return;

    PIDLIST_ABSOLUTE pidl = nullptr;
    HRESULT hr = SHParseDisplayName(g.doc.path.c_str(), nullptr, &pidl, 0, nullptr);
    if (SUCCEEDED(hr) && pidl) {
        hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        CoTaskMemFree(pidl);
    }
    if (FAILED(hr)) ReportShellFailure(L"打开文件位置", static_cast<unsigned long>(hr));
}

// 属性：调系统自己的文件属性对话框（和原版点"属性"弹出来的是同一个）
void ShowFileProperties() {
    if (!HasImage() || g.doc.path.empty()) return;
    if (!SHObjectProperties(g.hwnd, SHOP_FILEPATH, g.doc.path.c_str(), nullptr)) {
        MessageBoxW(g.hwnd, L"没能打开文件属性。", PL_APP_NAME, MB_ICONWARNING | MB_OK);
    }
}
// ---------------------------------------------------------------------------
// 菜单栏展开期间的"横向滑动换菜单"（和 Windows 原生程序一致）
//
// 自绘菜单栏没法靠系统实现这件事，所以自己来：菜单展开时鼠标滑到另一项就把当前菜单取消、
// 立刻在同一位置展开新菜单。两条触发路径，都只做"记下目标 + 取消当前菜单"：
//   - WH_MSGFILTER 钩子（code == MSGF_MENU）：事件驱动，跟手；
//   - 定时器兜底：万一某条路径上钩子没被调用。
// ---------------------------------------------------------------------------
int g_menuOpenItem = -1;    // 当前展开的是菜单栏第几项（-1 = 没有）
int g_menuSwitchTo = -1;    // 展开期间滑到了哪一项（-1 = 没滑走）
HHOOK g_menuHook = nullptr;

void ConsiderMenuSwitch() {
    if (g_menuOpenItem < 0 || g_menuSwitchTo >= 0) return;
    POINT pt{};
    if (!GetCursorPos(&pt)) return;
    POINT client = pt;
    if (!ScreenToClient(g.hwnd, &client)) return;
    const int hit = HitTestMenuBar(g.layout, client.x, client.y);
    if (hit >= 0 && hit != g_menuOpenItem) {
        g_menuSwitchTo = hit;
        PostMessageW(g.hwnd, WM_CANCELMODE, 0, 0);   // 让 TrackPopupMenuEx 立刻收摊
    }
}

LRESULT CALLBACK MenuMessageFilter(int code, WPARAM wp, LPARAM lp) {
    if (code == MSGF_MENU) {
        MSG* msg = reinterpret_cast<MSG*>(lp);
        if (msg && (msg->message == WM_MOUSEMOVE || msg->message == WM_LBUTTONUP)) {
            ConsiderMenuSwitch();
        }
    }
    return CallNextHookEx(g_menuHook, code, wp, lp);
}

UINT ShowPopupMenu(int which) {    HMENU menu = CreatePopupMenu();
    if (!menu) return 0;

    if (which == 0) {
        const bool has = HasImage();
        AppendMenuW(menu, MF_STRING, kCmdOpen, L"打开(O)...\tCtrl+O");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        // 保存：把旋转过的朝向写进文件（能只改 EXIF 标签就不重新编码）
        AppendMenuW(menu, MF_STRING | (has ? MF_ENABLED : MF_GRAYED), kCmdSave,
                    L"保存(S)\tCtrl+S");
        AppendMenuW(menu, MF_STRING | (has ? MF_ENABLED : MF_GRAYED), kCmdSaveAs,
                    L"另存为(A)...\tCtrl+Shift+S");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (has ? MF_ENABLED : MF_GRAYED), kCmdCopyImage,
                    L"复制图片(C)\tCtrl+C");
        AppendMenuW(menu,
                    MF_STRING | ((ClipboardHasImage() || !ClipboardImageFilePath().empty())
                                     ? MF_ENABLED
                                     : MF_GRAYED),
                    kCmdPaste, L"粘贴(P)\tCtrl+V");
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
    g_menuOpenItem = which;
    g_menuSwitchTo = -1;
    g_menuHook = SetWindowsHookExW(WH_MSGFILTER, MenuMessageFilter, nullptr, GetCurrentThreadId());
    const UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON,
                                      pt.x, pt.y, g.hwnd, nullptr);
    if (g_menuHook) {
        UnhookWindowsHookEx(g_menuHook);
        g_menuHook = nullptr;
    }
    g_menuOpenItem = -1;
    g.menuOpen = false;
    DestroyMenu(menu);
    Repaint();

    // 展开期间鼠标滑到了别的菜单项：换那一项接着展开（和原生程序一样，不需要二次点击）
    if (cmd == 0 && g_menuSwitchTo >= 0) {
        const int next = g_menuSwitchTo;
        g_menuSwitchTo = -1;
        return ShowPopupMenu(next);
    }
    g_menuSwitchTo = -1;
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
        case kCmdOpenPaint: OpenCurrentWith(L"mspaint.exe"); break;
        case kCmdOpenWith:
        case kCmdChooseProgram: ShowSystemOpenWithDialog(); break;
        case kCmdSave: SaveImage(); break;
        case kCmdSaveAs: SaveImageAs(); break;
        case kCmdPaste: PasteFromClipboard(); break;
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
    // 这一组直接操作"文件"：从剪贴板粘贴来的图没有文件，就灰掉
    const bool hasFile = has && !g.doc.path.empty();
    const UINT fileEnable = hasFile ? MF_ENABLED : MF_GRAYED;

    // 打开方式 ▸（原版这里是系统枚举出来的"推荐程序"列表；两项都交给系统：
    // 「用画图编辑」由 ShellExecute 解析，另一项弹系统的「打开方式」对话框）
    HMENU openWith = CreatePopupMenu();
    if (openWith) {
        AppendMenuW(openWith, MF_STRING | enable, kCmdOpenPaint, L"用画图编辑");
        AppendMenuW(openWith, MF_STRING | enable, kCmdChooseProgram, L"选择其它程序...");
        AppendMenuW(menu, MF_POPUP | enable, reinterpret_cast<UINT_PTR>(openWith), L"打开方式(H)");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | fileEnable, kCmdWallpaper, L"设置为桌面背景(K)");
    AppendMenuW(menu, MF_STRING | fileEnable, kCmdShowInFolder, L"打开文件位置(I)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | enable, kCmdRotateCW, L"向右旋转(T)");
    AppendMenuW(menu, MF_STRING | enable, kCmdRotateCCW, L"向左旋转(L)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | enable, kCmdCopyImage, L"复制(C)");
    AppendMenuW(menu,
                MF_STRING | ((ClipboardHasImage() || !ClipboardImageFilePath().empty())
                                 ? MF_ENABLED
                                 : MF_GRAYED),
                kCmdPaste, L"粘贴(P)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | fileEnable, kCmdDeleteImage, L"删除(D)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | fileEnable, kCmdProperties, L"属性(R)");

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

// 幻灯片开/关的唯一入口：状态、计时、布局、视图一次改完。
// 以前"按键退出"的分支直接改 g.slideshow，没重算布局，于是底部工具条停在
// 幻灯片时的几何上（固定行高没了 → 工具条正好卡在窗口下边缘，露一半）。
void SetSlideshow(bool on) {
    if (on && !HasImage()) return;
    if (g.slideshow == on) return;
    g.slideshow = on;
    g.slideStart = NowMs();
    g.ui.hoverBtn = -1;
    g.ui.pressedBtn = -1;
    g.ui.tipBtn = -1;
    g.titleDirty = true;
    UpdateLayout();
    if (g.view.fitMode) {
        LayoutFit();
    } else {
        ClampView();
        MarkViewChanged();
    }
    Repaint();
}

void ToggleSlideshow() { SetSlideshow(!g.slideshow); }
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
            // UIPI 默认会挡掉比本进程更低完整性级别的窗口发来的消息；
            // 放行这三个，拖放才不会被"谁发的"卡住（例如以管理员身份运行时）。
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
            if (cmd >= kCmdOpen && cmd <= kCmdPaste) {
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
            if (wp == kTimerAnim) {
                if (!g.anim.Valid() || !HasImage()) {
                    StopAnimation();
                    return 0;
                }
                // 最小化 / 藏在后面时不解码：看不见的动画只是白烧 CPU
                if (IsIconic(hwnd) || !IsWindowVisible(hwnd)) {
                    g.animDue = NowMs();   // 恢复显示后从"现在"重新计时，别一口气补帧
                    SetTimer(hwnd, kTimerAnim, 500, nullptr);
                    return 0;
                }
                const UINT count = g.anim.FrameCount();
                const UINT next = (g.animIndex + 1) % count;
                ShowAnimationFrame(next);
                ArmAnimTimer(g.anim.DelayMs(next));
                return 0;
            }
            if (wp == kTimerTick) {
                const ULONGLONG now = NowMs();

                if (g.menuOpen && g_menuOpenItem >= 0) ConsiderMenuSwitch();

                if (!g.hintText.empty() && now >= g.hintUntil) {
                    g.hintText.clear();
                    Repaint();
                }

                if (g.slideshow && now - g.slideStart >= kSlideMs) {
                    g.slideStart = now;
                    StepImage(1, true);
                }

                // 画图等程序保存后自动刷新：每 200ms 看一眼当前文件的时间戳/大小
                if (now >= g.watchPollAt) {
                    g.watchPollAt = now + kWatchPollMs;
                    PollExternalChange();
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

            // 幻灯片里的键盘：翻页键不再退出放映（原版照片查看器就是这样），
            // 只有 空格 / Esc / F5 退出；其它键（例如截图键）什么都不做，
            // 免得"按了别的键 → 退出 → 布局没跟上"这种半截状态。
            if (g.slideshow) {
                switch (wp) {
                    case VK_SPACE:
                    case VK_ESCAPE:
                    case VK_F5:
                        SetSlideshow(false);
                        return 0;
                    case VK_LEFT:
                    case VK_PRIOR:
                        StepImage(-1, false);
                        return 0;
                    case VK_RIGHT:
                    case VK_NEXT:
                        StepImage(1, false);
                        return 0;
                    case VK_HOME:
                        LoadCurrent(0, false, false);
                        return 0;
                    case VK_END:
                        if (!g.files.empty()) {
                            LoadCurrent(static_cast<int>(g.files.size()) - 1, false, false);
                        }
                        return 0;
                    case VK_F11:
                        ToggleFullscreen();
                        return 0;
                    default:
                        return 0;
                }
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
                case VK_NEXT:
                    StepImage(1, false);
                    return 0;

                case VK_SPACE:
                    ToggleSlideshow();   // 和原版一致：空格 = 进入 / 退出幻灯片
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

                case 'S':
                    if (ctrl) {
                        if (shift) {
                            SaveImageAs();
                        } else {
                            SaveImage();
                        }
                    }
                    return 0;

                case 'V':
                    if (ctrl) PasteFromClipboard();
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
            StopAnimation();
            g.anim.Close();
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

    // 界面离屏渲染：--uitest <图片|空> <输出.png> [宽] [高] [0窗口态|1全屏态|3幻灯片] [DPI 缩放] [notip]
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
        // 第 9 个参数 notip：不画悬停提示，只为了截出干净的界面图（自检默认仍然会画）
        const bool showTip = !(argc >= 9 && _wcsicmp(argv[8], L"notip") == 0);
        const int rc = RunUiTest(argv[2], argv[3], cw, ch, mode, uiScale, showTip);
        LocalFree(argv);
        g.wic.Reset();
        CoUninitialize();
        return rc;
    }

    // GIF 动画自检：--test-gif <文件.gif> <报告.txt>
    if (argc >= 4 && _wcsicmp(argv[1], L"--test-gif") == 0) {
        const int rc = RunGifTest(argv[2], argv[3]);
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
