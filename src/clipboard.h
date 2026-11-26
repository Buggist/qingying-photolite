// 轻影 PhotoLite —— 从剪贴板取图片
#pragma once

#include "common.h"
#include "image.h"

#include <wincodec.h>

// 剪贴板里有没有可以直接当图片粘贴的东西（位图，或已解码好的 PNG）
bool ClipboardHasImage();

// 剪贴板里的图片解码成 32bppPBGRA。
// 成功后 doc.path 为空、doc.initialRotation 为 0 —— 即"还没有文件"的状态。
bool LoadClipboardImage(IWICImagingFactory* wic, ImageDoc& doc,
                        ComPtr<IWICFormatConverter>& outPixels, std::wstring& err);

// 剪贴板里如果是"复制的文件"，返回第一个图片文件的完整路径（否则空）。
// 让「复制一个图片文件 → Ctrl+V」也能直接打开。
std::wstring ClipboardImageFilePath();
