# make-webp-fixtures.py —— 生成 WebP 的回归素材（先用标准库写 PNG，再交给 ffmpeg 编码）
#
# 为什么不用 ffmpeg 直接从"滤镜"编出来：
#   颜色要逐像素可控、而且必须精确（断言到具体 RGB），所以先用 zlib 手写一张 8 位 RGBA 的 PNG，
#   再让 ffmpeg 以 -lossless 1 编码 —— 无损 webp 是逐像素精确的，测出来的颜色才有意义。
#   编码器本身（libwebp / libwebp_anim）由 ffmpeg 提供，不自己写 VP8L。
#
# 跑法（在 photo-lite 目录下）：
#   python tools\make-webp-fixtures.py
#   python tools\make-webp-fixtures.py <输出目录> --ffmpeg D:\path\to\ffmpeg.exe
#   （ffmpeg 也可以放在 PATH 里，或用环境变量 FFMPEG 指定）
#
# 素材已入库（tests\fixtures，几 KB），这里留个出处：改了预期就要重跑，并同步改 tools\test-webp.ps1。
#
# 生成的素材：
#   webp-static.webp  64x48，左半不透明红 / 右上全透明 / 右下半透明绿（alpha=128）
#                     —— 验证静态解码 + 预乘：半透明像素的通道值必须是「值 × alpha / 255」，
#                        期望 (40,180,60,128) → 预乘后 (20,90,30,128)
#   webp-anim.webp    32x24，4 帧整屏纯色（红/绿/蓝/白），帧延时 250/100/300/150 毫秒
#                     —— 验证「帧延时从文件里读」而不是写死 100ms，最后一帧也要读到自己的延时。
#                        ffmpeg 的 libwebp_anim 会自己做帧间优化（可能生成子矩形帧），
#                        所以断言要逐帧查四个角 + 中心，合成错了立刻会在角落里露出来。

import struct
import subprocess
import sys
import zlib
from pathlib import Path

RED, GREEN, BLUE, WHITE = (220, 40, 40, 255), (40, 180, 60, 255), (40, 80, 220, 255), (245, 245, 245, 255)


def write_png(path, width, height, rows):
    """写一张 8 位 RGBA 的 PNG（每行 filter=0，不折腾预测器）。rows 是 bytes 的列表。"""
    raw = b"".join(b"\x00" + r for r in rows)
    compressed = zlib.compress(raw, 9)

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data +
                struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) +
                     chunk(b"IDAT", compressed) + chunk(b"IEND", b""))


def solid_rows(width, height, color):
    px = bytes(color)
    return [px * width for _ in range(height)]


def patch_frame_durations(path, durations_ms):
    """把每个 ANMF 块里的帧延时改写成指定值（单位毫秒，24 位小端）。

    为什么要自己下手改：concat 输入按 25fps 量化帧时长，250ms 会被吃成 240ms，
    末帧更是被补帧搅成 350ms —— 这些是 ffmpeg 时间戳量化的副作用，不是我们要测的东西。
    我们要测的是「PhotoLite 会不会逐帧读文件里的延时」，所以直接把标准规定的字段写成确定值。
    ANMF 布局：0..2 x、3..5 y、6..8 w-1、9..11 h-1、12..14 duration、15 flags。
    """
    data = bytearray(path.read_bytes())
    assert data[:4] == b"RIFF" and data[8:12] == b"WEBP", "不是 webp 文件"
    pos = 12
    index = 0
    while pos + 8 <= len(data):
        tag = bytes(data[pos:pos + 4])
        size = struct.unpack("<I", data[pos + 4:pos + 8])[0]
        if tag == b"ANMF":
            body = pos + 8
            if index >= len(durations_ms):
                raise SystemExit("编码器给出的帧数（%d）多于预期" % (index + 1))
            ms = durations_ms[index]
            data[body + 12:body + 15] = bytes((ms & 0xFF, (ms >> 8) & 0xFF, (ms >> 16) & 0xFF))
            index += 1
        pos += 8 + size + (size & 1)
    if index != len(durations_ms):
        raise SystemExit("帧数不符：文件里 %d 帧，脚本期望 %d 帧" % (index, len(durations_ms)))
    path.write_bytes(bytes(data))


def static_rows(width, height):
    """左半不透明红；右上整块透明（alpha=0）；右下半透明绿（alpha=128）。"""
    transparent = (0, 0, 255, 0)
    semi = (40, 180, 60, 128)
    rows = []
    for y in range(height):
        row = bytearray()
        for x in range(width):
            if x < width // 2:
                row += bytes(RED)
            elif y < height // 2:
                row += bytes(transparent)
            else:
                row += bytes(semi)
        rows.append(bytes(row))
    return rows


def run(cmd):
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode != 0:
        raise SystemExit("ffmpeg 失败（%d）：\n%s\n%s" % (
            result.returncode, " ".join(str(c) for c in cmd), result.stderr[-2000:]))


def dump_webp(path):
    """打印一个 webp 里每个 ANMF 帧的矩形与延时（排查"延时/子矩形"问题时用）。
    跑法：python tools\\make-webp-fixtures.py --dump tests\\fixtures\\webp-anim.webp
    """
    data = path.read_bytes()
    assert data[:4] == b"RIFF" and data[8:12] == b"WEBP", "不是 webp 文件"
    pos = 12
    index = 0
    while pos + 8 <= len(data):
        tag = data[pos:pos + 4]
        size = struct.unpack("<I", data[pos + 4:pos + 8])[0]
        body = pos + 8
        if tag == b"ANMF":
            ms = data[body + 12] | (data[body + 13] << 8) | (data[body + 14] << 16)
            x = (data[body] | (data[body + 1] << 8) | (data[body + 2] << 16)) * 2
            y = (data[body + 3] | (data[body + 4] << 8) | (data[body + 5] << 16)) * 2
            w = (data[body + 6] | (data[body + 7] << 8) | (data[body + 8] << 16)) + 1
            h = (data[body + 9] | (data[body + 10] << 8) | (data[body + 11] << 16)) + 1
            flags = data[body + 15]
            print("帧%d  rect=%d,%d,%dx%d  delay=%dms  dispose=%d  blend=%d" % (
                index, x, y, w, h, ms, flags & 1, (flags >> 1) & 1))
            index += 1
        pos += 8 + size + (size & 1)
    print("共 %d 帧，%d 字节" % (index, len(data)))


def main():
    args = [a for a in sys.argv[1:]]
    if "--dump" in args:
        i = args.index("--dump")
        dump_webp(Path(args[i + 1]))
        return
    ffmpeg = "ffmpeg"
    if "--ffmpeg" in args:
        i = args.index("--ffmpeg")
        ffmpeg = args[i + 1]
        del args[i:i + 2]
    root = Path(__file__).resolve().parent.parent
    out = Path(args[0]) if args else root / "tests" / "fixtures"
    out.mkdir(parents=True, exist_ok=True)
    # 中间文件丢进 build\（不入库），别污染 tests\fixtures
    work = root / "build" / "webp-fixtures"
    work.mkdir(parents=True, exist_ok=True)

    written = []

    # ---- 静态图：alpha 三种情况（不透明 / 全透明 / 半透明） ----
    png = work / "static.png"
    write_png(png, 64, 48, static_rows(64, 48))
    target = out / "webp-static.webp"
    run([ffmpeg, "-y", "-loglevel", "error", "-i", str(png), "-c:v", "libwebp",
         "-lossless", "1", "-pix_fmt", "bgra", str(target)])
    written.append(target)

    # ---- 动画：4 帧纯色，延时各不相同（concat 每帧给一个 duration） ----
    frames = [("f0.png", RED), ("f1.png", GREEN), ("f2.png", BLUE), ("f3.png", WHITE)]
    # 期望的帧延时（毫秒），编码完再写进 ANMF：4 个互不相同的值，
    # 既能证明"延时是逐帧从文件读的"，又能证明"末帧用自己的延时、不复用上一帧"。
    durations_ms = [250, 100, 300, 150]
    durations = [d / 1000.0 for d in durations_ms]
    for (name, color), _ in zip(frames, durations):
        write_png(work / name, 32, 24, solid_rows(32, 24, color))
    listing = work / "anim.txt"
    text = "ffconcat version 1.0\n"
    for (name, _), duration in zip(frames, durations):
        text += "file '%s'\nduration %.2f\n" % (name, duration)
    text += "file '%s'\n" % frames[-1][0]     # concat 要求最后再列一次，否则末帧时长会丢
    listing.write_text(text, encoding="utf-8")

    target = out / "webp-anim.webp"
    run([ffmpeg, "-y", "-loglevel", "error", "-f", "concat", "-safe", "0", "-i", str(listing),
         "-c:v", "libwebp_anim", "-lossless", "1", "-loop", "0", "-pix_fmt", "bgra", str(target)])
    patch_frame_durations(target, durations_ms)
    written.append(target)

    for p in written:
        print("%s  %d 字节" % (p.name, p.stat().st_size))


if __name__ == "__main__":
    main()
