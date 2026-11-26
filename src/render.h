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


// 图像绘制变换（渲染与离屏自检共用，保证两条路径一致）
D2D1_MATRIX_3X2_F MakeImageTransform(float bmpW, float bmpH, int rotation, float scale, float tx,
                                     float ty);

// 原版照片查看器的背景色（#EEF3FA，从截图上取色得到）
D2D1_COLOR_F AppBackgroundColor();

enum class UiFont { Menu, Tip, Hint };

// 缩放采样策略（对应 设置 → 抗锯齿 的四档）
//   Auto    = 自适应：缩小时线性插值，放大到"看清像素"的倍数后切最近邻
//   Smooth  = 永远线性插值（照片看起来最顺滑）
//   Off     = 永远最近邻，且强制 0 级全分辨率（按像素查看）
//   Classic = 仿原版照片查看器：不超过 100% 用线性插值，超过 100% 立刻关掉
enum class AaMode { Auto = 0, Smooth = 1, Off = 2, Classic = 3 };

// 自动档从哪个显示倍数起改用最近邻。一个源像素已经占据 2×2 屏幕像素之后，
// 双线性只会把每个像素抹成一片模糊过渡，反而不利于看清细节；
// 低于这个倍数时最近邻又会出现明显锯齿。所以 2.0 是"两种插值的分界点"。
inline constexpr float kAaAutoPixelFromScale = 2.0f;

// 原版档的分界：实测照片查看器在 100% 以上就关掉平滑（等于把插值阈值放到 1.0）
inline constexpr float kAaClassicPixelFromScale = 1.0f;

class Renderer {
public:
    ~Renderer();

    bool Init(HWND hwnd);   // hwnd 可为 nullptr（离屏渲染模式）
    void Shutdown();

    // 离屏模式：挂到外部渲染目标（自检用），像素尺寸用于日志
    bool AttachTarget(ID2D1RenderTarget* target);

    bool Resize(UINT width, UINT height);
    void DiscardDevice();

    // ---- 图像来源 ----
    // 0 级 = 全分辨率（WIC 解码器）；1..kMaxMipLevel = 后台预生成的 1/2^k 级。
    // DrawImage 会按当前缩放自动挑"分辨率刚好够用"的那一级，调用方不必自己折算比例。
    void SetBaseSource(IWICBitmapSource* base);
    // 动画：直接推一帧画布像素当 0 级。尺寸不变时原地更新位图，不重建对象；
    // 像素自己也留一份，设备丢失后能据此重建（和金字塔各级同样的做法）。
    void SetBasePixels(std::vector<BYTE>&& pixels, UINT width, UINT height);
    void SetDocumentSize(UINT width, UINT height);   // 没有 0 级像素时给出文档尺寸（自检用）
    bool SetLevelPixels(int level, std::vector<BYTE>&& pixels, UINT width, UINT height);
    void ClearLevels();

    bool HasDrawable() const;
    int LastDrawnLevel() const { return drawnLevel_; }
    UINT LevelWidth(int level) const;
    void InvalidateBitmaps();

    bool Begin();
    void Clear(D2D1_COLOR_F color);
    void DrawImage(float scale, float tx, float ty, int rotation);
    void DrawHint(const std::wstring& text, float width, float height);
    // 一时的提示条（非模态），底部居中
    void DrawToast(const std::wstring& text, float width, float height);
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


    // btn = ToolBtn；box 为该按钮的命中区，图标画在中心
    void DrawToolIcon(int btn, const D2D1_RECT_F& box, D2D1_COLOR_F color);

    void DrawMenuBar(const UiModel& model, const UiLayout& layout);
    void DrawToolBar(const UiModel& model, const UiLayout& layout);

    void SetUiScale(float scale);
    void SetAaMode(AaMode mode);
    AaMode GetAaMode() const { return aaMode_; }
    // 当前模式下，这一显示倍数是否该走线性插值（自动档据此判断）
    bool SmoothAtScale(float scale) const;

private:
    bool EnsureDevice();
    bool EnsureBitmaps();
    bool EnsureBrush();
    void RecreateTextFormats();

    // 每个显示比例该用哪一级：在所有"宽度还够用"的级别里挑分辨率最低的那级
    int PickLevel(float needWidth) const;

    HWND hwnd_ = nullptr;
    float uiScale_ = 1.0f;
    AaMode aaMode_ = AaMode::Auto;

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

    static constexpr int kMaxMipLevel = 8;

    struct Level {
        std::vector<BYTE> pixels;      // 保留一份像素，设备丢失后据此重建位图
        ComPtr<ID2D1Bitmap> bitmap;
        UINT w = 0;
        UINT h = 0;
    };

    // 0 级：全分辨率
    ComPtr<IWICBitmapSource> baseSrc_;
    ComPtr<ID2D1Bitmap> baseBitmap_;
    bool baseDirty_ = true;

    // 0 级走"推像素"这条路时（动画）的像素副本与尺寸
    std::vector<BYTE> basePixels_;
    UINT basePixelsW_ = 0;
    UINT basePixelsH_ = 0;

    // 文档像素尺寸（各级宽度、命中级别都以它为基准）
    UINT docW_ = 0;
    UINT docH_ = 0;

    Level levels_[kMaxMipLevel + 1];
    int drawnLevel_ = 0;
};
