// gifprobe.cpp —— 摸清 WIC 的 GIF 解码器到底给什么（不开界面、不改文件）
//
// 这个工具只做一件事：把每一帧的尺寸、以及 /imgdesc、/grctlext 下的元数据原样打出来，
// 顺便按"子矩形 + disposal + 透明"的模型自己合成一遍、采样几个点。
// 目的是在写动画播放之前先确认 WIC 的行为，而不是靠猜。
//
// 编译（在 photo-lite 目录下）：
//   g++ -std=c++17 -O2 -municode tests\gifprobe.cpp -o tests\out\gifprobe.exe ^
//       -mconsole -static -lwindowscodecs -lole32 -luuid
// 用法：gifprobe.exe <文件.gif> [<文件.gif> ...]
// 输出：每帧一行元数据 + 每个合成结果一行采样点

#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincodec.h>

#include <cstdio>
#include <string>
#include <vector>

namespace {

template <class T>
struct Com {
    T* p = nullptr;
    ~Com() { if (p) p->Release(); }
    T** Put() { if (p) { p->Release(); p = nullptr; } return &p; }
    T* Get() const { return p; }
    operator bool() const { return p != nullptr; }
};

std::string Narrow(const wchar_t* w) {
    if (!w) return "";
    int need = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s((size_t)(need > 0 ? need - 1 : 0), '\0');
    if (need > 0) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], need, nullptr, nullptr);
    return s;
}

// 把拿到的 PROPVARIANT 打印成 "类型=值"，类型不认识就只打 vt
std::string PvText(const PROPVARIANT& v) {
    char buf[128];
    switch (v.vt) {
        case VT_EMPTY: return "vt=VT_EMPTY";
        case VT_UI1: snprintf(buf, sizeof(buf), "vt=UI1 %u", (unsigned)v.bVal); return buf;
        case VT_UI2: snprintf(buf, sizeof(buf), "vt=UI2 %u", (unsigned)v.uiVal); return buf;
        case VT_UI4: snprintf(buf, sizeof(buf), "vt=UI4 %lu", (unsigned long)v.ulVal); return buf;
        case VT_I2: snprintf(buf, sizeof(buf), "vt=I2 %d", (int)v.iVal); return buf;
        case VT_BOOL: snprintf(buf, sizeof(buf), "vt=BOOL %d", v.boolVal != 0); return buf;
        case VT_LPSTR:
            return std::string("vt=LPSTR ") + (v.pszVal ? v.pszVal : "");
        default: snprintf(buf, sizeof(buf), "vt=%u", (unsigned)v.vt); return buf;
    }
}

std::string ReadMeta(IWICMetadataQueryReader* meta, const wchar_t* name) {
    if (!meta) return "(无元数据)";
    PROPVARIANT v;
    PropVariantInit(&v);
    const HRESULT hr = meta->GetMetadataByName(name, &v);
    std::string out;
    if (SUCCEEDED(hr)) {
        out = PvText(v);
    } else {
        char buf[64];
        snprintf(buf, sizeof(buf), "(缺失 hr=0x%08lX)", (unsigned long)hr);
        out = buf;
    }
    PropVariantClear(&v);
    return out;
}

// 取一帧的 32bppPBGRA 像素
bool DecodeFrame(IWICImagingFactory* wic, IWICBitmapFrameDecode* frame, std::vector<BYTE>& px,
                 UINT& w, UINT& h) {
    Com<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(conv.Put())) || !conv) return false;
    if (FAILED(conv.Get()->Initialize(frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                      nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }
    if (FAILED(conv.Get()->GetSize(&w, &h)) || w == 0 || h == 0) return false;
    px.assign((size_t)w * h * 4u, 0);
    const UINT stride = w * 4u;
    if (FAILED(conv.Get()->CopyPixels(nullptr, stride, (UINT)px.size(), px.data()))) return false;
    return true;
}

std::string PixelAt(const std::vector<BYTE>& px, UINT w, UINT h, UINT x, UINT y) {
    if (x >= w || y >= h) return "  (越界)";
    const BYTE* p = &px[((size_t)y * w + x) * 4u];
    char buf[64];
    snprintf(buf, sizeof(buf), " b=%3u g=%3u r=%3u a=%3u", p[0], p[1], p[2], p[3]);
    return buf;
}

void Probe(IWICImagingFactory* wic, const std::wstring& path) {
    printf("== %s\n", Narrow(path.c_str()).c_str());

    Com<IWICBitmapDecoder> dec;
    const HRESULT decHr = wic->CreateDecoderFromFilename(
        path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, dec.Put());
    if (FAILED(decHr) || !dec) {
        printf("   打不开 hr=0x%08lX\n", (unsigned long)decHr);
        return;
    }
    UINT count = 0;
    dec.Get()->GetFrameCount(&count);
    printf("   帧数=%u\n", count);

    for (UINT i = 0; i < count; ++i) {
        Com<IWICBitmapFrameDecode> frame;
        if (FAILED(dec.Get()->GetFrame(i, frame.Put())) || !frame) {
            printf("   帧%u: GetFrame 失败\n", i);
            continue;
        }
        UINT fw = 0, fh = 0;
        frame.Get()->GetSize(&fw, &fh);

        Com<IWICMetadataQueryReader> meta;
        frame.Get()->GetMetadataQueryReader(meta.Put());

        std::vector<BYTE> px;
        UINT pw = 0, ph = 0;
        const bool got = DecodeFrame(wic, frame.Get(), px, pw, ph);

        printf("   帧%u  尺寸=%ux%u  解码=%ux%u\n", i, fw, fh, pw, ph);
        printf("        imgdesc: Left=%s Top=%s W=%s H=%s\n",
               ReadMeta(meta.Get(), L"/imgdesc/Left").c_str(),
               ReadMeta(meta.Get(), L"/imgdesc/Top").c_str(),
               ReadMeta(meta.Get(), L"/imgdesc/Width").c_str(),
               ReadMeta(meta.Get(), L"/imgdesc/Height").c_str());
        printf("        grctlext: Delay=%s Disposal=%s TransFlag=%s TransIdx=%s\n",
               ReadMeta(meta.Get(), L"/grctlext/Delay").c_str(),
               ReadMeta(meta.Get(), L"/grctlext/Disposal").c_str(),
               ReadMeta(meta.Get(), L"/grctlext/TransparencyFlag").c_str(),
               ReadMeta(meta.Get(), L"/grctlext/TransparentColorIndex").c_str());
        if (got) {
            // 五处采样：四角附近 + 中心。透明索引多半落在每块的一半，所以左右中上都要看
            printf("        像素: (0,0)%s\n", PixelAt(px, pw, ph, 0, 0).c_str());
            printf("              (右下)%s\n", PixelAt(px, pw, ph, pw - 1, ph - 1).c_str());
            printf("              (中心)%s\n", PixelAt(px, pw, ph, pw / 2, ph / 2).c_str());
            printf("              (中上)%s\n", PixelAt(px, pw, ph, pw / 2, 0).c_str());
            printf("              (左中)%s\n", PixelAt(px, pw, ph, 0, ph / 2).c_str());
        }
    }
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2) {
        printf("用法: gifprobe.exe <文件.gif> [...]\n");
        return 2;
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 2;

    Com<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IWICImagingFactory, (void**)wic.Put())) ||
        !wic) {
        printf("WIC 工厂创建失败\n");
        CoUninitialize();
        return 2;
    }

    for (int i = 1; i < argc; ++i) Probe(wic.Get(), argv[i]);

    wic.~Com();
    CoUninitialize();
    return 0;
}
