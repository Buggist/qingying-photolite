// 轻影 PhotoLite —— WebP 解码（自带 libwebp，不依赖系统编解码器）
//
// 为什么要自带：Windows 10 自带的 "Microsoft Webp Decoder" 在很多机器上只是个空壳
// （本机 MSWebp.dll 只有 35 KB，真正的 libwebp 是 300 KB 起）。
// 实测：WIC 打开任何 webp 都返回 0x88982F8B = WINCODEC_ERR_COMPONENTINITIALIZEFAILURE，
// 于是所有走 WIC 的程序都看不了 webp —— 这正是"只能用浏览器看图"的根因。
//
// 所以这里静态链一份只含解码的 libwebp（dec + demux，无编码器），
// 静态图和动图都解，交给上面的动画层和渲染层，产物形态和 GIF 完全一致。
#pragma once

#include "common.h"

#include <wincodec.h>

// 扩展名是不是 .webp（不区分大小写）
bool IsWebpPath(const std::wstring& path);

// 解一张静态 webp 成 32bppPBGRA，包装成 WIC 位图（与动画帧同一种形态，
// 所以复制 / 另存为 / 缩放金字塔都不用为 webp 开特例）。
bool DecodeWebpStill(IWICImagingFactory* wic, const std::wstring& path,
                     ComPtr<IWICBitmapSource>& outPixels, UINT& width, UINT& height,
                     std::wstring& err);
