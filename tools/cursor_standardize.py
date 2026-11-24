#!/usr/bin/env python3
"""cursor_standardize.py -- 把用户手绘的光标图标准化成能直接装进轻影的矩阵。

用户是在图标编辑器里手绘的，交过来通常带三个问题，这里一次处理掉：

  1. **半透明像素**：编辑器没有"硬橡皮擦"，擦掉的像素 alpha 是 200 之类的中间值。
     这里做"透明度归一化"：alpha >= 128 视为不透明（拉成 255），< 128 视为全透明（归零）。
     颜色不再做判断 —— 只要 RGB 是纯黑/纯白就照用，保留用户原有的画法。
  2. **在 32x32 画布里的位置**：手往往偏右下、腕部不在固定位置。
     这里按"腕部锚点"对齐：所有帧的手腕底边落在同一行、腕部水平中心落在热点列，
     这样张开手和握拳切换时光标不会跳。
  3. **越界**：平移后如果有像素被推出画布，会明确报错而不是悄悄裁掉。

用法：
  python tools/cursor_standardize.py --out tests/out \
      --inputs open-hand.cur grab-3.cur --labels open grab

产物：std-<label>.png（对齐+归一化后的 32x32 RGBA）、std-<label>-x8.png、
      std-tables.txt（可粘贴的 C++ 表）、std-board.png（1:1 与 8 倍对照）。
"""
import argparse
import os
import sys

from PIL import Image

BLACK = "#"
WHITE = "+"
CLEAR = "."
SIZE = 32

BASELINE_ROW = 29      # 手腕底边（含黑边）统一落在这一行，下面留 2 行空白
HOTSPOT_COL = 16       # 热点列 = 腕部水平中心
ANCHOR_BAND = 0.30     # 取手部包围盒最下面 30% 作为"腕部"来算水平中心


def load32(path):
    im = Image.open(path)
    if getattr(im, "n_frames", 1) > 1:
        best = max(range(im.n_frames), key=lambda i: (im.seek(i), im.size[0] * im.size[1])[1])
        im.seek(best)
    im = im.convert("RGBA")
    if im.size != (SIZE, SIZE):
        raise SystemExit("%s 尺寸是 %s，不是 %dx%d" % (path, im.size, SIZE, SIZE))
    return im


def harden_alpha(im):
    """透明度归一化：>=128 拉成 255，<128 归零。返回 (新图, 被改动的像素数)。"""
    px = im.load()
    changed = 0
    for y in range(SIZE):
        for x in range(SIZE):
            r, g, b, a = px[x, y]
            if a >= 128:
                if a != 255:
                    changed += 1
                px[x, y] = (r, g, b, 255)
            else:
                if a != 0:
                    changed += 1
                px[x, y] = (0, 0, 0, 0)
    return im, changed


def char_of(px):
    r, g, b, a = px
    if a == 0:
        return CLEAR
    lum = (r * 299 + g * 587 + b * 114) // 1000
    if lum <= 64:
        return BLACK
    if lum >= 192:
        return WHITE
    return "?"          # 灰像素：既不黑也不白，报错让用户决定


def analyze(im):
    px = im.load()
    rows = ["".join(char_of(px[x, y]) for x in range(SIZE)) for y in range(SIZE)]
    bad = [(x, y) for y in range(SIZE) for x, ch in enumerate(rows[y]) if ch == "?"]
    return rows, bad


def bbox(rows):
    xs, ys = [], []
    for y, row in enumerate(rows):
        for x, ch in enumerate(row):
            if ch != CLEAR:
                xs.append(x)
                ys.append(y)
    if not xs:
        raise SystemExit("整张图都是透明的")
    return min(xs), min(ys), max(xs), max(ys)


def wrist_center_x(rows, top, bottom):
    """腕部水平中心：手部最下面 30% 里、最左最右不透明像素的中点。"""
    y0 = bottom - max(1, int(round((bottom - top + 1) * ANCHOR_BAND))) + 1
    xs = []
    for y in range(max(0, y0), bottom + 1):
        for x, ch in enumerate(rows[y]):
            if ch != CLEAR:
                xs.append(x)
    return (min(xs) + max(xs)) / 2.0


def shift_rows(rows, dx, dy):
    out = [[CLEAR] * SIZE for _ in range(SIZE)]
    for y, row in enumerate(rows):
        for x, ch in enumerate(row):
            if ch == CLEAR:
                continue
            nx, ny = x + dx, y + dy
            if not (0 <= nx < SIZE and 0 <= ny < SIZE):
                raise SystemExit("平移 (%+d,%+d) 会把 (%d,%d) 推出画布，请先手工挪一下" % (dx, dy, x, y))
            out[ny][nx] = ch
    return ["".join(r) for r in out]


def rows_to_png(rows):
    im = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    px = im.load()
    for y, row in enumerate(rows):
        for x, ch in enumerate(row):
            if ch == BLACK:
                px[x, y] = (0, 0, 0, 255)
            elif ch == WHITE:
                px[x, y] = (255, 255, 255, 255)
    return im


def upscale(im, scale, bg):
    big = im.resize((im.width * scale, im.height * scale), Image.NEAREST)
    base = Image.new("RGB", big.size, bg)
    base.paste(big, (0, 0), big)
    return base


def cpp_table(rows, name):
    lines = ["const char* const %s[%d] = {" % (name, SIZE)]
    lines += ['    "%s",' % r for r in rows]
    lines.append("};")
    return "\n".join(lines)


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("--inputs", nargs="+", required=True)
    ap.add_argument("--labels", nargs="+")
    ap.add_argument("--out", default="tests/out")
    ap.add_argument("--baseline-row", type=int, default=BASELINE_ROW)
    ap.add_argument("--hotspot-col", type=int, default=HOTSPOT_COL)
    args = ap.parse_args(argv)

    labels = args.labels or [os.path.splitext(os.path.basename(p))[0] for p in args.inputs]
    if len(labels) != len(args.inputs):
        raise SystemExit("--labels 数量要和 --inputs 一致")
    os.makedirs(args.out, exist_ok=True)

    results = []
    for path, label in zip(args.inputs, labels):
        print("=== %s (%s) ===" % (label, os.path.basename(path)))
        im = load32(path)
        im, changed = harden_alpha(im)
        print("  透明度归一化：改动 %d 个像素" % changed)
        rows, bad = analyze(im)
        if bad:
            print("  ! 有 %d 个灰像素（既不是黑也不是白），坐标：%s" % (len(bad), bad[:10]))
            return 2
        x0, y0, x1, y1 = bbox(rows)
        cx = wrist_center_x(rows, y0, y1)
        dx = int(round(args.hotspot_col - cx))
        dy = int(round(args.baseline_row - y1))
        print("  包围盒 x %d..%d  y %d..%d　腕心 x=%.1f" % (x0, x1, y0, y1, cx))
        print("  平移 (%+d, %+d) → 腕心落 %d、底边落 %d" % (dx, dy, args.hotspot_col, args.baseline_row))
        rows = shift_rows(rows, dx, dy)
        out_png = os.path.join(args.out, "std-%s.png" % label)
        rows_to_png(rows).save(out_png)
        upscale(rows_to_png(rows), 8, (232, 238, 246)).save(
            os.path.join(args.out, "std-%s-x8.png" % label))
        results.append((label, rows, out_png))
        print("  -> %s" % out_png)

    # 对照板：1:1 一排 + 8 倍一排
    tiles = []
    for label, rows, _ in results:
        im = rows_to_png(rows)
        tiles.append((upscale(im, 1, (232, 238, 246)), upscale(im, 8, (232, 238, 246))))
    pad = 10
    w = sum(t[1].width for t in tiles) + pad * (len(tiles) + 1)
    h = pad + 32 + pad + tiles[0][1].height + pad
    board = Image.new("RGB", (w, h), (232, 238, 246))
    x = pad
    for small, big in tiles:
        board.paste(small, (x, pad))
        board.paste(big, (x, pad + 32 + pad))
        x += big.width + pad
    board.save(os.path.join(args.out, "std-board.png"))
    print("\n对照板: %s" % os.path.join(args.out, "std-board.png"))

    with open(os.path.join(args.out, "std-tables.txt"), "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n\n".join(cpp_table(rows, "kStd" + label.capitalize())
                             for label, rows, _ in results) + "\n")
    print("C++ 表: %s" % os.path.join(args.out, "std-tables.txt"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
