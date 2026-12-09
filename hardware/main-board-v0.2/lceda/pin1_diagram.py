"""P1 pin-1 orientation diagram for v0.2 (FPC through the slot to the back)."""
from PIL import Image, ImageDraw, ImageFont
F = '/System/Library/Fonts/Hiragino Sans GB.ttc'
f = lambda s: ImageFont.truetype(F, s)
im = Image.new('RGB', (1800, 900), 'white'); d = ImageDraw.Draw(im)
BLK, GRY, GRN, ORG, RED, BLU = (30, 30, 30), (150, 150, 150), (46, 125, 70), (225, 150, 40), (210, 40, 40), (40, 90, 200)
d.text((40, 20), '排线 1～24 脚方向核对（v0.2：排线穿过开槽，焊在主板背面）', fill=BLK, font=f(34))

def fpc_pins(x0, y0, x1, y1, pin1_left, label_face):
    d.rectangle([x0, y0, x1, y1], fill=ORG, outline=BLK)
    n = 24; w = (x1 - x0) / n
    for i in range(n):
        cx = x0 + (i + 0.5) * w
        d.rectangle([cx - w * 0.3, y1 - 40, cx + w * 0.3, y1 - 4], fill=(240, 205, 90) if label_face else (200, 120, 20))
    a, b = ('1', '24') if pin1_left else ('24', '1')
    d.text((x0 + 2, y1 + 6), a, fill=RED, font=f(26)); d.text((x1 - 30, y1 + 6), b, fill=BLK, font=f(26))

# panel 1: front view, FPC hanging down
X = 60
d.text((X, 80), '① 从正面看（显示面朝你），排线伸直往下', fill=BLK, font=f(24))
d.rectangle([X + 40, 130, X + 500, 520], fill=(70, 70, 75), outline=BLK)
d.text((X + 200, 300), '屏幕显示面', fill='white', font=f(26))
fpc_pins(X + 150, 520, X + 390, 640, True, False)
d.text((X, 690), '看到的是排线印字面（SE0398NZ07-FPC-AX），', fill=BLK, font=f(22))
d.text((X, 720), '触点在背面朝里。你照片里印字面的「1」在这边：', fill=BLK, font=f(22))
d.text((X, 750), '→ 1 脚在左', fill=RED, font=f(28))

# panel 2: side section
X = 640
d.text((X, 80), '② 侧视：排线往后折 90° 穿过开槽，再往上贴背面', fill=BLK, font=f(24))
d.text((X + 20, 120), '背', fill=GRY, font=f(22)); d.text((X + 470, 120), '正（屏幕）', fill=GRY, font=f(22))
d.rectangle([X + 330, 150, X + 360, 560], fill=(70, 70, 75)); d.text((X + 370, 300), '屏幕', fill=BLK, font=f(22))
d.rectangle([X + 240, 150, X + 280, 520], fill=GRN); d.rectangle([X + 240, 600, X + 280, 800], fill=GRN)
d.text((X + 120, 700), '主板', fill=GRN, font=f(22)); d.text((X + 290, 575), '开槽', fill=BLK, font=f(20))
d.line([(X + 345, 560), (X + 345, 585)], fill=ORG, width=6)
d.line([(X + 345, 585), (X + 232, 585)], fill=ORG, width=6)
d.line([(X + 232, 585), (X + 232, 330)], fill=ORG, width=6)
d.rectangle([X + 222, 330, X + 238, 430], fill=(240, 205, 90)); d.text((X + 40, 360), '金手指焊在', fill=BLK, font=f(22)); d.text((X + 40, 390), '背面 P1', fill=BLK, font=f(22))
d.text((X, 820), '两次弯折都绕水平轴，左右顺序不变', fill=RED, font=f(24))

# panel 3: back view of the board
X = 1220
d.text((X, 80), '③ 从背面看主板（翻过来，左右反了）', fill=BLK, font=f(24))
d.rectangle([X, 140, X + 540, 640], fill=GRN, outline=BLK)
d.rectangle([X + 120, 520, X + 420, 545], fill='white', outline=BLK); d.text((X + 230, 548), '开槽', fill='white', font=f(20))
n = 24; x0, x1 = X + 140, X + 400; w = (x1 - x0) / n
for i in range(n):
    cx = x0 + (i + 0.5) * w
    d.rectangle([cx - w * 0.3, 360, cx + w * 0.3, 450], fill=(220, 190, 80))
d.text((x1 - 6, 455), '1', fill=RED, font=f(28)); d.text((x0 - 12, 455), '24', fill=BLK, font=f(24))
d.text((X + 150, 320), 'P1（底层）', fill='white', font=f(22))
d.text((X, 660), '底层焊盘 1 脚在 x=24.3mm（从正面算靠左），', fill=BLK, font=f(22))
d.text((X, 690), '翻到背面看就在右边，正好对上排线 1 脚。', fill=BLK, font=f(22))
d.text((X, 730), '核对：屏幕正面朝下扣在桌上，排线伸直朝向你，', fill=BLU, font=f(22))
d.text((X, 760), '这时看到的是触点面，1 脚应在你的右手边，', fill=BLU, font=f(22))
d.text((X, 790), '和③里背面焊盘 1 脚同一侧。', fill=BLU, font=f(22))
im.save('/Users/wlx/Projects/ereader/hardware/main-board-v0.2/p1-pin1-orientation.png')
