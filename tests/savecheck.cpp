// savecheck.cpp —— 「保存朝向」这套东西的独立自检（不开界面、不改用户的图片）
//
// 覆盖三块风险最高的逻辑：
//   1. RotatePixels 的四个角是否落在正确位置（90/180/270 顺时针）；
//   2. EXIF 方向标签：没有 EXIF 时插入、有 EXIF 时原地改值（文件长度不变、像素不动）；
//   3. 按扩展名编码：PNG/JPEG 写出去能被 WIC 重新解码，尺寸正确。
//
// 编译：
//   g++ -std=c++17 -O2 -municode tests\savecheck.cpp src\pixels.cpp -o tests\out\savecheck.exe ^
//       -mconsole -static -lwindowscodecs -lole32 -luuid
// 用法：savecheck.exe [输出目录]     默认 tests\out
// 输出：每项一行 PASS/FAIL，最后 RESULT=ok / RESULT=fail

#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincodec.h>

#include <cstdio>
#include <string>
#include <vector>

#include "../src/pixels.h"

namespace {

int g_pass = 0;
int g_fail = 0;

void Check(const char* name, bool ok, const std::string& detail = std::string()) {
    if (ok) {
        ++g_pass;
        printf("PASS  %-34s %s\n", name, detail.c_str());
    } else {
        ++g_fail;
        printf("FAIL  %-34s %s\n", name, detail.c_str());
    }
    fflush(stdout);
}

std::string Narrow(const std::wstring& w) {
    if (w.empty()) return std::string();
    int need = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)need, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], need, nullptr, nullptr);
    return s;
}

struct Rgba {
    BYTE r, g, b, a;
};

// 8x4 的四角色块：四个角颜色各不相同，中间是灰
constexpr UINT kFixtureW = 64;
constexpr UINT kFixtureH = 32;

std::vector<BYTE> MakeFixturePixels() {
    std::vector<BYTE> px((size_t)kFixtureW * kFixtureH * 4);
    auto set = [&](UINT x, UINT y, Rgba c) {
        BYTE* p = px.data() + ((size_t)y * kFixtureW + x) * 4;
        p[0] = c.b;
        p[1] = c.g;
        p[2] = c.r;
        p[3] = c.a;
    };
    // 四个实心色块（不是四个点）：JPEG 有色度抽样，点状的角会被糊成灰
    for (UINT y = 0; y < kFixtureH; ++y) {
        for (UINT x = 0; x < kFixtureW; ++x) {
            const bool right = x >= kFixtureW / 2;
            const bool bottom = y >= kFixtureH / 2;
            Rgba c{128, 128, 128, 255};
            if (!right && !bottom) c = Rgba{255, 0, 0, 255};        // 左上 红
            if (right && !bottom) c = Rgba{0, 255, 0, 255};         // 右上 绿
            if (!right && bottom) c = Rgba{0, 0, 255, 255};         // 左下 蓝
            if (right && bottom) c = Rgba{255, 255, 255, 255};      // 右下 白
            set(x, y, c);
        }
    }
    return px;
}

bool ReadPixel(IWICImagingFactory* wic, const std::wstring& path, UINT x, UINT y, Rgba& out,
               UINT* width = nullptr, UINT* height = nullptr) {
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, decoder.Put()))) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.Put()))) return false;
    UINT w = 0, h = 0;
    frame->GetSize(&w, &h);
    if (width) *width = w;
    if (height) *height = h;
    if (x >= w || y >= h) return false;

    BYTE buf[4]{};
    WICRect rect{static_cast<INT>(x), static_cast<INT>(y), 1, 1};
    if (FAILED(frame->CopyPixels(&rect, 4, 4, buf))) return false;
    out.b = buf[0];
    out.g = buf[1];
    out.r = buf[2];
    out.a = buf[3];
    return true;
}

bool ReadWhole(const std::wstring& path, std::vector<BYTE>& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    out.resize(static_cast<size_t>(size.QuadPart));
    DWORD got = 0;
    const bool ok = out.empty() || (ReadFile(h, out.data(), (DWORD)out.size(), &got, nullptr) && got == out.size());
    CloseHandle(h);
    return ok;
}

std::string ColorName(const Rgba& c) {
    char buf[64];
    snprintf(buf, sizeof(buf), "(%u,%u,%u)", c.r, c.g, c.b);
    return buf;
}

bool Near(const Rgba& c, int r, int g, int b, int tol = 2) {
    return abs(c.r - r) <= tol && abs(c.g - g) <= tol && abs(c.b - b) <= tol;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::wstring dir = (argc > 1) ? argv[1] : L"tests\\out";
    CreateDirectoryW(dir.c_str(), nullptr);

    ComPtr<IWICImagingFactory> wic;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IWICImagingFactory, wic.PutVoid())) ||
        !wic) {
        printf("FAIL  WIC 初始化失败\nRESULT=fail\n");
        return 1;
    }

    const std::vector<BYTE> fixture = MakeFixturePixels();

    // ---- 1. 旋转数学 ----------------------------------------------------
    {
        std::vector<BYTE> out;
        UINT ow = 0, oh = 0;
        const bool r90 = RotatePixels(fixture, kFixtureW, kFixtureH, 90, out, ow, oh);
        auto at = [&](UINT x, UINT y) {
            const BYTE* p = out.data() + ((size_t)y * ow + x) * 4;
            return Rgba{p[2], p[1], p[0], p[3]};
        };
        // 顺时针 90：源 (0,h-1)蓝 → 目标 (0,0)；源 (0,0)红 → 目标 (ow-1,0)
        const bool ok90 = r90 && ow == kFixtureH && oh == kFixtureW &&
                          Near(at(0, 0), 0, 0, 255) && Near(at(ow - 1, 0), 255, 0, 0) &&
                          Near(at(0, oh - 1), 255, 255, 255) && Near(at(ow - 1, oh - 1), 0, 255, 0);
        Check("rotate90-corners", ok90, "size=" + std::to_string(ow) + "x" + std::to_string(oh) +
                                            " TL=" + ColorName(at(0, 0)) +
                                            " TR=" + ColorName(at(ow - 1, 0)));

        std::vector<BYTE> b;
        UINT bw = 0, bh = 0;
        const bool r180 = RotatePixels(fixture, kFixtureW, kFixtureH, 180, b, bw, bh);
        auto atb = [&](UINT x, UINT y) {
            const BYTE* p = b.data() + ((size_t)y * bw + x) * 4;
            return Rgba{p[2], p[1], p[0], p[3]};
        };
        Check("rotate180-corners", r180 && bw == kFixtureW && bh == kFixtureH &&
                                       Near(atb(0, 0), 255, 255, 255) &&
                                       Near(atb(bw - 1, bh - 1), 255, 0, 0),
              "TL=" + ColorName(atb(0, 0)));

        std::vector<BYTE> c;
        UINT cw = 0, ch = 0;
        const bool r270 = RotatePixels(fixture, kFixtureW, kFixtureH, 270, c, cw, ch);
        auto atc = [&](UINT x, UINT y) {
            const BYTE* p = c.data() + ((size_t)y * cw + x) * 4;
            return Rgba{p[2], p[1], p[0], p[3]};
        };
        Check("rotate270-corners", r270 && cw == kFixtureH && ch == kFixtureW &&
                                       Near(atc(0, 0), 0, 255, 0) &&
                                       Near(atc(cw - 1, ch - 1), 0, 0, 255),
              "TL=" + ColorName(atc(0, 0)));

        // 转四次回到原样
        std::vector<BYTE> acc = fixture;
        UINT aw = kFixtureW, ah = kFixtureH;
        for (int i = 0; i < 4; ++i) {
            std::vector<BYTE> next;
            RotatePixels(acc, aw, ah, 90, next, aw, ah);
            acc.swap(next);
        }
        Check("rotate4-roundtrip", aw == kFixtureW && ah == kFixtureH && acc == fixture,
              "size=" + std::to_string(aw) + "x" + std::to_string(ah));
    }

    // ---- 2. EXIF 标签 ---------------------------------------------------
    const std::wstring png = dir + L"\\savecheck-plain.png";
    const std::wstring jpg = dir + L"\\savecheck-plain.jpg";
    DeleteFileW(png.c_str());
    DeleteFileW(jpg.c_str());

    std::wstring err;
    Check("encode-png", EncodePixelsToFile(wic.Get(), png, fixture, kFixtureW, kFixtureH, err),
          Narrow(err));
    Check("encode-jpg", EncodePixelsToFile(wic.Get(), jpg, fixture, kFixtureW, kFixtureH, err),
          Narrow(err));

    {
        Rgba tl{};
        UINT w = 0, h = 0;
        const bool ok = ReadPixel(wic.Get(), jpg, 0, 0, tl, &w, &h) && w == kFixtureW &&
                        h == kFixtureH && Near(tl, 255, 0, 0, 6);
        Check("decode-jpg-roundtrip", ok, "size=" + std::to_string(w) + "x" + std::to_string(h) +
                                             " TL=" + ColorName(tl));
    }

    Check("exif-absent-before", ReadExifOrientation(jpg) == 0,
          "tag=" + std::to_string(ReadExifOrientation(jpg)));

    {
        std::vector<BYTE> before;
        ReadWhole(jpg, before);
        const ExifWriteResult r = WriteExifOrientation(jpg, 6, err);
        std::vector<BYTE> after;
        ReadWhole(jpg, after);
        // 插入段之后：文件应长 36 字节，且除了 SOI 后面那一段，其余字节逐字节相同
        bool tailSame = after.size() == before.size() + 36 &&
                        memcmp(after.data() + 38, before.data() + 2, before.size() - 2) == 0;
        Check("exif-insert", r == ExifWriteResult::Inserted && ReadExifOrientation(jpg) == 6 &&
                                 tailSame,
              "result=" + std::to_string((int)r) + " tag=" + std::to_string(ReadExifOrientation(jpg)) +
                  " size=" + std::to_string(after.size()) + " (before " +
                  std::to_string(before.size()) + ")");
    }

    {
        std::vector<BYTE> before;
        ReadWhole(jpg, before);
        const ExifWriteResult r = WriteExifOrientation(jpg, 8, err);
        std::vector<BYTE> after;
        ReadWhole(jpg, after);
        int diff = 0;
        for (size_t i = 0; i < after.size() && i < before.size(); ++i) {
            if (after[i] != before[i]) ++diff;
        }
        Check("exif-patch-in-place", r == ExifWriteResult::Patched &&
                                         ReadExifOrientation(jpg) == 8 && after.size() == before.size() &&
                                         diff >= 1 && diff <= 2,
              "result=" + std::to_string((int)r) + " tag=" + std::to_string(ReadExifOrientation(jpg)) +
                  " size=" + std::to_string(after.size()));
    }

    Check("exif-png-unsupported", WriteExifOrientation(png, 6, err) == ExifWriteResult::Unsupported,
          Narrow(err));

    // 映射表：tag <-> 角度
    {
        const bool ok = RotationOfExifOrientation(1) == 0 && RotationOfExifOrientation(6) == 90 &&
                        RotationOfExifOrientation(3) == 180 && RotationOfExifOrientation(8) == 270 &&
                        RotationOfExifOrientation(5) == -1 && ExifOrientationOfRotation(90) == 6 &&
                        ExifOrientationOfRotation(0) == 1;
        Check("exif-mapping", ok);
    }

    // ---- 3. 组合：旋转 + 编码 + 重新读回 --------------------------------
    {
        std::vector<BYTE> rotated;
        UINT rw = 0, rh = 0;
        RotatePixels(fixture, kFixtureW, kFixtureH, 90, rotated, rw, rh);

        const std::wstring out = dir + L"\\savecheck-rot.jpg";
        DeleteFileW(out.c_str());
        const bool wrote = EncodePixelsToFile(wic.Get(), out, rotated, rw, rh, err);

        Rgba tl{};
        UINT w = 0, h = 0;
        const bool read = ReadPixel(wic.Get(), out, 0, 0, tl, &w, &h);
        Check("rotate-then-encode", wrote && read && w == kFixtureH && h == kFixtureW &&
                                        Near(tl, 0, 0, 255, 8),
              "size=" + std::to_string(w) + "x" + std::to_string(h) + " TL=" + ColorName(tl));
        DeleteFileW(out.c_str());
    }

    wic.Reset();
    CoUninitialize();
    printf("RESULT=%s  (pass=%d fail=%d)\n", g_fail == 0 ? "ok" : "fail", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
