"""step3_rework.py before.json after.json moved.json out.json
Start from the copper in the EDA (before.json dump), drop tracks/vias that touched pads of moved parts or now clash with
new pad positions, prune dangling stubs and pad-less islands, write tracks for router.py."""
import json, sys
from shapely.geometry import LineString, Point
from common import *
from geom import Board

before = json.load(open(sys.argv[1])); after = json.load(open(sys.argv[2])); moved = set(json.load(open(sys.argv[3])))
B0, B1 = Board(before), Board(after)
segs = [dict(net=l['Net'] or '', layer=l['Layer'], w=mm(l['LineWidth']), a=(mm(l['StartX']), mm(l['StartY'])), b=(mm(l['EndX']), mm(l['EndY']))) for l in before['lines']]
vias = [dict(net=v['Net'] or '', x=mm(v['X']), y=mm(v['Y']), d=mm(v['Diameter']), h=mm(v['HoleDiameter'])) for v in before['vias']]
def sg(s): return LineString([s['a'], s['b']]).buffer(s['w'] / 2, 8) if s['a'] != s['b'] else Point(s['a']).buffer(s['w'] / 2, 8)
def vg(v): return Point(v['x'], v['y']).buffer(v['d'] / 2, 16)
old = [p for p in B0.pads if p['ref'] in moved]
CLR = 0.14
keep_s, keep_v, dropped = [], [], {'old': 0, 'clash': 0}
for s in segs:
    g = sg(s)
    if any(s['layer'] in p['layers'] and g.intersects(p['g']) for p in old): dropped['old'] += 1; continue
    if any(s['layer'] in p['layers'] and p['net'] != s['net'] and g.distance(p['g']) < CLR for p in B1.pads): dropped['clash'] += 1; continue
    keep_s.append(s)
for v in vias:
    g = vg(v)
    if any(g.intersects(p['g']) for p in old): dropped['old'] += 1; continue
    if any(p['net'] != v['net'] and g.distance(p['g']) < CLR for p in B1.pads): dropped['clash'] += 1; continue
    keep_v.append(v)
print('dropped', dropped)
B = B1
E = 0.02
def near(p, q): return abs(p[0] - q[0]) < E and abs(p[1] - q[1]) < E
changed = True
while changed:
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
        return n + (1 if any(p['net'] == v['net'] and p['g'].distance(Point(v['x'], v['y'])) < E for p in B.pads) else 0)
    nv = [v for v in keep_v if v['net'] == 'GND' or vlinks(v) >= 2]
    changed = len(nk) != len(keep_s) or len(nv) != len(keep_v)
    keep_s, keep_v = nk, nv
from conn import islands
isl = islands(B.pads, keep_s, keep_v); ds, dv = set(), set()
for net, groups in isl.items():
    for g in groups:
        if not any(t == 'P' for t, i in g) and not (net == 'GND' and any(t == 'V' for t, i in g)):
            ds |= {i for t, i in g if t == 'S'}; dv |= {i for t, i in g if t == 'V'}
keep_s = [s for i, s in enumerate(keep_s) if i not in ds]; keep_v = [v for i, v in enumerate(keep_v) if i not in dv]
json.dump({'segs': keep_s, 'vias': keep_v}, open(sys.argv[4], 'w'))
print('kept', len(keep_s), 'segments', len(keep_v), 'vias')
