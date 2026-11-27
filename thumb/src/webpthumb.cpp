// WebpThumb.dll —— 给资源管理器用的 WebP 缩略图提供程序（IThumbnailProvider）
//
// 这是一个**独立的** shell 扩展，不属于轻影本体：
//   - 轻影（PhotoLite.exe）不会加载它，它也不会调用轻影；
//   - 装好之后，资源管理器每次要给 .webp 画缩略图，就把这个 DLL 加载进 explorer.exe
//     自己的进程（in-proc COM），调 GetThumbnail(cx) 要一张位图；
//   - 所以它是"按扩展名注册的插件"，不是"轻影的功能"。
//
// 为什么需要它：Windows 里画缩略图的是 explorer.exe，但**解码**不是它做的 ——
// 它按扩展名去找注册的 IThumbnailProvider。.jpg/.png 由系统自带的
// PhotoMetadataHandler.dll（内部走 WIC）代劳；而 .webp 在这台机器上既没注册任何提供程序，
// WIC 里的 WebP 解码器又只是个 35KB 的空壳（0x88982F8B），于是只能显示通用图标。
//
// 本 DLL 自带 libwebp 解码（只解，不编），所以不依赖任何系统 WebP 组件。

#include <windows.h>
#include <objbase.h>
#include <objidl.h>
#include <propsys.h>
#include <thumbcache.h>

#include <webp/decode.h>
#include <webp/demux.h>

#include <cstring>
#include <new>
#include <vector>

namespace {

// 这个 CLSID 必须和 install-thumbnail.ps1 里的 $Clsid 完全一致。
// 换它就等于换一个组件身份，旧注册会失效（脚本里有对应的清理）。
const CLSID CLSID_WebpThumb = {0x8f2a6c4e,
                               0x5b17,
                               0x4e3d,
                               {0x9a, 0x21, 0x7c, 0x4f, 0x0d, 0x5a, 0x9b, 0x63}};

// mingw 的导入库里没有这两个 shell 接口的 IID 符号（MSVC 才有），这里自己写死一份；
// 值取自 shobjidl.h / propsys.h，和系统里的定义一致。
const IID kIIDThumbnailProvider = {0xe357fccd,
                                   0xa995,
                                   0x4576,
                                   {0xb0, 0x1f, 0x23, 0x46, 0x30, 0x15, 0x4e, 0x96}};
const IID kIIDInitializeWithStream = {0xb824b49d,
                                      0x22ac,
                                      0x4161,
                                      {0xac, 0x8a, 0x99, 0x16, 0xe8, 0xfa, 0x3f, 0x7f}};

// 坏文件不该把资源管理器的内存吃干（缩略图是在 explorer.exe 里解的）
constexpr unsigned long long kMaxFileBytes = 256ull * 1024ull * 1024ull;
constexpr unsigned long long kMaxPixels = 64ull * 1024ull * 1024ull;
constexpr UINT kDefaultSize = 256;

// COM 存活计数：DllCanUnloadNow 靠它回答"现在能不能卸载"
long g_live = 0;    // 还活着的 provider 实例数
long g_locks = 0;   // IClassFactory::LockServer 的锁数

// ---------------------------------------------------------------------------
// 解码：静态 webp 走 WebPDecodeBGRAInto；多帧 webp 整文件解不了，退到
// WebPAnimDecoder 取第一帧（画布已合成）。两条路都给**非预乘** BGRA
// —— 缩略图交给 shell 的位图是 ARGB，shell 自己按预乘处理，别在这里预乘。
// ---------------------------------------------------------------------------

bool DecodeStill(const BYTE* data, size_t size, std::vector<BYTE>& out, UINT& w, UINT& h) {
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
    // 注意参数顺序：(data, size, out, 缓冲区字节数, stride) —— 后两个反了会静默返回 NULL
    if (!WebPDecodeBGRAInto(data, size, out.data(), out.size(), static_cast<int>(stride))) {
        out.clear();
        return false;
    }
    return true;
}

bool DecodeFirstFrame(const BYTE* data, size_t size, std::vector<BYTE>& out, UINT& w, UINT& h) {
    WebPData wd{data, size};
    WebPAnimDecoderOptions opts;
    if (!WebPAnimDecoderOptionsInit(&opts)) return false;
    opts.color_mode = MODE_BGRA;   // 非预乘（预乘那种是 MODE_bgrA）
    opts.use_threads = 0;          // 构建时没开 WEBP_USE_THREAD
    WebPAnimDecoder* dec = WebPAnimDecoderNew(&wd, &opts);
    if (!dec) return false;

    bool ok = false;
    WebPAnimInfo info{};
    uint8_t* buf = nullptr;
    int ts = 0;
    if (WebPAnimDecoderGetInfo(dec, &info) && info.canvas_width > 0 && info.canvas_height > 0 &&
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

// ---------------------------------------------------------------------------
// 缩放：按面积平均（box filter）。先乘 alpha 再平均、最后除回去，
// 否则透明区域那些"颜色还在、alpha=0"的像素会把边缘染黑/染色。
// 只缩不放：比请求尺寸小的图原样返回，让 shell 自己放大（放大不是缩略图的事）。
// ---------------------------------------------------------------------------

void Downscale(std::vector<BYTE>& px, UINT& w, UINT& h, UINT maxDim) {
    if (maxDim == 0) maxDim = kDefaultSize;
    if (w <= maxDim && h <= maxDim) return;
    if (w == 0 || h == 0) return;

    const double s = static_cast<double>(maxDim) / static_cast<double>(w > h ? w : h);
    UINT nw = static_cast<UINT>(w * s);
    UINT nh = static_cast<UINT>(h * s);
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    if (nw == w && nh == h) return;

    std::vector<BYTE> dst(static_cast<size_t>(nw) * nh * 4u, 0);
    for (UINT y = 0; y < nh; ++y) {
        const UINT y0 = static_cast<UINT>(static_cast<unsigned long long>(y) * h / nh);
        UINT y1 = static_cast<UINT>(static_cast<unsigned long long>(y + 1) * h / nh);
        if (y1 <= y0) y1 = y0 + 1;
        if (y1 > h) y1 = h;
        for (UINT x = 0; x < nw; ++x) {
            const UINT x0 = static_cast<UINT>(static_cast<unsigned long long>(x) * w / nw);
            UINT x1 = static_cast<UINT>(static_cast<unsigned long long>(x + 1) * w / nw);
            if (x1 <= x0) x1 = x0 + 1;
            if (x1 > w) x1 = w;

            unsigned long long sr = 0;
            unsigned long long sg = 0;
            unsigned long long sb = 0;
            unsigned long long sa = 0;
            unsigned long long n = 0;
            for (UINT sy = y0; sy < y1; ++sy) {
                const BYTE* p = px.data() + (static_cast<size_t>(sy) * w + x0) * 4u;
                for (UINT sx = x0; sx < x1; ++sx, p += 4) {
                    const unsigned a = p[3];
                    sb += static_cast<unsigned>(p[0]) * a;
                    sg += static_cast<unsigned>(p[1]) * a;
                    sr += static_cast<unsigned>(p[2]) * a;
                    sa += a;
                    ++n;
                }
            }
            BYTE* d = dst.data() + (static_cast<size_t>(y) * nw + x) * 4u;
            if (sa == 0 || n == 0) {
                d[0] = d[1] = d[2] = d[3] = 0;
                continue;
            }
            d[3] = static_cast<BYTE>((sa + n / 2) / n);
            d[2] = static_cast<BYTE>((sr + sa / 2) / sa);
            d[1] = static_cast<BYTE>((sg + sa / 2) / sa);
            d[0] = static_cast<BYTE>((sb + sa / 2) / sa);
        }
    }
    px.swap(dst);
    w = nw;
    h = nh;
}

HBITMAP MakeBitmap(const std::vector<BYTE>& px, UINT w, UINT h, bool& hasAlpha) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = static_cast<LONG>(w);
    bi.bmiHeader.biHeight = -static_cast<LONG>(h);   // 负高度 = 自上而下，和我们的行序一致
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP hbmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hbmp || !bits) return nullptr;
    memcpy(bits, px.data(), static_cast<size_t>(w) * h * 4u);

    hasAlpha = false;
    for (size_t i = 3; i < px.size(); i += 4) {
        if (px[i] != 255) {
            hasAlpha = true;
            break;
        }
    }
    return hbmp;
}

// ---------------------------------------------------------------------------
// COM 对象
// ---------------------------------------------------------------------------

class ThumbProvider final : public IThumbnailProvider, public IInitializeWithStream {
public:
    ThumbProvider() { InterlockedIncrement(&g_live); }
    ~ThumbProvider() { InterlockedDecrement(&g_live); }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, kIIDThumbnailProvider)) {
            *ppv = static_cast<IThumbnailProvider*>(this);
        } else if (IsEqualIID(riid, kIIDInitializeWithStream)) {
            *ppv = static_cast<IInitializeWithStream*>(this);
        } else {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref_); }

    IFACEMETHODIMP_(ULONG) Release() override {
        const ULONG n = InterlockedDecrement(&ref_);
        if (n == 0) delete this;
        return n;
    }

    // 资源管理器会把文件的流交给我们；这时只把字节读走，解码留到 GetThumbnail
    IFACEMETHODIMP Initialize(IStream* stream, DWORD /*grfMode*/) override {
        if (!stream) return E_POINTER;
        bytes_.clear();
        for (;;) {
            const size_t old = bytes_.size();
            if (old > kMaxFileBytes) return E_FAIL;
            bytes_.resize(old + 64u * 1024u);
            ULONG got = 0;
            const HRESULT hr = stream->Read(bytes_.data() + old, 64u * 1024u, &got);
            bytes_.resize(old + got);
            if (hr != S_OK || got == 0) break;   // S_FALSE = 读到末尾
        }
        return bytes_.empty() ? E_FAIL : S_OK;
    }

    IFACEMETHODIMP GetThumbnail(UINT cx, HBITMAP* phbmp, WTS_ALPHATYPE* pdwAlpha) override {
        if (!phbmp) return E_POINTER;
        *phbmp = nullptr;
        if (pdwAlpha) *pdwAlpha = WTSAT_UNKNOWN;
        if (bytes_.empty()) return E_UNEXPECTED;

        UINT w = 0;
        UINT h = 0;
        std::vector<BYTE> px;
        if (!DecodeStill(bytes_.data(), bytes_.size(), px, w, h) &&
            !DecodeFirstFrame(bytes_.data(), bytes_.size(), px, w, h)) {
            return E_FAIL;   // 不是我们认识的 webp；shell 会退回图标
        }
        Downscale(px, w, h, cx);

        bool hasAlpha = false;
        HBITMAP hbmp = MakeBitmap(px, w, h, hasAlpha);
        if (!hbmp) return E_OUTOFMEMORY;
        *phbmp = hbmp;
        if (pdwAlpha) *pdwAlpha = hasAlpha ? WTSAT_ARGB : WTSAT_RGB;
        return S_OK;
    }

private:
    long ref_ = 1;
    std::vector<BYTE> bytes_;
};

// 类工厂（资源管理器不会直接 new 我们，一律走 DllGetClassObject）
class Factory final : public IClassFactory {
public:
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory)) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref_); }
    IFACEMETHODIMP_(ULONG) Release() override {
        const ULONG n = InterlockedDecrement(&ref_);
        if (n == 0) delete this;
        return n;
    }

    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
        if (outer) return CLASS_E_NOAGGREGATION;
        if (!ppv) return E_POINTER;
        ThumbProvider* p = new (std::nothrow) ThumbProvider();
        if (!p) return E_OUTOFMEMORY;
        const HRESULT hr = p->QueryInterface(riid, ppv);
        p->Release();
        return hr;
    }

    IFACEMETHODIMP LockServer(BOOL lock) override {
        if (lock) {
            InterlockedIncrement(&g_locks);
        } else {
            InterlockedDecrement(&g_locks);
        }
        return S_OK;
    }

private:
    long ref_ = 1;
};

}  // namespace

// ---------------------------------------------------------------------------
// 导出。x64 没有 stdcall 名字修饰，所以不用 .def
// ---------------------------------------------------------------------------

extern "C" __declspec(dllexport) HRESULT __stdcall DllGetClassObject(REFCLSID rclsid,
                                                                    REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    if (!IsEqualCLSID(rclsid, CLSID_WebpThumb)) return CLASS_E_CLASSNOTAVAILABLE;
    Factory* f = new (std::nothrow) Factory();
    if (!f) return E_OUTOFMEMORY;
    const HRESULT hr = f->QueryInterface(riid, ppv);
    f->Release();
    return hr;
}

extern "C" __declspec(dllexport) HRESULT __stdcall DllCanUnloadNow() {
    return (g_live == 0 && g_locks == 0) ? S_OK : S_FALSE;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(inst);
    return TRUE;
}
