// 轻影 PhotoLite —— 离屏自检：不开窗口，把解码 + 渲染结果写到 PNG，并输出耗时
#include "common.h"
#include "image.h"
#include "render.h"

#include <d2d1.h>
#include <wincodec.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cwchar>

namespace {

bool SavePng(IWICImagingFactory* wic, IWICBitmapSource* src, const std::wstring& path, UINT w, UINT h) {
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(stream.Put())) || !stream) return false;
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;

    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.Put())) || !encoder) return false;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;

    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    if (FAILED(encoder->CreateNewFrame(frame.Put(), props.Put())) || !frame) return false;
    if (FAILED(frame->Initialize(props.Get()))) return false;
    if (FAILED(frame->SetSize(w, h))) return false;

    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppPBGRA;
    frame->SetPixelFormat(&fmt);
    if (FAILED(frame->WriteSource(src, nullptr))) return false;
    if (FAILED(frame->Commit())) return false;
    return SUCCEEDED(encoder->Commit());
}

}  // namespace

// zoomPercent <= 0 表示按窗口自适应；mipK > 0 时强制走降采样副本路径
int RunSelfTest(const std::wstring& inPath, const std::wstring& outPath, int canvasW, int canvasH,
                float zoomPercent, int rotationDeg, int mipK) {    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    const auto now = []() {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        return t.QuadPart;
    };
    const auto ms = [&](LONGLONG ticks) {
        return static_cast<double>(ticks) * 1000.0 / static_cast<double>(freq.QuadPart);
    };

    const std::wstring reportPath = outPath + L".txt";
    FILE* report = nullptr;
    _wfopen_s(&report, reportPath.c_str(), L"wb");
    const auto emit = [&](const wchar_t* fmt, ...) {
        if (!report) return;
        va_list args;
        va_start(args, fmt);
        vfwprintf(report, fmt, args);
        va_end(args);
    };

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IWICImagingFactory, wic.PutVoid())) ||
        !wic) {
        emit(L"result=fail\nreason=WIC init failed\n");
        if (report) fclose(report);
        return 2;
    }

    ImageDoc doc;
    ComPtr<IWICFormatConverter> pixels;
    std::wstring err;
    const LONGLONG t0 = now();
    if (!LoadImage(wic.Get(), inPath, doc, pixels, err)) {
        emit(L"result=fail\nreason=%ls\n", err.c_str());
        if (report) fclose(report);
        return 3;
    }
    const double decodeMs = ms(now() - t0);

    if (canvasW <= 0) canvasW = 1100;
    if (canvasH <= 0) canvasH = 760;
    rotationDeg = ((rotationDeg % 360) + 360) % 360;

    const bool swap = (rotationDeg % 180) != 0;
    const float iw = static_cast<float>(swap ? doc.height : doc.width);
    const float ih = static_cast<float>(swap ? doc.width : doc.height);

    float scale;
    if (zoomPercent > 0.0f) {
        scale = zoomPercent / 100.0f;
    } else {
        scale = std::min(static_cast<float>(canvasW) / iw, static_cast<float>(canvasH) / ih);
        if (scale > 1.0f) scale = 1.0f;
    }
    const float tx = (static_cast<float>(canvasW) - iw * scale) * 0.5f;
    const float ty = (static_cast<float>(canvasH) - ih * scale) * 0.5f;

    ComPtr<IWICBitmap> canvas;
    if (FAILED(wic->CreateBitmap(static_cast<UINT>(canvasW), static_cast<UINT>(canvasH),
                                 GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, canvas.Put())) ||
        !canvas) {
        emit(L"result=fail\nreason=create canvas failed\n");
        if (report) fclose(report);
        return 4;
    }

    ComPtr<ID2D1Factory> factory;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_ID2D1Factory, nullptr,
                                 reinterpret_cast<void**>(factory.Put()))) ||
        !factory) {
        emit(L"result=fail\nreason=D2D factory failed\n");
        if (report) fclose(report);
        return 5;
    }

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties();
    props.dpiX = 96.0f;
    props.dpiY = 96.0f;

    ComPtr<ID2D1RenderTarget> rt;
    if (FAILED(factory->CreateWicBitmapRenderTarget(canvas.Get(), props, rt.Put())) || !rt) {
        emit(L"result=fail\nreason=create render target failed\n");
        if (report) fclose(report);
        return 6;
    }

    // 走与正式界面完全相同的 Renderer 代码路径（含叠加层与文字）
    Renderer renderer;
    if (!renderer.Init(nullptr) || !renderer.AttachTarget(rt.Get())) {
        emit(L"result=fail\nreason=renderer attach failed\n");
        if (report) fclose(report);
        return 7;
    }
    ComPtr<IWICFormatConverter> mipConv;
    renderer.SetBaseSource(pixels.Get());

    // 可选：额外给一级降采样图，验证"按比例挑级 + 折算回位图坐标"是否正确
    int mipLevel = 0;
    double mipMs = 0.0;
    double setSourceMs = 0.0;
    if (mipK > 0 && mipK < 8) {
        const UINT mw = std::max<UINT>(1, doc.width >> mipK);
        const UINT mh = std::max<UINT>(1, doc.height >> mipK);
        const LONGLONG tMip = now();
        const bool mipOk = ScaleImage(wic.Get(), pixels.Get(), mw, mh, mipConv);
        mipMs = static_cast<double>(ms(now() - tMip));
        if (mipOk) {
            std::vector<BYTE> levelPixels(static_cast<size_t>(mw) * 4u * mh);
            const LONGLONG tSrc = now();
            const HRESULT cpHr = mipConv->CopyPixels(nullptr, mw * 4u,
                                                     static_cast<UINT>(levelPixels.size()),
                                                     levelPixels.data());
            setSourceMs = static_cast<double>(ms(now() - tSrc));
            if (SUCCEEDED(cpHr) &&
                renderer.SetLevelPixels(mipK, std::move(levelPixels), mw, mh)) {
                mipLevel = mipK;
            }
        }
    }

    const LONGLONG t2 = now();
    bool drawn = renderer.Begin();
    HRESULT hr = E_FAIL;
    if (drawn) {
        renderer.Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f));
        renderer.DrawImage(scale, tx, ty, rotationDeg);

      hr = renderer.End();
    }
    const double renderMs = ms(now() - t2);

    // 实际用了哪一级、折算后的比例是多少（由渲染层按显示尺寸自己决定）
    const int usedLevel = renderer.LastDrawnLevel();
    const UINT usedW = renderer.LevelWidth(usedLevel);
    const float drawScale =
        (usedW > 0) ? scale * static_cast<float>(doc.width) / static_cast<float>(usedW) : scale;

    if (!drawn || FAILED(hr)) {
        emit(L"result=fail\nreason=render failed 0x%08lx\n", static_cast<unsigned long>(hr));
        if (report) fclose(report);
        return 8;
    }

    const LONGLONG t3 = now();
    const bool saved = SavePng(wic.Get(), canvas.Get(), outPath,
                               static_cast<UINT>(canvasW), static_cast<UINT>(canvasH));
    const double saveMs = ms(now() - t3);

    emit(L"input=%ls\n", inPath.c_str());
    emit(L"output=%ls\n", outPath.c_str());
    emit(L"imageSize=%ux%u\n", doc.width, doc.height);
    emit(L"exifOrientation=%d\n", doc.exifOrientation);
    emit(L"rotation=%d\n", rotationDeg);
    emit(L"canvas=%dx%d\n", canvasW, canvasH);
    emit(L"scale=%.4f\n", static_cast<double>(scale));
    emit(L"mipK=%d\n", mipK);
    emit(L"mipLevelReady=%d\n", mipLevel);
    emit(L"mipMs=%.2f\n", mipMs);
    emit(L"setSourceMs=%.2f\n", setSourceMs);
    emit(L"drawScale=%.4f\n", static_cast<double>(drawScale));
    emit(L"decodeMs=%.2f\n", decodeMs);
    emit(L"renderMs=%.2f\n", renderMs);
    emit(L"saveMs=%.2f\n", saveMs);
    emit(L"result=%ls\n", saved ? L"ok" : L"fail");

    if (report) fclose(report);
    return saved ? 0 : 9;
}

namespace {
LRESULT CALLBACK BenchProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    return DefWindowProcW(hwnd, msg, wp, lp);
}
}  // namespace

namespace {
// 布局自洽性检查：把"本该成立"的几何关系写成断言，替代肉眼盯截图
struct UiCheck {
    bool ok = true;
    std::wstring log;

    void add(bool cond, const wchar_t* name) {
        log += cond ? L"check=ok   " : L"check=FAIL ";
        log += name;
        log += L"\n";
        if (!cond) ok = false;
    }
};
}  // namespace

// 界面离屏渲染：核对菜单条 / 工具条 / 图标；uiScale 模拟目标 DPI
int RunUiTest(const std::wstring& imagePath, const std::wstring& outPath, int canvasW, int canvasH,
              int mode, float uiScale) {
    if (canvasW <= 0) canvasW = 1100;
    if (canvasH <= 0) canvasH = 760;
    if (!(uiScale > 0.0f)) uiScale = 1.0f;

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IWICImagingFactory, wic.PutVoid())) ||
        !wic) {
        return 2;
    }

    ComPtr<IWICBitmap> canvas;
    if (FAILED(wic->CreateBitmap(static_cast<UINT>(canvasW), static_cast<UINT>(canvasH),
                                 GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, canvas.Put())) ||
        !canvas) {
        return 3;
    }

    ComPtr<ID2D1Factory> factory;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_ID2D1Factory, nullptr,
                                 reinterpret_cast<void**>(factory.Put()))) ||
        !factory) {
        return 4;
    }

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties();
    props.dpiX = 96.0f;
    props.dpiY = 96.0f;

    ComPtr<ID2D1RenderTarget> rt;
    if (FAILED(factory->CreateWicBitmapRenderTarget(canvas.Get(), props, rt.Put())) || !rt) return 5;

    Renderer renderer;
    if (!renderer.Init(nullptr) || !renderer.AttachTarget(rt.Get())) return 6;

    ImageDoc doc;
    ComPtr<IWICFormatConverter> pixels;
    std::wstring err;
    const bool hasImage = !imagePath.empty() && LoadImage(wic.Get(), imagePath, doc, pixels, err);

    const bool fullscreen = (mode == 1);
    const bool slideshow = (mode == 3);   // 3 = 幻灯片：底部只留三颗按钮
    const float s = uiScale;
    // 字体也按同一 scale 重建，否则测出来的文字宽度和真机不一致
    renderer.SetUiScale(s);

    UiLayout layout = ComputeLayout(canvasW, canvasH, s, fullscreen, slideshow,
                                    renderer.MeasureText(L"文件(F)", UiFont::Menu),
                                    renderer.MeasureText(L"打开(O)", UiFont::Menu),
                                    renderer.MeasureText(L"设置(S)", UiFont::Menu));

    UiCheck chk;
    if (!fullscreen) {
        chk.add(layout.hasMenuBar && layout.menuBar.bottom > 0, L"menu_bar_present");
        chk.add(layout.fileItem.right > layout.fileItem.left + s, L"menu_file_item_has_width");
        chk.add(layout.openItem.right > layout.openItem.left + s, L"menu_open_item_has_width");
        chk.add(layout.openItem.left >= layout.fileItem.right - 0.01f, L"menu_items_in_order");
        chk.add(layout.helpBtn.right <= static_cast<float>(canvasW), L"help_btn_inside_window");
        chk.add(layout.helpBtn.top >= 0.0f && layout.helpBtn.bottom <= layout.menuBar.bottom,
                L"help_btn_inside_menu_bar");
    } else {
        chk.add(!layout.hasMenuBar && layout.menuBar.bottom == 0, L"fullscreen_hides_menu_bar");
    }

    chk.add(layout.hasToolbarRow, L"toolbar_row_present");
    chk.add(layout.canvas.bottom == layout.toolbarRow.top, L"canvas_meets_toolbar_row");
    chk.add(layout.toolbarRow.bottom == canvasH, L"toolbar_row_pinned_to_bottom");
    chk.add(layout.toolbar.left >= 0.0f && layout.toolbar.right <= static_cast<float>(canvasW),
            L"toolbar_inside_window");
    chk.add(layout.toolbar.top >= static_cast<float>(layout.toolbarRow.top) &&
                layout.toolbar.bottom <= static_cast<float>(canvasH),
            L"toolbar_inside_its_row");

    // 幻灯片：只显示 上一张 / 幻灯片 / 下一张；而且胶囊必须整个落在窗口里
    // （曾经的 bug 就是这里：行高被算成 0，胶囊正好卡在窗口下边缘，露一半）
    if (slideshow) {
        int shown = 0;
        for (int i = 0; i < static_cast<int>(ToolBtn::Count); ++i) {
            const D2D1_RECT_F& b = layout.buttons[i];
            if (b.right > b.left && b.bottom > b.top) ++shown;
        }
        chk.add(shown == 3, L"slideshow_three_buttons");
        chk.add(layout.buttons[static_cast<int>(ToolBtn::ZoomIn)].right == 0.0f,
                L"slideshow_hides_zoom");
        chk.add(layout.buttons[static_cast<int>(ToolBtn::Delete)].right == 0.0f,
                L"slideshow_hides_delete");
        chk.add(layout.toolbar.top >= 0.0f &&
                    layout.toolbar.bottom <= static_cast<float>(canvasH),
                L"slideshow_toolbar_fully_visible");
        chk.add(layout.canvas.bottom <= layout.toolbar.top,
                L"slideshow_canvas_above_toolbar");
    }

    // 按钮几何：水平方向两两不重叠；普通钮完全落在胶囊内；
    // 播放钮是"悬浮圆"（直径大于胶囊高度，这是设计本身），只要求竖直居中且在底栏行内。
    const int count = static_cast<int>(ToolBtn::Count);
    const int play = static_cast<int>(ToolBtn::Play);
    const float barMid = (layout.toolbar.top + layout.toolbar.bottom) * 0.5f;
    bool noOverlap = true;
    bool hitOk = true;
    bool boxesOk = true;
    float lastRight = -1.0f;
    for (int i = 0; i < count; ++i) {
        const D2D1_RECT_F& b = layout.buttons[i];
        // 空矩形 = 这一档不显示（幻灯片只留三颗），跳过它，别把它当成"重叠/太小的按钮"
        if (b.right <= b.left || b.bottom <= b.top) continue;
        if (lastRight >= 0.0f && b.left < lastRight - 0.01f) noOverlap = false;
        lastRight = b.right;

        if (i != play) {
            if (b.left < layout.toolbar.left || b.right > layout.toolbar.right ||
                b.top < layout.toolbar.top || b.bottom > layout.toolbar.bottom) {
                boxesOk = false;
            }
        } else {
            if (std::fabs((b.top + b.bottom) * 0.5f - barMid) > 0.5f) boxesOk = false;
            if (b.top < static_cast<float>(layout.toolbarRow.top) ||
                b.bottom > static_cast<float>(layout.toolbarRow.bottom)) {
                boxesOk = false;
            }
            // 悬出胶囊的幅度不应超过胶囊高度的一半，否则就成了"跑出底栏"
            const float overhang = ((b.bottom - b.top) - (layout.toolbar.bottom - layout.toolbar.top)) * 0.5f;
            if (overhang > (layout.toolbar.bottom - layout.toolbar.top) * 0.5f) boxesOk = false;
        }

        const int hx = static_cast<int>(std::lround((b.left + b.right) * 0.5f));
        const int hy = static_cast<int>(std::lround((b.top + b.bottom) * 0.5f));
        if (HitTestToolbar(layout, hx, hy) != i) hitOk = false;
    }
    chk.add(noOverlap, L"tool_buttons_no_overlap");
    chk.add(boxesOk, L"tool_buttons_within_toolbar");
    chk.add(hitOk, L"hit_test_matches_layout");

    // 播放钮必须居中（左 4 右 4 的布局约束）
    const float playMid = (layout.buttons[play].left + layout.buttons[play].right) * 0.5f;
    chk.add(std::fabs(playMid - static_cast<float>(canvasW) * 0.5f) <= s, L"play_button_centered");

    // 图标不能溢出按钮盒子（线条图标最容易在放大时画出界）
    bool iconsFit = true;
    for (int i = 0; i < count; ++i) {
        const D2D1_RECT_F& b = layout.buttons[i];
        if (b.right <= b.left || b.bottom <= b.top) continue;   // 不显示的按钮不参与
        if (b.right - b.left < 24.0f * s || b.bottom - b.top < 24.0f * s) iconsFit = false;
    }
    chk.add(iconsFit, L"tool_buttons_big_enough_for_icons");

    if (hasImage) renderer.SetBaseSource(pixels.Get());

    UiModel model;
    model.fullscreen = fullscreen;
    model.slideshow = slideshow;
    model.hasImage = hasImage;
    model.canPrev = true;
    model.canNext = true;
    model.canDelete = true;
    model.fitMode = true;
    model.toolbarAlpha = 1.0f;
    model.hoverBtn = static_cast<int>(ToolBtn::ZoomOut);
    model.tipBtn = static_cast<int>(ToolBtn::RotCW);
    model.hoverMenu = 0;

    if (!renderer.Begin()) return 7;

    renderer.Clear(fullscreen ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f) : AppBackgroundColor());

    if (hasImage) {
        const float cw = static_cast<float>(layout.canvas.right - layout.canvas.left);
        const float ch = static_cast<float>(layout.canvas.bottom - layout.canvas.top);
        const float iw = static_cast<float>(doc.width);
        const float ih = static_cast<float>(doc.height);
        float scale = std::min(cw / iw, ch / ih);
        if (scale > 1.0f) scale = 1.0f;
        const float tx = layout.canvas.left + (cw - iw * scale) * 0.5f;
        const float ty = layout.canvas.top + (ch - ih * scale) * 0.5f;
        renderer.DrawImage(scale, tx, ty, 0);
    } else {
        renderer.DrawHint(L"把图片拖到这里\n\n或按 Ctrl+O 打开文件", static_cast<float>(canvasW),
                          static_cast<float>(canvasH));
    }

    renderer.DrawMenuBar(model, layout);
    if (mode != 2) renderer.DrawToolBar(model, layout);

    const HRESULT hr = renderer.End();
    if (FAILED(hr)) {
        FILE* f = nullptr;
        _wfopen_s(&f, (outPath + L".err.txt").c_str(), L"wb");
        if (f) {
            fwprintf(f, L"EndDraw hr=0x%08lx\n", static_cast<unsigned long>(hr));
            fclose(f);
        }
        return 8;
    }

    const bool saved =
        SavePng(wic.Get(), canvas.Get(), outPath, static_cast<UINT>(canvasW), static_cast<UINT>(canvasH));

    // 报告：布局数值 + 检查结果
    FILE* f = nullptr;
    _wfopen_s(&f, (outPath + L".txt").c_str(), L"wb");
    if (f) {
        fwprintf(f, L"output=%ls\n", outPath.c_str());
        fwprintf(f, L"canvas=%dx%d\nmode=%d\nuiScale=%.2f\n", canvasW, canvasH, mode,
                 static_cast<double>(s));
        fwprintf(f, L"menuBarH=%ld\ncanvasRect=%ld,%ld,%ld,%ld\n", layout.menuBar.bottom,
                 layout.canvas.left, layout.canvas.top, layout.canvas.right, layout.canvas.bottom);
        fwprintf(f, L"toolbarRow=%ld,%ld,%ld,%ld\n", layout.toolbarRow.left, layout.toolbarRow.top,
                 layout.toolbarRow.right, layout.toolbarRow.bottom);
        fwprintf(f, L"toolbar=%.2f,%.2f,%.2f,%.2f\n", static_cast<double>(layout.toolbar.left),
                 static_cast<double>(layout.toolbar.top), static_cast<double>(layout.toolbar.right),
                 static_cast<double>(layout.toolbar.bottom));
        fwprintf(f, L"fileW=%.2f\nopenW=%.2f\n", static_cast<double>(layout.fileItem.right - layout.fileItem.left),
                 static_cast<double>(layout.openItem.right - layout.openItem.left));
        fwprintf(f, L"playMid=%.2f\n", static_cast<double>(playMid));
        fwprintf(f, L"%ls", chk.log.c_str());
        fwprintf(f, L"result=%ls\n", (saved && chk.ok) ? L"ok" : L"fail");
        fclose(f);
    }

    return (saved && chk.ok) ? 0 : 9;
}

// 用隐藏窗口 + 真实 HwndRenderTarget 测首帧耗时（不显示窗口，不占前台）
int RunBench(const std::wstring& imagePath, const std::wstring& reportPath, int canvasW, int canvasH) {
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    const auto now = []() {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        return t.QuadPart;
    };
    const auto ms = [&](LONGLONG ticks) {
        return static_cast<double>(ticks) * 1000.0 / static_cast<double>(freq.QuadPart);
    };

    const LONGLONG tEntry = now();

    FILE* report = nullptr;
    _wfopen_s(&report, reportPath.c_str(), L"wb");
    const auto emit = [&](const wchar_t* fmt, ...) {
        if (!report) return;
        va_list args;
        va_start(args, fmt);
        vfwprintf(report, fmt, args);
        va_end(args);
    };

    auto finish = [&](int code) {
        if (report) fclose(report);
        return code;
    };

    if (canvasW <= 0) canvasW = 1100;
    if (canvasH <= 0) canvasH = 760;

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IWICImagingFactory, wic.PutVoid())) ||
        !wic) {
        emit(L"result=fail\nreason=WIC init failed\n");
        return finish(2);
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = BenchProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"PhotoLiteBenchHidden";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, L"PhotoLiteBenchHidden", L"bench", WS_POPUP, 0, 0, canvasW, canvasH,
                                nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) {
        emit(L"result=fail\nreason=create hidden window failed\n");
        return finish(3);
    }

    Renderer renderer;
    if (!renderer.Init(hwnd)) {
        DestroyWindow(hwnd);
        emit(L"result=fail\nreason=renderer init failed\n");
        return finish(4);
    }
    const LONGLONG tRenderer = now();

    ImageDoc doc;
    ComPtr<IWICFormatConverter> pixels;
    std::wstring err;
    if (!LoadImage(wic.Get(), imagePath, doc, pixels, err)) {
        renderer.Shutdown();
        DestroyWindow(hwnd);
        emit(L"result=fail\nreason=%ls\n", err.c_str());
        return finish(5);
    }
    const LONGLONG tDecoded = now();

    renderer.SetBaseSource(pixels.Get());

    const float iw = static_cast<float>(doc.width);
    const float ih = static_cast<float>(doc.height);
    float scale = std::min(static_cast<float>(canvasW) / iw, static_cast<float>(canvasH) / ih);
    if (scale > 1.0f) scale = 1.0f;
    const float tx = (static_cast<float>(canvasW) - iw * scale) * 0.5f;
    const float ty = (static_cast<float>(canvasH) - ih * scale) * 0.5f;

    bool ok = renderer.Begin();
    HRESULT hr = E_FAIL;
    if (ok) {
        renderer.Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f));
        renderer.DrawImage(scale, tx, ty, 0);
        hr = renderer.End();
    }
    const LONGLONG tFrame = now();

    FILETIME create{}, exitT{}, kernel{}, user{};
    GetProcessTimes(GetCurrentProcess(), &create, &exitT, &kernel, &user);
    FILETIME nowFt{};
    GetSystemTimeAsFileTime(&nowFt);
    ULARGE_INTEGER c, n;
    c.LowPart = create.dwLowDateTime;
    c.HighPart = create.dwHighDateTime;
    n.LowPart = nowFt.dwLowDateTime;
    n.HighPart = nowFt.dwHighDateTime;
    // 进程创建时刻到“首帧画完”的墙钟时间（含加载器与 CRT 初始化）
    const double processLifeMs = static_cast<double>(n.QuadPart - c.QuadPart) / 10000.0;

    emit(L"input=%ls\n", imagePath.c_str());
    emit(L"imageSize=%ux%u\n", doc.width, doc.height);
    emit(L"canvas=%dx%d\n", canvasW, canvasH);
    emit(L"scale=%.4f\n", static_cast<double>(scale));
    emit(L"rendererInitMs=%.2f\n", ms(tRenderer - tEntry));
    emit(L"decodeMs=%.2f\n", ms(tDecoded - tRenderer));
    emit(L"firstFrameMs=%.2f\n", ms(tFrame - tEntry));
    emit(L"processLifeMs=%.2f\n", processLifeMs);
    emit(L"endDrawHr=0x%08lx\n", static_cast<unsigned long>(hr));
    emit(L"result=%ls\n", (ok && SUCCEEDED(hr)) ? L"ok" : L"fail");

    renderer.Shutdown();
    DestroyWindow(hwnd);

    return finish((ok && SUCCEEDED(hr)) ? 0 : 6);
}
