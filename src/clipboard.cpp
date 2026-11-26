#include "clipboard.h"

#include <cstring>

namespace {

constexpr wchar_t kPngFormat[] = L"PNG";

// 剪贴板可能被别的程序短暂占着，重试几次再放弃（这是 Win32 的老规矩）
bool OpenClipboardRetry() {
    for (int attempt = 0; attempt < 8; ++attempt) {
        if (OpenClipboard(nullptr)) return true;
        Sleep(25);
    }
    return false;
}

UINT PngFormat() { return RegisterClipboardFormatW(kPngFormat); }

// 把剪贴板里的 HGLOBAL 内容拷进 vector（剪贴板的数据随时可能被别人改，必须先拷走）
bool CopyHandleBytes(HANDLE handle, std::vector<BYTE>& out) {
    if (!handle) return false;
    const SIZE_T size = GlobalSize(handle);
    if (size == 0 || size > 256u * 1024u * 1024u) return false;
    const void* p = GlobalLock(handle);
    if (!p) return false;
    out.assign(static_cast<const BYTE*>(p), static_cast<const BYTE*>(p) + size);
    GlobalUnlock(handle);
    return true;
}

// CF_DIB 只是一段 DIB（没有文件头），拼一个 BITMAPFILEHEADER 上去就能交给 WIC 的 BMP 解码器
bool DibToBmpBlob(const std::vector<BYTE>& dib, std::vector<BYTE>& out) {
    if (dib.size() < sizeof(BITMAPINFOHEADER)) return false;
    BITMAPINFOHEADER header{};
    memcpy(&header, dib.data(), sizeof(header));
    if (header.biSize < sizeof(BITMAPINFOHEADER) || header.biSize > 4096) return false;
    if (dib.size() < header.biSize) return false;

    size_t paletteBytes = 0;
    if (header.biBitCount > 0 && header.biBitCount <= 8) {
        const DWORD colors = header.biClrUsed ? header.biClrUsed : (1u << header.biBitCount);
        paletteBytes = static_cast<size_t>(colors) * 4;
    } else if (header.biCompression == BI_BITFIELDS && header.biSize == sizeof(BITMAPINFOHEADER)) {
        paletteBytes = 12;   // 三个 DWORD 掩码
    }
    if (paletteBytes > dib.size()) paletteBytes = 0;

    BITMAPFILEHEADER file{};
    file.bfType = 0x4D42;   // "BM"
    file.bfOffBits = static_cast<DWORD>(sizeof(BITMAPFILEHEADER) + header.biSize + paletteBytes);
    file.bfSize = static_cast<DWORD>(sizeof(BITMAPFILEHEADER) + dib.size());

    out.resize(sizeof(BITMAPFILEHEADER) + dib.size());
    memcpy(out.data(), &file, sizeof(file));
    memcpy(out.data() + sizeof(file), dib.data(), dib.size());
    return true;
}

// 从一个内存块解码出第 0 帧，返回 32bppPBGRA 的转换器（内部会拷一遍像素）
bool DecodeImageBytes(IWICImagingFactory* wic, std::vector<BYTE>& bytes, ImageDoc& doc,
                      ComPtr<IWICFormatConverter>& outPixels, std::wstring& err) {
    if (!wic) {
        err = L"WIC 未初始化。";
        return false;
    }
    if (bytes.empty()) {
        err = L"剪贴板里的图片是空的。";
        return false;
    }

    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(stream.Put())) || !stream ||
        FAILED(stream->InitializeFromMemory(bytes.data(), static_cast<DWORD>(bytes.size())))) {
        err = L"读不了剪贴板里的数据。";
        return false;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand,
                                            decoder.Put())) ||
        !decoder) {
        err = L"剪贴板里的图片格式认不出来。";
        return false;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.Put())) || !frame) {
        err = L"剪贴板里的图片没有可用的画面。";
        return false;
    }

    UINT w = 0;
    UINT h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) {
        err = L"读不到剪贴板图片的尺寸。";
        return false;
    }

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(conv.Put())) || !conv ||
        FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        err = L"剪贴板图片的像素格式转换不了。";
        return false;
    }

    // 立刻把像素拷进自己的位图：剪贴板数据和上面那个内存流随时可能失效
    std::vector<BYTE> pixels(static_cast<size_t>(w) * h * 4);
    if (FAILED(conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(pixels.size()), pixels.data()))) {
        err = L"读取剪贴板图片的像素失败。";
        return false;
    }

    ComPtr<IWICBitmap> bitmap;
    if (FAILED(wic->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppPBGRA, w * 4,
                                           static_cast<UINT>(pixels.size()), pixels.data(),
                                           bitmap.Put())) ||
        !bitmap) {
        err = L"创建剪贴板图片的位图失败。";
        return false;
    }

    ComPtr<IWICFormatConverter> out;
    if (FAILED(wic->CreateFormatConverter(out.Put())) || !out ||
        FAILED(out->Initialize(bitmap.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                               nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        err = L"准备剪贴板图片失败。";
        return false;
    }

    doc = ImageDoc{};
    doc.path.clear();          // 没有文件：保存会走「另存为」
    doc.width = w;
    doc.height = h;
    doc.exifOrientation = 1;
    doc.initialRotation = 0;
    outPixels = std::move(out);
    return true;
}

}  // namespace

bool ClipboardHasImage() {
    const UINT png = PngFormat();
    bool has = false;
    if (!OpenClipboardRetry()) return false;
    has = IsClipboardFormatAvailable(CF_DIB) || IsClipboardFormatAvailable(CF_DIBV5) ||
          (png != 0 && IsClipboardFormatAvailable(png));
    CloseClipboard();
    return has;
}

std::wstring ClipboardImageFilePath() {
    std::wstring result;
    if (!IsClipboardFormatAvailable(CF_HDROP)) return result;
    if (!OpenClipboardRetry()) return result;

    if (HANDLE drop = GetClipboardData(CF_HDROP)) {
        HDROP hdrop = static_cast<HDROP>(drop);
        const UINT count = DragQueryFileW(hdrop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < count; ++i) {
            wchar_t path[MAX_PATH * 2]{};
            if (DragQueryFileW(hdrop, i, path, MAX_PATH * 2) == 0) continue;
            if (IsImagePath(path) && !IsDirectoryPath(path)) {
                result = path;
                break;
            }
        }
    }
    CloseClipboard();
    return result;
}

bool LoadClipboardImage(IWICImagingFactory* wic, ImageDoc& doc,
                        ComPtr<IWICFormatConverter>& outPixels, std::wstring& err) {
    const UINT png = PngFormat();
    if (!OpenClipboardRetry()) {
        err = L"剪贴板正被别的程序占用，稍后再试一次。";
        return false;
    }

    std::vector<BYTE> bytes;
    bool ok = false;

    // 1. 现成的 PNG（浏览器、截图工具都爱放这个格式，带透明通道且不损失）
    if (png != 0 && IsClipboardFormatAvailable(png)) {
        ok = CopyHandleBytes(GetClipboardData(png), bytes);
    }
    // 2. CF_DIBV5 / CF_DIB：拼成 BMP 再交给 WIC
    if (!ok) {
        for (UINT format : {static_cast<UINT>(CF_DIBV5), static_cast<UINT>(CF_DIB)}) {
            if (!IsClipboardFormatAvailable(format)) continue;
            std::vector<BYTE> dib;
            if (!CopyHandleBytes(GetClipboardData(format), dib)) continue;
            std::vector<BYTE> bmp;
            if (!DibToBmpBlob(dib, bmp)) continue;
            bytes = std::move(bmp);
            ok = true;
            break;
        }
    }
    CloseClipboard();

    if (!ok) {
        err = L"剪贴板里没有可用的图片。";
        return false;
    }
    return DecodeImageBytes(wic, bytes, doc, outPixels, err);
}
