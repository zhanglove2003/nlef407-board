# -*- coding: utf-8 -*-
"""生成 firmware/font_cn12.h：12 px 高的中文读数界面字模（只有 温度/湿度 用到的字）。

用法：
    python tools/gen_font_cn12.py

规则：
  * 字格 12 行；汉字取 SimSun 12 px，数字和符号取 DengXian 12 px（无衬线、1 px 笔画）；
  * 汉字与数字同为 12 px 字号，数字按基线贴齐字格底部，不拉伸、不加粗；
  * 汉字步进 12，数字 6，句点 2，减号 5，百分号 7；64 px 宽的读数列可放下 `-18.5`。
"""
import os
import sys

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "firmware", "font_cn12.h")
CJK_FONT = r"C:\Windows\Fonts\simsun.ttc"
NUM_FONT = r"C:\Windows\Fonts\deng.ttf"

CJK = "温度湿"
DIGITS = "0123456789"
THRESHOLD = 80
CELL_H = 12


def ink_of(ch, path, size=12):
    font = ImageFont.truetype(path, size)
    img = Image.new("L", (size + 10, size + 10), 0)
    ImageDraw.Draw(img).text((3, 3), ch, font=font, fill=255)
    bbox = img.getbbox()
    return img.crop(bbox) if bbox else None


def to_rows(img, adv):
    rows = []
    px = img.load()
    for y in range(CELL_H):
        bits = 0
        for x in range(adv):
            if px[x, y] > THRESHOLD:
                bits |= 1 << (15 - x)
        rows.append(bits)
    return rows


def place(ink, adv, y_top):
    cell = Image.new("L", (adv, CELL_H), 0)
    cell.paste(ink, ((adv - ink.size[0]) // 2, y_top))
    return to_rows(cell, adv)


def render_cjk(ch):
    return place(ink_of(ch, CJK_FONT), 12, 0)


def render_baseline(ch, adv):
    ink = ink_of(ch, NUM_FONT)
    return place(ink, adv, CELL_H - ink.size[1])


def render_mid(ch, adv):
    ink = ink_of(ch, NUM_FONT)
    return place(ink, adv, (CELL_H - ink.size[1]) // 2)


def main():
    glyphs = []
    for ch in CJK:
        glyphs.append((ord(ch), 12, render_cjk(ch)))
    for ch in DIGITS:
        glyphs.append((ord(ch), 6, render_baseline(ch, 6)))
    glyphs.append((ord("%"), 7, render_baseline("%", 7)))
    glyphs.append((ord("."), 2, render_baseline(".", 2)))
    glyphs.append((ord("-"), 5, render_mid("-", 5)))
    glyphs.append((ord("!"), 3, render_baseline("!", 3)))
    glyphs.append((ord(" "), 5, [0] * CELL_H))

    head = [
        "/* font_cn12.h - 12 px 字高的读数界面字模：温/度/湿 + 数字和符号。",
        " * 由 tools/gen_font_cn12.py 生成（汉字 SimSun 12 px，数字 DengXian 12 px），勿手改。",
        " * bit15 为每行最左一列；adv 是步进像素，字宽小于 adv 时两侧留白。 */",
        "#ifndef COLDCHAIN_FONT_CN12_H",
        "#define COLDCHAIN_FONT_CN12_H",
        "",
        "#include <stdint.h>",
        "",
        "typedef struct {",
        "    uint32_t cp;      /* Unicode 码点 */",
        "    uint8_t adv;      /* 步进像素：汉字 12，数字 6，句点 2，百分号 7 */",
        "    uint16_t row[12]; /* 每行 16 位，bit15 为最左 */",
        "} g12_glyph_t;",
        "",
        "static const g12_glyph_t k_g12_glyphs[] = {",
    ]
    body = []
    for cp, adv, rows in glyphs:
        cells = ", ".join("0x%04X" % r for r in rows)
        name = chr(cp) if 32 < cp < 127 else "U+%04X" % cp
        body.append("    {0x%04Xu, %2du, {%s}}, /* %s */" % (cp, adv, cells, name))
    tail = [
        "};",
        "",
        "#define G12_GLYPH_COUNT (sizeof(k_g12_glyphs) / sizeof(k_g12_glyphs[0]))",
        "",
        "#endif",
        "",
    ]

    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(head + body + tail))
    print("wrote %s (%d glyphs)" % (OUT, len(glyphs)))
    for ch in "温度湿2%":
        ink = ink_of(ch, CJK_FONT if ch in CJK else NUM_FONT)
        print(ch, ink.size)


if __name__ == "__main__":
    sys.exit(main())
