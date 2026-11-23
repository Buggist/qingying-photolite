// 轻影 PhotoLite —— 渲染层（Direct2D + DirectWrite）
#pragma once

#include "common.h"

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
    void Clear();
    void DrawImage(float effectiveScale, float tx, float ty, int rotation);
    void DrawOverlay(const Overlay& overlay, float width, float height);
    void DrawHint(const std::wstring& text, float width, float height);
    HRESULT End();

    void SetUiScale(float scale);

private:
    bool EnsureDevice();
    bool RebuildBitmaps();
    bool EnsureBrush();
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

    ComPtr<IWICBitmapSource> srcBase_;
    ComPtr<IWICBitmapSource> srcMip_;
    UINT srcMipW_ = 0;
    UINT srcMipH_ = 0;
    bool srcDirty_ = true;

    ComPtr<ID2D1Bitmap> bitmap_;
    UINT bmpW_ = 0;
    UINT bmpH_ = 0;
};
