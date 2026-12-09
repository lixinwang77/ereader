"""Stretch v1 tracks/vias into the v0.2 frame, drop copper that conflicts with relocated parts or the FPC slot,
prune dangling stubs, and write tracks.json (segments + vias in mm) for apply / routing."""
import json, sys
from shapely.geometry import LineString, Point, box
from shapely.strtree import STRtree
from common import *
from geom import Board, LAYERS

v1 = json.load(open(sys.argv[1])); cur = json.load(open(sys.argv[2]))
B = Board(cur)
CLR = 0.14

segs = []
for l in v1['lines']:
    a = (mm(l['StartX']), mm(l['StartY'])); b = (mm(l['EndX']), mm(l['EndY']))
    pts = [a, b]
    for yc in (Y0, Y1):                      # split at band edges so each piece maps affinely
        if (a[1] - yc) * (b[1] - yc) < 0:
            t = (yc - a[1]) / (b[1] - a[1]); pts.insert(-1, (a[0] + t * (b[0] - a[0]), yc))
    pts.sort(key=lambda p: (p[1] - a[1]) ** 2 + (p[0] - a[0]) ** 2)
    for p, q in zip(pts, pts[1:]):
        segs.append(dict(net=l['Net'] or '', layer=l['Layer'], w=mm(l['LineWidth']), a=(p[0], f(p[1])), b=(q[0], f(q[1]))))
vias = [dict(net=v['Net'] or '', x=mm(v['X']), y=f(mm(v['Y'])), d=mm(v['Diameter']), h=mm(v['HoleDiameter'])) for v in v1['vias']]
print('segments', len(segs), 'vias', len(vias))

def sg(s): return LineString([s['a'], s['b']]).buffer(s['w'] / 2, 8) if s['a'] != s['b'] else Point(s['a']).buffer(s['w'] / 2, 8)
def vg(v): return Point(v['x'], v['y']).buffer(v['d'] / 2, 16)

slot = box(*SLOT)
ZONE = box(23.0, 10.3, 45.5, 22.0)            # P1 / caps rework (bottom layer)
ZONE_ALL = box(40.9, 35.2, 42.5, 36.5)        # U10 pin 20: room for a via in the pad (all layers)
ZONE_J10 = box(30.6, 7.95, 38.2, 8.9)         # right of the USB-C pad row: room for VBUS_IN (A4B9) to escape
dropped = {'slot': 0, 'pad': 0}
keep_s = []
for s in segs:
    g = sg(s)
    if g.distance(slot) < 0.25: dropped['slot'] += 1; continue
    bad = False
    for p in B.pads:
        if s['layer'] in p['layers'] and p['net'] != s['net'] and g.distance(p['g']) < CLR: bad = True; break
    if bad: dropped['pad'] += 1; continue
    if (s['layer'] == 2 and g.intersects(ZONE)) or (s['net'] != 'EPD_SCK' and g.intersects(ZONE_ALL)) or (g.intersects(ZONE_J10)) or (s['net'] == 'VBUS_IN' and g.intersects(box(28.5, 2.0, 39.5, 9.0))): dropped['zone'] = dropped.get('zone', 0) + 1; continue
    keep_s.append(s)
keep_v = []
for v in vias:
    g = vg(v)
    if g.distance(slot) < 0.25: dropped['slot'] += 1; continue
    if any(g.distance(p['g']) < CLR and p['net'] != v['net'] for p in B.pads): dropped['pad'] += 1; continue
    if g.intersects(ZONE) or g.intersects(ZONE_J10) or (v['net'] == 'VBUS_IN' and g.intersects(box(28.5, 2.0, 39.5, 9.0))): dropped['zone'] = dropped.get('zone', 0) + 1; continue
    keep_v.append(v)
print('dropped', dropped)

# prune dangling ends
E = 0.02
def near(p, q): return abs(p[0] - q[0]) < E and abs(p[1] - q[1]) < E
changed = True
while changed:
    changed = False
    lines_by = {}
    for i, s in enumerate(keep_s): lines_by.setdefault((s['layer'], s['net']), []).append(i)
    def anchored(pt, s, i):
        P = Point(pt)
        for p in B.pads:
            if s['layer'] in p['layers'] and p['net'] == s['net'] and p['g'].distance(P) < s['w'] / 2 - 0.01: return True
        for v in keep_v:
            if v['net'] == s['net'] and Point(v['x'], v['y']).distance(P) < v['d'] / 2 + s['w'] / 2 - 0.01: return True
        for j in lines_by[(s['layer'], s['net'])]:
            if j == i: continue
            o = keep_s[j]
            if near(pt, o['a']) or near(pt, o['b']): return True
            if o['a'] != o['b'] and LineString([o['a'], o['b']]).distance(P) < 0.05 and not (near(s['a'], o['a']) or near(s['a'], o['b']) or near(s['b'], o['a']) or near(s['b'], o['b'])): return True
        return False
    nk = [s for i, s in enumerate(keep_s) if anchored(s['a'], s, i) and anchored(s['b'], s, i)]
    def vlinks(v):
        n = 0
        for s in nk:
            if s['net'] != v['net']: continue
            for pt in (s['a'], s['b']):
                if (v['x'] - pt[0]) ** 2 + (v['y'] - pt[1]) ** 2 < (v['d'] / 2) ** 2: n += 1
        inpad = any(p['net'] == v['net'] and p['g'].distance(Point(v['x'], v['y'])) < E for p in B.pads)
        return n + (1 if inpad else 0)
    nv = [v for v in keep_v if v['net'] == 'GND' or vlinks(v) >= 2]
    if len(nk) != len(keep_s) or len(nv) != len(keep_v): changed = True
    print('prune pass', len(keep_s) - len(nk), 'segs', len(keep_v) - len(nv), 'vias')
    keep_s, keep_v = nk, nv
from conn import islands
isl = islands(B.pads, keep_s, keep_v); dead_s, dead_v = set(), set()
for net, groups in isl.items():
    for g in groups:
        if not any(t == 'P' for t, i in g) and not (net == 'GND' and any(t == 'V' for t, i in g)):
            dead_s |= {i for t, i in g if t == 'S'}; dead_v |= {i for t, i in g if t == 'V'}
print('orphan islands removed', len(dead_s), 'segs', len(dead_v), 'vias')
keep_s = [s for i, s in enumerate(keep_s) if i not in dead_s]; keep_v = [v for i, v in enumerate(keep_v) if i not in dead_v]
SEED = [  # USB-C / slot squeeze (pad row top y 7.94, slot from y 9.0)
    dict(net='USB_DP', layer=2, w=0.2, a=(32.75, 7.6), b=(32.75, 8.4)),     # B6 + A6 joined above the pad row, via at the left end
    dict(net='USB_DP', layer=2, w=0.2, a=(33.75, 7.6), b=(33.75, 8.4)),
    dict(net='USB_DP', layer=2, w=0.2, a=(32.25, 8.4), b=(33.75, 8.4)),
    dict(net='VBUS_IN', layer=2, w=0.4, a=(35.9, 7.4), b=(35.9, 8.35)),     # A4B9 up and right to its own via
    dict(net='VBUS_IN', layer=2, w=0.4, a=(35.9, 8.35), b=(37.7, 8.35)),
    dict(net='GND', layer=2, w=0.3, a=(36.7, 7.4), b=(38.3, 7.4)),          # A1B12 to the shell pad
]
SEEDV = [dict(net='USB_DP', x=32.25, y=8.4, d=0.6, h=0.3), dict(net='VBUS_IN', x=37.7, y=8.35, d=0.6, h=0.3)]
from shapely.ops import unary_union
_sg = unary_union([LineString([s['a'], s['b']]).buffer(s['w'] / 2 + 0.16) for s in SEED] + [Point(v['x'], v['y']).buffer(v['d'] / 2 + 0.16) for v in SEEDV])
keep_s = [s for s in keep_s if s['layer'] != 2 or not LineString([s['a'], s['b']]).buffer(s['w'] / 2).intersects(_sg)]
keep_v = [v for v in keep_v if not Point(v['x'], v['y']).buffer(v['d'] / 2).intersects(_sg)]
keep_s += SEED; keep_v += SEEDV
json.dump({'segs': keep_s, 'vias': keep_v}, open('tracks.json', 'w'))
print('kept', len(keep_s), 'segments', len(keep_v), 'vias')
