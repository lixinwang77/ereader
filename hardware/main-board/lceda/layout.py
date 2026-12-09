# Layout of the e-reader main board schematic for 嘉立创EDA.
# Netlist is identical to hardware/main-board/gen/main.py (KiCad v0.1);
# pin numbers here are the 立创 library pin numbers.
import json, sys
from planlib import Plan

P = Plan()
pin, W, gnd, pwr, lab, go = P.pin, P.wire, P.gnd, P.pwr, P.label, P.go


def X(p, dx=0, dy=0):
    return (p[0] + dx, p[1] + dy)


def R(ref, dev, x, y, n1, n2, rot=90, value=None):
    """2-pin part; rot=90 -> pin1 on top, pin2 at bottom; rot=0 -> pin1 left."""
    return P.comp(ref, dev, x, y, rot, nets={'1': n1, '2': n2}, value=value)


# ============ A. USB-C 输入 ============
P.rect(30, 1180, 640, 1580, 'A. USB-C 输入（5.1k 下拉 / ESD / 自恢复保险丝）')
P.comp('J10', 'USBC_QT', 100, 1400, 0, True, nets={   # TYPE-C 16P QTWT: all-SMD shell legs (sits behind the front OK key)
    'A1B12': 'GND', 'B1A12': 'GND', '0': 'GND', 'A4B9': 'VBUS_IN', 'B4A9': 'VBUS_IN',
    'A5': 'CC1', 'B5': 'CC2', 'A6': 'USB_DP', 'B6': 'USB_DP', 'A7': 'USB_DN', 'B7': 'USB_DN', 'A8': 'NC', 'B8': 'NC'})
g1, g2, sh = pin('J10', 'A1B12'), pin('J10', 'B1A12'), pin('J10', '0')
W(g1, X(g1, 15), X(g1, 15, -25))
gnd(X(g1, 15, -25), n=0)
W(g2, X(g2, 10), X(g2, 10, 25), (45, g2[1] + 25), (45, sh[1]), sh)
gnd((45, sh[1]), n=25)
for p_, net in (('B7', 'USB_DN'), ('A6', 'USB_DP'), ('A7', 'USB_DN'), ('B6', 'USB_DP')):
    lab(pin('J10', p_), net, 'R', 45)
lab(pin('J10', 'A4B9'), 'VBUS_IN', 'R', 45)
cc1, cc2 = pin('J10', 'A5'), pin('J10', 'B5')
R('R11', 'R5k1', 270, cc2[1], 'CC2', 'GND', rot=0)
W(cc2, pin('R11', 1))
gnd(pin('R11', 2), n=10)
R('R10', 'R5k1', 270, cc1[1], 'CC1', 'GND', rot=0)
W(cc1, pin('R10', 1))
gnd(pin('R10', 2), n=10)
vb = pin('J10', 'B4A9')
P.comp('F10', 'FUSE', 340, vb[1], 0, nets={'1': 'VBUS_IN', '2': 'VBUS'})
W(vb, pin('F10', 1))
P.labels.append((vb[0] + 45, vb[1], 'VBUS_IN'))
f2 = pin('F10', 2)
R('C20', 'C10u_1206', 600, f2[1] - 30, 'VBUS', 'GND')
W(f2, (600, f2[1]), pin('C20', 1))
gnd(pin('C20', 2), n=0)
pwr((450, f2[1]), 'VBUS', 'U', 15)
# D14 SMF5.0A TVS on VBUS after the polyfuse (pin 1 = cathode)
R('D14', 'SMF5V0A', 520, f2[1] - 30, 'VBUS', 'GND')
W((520, f2[1]), pin('D14', 1))
gnd(pin('D14', 2), n=0)
P.comp('U13', 'USBLC6', 480, 1270, 0, nets={'1': 'USB_DN', '6': 'USB_DN', '3': 'USB_DP', '4': 'USB_DP', '2': 'GND', '5': '+3V3'})
lab(pin('U13', 1), 'USB_DN', 'L', 50)
lab(pin('U13', 3), 'USB_DP', 'L', 50)
gnd(pin('U13', 2), 'L', 20)
lab(pin('U13', 6), 'USB_DN', 'R', 20)
lab(pin('U13', 4), 'USB_DP', 'R', 20)
pwr(pin('U13', 5), '+3V3', 'R', 30)

# ============ B. 充电 TP4056 ============
P.rect(660, 1180, 1200, 1580, 'B. 锂电池充电 TP4056（RPROG 3k ≈ 400mA）')
P.comp('U11', 'TP4056', 1000, 1400, 0, nets={'4': 'VBUS', '8': 'VBUS', '1': 'GND', '2': 'PROG', '5': 'VBAT',
                                             '7': 'CHG_STAT', '6': 'STDBY', '3': 'GND', '9': 'GND'})
vcc, ce = pin('U11', 4), pin('U11', 8)
W(vcc, X(vcc, -15), X(ce, -15), ce)
pwr(X(vcc, -15), 'VBUS', 'U', 35)
chg, stb = pin('U11', 7), pin('U11', 6)
P.comp('D11', 'LED_R', 840, chg[1], 180, nets={'1': 'CHG_STAT', '2': 'LED_R'}, value='红 充电')
P.comp('D12', 'LED_G', 840, stb[1] - 30, 180, nets={'2': 'STDBY', '1': 'LED_G'}, value='绿 充满')
W(chg, pin('D11', 1))
W(stb, (900, stb[1]), (900, stb[1] - 30), pin('D12', 2))
R('R13', 'R1k', 780, chg[1], 'VBUS', 'LED_R', rot=0)
R('R14', 'R1k', 780, stb[1] - 30, 'VBUS', 'LED_G', rot=0)
W(pin('R13', 2), pin('D11', 2))
W(pin('R14', 2), pin('D12', 1))
W(pin('R14', 1), (720, stb[1] - 30), (720, chg[1]), pin('R13', 1))
pwr((720, chg[1]), 'VBUS', 'U', 40)
prog, temp, ep, bat = pin('U11', 2), pin('U11', 1), pin('U11', 9), pin('U11', 5)
R('R12', 'R3k', 1090, prog[1] - 30, 'PROG', 'GND')
W(prog, (1090, prog[1]), pin('R12', 1))
gnd(pin('R12', 2), n=0)
W(ep, (1120, ep[1]), (1120, temp[1]))
W(temp, (1120, temp[1]), (1120, 1310))
gnd((1120, 1310), n=0)
gnd(pin('U11', 3), n=15)
R('C21', 'C10u_1206', 1160, bat[1] - 30, 'VBAT', 'GND')
W(bat, (1160, bat[1]), pin('C21', 1))
gnd(pin('C21', 2), n=0)
P.labels.append((1090, bat[1], 'VBAT'))

# ============ C. 电池 / 负载分享 / RT9080 / 检测 ============
P.rect(1220, 1180, 2310, 1580, 'C. 电池、负载分享、3.3V 稳压 RT9080、电量与 USB 检测')
P.comp('J11', 'PH2', 1420, 1470, 0, True, nets={'1': 'VBAT', '2': 'GND'}, value='电池 PH2.0')
j1, j2 = pin('J11', 1), pin('J11', 2)
s1 = (1290, 1500)  # battery rail column
W(j1, (s1[0], j1[1]))
P.labels.append((1320, j1[1], 'VBAT'))
W(j2, X(j2, -15), X(j2, -15, -15))
gnd(X(j2, -15, -15), n=0)
# Q10 load-share PMOS: rot 270 -> D left, S right, G bottom
P.comp('Q10', 'AO3401', 1420, 1370, 270, nets={'1': 'VBUS', '3': 'VBAT', '2': 'VSYS'})
qd, qs, qg = pin('Q10', 3), pin('Q10', 2), pin('Q10', 1)
W((s1[0], j1[1]), (s1[0], qd[1]), qd)
P.comp('D10', 'SS14', 1500, 1320, 180, nets={'2': 'VBUS', '1': 'VSYS'})
da, dk = pin('D10', 2), pin('D10', 1)
W(qg, (qg[0], da[1]), da)
R('R16', 'R4k7', qg[0], da[1] - 40, 'VBUS', 'GND')
W((qg[0], da[1]), pin('R16', 1))
gnd(pin('R16', 2), n=0)
pwr((1460, da[1]), 'VBUS', 'U', 15)
P.comp('U12', 'RT9080', 1760, 1370, 0, nets={'1': 'VSYS', '3': 'VSYS', '2': 'GND', '5': '+3V3', '4': 'NC'})
vin, ug, en, vout = pin('U12', 1), pin('U12', 2), pin('U12', 3), pin('U12', 5)
W(qs, vin)
W(dk, (1570, dk[1]), (1570, qs[1]))
W(en, X(en, -10), X(en, -10, -70), (1670, en[1] - 70), (1670, vin[1]))
W(ug, X(ug, -25))
gnd(X(ug, -25), 'D', 30)
R('C22', 'C10u_1206', 1600, 1335, 'VSYS', 'GND')
W((1600, qs[1]), pin('C22', 1))
gnd(pin('C22', 2), n=0)
pwr((1510, qs[1]), 'VSYS', 'U', 25)
R('C23', 'C22u_1206', 1850, 1340, '+3V3', 'GND')
R('C24', 'C100n', 1890, 1340, '+3V3', 'GND')
W(vout, (1920, vout[1]))
W((1850, vout[1]), pin('C23', 1))
W((1890, vout[1]), pin('C24', 1))
gnd(pin('C23', 2), n=0)
gnd(pin('C24', 2), n=0)
pwr((1920, vout[1]), '+3V3', 'U', 15)
R('C38', 'C22u_1206', 1630, 1335, 'VSYS', 'GND')   # extra VSYS bulk: holds 3V3 up during USB unplug
W((1630, qs[1]), pin('C38', 1))
gnd(pin('C38', 2), n=0)
# battery voltage divider
R('R17', 'R1M', s1[0], 1300, 'VBAT', 'VBAT_ADC')
R('R18', 'R1M', s1[0], 1230, 'VBAT_ADC', 'GND')
W((s1[0], qd[1]), pin('R17', 1))
W(pin('R17', 2), pin('R18', 1))
gnd(pin('R18', 2), n=0)
R('C25', 'C100n', 1340, 1230, 'VBAT_ADC', 'GND')
W((s1[0], 1265), (1340, 1265), pin('C25', 1))
gnd(pin('C25', 2), n=0)
lab((1340, 1265), 'VBAT_ADC', 'R', 40)
# VBUS detect divider
R('R19', 'R100k', 2000, 1420, 'VBUS', 'VBUS_DET')
R('R20', 'R150k', 2000, 1320, 'VBUS_DET', 'GND')
pwr(pin('R19', 1), 'VBUS', 'U', 15)
W(pin('R19', 2), pin('R20', 1))
gnd(pin('R20', 2), n=0)
lab((2000, 1370), 'VBUS_DET', 'R', 50)

# ============ D. 主控 ESP32-S3 ============
P.rect(30, 640, 940, 1160, 'D. 主控 ESP32-S3-WROOM-1-N16R8（GPIO35/36/37 被 Octal PSRAM 占用）')
esp = {'1': 'GND', '40': 'GND', '41': 'GND', '2': '+3V3', '3': 'EN', '27': 'IO0', '39': 'VBAT_ADC', '38': 'CHG_STAT_IO',
       '15': 'NC', '4': 'KEY_PREV', '5': 'KEY_OK', '6': 'KEY_NEXT', '7': 'KEY_POWER', '12': 'EPD_RST', '17': 'EPD_DC',
       '18': 'EPD_CS', '19': 'EPD_DIN', '20': 'EPD_SCK', '21': 'EPD_BUSY', '22': 'SD_CLK', '8': 'SD_CMD', '9': 'SD_D0',
       '10': 'SD_D1', '11': 'SD_D2', '23': 'SD_D3', '13': 'USB_DN', '14': 'USB_DP', '37': 'U0TXD', '36': 'U0RXD',
       '28': 'NC', '29': 'NC', '30': 'NC', '31': 'VBUS_DET', '32': 'SD_PWR_EN', '33': 'EPD_PWR_EN', '34': 'SD_CD',
       '35': 'NC', '26': 'NC', '16': 'NC', '24': 'NC', '25': 'NC'}
P.comp('U10', 'ESP32', 480, 930, 0, nets=esp)
p1, p2, p3 = pin('U10', 1), pin('U10', 2), pin('U10', 3)
W(p2, (280, p2[1]), (280, 1080), (340, 1080))
pwr((280, 1080), '+3V3', 'U', 20)
W(p1, (380, p1[1]), (380, 1010), (300, 1010))
R('C26', 'C22u_1206', 300, 1045, '+3V3', 'GND')
R('C27', 'C100n', 340, 1045, '+3V3', 'GND')
W((300, 1080), pin('C26', 1)); W(pin('C26', 2), (300, 1010))
W((340, 1080), pin('C27', 1)); W(pin('C27', 2), (340, 1010))
gnd((300, 1010), n=0)
# EN: 10k pull-up, 1uF, RESET key
W(p3, (150, p3[1]))
R('R21', 'R10k', 240, p3[1] + 40, '+3V3', 'EN')
W(pin('R21', 2), (240, p3[1]))
pwr(pin('R21', 1), '+3V3', 'U', 10)
R('C28', 'C1u', 215, p3[1] - 30, 'EN', 'GND')
W((215, p3[1]), pin('C28', 1))
gnd(pin('C28', 2), n=0)
P.comp('SW15', 'KEY34', 170, p3[1] - 50, 0, nets={'1': 'EN', '3': 'GND'}, value='RESET')
W((150, p3[1]), (150, pin('SW15', 1)[1]), pin('SW15', 1))
gnd(pin('SW15', 3), 'L', 20)
# left-side signals
for n in ('4', '5', '6', '7', '8', '9', '10', '11', '12', '13', '14'):
    lab(pin('U10', n), esp[n], 'L', 60)
# bottom signals
for i, n in enumerate(('17', '18', '19', '20', '21', '22', '23')):
    lab(pin('U10', n), esp[n], 'D', 20 + (6 - i) * 10)
# right-side signals
for n in ('31', '32', '33', '34', '36', '37', '38', '39'):
    lab(pin('U10', n), esp[n], 'R', 30)
g40, g41 = pin('U10', 40), pin('U10', 41)
W(g40, (620, g40[1]), (620, g41[1]))
W(g41, (620, g41[1]))
gnd((620, g41[1]), 'R', 20)
# IO0: 10k pull-up + BOOT key
io0 = pin('U10', 27)
W(io0, (600, io0[1]), (600, 760), (760, 760))
R('R22', 'R10k', 680, 800, '+3V3', 'IO0')
W(pin('R22', 2), (680, 760))
pwr(pin('R22', 1), '+3V3', 'U', 10)
P.comp('SW16', 'KEY34', 780, 740, 0, nets={'1': 'IO0', '3': 'GND'}, value='BOOT')
W((760, 760), pin('SW16', 1))
gnd(pin('SW16', 3), 'D', 20)
# test points
for i, (ref, net) in enumerate((('TP10', 'U0TXD'), ('TP11', 'U0RXD'), ('TP12', '+3V3'), ('TP13', 'GND'))):
    y = 1130 - i * 40
    P.comp(ref, 'TP', 760, y, 0, True, nets={'1': net}, value=net)
    tp = pin(ref, 1)
    if net == '+3V3':
        pwr(tp, net, 'L', 30)
    elif net == 'GND':
        gnd(tp, 'L', 30)
    else:
        lab(tp, net, 'L', 50)

# ============ E. 按键 ============
P.rect(960, 640, 1640, 1160, 'E. 按键（低有效：100k 上拉 + 100nF 去抖 + 1k 串联，ext1 唤醒）')
keys = [('PREV', '左键'), ('OK', 'Home键'), ('NEXT', '右键'), ('POWER', '电源键（不贴，外接 J13）')]
for i, (k, cn) in enumerate(keys):
    x0 = 1060 + i * 140
    raw = f'KEY_{k}_RAW'
    R(f'R{23 + i * 2}', 'R100k', x0, 1060, '+3V3', raw)
    pwr(pin(f'R{23 + i * 2}', 1), '+3V3', 'U', 10)
    R(f'R{24 + i * 2}', 'R1k', x0 + 40, 1000, raw, f'KEY_{k}', rot=0)
    R(f'C{29 + i}', 'C100n', x0 - 40, 940, raw, 'GND')
    P.comp(f'SW{11 + i}', 'KEY5' if k != 'POWER' else 'KEY6', x0 + (20 if k != 'POWER' else 30), 860, 0, nets={'1': raw, '3': 'GND'}, value=cn)
    top = pin(f'R{23 + i * 2}', 2)
    W(top, (x0, 1000), (x0, 960), pin(f'SW{11 + i}', 1))
    W((x0, 1000), pin(f'R{24 + i * 2}', 1))
    W((x0, 960), (x0 - 40, 960), pin(f'C{29 + i}', 1))
    gnd(pin(f'C{29 + i}', 2), n=0)
    gnd(pin(f'SW{11 + i}', 3), n=10)
    lab(pin(f'R{24 + i * 2}', 2), f'KEY_{k}', 'R', 10)
P.comp('J13', 'HDR5', 1600, 740, 0, nets={'1': 'KEY_PREV_RAW', '2': 'KEY_OK_RAW', '3': 'KEY_NEXT_RAW',
                                          '4': 'KEY_POWER_RAW', '5': 'GND'}, value='外接按键（可选）')
for n, k in zip('1234', ('PREV', 'OK', 'NEXT', 'POWER')):
    lab(pin('J13', n), f'KEY_{k}_RAW', 'L', 70)
gnd(pin('J13', 5), 'L', 20)
for i, (k, _) in enumerate(keys):
    x0 = 1060 + i * 140

# ============ F. microSD ============
P.rect(1660, 640, 2310, 1160, 'F. microSD（4-bit SDMMC，Q11 断电，上拉接 SD_3V3）')
P.comp('Q11', 'AO3401', 1760, 1040, 90, nets={'1': 'SD_PWR_G', '2': '+3V3', '3': 'SD_3V3'})
qg, qs, qd = pin('Q11', 1), pin('Q11', 2), pin('Q11', 3)
# soft start: 10k in series with the gate, 100nF gate-source (~1 ms)
R('R31', 'R100k', 1740, 1080, '+3V3', 'SD_PWR_G', rot=0)
R('C36', 'C100n', 1740, 1110, '+3V3', 'SD_PWR_G', rot=0)
R('R41', 'R10k', 1800, 1080, 'SD_PWR_G', 'SD_PWR_EN', rot=0)
W(qs, (1700, qs[1]), (1700, 1110), pin('C36', 1))
W((1700, 1080), pin('R31', 1))
pwr((1700, 1110), '+3V3', 'L', 20)
W(qg, pin('R31', 2), (1760, 1110), pin('C36', 2))
W(pin('R31', 2), pin('R41', 1))
lab(pin('R41', 2), 'SD_PWR_EN', 'R', 40)
R('C33', 'C10u_1206', 1840, 1000, 'SD_3V3', 'GND')
R('C34', 'C100n', 1880, 1000, 'SD_3V3', 'GND')
W(qd, (1920, qd[1]))
W((1840, qd[1]), pin('C33', 1)); W((1880, qd[1]), pin('C34', 1))
gnd(pin('C33', 2), n=0); gnd(pin('C34', 2), n=0)
pwr((1920, qd[1]), 'SD_3V3', 'U', 15)
P.comp('J12', 'TF', 2160, 880, 0, nets={'1': 'SD_D2', '2': 'SD_D3', '3': 'SD_CMD', '4': 'SD_3V3', '5': 'SD_CLK_C',
                                        '6': 'GND', '7': 'SD_D0', '8': 'SD_D1', '9': 'SD_CD', '10': 'GND', '11': 'GND',
                                        '12': 'GND', '13': 'GND'}, value='microSD 自弹')
# staircase: upper lines start further left; pull-ups stand on the SD_3V3 rail below
lines = [('7', 'SD_D0', 'R33'), ('8', 'SD_D1', 'R34'), ('1', 'SD_D2', 'R35'), ('2', 'SD_D3', 'R36'), ('3', 'SD_CMD', 'R32')]
rail_y = 770
for i, (pn, net, rref) in enumerate(lines):
    pp = pin('J12', pn)
    xs = 1690 + i * 60
    xr = xs + 50
    R(rref, 'R10k', xr, 810, 'SD_3V3', net)
    W(pp, (xr, pp[1]), (xs + 10, pp[1]))
    P.labels.append((xs + 10, pp[1], net))
# pull-up: top pin to the line, bottom pin to the rail (R rot=90 -> pin1 top = net side)
for i, (pn, net, rref) in enumerate(lines):
    P.comps[rref]['nets'] = {'1': net, '2': 'SD_3V3'}
    xr = 1690 + i * 60 + 50
    pp = pin('J12', pn)
    W((xr, pp[1]), pin(rref, 1))
    W(pin(rref, 2), (xr, rail_y))
W((1740, rail_y), (1980, rail_y))
pwr((1740, rail_y), 'SD_3V3', 'L', 20)
clk = pin('J12', 5)
R('R37', 'R33', clk[0] - 40, clk[1], 'SD_CLK', 'SD_CLK_C', rot=0)
W(pin('R37', 2), clk)
lab(pin('R37', 1), 'SD_CLK', 'L', 35)
g13, g12, g10, g11 = pin('J12', 13), pin('J12', 12), pin('J12', 10), pin('J12', 11)
W(g13, X(g13, 0, 10), X(g12, 0, 10), g12)
W(X(g12, 0, 10), X(g12, 30, 10))
gnd(X(g12, 30, 10), 'R', 15)
W(g10, X(g10, 0, -10), X(g11, 0, -10), g11)
gnd(X(g11, 0, -10), 'R', 15)
gnd(pin('J12', 6), 'D', 15)
pwr(pin('J12', 4), 'SD_3V3', 'U', 15)
# card detect: CD -> SD_CD, 1M pull-up to +3V3 (always powered), 100nF to GND
cd = pin('J12', 9)
R('R40', 'R1M', cd[0] + 35, cd[1] + 30, '+3V3', 'SD_CD')
R('C35', 'C100n', cd[0] + 55, cd[1] - 30, 'SD_CD', 'GND')
W(cd, (cd[0] + 55, cd[1]), pin('C35', 1))
W(pin('R40', 2), (cd[0] + 35, cd[1]))
pwr(pin('R40', 1), '+3V3', 'U', 10)
gnd(pin('C35', 2), n=0)
lab((cd[0] + 20, cd[1]), 'SD_CD', 'D', 40)

# ============ G. 墨水屏电源开关 + 升压 ============
P.rect(30, 170, 760, 620, 'G. 墨水屏电源开关 + 升压（照抄「华为墨水屏驱动板 V1.0」）')
P.comp('Q12', 'AO3401', 160, 510, 90, nets={'1': 'EPD_PWR_G', '2': '+3V3', '3': 'EPD_3V3'})
qg, qs, qd = pin('Q12', 1), pin('Q12', 2), pin('Q12', 3)
R('R38', 'R100k', 120, 550, '+3V3', 'EPD_PWR_G', rot=0)
R('C37', 'C100n', 120, 580, '+3V3', 'EPD_PWR_G', rot=0)
R('R42', 'R10k', 200, 550, 'EPD_PWR_G', 'EPD_PWR_EN', rot=0)
R('R39', 'R0', 160, 440, '+3V3', 'EPD_3V3', rot=0)
W((100, 440), (100, 550), (100, 580), pin('C37', 1))
W(pin('R39', 1), (100, 440))
W(qs, (100, qs[1]))
pwr((100, 580), '+3V3', 'L', 20)
W(qg, (qg[0], 550), (qg[0], 580), pin('C37', 2))
W(pin('R38', 2), (qg[0], 550), pin('R42', 1))
lab(pin('R42', 2), 'EPD_PWR_EN', 'R', 30)
W(pin('R39', 2), (qd[0], 440), qd)
P.text(110, 410, 'R39 不贴（DNP）：补焊用，Q12 异常时短接', 9)
P.props['R39'] = {'addIntoBom': False}
P.props['U10'] = {'value': 'ESP32-S3-WROOM-1-N16R8'}   # library Value is '2.4GHz'
R('C1', 'C4u7_1206', 260, 470, 'EPD_3V3', 'GND')
P.comp('L1', 'L47u', 330, qd[1], 0, nets={'1': 'EPD_3V3', '2': 'SWN'}, value='47uH')
W(qd, pin('L1', 1))
W((260, qd[1]), pin('C1', 1))
gnd(pin('C1', 2), n=0)
pwr((220, qd[1]), 'EPD_3V3', 'U', 20)
sw = (380, qd[1])
P.comp('Q1', 'SI1308', 380, 430, 0, nets={'1': 'GDR', '3': 'SWN', '2': 'RESE'})
W(pin('L1', 2), sw, pin('Q1', 3))
R('R2', 'R2R2', 380, 370, 'RESE', 'GND')
W(pin('Q1', 2), pin('R2', 1))
gnd(pin('R2', 2), n=0)
q1g = pin('Q1', 1)
R('R1', 'R10k_C38522', 300, q1g[1] - 30, 'GDR', 'GND')
W(q1g, (300, q1g[1]), pin('R1', 1))
gnd(pin('R1', 2), n=0)
W((300, q1g[1]), (250, q1g[1]))
P.labels.append((250, q1g[1], 'GDR'))
# RESE label on the source node
W(X(pin('R2', 1), 0, 0), X(pin('R2', 1), 40, 0))
P.labels.append((pin('R2', 1)[0] + 40, pin('R2', 1)[1], 'RESE'))
# positive rail: D1 -> PREVGH, C10
P.comp('D1', 'MBR0530', 440, 560, 180, nets={'2': 'SWN', '1': 'PREVGH'})
R('C10', 'C4u7_50V', 700, 530, 'PREVGH', 'GND')
W(pin('D1', 1), (700, 560), pin('C10', 1))
gnd(pin('C10', 2), n=0)
lab((700, 560), 'PREVGH', 'R', 30)
# negative rail: C11 -> NEGP, D2 to GND, D3 -> PREVGL, C12
R('C11', 'C4u7_50V', 430, 500, 'SWN', 'NEGP', rot=0)
R('D2', 'MBR0530', 470, 470, 'GND', 'NEGP', rot=270)
P.comps['D2']['nets'] = {'2': 'NEGP', '1': 'GND'}
P.comp('D3', 'MBR0530', 520, 500, 0, nets={'1': 'NEGP', '2': 'PREVGL'})
R('C12', 'C4u7_50V', 600, 470, 'PREVGL', 'GND')
W(pin('C11', 2), (470, 500), pin('D2', 2))
W((470, 500), pin('D3', 1))
gnd(pin('D2', 1), n=0)
W(pin('D3', 2), (600, 500), pin('C12', 1))
gnd(pin('C12', 2), n=0)
lab((600, 500), 'PREVGL', 'R', 40)
# SWN node vertical: L1 -> D1 anode / C11 / Q1 drain
W(sw, (380, 560), pin('D1', 2))
W(sw, pin('C11', 1))

# ============ H. 24P 金手指 ============
P.rect(780, 170, 1350, 620, 'H. 墨水屏 24P 金手指（脚序照抄验证板 P1；封装 EPD_24P_GoldFinger_P0.8mm）')
epd = {'1': 'NC', '2': 'GDR', '3': 'RESE', '4': 'EPD_P4', '5': 'EPD_P5', '6': 'NC', '7': 'NC', '8': 'GND', '9': 'EPD_BUSY',
       '10': 'EPD_RST', '11': 'EPD_DC', '12': 'EPD_CS', '13': 'EPD_SCK', '14': 'EPD_DIN', '15': 'EPD_3V3', '16': 'EPD_3V3',
       '17': 'GND', '18': 'EPD_P18', '19': 'EPD_P19', '20': 'EPD_P20', '21': 'PREVGH', '22': 'EPD_P22', '23': 'PREVGL',
       '24': 'EPD_P24'}
P.comp('P1', 'EPD24', 840, 410, 0, True, nets=epd, value='24P 金手指 0.8mm')
P.props['P1'] = {'addIntoBom': False}   # FPC gold fingers solder straight onto these pads: nothing to buy
P.props['SW14'] = {'addIntoBom': False}   # DNP: power key lives on a side key board wired to J13 pin 4/5; pads kept for bench use
for _r in ('J11', 'J13', 'TP10', 'TP11', 'TP12', 'TP13'):   # nothing fitted: battery / power-key wires solder into the holes, TPs are bare pads (height limit 3.5mm)
    P.props[_r] = {'addIntoBom': False}
for n in ('2', '3', '9', '10', '11', '12', '13', '14', '21', '23'):
    lab(pin('P1', n), epd[n], 'R', 20)
for n in ('8', '17'):
    lab(pin('P1', n), 'GND', 'R', 20)
p15, p16 = pin('P1', 15), pin('P1', 16)
W(p15, X(p15, 10), X(p16, 10), p16)
# cap bank: nested L-shaped wires, lower pins get the left-most columns
bank = [('24', 'C9'), ('22', 'C8'), ('20', 'C7'), ('19', 'C6'), ('18', 'C5'), ('16', 'C13'), ('16b', 'C2'), ('5', 'C4'), ('4', 'C3')]
cap_y = 230
for i, (n, cref) in enumerate(bank):
    x = 1000 + i * 40
    net = epd[n.rstrip('b')]
    R(cref, 'C1u', x, cap_y, net, 'GND')
    gnd(pin(cref, 2), n=0)
    if n == '16b':
        W((x - 40, pin('P1', 16)[1]), (x, pin('P1', 16)[1]), pin(cref, 1))
    elif n == '16':
        W(X(p16, 10), (x, p16[1]), pin(cref, 1))
    else:
        pp = pin('P1', n)
        W(pp, (x, pp[1]), pin(cref, 1))
W((pin('C2', 1)[0], p16[1]), (pin('C2', 1)[0] + 20, p16[1]))
pwr((pin('C2', 1)[0] + 20, p16[1]), 'EPD_3V3', 'U', 10)


# ---- extra labels ----
lab((905, pin('U11', 7)[1]), 'CHG_STAT', 'D', 15)
# D13 BAT54 isolates GPIO2 from CHG_STAT (pulled toward VBUS through the red LED)
P.comp('D13', 'BAT54', 900, 1440, 270, nets={'1': 'CHG_STAT_IO', '3': 'CHG_STAT', '2': 'NC'}, value='BAT54')
W((905, pin('U11', 7)[1]), pin('D13', 3))
W(pin('D13', 1), (905, 1470))
lab((905, 1470), 'CHG_STAT_IO', 'L', 40)
for i, (k, _) in enumerate(keys):
    x0 = 1060 + i * 140
    lab((x0, 920), f'KEY_{k}_RAW', 'R', 40)

# ---- notes ----
P.rect(1370, 170, 2310, 620)
notes = [
    '说明',
    '1. 区内用导线连接；跨区信号用网络标签，电源用电源符号（VBUS / VSYS / +3V3 / SD_3V3 / EPD_3V3 / GND）。',
    '2. 网表与 hardware/main-board/gen/main.py（v0.1）一致；屏幕升压部分位号、取值、LCSC 编号照抄验证板 V1.0。',
    '3. P1 用工程库封装 EPD_24P_GoldFinger_P0.8mm（0.8mm 间距，0.45×4mm 长圆焊盘，脚序不变），不进 BOM。',
    '4. GPIO：EPD 8–13，按键 4–7，SD 14–18/21，USB 19/20，电池 ADC 1，充电状态 2，USB 检测 38，SD 电源 39，屏电源 40。',
    '5. J12 第 9 脚 CD 卡检测接 GPIO41（SD_CD，1M 上拉到 +3V3）；U12 第 4 脚、D13 第 2 脚 NC。',
    '6. GPIO2 经 D13（BAT54）读 TP4056 CHRG：用内部上拉，低 = 充电中，高 = 未充电/充满/无 USB；内部上拉只在 VBUS_DET 为高时打开，睡眠前关闭。',
    '7. 电源键装在机身右上侧的小按键板上，经 J13 第 4/5 脚接回；SW14 不贴（留焊盘调试）。SW11–13 用 1.5mm 矮按键，J10 用全贴片 USB-C。',
]
for i, t in enumerate(notes):
    P.text(1390, 590 - i * 28, t, 12 if i == 0 else 10)

if __name__ == '__main__':
    errs, segs = P.check()
    print('\n'.join(errs) or 'OK')
    print(len(P.comps), 'comps', len(segs), 'segments', len(P.flags), 'flags', len(P.labels), 'labels')


def export(path='plan.json'):
    from planlib import DEVS
    errs, segs = P.check()
    assert not errs, errs
    ops = []
    for t in P.rects:
        x0, y0, x1, y1 = t
        ops.append(['rect', x0, y1, x1 - x0, y1 - y0])
    for x, y, s, size in P.texts:
        ops.append(['text', x, y, s, size or 10])
    for c in P.comps.values():
        ops.append(['comp', c['ref'], DEVS[c['dev']], c['x'], c['y'], c['rot'], c['mirror']])
    for ref, pr in P.props.items():
        ops.append(['props', ref, pr])
    for a, b in segs:
        ops.append(['wire', [a[0], a[1], b[0], b[1]]])
    for kind, net, x, y, rot in P.flags:
        ops.append(['flag', kind, net, x, y, rot])
    for x, y, net in P.labels:
        ops.append(['label', x, y, net])
    json.dump(ops, open(path, 'w'), ensure_ascii=False)
    print(len(ops), 'ops ->', path)


if __name__ == '__main__' and '--export' in sys.argv:
    export()
