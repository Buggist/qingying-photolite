// 轻影 PhotoLite —— 渲染层（Direct2D + DirectWrite）
#pragma once

#include "common.h"
#include "ui.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>

// 视图变换：屏幕坐标 = 图像坐标 * scale + (tx, ty)
struct View {
    float scale = 1.0f;
    float tx = 0.0f;
    float ty = 0.0f;
    bool fitMode = true;
};

struct Overlay {
    std::wstring title;
    std::wstring counter;
    std::wstring zoom;
    float alpha = 1.0f;
};

// 图像绘制变换（渲染与离屏自检共用，保证两条路径一致）
D2D1_MATRIX_3X2_F MakeImageTransform(float bmpW, float bmpH, int rotation, float scale, float tx,
                                     float ty);

// 原版照片查看器的背景色（#EEF3FA，从截图上取色得到）
D2D1_COLOR_F AppBackgroundColor();

enum class UiFont { Menu, Tip, Hint };

class Renderer {
public:
    ~Renderer();

    bool Init(HWND hwnd);   // hwnd 可为 nullptr（离屏渲染模式）
    void Shutdown();

    // 离屏模式：挂到外部渲染目标（自检用），像素尺寸用于日志
    bool AttachTarget(ID2D1RenderTarget* target);

    bool Resize(UINT width, UINT height);
    void DiscardDevice();

    // 设置绘制来源：base 为全分辨率，mip 为可选的降采样副本
    void SetSource(IWICBitmapSource* base, IWICBitmapSource* mip, UINT mipW, UINT mipH);
    void InvalidateBitmaps();

    bool HasBitmap() const { return static_cast<bool>(bitmap_); }
    UINT BitmapWidth() const { return bmpW_; }
    UINT BitmapHeight() const { return bmpH_; }

    bool Begin();
    void Clear(D2D1_COLOR_F color);
    void DrawImage(float effectiveScale, float tx, float ty, int rotation);
    void DrawOverlay(const Overlay& overlay, float width, float height);
    void DrawHint(const std::wstring& text, float width, float height);
    HRESULT End();

    // ---- 界面绘制（菜单条 / 工具条）----
    float MeasureText(const wchar_t* text, UiFont font) const;
    void DrawUiText(const wchar_t* text, UiFont font, const D2D1_RECT_F& rect, D2D1_COLOR_F color,
                    DWRITE_TEXT_ALIGNMENT align);

    void FillRectF(const D2D1_RECT_F& rect, D2D1_COLOR_F color);
    void FillRoundRectF(const D2D1_RECT_F& rect, float radius, D2D1_COLOR_F color);
    void StrokeRoundRectF(const D2D1_RECT_F& rect, float radius, float width, D2D1_COLOR_F color);
    void FillCircleF(float cx, float cy, float radius, D2D1_COLOR_F color);
    void StrokeCircleF(float cx, float cy, float radius, float width, D2D1_COLOR_F color);
    void DrawLineF(float x1, float y1, float x2, float y2, float width, D2D1_COLOR_F color);
    void FillTriangleF(const D2D1_POINT_2F& a, const D2D1_POINT_2F& b, const D2D1_POINT_2F& c,
                       D2D1_COLOR_F color);

    // btn = ToolBtn；box 为该按钮的命中区，图标画在中心
    void DrawToolIcon(int btn, const D2D1_RECT_F& box, D2D1_COLOR_F color);

    void DrawMenuBar(const UiModel& model, const UiLayout& layout);
    void DrawToolBar(const UiModel& model, const UiLayout& layout);

    void SetUiScale(float scale);

private:
    bool EnsureDevice();
    bool RebuildBitmaps();
    bool EnsureBrush();
    bool EnsureUnitTriangle();
    void RecreateTextFormats();

    HWND hwnd_ = nullptr;
    float uiScale_ = 1.0f;

    ComPtr<ID2D1Factory> factory_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<ID2D1HwndRenderTarget> hwndRt_;
    ComPtr<ID2D1RenderTarget> rt_;
    ComPtr<ID2D1SolidColorBrush> brush_;

    ComPtr<IDWriteTextFormat> fmtLeft_;
    ComPtr<IDWriteTextFormat> fmtRight_;
    ComPtr<IDWriteTextFormat> fmtCenter_;
    ComPtr<IDWriteTextFormat> fmtMenu_;
    ComPtr<IDWriteTextFormat> fmtTip_;
    ComPtr<IDWriteTextFormat> fmtHint_;

    ComPtr<IWICBitmapSource> srcBase_;
    ComPtr<IWICBitmapSource> srcMip_;
    UINT srcMipW_ = 0;
    UINT srcMipH_ = 0;
    bool srcDirty_ = true;

    ComPtr<ID2D1Bitmap> bitmap_;
    UINT bmpW_ = 0;
    UINT bmpH_ = 0;

    ComPtr<ID2D1PathGeometry> unitTri_;   // 预先建好的单位三角形（绘制期间不能新建几何体）
};
