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

// 与 webp 那边同一个上限：坏文件 / 超大文件不该把内存吃干
const unsigned long long kMaxInMemoryFile = 512ull * 1024ull * 1024ull;

// 打开读句柄时共享读写删：别的程序（画图、其他编辑器）可以同时改写、替换这个文件。
// 关键点不在共享标志，而在“读完就把句柄关掉”——后面所有解码都对着内存流做。
HANDLE OpenSharedRead(const std::wstring& path) {
    return CreateFileW(path.c_str(), GENERIC_READ,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
}

}  // namespace

bool ReadFileBytes(const std::wstring& path, std::vector<BYTE>& out) {
    out.clear();
    HANDLE h = OpenSharedRead(path);
    if (h == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || size.QuadPart <= 0 ||
        static_cast<unsigned long long>(size.QuadPart) > kMaxInMemoryFile) {
        CloseHandle(h);
        return false;
    }
    out.resize(static_cast<size_t>(size.QuadPart));
    size_t done = 0;
    while (done < out.size()) {
        DWORD got = 0;
        const DWORD want = static_cast<DWORD>(std::min<size_t>(out.size() - done, 1u << 20));
        if (!ReadFile(h, out.data() + done, want, &got, nullptr) || got == 0) {
            out.clear();
            CloseHandle(h);
            return false;
        }
        done += got;
    }
    CloseHandle(h);
    return true;
}

bool CreateMemoryStreamFromFile(const std::wstring& path, IStream** outStream, std::wstring& err) {
    if (!outStream) return false;
    *outStream = nullptr;

    HANDLE h = OpenSharedRead(path);
    if (h == INVALID_HANDLE_VALUE) {
        err = L"读不了这个文件（可能正在被别的程序占用，或者已经被移走了）。";
        return false;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || size.QuadPart <= 0 ||
        static_cast<unsigned long long>(size.QuadPart) > kMaxInMemoryFile) {
        CloseHandle(h);
        err = L"读不了这个文件（是空文件，或者超过 512 MB）。";
        return false;
    }

    const size_t total = static_cast<size_t>(size.QuadPart);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, total);
    if (!mem) {
        CloseHandle(h);
        err = L"内存不足，读不了这个文件。";
        return false;
    }
    void* dst = GlobalLock(mem);
    if (!dst) {
        GlobalFree(mem);
        CloseHandle(h);
        err = L"内存不足，读不了这个文件。";
        return false;
    }
    bool ok = true;
    size_t done = 0;
    while (done < total) {
        DWORD got = 0;
        const DWORD want = static_cast<DWORD>(std::min<size_t>(total - done, 1u << 20));
        if (!ReadFile(h, static_cast<BYTE*>(dst) + done, want, &got, nullptr) || got == 0) {
            ok = false;
            break;
        }
        done += got;
    }
    GlobalUnlock(mem);
    CloseHandle(h);
    if (!ok) {
        GlobalFree(mem);
        err = L"读不了这个文件（读到一半失败了）。";
        return false;
    }

    // 流接管这块内存（fDeleteOnRelease=TRUE）；WIC 解码器 / 动画解码器持有流引用，
    // 直到它们自己被释放，所以文件句柄早就关掉了也不影响解码。
    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(mem, TRUE, &stream)) || !stream) {
        GlobalFree(mem);   // CreateStreamOnHGlobal 失败时不接管内存
        err = L"创建内存流失败。";
        return false;
    }
    *outStream = stream;
    return true;
}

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

    // 整文件读进内存再解码，解码器拿到的是内存流而不是文件句柄：
    // 这样轻影显示图片期间不会再占着文件，画图之类的程序才能直接保存回去。
    ComPtr<IStream> stream;
    std::wstring streamErr;
    if (!CreateMemoryStreamFromFile(path, stream.Put(), streamErr)) {
        err = streamErr;
        return false;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    HRESULT hr = wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand,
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
