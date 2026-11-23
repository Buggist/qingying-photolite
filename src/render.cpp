#include "render.h"

#include <cmath>

// MinGW 的 libdwrite.a 未导出该 GUID，手动定义（值与 SDK 头文件一致）
static const IID kIID_IDWriteFactory = {
    0xb859ee5a, 0xd838, 0x4b5b, {0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48}};

namespace {

struct Mat {
    float m11 = 1.0f, m12 = 0.0f, m21 = 0.0f, m22 = 1.0f, dx = 0.0f, dy = 0.0f;

    static Mat Translate(float x, float y) {
        Mat m;
        m.dx = x;
        m.dy = y;
        return m;
    }
    static Mat Scale(float s) {
        Mat m;
        m.m11 = s;
        m.m22 = s;
        return m;
    }
    static Mat RotateDeg(float deg) {
        const float r = deg * 3.14159265358979f / 180.0f;
        const float c = std::cos(r);
        const float s = std::sin(r);
        Mat m;
        m.m11 = c;
        m.m12 = s;
        m.m21 = -s;
        m.m22 = c;
        return m;
    }
    // 先应用 this，再应用 n（行向量约定下等价于矩阵乘 this*n）
    Mat Then(const Mat& n) const {
        Mat r;
        r.m11 = m11 * n.m11 + m12 * n.m21;
        r.m12 = m11 * n.m12 + m12 * n.m22;
        r.m21 = m21 * n.m11 + m22 * n.m21;
        r.m22 = m21 * n.m12 + m22 * n.m22;
        r.dx = dx * n.m11 + dy * n.m21 + n.dx;
        r.dy = dx * n.m12 + dy * n.m22 + n.dy;
        return r;
    }
    D2D1_MATRIX_3X2_F ToD2D() const {
        D2D1_MATRIX_3X2_F f;
        f.m11 = m11;
        f.m12 = m12;
        f.m21 = m21;
        f.m22 = m22;
        f.dx = dx;
        f.dy = dy;
        return f;
    }
};

const D2D1_MATRIX_3X2_F kIdentity = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};

const wchar_t* kFontFamily = L"Microsoft YaHei UI";

}  // namespace

D2D1_MATRIX_3X2_F MakeImageTransform(float bmpW, float bmpH, int rotation, float scale, float tx,
                                     float ty) {
    const bool swap = (rotation % 180) != 0;
    const float we = swap ? bmpH : bmpW;
    const float he = swap ? bmpW : bmpH;

    return Mat::Translate(-bmpW * 0.5f, -bmpH * 0.5f)
        .Then(Mat::RotateDeg(static_cast<float>(rotation)))
        .Then(Mat::Translate(we * 0.5f, he * 0.5f))
        .Then(Mat::Scale(scale))
        .Then(Mat::Translate(tx, ty))
        .ToD2D();
}

Renderer::~Renderer() { Shutdown(); }

bool Renderer::Init(HWND hwnd) {
    hwnd_ = hwnd;

    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_ID2D1Factory, nullptr,
                                   reinterpret_cast<void**>(factory_.Put()));
    if (FAILED(hr) || !factory_) return false;

    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, kIID_IDWriteFactory,
                             reinterpret_cast<IUnknown**>(dwrite_.PutVoid()));
    if (FAILED(hr) || !dwrite_) return false;

    UINT dpi = 96;
    if (HWND h = hwnd_) dpi = GetDpiForWindow(h);
    uiScale_ = (dpi > 0) ? (static_cast<float>(dpi) / 96.0f) : 1.0f;

    RecreateTextFormats();
    return true;
}

void Renderer::Shutdown() {
    bitmap_.Reset();
    brush_.Reset();
    fmtLeft_.Reset();
    fmtRight_.Reset();
    fmtCenter_.Reset();
    rt_.Reset();
    hwndRt_.Reset();
    srcBase_.Reset();
    srcMip_.Reset();
    dwrite_.Reset();
    factory_.Reset();
    hwnd_ = nullptr;
}

void Renderer::SetUiScale(float scale) {
    if (scale <= 0.0f) return;
    if (std::fabs(scale - uiScale_) < 0.001f) return;
    uiScale_ = scale;
    RecreateTextFormats();
}

void Renderer::RecreateTextFormats() {
    if (!dwrite_) return;
    fmtLeft_.Reset();
    fmtRight_.Reset();
    fmtCenter_.Reset();

    const float sizeBody = 13.5f * uiScale_;
    const float sizeHint = 16.0f * uiScale_;

    dwrite_->CreateTextFormat(kFontFamily, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, sizeBody, L"zh-cn", fmtLeft_.Put());
    if (fmtLeft_) {
        fmtLeft_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        fmtLeft_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmtLeft_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }

    dwrite_->CreateTextFormat(kFontFamily, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, sizeBody, L"zh-cn", fmtRight_.Put());
    if (fmtRight_) {
        fmtRight_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        fmtRight_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmtRight_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }

    dwrite_->CreateTextFormat(kFontFamily, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, sizeHint, L"zh-cn", fmtCenter_.Put());
    if (fmtCenter_) {
        fmtCenter_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtCenter_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmtCenter_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
}

bool Renderer::EnsureDevice() {
    if (rt_) return true;
    if (!factory_ || !hwnd_) return false;

    RECT rc;
    GetClientRect(hwnd_, &rc);
    const UINT w = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
    const UINT h = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));

    D2D1_RENDER_TARGET_PROPERTIES rtp = D2D1::RenderTargetProperties();
    rtp.dpiX = 96.0f;
    rtp.dpiY = 96.0f;

    D2D1_HWND_RENDER_TARGET_PROPERTIES hwp = D2D1::HwndRenderTargetProperties(
        hwnd_, D2D1::SizeU(w, h), D2D1_PRESENT_OPTIONS_IMMEDIATELY);

    HRESULT hr = factory_->CreateHwndRenderTarget(rtp, hwp, hwndRt_.Put());
    if (FAILED(hr) || !hwndRt_) return false;
    rt_.Set(hwndRt_.Get());

    rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt_->SetDpi(96.0f, 96.0f);

    EnsureBrush();
    if (srcDirty_ || !bitmap_) RebuildBitmaps();
    return true;
}

bool Renderer::AttachTarget(ID2D1RenderTarget* target) {
    if (!target) return false;
    DiscardDevice();
    rt_.Set(target);
    if (!rt_) return false;
    rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt_->SetDpi(96.0f, 96.0f);
    EnsureBrush();
    if (srcDirty_ || !bitmap_) RebuildBitmaps();
    return true;
}

bool Renderer::EnsureBrush() {
    if (!rt_) return false;
    if (brush_) return true;
    HRESULT hr = rt_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), brush_.Put());
    return SUCCEEDED(hr) && static_cast<bool>(brush_);
}

void Renderer::DiscardDevice() {
    bitmap_.Reset();
    brush_.Reset();
    rt_.Reset();
    hwndRt_.Reset();
    bmpW_ = 0;
    bmpH_ = 0;
    srcDirty_ = true;
}

bool Renderer::Resize(UINT width, UINT height) {
    if (!hwndRt_) return EnsureDevice();
    if (width == 0 || height == 0) return true;
    HRESULT hr = hwndRt_->Resize(D2D1::SizeU(width, height));
    if (FAILED(hr)) {
        DiscardDevice();
        return false;
    }
    return true;
}

void Renderer::SetSource(IWICBitmapSource* base, IWICBitmapSource* mip, UINT mipW, UINT mipH) {
    srcBase_.Set(base);
    srcMip_.Set(mip);
    srcMipW_ = mipW;
    srcMipH_ = mipH;
    srcDirty_ = true;
    if (rt_) RebuildBitmaps();
}

void Renderer::InvalidateBitmaps() {
    srcDirty_ = true;
    bitmap_.Reset();
    bmpW_ = 0;
    bmpH_ = 0;
}

bool Renderer::RebuildBitmaps() {
    srcDirty_ = false;
    bitmap_.Reset();
    bmpW_ = 0;
    bmpH_ = 0;
    if (!rt_) return false;

    IWICBitmapSource* src = srcMip_ ? srcMip_.Get() : srcBase_.Get();
    if (!src) return true;  // 没有图片是合法状态

    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);

    HRESULT hr = rt_->CreateBitmapFromWicBitmap(src, &props, bitmap_.Put());
    if (FAILED(hr) && srcMip_) {
        // 降采样副本建不出来就退回全分辨率
        hr = rt_->CreateBitmapFromWicBitmap(srcBase_.Get(), &props, bitmap_.Put());
    }
    if (FAILED(hr) || !bitmap_) return false;

    D2D1_SIZE_U size = bitmap_->GetPixelSize();
    bmpW_ = size.width;
    bmpH_ = size.height;
    return true;
}

bool Renderer::Begin() {
    if (!EnsureDevice()) return false;
    if (!rt_) return false;
    if (srcDirty_) RebuildBitmaps();
    rt_->BeginDraw();
    rt_->SetTransform(kIdentity);
    return true;
}

void Renderer::Clear() {
    if (rt_) rt_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f));
}

void Renderer::DrawImage(float effectiveScale, float tx, float ty, int rotation) {
    if (!rt_ || !bitmap_) return;

    const D2D1_MATRIX_3X2_F m = MakeImageTransform(static_cast<float>(bmpW_),
                                                   static_cast<float>(bmpH_), rotation,
                                                   effectiveScale, tx, ty);
    rt_->SetTransform(m);
    rt_->DrawBitmap(bitmap_.Get(), nullptr, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    rt_->SetTransform(kIdentity);
}

void Renderer::DrawOverlay(const Overlay& overlay, float width, float height) {
    if (!rt_ || !brush_ || overlay.alpha <= 0.01f) return;

    const float margin = 16.0f * uiScale_;
    const float barH = 36.0f * uiScale_;
    const float top = height - margin - barH;
    if (top < 0.0f) return;

    const D2D1_RECT_F bar = D2D1::RectF(margin, top, width - margin, top + barH);
    D2D1_ROUNDED_RECT rr;
    rr.rect = bar;
    rr.radiusX = 8.0f * uiScale_;
    rr.radiusY = 8.0f * uiScale_;

    brush_->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.55f * overlay.alpha));
    rt_->FillRoundedRectangle(rr, brush_.Get());

    brush_->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f * overlay.alpha));

    const float pad = 14.0f * uiScale_;
    const float rightZone = 190.0f * uiScale_;

    if (fmtLeft_ && !overlay.title.empty()) {
        D2D1_RECT_F r = D2D1::RectF(bar.left + pad, bar.top, bar.right - pad - rightZone, bar.bottom);
        rt_->DrawText(overlay.title.c_str(), static_cast<UINT32>(overlay.title.size()), fmtLeft_.Get(),
                      r, brush_.Get());
    }

    std::wstring right = overlay.counter;
    if (!overlay.zoom.empty()) {
        if (!right.empty()) right += L"    ";
        right += overlay.zoom;
    }
    if (fmtRight_ && !right.empty()) {
        D2D1_RECT_F r = D2D1::RectF(bar.right - pad - rightZone, bar.top, bar.right - pad, bar.bottom);
        rt_->DrawText(right.c_str(), static_cast<UINT32>(right.size()), fmtRight_.Get(), r,
                      brush_.Get());
    }
}

void Renderer::DrawHint(const std::wstring& text, float width, float height) {
    if (!rt_ || !brush_ || !fmtCenter_) return;
    brush_->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.55f));
    D2D1_RECT_F r = D2D1::RectF(0.0f, 0.0f, width, height);
    rt_->DrawText(text.c_str(), static_cast<UINT32>(text.size()), fmtCenter_.Get(), r, brush_.Get());
}

HRESULT Renderer::End() {
    if (!rt_) return S_OK;
    const HRESULT hr = rt_->EndDraw();
    if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) DiscardDevice();
    return hr;
}
