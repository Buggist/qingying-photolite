// 轻影 PhotoLite —— 像素搬运与"把当前朝向写回文件"
//
// 这里只做三件与文件格式有关的事，和界面无关：
//   1. 把 32bppPBGRA 的像素按 90/180/270 旋转（保存、复制都用它）；
//   2. 读 / 写 JPEG、TIFF 里的 EXIF 方向标签（写标签 = 一个像素都不重编码）；
//   3. 按扩展名挑编码器，把像素写成 PNG / JPEG / BMP / TIFF（先写临时文件再替换）。
#pragma once

#include "common.h"

#include <wincodec.h>

// ---- 像素 ----------------------------------------------------------------

// 顺时针旋转 PBGRA 像素。rotation 只接受 0/90/180/270（其它值返回 false）。
bool RotatePixels(const std::vector<BYTE>& src, UINT width, UINT height, int rotation,
                  std::vector<BYTE>& out, UINT& outWidth, UINT& outHeight);

// ---- EXIF 方向标签 -------------------------------------------------------

// EXIF 0x0112 的取值与"显示时需要顺时针转多少度"的对应关系（只覆盖纯旋转的那四个）。
// 1 -> 0°，3 -> 180°，6 -> 90°，8 -> 270°。镜像的 2/4/5/7 不参与，返回 -1。
int RotationOfExifOrientation(int tag);
// 反过来：给定需要顺时针旋转的角度，返回应该写进标签的值。不是 90 的整数倍时返回 0。
int ExifOrientationOfRotation(int rotation);

// 直接读文件字节，取第一个 EXIF 段里的方向标签。0 = 没有 / 读不懂。
int ReadExifOrientation(const std::wstring& path);

enum class ExifWriteResult {
    Patched,      // 原地改了已有标签的值（文件长度不变，像素零改动）
    Inserted,     // 文件里本来没有 EXIF 段，插入了一个只含方向的最小段
    Unsupported,  // 结构特殊（有 EXIF 但没有方向标签、或是镜像标签、或不是 JPEG/TIFF）
    Failed,
};

// 把方向写进文件。成功后 ReadExifOrientation(path) 应当等于 tag。
ExifWriteResult WriteExifOrientation(const std::wstring& path, int tag, std::wstring& err);

// ---- 编码 ----------------------------------------------------------------

// 这个扩展名能不能带 EXIF 方向标签（jpg / jpeg / jpe / jfif / tif / tiff）。
bool CanHoldExif(const std::wstring& path);

// 这个扩展名能不能写（png / jpg / jpeg / jpe / jfif / bmp / dib / tif / tiff）。
bool CanEncodeExtension(const std::wstring& path);
// JPEG 的默认质量（保存/另存为都从这一个常量来）
inline constexpr float kSaveJpegQuality = 0.95f;

// 把像素按扩展名编码成文件。内部先写 <path>.tmp-<pid> 再替换，
// 中途失败不会留下半个文件、也不会毁掉原文件。
bool EncodePixelsToFile(IWICImagingFactory* wic, const std::wstring& path,
                        const std::vector<BYTE>& pixels, UINT width, UINT height,
                        std::wstring& err);

// 从 WIC 源读出全部像素（PBGRA）
bool ReadAllPixels(IWICImagingFactory* wic, IWICBitmapSource* source, UINT width, UINT height,
                   std::vector<BYTE>& out);
