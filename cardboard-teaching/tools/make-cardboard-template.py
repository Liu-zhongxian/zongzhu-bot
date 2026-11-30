"""小纸壳机器人纸板裁切模板（A4，1:1）—— ESP32-S3 版。

在原模板（@Made by Z，IMG_5840.jpeg，300dpi 实测）基础上：
  · 正脸挖孔 25x17（0.96 寸屏）→ 32x18（1.3 寸 SH1106，显示区约 29.4x14.7）
  · 底座前挡板定为 宽70x高40，开 Φ22 喇叭出声孔（8Ω 腔体喇叭 31x28x15）和 Φ4 麦克风孔（ZTS6672）
其余零件尺寸、位置与原模板一致。坐标单位 mm，原点为纸张左上角。
用法：python3 -I cardboard-teaching/tools/make-cardboard-template.py
输出：web/assets/cardboard/template-s3.pdf / .png
"""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

OUT = Path(__file__).resolve().parents[2] / "web/assets/cardboard"
DPI = 300
MM = DPI / 25.4
W, H = round(210 * MM), round(297 * MM)
FONT = "/System/Library/Fonts/Supplemental/Songti.ttc"
LINE = 3          # 实线粗细（像素，约 0.25 mm）
RED = (210, 30, 30)

im = Image.new("RGB", (W, H), "white")
d = ImageDraw.Draw(im)


def p(x, y):
    return (round(x * MM), round(y * MM))


def font(size_mm):
    return ImageFont.truetype(FONT, round(size_mm * MM), index=0)


def rect(x0, y0, x1, y1, color="black", width=LINE):
    d.rectangle([p(x0, y0), p(x1, y1)], outline=color, width=width)


def dashed(x0, y0, x1, y1, dash=1.6, gap=1.2, color=(60, 60, 60)):
    import math
    length = math.hypot(x1 - x0, y1 - y0)
    n = int(length / (dash + gap)) + 1
    for i in range(n):
        a = i * (dash + gap) / length
        b = min(1, (i * (dash + gap) + dash) / length)
        d.line([p(x0 + (x1 - x0) * a, y0 + (y1 - y0) * a), p(x0 + (x1 - x0) * b, y0 + (y1 - y0) * b)], fill=color, width=2)


def text(x, y, s, size=4.0, color="black", anchor="mm"):
    for i, line in enumerate(s.split("\n")):
        d.text(p(x, y + i * size * 1.3), line, font=font(size), fill=color, anchor=anchor)


def vtext(x, y, s, size=4.0):
    """竖排（逆时针旋转 90°），用于窄长零件"""
    f = font(size)
    tw = round(d.textlength(s, font=f)) + 20
    th = round(size * MM * 1.4)
    tmp = Image.new("RGBA", (tw, th), (255, 255, 255, 0))
    ImageDraw.Draw(tmp).text((tw / 2, th / 2), s, font=f, fill="black", anchor="mm")
    tmp = tmp.rotate(90, expand=True)
    cx, cy = p(x, y)
    im.paste(tmp, (cx - tmp.width // 2, cy - tmp.height // 2), tmp)


def cross(x0, y0, x1, y1):
    """挖孔：方框 + 对角叉"""
    rect(x0, y0, x1, y1)
    d.line([p(x0, y0), p(x1, y1)], fill="black", width=2)
    d.line([p(x0, y1), p(x1, y0)], fill="black", width=2)


def hole(cx, cy, dia):
    r = dia / 2
    d.ellipse([p(cx - r, cy - r), p(cx + r, cy + r)], outline="black", width=LINE)
    d.line([p(cx - r * 0.7, cy - r * 0.7), p(cx + r * 0.7, cy + r * 0.7)], fill="black", width=2)
    d.line([p(cx - r * 0.7, cy + r * 0.7), p(cx + r * 0.7, cy - r * 0.7)], fill="black", width=2)


X0, Y0 = 9.3, 8.3

# ── 第一排：头部右侧 / 正脸 / 头部左侧（各高 45）──
rect(X0, Y0, X0 + 145, Y0 + 45)
dashed(X0 + 45, Y0, X0 + 45, Y0 + 45)
dashed(X0 + 100, Y0, X0 + 100, Y0 + 45)
text(X0 + 22.5, Y0 + 19, "头部右侧\n(宽45x高45)", 3.6)
text(X0 + 122.5, Y0 + 19, "头部左侧\n(宽45x高45)", 3.6)
fx = X0 + 45
text(fx + 27.5, Y0 + 5.5, "正脸\n(宽55x高45)", 3.6)
# 1.3 寸屏挖孔 32x18：水平居中，底边留 10（与原模板相同）
cross(fx + 11.5, Y0 + 17, fx + 43.5, Y0 + 35)
d.rectangle([p(fx + 17.5, Y0 + 23.6), p(fx + 37.5, Y0 + 28.4)], fill="white")
text(fx + 27.5, Y0 + 26, "挖孔32x18", 3.4, RED)
text(fx + 27.5, Y0 + 39.5, "1.3寸屏，按实物显示区对准", 2.4, RED)

# ── 第二排：底座上盖（侧边40 + 73 + 侧边40，长90）──
y2 = Y0 + 45
rect(X0, y2, X0 + 153, y2 + 90)
dashed(X0 + 40, y2, X0 + 40, y2 + 90)
dashed(X0 + 113, y2, X0 + 113, y2 + 90)
text(X0 + 20, y2 + 43, "侧边\n(宽40)", 3.6)
text(X0 + 133, y2 + 43, "侧边\n(宽40)", 3.6)
cx = X0 + 40
text(cx + 36.5, y2 + 18, "挖孔18x5", 3.4)
cross(cx + 25, y2 + 24.3, cx + 30, y2 + 42.3)
cross(cx + 43.5, y2 + 24.3, cx + 48.5, y2 + 42.3)
text(cx + 36.5, y2 + 61, "底座上盖\n(长90x宽73)", 3.6)

# 身体条（宽20 x 长110）
rect(162.2, 33.2, 182.2, 143.2)
vtext(172.2, 88.2, "身体(长110x高20)", 3.6)

# ── 第三排 ──
y3 = y2 + 90
# 底座底部：15 + 70 + 15，长90
rect(X0, y3, X0 + 100, y3 + 90)
dashed(X0 + 15, y3, X0 + 15, y3 + 90)
dashed(X0 + 85, y3, X0 + 85, y3 + 90)
text(X0 + 50, y3 + 38, "底座底部\n(长90x宽70)\n两侧边各宽15粘接用", 3.6)
# 中间隔板 80x25 + 10
rect(109.3, y3, 144.3, y3 + 80)
dashed(134.3, y3, 134.3, y3 + 80)
text(122, y3 + 33, "中间隔板\n(长80x宽25)\n侧边10粘接用", 2.6)
# 底座前挡板：宽70 x 高40（图中竖放），喇叭孔 Φ22 + 麦克风孔 Φ4
rect(144.3, y3, 184.3, y3 + 70)
text(164.3, y3 + 4.5, "底座前挡板\n(宽70x高40)", 2.6)
hole(164.3, y3 + 28, 22)
d.rectangle([p(156.3, y3 + 26.3), p(172.3, y3 + 29.7)], fill="white")
text(164.3, y3 + 28, "喇叭孔Φ22", 2.6, RED)
hole(164.3, y3 + 55, 4)
text(164.3, y3 + 61, "麦克风孔Φ4", 2.6, RED)
text(164.3, y3 + 65.5, "(喇叭孔居中对准喇叭)", 2.0, RED)

# 手臂 25x14 ×2，腿 37x18 ×2
for x in (148.3, 162.3):
    rect(x, 219.2, x + 14, 244.2)
    vtext(x + 7, 231.7, "手臂(长25x高14)", 2.6)
for x in (148.3, 166.3):
    rect(x, 244.2, x + 18, 281.2)
    vtext(x + 9, 262.7, "腿(长37x高18)", 3.2)

# ── 第四排 ──
y4 = y3 + 90
# 头部上盖：10 + 54 + 10，高45
rect(X0, y4, X0 + 74, y4 + 45)
dashed(X0 + 10, y4, X0 + 10, y4 + 45)
dashed(X0 + 64, y4, X0 + 64, y4 + 45)
text(X0 + 37, y4 + 17, "头部上盖\n(宽54x高45)\n两侧边各宽10粘接用", 3.6)
# 垫层 35x20（10 + 4 + 20 + 4 + 10）
rect(83.3, y4, 118.3, y4 + 48)
for dy in (10, 14, 34, 38):
    dashed(83.3, y4 + dy, 118.3, y4 + dy)
text(100.8, y4 + 22, "垫层长35x宽20\n(根据实际调整厚度)", 2.6)
# 中间隔板 40x20 + 10
rect(118.3, y4, 148.3, y4 + 40)
dashed(138.3, y4, 138.3, y4 + 40)
text(129, y4 + 15, "中间隔板\n(长40x宽20)\n侧边10粘接用", 2.6)

# ── 页脚 ──
text(10, 286.5, "小纸壳机器人纸板裁切模板 A4（ESP32-S3 版）", 3.8, anchor="lm")
text(103, 286.8, "虚线不要裁断", 2.8, anchor="lm")
text(200, 286.5, "@Drunk", 4.2, anchor="rm")
# 打印比例校验：50 mm 标尺
d.line([p(10, 291), p(60, 291)], fill="black", width=LINE)
for x in (10, 60):
    d.line([p(x, 289.8), p(x, 292.2)], fill="black", width=LINE)
text(62, 291, "打印选「实际大小 / 100%」，这条线量出来应为 50mm", 2.4, anchor="lm")

OUT.mkdir(exist_ok=True)
im.save(OUT / "template-s3.png", dpi=(DPI, DPI))
im.save(OUT / "template-s3.pdf", resolution=DPI)
print(OUT)
