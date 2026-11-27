// WebP 解码：Windows 自带的 WIC 解码器在很多机器上只是空壳（本机 MSWebp.dll
// 只有 35KB，任何 webp 都返回 0x88982F8B 初始化失败），所以静态图和动画都自带
// libwebp 解码，不依赖系统组件。
//
// 两条路径：
//   静态图 —— WebPDecodeBGRAInto 解整文件（输出非预乘，自己预乘成 PBGRA）
//   动画   —— WebPAnimDecoder 直接给"已合成好的整画布"（MODE_bgrA 自带预乘），
//             帧位移 / 混合 / 处置全部由 libwebp 按格式规定处理，不自己拼
#include "webp.h"

#include "animation.h"

#include <webp/decode.h>
#include <webp/demux.h>

#include <algorithm>
#include <cwctype>

namespace {

constexpr UINT kDefaultDelayMs = 100;
// 与动画画布同一个上限：坏文件不该把内存吃干
constexpr unsigned long long kMaxPixels = 64ull * 1024ull * 1024ull;

std::wstring LowerExt(const std::wstring& path) {
    const size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return std::wstring();
    const size_t sep = path.find_last_of(L"\\/");
    if (sep != std::wstring::npos && dot < sep) return std::wstring();
    std::wstring ext = path.substr(dot);
    for (wchar_t& c : ext) c = static_cast<wchar_t>(towlower(c));
    return ext;
}

bool ReadFileBytes(const std::wstring& path, std::vector<BYTE>& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || size.QuadPart <= 0 ||
        size.QuadPart > 512ll * 1024ll * 1024ll) {
        CloseHandle(h);
        return false;
    }
    out.resize(static_cast<size_t>(size.QuadPart));
    size_t done = 0;
    while (done < out.size()) {
        DWORD got = 0;
        const DWORD want = static_cast<DWORD>(std::min<size_t>(out.size() - done, 1u << 20));
        if (!ReadFile(h, out.data() + done, want, &got, nullptr) || got == 0) {
            CloseHandle(h);
            return false;
        }
        done += got;
    }
    CloseHandle(h);
    return true;
}

// libwebp 默认给"非预乘"的 BGRA；渲染层要预乘（PBGRA）。
// 预乘就是 c' = c * a / 255，就地做，省一次分配。
void PremultiplyInPlace(BYTE* pixels, size_t pixelCount) {
    for (size_t i = 0; i < pixelCount; ++i) {
        BYTE* p = pixels + i * 4u;
        const UINT a = p[3];
        if (a == 255) continue;
        if (a == 0) {
            p[0] = p[1] = p[2] = 0;
            continue;
        }
        p[0] = static_cast<BYTE>((p[0] * a + 127u) / 255u);
        p[1] = static_cast<BYTE>((p[1] * a + 127u) / 255u);
        p[2] = static_cast<BYTE>((p[2] * a + 127u) / 255u);
    }
}

// 静态图：整文件解成预乘 BGRA。多帧 webp 走这条路会失败（该 API 只解静态图）。
bool DecodeStillPremultiplied(const BYTE* data, size_t size, std::vector<BYTE>& out, UINT& w,
                              UINT& h) {
    int iw = 0;
    int ih = 0;
    if (!WebPGetInfo(data, size, &iw, &ih) || iw <= 0 || ih <= 0) return false;
    if (static_cast<unsigned long long>(iw) * static_cast<unsigned long long>(ih) > kMaxPixels) {
        return false;
    }
    w = static_cast<UINT>(iw);
    h = static_cast<UINT>(ih);
    const size_t stride = static_cast<size_t>(w) * 4u;
    out.assign(stride * h, 0);
    // 注意参数顺序：(data, data_size, out, 缓冲区字节数, stride) —— 反过来会静默返回 NULL
    if (!WebPDecodeBGRAInto(data, size, out.data(), out.size(), static_cast<int>(stride))) {
        out.clear();
        return false;
    }
    PremultiplyInPlace(out.data(), static_cast<size_t>(w) * h);
    return true;
}

// 兜底：用动画解码器取第一帧（已经合成好、已经预乘）。
// 用于"多帧 webp 当静态图打开"这类情况，也让静态路径在 WebPDecodeBGRAInto 意外失败时还有一手。
bool DecodeFirstFramePremultiplied(const BYTE* data, size_t size, std::vector<BYTE>& out, UINT& w,
                                   UINT& h) {
    WebPData wd{data, size};
    WebPAnimDecoderOptions opts;
    if (!WebPAnimDecoderOptionsInit(&opts)) return false;
    opts.color_mode = MODE_bgrA;   // 预乘 BGRA
    opts.use_threads = 0;
    WebPAnimDecoder* dec = WebPAnimDecoderNew(&wd, &opts);
    if (!dec) return false;

    bool ok = false;
    WebPAnimInfo info{};
    uint8_t* buf = nullptr;
    int ts = 0;
    if (WebPAnimDecoderGetInfo(dec, &info) && info.canvas_width > 0 && info.canvas_height > 0 &&
        info.frame_count >= 1 &&
        static_cast<unsigned long long>(info.canvas_width) * info.canvas_height <= kMaxPixels &&
        WebPAnimDecoderGetNext(dec, &buf, &ts) && buf) {
        const size_t bytes = static_cast<size_t>(info.canvas_width) * info.canvas_height * 4u;
        out.assign(buf, buf + bytes);
        w = info.canvas_width;
        h = info.canvas_height;
        ok = true;
    }
    WebPAnimDecoderDelete(dec);
    return ok;
}

// 多帧 webp 的帧源：交给 WebPAnimDecoder 做合成。
// 它按格式规定处理帧子矩形 / 处置（dispose）/ 混合（blend），每次给一整张画布，
// 所以这里不需要自己 Blit —— 也就没有"自己拼错一像素"的空间。
class WebpAnimation final : public AnimationSource {
public:
    ~WebpAnimation() override {
        if (dec_) WebPAnimDecoderDelete(dec_);
    }

    bool Open(const std::wstring& path);

    bool Valid() const override { return dec_ != nullptr && frameCount_ > 1; }
    UINT FrameCount() const override { return frameCount_; }
    UINT Width() const override { return width_; }
    UINT Height() const override { return height_; }
    UINT DelayMs(UINT index) const override {
        if (index >= delays_.size()) return kDefaultDelayMs;
        return delays_[index];
    }
    bool RenderFrame(UINT index, std::vector<BYTE>& out) override;
    void GetFrameInfo(UINT index, AnimationFrameInfo& out) const override {
        out = AnimationFrameInfo{};
        if (index >= frameCount_) return;
        // 交给解码器的帧已经是整画布，对外就报整画布（和实际画出来的东西一致）
        out.left = 0;
        out.top = 0;
        out.width = width_;
        out.height = height_;
        out.delayMs = DelayMs(index);
        out.disposal = WEBP_MUX_DISPOSE_NONE;
    }

private:
    void Rewind() {
        WebPAnimDecoderReset(dec_);
        current_ = -1;
    }

    std::vector<BYTE> data_;   // 整个文件字节；解码器不持有副本，必须活到它销毁之后
    WebPAnimDecoder* dec_ = nullptr;
    std::vector<UINT> delays_;  // 每帧显示时长（由相邻时间戳差分算出）
    UINT frameCount_ = 0;
    UINT width_ = 0;
    UINT height_ = 0;
    int current_ = -1;          // 解码器已经吐到第几帧（-1 = 还没开始）
};

bool WebpAnimation::Open(const std::wstring& path) {
    if (!ReadFileBytes(path, data_)) return false;

    WebPData wd{data_.data(), data_.size()};
    WebPAnimDecoderOptions opts;
    if (!WebPAnimDecoderOptionsInit(&opts)) return false;
    opts.color_mode = MODE_bgrA;
    opts.use_threads = 0;   // 构建时没开 WEBP_USE_THREAD，这里也必须关
    dec_ = WebPAnimDecoderNew(&wd, &opts);
    if (!dec_) return false;

    WebPAnimInfo info{};
    if (!WebPAnimDecoderGetInfo(dec_, &info)) return false;
    if (info.frame_count < 2) return false;   // 单帧走静态路径
    width_ = info.canvas_width;
    height_ = info.canvas_height;
    if (width_ == 0 || height_ == 0) return false;
    if (static_cast<unsigned long long>(width_) * height_ > kMaxPixels) return false;

    // 时间戳是累计的，先整体走一遍收集，再 reset 回去等真正的播放
    std::vector<int> stamps(info.frame_count, 0);
    UINT got = 0;
    while (got < info.frame_count && WebPAnimDecoderHasMoreFrames(dec_)) {
        uint8_t* buf = nullptr;
        int ts = 0;
        if (!WebPAnimDecoderGetNext(dec_, &buf, &ts) || !buf) break;
        stamps[got] = ts;
        ++got;
    }
    if (got != info.frame_count) return false;

    // GetNext 给的时间戳是"这一帧结束的时刻"（首帧就等于它自己的时长），
    // 所以帧 i 的时长 = ts[i] - ts[i-1]，首帧直接用 ts[0]。
    delays_.assign(got, kDefaultDelayMs);
    {
        const int first = stamps[0];
        delays_[0] = first > 0 ? static_cast<UINT>(first) : kDefaultDelayMs;
        for (UINT i = 1; i < got; ++i) {
            const int d = stamps[i] - stamps[i - 1];
            delays_[i] = d > 0 ? static_cast<UINT>(d) : kDefaultDelayMs;   // 0 = 尽快，兜成 100ms
        }
    }
    // 末帧没有"下一帧"可以相减，它自己的时长只能从 demuxer 上读；
    // 读到了就用文件里的真值，别让"沿用上一帧"变成默认行为
    if (const WebPDemuxer* dm = WebPAnimDecoderGetDemuxer(dec_)) {
        WebPIterator it{};
        if (WebPDemuxGetFrame(dm, static_cast<int>(got), &it)) {
            if (it.duration > 0) delays_[got - 1] = static_cast<UINT>(it.duration);
            WebPDemuxReleaseIterator(&it);
        }
    }

    frameCount_ = got;
    Rewind();
    return true;
}

bool WebpAnimation::RenderFrame(UINT index, std::vector<BYTE>& out) {
    if (!Valid() || index >= frameCount_) return false;

    // 往回跳（或第一次渲染不是第 0 帧）：解码器只能顺序吐，重放一遍
    if (current_ < 0 || current_ > static_cast<int>(index)) Rewind();

    const size_t want = static_cast<size_t>(width_) * height_ * 4u;
    while (current_ < static_cast<int>(index)) {
        uint8_t* buf = nullptr;
        int ts = 0;
        if (!WebPAnimDecoderGetNext(dec_, &buf, &ts) || !buf) {
            Rewind();   // 坏文件：别把半截状态留给下一次
            return false;
        }
        ++current_;
        if (current_ == static_cast<int>(index)) out.assign(buf, buf + want);
    }
    return out.size() == want;
}

}  // namespace

bool IsWebpPath(const std::wstring& path) { return LowerExt(path) == L".webp"; }

bool DecodeWebpStill(IWICImagingFactory* wic, const std::wstring& path,
                     ComPtr<IWICBitmapSource>& outPixels, UINT& width, UINT& height,
                     std::wstring& err) {
    if (!wic) {
        err = L"WIC 未初始化";
        return false;
    }

    std::vector<BYTE> bytes;
    if (!ReadFileBytes(path, bytes)) {
        err = L"读不了这个文件。";
        return false;
    }

    std::vector<BYTE> pixels;
    UINT w = 0;
    UINT h = 0;
    if (!DecodeStillPremultiplied(bytes.data(), bytes.size(), pixels, w, h) &&
        !DecodeFirstFramePremultiplied(bytes.data(), bytes.size(), pixels, w, h)) {
        err = L"WebP 解码失败（文件可能损坏，或是本解码器不支持的特性）。";
        return false;
    }

    ComPtr<IWICBitmap> bitmap;
    const UINT stride = w * 4u;
    if (FAILED(wic->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppPBGRA, stride,
                                           static_cast<UINT>(pixels.size()), pixels.data(),
                                           bitmap.Put())) ||
        !bitmap) {
        err = L"创建位图失败。";
        return false;
    }

    outPixels.Set(bitmap.Get());
    width = w;
    height = h;
    return true;
}

std::unique_ptr<AnimationSource> CreateWebpAnimation(const std::wstring& path) {
    auto anim = std::make_unique<WebpAnimation>();
    if (!anim->Open(path)) return nullptr;
    return anim;
}
