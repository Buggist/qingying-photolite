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

D2D1_COLOR_F Rgba(float r, float g, float b, float a) {
    D2D1_COLOR_F c;
    c.r = r;
    c.g = g;
    c.b = b;
    c.a = a;
    return c;
}

D2D1_RECT_F Inflate(const D2D1_RECT_F& r, float d) {
    return D2D1::RectF(r.left - d, r.top - d, r.right + d, r.bottom + d);
}

}  // namespace

D2D1_COLOR_F AppBackgroundColor() {
    // #EEF3FA —— 原版照片查看器的画布底色，不是纯白
    return Rgba(238.0f / 255.0f, 243.0f / 255.0f, 250.0f / 255.0f, 1.0f);
}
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
    InvalidateBitmaps();
    ClearLevels();
    baseSrc_.Reset();
    docW_ = 0;
    docH_ = 0;
    brush_.Reset();
    fmtLeft_.Reset();
    fmtRight_.Reset();
    fmtCenter_.Reset();
    fmtMenu_.Reset();
    fmtTip_.Reset();
    fmtHint_.Reset();
    rt_.Reset();
    hwndRt_.Reset();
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

    // 菜单条文字：贴近系统菜单的 12px
    dwrite_->CreateTextFormat(kFontFamily, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, 12.0f * uiScale_, L"zh-cn", fmtMenu_.Put());
    if (fmtMenu_) {
        fmtMenu_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        fmtMenu_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmtMenu_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }

    dwrite_->CreateTextFormat(kFontFamily, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, 11.5f * uiScale_, L"zh-cn", fmtTip_.Put());
    if (fmtTip_) {
        fmtTip_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtTip_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmtTip_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }

    dwrite_->CreateTextFormat(kFontFamily, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, 15.0f * uiScale_, L"zh-cn", fmtHint_.Put());
    if (fmtHint_) {
        fmtHint_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtHint_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmtHint_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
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
    EnsureBitmaps();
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
    EnsureBitmaps();
    return true;
}

bool Renderer::EnsureBrush() {
    if (!rt_) return false;
    if (brush_) return true;
    HRESULT hr = rt_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), brush_.Put());
    return SUCCEEDED(hr) && static_cast<bool>(brush_);
}

void Renderer::DiscardDevice() {
    baseBitmap_.Reset();
    for (int k = 1; k <= kMaxMipLevel; ++k) levels_[k].bitmap.Reset();
    brush_.Reset();
    rt_.Reset();
    hwndRt_.Reset();
    baseDirty_ = true;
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

void Renderer::SetBaseSource(IWICBitmapSource* base) {
    baseSrc_.Set(base);
    basePixels_.clear();
    basePixelsW_ = 0;
    basePixelsH_ = 0;
    baseBitmap_.Reset();
    baseDirty_ = true;

    if (base) {
        UINT w = 0;
        UINT h = 0;
        if (SUCCEEDED(base->GetSize(&w, &h))) {
            docW_ = w;
            docH_ = h;
        }
    } else {
        docW_ = 0;
        docH_ = 0;
    }
    if (rt_) EnsureBitmaps();
}

void Renderer::SetBasePixels(std::vector<BYTE>&& pixels, UINT width, UINT height) {
    if (width == 0 || height == 0) return;
    if (pixels.size() < static_cast<size_t>(width) * 4u * height) return;

    baseSrc_.Reset();
    const bool sameSize = (basePixelsW_ == width && basePixelsH_ == height);
    basePixels_ = std::move(pixels);
    basePixelsW_ = width;
    basePixelsH_ = height;
    docW_ = width;
    docH_ = height;
    if (!sameSize) baseBitmap_.Reset();   // 尺寸变了只能重建；否则原地更新
    baseDirty_ = true;
    if (rt_) EnsureBitmaps();
}

void Renderer::SetDocumentSize(UINT width, UINT height) {
    docW_ = width;
    docH_ = height;
}

bool Renderer::SetLevelPixels(int level, std::vector<BYTE>&& pixels, UINT width, UINT height) {
    if (level < 1 || level > kMaxMipLevel) return false;
    if (width == 0 || height == 0) return false;
    if (pixels.size() < static_cast<size_t>(width) * 4u * height) return false;

    Level& lv = levels_[level];
    lv.pixels = std::move(pixels);
    lv.w = width;
    lv.h = height;
    lv.bitmap.Reset();

    if (!rt_) return true;   // 设备还没建好，等 EnsureDevice 里的 EnsureBitmaps
    return EnsureBitmaps() && static_cast<bool>(lv.bitmap);
}

void Renderer::ClearLevels() {
    for (int k = 1; k <= kMaxMipLevel; ++k) {
        levels_[k].pixels.clear();
        levels_[k].pixels.shrink_to_fit();
        levels_[k].bitmap.Reset();
        levels_[k].w = 0;
        levels_[k].h = 0;
    }
    drawnLevel_ = 0;
}

bool Renderer::HasDrawable() const {
    if (baseBitmap_) return true;
    for (int k = 1; k <= kMaxMipLevel; ++k) {
        if (levels_[k].bitmap) return true;
    }
    return false;
}

UINT Renderer::LevelWidth(int level) const {
    if (level <= 0) return docW_;
    if (level > kMaxMipLevel) return 0;
    return levels_[level].w;
}

int Renderer::PickLevel(float needWidth) const {
    // 关掉抗锯齿时不再用金字塔（否则最近邻采样小图会更毛糙），直接用全分辨率
    if (aaMode_ == AaMode::Off) {
        if (baseBitmap_ || baseSrc_) return 0;
    }
    // 从最低分辨率往高分辨率扫：第一个"宽度仍然够用"的级别就是最省的那一级。
    // 宁可换到更大的图，也绝不放大一张不够分辨率的图——那正是"模糊"的来源。
    for (int k = kMaxMipLevel; k >= 1; --k) {
        if (!levels_[k].bitmap) continue;
        if (static_cast<float>(levels_[k].w) + 0.5f >= needWidth) return k;
    }
    if (baseBitmap_ || baseSrc_) return 0;
    for (int k = 1; k <= kMaxMipLevel; ++k) {   // 没有 0 级时（自检强制走某一级）
        if (levels_[k].bitmap) return k;
    }
    return 0;
}

void Renderer::InvalidateBitmaps() {
    baseBitmap_.Reset();
    baseDirty_ = true;
    for (int k = 1; k <= kMaxMipLevel; ++k) levels_[k].bitmap.Reset();
}

bool Renderer::EnsureBitmaps() {
    if (!rt_) return false;

    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);

    // 0 级：全分辨率（静态图来自 WIC 解码器，动画来自每帧推上来的像素）
    if (baseDirty_ && !baseBitmap_) {
        baseDirty_ = false;
        if (baseSrc_) {
            if (FAILED(rt_->CreateBitmapFromWicBitmap(baseSrc_.Get(), &props, baseBitmap_.Put()))) {
                baseBitmap_.Reset();
            }
        } else if (!basePixels_.empty() && basePixelsW_ && basePixelsH_) {
            if (FAILED(rt_->CreateBitmap(D2D1::SizeU(basePixelsW_, basePixelsH_), basePixels_.data(),
                                         basePixelsW_ * 4u, props, baseBitmap_.Put()))) {
                baseBitmap_.Reset();
            }
        }
    } else if (baseDirty_ && baseBitmap_) {
        // 动画换帧：尺寸没变，直接往现有位图里写，省掉一次对象创建
        baseDirty_ = false;
        if (!baseSrc_ && !basePixels_.empty() && basePixelsW_ && basePixelsH_) {
            if (FAILED(baseBitmap_->CopyFromMemory(nullptr, basePixels_.data(), basePixelsW_ * 4u))) {
                baseBitmap_.Reset();
            }
        } else if (!baseSrc_) {
            baseBitmap_.Reset();
        }
    }

    // 1..N 级：后台送来的像素
    for (int k = 1; k <= kMaxMipLevel; ++k) {
        Level& lv = levels_[k];
        if (lv.bitmap || lv.pixels.empty() || lv.w == 0 || lv.h == 0) continue;
        const UINT pitch = lv.w * 4u;
        if (FAILED(rt_->CreateBitmap(D2D1::SizeU(lv.w, lv.h), lv.pixels.data(), pitch, props,
                                     lv.bitmap.Put()))) {
            lv.bitmap.Reset();
        }
    }
    return true;
}

bool Renderer::Begin() {
    if (!EnsureDevice()) return false;
    if (!rt_) return false;
    EnsureBitmaps();
    rt_->BeginDraw();
    rt_->SetTransform(kIdentity);
    return true;
}

void Renderer::Clear(D2D1_COLOR_F color) {
    if (rt_) rt_->Clear(color);
}

void Renderer::SetAaMode(AaMode mode) { aaMode_ = mode; }

bool Renderer::SmoothAtScale(float scale) const {
    switch (aaMode_) {
        case AaMode::Smooth: return true;
        case AaMode::Off: return false;
        case AaMode::Classic: return scale <= kAaClassicPixelFromScale;
        case AaMode::Auto:
        default: return scale < kAaAutoPixelFromScale;
    }
}

void Renderer::DrawImage(float scale, float tx, float ty, int rotation) {
    if (!rt_ || scale <= 0.0f) return;

    const int level = PickLevel(static_cast<float>(docW_) * scale);
    ID2D1Bitmap* bmp = (level == 0) ? baseBitmap_.Get() : levels_[level].bitmap.Get();
    if (!bmp) return;

    const UINT bw = (level == 0) ? docW_ : levels_[level].w;
    const UINT bh = (level == 0) ? docH_ : levels_[level].h;
    if (bw == 0 || bh == 0) return;
    drawnLevel_ = level;

    // 这一级的位图比最终显示尺寸大，把比例折算回位图自己的坐标系
    const float eff = scale * static_cast<float>(docW_) / static_cast<float>(bw);
    const D2D1_MATRIX_3X2_F m = MakeImageTransform(static_cast<float>(bw), static_cast<float>(bh),
                                                   rotation, eff, tx, ty);
    rt_->SetTransform(m);
    rt_->DrawBitmap(bmp, nullptr, 1.0f,
                    SmoothAtScale(scale) ? D2D1_BITMAP_INTERPOLATION_MODE_LINEAR
                                         : D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    rt_->SetTransform(kIdentity);
}


void Renderer::DrawHint(const std::wstring& text, float width, float height) {
    if (!rt_ || !brush_ || !fmtCenter_) return;
    brush_->SetColor(D2D1::ColorF(0.55f, 0.55f, 0.55f, 1.0f));
    D2D1_RECT_F r = D2D1::RectF(0.0f, 0.0f, width, height);
    rt_->DrawText(text.c_str(), static_cast<UINT32>(text.size()), fmtCenter_.Get(), r, brush_.Get());
}

// ---------- 界面绘制 ----------

float Renderer::MeasureText(const wchar_t* text, UiFont font) const {
    if (!dwrite_ || !text) return 0.0f;
    IDWriteTextFormat* fmt = nullptr;
    switch (font) {
        case UiFont::Menu: fmt = fmtMenu_.Get(); break;
        case UiFont::Tip: fmt = fmtTip_.Get(); break;
        case UiFont::Hint: fmt = fmtHint_.Get(); break;
    }
    if (!fmt) return 0.0f;

    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(text, static_cast<UINT32>(wcslen(text)), fmt, 4096.0f, 4096.0f,
                                         layout.Put())) ||
        !layout) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);
    return metrics.widthIncludingTrailingWhitespace;
}

void Renderer::DrawUiText(const wchar_t* text, UiFont font, const D2D1_RECT_F& rect, D2D1_COLOR_F color,
                          DWRITE_TEXT_ALIGNMENT align) {
    if (!rt_ || !brush_ || !text) return;
    IDWriteTextFormat* fmt = nullptr;
    switch (font) {
        case UiFont::Menu: fmt = fmtMenu_.Get(); break;
        case UiFont::Tip: fmt = fmtTip_.Get(); break;
        case UiFont::Hint: fmt = fmtHint_.Get(); break;
    }
    if (!fmt) return;

    fmt->SetTextAlignment(align);
    brush_->SetColor(color);
    rt_->DrawText(text, static_cast<UINT32>(wcslen(text)), fmt, rect, brush_.Get());
}

void Renderer::FillRectF(const D2D1_RECT_F& rect, D2D1_COLOR_F color) {
    if (!rt_ || !brush_) return;
    brush_->SetColor(color);
    rt_->FillRectangle(rect, brush_.Get());
}

// 一时的提示条（例如"打不开 xxx.webp"）：底部居中、圆角胶囊，2 秒后由主程序清掉。
// 用它代替模态对话框 —— 默认看图程序在翻页时不该被打断。
void Renderer::DrawToast(const std::wstring& text, float width, float height) {
    if (text.empty()) return;
    const float s = uiScale_;
    const float tw = MeasureText(text.c_str(), UiFont::Tip);
    const float h = 26.0f * s;
    const float w = tw + 24.0f * s;
    float left = (width - w) * 0.5f;
    if (left < 6.0f * s) left = 6.0f * s;
    const float top = height - h - 58.0f * s;
    const D2D1_RECT_F box = D2D1::RectF(left, top, left + w, top + h);
    FillRoundRectF(box, h * 0.5f, Rgba(0.13f, 0.13f, 0.14f, 0.92f));
    DrawUiText(text.c_str(), UiFont::Tip, box, Rgba(1.0f, 1.0f, 1.0f, 0.96f),
               DWRITE_TEXT_ALIGNMENT_CENTER);
}

void Renderer::FillRoundRectF(const D2D1_RECT_F& rect, float radius, D2D1_COLOR_F color) {
    if (!rt_ || !brush_) return;
    D2D1_ROUNDED_RECT rr;
    rr.rect = rect;
    rr.radiusX = radius;
    rr.radiusY = radius;
    brush_->SetColor(color);
    rt_->FillRoundedRectangle(rr, brush_.Get());
}

void Renderer::StrokeRoundRectF(const D2D1_RECT_F& rect, float radius, float width, D2D1_COLOR_F color) {
    if (!rt_ || !brush_) return;
    D2D1_ROUNDED_RECT rr;
    rr.rect = rect;
    rr.radiusX = radius;
    rr.radiusY = radius;
    brush_->SetColor(color);
    rt_->DrawRoundedRectangle(rr, brush_.Get(), width);
}

void Renderer::FillCircleF(float cx, float cy, float radius, D2D1_COLOR_F color) {
    if (!rt_ || !brush_) return;
    brush_->SetColor(color);
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brush_.Get());
}

void Renderer::StrokeCircleF(float cx, float cy, float radius, float width, D2D1_COLOR_F color) {
    if (!rt_ || !brush_) return;
    brush_->SetColor(color);
    rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brush_.Get(), width);
}

void Renderer::DrawLineF(float x1, float y1, float x2, float y2, float width, D2D1_COLOR_F color) {
    if (!rt_ || !brush_) return;
    brush_->SetColor(color);
    rt_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush_.Get(), width);
}



void Renderer::DrawToolIcon(int btn, const D2D1_RECT_F& box, D2D1_COLOR_F color) {
    if (!rt_ || !brush_) return;

    const float bw = box.right - box.left;
    const float bh = box.bottom - box.top;
    const float side = (bw < bh ? bw : bh) * (btn == static_cast<int>(ToolBtn::Play) ? 0.56f : 0.70f);
    const float k = side / 24.0f;
    const float ox = (box.left + box.right) * 0.5f - 12.0f * k;
    const float oy = (box.top + box.bottom) * 0.5f - 12.0f * k;

    const float stroke = (k > 1.0f) ? 1.8f * k : 1.8f;
    const auto line = [&](float x1, float y1, float x2, float y2, float w) {
        DrawLineF(ox + x1 * k, oy + y1 * k, ox + x2 * k, oy + y2 * k, w, color);
    };

    const auto circle = [&](float cx, float cy, float r, bool filled, float w) {
        if (filled) {
            FillCircleF(ox + cx * k, oy + cy * k, r * k, color);
        } else {
            StrokeCircleF(ox + cx * k, oy + cy * k, r * k, w, color);
        }
    };
    // 圆弧折线（屏幕坐标，角度为度，顺时针为增）
    const auto arc = [&](float cx, float cy, float r, float degFrom, float degTo, float w) {
        const int segments = 28;
        const float a0 = degFrom * 3.14159265f / 180.0f;
        const float a1 = degTo * 3.14159265f / 180.0f;
        float px = ox + (cx + r * std::cos(a0)) * k;
        float py = oy + (cy + r * std::sin(a0)) * k;
        for (int i = 1; i <= segments; ++i) {
            const float t = a0 + (a1 - a0) * static_cast<float>(i) / segments;
            const float nx = ox + (cx + r * std::cos(t)) * k;
            const float ny = oy + (cy + r * std::sin(t)) * k;
            DrawLineF(px, py, nx, ny, w, color);
            px = nx;
            py = ny;
        }
    };

    switch (static_cast<ToolBtn>(btn)) {
        case ToolBtn::ZoomIn:
        case ToolBtn::ZoomOut: {
            circle(10.0f, 10.0f, 6.2f, false, stroke);
            line(14.4f, 14.4f, 20.0f, 20.0f, stroke + 0.6f);
            line(7.0f, 10.0f, 13.0f, 10.0f, stroke);
            if (static_cast<ToolBtn>(btn) == ToolBtn::ZoomIn) line(10.0f, 7.0f, 10.0f, 13.0f, stroke);
            break;
        }
        case ToolBtn::Fit: {
            // 四角框：通用的“适配/缩放”语义，比一个完整矩形更清晰
            line(4.2f, 8.6f, 4.2f, 4.2f, stroke);
            line(4.2f, 4.2f, 8.6f, 4.2f, stroke);
            line(15.4f, 4.2f, 19.8f, 4.2f, stroke);
            line(19.8f, 4.2f, 19.8f, 8.6f, stroke);
            line(4.2f, 15.4f, 4.2f, 19.8f, stroke);
            line(4.2f, 19.8f, 8.6f, 19.8f, stroke);
            line(15.4f, 19.8f, 19.8f, 19.8f, stroke);
            line(19.8f, 19.8f, 19.8f, 15.4f, stroke);
            break;
        }
        case ToolBtn::Prev: {
            FillRectF(D2D1::RectF(ox + 5.6f * k, oy + 6.2f * k, ox + 7.4f * k, oy + 17.8f * k), color);
            line(15.6f, 6.4f, 9.4f, 12.0f, stroke + 0.4f);
            line(9.4f, 12.0f, 15.6f, 17.6f, stroke + 0.4f);
            break;
        }
        case ToolBtn::Next: {
            FillRectF(D2D1::RectF(ox + 16.6f * k, oy + 6.2f * k, ox + 18.4f * k, oy + 17.8f * k), color);
            line(8.4f, 6.4f, 14.6f, 12.0f, stroke + 0.4f);
            line(14.6f, 12.0f, 8.4f, 17.6f, stroke + 0.4f);
            break;
        }
        case ToolBtn::Play: {
            // 三角形轮廓（不填充），用三段线画
            line(9.6f, 7.2f, 9.6f, 16.8f, stroke + 0.5f);
            line(9.6f, 16.8f, 16.6f, 12.0f, stroke + 0.5f);
            line(16.6f, 12.0f, 9.6f, 7.2f, stroke + 0.5f);
            break;
        }
        case ToolBtn::RotCCW:
        case ToolBtn::RotCW: {
            // 顺时针：缺口朝右；逆时针：缺口朝左 —— 开口方向本身就是方向提示，
            // 两个图标并排时一眼能分出顺逆（对齐照片查看器）。
            // 角度用屏幕坐标：0°=右、90°=下，角度递增即顺时针。
            const bool ccw = (static_cast<ToolBtn>(btn) == ToolBtn::RotCCW);
            const float cx = 12.0f, cy = 12.0f, r = 6.6f;
            const float from = ccw ? 150.0f : 30.0f;      // 从缺口后沿出发
            const float to = ccw ? -150.0f : 330.0f;      // 扫 300°，停在缺口前沿
            arc(cx, cy, r, from, to, stroke);

            // 箭头：末端两条短线组成的 V，落在缺口边上，指向旋转方向。
            // 虚线感（V 的开口略大）在 16px 的按钮里比实心三角更容易认出方向。
            const float t = to * 3.14159265f / 180.0f;
            const float backDeg = to + (ccw ? 26.0f : -26.0f);
            const float tb = backDeg * 3.14159265f / 180.0f;
            const float tipX = cx + r * std::cos(t);
            const float tipY = cy + r * std::sin(t);
            const float baseX = cx + r * std::cos(tb);
            const float baseY = cy + r * std::sin(tb);
            const float nx = std::cos(tb);
            const float ny = std::sin(tb);
            line(tipX, tipY, baseX + nx * 3.1f, baseY + ny * 3.1f, stroke);
            line(tipX, tipY, baseX - nx * 3.1f, baseY - ny * 3.1f, stroke);
            break;
        }
        case ToolBtn::Delete: {
            line(7.4f, 7.4f, 16.6f, 16.6f, stroke + 0.8f);
            line(16.6f, 7.4f, 7.4f, 16.6f, stroke + 0.8f);
            break;
        }
        default:
            break;
    }
}

void Renderer::DrawMenuBar(const UiModel& ui, const UiLayout& layout) {
    if (!rt_ || !brush_ || !layout.hasMenuBar) return;

    const float s = layout.scale;
    const float bottom = static_cast<float>(layout.menuBar.bottom);
    const float right = static_cast<float>(layout.menuBar.right);

    FillRectF(D2D1::RectF(0.0f, 0.0f, right, bottom), AppBackgroundColor());
    DrawLineF(0.0f, bottom - 1.0f, right, bottom - 1.0f, 1.0f, Rgba(0.82f, 0.85f, 0.89f, 1.0f));

    const D2D1_COLOR_F textColor = Rgba(0.12f, 0.12f, 0.12f, 1.0f);
    const D2D1_COLOR_F hoverBg = Rgba(0.53f, 0.70f, 0.88f, 0.30f);
    const float padX = 10.0f * s;

    if (ui.hoverMenu == 0) FillRectF(layout.fileItem, hoverBg);
    if (ui.hoverMenu == 1) FillRectF(layout.openItem, hoverBg);
    if (ui.hoverMenu == 2) FillRectF(layout.settingsItem, hoverBg);
    if (ui.hoverMenu == 3) FillRoundRectF(layout.helpBtn, 3.0f * s, hoverBg);

    DrawUiText(L"文件(F)",
               UiFont::Menu,
               D2D1::RectF(layout.fileItem.left + padX, 0.0f, layout.fileItem.right, bottom),
               textColor, DWRITE_TEXT_ALIGNMENT_LEADING);
    DrawUiText(L"打开(O)",
               UiFont::Menu,
               D2D1::RectF(layout.openItem.left + padX, 0.0f, layout.openItem.right, bottom),
               textColor, DWRITE_TEXT_ALIGNMENT_LEADING);
    DrawUiText(L"设置(S)",
               UiFont::Menu,
               D2D1::RectF(layout.settingsItem.left + padX, 0.0f, layout.settingsItem.right, bottom),
               textColor, DWRITE_TEXT_ALIGNMENT_LEADING);

    DrawUiText(L"?", UiFont::Menu, layout.helpBtn, Rgba(0.30f, 0.30f, 0.30f, 1.0f),
               DWRITE_TEXT_ALIGNMENT_CENTER);
}

void Renderer::DrawToolBar(const UiModel& ui, const UiLayout& layout) {
    if (!rt_ || !brush_) return;

    const float a = 1.0f;   // 常驻显示，不做淡入淡出

    const float s = layout.scale;
    const D2D1_RECT_F& bar = layout.toolbar;
    const float barH = bar.bottom - bar.top;

    FillRoundRectF(bar, barH * 0.5f, Rgba(0.235f, 0.235f, 0.243f, 1.0f));

    for (int i = 0; i < static_cast<int>(ToolBtn::Count); ++i) {
        const D2D1_RECT_F& b = layout.buttons[i];
        // 空矩形 = 这一档不显示这颗按钮（幻灯片模式下只留上一张 / 幻灯片 / 下一张）
        if (b.right <= b.left || b.bottom <= b.top) continue;

        bool enabled = true;
        if (i == static_cast<int>(ToolBtn::Prev)) enabled = ui.canPrev;
        if (i == static_cast<int>(ToolBtn::Next)) enabled = ui.canNext;
        if (i == static_cast<int>(ToolBtn::Delete)) enabled = ui.canDelete;

        if (i != static_cast<int>(ToolBtn::Play)) {
            if (i == ui.pressedBtn) {
                FillRoundRectF(Inflate(b, -2.0f * s), 6.0f * s, Rgba(1.0f, 1.0f, 1.0f, 0.26f * a));
            } else if (i == ui.hoverBtn && enabled) {
                FillRoundRectF(Inflate(b, -2.0f * s), 6.0f * s, Rgba(1.0f, 1.0f, 1.0f, 0.15f * a));
            }
        }

        D2D1_COLOR_F iconColor;
        if (i == static_cast<int>(ToolBtn::Delete)) {
            iconColor = enabled ? Rgba(0.94f, 0.36f, 0.34f, a) : Rgba(0.94f, 0.36f, 0.34f, 0.32f * a);
        } else {
            iconColor = enabled ? Rgba(0.97f, 0.97f, 0.97f, a) : Rgba(0.97f, 0.97f, 0.97f, 0.30f * a);
        }

        if (i == static_cast<int>(ToolBtn::Play)) {
            const float cx = (b.left + b.right) * 0.5f;
            const float cy = (b.top + b.bottom) * 0.5f;
            const float r = (b.right - b.left) * 0.5f;
            const bool active = ui.slideshow;
            FillCircleF(cx, cy, r, active ? Rgba(0.85f, 0.28f, 0.24f, 0.98f * a)
                                          : Rgba(0.13f, 0.43f, 0.79f, 0.98f * a));
            StrokeCircleF(cx, cy, r - 1.2f * s, 1.6f * s, Rgba(1.0f, 1.0f, 1.0f, 0.90f * a));
            if (i == ui.hoverBtn) {
                FillCircleF(cx, cy, r, Rgba(1.0f, 1.0f, 1.0f, 0.12f * a));
            }
            if (ui.slideshow) {
                // 放映中：方块 = 停止（再点一下退出放映）
                const float side = r * 0.60f;
                FillRectF(D2D1::RectF(cx - side * 0.5f, cy - side * 0.5f, cx + side * 0.5f,
                                      cy + side * 0.5f),
                          Rgba(1.0f, 1.0f, 1.0f, a));
            } else {
                DrawToolIcon(i, b, Rgba(1.0f, 1.0f, 1.0f, a));
            }
        } else {
            DrawToolIcon(i, b, iconColor);
        }
    }

    // 悬停提示气泡
    if (ui.tipBtn >= 0 && ui.tipBtn < static_cast<int>(ToolBtn::Count)) {
        const wchar_t* label = (ui.slideshow && ui.tipBtn == static_cast<int>(ToolBtn::Play))
                                   ? L"停止放映"
                                   : ToolButtonLabel(ui.tipBtn, ui.fitMode);
        if (label[0]) {
            const float tw = MeasureText(label, UiFont::Tip);
            const float tipH = 24.0f * s;
            const float tipW = tw + 18.0f * s;
            const D2D1_RECT_F& b = layout.buttons[ui.tipBtn];
            const float cx = (b.left + b.right) * 0.5f;
            float left = cx - tipW * 0.5f;
            const float top = bar.top - tipH - 8.0f * s;
            if (left < 4.0f * s) left = 4.0f * s;
            if (left + tipW > layout.toolbar.right + 200.0f * s) left = layout.toolbar.right + 200.0f * s - tipW;

            const D2D1_RECT_F tipRect = D2D1::RectF(left, top, left + tipW, top + tipH);
            FillRoundRectF(tipRect, 4.0f * s, Rgba(0.16f, 0.16f, 0.17f, 0.92f * a));
            DrawUiText(label, UiFont::Tip, tipRect, Rgba(1.0f, 1.0f, 1.0f, 0.95f * a),
                       DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }
}

HRESULT Renderer::End() {
    if (!rt_) return S_OK;
    const HRESULT hr = rt_->EndDraw();
    if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) DiscardDevice();
    return hr;
}
