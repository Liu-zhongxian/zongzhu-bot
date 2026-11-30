"""生成 ESP32-S3 版实物接线图（替换 V0.3 的 ESP32-C3 接线照片）。

素材（tools/source-images/）：
  display.jpg / infrared.jpg / servos.jpg / touch.jpg   V0.3 原接线图，只裁取其中的模块、电源模块和适配器照片
  esp32-s3-devkitc-1-n16r8.jpg                         用户提供的 ESP32-S3-DevKitC-1 N16R8 实物照片（USB 口朝上）
  ht517.png / zts6672.png / speaker-8ohm.png           用户提供的 HT517 功放、ZTS6672 麦克风、8Ω 腔体喇叭商品照片
输出（仓库 web/assets/cardboard/）：
  wiring/display.jpg infrared.jpg servos.jpg touch.jpg audio.jpg audio-zts6672-ht517.jpg

引脚与固件 pins.h 一致。用法：python3 -I cardboard-teaching/tools/make-wiring-images.py
素材不进仓库（有商品照片）：从原工具 S3源码/tools/source-images 复制到本目录的 source-images/（已在 .gitignore）。
"""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont, ImageFilter

HERE = Path(__file__).resolve().parent
SRC = HERE / "source-images"
OUT = HERE.parents[1] / "web/assets/cardboard"
FONT = "/System/Library/Fonts/Hiragino Sans GB.ttc"
FONT_BOLD = "/System/Library/Fonts/STHeiti Medium.ttc"
K = 2  # 超采样倍数，最后缩回 1×，线条更平滑

W, H = 1087, 1660
BLUE_TITLE = (20, 120, 230)
RED_NOTE = (226, 20, 20)
WIRE = {"red": (230, 0, 0), "black": (0, 0, 0), "blue": (0, 40, 230), "green": (0, 200, 40),
        "orange": (255, 140, 0), "white": (190, 190, 190), "purple": (140, 40, 220), "yellow": (240, 190, 0),
        "cyan": (0, 170, 190), "pink": (230, 60, 150), "brown": (150, 85, 30)}
COLOR_NAME = {"red": "红色", "black": "黑色", "blue": "蓝色", "green": "绿色", "orange": "橙色", "white": "白色",
              "purple": "紫色", "yellow": "黄色", "cyan": "青色", "pink": "粉色", "brown": "棕色"}


def font(size, bold=True):
    return ImageFont.truetype(FONT_BOLD if bold else FONT, size * K, index=0)


# ───────────── 开发板照片与引脚坐标 ─────────────
BOARD = Image.open(SRC / "esp32-s3-devkitc-1-n16r8.jpg").convert("RGB")
BS = 0.30                 # 照片缩放
BX0, BY0 = 300, 540       # 照片左上角在画布上的位置
ROW0, PITCH = 103, 97.4   # 照片中第一排针的 y 与针距（像素）
# 照片 USB 口朝上：左列是 J3（倒序），右列是 J1（倒序）
LEFT = ['GND', 'GND', '19', '20', '21', '47', '48', '45', '0', '35', '36', '37', '38', '39', '40', '41', '42', '2', '1', 'RX', 'TX', 'GND']
RIGHT = ['GND', '5V', '14', '13', '12', '11', '10', '9', '46', '3', '8', '18', '17', '16', '15', '7', '6', '5', '4', 'RST', '3V3', '3V3']
PILL_W, PILL_H = 74, 22
R_PILL_X = BX0 + 1197 * BS + 4          # 右列标签左边
L_PILL_X = BX0 + 104 * BS - 4 - PILL_W  # 左列标签左边


def row_y(r):
    return BY0 + (ROW0 + r * PITCH) * BS


def right_pin(label):
    """J1 引脚：返回导线接入点（标签右侧）"""
    r = RIGHT.index(label)
    return (R_PILL_X + PILL_W + 8, row_y(r))


def board_mask():
    m = Image.new("L", BOARD.size, 0)
    d = ImageDraw.Draw(m)
    d.polygon([(140, 0), (1197, 0), (1197, 2192), (968, 2192), (968, 2440), (298, 2440), (298, 2188),
               (100, 2188), (112, 1200), (124, 300), (138, 40)], fill=255)
    return m.filter(ImageFilter.GaussianBlur(2))


# ───────────── 原图素材 ─────────────
ORIG = {name: Image.open(SRC / f"{name}.jpg").convert("RGB") for name in ["display", "infrared", "servos", "touch"]}


def clean_power_module():
    """display.jpg 的电源模块：用空闲排针覆盖被导线端点盖住的 GND1、GND2、3.3V1，并抹掉上方导线。"""
    im = ORIG["display"].copy()
    pitch = 15.4
    def copy_col(src_x, dst_x):
        tile = im.crop((round(src_x - 8), 1136, round(src_x + 8), 1186))
        im.paste(tile, (round(dst_x - 8), 1136))
    copy_col(242 + 3 * pitch, 242)
    copy_col(242 + 3 * pitch, 242 + pitch)
    copy_col(326 + 2 * 16.3, 326)
    crop = im.crop((180, 1132, 632, 1372))
    # 抹掉排针框上方残留的导线（用同列更上方的背景覆盖）
    paper = ORIG["display"].getpixel((200, 1100))
    ImageDraw.Draw(crop).rectangle([0, 0, crop.width, 8], fill=paper)
    return crop


POWER = clean_power_module()
POWER_POS = (160, 1350)  # 电源模块裁图左上角
# 排针中心（原图坐标 → 裁图坐标偏移 180,1132）
_PIN_X = {"GND": [242 + i * 15.4 for i in range(5)], "3V3": [326 + i * 16.3 for i in range(4)], "5V": [398.75 + i * 15.8 for i in range(4)]}
POWER_PIN_Y = POWER_POS[1] + (1153 - 1132)


def power_pins(rail):
    return [POWER_POS[0] + x - 180 for x in _PIN_X[rail]]


ADAPTER = ORIG["display"].crop((634, 1096, 1045, 1372))
ADAPTER_POS = (636, 1314)


# ───────────── 画布 ─────────────
class Canvas:
    def __init__(self, height=H):
        self.h = height
        self.im = Image.new("RGB", (W * K, height * K), "white")
        self.d = ImageDraw.Draw(self.im)
        self.counts = {}

    def paste(self, img, pos, mask=None, scale=1.0):
        w, h = img.size
        img = img.resize((round(w * scale * K), round(h * scale * K)), Image.LANCZOS)
        if mask is not None:
            mask = mask.resize(img.size, Image.LANCZOS)
        self.im.paste(img, (round(pos[0] * K), round(pos[1] * K)), mask)

    def text(self, xy, s, size=20, fill=(30, 40, 90), bold=True, anchor="la"):
        self.d.text((xy[0] * K, xy[1] * K), s, font=font(size, bold), fill=fill, anchor=anchor)

    def label_box(self, x, y, s, size=22):
        f = font(size)
        tw = self.d.textlength(s, font=f) / K
        self.d.rounded_rectangle([x * K, y * K, (x + tw + 36) * K, (y + size + 18) * K], radius=10 * K,
                                 fill=(250, 252, 255), outline=(60, 110, 230), width=2 * K)
        self.text((x + 18, y + 9 + size / 2), s, size, fill=(20, 30, 80), anchor="lm")

    def wire(self, pts, color, count=True):
        c = WIRE[color]
        self.d.line([(x * K, y * K) for x, y in pts], fill=c, width=4 * K, joint="curve")
        for x, y in (pts[0], pts[-1]):
            r = 6 * K
            self.d.ellipse([x * K - r, y * K - r, x * K + r, y * K + r], fill=c)
        if count:
            self.counts[color] = self.counts.get(color, 0) + 1

    def save(self, path):
        self.im.resize((W, self.h), Image.LANCZOS).save(path, quality=90, optimize=True)


def draw_board(cv, used, label_x=770):
    cv.paste(BOARD, (BX0, BY0), board_mask(), BS)
    for side, labels in (("L", LEFT), ("R", RIGHT)):
        x = L_PILL_X if side == "L" else R_PILL_X
        for r, label in enumerate(labels):
            y = row_y(r)
            name = label if not label.isdigit() else "GPIO" + label
            key = (side, label, r)
            if label in ("5V", "3V3"):
                bg, fg = (230, 30, 30), (255, 255, 255)
            elif label == "GND":
                bg, fg = ((0, 0, 0), (255, 255, 255)) if key in used else ((90, 90, 90), (235, 235, 235))
            elif key in used:
                bg, fg = (20, 175, 60), (255, 255, 255)
            else:
                bg, fg = (236, 238, 236), (130, 136, 132)
            cv.d.rounded_rectangle([x * K, (y - PILL_H / 2) * K, (x + PILL_W) * K, (y + PILL_H / 2) * K], radius=4 * K, fill=bg)
            cv.text((x + PILL_W / 2, y + 1), name, 14, fill=fg, anchor="mm")
    # 板子名称
    cv.label_box(label_x, 1150, "ESP32-S3-DevKitC-1 N16R8", 20)
    cv.text((label_x + 6, 1210), "电脑数据线插标有「USB」的 Type-C 口", 16, fill=(40, 120, 60))
    cv.text((label_x + 6, 1234), "（不是 UART / COM 口）", 16, fill=(40, 120, 60))


def board_gnd():
    """开发板 GND：照片左列最下方（J3-1）"""
    return (L_PILL_X - 8, row_y(21))


def draw_power(cv):
    cv.paste(POWER, POWER_POS)
    cv.paste(ADAPTER, ADAPTER_POS)


def power_route(cv, starts, gnd_pin_index_start=0):
    """starts: [(dot, rail, color, turn_y)]，按从外到内排好。左侧竖向走线到电源模块排针。"""
    used_idx = {"GND": 0, "3V3": 0, "5V": 0}
    order = {"GND": 0, "3V3": 1, "5V": 2}
    items = sorted(starts, key=lambda s: (order[s[1]],))
    n = len(items)
    for i, (dot, rail, color, turn_y) in enumerate(items):
        lane = 36 + i * 17
        level = POWER_POS[1] - 12 - i * 9
        px = power_pins(rail)[used_idx[rail]]
        used_idx[rail] += 1
        pts = [dot]
        if turn_y is not None:
            pts += [(dot[0], turn_y), (lane, turn_y)]
        else:
            pts += [(lane, dot[1])]
        pts += [(lane, level), (px, level), (px, POWER_PIN_Y)]
        cv.wire(pts, color)


def signal_route(cv, dot, pin, color, lane, turn_y):
    end = right_pin(pin)
    cv.wire([dot, (dot[0], turn_y), (lane, turn_y), (lane, end[1]), end], color)


def module(cv, src, box, pos, dots, scale=1.0, erase=None):
    """裁取原图模块，返回各引脚点在画布上的坐标。erase: [(x0,y0,x1,y1, src_dx)] 用同排背景覆盖残留导线"""
    im = ORIG[src].copy()
    for x0, y0, x1, y1, dx in erase or []:
        im.paste(im.crop((x0 + dx, y0, x1 + dx, y1)), (x0, y0))
    crop = im.crop(box)
    cv.paste(crop, pos, scale=scale)
    return {name: (pos[0] + (x - box[0]) * scale, pos[1] + (y - box[1]) * scale) for name, (x, y) in dots.items()}


def title(cv, main, notes=()):
    cv.text((48, 30), main, 58, fill=BLUE_TITLE)
    x = max(470, 48 + round(cv.d.textlength(main, font=font(58)) / K) + 30)
    for i, line in enumerate(notes):
        cv.text((x, 42 + i * 32), line, 24, fill=RED_NOTE)


def legend(cv, kind="母对母", length="15cm"):
    parts = [f"{COLOR_NAME[c]}×{n}" for c, n in cv.counts.items()]
    cv.text((40, 1606), f"杜邦线（{kind}，约 {length}）：" + "，".join(parts), 17, fill=(30, 40, 90))


NOTE_OLED = ("图上为了清晰，没有画屏幕连线", "请保持屏幕的连接不变")


# ───────────── 各步骤 ─────────────
def make_display():
    cv = Canvas()
    title(cv, "屏幕模块连接")
    d = module(cv, "display", (372, 140, 662, 438), (390, 130),
               {"GND": (452, 432), "VCC": (502, 432), "SCL": (536, 432), "SDA": (576, 432)})
    used = {("R", "8", RIGHT.index("8")), ("R", "9", RIGHT.index("9")), ("L", "GND", 21)}
    draw_board(cv, used)
    draw_power(cv)
    signal_route(cv, d["SCL"], "9", "blue", 800, 470)
    signal_route(cv, d["SDA"], "8", "green", 830, 455)
    power_route(cv, [(board_gnd(), "GND", "black", None), (d["GND"], "GND", "black", 500), (d["VCC"], "3V3", "red", 485)])
    legend(cv)
    cv.save(OUT / "wiring/display.jpg")


def make_infrared():
    cv = Canvas()
    title(cv, "红外模块连接", NOTE_OLED)
    left = module(cv, "infrared", (182, 160, 386, 432), (110, 140),
                  {"OUT": (248, 425), "GND": (280, 425), "VCC": (313, 425)})
    right = module(cv, "infrared", (740, 158, 962, 430), (520, 142),
                   {"OUT": (818, 423), "GND": (849, 423), "VCC": (882, 423)})
    used = {("R", "4", RIGHT.index("4")), ("R", "5", RIGHT.index("5")), ("L", "GND", 21)}
    draw_board(cv, used)
    draw_power(cv)
    signal_route(cv, right["OUT"], "5", "green", 800, 470)
    signal_route(cv, left["OUT"], "4", "blue", 830, 520)
    power_route(cv, [(board_gnd(), "GND", "black", None), (left["GND"], "GND", "black", 498), (right["GND"], "GND", "black", 486),
                     (left["VCC"], "3V3", "red", 476), (right["VCC"], "3V3", "red", 462)])
    legend(cv)
    cv.save(OUT / "wiring/infrared.jpg")


def make_servos():
    cv = Canvas()
    title(cv, "舵机连接", ("图上为了清晰，没有画屏幕连线", "请保持屏幕的连接不变，屏幕有舵机状态显示"))
    pan = module(cv, "servos", (192, 112, 442, 482), (90, 118),
                 {"SIG": (406, 428), "5V": (420, 428), "GND": (432, 428)}, scale=0.92,
                 erase=[(398, 436, 442, 500, -48)])
    tilt = module(cv, "servos", (700, 122, 966, 492), (500, 118),
                  {"SIG": (932, 428), "5V": (945, 428), "GND": (958, 428)}, scale=0.92,
                  erase=[(924, 436, 966, 500, -150)])
    used = {("R", "6", RIGHT.index("6")), ("R", "7", RIGHT.index("7")), ("L", "GND", 21)}
    draw_board(cv, used)
    draw_power(cv)
    signal_route(cv, tilt["SIG"], "7", "yellow", 800, 500)
    signal_route(cv, pan["SIG"], "6", "orange", 830, 515)
    power_route(cv, [(board_gnd(), "GND", "black", None), (pan["GND"], "GND", "black", 486), (tilt["GND"], "GND", "black", 470),
                     (pan["5V"], "5V", "red", 476), (tilt["5V"], "5V", "red", 460)])
    legend(cv, length="10cm")
    cv.text((40, 1632), "舵机线：棕色 = GND，红色 = 5V，橙色 = 信号", 17, fill=(30, 40, 90))
    cv.save(OUT / "wiring/servos.jpg")


def make_touch():
    cv = Canvas()
    title(cv, "触摸模块连接", ("图上为了清晰，没有画屏幕连线", "请保持屏幕的连接不变，屏幕有触摸状态显示"))
    t = module(cv, "touch", (215, 145, 818, 418), (110, 130),
               {"OUT": (284, 413), "GND": (316, 413), "VCC": (356, 413)})
    used = {("R", "15", RIGHT.index("15")), ("L", "GND", 21)}
    draw_board(cv, used)
    draw_power(cv)
    signal_route(cv, t["OUT"], "15", "white", 830, 470)
    power_route(cv, [(board_gnd(), "GND", "black", None), (t["GND"], "GND", "black", 490), (t["VCC"], "3V3", "red", 480)])
    legend(cv, length="10cm")
    cv.save(OUT / "wiring/touch.jpg")


def draw_card(cv, x, y, w, h, name, pcb, pins, chip=None, nc=()):
    """没有实物照片的模块：画简化的模块板，引脚在下边，返回引脚坐标"""
    cv.label_box(x + 10, y, name, 20)
    top = y + 52
    cv.d.rounded_rectangle([x * K, top * K, (x + w) * K, (top + h) * K], radius=10 * K, fill=pcb)
    for cx in (x + 14, x + w - 14):
        r = 7 * K
        cv.d.ellipse([cx * K - r, (top + 14) * K - r, cx * K + r, (top + 14) * K + r], fill=(235, 235, 235))
    if chip:
        chip(top)
    gap = w / (len(pins) + 1)
    out = {}
    for i, p in enumerate(pins):
        px = x + gap * (i + 1)
        cv.d.rectangle([(px - 7) * K, (top + h - 26) * K, (px + 7) * K, (top + h - 8) * K], fill=(212, 175, 55))
        cv.text((px, top + h + 14), p, 15, fill=(20, 30, 60), anchor="mm")
        out[p] = (px, top + h + 32)
        if p in nc:
            cv.text((px, top + h + 36), "不接", 14, fill=(150, 150, 150), anchor="mm")
    return out


def left_pin(label):
    """J3 引脚（照片左列）：返回导线接入点（标签左侧）"""
    r = LEFT.index(label)
    return (L_PILL_X - 8, row_y(r))


def jumper(cv, p, q, label="短接"):
    """模块上两个相邻引脚用短线连起来（画在排针焊盘之间）"""
    y = p[1] - 50
    cv.wire([(p[0], p[1] - 40), (p[0], y), (q[0], y), (q[0], q[1] - 40)], "black", count=False)
    cv.text(((p[0] + q[0]) / 2, y - 14), label, 16, fill=(255, 255, 255), anchor="mm")


# 音频引脚（与 pins.h 一致）：全部在开发板左列 J3
AUDIO_PINS = {"WS": "1", "SCK": "2", "SD": "42", "LRC": "41", "BCLK": "40", "DIN": "39"}


def make_audio(mic_name, mic_chip_name, amp_name, amp_chip_name, en_label, out):
    cv = Canvas()
    title(cv, "麦克风与功放连接", ("第 06 步音频测试固件会驱动这些模块", "宗主 AI 固件用同一套引脚"))
    mic_x, card_y = 50, 140

    def mic_chip(top):
        cv.d.ellipse([(mic_x + 130) * K, (top + 22) * K, (mic_x + 190) * K, (top + 82) * K], fill=(205, 205, 205), outline=(90, 90, 90), width=3 * K)
        cv.d.ellipse([(mic_x + 152) * K, (top + 44) * K, (mic_x + 168) * K, (top + 60) * K], fill=(60, 60, 60))
        cv.text((mic_x + 200, top + 52), mic_chip_name, 14, fill=(240, 240, 240), anchor="lm")
    mic = draw_card(cv, mic_x, card_y, 320, 120, mic_name, (30, 120, 60),
                    ["L/R", "GND", "VDD", "WS", "SCK", "SD"], mic_chip)

    amp_x = 450

    def amp_chip(top):
        cv.d.rectangle([(amp_x + 40) * K, (top + 26) * K, (amp_x + 80) * K, (top + 66) * K], fill=(25, 25, 25))
        cv.text((amp_x + 92, top + 46), amp_chip_name, 15, fill=(240, 240, 240), anchor="lm")
        cv.d.rectangle([(amp_x + 300) * K, (top + 22) * K, (amp_x + 360) * K, (top + 62) * K], fill=(30, 140, 70))
        cv.text((amp_x + 315, top + 80), "+", 20, fill=(255, 255, 255), anchor="mm")
        cv.text((amp_x + 345, top + 80), "−", 20, fill=(255, 255, 255), anchor="mm")
    amp = draw_card(cv, amp_x, card_y, 390, 120, amp_name, (90, 50, 170),
                    ["GAIN", "GND", "VIN", en_label, "LRC", "BCLK", "DIN"], amp_chip)

    # 模块上的短接：L/R–GND（左声道），GAIN–GND（增益 12dB），VIN–SD/EN（常开）
    jumper(cv, mic["L/R"], mic["GND"])
    jumper(cv, amp["GAIN"], amp["GND"])
    jumper(cv, amp["VIN"], amp[en_label])

    # 喇叭（右上）
    sx, sy = 885, 190
    cv.label_box(sx - 30, card_y - 2, "8Ω 2~3W 喇叭", 17)
    cv.d.rounded_rectangle([sx * K, sy * K, (sx + 150) * K, (sy + 110) * K], radius=12 * K, fill=(40, 40, 40))
    cv.d.ellipse([(sx + 30) * K, (sy + 10) * K, (sx + 120) * K, (sy + 100) * K], fill=(95, 95, 95), outline=(20, 20, 20), width=3 * K)
    cv.d.ellipse([(sx + 60) * K, (sy + 40) * K, (sx + 90) * K, (sy + 70) * K], fill=(30, 30, 30))
    top = card_y + 52
    cv.wire([(amp_x + 315, top + 42), (amp_x + 315, top - 8), (sx + 20, top - 8), (sx + 20, sy + 30), (sx + 30, sy + 30)], "red", count=False)
    cv.wire([(amp_x + 345, top + 42), (amp_x + 345, top - 18 + 0), (sx + 8, top - 18), (sx + 8, sy + 70), (sx + 30, sy + 70)], "black", count=False)
    cv.text((sx + 75, sy + 128), "喇叭只接功放 + / −", 15, fill=RED_NOTE, anchor="mm")
    cv.text((sx + 75, sy + 150), "不要接 GND", 15, fill=RED_NOTE, anchor="mm")

    used = {("L", p, LEFT.index(p)) for p in AUDIO_PINS.values()} | {("L", "GND", 21)}
    draw_board(cv, used)
    draw_power(cv)
    # 信号线：从左侧绕到开发板左列；越靠左的模块引脚走越外侧的线道、接越靠下的排针，互不交叉
    sig = [(mic["WS"], "cyan"), (mic["SCK"], "pink"), (mic["SD"], "purple"),
           (amp["LRC"], "yellow"), (amp["BCLK"], "blue"), (amp["DIN"], "green")]
    names = ["WS", "SCK", "SD", "LRC", "BCLK", "DIN"]
    for i, ((dot, color), name) in enumerate(zip(sig, names)):
        lane, turn = 135 + i * 19, 420 + i * 13
        end = left_pin(AUDIO_PINS[name])
        cv.wire([dot, (dot[0], turn), (lane, turn), (lane, end[1]), end], color)
    # 电源线：左侧走线到电源模块（L/R、GAIN、SD/EN 已在模块上短接，不再单独走线）
    power_route(cv, [(board_gnd(), "GND", "black", None),
                     (mic["GND"], "GND", "black", 372), (amp["GND"], "GND", "black", 396),
                     (mic["VDD"], "3V3", "red", 384), (amp["VIN"], "3V3", "orange", 406)])
    legend(cv, length="15cm")
    cv.text((40, 1632), "短接线×3（黑色短线）；VIN、VDD 都接 3.3V；引脚顺序以模块丝印为准", 17, fill=(30, 40, 90))
    cv.save(OUT / out)


def photo_white(img, box, erase=()):
    """裁取白底产品照片；erase 中的矩形涂白（去掉尺寸标注等）"""
    im = img.crop(box).copy()
    d = ImageDraw.Draw(im)
    for r in erase:
        d.rectangle(r, fill="white")
    return im


def pin_strip(cv, x0, x1, y, pins, sub=None):
    """模块排针（杜邦线插头）示意：在模块照片下方按名称列出针脚，返回导线接入点"""
    gap = (x1 - x0) / len(pins)
    cv.d.rounded_rectangle([x0 * K, y * K, x1 * K, (y + 24) * K], radius=4 * K, fill=(30, 30, 30))
    out = {}
    for i, p in enumerate(pins):
        px = x0 + gap * (i + 0.5)
        cv.d.rectangle([(px - 5) * K, (y + 5) * K, (px + 5) * K, (y + 19) * K], fill=(212, 175, 55))
        cv.text((px, y + 38), p, 15, fill=(20, 30, 60), anchor="mm")
        if sub and p in sub:
            cv.text((px, y + 56), sub[p], 12, fill=(110, 110, 110), anchor="mm")
        out[p] = (px, y + 72)
    return out


def bridge(cv, p, q, color, h, label, strip_y):
    """排针上两针短接：在排针上方画一根跨接线"""
    y = strip_y - h
    cv.wire([(p[0], strip_y + 8), (p[0], y), (q[0], y), (q[0], strip_y + 8)], color, count=False)
    cv.text(((p[0] + q[0]) / 2, y - 11), label, 14, fill=RED_NOTE, anchor="mm")


def make_audio_photo():
    """ZTS6672 麦克风 + HT517 I2S 功放 + 8Ω 腔体喇叭（用户提供的实物照片）"""
    cv = Canvas()
    title(cv, "麦克风与功放连接", ("第 06 步音频测试固件会驱动这些模块", "宗主 AI 固件用同一套引脚"))
    strip_y = 372

    # 麦克风（左）：照片 + 排针名称（引脚位置看模块背面丝印）
    mic_img = photo_white(Image.open(SRC / "zts6672.png").convert("RGB"), (78, 72, 255, 242))
    cv.paste(mic_img, (95, 158), scale=1.1)
    cv.label_box(60, 108, "ZTS6672 麦克风", 18)
    mic = pin_strip(cv, 50, 360, strip_y, ["L/R", "GND", "VDD", "WS", "SCK", "SD"])

    # 功放（中）：排针顺序与照片一致（从左到右 DI1 DI0 DI2 GAIN EN GND VIN）
    amp_img = photo_white(Image.open(SRC / "ht517.png").convert("RGB"), (80, 68, 292, 272))
    cv.paste(amp_img, (420, 112), scale=1.18)
    cv.label_box(430, 108, "HT517 I2S 功放", 18)
    amp = pin_strip(cv, 410, 700, strip_y, ["DI1", "DI0", "DI2", "GAIN", "EN", "GND", "VIN"],
                    sub={"DI1": "LRC", "DI0": "BCLK", "DI2": "DIN", "GAIN": "可不接"})

    # 喇叭（右上）：去掉商品图上的尺寸标注
    spk = photo_white(Image.open(SRC / "speaker-8ohm.png").convert("RGB"), (150, 0, 478, 468),
                      erase=[(10, 148, 50, 186), (50, 376, 96, 420), (0, 0, 200, 140)])
    spk_px = spk.load()
    for x in range(spk.width):        # 尺寸线（蓝灰色细线）涂白
        for y in range(spk.height):
            r, g, b = spk_px[x, y]
            if b > r + 18 and b > 100 and (x < 70 or y > 330 or x > 300):
                spk_px[x, y] = (255, 255, 255)
    sx, sy, ss = 860, 178, 0.46
    cv.paste(spk, (sx, sy), scale=ss)
    cv.label_box(820, 108, "8Ω 2~3W 腔体喇叭", 17)
    plug = Image.open(SRC / "speaker-8ohm.png").convert("RGB").crop((62, 398, 150, 486))
    cv.paste(plug, (735, 262), scale=0.8)
    # 喇叭自带双绞线 + 1.25 插头 → 插在功放侧面的喇叭座
    cable_top = (sx + (375 - 150) * ss, sy + 14 * ss)
    seat = (420 + (236 - 80) * 1.18, 112 + (240 - 68) * 1.18)
    for dx, c in ((-3, "red"), (3, "black")):
        cv.wire([(cable_top[0] + dx, cable_top[1]), (cable_top[0] + dx, sy - 20 + dx), (812 + dx, sy - 20 + dx),
                 (812 + dx, 342 + dx), (seat[0] + 6, 342 + dx), (seat[0] + 6, seat[1] + 8)], c, count=False)
    notes = ["喇叭自带 1.25 插头，直接插在", "功放侧面的喇叭座上；插不上就", "剪掉插头，红线接 +、黑线接 −", "",
             "GAIN 可不接：悬空增益 11.3dBV，", "想更响可接 GND（14.3dBV）"]
    for i, line in enumerate(notes):
        cv.text((770, 482 + i * 22), line, 15, fill=RED_NOTE)

    used = {("L", p, LEFT.index(p)) for p in AUDIO_PINS.values()} | {("L", "GND", 21)}
    draw_board(cv, used, label_x=748)
    draw_power(cv)
    # 信号线：从左侧绕到开发板左列（越靠左的针脚走越外侧、接越靠下的排针，互不交叉）
    sig = [(mic["WS"], "1", "cyan"), (mic["SCK"], "2", "pink"), (mic["SD"], "42", "purple"),
           (amp["DI1"], "41", "yellow"), (amp["DI0"], "40", "blue"), (amp["DI2"], "39", "green")]
    for i, (dot, pin, color) in enumerate(sig):
        lane, turn = 135 + i * 19, 470 + i * 12
        end = left_pin(pin)
        cv.wire([dot, (dot[0], turn), (lane, turn), (lane, end[1]), end], color)
    # 麦克风电源：左侧到电源模块（L/R 单独一根线接 GND = 左声道）
    power_route(cv, [(board_gnd(), "GND", "black", None), (mic["L/R"], "GND", "black", 450),
                     (mic["GND"], "GND", "black", 456), (mic["VDD"], "3V3", "red", 462)])
    # 功放：GAIN 悬空（数据手册：悬空 11.3dBV，接 GND 14.3dBV）；EN、GND、VIN 右侧绕行、沿板子下方接电源模块
    for name, rail, idx, color, turn, lane, bottom in (("EN", "3V3", 1, "brown", 458, 1050, 1280),
                                                         ("GND", "GND", 3, "black", 452, 1064, 1290),
                                                         ("VIN", "3V3", 2, "orange", 446, 1078, 1300)):
        d = amp[name]
        px = power_pins(rail)[idx]
        cv.wire([d, (d[0], turn), (lane, turn), (lane, bottom), (px, bottom), (px, POWER_PIN_Y)], color)
    legend(cv, length="15cm")
    cv.text((40, 1632), "不用短接：L/R 接 GND（必须），EN 接 3.3V，GAIN 可不接；VDD 只能接 3.3V；按模块丝印名称接", 17, fill=(30, 40, 90))
    cv.save(OUT / "wiring/audio-zts6672-ht517.jpg")


if __name__ == "__main__":
    (OUT / "wiring").mkdir(parents=True, exist_ok=True)
    (OUT / "board").mkdir(parents=True, exist_ok=True)
    make_display()
    make_infrared()
    make_servos()
    make_touch()
    make_audio("INMP441 麦克风", "INMP441", "MAX98357A 功放", "MAX98357A", "SD", "wiring/audio.jpg")
    make_audio_photo()
    print("done")
