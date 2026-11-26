#include "animation.h"

#include <cstring>

namespace {

// GIF 的延时以 1/100 秒为单位。0 和 1 在规范里的意思是"尽快"，
// 浏览器一律当成 100ms —— 不这么办，有些 GIF 会闪得像接触不良。
constexpr UINT kMinSaneDelayCs = 2;          // 少于 2 厘秒（20ms）按 100ms 处理
constexpr UINT kDefaultDelayMs = 100;

UINT DelayFromCentiseconds(UINT cs) {
    if (cs < kMinSaneDelayCs) return kDefaultDelayMs;
    return cs * 10u;
}

bool ReadUint(IWICMetadataQueryReader* meta, const wchar_t* name, UINT& out) {
    if (!meta) return false;
    PROPVARIANT v;
    PropVariantInit(&v);
    bool ok = false;
    if (SUCCEEDED(meta->GetMetadataByName(name, &v))) {
        switch (v.vt) {
            case VT_UI1: out = v.bVal; ok = true; break;
            case VT_UI2: out = v.uiVal; ok = true; break;
            case VT_UI4: out = v.ulVal; ok = true; break;
            case VT_I2: if (v.iVal >= 0) { out = static_cast<UINT>(v.iVal); ok = true; } break;
            case VT_I4: if (v.lVal >= 0) { out = static_cast<UINT>(v.lVal); ok = true; } break;
            case VT_BOOL: out = v.boolVal ? 1u : 0u; ok = true; break;
            default: break;
        }
    }
    PropVariantClear(&v);
    return ok;
}

// disposal 的规范外取值一律按"保留"处理
int DisposeKind(UINT raw) {
    switch (raw) {
        case 2: return 2;
        case 3: return 3;
        default: return 1;
    }
}

}  // namespace

void Animation::Close() {
    decoder_.Reset();
    frames_.clear();
    frames_.shrink_to_fit();
    width_ = 0;
    height_ = 0;
    canvas_.clear();
    canvas_.shrink_to_fit();
    current_ = -1;
    backup_.clear();
    backup_.shrink_to_fit();
    backupValid_ = false;
    backupLeft_ = backupTop_ = backupWidth_ = backupHeight_ = 0;
}

bool Animation::Open(IWICImagingFactory* wic, const std::wstring& path) {
    Close();
    if (!wic || path.empty()) return false;

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, decoder.Put())) ||
        !decoder) {
        return false;
    }

    // 只有 GIF 才是"会动的图"。多页 TIFF、多尺寸 ICO 也是多帧，可它们不是动画：
    // 自动往下翻只会让人莫名其妙（原版照片查看器同样只显示第一页）。
    GUID container{};
    if (FAILED(decoder->GetContainerFormat(&container)) ||
        !IsEqualGUID(container, GUID_ContainerFormatGif)) {
        return false;
    }

    UINT count = 0;
    if (FAILED(decoder->GetFrameCount(&count)) || count < 2) return false;

    ComPtr<IWICBitmapFrameDecode> first;
    UINT w = 0;
    UINT h = 0;
    if (FAILED(decoder->GetFrame(0, first.Put())) || !first || FAILED(first->GetSize(&w, &h)) ||
        w == 0 || h == 0) {
        return false;
    }
    if (static_cast<unsigned long long>(w) * h > kMaxCanvasPixels) return false;

    decoder_ = std::move(decoder);
    width_ = w;
    height_ = h;

    if (!ReadFrames(wic)) {
        Close();
        return false;
    }
    canvas_.assign(static_cast<size_t>(width_) * height_ * 4u, 0);
    current_ = -1;
    return true;
}

bool Animation::ReadFrames(IWICImagingFactory*) {
    UINT count = 0;
    if (FAILED(decoder_->GetFrameCount(&count))) return false;

    frames_.clear();
    frames_.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder_->GetFrame(i, frame.Put())) || !frame) return false;

        // WIC 给的是"这一帧自己的像素"，尺寸就是帧矩形的尺寸（实测过：子矩形帧回来就是小图）
        UINT fw = width_;
        UINT fh = height_;
        if (FAILED(frame->GetSize(&fw, &fh)) || fw == 0 || fh == 0) return false;

        Frame f;
        f.width = fw;
        f.height = fh;
        f.delayMs = kDefaultDelayMs;

        ComPtr<IWICMetadataQueryReader> meta;
        if (SUCCEEDED(frame->GetMetadataQueryReader(meta.Put())) && meta) {
            UINT left = 0;
            UINT top = 0;
            UINT delayCs = 10;
            UINT disposal = 1;
            if (ReadUint(meta.Get(), L"/imgdesc/Left", left) &&
                ReadUint(meta.Get(), L"/imgdesc/Top", top)) {
                f.left = left;
                f.top = top;
            }
            if (ReadUint(meta.Get(), L"/grctlext/Delay", delayCs)) f.delayMs = DelayFromCentiseconds(delayCs);
            if (ReadUint(meta.Get(), L"/grctlext/Disposal", disposal)) f.disposal = DisposeKind(disposal);
        }

        // 位置或尺寸越界的坏文件：钳进画布，别让后面的合成都去越界读写
        if (f.left >= width_) f.left = 0;
        if (f.top >= height_) f.top = 0;
        f.width = std::min(f.width, width_ - f.left);
        f.height = std::min(f.height, height_ - f.top);
        if (f.width == 0 || f.height == 0) {
            f.left = 0;
            f.top = 0;
            f.width = std::min(fw, width_);
            f.height = std::min(fh, height_);
        }

        frames_.push_back(f);
    }
    return frames_.size() > 1;
}

UINT Animation::DelayMs(UINT index) const {
    if (index >= frames_.size()) return kDefaultDelayMs;
    return frames_[index].delayMs;
}

bool Animation::DecodeFramePixels(IWICImagingFactory* wic, UINT index, std::vector<BYTE>& pixels,
                                  UINT& w, UINT& h) {
    if (!decoder_ || !wic) return false;

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder_->GetFrame(index, frame.Put())) || !frame) return false;

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(conv.Put())) || !conv) return false;
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }
    if (FAILED(conv->GetSize(&w, &h)) || w == 0 || h == 0) return false;

    pixels.assign(static_cast<size_t>(w) * h * 4u, 0);
    if (FAILED(conv->CopyPixels(nullptr, w * 4u, static_cast<UINT>(pixels.size()), pixels.data()))) {
        return false;
    }
    return true;
}

void Animation::Restart() {
    canvas_.assign(canvas_.size(), 0);
    current_ = -1;
    backupValid_ = false;
}

void Animation::Blit(const Frame& f, const std::vector<BYTE>& pixels, UINT w, UINT h) {
    const UINT copyW = std::min(f.width, w);
    const UINT copyH = std::min(f.height, h);
    if (copyW == 0 || copyH == 0) return;

    const size_t dstStride = static_cast<size_t>(width_) * 4u;
    const size_t srcStride = static_cast<size_t>(w) * 4u;
    for (UINT y = 0; y < copyH; ++y) {
        BYTE* dst = canvas_.data() + static_cast<size_t>(f.top + y) * dstStride +
                    static_cast<size_t>(f.left) * 4u;
        const BYTE* src = pixels.data() + static_cast<size_t>(y) * srcStride;
        for (UINT x = 0; x < copyW; ++x, dst += 4, src += 4) {
            const BYTE a = src[3];
            if (a == 0) continue;   // 透明像素不遮住底下的内容
            if (a == 255) {
                dst[0] = src[0];
                dst[1] = src[1];
                dst[2] = src[2];
                dst[3] = 255;
                continue;
            }
            // 预乘 alpha 的 source-over：dst = src + dst * (1 - a)
            const UINT inv = 255u - a;
            dst[0] = static_cast<BYTE>(src[0] + (dst[0] * inv + 127u) / 255u);
            dst[1] = static_cast<BYTE>(src[1] + (dst[1] * inv + 127u) / 255u);
            dst[2] = static_cast<BYTE>(src[2] + (dst[2] * inv + 127u) / 255u);
            dst[3] = static_cast<BYTE>(a + (dst[3] * inv + 127u) / 255u);
        }
    }
}

void Animation::ClearRect(const Frame& f) {
    if (f.width == 0 || f.height == 0 || canvas_.empty()) return;
    const size_t stride = static_cast<size_t>(width_) * 4u;
    for (UINT y = 0; y < f.height; ++y) {
        BYTE* row = canvas_.data() + static_cast<size_t>(f.top + y) * stride +
                    static_cast<size_t>(f.left) * 4u;
        memset(row, 0, static_cast<size_t>(f.width) * 4u);
    }
}

void Animation::SaveBackup(const Frame& f) {
    backupLeft_ = f.left;
    backupTop_ = f.top;
    backupWidth_ = f.width;
    backupHeight_ = f.height;
    backup_.resize(static_cast<size_t>(f.width) * f.height * 4u);
    const size_t stride = static_cast<size_t>(width_) * 4u;
    const size_t rowBytes = static_cast<size_t>(f.width) * 4u;
    for (UINT y = 0; y < f.height; ++y) {
        memcpy(backup_.data() + static_cast<size_t>(y) * rowBytes,
               canvas_.data() + static_cast<size_t>(backupTop_ + y) * stride +
                   static_cast<size_t>(backupLeft_) * 4u,
               rowBytes);
    }
    backupValid_ = true;
}

void Animation::RestoreBackup(const Frame& f) {
    if (!backupValid_ || f.width != backupWidth_ || f.height != backupHeight_) {
        // 备份对不上（坏文件）：当成"恢复背景"，至少不会把上一帧的残影留在画布上
        ClearRect(f);
        return;
    }
    const size_t stride = static_cast<size_t>(width_) * 4u;
    const size_t rowBytes = static_cast<size_t>(f.width) * 4u;
    for (UINT y = 0; y < f.height; ++y) {
        memcpy(canvas_.data() + static_cast<size_t>(f.top + y) * stride +
                   static_cast<size_t>(f.left) * 4u,
               backup_.data() + static_cast<size_t>(y) * rowBytes, rowBytes);
    }
    backupValid_ = false;
}

void Animation::ApplyDisposal(const Frame& f) {
    if (f.disposal == 2) {
        // "恢复背景"：GIF 规范说是铺背景色，但现代查看器（含浏览器）一律当透明处理，
        // 否则带透明的动画会出现一块死色。这里跟浏览器一致。
        ClearRect(f);
        backupValid_ = false;
    } else if (f.disposal == 3) {
        RestoreBackup(f);
    }
}

bool Animation::RenderFrame(IWICImagingFactory* wic, UINT index, std::vector<BYTE>& out) {
    if (!Valid() || index >= frames_.size()) return false;
    if (canvas_.size() != static_cast<size_t>(width_) * height_ * 4u) return false;

    if (current_ < 0 || current_ > static_cast<int>(index)) Restart();

    // 注意用带符号的比较：current_ 的 -1 是"还没画过"，转成无符号会变成 40 亿
    while (current_ < static_cast<int>(index)) {
        const UINT next = static_cast<UINT>(current_) + 1;

        // 先让上一帧"退场"（disposal），再把这一帧贴上来 —— 顺序反了就会把该清掉的留下
        if (current_ >= 0) ApplyDisposal(frames_[static_cast<size_t>(current_)]);

        std::vector<BYTE> pixels;
        UINT w = 0;
        UINT h = 0;
        if (!DecodeFramePixels(wic, next, pixels, w, h)) {
            Restart();
            return false;
        }

        // disposal = 3 的帧，要在画上去之前先记住这块地方原本长什么样
        if (frames_[next].disposal == 3) SaveBackup(frames_[next]);

        Blit(frames_[next], pixels, w, h);
        current_ = static_cast<int>(next);
    }

    out = canvas_;
    return true;
}
