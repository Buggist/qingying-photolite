#!/usr/bin/env python3
"""cursor_art.py -- 用"白色行区间 + 自动描边"的方式画 32x32 手型光标像素图。

为什么换这种方法：
  以前用 GDI 多边形描边（BEGIN_PATH + StrokeAndFillPath），在 32x32 上完全失控 ——
  1.7px 的笔画吃掉 2px 的指缝，指缝消失、四指糊成一块黑砖（实测：张开的四指白芯只剩
  1px 宽，握住的拳头第 11 行整行全黑）。像素图必须逐像素控制。

新方法的规则（结构性保证，不是补丁）：
  * 只手工写**白色填充**的行区间（span），人只关心"手是什么形状"；
  * 黑边由程序自动外扩 1px 生成（8 邻域）—— 描边永远恰好 1px，绝不会吃进白芯；
  * 指缝 = 两根手指白芯之间留 1 列空隙，自动描边会把它填成 1px 黑线；
  * 三色以外不可能出现：输出只有 黑/白/透明，天然无抗锯齿。

用法：
  python tools/cursor_art.py --out tests/out
产物：art-open-32.png / art-grab-32.png（原始尺寸，带 alpha）、
      art-open-x12.png / art-grab-x12.png（12 倍放大，灰底）、
      art-tables.txt（可直接粘进 src/cursors.cpp 的 C++ 常量表）
"""
import argparse
import os

import numpy as np
from PIL import Image

SIZE = 32

# ---------------------------------------------------------------- 白色填充区间
# 每项 (y, x1, x2)，闭区间，x 向右、y 向下，单位 = 像素。
# 拇指单独写一份，张开手和握住手**共用同一份**（用户的要求：握住的拇指沿用张开的拇指，
# 抓握只靠四指的变化表达，不做透视、不把拇指横叠在手背上）。

THUMB = [
    (13, 9, 10),
    (14, 7, 10),
    (15, 6, 10),
    (16, 5, 10),
    (17, 5, 10),
    (18, 6, 10),
    (19, 8, 10),
    (20, 10, 10),
]

# 掌与腕：两份共用（握起的拳头掌形不变）。
# 底边不再收成一个 V（那是"连指手套"的观感）：先平两行，再略收，然后结束。
PALM = [
    (23, 11, 21),
    (24, 11, 21),
    (25, 12, 20),
]

# 拇指和掌之间留一道**接缝**：拇指伸出的那几行，掌的左边界右移一列，
# 让自动描边在两者之间画出一条 1px 黑线。没有这条缝，拇指就融进掌里变成一块肉。
CREASE_ROWS = range(14, 20)
THUMB_SEAM_X1 = 12

# 张开的手：四指白芯各 2px 宽，指缝留 1 列空隙（→ 变成 1px 黑线）。
# 列位：食指 11-12、中指 14-15、无名指 17-18、小指 20-21；指缝 13/16/19。
OPEN_TOP = []
for y in range(6, 13):              # 食指
    OPEN_TOP.append((y, 11, 12))
for y in range(3, 13):              # 中指（最长）
    OPEN_TOP.append((y, 14, 15))
for y in range(4, 13):              # 无名指
    OPEN_TOP.append((y, 17, 18))
for y in range(8, 13):              # 小指（最短）
    OPEN_TOP.append((y, 20, 21))
OPEN_PALM_TOP = [(y, THUMB_SEAM_X1 if y in CREASE_ROWS else 11, 22) for y in range(12, 23)]

# 握住的手：四指蜷起 → 只剩四段指节鼓包（中指/无名指高一行），
# 指缝下延两行变成 2px 深的关节凹口；拇指位置和形状跟张开手完全一致。
GRAB_TOP = [
    (11, 14, 15), (11, 17, 18),                     # 中指、无名指的指节最高
    (12, 11, 12), (12, 14, 15), (12, 17, 18), (12, 20, 21),
    (13, 11, 12), (13, 14, 15), (13, 17, 18), (13, 20, 21),
]
GRAB_PALM_TOP = [(y, THUMB_SEAM_X1 if y in CREASE_ROWS else 11, 22) for y in range(14, 23)]


def spans_to_white(spans):
    """白色区间 → 布尔掩码。同 x 重叠没关系（并按位或）。"""
    white = np.zeros((SIZE, SIZE), dtype=bool)
    for y, x1, x2 in spans:
        if not (0 <= y < SIZE):
            raise ValueError("y 越界: %d" % y)
        if not (0 <= x1 <= x2 < SIZE):
            raise ValueError("x 区间越界: %d..%d (y=%d)" % (x1, x2, y))
        white[y, x1:x2 + 1] = True
    return white


def outline(white):
    """8 邻域外扩 1px：任何与白相邻的透明像素变黑。返回 (black, white) 掩码。"""
    padded = np.zeros((SIZE + 2, SIZE + 2), dtype=bool)
    padded[1:-1, 1:-1] = white
    dilated = np.zeros_like(white)
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            if dy == 0 and dx == 0:
                continue
            dilated |= padded[1 + dy:1 + dy + SIZE, 1 + dx:1 + dx + SIZE]
    black = dilated & ~white
    return black, white


def to_matrix(white):
    black, white = outline(white)
    rows = []
    for y in range(SIZE):
        row = []
        for x in range(SIZE):
            if white[y, x]:
                row.append("+")
            elif black[y, x]:
                row.append("#")
            else:
                row.append(".")
        rows.append("".join(row))
    return rows


def to_rgba(rows):
    arr = np.zeros((SIZE, SIZE, 4), dtype=np.uint8)
    for y, row in enumerate(rows):
        for x, ch in enumerate(row):
            if ch == "+":
                arr[y, x] = (255, 255, 255, 255)
            elif ch == "#":
                arr[y, x] = (0, 0, 0, 255)
    return arr


def save_preview(arr, path, scale, bg=(128, 128, 128)):
    im = Image.fromarray(arr, "RGBA").resize((SIZE * scale, SIZE * scale), Image.NEAREST)
    base = Image.new("RGB", im.size, bg)
    base.paste(im, (0, 0), im)
    base.save(path)


def cpp_table(rows, name):
    lines = ["const char* const %s[%d] = {" % (name, SIZE)]
    for row in rows:
        lines.append('    "%s",' % row)
    lines.append("};")
    return "\n".join(lines)


def report(rows, label):
    white = sum(r.count("+") for r in rows)
    black = sum(r.count("#") for r in rows)
    clear = SIZE * SIZE - white - black
    # 白芯宽度检查：每行最宽的白区段
    narrow = []
    for y, row in enumerate(rows):
        run = best = 0
        for ch in row:
            run = run + 1 if ch == "+" else 0
            best = max(best, run)
        if best == 1:
            narrow.append(y)
    print("[%s] 白 %d  黑 %d  透明 %d" % (label, white, black, clear))
    if narrow:
        print("[%s] ! 这些行只有 1px 宽的白，容易糊：%s" % (label, narrow))
    if rows[0].count("+") or rows[0].count("#"):
        print("[%s] ! 顶行被描边裁切" % label)
    if rows[-1].count("+") or rows[-1].count("#"):
        print("[%s] ! 底行被描边裁切" % label)


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default="tests/out")
    args = ap.parse_args(argv)
    os.makedirs(args.out, exist_ok=True)

    art = {
        "open": spans_to_white(THUMB + OPEN_PALM_TOP + PALM + OPEN_TOP),
        "grab": spans_to_white(THUMB + GRAB_PALM_TOP + PALM + GRAB_TOP),
    }
    tables = []
    for label, white in art.items():
        rows = to_matrix(white)
        report(rows, label)
        arr = to_rgba(rows)
        Image.fromarray(arr, "RGBA").save(os.path.join(args.out, "art-%s-32.png" % label))
        save_preview(arr, os.path.join(args.out, "art-%s-x12.png" % label), 12)
        tables.append(cpp_table(rows, "kArtOpen32" if label == "open" else "kArtGrab32"))
        print()

    # 并排 12 倍放大，方便对照
    a = Image.open(os.path.join(args.out, "art-open-x12.png"))
    b = Image.open(os.path.join(args.out, "art-grab-x12.png"))
    side = Image.new("RGB", (a.width * 2 + 12, a.height), (128, 128, 128))
    side.paste(a, (0, 0))
    side.paste(b, (a.width + 12, 0))
    side.save(os.path.join(args.out, "art-compare-x12.png"))

    with open(os.path.join(args.out, "art-tables.txt"), "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n\n".join(tables) + "\n")
    print("产物：%s" % ", ".join(["art-open-32.png", "art-grab-32.png", "art-open-x12.png",
                                  "art-grab-x12.png", "art-compare-x12.png", "art-tables.txt"]))
    return 0


if __name__ == "__main__":
    raise SystemExit(main(__import__("sys").argv[1:]))
