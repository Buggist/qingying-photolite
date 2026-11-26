#include "pixels.h"

#include <cstring>

namespace {

// ---------------------------------------------------------------------------
// 文件字节读写
// ---------------------------------------------------------------------------

bool ReadWholeFile(const std::wstring& path, std::vector<BYTE>& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE |
                                                       FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || size.QuadPart < 0 || size.QuadPart > 512ll * 1024 * 1024) {
        CloseHandle(h);
        return false;
    }
    out.resize(static_cast<size_t>(size.QuadPart));
    DWORD got = 0;
    bool ok = out.empty();
    if (!out.empty()) {
        ok = ReadFile(h, out.data(), static_cast<DWORD>(out.size()), &got, nullptr) != 0 &&
             got == out.size();
    }
    CloseHandle(h);
    return ok;
}

std::wstring TempSuffix() {
    return L".tmp-" + std::to_wstring(GetCurrentProcessId());
}

// 先写临时文件再替换：中途失败不会毁掉原文件，也不会留下半个文件。
bool ReplaceFileWithBytes(const std::wstring& path, const std::vector<BYTE>& bytes,
                          std::wstring& err) {
    const std::wstring temp = path + TempSuffix();

    HANDLE h = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = L"写不了临时文件（可能没有写入权限）。";
        return false;
    }
    DWORD written = 0;
    bool ok = false;
    if (!bytes.empty()) {
        ok = WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) != 0 &&
             written == bytes.size();
    }
    FlushFileBuffers(h);
    CloseHandle(h);

    if (!ok) {
        DeleteFileW(temp.c_str());
        err = L"写入失败（磁盘已满或被占用）。";
        return false;
    }

    if (!ReplaceFileW(path.c_str(), temp.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS,
                      nullptr, nullptr)) {
        if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileW(temp.c_str());
            err = L"替换原文件失败（它是不是只读、或者正被别的程序占用？）。";
            return false;
        }
    }
    return true;
}

bool PatchFileBytes(const std::wstring& path, size_t offset, const BYTE* data, size_t len,
                    std::wstring& err) {
    HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_DATA, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = L"原文件不可写（只读、或正被别的程序占用）。";
        return false;
    }
    LARGE_INTEGER pos{};
    pos.QuadPart = static_cast<LONGLONG>(offset);
    DWORD written = 0;
    const bool ok = SetFilePointerEx(h, pos, nullptr, FILE_BEGIN) &&
                    WriteFile(h, data, static_cast<DWORD>(len), &written, nullptr) &&
                    written == len;
    CloseHandle(h);
    if (!ok) err = L"写入方向标签失败。";
    return ok;
}

// ---------------------------------------------------------------------------
// TIFF / EXIF 结构
// ---------------------------------------------------------------------------

constexpr WORD kTagOrientation = 0x0112;

struct OrientationSlot {
    bool found = false;
    size_t valueOffset = 0;   // 相对 TIFF 头
    size_t valueBytes = 0;    // 2 或 4
    bool littleEndian = true;
};

// 在 TIFF 头（EXIF 段里的 TIFF 部分，或独立的 .tif 文件）里找方向标签。
OrientationSlot FindOrientationSlot(const BYTE* tiff, size_t len) {
    OrientationSlot slot;
    if (len < 8) return slot;

    bool little = false;
    if (tiff[0] == 'I' && tiff[1] == 'I') {
        little = true;
    } else if (tiff[0] == 'M' && tiff[1] == 'M') {
        little = false;
    } else {
        return slot;
    }

    auto rd16 = [&](size_t o) -> WORD {
        return little ? static_cast<WORD>(tiff[o] | (tiff[o + 1] << 8))
                      : static_cast<WORD>((tiff[o] << 8) | tiff[o + 1]);
    };
    auto rd32 = [&](size_t o) -> DWORD {
        return little ? (static_cast<DWORD>(tiff[o]) | (static_cast<DWORD>(tiff[o + 1]) << 8) |
                         (static_cast<DWORD>(tiff[o + 2]) << 16) |
                         (static_cast<DWORD>(tiff[o + 3]) << 24))
                      : ((static_cast<DWORD>(tiff[o]) << 24) |
                         (static_cast<DWORD>(tiff[o + 1]) << 16) |
                         (static_cast<DWORD>(tiff[o + 2]) << 8) | static_cast<DWORD>(tiff[o + 3]));
    };

    if (rd16(2) != 42) return slot;

    const size_t ifd0 = rd32(4);
    if (ifd0 + 2 > len) return slot;

    const WORD count = rd16(ifd0);
    for (WORD i = 0; i < count; ++i) {
        const size_t entry = ifd0 + 2 + static_cast<size_t>(i) * 12;
        if (entry + 12 > len) break;
        if (rd16(entry) != kTagOrientation) continue;
        if (rd32(entry + 4) != 1) return slot;   // 多值的方向标签不去碰
        const WORD type = rd16(entry + 2);
        if (type == 3) {
            slot.valueBytes = 2;
        } else if (type == 4) {
            slot.valueBytes = 4;
        } else {
            return slot;
        }
        slot.found = true;
        slot.valueOffset = entry + 8;
        slot.littleEndian = little;
        return slot;
    }
    return slot;
}

// JPEG 的段布局：第一个 EXIF APP1 的 TIFF 头在哪、有没有 EXIF APP1。
struct JpegLayout {
    bool isJpeg = false;
    bool hasExif = false;
    size_t exifTiffOffset = 0;   // EXIF APP1 里 "Exif\0\0" 之后的 TIFF 头位置
    size_t exifTiffLength = 0;
};

JpegLayout ScanJpeg(const std::vector<BYTE>& data) {
    JpegLayout layout;
    if (data.size() < 4 || data[0] != 0xFF || data[1] != 0xD8) return layout;
    layout.isJpeg = true;

    size_t p = 2;
    while (p + 4 <= data.size()) {
        if (data[p] != 0xFF) break;
        const BYTE marker = data[p + 1];
        if (marker == 0xFF) {   // 填充字节
            ++p;
            continue;
        }
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) {
            p += 2;
            continue;
        }
        if (marker == 0xDA) break;   // SOS：后面是熵编码数据
        const WORD len = static_cast<WORD>((data[p + 2] << 8) | data[p + 3]);
        if (len < 2 || p + 2 + len > data.size()) break;
        if (marker == 0xE1 && len >= 8 && memcmp(data.data() + p + 4, "Exif\0\0", 6) == 0) {
            layout.hasExif = true;
            layout.exifTiffOffset = p + 4 + 6;
            layout.exifTiffLength = len - 2 - 6;
            return layout;   // 只认第一个 EXIF 段（XMP 之类的不看）
        }
        p += 2 + len;
    }
    return layout;
}

// 只含方向标签的最小 EXIF 段：FFE1 + 段长 + "Exif\0\0" + TIFF 头 + IFD0（一条）
std::vector<BYTE> MakeMinimalExifSegment(int tag) {
    std::vector<BYTE> s;
    s.reserve(36);
    s.push_back(0xFF);
    s.push_back(0xE1);
    s.push_back(0x00);
    s.push_back(0x22);   // 段长 = 2 + 32
    const char exif[] = "Exif";
    s.insert(s.end(), exif, exif + 4);
    s.push_back(0x00);
    s.push_back(0x00);
    // TIFF 头（小端）
    const BYTE tiff[] = {
        'I',  'I',  0x2A, 0x00, 0x08, 0x00, 0x00, 0x00,   // 字节序 + 42 + IFD0 偏移 8
        0x01, 0x00,                                        // IFD0 条目数 1
        0x12, 0x01,                                        // tag 0x0112
        0x03, 0x00,                                        // type SHORT
        0x01, 0x00, 0x00, 0x00,                            // count 1
        0x00, 0x00, 0x00, 0x00,                            // value（下面填）
        0x00, 0x00, 0x00, 0x00,                            // 下一个 IFD = 0
    };
    const size_t tiffStart = s.size();
    s.insert(s.end(), tiff, tiff + sizeof(tiff));
    const size_t valuePos = tiffStart + 18;   // TIFF 里 value 字段的偏移
    s[valuePos] = static_cast<BYTE>(tag & 0xFF);
    s[valuePos + 1] = static_cast<BYTE>((tag >> 8) & 0xFF);
    return s;
}

void StoreTag(std::vector<BYTE>& bytes, size_t offset, size_t width, int tag, bool little) {
    for (size_t i = 0; i < width; ++i) {
        const size_t shift = little ? i * 8 : (width - 1 - i) * 8;
        bytes[offset + i] = static_cast<BYTE>((static_cast<unsigned>(tag) >> shift) & 0xFF);
    }
}

// PBGRA → BGRA（去预乘）。编码器要的是直通 alpha。
void Unpremultiply(const std::vector<BYTE>& src, std::vector<BYTE>& out) {
    out.resize(src.size());
    for (size_t i = 0; i + 3 < src.size(); i += 4) {
        const unsigned a = src[i + 3];
        if (a == 0 || a == 255) {
            out[i] = src[i];
            out[i + 1] = src[i + 1];
            out[i + 2] = src[i + 2];
        } else {
            for (int c = 0; c < 3; ++c) {
                const unsigned v = (static_cast<unsigned>(src[i + c]) * 255u + a / 2u) / a;
                out[i + c] = static_cast<BYTE>(v > 255 ? 255 : v);
            }
        }
        out[i + 3] = static_cast<BYTE>(a);
    }
}

std::wstring LowerExtension(const std::wstring& path) {
    std::wstring ext;
    const size_t dot = path.find_last_of(L'.');
    const size_t sep = path.find_last_of(L"\\/");
    if (dot == std::wstring::npos || (sep != std::wstring::npos && dot < sep)) return ext;
    ext = path.substr(dot);
    for (wchar_t& c : ext) {
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    return ext;
}

}  // namespace

bool RotatePixels(const std::vector<BYTE>& src, UINT width, UINT height, int rotation,
                  std::vector<BYTE>& out, UINT& outWidth, UINT& outHeight) {
    if (width == 0 || height == 0) return false;
    if (src.size() < static_cast<size_t>(width) * height * 4) return false;

    rotation = ((rotation % 360) + 360) % 360;
    if (rotation != 0 && rotation != 90 && rotation != 180 && rotation != 270) return false;

    if (rotation == 0) {
        out = src;
        outWidth = width;
        outHeight = height;
        return true;
    }

    outWidth = (rotation == 180) ? width : height;
    outHeight = (rotation == 180) ? height : width;
    out.resize(static_cast<size_t>(outWidth) * outHeight * 4);

    const size_t srcStride = static_cast<size_t>(width) * 4;
    const size_t dstStride = static_cast<size_t>(outWidth) * 4;
    for (UINT y = 0; y < height; ++y) {
        const BYTE* row = src.data() + static_cast<size_t>(y) * srcStride;
        for (UINT x = 0; x < width; ++x) {
            const BYTE* px = row + static_cast<size_t>(x) * 4;
            UINT dx = 0;
            UINT dy = 0;
            switch (rotation) {
                case 90:    // 顺时针：源 (x,y) → 目标 (height-1-y, x)
                    dx = height - 1 - y;
                    dy = x;
                    break;
                case 180:
                    dx = width - 1 - x;
                    dy = height - 1 - y;
                    break;
                default:    // 270 顺时针（= 逆时针 90）：源 (x,y) → 目标 (y, width-1-x)
                    dx = y;
                    dy = width - 1 - x;
                    break;
            }
            memcpy(out.data() + static_cast<size_t>(dy) * dstStride + static_cast<size_t>(dx) * 4,
                   px, 4);
        }
    }
    return true;
}

int RotationOfExifOrientation(int tag) {
    switch (tag) {
        case 1: return 0;
        case 3: return 180;
        case 6: return 90;
        case 8: return 270;
        default: return -1;
    }
}

int ExifOrientationOfRotation(int rotation) {
    switch (((rotation % 360) + 360) % 360) {
        case 0: return 1;
        case 90: return 6;
        case 180: return 3;
        case 270: return 8;
        default: return 0;
    }
}

int ReadExifOrientation(const std::wstring& path) {
    std::vector<BYTE> data;
    if (!ReadWholeFile(path, data)) return 0;

    const JpegLayout jpeg = ScanJpeg(data);
    if (jpeg.isJpeg) {
        if (!jpeg.hasExif) return 0;
        const OrientationSlot slot =
            FindOrientationSlot(data.data() + jpeg.exifTiffOffset, jpeg.exifTiffLength);
        if (!slot.found) return 0;
        const BYTE* p = data.data() + jpeg.exifTiffOffset + slot.valueOffset;
        if (slot.valueBytes == 2) {
            return slot.littleEndian ? (p[0] | (p[1] << 8)) : ((p[0] << 8) | p[1]);
        }
        const DWORD v = slot.littleEndian
                            ? (p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<DWORD>(p[3]) << 24))
                            : ((static_cast<DWORD>(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3]);
        return static_cast<int>(v);
    }

    // 独立的 TIFF
    if (data.size() >= 8 && ((data[0] == 'I' && data[1] == 'I') || (data[0] == 'M' && data[1] == 'M'))) {
        const OrientationSlot slot = FindOrientationSlot(data.data(), data.size());
        if (!slot.found) return 0;
        const BYTE* p = data.data() + slot.valueOffset;
        if (slot.valueBytes == 2) {
            return slot.littleEndian ? (p[0] | (p[1] << 8)) : ((p[0] << 8) | p[1]);
        }
        const DWORD v = slot.littleEndian
                            ? (p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<DWORD>(p[3]) << 24))
                            : ((static_cast<DWORD>(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3]);
        return static_cast<int>(v);
    }
    return 0;
}

ExifWriteResult WriteExifOrientation(const std::wstring& path, int tag, std::wstring& err) {
    if (tag < 1 || tag > 8) {
        err = L"方向值不合法。";
        return ExifWriteResult::Failed;
    }

    std::vector<BYTE> data;
    if (!ReadWholeFile(path, data)) {
        err = L"读不了这个文件。";
        return ExifWriteResult::Failed;
    }

    const JpegLayout jpeg = ScanJpeg(data);
    if (jpeg.isJpeg) {
        if (jpeg.hasExif) {
            const OrientationSlot slot =
                FindOrientationSlot(data.data() + jpeg.exifTiffOffset, jpeg.exifTiffLength);
            if (!slot.found) {
                err = L"这张图的 EXIF 里没有方向标签，硬加会打乱其余元数据。";
                return ExifWriteResult::Unsupported;
            }
            const size_t abs = jpeg.exifTiffOffset + slot.valueOffset;
            std::vector<BYTE> value(slot.valueBytes, 0);
            StoreTag(value, 0, slot.valueBytes, tag, slot.littleEndian);
            if (!PatchFileBytes(path, abs, value.data(), value.size(), err)) {
                return ExifWriteResult::Failed;
            }
            if (ReadExifOrientation(path) != tag) {
                err = L"写入后校验没通过。";
                return ExifWriteResult::Failed;
            }
            return ExifWriteResult::Patched;
        }

        // 没有 EXIF：插入一个只含方向的最小段（放在 SOI 之后，成为第一个 APP1）
        const std::vector<BYTE> segment = MakeMinimalExifSegment(tag);
        std::vector<BYTE> out;
        out.reserve(data.size() + segment.size());
        out.push_back(data[0]);
        out.push_back(data[1]);
        out.insert(out.end(), segment.begin(), segment.end());
        out.insert(out.end(), data.begin() + 2, data.end());
        if (!ReplaceFileWithBytes(path, out, err)) return ExifWriteResult::Failed;
        if (ReadExifOrientation(path) != tag) {
            err = L"写入后校验没通过。";
            return ExifWriteResult::Failed;
        }
        return ExifWriteResult::Inserted;
    }

    // 独立的 TIFF：只能改已有标签，插不进去（会移动所有数据的偏移）
    if (data.size() >= 8 && ((data[0] == 'I' && data[1] == 'I') || (data[0] == 'M' && data[1] == 'M'))) {
        const OrientationSlot slot = FindOrientationSlot(data.data(), data.size());
        if (!slot.found) {
            err = L"这个 TIFF 里没有方向标签，硬加会移动图像数据的偏移。";
            return ExifWriteResult::Unsupported;
        }
        std::vector<BYTE> value(slot.valueBytes, 0);
        StoreTag(value, 0, slot.valueBytes, tag, slot.littleEndian);
        if (!PatchFileBytes(path, slot.valueOffset, value.data(), value.size(), err)) {
            return ExifWriteResult::Failed;
        }
        if (ReadExifOrientation(path) != tag) {
            err = L"写入后校验没通过。";
            return ExifWriteResult::Failed;
        }
        return ExifWriteResult::Patched;
    }

    err = L"这个格式不带 EXIF 方向标签。";
    return ExifWriteResult::Unsupported;
}

bool CanHoldExif(const std::wstring& path) {
    const std::wstring ext = LowerExtension(path);
    return ext == L".jpg" || ext == L".jpeg" || ext == L".jpe" || ext == L".jfif" ||
           ext == L".tif" || ext == L".tiff";
}

bool CanEncodeExtension(const std::wstring& path) {
    const std::wstring ext = LowerExtension(path);
    return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".jpe" ||
           ext == L".jfif" || ext == L".bmp" || ext == L".dib" || ext == L".tif" ||
           ext == L".tiff";
}

bool ReadAllPixels(IWICImagingFactory* wic, IWICBitmapSource* source, UINT width, UINT height,
                   std::vector<BYTE>& out) {
    if (!source || width == 0 || height == 0) return false;

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(conv.Put())) || !conv) return false;
    if (FAILED(conv->Initialize(source, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }

    const UINT stride = width * 4;
    out.resize(static_cast<size_t>(stride) * height);
    return SUCCEEDED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(out.size()), out.data()));
}

bool EncodePixelsToFile(IWICImagingFactory* wic, const std::wstring& path,
                        const std::vector<BYTE>& pixels, UINT width, UINT height,
                        std::wstring& err) {
    if (!wic) {
        err = L"WIC 未初始化。";
        return false;
    }
    const std::wstring ext = LowerExtension(path);
    GUID container{};
    WICPixelFormatGUID outFormat{};
    if (ext == L".png") {
        container = GUID_ContainerFormatPng;
        outFormat = GUID_WICPixelFormat32bppBGRA;
    } else if (ext == L".bmp" || ext == L".dib") {
        container = GUID_ContainerFormatBmp;
        outFormat = GUID_WICPixelFormat32bppBGRA;
    } else if (ext == L".tif" || ext == L".tiff") {
        container = GUID_ContainerFormatTiff;
        outFormat = GUID_WICPixelFormat32bppBGRA;
    } else if (ext == L".jpg" || ext == L".jpeg" || ext == L".jpe" || ext == L".jfif") {
        container = GUID_ContainerFormatJpeg;
        outFormat = GUID_WICPixelFormat24bppBGR;
    } else {
        err = L"不支持写成这个格式（可以选 PNG / JPEG / BMP / TIFF）。";
        return false;
    }

    // 编码器要直通 alpha，我们的显示缓冲是预乘的
    std::vector<BYTE> straight;
    Unpremultiply(pixels, straight);

    ComPtr<IWICBitmap> bitmap;
    if (FAILED(wic->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppBGRA, width * 4,
                                           static_cast<UINT>(straight.size()), straight.data(),
                                           bitmap.Put())) ||
        !bitmap) {
        err = L"创建输出位图失败。";
        return false;
    }

    const std::wstring temp = path + TempSuffix();

    bool ok = false;
    {
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame;
        ComPtr<IPropertyBag2> bag;
        if (SUCCEEDED(wic->CreateStream(stream.Put())) && stream &&
            SUCCEEDED(stream->InitializeFromFilename(temp.c_str(), GENERIC_WRITE)) &&
            SUCCEEDED(wic->CreateEncoder(container, nullptr, encoder.Put())) && encoder &&
            SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
            SUCCEEDED(encoder->CreateNewFrame(frame.Put(), bag.Put())) && frame) {
            if (bag) {
                PROPBAG2 option{};
                option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
                VARIANT value{};
                value.vt = VT_R4;
                value.fltVal = kSaveJpegQuality;
                bag->Write(1, &option, &value);
            }
            if (SUCCEEDED(frame->Initialize(bag.Get())) && SUCCEEDED(frame->SetSize(width, height)) &&
                SUCCEEDED(frame->SetPixelFormat(&outFormat)) &&
                SUCCEEDED(frame->WriteSource(bitmap.Get(), nullptr)) && SUCCEEDED(frame->Commit()) &&
                SUCCEEDED(encoder->Commit())) {
                ok = true;
            }
        }
    }

    if (!ok) {
        DeleteFileW(temp.c_str());
        err = L"编码失败（磁盘已满或格式不支持）。";
        return false;
    }

    if (!ReplaceFileW(path.c_str(), temp.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr,
                      nullptr)) {
        // 目标不存在（另存为的新文件）时 ReplaceFile 必然失败，改用改名
        if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileW(temp.c_str());
            err = L"保存到目标位置失败。";
            return false;
        }
    }
    return true;
}
