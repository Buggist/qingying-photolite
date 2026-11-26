// 轻影 PhotoLite —— GIF 动画（逐帧解码 + 画布合成）
//
// 为什么不能"每帧直接整屏画"：
//   GIF 里的帧不一定覆盖整屏。常见做法是第 1 帧画整屏、后面每帧只画变动的那个小方块，
//   靠 disposal method 决定这块地方下一帧该保留、还是清掉、还是恢复成更早的样子。
//   把子矩形帧当成整屏来画，轻则位置错乱，重则整张图被缩到方块大小。
//
// 所以这里自己维护一张"画布"：按 imgdesc 的偏移把每帧贴上去、按 disposal 处理清理，
// 交给渲染层的永远是画布尺寸的完整像素。缩放、旋转、保存、复制因此都不用改。
#pragma once

#include "common.h"

#include <wincodec.h>

class Animation {
public:
    // 一帧在画布上的位置与停留时间
    struct Frame {
        UINT left = 0;
        UINT top = 0;
        UINT width = 0;
        UINT height = 0;
        UINT delayMs = 100;
        int disposal = 1;   // 1 = 保留，2 = 恢复背景，3 = 恢复上一帧
    };

    // 画布像素上限：超过这个数就当静态图处理。GIF 规范允许 65535×65535，
    // 照字面申请是十几个 GB —— 看图软件不该为了一个坏文件把内存吃干。
    static constexpr unsigned long long kMaxCanvasPixels = 64ull * 1024ull * 1024ull;

    void Close();

    // 打开并读帧表。返回 true 表示"确实是多帧 GIF"；否则调用方照旧走单帧路径。
    // 失败时不保留任何资源，也不会破坏已经打开的动画。
    bool Open(IWICImagingFactory* wic, const std::wstring& path);

    bool Valid() const { return static_cast<bool>(decoder_) && frames_.size() > 1; }
    UINT FrameCount() const { return static_cast<UINT>(frames_.size()); }
    UINT Width() const { return width_; }
    UINT Height() const { return height_; }
    const Frame& GetFrame(UINT index) const { return frames_[index]; }
    UINT DelayMs(UINT index) const;

    // 合成第 index 帧，out 是画布尺寸的 32bppPBGRA 像素。
    // 顺序播放时只解码新增的那几帧；往回跳会从头重放（GIF 的合成天生是单向的）。
    bool RenderFrame(IWICImagingFactory* wic, UINT index, std::vector<BYTE>& out);

private:
    bool ReadFrames(IWICImagingFactory* wic);
    bool DecodeFramePixels(IWICImagingFactory* wic, UINT index, std::vector<BYTE>& pixels, UINT& w,
                           UINT& h);
    void Restart();
    void ApplyDisposal(const Frame& frame);
    void SaveBackup(const Frame& frame);
    void RestoreBackup(const Frame& frame);
    void ClearRect(const Frame& frame);
    void Blit(const Frame& frame, const std::vector<BYTE>& pixels, UINT w, UINT h);

    ComPtr<IWICBitmapDecoder> decoder_;
    std::vector<Frame> frames_;
    UINT width_ = 0;
    UINT height_ = 0;

    std::vector<BYTE> canvas_;      // 当前显示状态（画布尺寸）
    int current_ = -1;              // canvas_ 对应第几帧；-1 表示还没画过

    // disposal = 3（恢复上一帧）要用的"画之前的样子"，只存那一帧自己的矩形
    std::vector<BYTE> backup_;
    UINT backupLeft_ = 0;
    UINT backupTop_ = 0;
    UINT backupWidth_ = 0;
    UINT backupHeight_ = 0;
    bool backupValid_ = false;
};
