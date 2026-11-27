#include "image.h"
#include "webp.h"

#include <cwctype>
#include <cstring>

namespace {

// 支持的扩展名（WIC 原生可解的格式；HEIC/AVIF 取决于系统是否装了对应解码扩展）
const wchar_t* kExts[] = {
    L".jpg", L".jpeg", L".jpe", L".jfif", L".png", L".bmp", L".dib", L".gif",
    L".tif", L".tiff", L".ico", L".webp", L".heic", L".heif", L".avif",
};

std::wstring LowerExt(const std::wstring& path) {
    const size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return std::wstring();
    const size_t sep = path.find_last_of(L"\\/");
    if (sep != std::wstring::npos && dot < sep) return std::wstring();
    std::wstring ext = path.substr(dot);
    for (wchar_t& c : ext) c = static_cast<wchar_t>(towlower(c));
    return ext;
}

bool EndsWithDirSep(const std::wstring& s) {
    return !s.empty() && (s.back() == L'\\' || s.back() == L'/');
}

}  // namespace

bool IsDirectoryPath(const std::wstring& path) {
    const DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool IsImagePath(const std::wstring& path) {
    const std::wstring ext = LowerExt(path);
    if (ext.empty()) return false;
    for (const wchar_t* e : kExts) {
        if (ext == e) return true;
    }
    return false;
}

std::wstring FileNameOf(const std::wstring& path) {
    const size_t sep = path.find_last_of(L"\\/");
    return (sep == std::wstring::npos) ? path : path.substr(sep + 1);
}

std::wstring DirNameOf(const std::wstring& path) {
    const size_t sep = path.find_last_of(L"\\/");
    if (sep == std::wstring::npos) return std::wstring();
    if (sep == 0) return path.substr(0, 1);
    return path.substr(0, sep);
}

std::vector<std::wstring> ListImagesInFolder(const std::wstring& dir) {
    std::vector<std::wstring> out;
    if (dir.empty()) return out;

    std::wstring pattern = dir;
    if (!EndsWithDirSep(pattern)) pattern += L'\\';
    pattern += L'*';

    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;

    const std::wstring prefix = dir + (EndsWithDirSep(dir) ? L"" : L"\\");
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const std::wstring name = fd.cFileName;
        if (!IsImagePath(name)) continue;
        out.push_back(prefix + name);
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    // 与资源管理器一致的“自然排序”：图2 排在 图10 之前
    std::sort(out.begin(), out.end(),
              [](const std::wstring& a, const std::wstring& b) {
                  return StrCmpLogicalW(a.c_str(), b.c_str()) < 0;
              });
    return out;
}

bool LoadImage(IWICImagingFactory* wic, const std::wstring& path, ImageDoc& doc,
               ComPtr<IWICBitmapSource>& outPixels, std::wstring& err) {
    if (!wic) {
        err = L"WIC 未初始化";
        return false;
    }

    // WebP 先走自带的 libwebp：Windows 自带的那个解码器在很多机器上只是空壳
    // （本机 MSWebp.dll 只有 35KB，任何 webp 都返回 0x88982F8B 初始化失败）。
    // 解不了就继续往下走 WIC —— 万一将来系统解码器可用，还能兜住。
    if (IsWebpPath(path)) {
        UINT ww = 0;
        UINT hh = 0;
        if (DecodeWebpStill(wic, path, outPixels, ww, hh, err)) {
            doc.path = path;
            doc.exifOrientation = 1;
            doc.initialRotation = 0;
            doc.width = ww;
            doc.height = hh;
            return true;
        }
    }

    ComPtr<IWICBitmapDecoder> decoder;
    HRESULT hr = wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                WICDecodeMetadataCacheOnDemand,
                                                decoder.Put());
    if (FAILED(hr) || !decoder) {
        err = L"打不开这个文件，可能格式不受支持或文件已损坏。";
        return false;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, frame.Put());
    if (FAILED(hr) || !frame) {
        err = L"文件里没有可显示的图像帧。";
        return false;
    }

    doc.path = path;
    doc.exifOrientation = 1;

    ComPtr<IWICMetadataQueryReader> meta;
    if (SUCCEEDED(frame->GetMetadataQueryReader(meta.Put())) && meta) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(meta->GetMetadataByName(L"/app1/ifd/{ushort=274}", &v)) && v.vt == VT_UI2) {
            doc.exifOrientation = static_cast<int>(v.uiVal);
        }
        PropVariantClear(&v);
    }

    switch (doc.exifOrientation) {
        case 3: case 4: doc.initialRotation = 180; break;
        case 5: case 6: doc.initialRotation = 90; break;   // 手机竖拍常见
        case 7: case 8: doc.initialRotation = 270; break;
        default: doc.initialRotation = 0; break;
    }

    UINT w = 0, h = 0;
    hr = frame->GetSize(&w, &h);
    if (FAILED(hr) || w == 0 || h == 0) {
        err = L"读不到图像尺寸。";
        return false;
    }

    ComPtr<IWICFormatConverter> conv;
    hr = wic->CreateFormatConverter(conv.Put());
    if (FAILED(hr) || !conv) {
        err = L"创建像素转换器失败。";
        return false;
    }
    hr = conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                          nullptr, 0.0, WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) {
        err = L"像素格式转换失败。";
        return false;
    }

    doc.width = w;
    doc.height = h;
    outPixels.Set(conv.Get());
    return true;
}

bool ScaleImage(IWICImagingFactory* wic, IWICBitmapSource* src, UINT width, UINT height,
                ComPtr<IWICFormatConverter>& out) {
    if (!wic || !src || width == 0 || height == 0) return false;

    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(wic->CreateBitmapScaler(scaler.Put())) || !scaler) return false;
    if (FAILED(scaler->Initialize(src, width, height, WICBitmapInterpolationModeFant))) return false;

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(conv.Put())) || !conv) return false;
    if (FAILED(conv->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }
    out = std::move(conv);
    return true;
}
