# make-gif-fixtures.py —— 生成 GIF 动画的回归素材（纯标准库，结果可复现）
#
# 为什么要自己写 GIF，而不是用 ffmpeg 生成：
#   ffmpeg 出来的 GIF 每帧都是整屏、且不做帧间优化，测不出"只画了一小块"的那类文件。
#   而现实中的 GIF 大量使用「子矩形帧 + disposal method + 透明索引」，
#   天真的逐帧整屏覆盖会把这些图放错。这里的素材就是专门冲着这三点去的。
#
# 跑法（在 photo-lite 目录下）：
#   python tools\make-gif-fixtures.py            # 写进 tests\fixtures
#   python tools\make-gif-fixtures.py <输出目录>
#
# 素材本身已经入库（tests\fixtures 不受 ignore-glob 影响，几 KB 而已），
# 这里主要是留个出处：改了预期就要重跑一次，并且同步改 test-gif.ps1 里的断言。
#
# 生成的素材（全部写死尺寸与配色，方便测试断言具体像素）：
#   anim-full.gif        32x24，4 帧整屏纯色（红/绿/蓝/白），帧延时 25/10/3/0
#                        —— 10/3/0 用来验证"太短的延时按 100ms 处理"
#   anim-partial.gif     32x32，3 帧，后两帧是子矩形，第 2 帧 disposal=2（恢复背景）
#                        —— 验证子矩形落点与"恢复背景"清理
#   anim-transparent.gif 32x32，2 帧，第 2 帧整屏棋盘（蓝 / 透明索引）
#                        —— 验证透明像素不覆盖底下的帧
#   anim-single.gif      32x32，只有 1 帧（应当按静态图处理，不起定时器）
#   anim-slow.gif        32x32，3 帧整屏换色、每帧 300ms（真窗口里测"会不会自己动"）

import struct
import sys
from pathlib import Path


def lzw_indices(indices, min_code_size=2):
    """把一串调色板索引压成 GIF 的 LZW 码流。

    这里用的是最笨但绝对正确的方式：每个像素前面都塞一个 Clear，
    于是解码器的字典永远是空的，码长恒等于 min_code_size + 1。
    素材只有几十个像素，多花几倍比特完全无所谓，换来的是不会写出错码流。
    """
    clear = 1 << min_code_size
    eoi = clear + 1
    code_size = min_code_size + 1

    bits = []

    def emit(code):
        for i in range(code_size):
            bits.append((code >> i) & 1)

    for idx in indices:
        emit(clear)
        emit(idx)
    emit(eoi)

    out = bytearray()
    for i in range(0, len(bits), 8):
        byte = 0
        for j, b in enumerate(bits[i:i + 8]):
            byte |= b << j
        out.append(byte)
    return bytes(out)


def sub_blocks(data):
    out = bytearray()
    for i in range(0, len(data), 255):
        chunk = data[i:i + 255]
        out.append(len(chunk))
        out += chunk
    out.append(0)
    return bytes(out)


class Gif:
    """最小可用的 GIF89a 写入器：全局调色板 + 逐帧 Graphic Control Extension。"""

    def __init__(self, width, height, palette):
        self.width = width
        self.height = height
        self.palette = palette          # [(r, g, b), ...]，最多 4 个
        self.frames = []                # (left, top, w, h, indices, delay_cs, disposal, transparent)

    def add(self, indices, left=0, top=0, w=None, h=None, delay_cs=10, disposal=1,
            transparent=None):
        w = self.width if w is None else w
        h = self.height if h is None else h
        assert len(indices) == w * h, (len(indices), w, h)
        self.frames.append((left, top, w, h, list(indices), delay_cs, disposal, transparent))

    def bytes(self):
        b = bytearray(b"GIF89a")
        # 逻辑屏幕描述符：有全局调色板，颜色分辨率 8 位，GCT 大小 2^(n+1) 项
        n = max(1, (len(self.palette) - 1).bit_length() - 1)   # 0 -> 2 项, 1 -> 4 项
        b += struct.pack("<HHBBB", self.width, self.height, 0x80 | (7 << 4) | n, 0, 0)
        entries = 1 << (n + 1)
        for i in range(entries):
            r, g, bl = self.palette[i] if i < len(self.palette) else (0, 0, 0)
            b += bytes((r, g, bl))

        for left, top, w, h, indices, delay_cs, disposal, transparent in self.frames:
            packed = (disposal & 0x7) << 2
            if transparent is not None:
                packed |= 1
            b += b"\x21\xF9\x04" + bytes((packed,)) + struct.pack("<H", delay_cs) + \
                 bytes(((transparent or 0) & 0xFF,)) + b"\x00"
            b += b"\x2C" + struct.pack("<HHHHB", left, top, w, h, 0)
            b += bytes((2,))
            b += sub_blocks(lzw_indices(indices, 2))
        b += b"\x3B"
        return bytes(b)


RED, GREEN, BLUE, WHITE = (220, 40, 40), (40, 180, 60), (40, 80, 220), (245, 245, 245)
PALETTE = [RED, GREEN, BLUE, WHITE]


def anim_full():
    """整屏换色，帧延时 250/100/(30→100)/(0→100) 毫秒。"""
    g = Gif(32, 24, PALETTE)
    for delay_cs, color in ((25, 0), (10, 1), (3, 2), (0, 3)):
        g.add([color] * (32 * 24), delay_cs=delay_cs, disposal=1)
    return g


def anim_partial():
    """子矩形 + 恢复背景。

    期望合成结果（test-gif.ps1 就照这个断言）：
      帧0  整屏红
      帧1  左上 16x16 绿，其余红
      帧2  左上 16x16 被 disposal=2 清成透明，右下 16x16 蓝，其余红
    """
    g = Gif(32, 32, PALETTE)
    g.add([0] * (32 * 32), delay_cs=10, disposal=1)                     # 整屏红，保留
    g.add([1] * (16 * 16), 0, 0, 16, 16, delay_cs=10, disposal=2)       # 左上绿（索引 1），画完恢复背景
    g.add([2] * (16 * 16), 16, 16, 16, 16, delay_cs=10, disposal=1)     # 右下蓝（索引 2），保留
    return g


def anim_transparent():
    """透明索引：第 2 帧整屏棋盘，蓝格不透明、白格是透明索引 → 白格露出第 1 帧的红。"""
    g = Gif(32, 32, PALETTE)
    g.add([0] * (32 * 32), delay_cs=10, disposal=1)
    px = []
    for y in range(32):
        for x in range(32):
            # 16px 一块的棋盘：偶数块画蓝（索引 2），奇数块用调色板第 3 项当"透明索引"
            px.append(2 if ((x // 16) + (y // 16)) % 2 == 0 else 3)
    g.add(px, delay_cs=10, disposal=1, transparent=3)
    return g


def anim_single():
    g = Gif(32, 32, PALETTE)
    g.add([3] * (32 * 32), delay_cs=10, disposal=1)
    return g


def anim_slow():
    """每帧 300ms、三帧整屏换色 —— 专门给"真窗口会不会自己动"那段测试用。

    延时足够长，70ms 的界面节拍不会把它掩盖掉，测出来的间隔才有意义。
    """
    g = Gif(32, 32, PALETTE)
    for color in (0, 1, 2):
        g.add([color] * (32 * 32), delay_cs=30, disposal=1)
    return g


def main():
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / "tests" / "fixtures"
    out.mkdir(parents=True, exist_ok=True)
    written = []
    for name, gif in (("anim-full.gif", anim_full()), ("anim-partial.gif", anim_partial()),
                      ("anim-transparent.gif", anim_transparent()), ("anim-single.gif", anim_single()),
                      ("anim-slow.gif", anim_slow())):
        p = out / name
        p.write_bytes(gif.bytes())
        written.append(p)
    for p in written:
        print(f"{p.name}  {p.stat().st_size} 字节")


if __name__ == "__main__":
    main()
