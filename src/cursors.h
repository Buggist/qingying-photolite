// 轻影 PhotoLite —— 手型光标（图片可拖动时 / 拖动中）
#pragma once

#include "common.h"

// 照片查看器在"图片超出窗口"时会换成一只张开的手，按住拖动时变成握住的手。
// 已确认这两个**不是**系统光标：`C:\Windows\Cursors` 里只有 aero_link（竖着食指的
// "指点手"）和 aero_move（四向箭头），IDC_* 常量里也没有"抓握"这一类。所以和工具条
// 图标一样，这里自己画：32x32 三色像素图（纯黑描边 / 纯白填充 / 透明），存在
// cursors.cpp 的常量表里，不引入外部 .cur 资源、也不改 exe 体积多少。
namespace pl {

// 32bpp 顶朝下的 DIB（带 alpha），供 CreatePanCursor 使用，也方便测试工具直接存图。
// 成功时返回的 HBITMAP 由调用方 DeleteObject。
HBITMAP RenderHandBitmap(int sizePx, bool grabbed);

// 生成光标；调用方负责 DestroyIcon。失败返回 nullptr（调用方退回系统箭头）。
HICON CreatePanCursor(int sizePx, bool grabbed);

}  // namespace pl
