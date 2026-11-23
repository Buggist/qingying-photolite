// 轻影 PhotoLite —— 图片加载与目录枚举（WIC）
#pragma once

#include "common.h"

#include <wincodec.h>

struct ImageDoc {
    std::wstring path;
    UINT width = 0;             // 原始像素宽
    UINT height = 0;            // 原始像素高
    int exifOrientation = 1;    // EXIF 0x0112，1..8
    int initialRotation = 0;    // 由 EXIF 推出的顺时针旋转角（0/90/180/270）
};

// 解码第 0 帧为 32bppPBGRA（Direct2D 可直接用于绘制）
bool LoadImage(IWICImagingFactory* wic, const std::wstring& path, ImageDoc& doc,
               ComPtr<IWICFormatConverter>& outPixels, std::wstring& err);

// 用 Fant 重采样生成降采样副本（用于缩小时的高质量显示）
bool ScaleImage(IWICImagingFactory* wic, IWICBitmapSource* src, UINT width, UINT height,
                ComPtr<IWICFormatConverter>& out);

bool IsImagePath(const std::wstring& path);
bool IsDirectoryPath(const std::wstring& path);

// 目录下所有支持的图片，按资源管理器习惯做自然排序
std::vector<std::wstring> ListImagesInFolder(const std::wstring& dir);

std::wstring FileNameOf(const std::wstring& path);
std::wstring DirNameOf(const std::wstring& path);
