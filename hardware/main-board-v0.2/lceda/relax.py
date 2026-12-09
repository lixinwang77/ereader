"""relax.py dump.json out.json : spread crowded back-side passives so neighbouring parts keep >= GAP between pad extents.
Movable: 2-3 pin passives / diodes / transistors on the back; ICs, connectors, P1, keys stay put.
Writes {designator: [dx, dy]} in mm (rounded to 0.05)."""
import json, sys, math
from collections import defaultdict
from shapely.geometry import box, Point
from common import *
from geom import Board

GAP = float(sys.argv[3]) if len(sys.argv) > 3 else 0.8
D = json.load(open(sys.argv[1])); B = Board(D)
layer = {c['Designator']: c['Layer'] for c in D['comps']}
ext = defaultdict(list)
for p in B.pads:
    if p['ref']: ext[p['ref']].append(p['g'].bounds)
rect = {}
for r, bs in ext.items():
    rect[r] = [min(b[0] for b in bs), min(b[1] for b in bs), max(b[2] for b in bs), max(b[3] for b in bs)]
free_pads = [p['g'].bounds for p in B.pads if not p['ref']]           # EN / BOOT pads
FIXED_PREFIX = ('U', 'J', 'P', 'SW', 'TP', 'MH')
KEEP = set(sys.argv[4].split(',')) if len(sys.argv) > 4 else set()
mov = [r for r in rect if layer[r] == 2 and not r.startswith(FIXED_PREFIX) and len(ext[r]) <= 6 and r not in KEEP]
fixed = [r for r in rect if layer[r] == 2 and r not in mov]
# forbidden areas on the back (mm boxes): FPC path from the slot to P1, slot, antenna, board edge band, mounting holes
FORBID = [(22.0, 8.6, 44.8, 12.9), (59.4, 25.2, W, H)]
HOLES = [(2.4, 9.2), (64.8, 9.0), (23.6, 2.4)]
EDGE = 0.6
pos = {r: [0.0, 0.0] for r in mov}

def R(r):
    x0, y0, x1, y1 = rect[r]; d = pos.get(r, (0, 0))
    return x0 + d[0], y0 + d[1], x1 + d[0], y1 + d[1]

def push(a, b):
    """minimal translation of box a out of box b (both already inflated): returns (dx, dy) or None"""
    ox = min(a[2], b[2]) - max(a[0], b[0]); oy = min(a[3], b[3]) - max(a[1], b[1])
    if ox <= 0 or oy <= 0: return None
    ca = ((a[0] + a[2]) / 2, (a[1] + a[3]) / 2); cb = ((b[0] + b[2]) / 2, (b[1] + b[3]) / 2)
    if ox < oy: return ((ox if ca[0] >= cb[0] else -ox), 0.0)
    return (0.0, (oy if ca[1] >= cb[1] else -oy))

g2 = GAP / 2
def infl(b, m): return (b[0] - m, b[1] - m, b[2] + m, b[3] + m)
for it in range(4000):
    moved = 0.0
    force = {r: [0.0, 0.0] for r in mov}
    for i, a in enumerate(mov):
        A = infl(R(a), g2)
        for b in mov[i + 1:]:
            t = push(A, infl(R(b), g2))
            if t: force[a][0] += t[0] / 2; force[a][1] += t[1] / 2; force[b][0] -= t[0] / 2; force[b][1] -= t[1] / 2
        for b in fixed:
            t = push(A, infl(rect[b], g2))
            if t: force[a][0] += t[0]; force[a][1] += t[1]
        for fb in free_pads + FORBID:
            t = push(A, infl(fb, g2))
            if t: force[a][0] += t[0]; force[a][1] += t[1]
        for hx, hy in HOLES:
            t = push(A, (hx - 2.2, hy - 2.2, hx + 2.2, hy + 2.2))
            if t: force[a][0] += t[0]; force[a][1] += t[1]
        x0, y0, x1, y1 = R(a)
        if x0 < EDGE: force[a][0] += EDGE - x0
        if x1 > W - EDGE: force[a][0] -= x1 - (W - EDGE)
        if y0 < EDGE: force[a][1] += EDGE - y0
        if y1 > H - EDGE: force[a][1] -= y1 - (H - EDGE)
    for r in mov:
        fx, fy = force[r]
        if fx == 0 and fy == 0:            # settle back toward the original spot when free
            fx, fy = -pos[r][0] * 0.02, -pos[r][1] * 0.02
        pos[r][0] += fx * 0.5; pos[r][1] += fy * 0.5
        moved = max(moved, abs(fx), abs(fy))
    if moved < 1e-3 and it > 50: break
print('iterations', it)
out = {r: [round(d[0] / 0.05) * 0.05, round(d[1] / 0.05) * 0.05] for r, d in pos.items() if abs(d[0]) > 0.02 or abs(d[1]) > 0.02}
for r, d in sorted(out.items(), key=lambda kv: -math.hypot(*kv[1])): print(r, d)
# report remaining tight pairs
bad = []
for i, a in enumerate(mov):
    for b in mov[i + 1:] + fixed:
        A = box(*[v + (out.get(a, (0, 0))[k % 2]) for k, v in enumerate(rect[a])]); Bb = box(*[v + (out.get(b, (0, 0))[k % 2]) for k, v in enumerate(rect[b])])
        if A.distance(Bb) < GAP - 0.06: bad.append((a, b, round(A.distance(Bb), 2)))
print('tight pairs', bad)
json.dump(out, open(sys.argv[2], 'w'))
