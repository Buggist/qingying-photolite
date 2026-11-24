#!/usr/bin/env python3
"""cursor_png2mask.py -- 把一张手绘光标图转成轻影能直接用的像素矩阵。

用途：用户用图标编辑器画的 32x32 手型光标（PNG/CUR/ICO/BMP 都行），
这里负责校验（只允许纯黑/纯白/全透明）、打印 ASCII 矩阵、生成可直接粘进
src/cursors.cpp 的 C++ 表，并可选输出一张放大预览图供人工确认。

用法：
  python cursor_png2mask.py open.png --name kOpenHand32
  python cursor_png2mask.py grab.png --name kGrabHand32 --preview out.png

约定：
  '#' = 纯黑（描边）   '+' = 纯白（填充）   '.' = 全透明
  alpha >= 128 视为不透明；中间 alpha 与灰色一律报错（光标必须非黑即白）。
退出码：0 正常；2 有违规像素（除非 --force）；1 读取失败。
"""
import argparse
import sys

try:
    from PIL import Image
except ImportError:  # pragma: no cover
    sys.exit("Pillow 未安装，无法读图")

BLACK = "#"
WHITE = "+"
CLEAR = "."
CHARS = {BLACK: 1, WHITE: 2, CLEAR: 0}


def classify(px):
    """返回 (字符, 错误说明或 None)。"""
    r, g, b, a = px
    if a < 128:
        return CLEAR, None
    lum = (r * 299 + g * 587 + b * 114) // 1000
    if lum <= 64 and max(r, g, b) <= 96:
        # 允许一点点偏色（截图/压缩导致），但必须够黑
        err = None if a == 255 else "alpha=%d 半透明黑" % a
        return BLACK, err
    if lum >= 192 and min(r, g, b) >= 160:
        err = None if a == 255 else "alpha=%d 半透明白" % a
        return WHITE, err
    if a < 255:
        return CLEAR, "alpha=%d 的半透明像素 (%d,%d,%d)" % (a, r, g, b)
    return CLEAR, "灰色像素 #%02X%02X%02X (亮度 %d)" % (r, g, b, lum)


def find_holes(rows, w, h):
    """返回"不与图外相通"的透明像素列表：从四边泛洪，没被淹到的透明点就是洞。"""
    outside = [[False] * w for _ in range(h)]
    stack = []
    for x in range(w):
        for y in (0, h - 1):
            if rows[y][x] == CLEAR and not outside[y][x]:
                outside[y][x] = True
                stack.append((x, y))
    for y in range(h):
        for x in (0, w - 1):
            if rows[y][x] == CLEAR and not outside[y][x]:
                outside[y][x] = True
                stack.append((x, y))
    while stack:
        x, y = stack.pop()
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            nx, ny = x + dx, y + dy
            if 0 <= nx < w and 0 <= ny < h and not outside[ny][nx] and rows[ny][nx] == CLEAR:
                outside[ny][nx] = True
                stack.append((nx, ny))
    return [(x, y) for y in range(h) for x in range(w)
            if rows[y][x] == CLEAR and not outside[y][x]]


def load(path):
    im = Image.open(path)
    # CUR/ICO 多帧时取最大一帧
    if getattr(im, "n_frames", 1) > 1:
        best = None
        for i in range(im.n_frames):
            im.seek(i)
            if best is None or im.size[0] * im.size[1] > best[0]:
                best = (im.size[0] * im.size[1], i)
        im.seek(best[1])
    if im.mode == "P":
        im = im.convert("RGBA")
    elif im.mode == "LA":
        im = im.convert("RGBA")
    elif im.mode not in ("RGBA", "RGB"):
        im = im.convert("RGBA")
    if im.mode == "RGB":
        # 没有 alpha 的图：当作全不透明
        im = im.convert("RGBA")
    return im


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("input")
    ap.add_argument("--size", type=int, default=32, help="期望的设计尺寸（默认 32）")
    ap.add_argument("--name", default="kHand32", help="生成的 C++ 数组名")
    ap.add_argument("--preview", help="输出放大 10 倍的预览 PNG")
    ap.add_argument("--matrix-out", help="把 ASCII 矩阵另存为文本文件")
    ap.add_argument("--force", action="store_true", help="有违规像素也继续")
    ap.add_argument("--fill-holes", action="store_true",
                    help="把被轮廓包住、不与外界相通的透明区填成纯白（内部忘了上色的情况）")
    args = ap.parse_args(argv)

    try:
        im = load(args.input)
    except Exception as exc:  # noqa: BLE001
        print("读取失败: %s" % exc)
        return 1

    w, h = im.size
    print("输入: %s" % args.input)
    print("尺寸: %dx%d  期望 %dx%d" % (w, h, args.size, args.size))
    if (w, h) != (args.size, args.size):
        print("! 尺寸不符：请在设计尺寸上画，或用 --size 指定实际尺寸")

    px = im.load()
    rows = []
    bad = []
    for y in range(h):
        row = []
        for x in range(w):
            ch, err = classify(px[x, y])
            if err:
                bad.append((x, y, err))
            row.append(ch)
        rows.append("".join(row))

    # 被轮廓包住的透明区：只画了黑边没填白时，这里会是"空心手"。
    # 空心能通过颜色校验，却是错的 —— 必须单独查。
    holes = find_holes(rows, w, h)
    if holes:
        print("\n发现 %d 个被黑边包住、不与外界相通的透明像素（内部没有上白色）：" % len(holes))
        for x, y in holes[:12]:
            print("  (%2d,%2d)" % (x, y))
        if len(holes) > 12:
            print("  ... 其余 %d 个略" % (len(holes) - 12))
        if args.fill_holes:
            filled = [list(r) for r in rows]
            for x, y in holes:
                filled[y][x] = WHITE
            rows = ["".join(r) for r in filled]
            print("已按 --fill-holes 填成纯白。")
        elif not args.force:
            print("空心手是错的：用油漆桶把内部填成纯白后重跑，或加 --fill-holes 自动填。")
            return 2

    if bad:
        print("\n发现 %d 个不合规像素（光标必须纯黑/纯白/全透明、无抗锯齿）：" % len(bad))
        for x, y, err in bad[:40]:
            print("  (%2d,%2d) %s" % (x, y, err))
        if len(bad) > 40:
            print("  ... 其余 %d 个略" % (len(bad) - 40))
        if not args.force:
            print("\n未生成矩阵。修掉这些像素后重跑，或加 --force 强制继续。")
            return 2
        print("（--force：继续生成，违规像素按最近的合规值处理）")

    # 统计与包围盒
    counts = {BLACK: 0, WHITE: 0, CLEAR: 0}
    x0, y0, x1, y1 = w, h, -1, -1
    for y, row in enumerate(rows):
        for x, ch in enumerate(row):
            counts[ch] += 1
            if ch != CLEAR:
                x0, y0 = min(x0, x), min(y0, y)
                x1, y1 = max(x1, x), max(y1, y)
    print("\n像素统计: 黑 %d  白 %d  透明 %d" % (counts[BLACK], counts[WHITE], counts[CLEAR]))
    if x1 >= 0:
        print("不透明包围盒: x %d..%d  y %d..%d  (%dx%d)"
              % (x0, x1, y0, y1, x1 - x0 + 1, y1 - y0 + 1))
        print("包围盒中心: (%.1f, %.1f)" % ((x0 + x1) / 2.0, (y0 + y1) / 2.0))
    else:
        print("! 整张图都是透明的")
    if counts[BLACK] == 0:
        print("! 没有黑色描边像素 —— 光标在浅色背景上会看不见")

    # ASCII 矩阵
    print("\n矩阵（'#' 黑  '+' 白  '.' 透明）：")
    head = "     " + "".join(str(x % 10) for x in range(w))
    print(head)
    body = []
    for y, row in enumerate(rows):
        line = "%3d  %s" % (y, row)
        body.append(line)
        print(line)
    if args.matrix_out:
        with open(args.matrix_out, "w", encoding="utf-8", newline="\n") as fh:
            fh.write("\n".join(body) + "\n")

    # C++ 表
    print("\n// ---- 粘进 src/cursors.cpp ----")
    print("const char* const %s[%d] = {" % (args.name, h))
    for row in rows:
        print('    "%s",' % row)
    print("};")

    # 预览图：10 倍最近邻，灰底，方便看黑白关系
    if args.preview:
        scale = 10
        out = Image.new("RGB", (w * scale, h * scale), (128, 128, 128))
        op = out.load()
        for y in range(h):
            for x in range(w):
                ch = rows[y][x]
                if ch == CLEAR:
                    continue
                col = (0, 0, 0) if ch == BLACK else (255, 255, 255)
                for dy in range(scale):
                    for dx in range(scale):
                        op[x * scale + dx, y * scale + dy] = col
        out.save(args.preview)
        print("\n预览图: %s" % args.preview)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
