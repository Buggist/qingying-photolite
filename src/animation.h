// 轻影 PhotoLite —— 动画（逐帧解码 + 画布合成），GIF 与 WebP 共用这一套
//
// 为什么不能"每帧直接整屏画"：
//   动图的帧不一定覆盖整屏。常见做法是第 1 帧画整屏、后面每帧只画变动的那个小方块，
//   靠 disposal（GIF）/ dispose+blend（WebP）决定这块地方下一帧该保留、还是清掉、还是恢复成更早的样子。
//   把子矩形帧当成整屏来画，轻则位置错乱，重则整张图被缩到方块大小。
//
// 所以这里自己维护一张"画布"：按帧矩形的偏移把每帧贴上去、按各自规则处理清理，
// 交给渲染层的永远是画布尺寸的完整像素。缩放、旋转、保存、复制因此都不用改。
//
// 结构：Animation 是门面，真正干活的是 AnimationSource（帧源）。
//   · GifAnimationSource  —— 走 WIC 的 GIF 解码器（Windows 自带）
//   · WebpAnimationSource —— 走我们自带的 libwebp（系统那个解码器在很多机器上是空壳）
#pragma once

#include "common.h"

#include <memory>
#include <wincodec.h>

// 一帧的几何与时序（自检报告与排错要用；渲染本身不依赖它）
struct AnimationFrameInfo {
    UINT left = 0;
    UINT top = 0;
    UINT width = 0;
    UINT height = 0;
    UINT delayMs = 100;
    int disposal = 1;   // GIF: 1 保留 / 2 恢复背景 / 3 恢复上一帧；WebP: 0 无 / 1 恢复背景
};

// 帧源：回答"有几帧、每帧停多久、第 N 帧长什么样"
class AnimationSource {
public:
    virtual ~AnimationSource() = default;

    virtual bool Valid() const = 0;
    virtual UINT FrameCount() const = 0;
    virtual UINT Width() const = 0;
    virtual UINT Height() const = 0;
    // 这一帧该显示多久（毫秒）；越界返回默认值
    virtual UINT DelayMs(UINT index) const = 0;
    // 几何与时序（越界返回零值）
    virtual void GetFrameInfo(UINT index, AnimationFrameInfo& out) const = 0;
    // 合成第 index 帧到 out：画布尺寸的 32bppPBGRA。
    // 顺序播放时只解码新增的帧；往回跳会从头重放（合成天生是单向的）。
    virtual bool RenderFrame(UINT index, std::vector<BYTE>& out) = 0;
};

class Animation {
public:
    // 画布像素上限：超过这个数就当静态图处理。动图规范允许 65535×65535，
    // 照字面申请是十几个 GB —— 看图软件不该为了一个坏文件把内存吃干。
    static constexpr unsigned long long kMaxCanvasPixels = 64ull * 1024ull * 1024ull;

    // 打开并识别帧源（先试 GIF，再试 WebP）。返回 true 表示"确实是多帧动画"。
    bool Open(IWICImagingFactory* wic, const std::wstring& path);
    void Close();

    bool Valid() const { return source_ && source_->Valid(); }
    UINT FrameCount() const { return source_ ? source_->FrameCount() : 0; }
    UINT Width() const { return source_ ? source_->Width() : 0; }
    UINT Height() const { return source_ ? source_->Height() : 0; }
    UINT DelayMs(UINT index) const;
    void GetFrameInfo(UINT index, AnimationFrameInfo& out) const;
    bool RenderFrame(UINT index, std::vector<BYTE>& out);

private:
    std::unique_ptr<AnimationSource> source_;
};

// 帧源的工厂（GIF 在 animation.cpp，WebP 在 webp.cpp）
std::unique_ptr<AnimationSource> CreateGifAnimation(IWICImagingFactory* wic,
                                                    const std::wstring& path);
std::unique_ptr<AnimationSource> CreateWebpAnimation(const std::wstring& path);
