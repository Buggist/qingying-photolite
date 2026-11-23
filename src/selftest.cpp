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
    renderer.SetSource(pixels.Get(), nullptr, 0, 0);

    // 可选：强制走缩放副本路径，验证 mip 的缩放折算是否正确
    float drawScale = scale;
    double mipMs = 0.0;
    double setSourceMs = 0.0;
    if (mipK > 0 && mipK < 8) {
        const UINT mw = std::max<UINT>(1, doc.width >> mipK);
        const UINT mh = std::max<UINT>(1, doc.height >> mipK);
        const LONGLONG tMip = now();
        const bool mipOk = ScaleImage(wic.Get(), pixels.Get(), mw, mh, mipConv);
        mipMs = static_cast<double>(ms(now() - tMip));
        if (mipOk) {
            const LONGLONG tSrc = now();
            renderer.SetSource(pixels.Get(), mipConv.Get(), mw, mh);
            setSourceMs = static_cast<double>(ms(now() - tSrc));
            drawScale = scale * static_cast<float>(doc.width) / static_cast<float>(mw);
        }
    }

    const LONGLONG t2 = now();
    bool drawn = renderer.Begin();
    HRESULT hr = E_FAIL;
    if (drawn) {
        renderer.Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f));
        renderer.DrawImage(drawScale, tx, ty, rotationDeg);

      hr = renderer.End();
    }
    const double renderMs = ms(now() - t2);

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

// 界面离屏渲染：核对菜单条 / 工具条 / 图标
int RunUiTest(const std::wstring& imagePath, const std::wstring& outPath, int canvasW, int canvasH,
              int mode) {
    if (canvasW <= 0) canvasW = 1100;
    if (canvasH <= 0) canvasH = 760;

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
    const float s = 1.0f;

    UiLayout layout = ComputeLayout(canvasW, canvasH, s, fullscreen, false,
                                    renderer.MeasureText(L"文件(F)", UiFont::Menu),
                                    renderer.MeasureText(L"打开(O)", UiFont::Menu));

    if (hasImage) renderer.SetSource(pixels.Get(), nullptr, 0, 0);

    UiModel model;
    model.fullscreen = fullscreen;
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

    return SavePng(wic.Get(), canvas.Get(), outPath, static_cast<UINT>(canvasW), static_cast<UINT>(canvasH))
               ? 0
               : 9;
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

    renderer.SetSource(pixels.Get(), nullptr, 0, 0);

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
