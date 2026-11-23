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

const ULONGLONG kOverlayIdleMs = 2200;   // 鼠标静止多久后叠加层开始淡出
const ULONGLONG kMipIdleMs = 180;        // 缩放停手多久后生成高质量降采样图
const int kSlideMs = 4000;

const float kMinScale = 0.02f;
const float kMaxScale = 32.0f;

const int kIconId = 101;

struct App {
    HINSTANCE inst = nullptr;
    HWND hwnd = nullptr;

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

    ULONGLONG lastInput = 0;
    ULONGLONG lastViewChange = 0;
    float overlayAlpha = 1.0f;
    bool trackingLeave = false;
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

float ClientW() {
    RECT rc;
    GetClientRect(g.hwnd, &rc);
    return static_cast<float>(rc.right - rc.left);
}
float ClientH() {
    RECT rc;
    GetClientRect(g.hwnd, &rc);
    return static_cast<float>(rc.bottom - rc.top);
}

void UpdateTitle() {
    std::wstring title = PL_APP_NAME;
    if (HasImage() && !g.doc.path.empty()) {
        title += L" — ";
        title += FileNameOf(g.doc.path);
        title += L"  (";
        title += std::to_wstring(g.index + 1);
        title += L"/";
        title += std::to_wstring(g.files.size());
        title += L")";
    }
    SetWindowTextW(g.hwnd, title.c_str());
}

void ClampView() {
    if (!HasImage()) return;
    const float cw = ClientW();
    const float ch = ClientH();
    const float iw = EffectiveW() * g.view.scale;
    const float ih = EffectiveH() * g.view.scale;

    if (iw <= cw) {
        g.view.tx = (cw - iw) * 0.5f;
    } else {
        if (g.view.tx > 0.0f) g.view.tx = 0.0f;
        if (g.view.tx < cw - iw) g.view.tx = cw - iw;
    }
    if (ih <= ch) {
        g.view.ty = (ch - ih) * 0.5f;
    } else {
        if (g.view.ty > 0.0f) g.view.ty = 0.0f;
        if (g.view.ty < ch - ih) g.view.ty = ch - ih;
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
    UpdateWantMip();
    Repaint();
}

void LayoutFit() {
    if (!HasImage()) return;
    const float cw = ClientW();
    const float ch = ClientH();
    const float iw = EffectiveW();
    const float ih = EffectiveH();
    if (cw <= 0.0f || ch <= 0.0f || iw <= 0.0f || ih <= 0.0f) return;

    float s = std::min(cw / iw, ch / ih);
    if (s > 1.0f) s = 1.0f;   // 小图不放大，和原版一致
    g.view.scale = s;
    g.view.tx = (cw - iw * s) * 0.5f;
    g.view.ty = (ch - ih * s) * 0.5f;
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

void ZoomCenter(float factor) { ZoomAt(ClientW() * 0.5f, ClientH() * 0.5f, factor); }

void SetZoomAbsolute(float scale) {
    if (!HasImage()) return;
    if (scale <= 0.0f) return;
    const float cx = ClientW() * 0.5f;
    const float cy = ClientH() * 0.5f;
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
    if (g.view.fitMode) {
        LayoutFit();
    } else {
        ClampView();
        MarkViewChanged();
    }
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

float OverlayTarget() {
    if (!HasImage()) return 1.0f;
    if (g.slideshow) return 0.0f;
    if (g.dragging) return 1.0f;
    if (NowMs() - g.lastInput < kOverlayIdleMs) return 1.0f;
    return 0.0f;
}

void OnPaint() {
    PAINTSTRUCT ps;
    BeginPaint(g.hwnd, &ps);

    const float cw = ClientW();
    const float ch = ClientH();

    if (!g.renderer.Begin()) {
        EndPaint(g.hwnd, &ps);
        return;
    }

    g.renderer.Clear();

    if (g.renderer.HasBitmap() && HasImage()) {
        float eff = g.view.scale;
        const UINT bw = g.renderer.BitmapWidth();
        if (bw > 0) eff = g.view.scale * static_cast<float>(g.doc.width) / static_cast<float>(bw);
        g.renderer.DrawImage(eff, g.view.tx, g.view.ty, g.rotation);

        Overlay ov;
        ov.title = FileNameOf(g.doc.path);
        ov.counter = std::to_wstring(g.index + 1) + L" / " + std::to_wstring(g.files.size());
        ov.zoom = std::to_wstring(static_cast<int>(std::lround(g.view.scale * 100.0f))) + L"%";
        ov.alpha = g.overlayAlpha;
        g.renderer.DrawOverlay(ov, cw, ch);
    } else {
        g.renderer.DrawHint(L"把图片拖到这里\n\n或按 Ctrl+O 打开文件", cw, ch);
    }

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
            return 0;

        case WM_SIZE: {
            const UINT w = LOWORD(lp);
            const UINT h = HIWORD(lp);
            g.renderer.Resize(w, h);
            if (HasImage()) {
                if (g.view.fitMode) {
                    LayoutFit();
                } else {
                    ClampView();
                    MarkViewChanged();
                }
            }
            return 0;
        }

        case WM_DPICHANGED: {
            const UINT dpi = HIWORD(wp);
            g.renderer.SetUiScale(static_cast<float>(dpi) / 96.0f);
            const RECT* suggested = reinterpret_cast<const RECT*>(lp);
            if (suggested) {
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left, suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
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

                const float target = OverlayTarget();
                if (std::fabs(target - g.overlayAlpha) > 0.02f) {
                    g.overlayAlpha += (target > g.overlayAlpha) ? 0.16f : -0.16f;
                    if (g.overlayAlpha < 0.0f) g.overlayAlpha = 0.0f;
                    if (g.overlayAlpha > 1.0f) g.overlayAlpha = 1.0f;
                    Repaint();
                } else if (g.overlayAlpha != target) {
                    g.overlayAlpha = target;
                    Repaint();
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
            if (!HasImage()) return 0;
            SetFocus(hwnd);
            SetCapture(hwnd);
            g.dragging = true;
            g.dragStartX = GET_X_LPARAM(lp);
            g.dragStartY = GET_Y_LPARAM(lp);
            g.dragStartTx = g.view.tx;
            g.dragStartTy = g.view.ty;
            g.lastInput = NowMs();
            SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            return 0;
        }

        case WM_LBUTTONUP:
            if (g.dragging) {
                g.dragging = false;
                ReleaseCapture();
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                Repaint();
            }
            return 0;

        case WM_MOUSEMOVE: {
            g.lastInput = NowMs();
            if (!g.trackingLeave) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
                g.trackingLeave = true;
            }
            if (g.dragging) {
                const int dx = GET_X_LPARAM(lp) - g.dragStartX;
                const int dy = GET_Y_LPARAM(lp) - g.dragStartY;
                g.view.tx = g.dragStartTx + static_cast<float>(dx);
                g.view.ty = g.dragStartTy + static_cast<float>(dy);
                g.view.fitMode = false;
                ClampView();
                MarkViewChanged();
            } else if (g.overlayAlpha < 1.0f) {
                Repaint();
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            g.trackingLeave = false;
            if (!g.dragging) g.lastInput = NowMs() - kOverlayIdleMs - 400;
            Repaint();
            return 0;

        case WM_LBUTTONDBLCLK: {
            if (!HasImage()) return 0;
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
                SetCursor(LoadCursorW(nullptr, g.dragging ? IDC_SIZEALL : IDC_ARROW));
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
                    if (HasImage()) {
                        g.slideshow = !g.slideshow;
                        g.slideStart = NowMs();
                        Repaint();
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

    int winW = 1100;
    int winH = 760;
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    if (work.right - work.left < winW) winW = work.right - work.left;
    if (work.bottom - work.top < winH) winH = work.bottom - work.top;
    const int x = work.left + ((work.right - work.left) - winW) / 2;
    const int y = work.top + ((work.bottom - work.top) - winH) / 2;

    HWND hwnd = CreateWindowExW(0, kClassName, PL_APP_NAME, WS_OVERLAPPEDWINDOW | WS_VISIBLE, x, y,
                                winW, winH, nullptr, nullptr, inst, nullptr);
    if (!hwnd) return 1;

    if (!g.renderer.Init(hwnd)) {
        MessageBoxW(hwnd, L"Direct2D 初始化失败，无法创建窗口。", PL_APP_NAME, MB_ICONERROR | MB_OK);
        return 1;
    }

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
