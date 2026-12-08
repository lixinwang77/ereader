"""PCB placement plan for the main board (67 x 34 mm, 2 layers, 1.0 mm).

Coordinates: mm, origin = board bottom-left, x right, y up, seen from the FRONT (top layer).
Top layer faces the screen back / front shell; bottom layer faces the rear cover.
y 0-18.5 is the chin, y 18.5-39.5 sits behind the screen.
Behind-screen parts are written in the old 34 mm frame and lifted by SHIFT below.

python3 pcb_place.py        -> checks overlaps / outline / keep-outs, writes pcb_place.json
node run.mjs pcb_apply.js   -> applies pcb_place.json in the open PCB (see pcb_apply.mjs)
"""
import json, math, sys

W, H = 67.0, 39.5
R_BOT, R_TOP = 4.5, 1.0
CHIN = 18.5                       # screen bottom edge (chin is 20 mm on the device)
ANT_X = 59.5                      # antenna keep-out: x >= ANT_X, all layers, behind the screen

T, B = 1, 2
P = {}
def put(ref, layer, x, y, rot=0): P[ref] = (layer, x, y, rot)

# ---------------- TOP (front) ----------------
put('SW11', T, 12.25, 4.5); put('SW12', T, 33.5, 4.5, 90);   # turned 90deg so its pads clear J10's two NPTH peg holes (30.6/36.4, 6.3)
put('SW13', T, 54.75, 4.5)
put('P1', T, 33.5, 10.5)                                  # pads y 8.5-12.5, pad 1 on the left (front view)
for x, (r1, r2, c) in ((19.6, ('R23', 'R24', 'C29')), (41.0, ('R25', 'R26', 'C30')), (47.6, ('R27', 'R28', 'C31'))):
    put(r1, T, x, 6.9); put(r2, T, x, 4.6); put(c, T, x, 2.3)
put('R29', T, 6.5, 11.2); put('R30', T, 10.5, 11.2); put('C32', T, 14.5, 11.2)

# ---------------- BOTTOM (back) ----------------
put('J10', B, 33.5, 5.06, 180)                            # USB-C, mouth flush with the bottom edge
# chin right: LEDs on the bottom edge (light pipe), CC / VBUS / charger power parts
for x, r in zip((42.6, 44.4, 49.8, 51.6, 53.4, 55.2, 57.0), ('D11', 'D12', 'R10', 'R11', 'R16', 'R19', 'R20')):
    put(r, B, x, 1.95, 90)
# each charge LED next to its own resistor (D11/D12 fixed under the light pipe): R13 left of D11, R14 right of D12 turned so pin 2 faces D12 pin 1
put('R13', B, 40.8, 1.95, 90); put('R14', B, 46.2, 1.95, 270)
put('U13', B, 42.3, 5.45, 90); put('F10', B, 46.3, 5.2); put('C20', B, 51.0, 5.2); put('D14', B, 55.6, 5.2); put('C21', B, 60.2, 5.2)
put('Q10', B, 42.4, 8.6); put('U12', B, 46.0, 8.6); put('D10', B, 51.0, 8.6); put('R17', B, 56.0, 8.6); put('R18', B, 59.6, 8.6)
put('C22', B, 43.0, 12.0); put('C38', B, 48.0, 12.0); put('C23', B, 53.0, 12.0); put('C24', B, 57.4, 12.0); put('C25', B, 61.3, 12.0)
# panel caps in a row just above the P1 pad band (y 8.5-12.5), so each gets a via to its P1 pad clear of the gold fingers
PANEL_CAPS = ('C2', 'C3', 'C4', 'C6', 'C5', 'C7', 'C8', 'C9', 'C13')   # placed after SHIFT below (final y 13.6); C5/C6 swapped (both 1 uF)
# chin left: boost (L1/Q1/D1-D3/C10-C12/R1/R2/C1) + EPD power switch (Q12/R38/R42/R39/C37)
put('L1', B, 7.0, 10.3); put('D1', B, 7.0, 6.5); put('D2', B, 7.0, 4.4); put('D3', B, 7.0, 2.3)
put('Q1', B, 12.0, 10.6); put('R1', B, 12.0, 6.9, 90); put('R2', B, 13.8, 6.9, 90)
put('C11', B, 12.0, 2.3, 90); put('C10', B, 13.8, 2.3, 90); put('C12', B, 15.6, 2.3, 90); put('C1', B, 15.6, 7.3, 90)
put('Q12', B, 19.5, 10.6); put('R38', B, 17.6, 6.0, 90); put('R42', B, 19.4, 6.0, 90); put('R39', B, 21.2, 6.0, 90)
put('C37', B, 17.6, 2.3, 90)
# microSD on the left edge, slot flush with x=0, + SD pull-ups and SD power switch
put('J12', B, 9.57, 23.0, 90)
for i, r in enumerate(('R32', 'R33', 'R34', 'R35', 'R36', 'R37', 'R40', 'C35')):
    put(r, B, 17.7, 15.0 + i * 1.75)
put('Q11', B, 21.4, 15.4); put('R41', B, 21.4, 18.0); put('R31', B, 21.4, 19.75); put('C36', B, 21.4, 21.5)
put('C34', B, 21.4, 23.25); put('C33', B, 25.0, 25.5)
# charger, battery wires, power-key wires
put('U11', B, 26.6, 18.0); put('R12', B, 26.6, 22.6); put('D13', B, 31.7, 15.3)
put('J11', B, 24.6, 31.0)                                 # battery wires soldered into J11 holes (no PH2.0 fitted)
put('J13', B, 34.3, 32.45)                                # power-key wires soldered into J13 holes (no header fitted)
# ESP32-S3 module, antenna to the right edge, + EN / BOOT / decoupling / test points
put('U10', B, 50.6, 23.0, 90)
put('SW15', B, 38.9, 17.9, 90); put('SW16', B, 35.2, 17.1, 90); put('R22', B, 38.9, 14.2)
put('C28', B, 38.9, 21.55); put('C26', B, 39.7, 24.85, 90); put('R21', B, 37.6, 25.0, 90); put('C27', B, 39.8, 29.25, 90)
for i, t in enumerate(('TP10', 'TP11', 'TP12', 'TP13')):
    put(t, B, 14.4 + i * 2.0, 32.6)
put('SW14', B, 32.3, 25.55)                               # DNP, bench use only

SHIFT = CHIN - 13.0
for _r, (_l, _x, _y, _a) in list(P.items()):
    if _l == B and _y > 13.0: P[_r] = (_l, _x, _y + SHIFT, _a)
for i, c in enumerate(PANEL_CAPS):
    put(c, B, 23.6 + i * 1.75, 13.6, 270 if c in ('C6', 'C8') else 90)   # C6/C8 turned: signal pad away from P1

def unplaced(): return [r for r in REFS if r not in P]

# ---------------- checking ----------------
BB = json.load(open(sys.argv[1] if len(sys.argv) > 1 else '/private/tmp/claude-501/s/194808065621/scratchpad/bbs.json'))
REFS = list(BB['out'])
THT = {'J11', 'J13', 'TP10', 'TP11', 'TP12', 'TP13'}
MIL = 0.0254

def local_box(ref):
    b = BB['bbs'][BB['out'][ref]]['bb']
    boxes = [b['pad']] + ([b['L48']] if 'L48' in b else [])
    return [min(x[0] for x in boxes) * MIL, min(x[1] for x in boxes) * MIL, max(x[2] for x in boxes) * MIL, max(x[3] for x in boxes) * MIL]

def xform(ref, lx, ly):
    layer, x, y, rot = P[ref]
    if layer == B: ly = -ly
    a = math.radians(rot)
    return x + lx * math.cos(a) - ly * math.sin(a), y + lx * math.sin(a) + ly * math.cos(a)

def box(ref):
    x0, y0, x1, y1 = local_box(ref)
    pts = [xform(ref, a, b) for a in (x0, x1) for b in (y0, y1)]
    return [min(p[0] for p in pts), min(p[1] for p in pts), max(p[0] for p in pts), max(p[1] for p in pts)]

def inside_outline(x, y, m=0.25):
    if not (m <= x <= W - m and m <= y <= H - m): return False
    for cx, cy, r in ((R_BOT, R_BOT, R_BOT), (W - R_BOT, R_BOT, R_BOT), (R_TOP, H - R_TOP, R_TOP), (W - R_TOP, H - R_TOP, R_TOP)):
        if (x - cx) * (cx - (W / 2)) > 0 and (y - cy) * (cy - (H / 2)) > 0 and math.hypot(x - cx, y - cy) > r - m: return False
    return True

def check(gap=0.2):
    errs = []
    boxes = {r: box(r) for r in P if P[r]}
    for r, b in boxes.items():
        layer = P[r][0]
        for (x, y) in ((b[0], b[1]), (b[0], b[3]), (b[2], b[1]), (b[2], b[3])):
            if r in ('J10', 'J12') and (y < 0.3 or x < 0.3): continue   # connector mouths sit on the edge
            if r == 'U10' and x > W - 0.3: continue
            if not inside_outline(x, y): errs.append(f'{r} outside outline at ({x:.2f},{y:.2f})'); break
        if layer == T and b[3] > CHIN + 0.01 and r not in THT: errs.append(f'{r} on top above the chin (y {b[3]:.2f})')
        if r != 'U10' and b[2] > ANT_X and b[3] > CHIN: errs.append(f'{r} in antenna keep-out')
    rs = list(boxes)
    for i, a in enumerate(rs):
        for b_ in rs[i + 1:]:
            la, lb = P[a][0], P[b_][0]
            if la != lb and a not in THT and b_ not in THT: continue
            A, Bx = boxes[a], boxes[b_]
            if A[0] < Bx[2] + gap and Bx[0] < A[2] + gap and A[1] < Bx[3] + gap and Bx[1] < A[3] + gap:
                errs.append(f'overlap {a} / {b_}')
    return errs, boxes

if __name__ == '__main__':
    P = {k: v for k, v in P.items() if v}
    errs, boxes = check()
    print('unplaced:', unplaced())
    for e in errs: print(e)
    json.dump({r: list(v) for r, v in P.items()}, open('pcb_place.json', 'w'), indent=0)
    print(len(P), 'placed,', len(errs), 'issues')
