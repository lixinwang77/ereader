"""step4_fix.py dump.json out.json : take the copper as it is in the EDA (after hand edits), drop every track/via that
breaks clearance (pads, holes, slot, other copper, other vias), prune dangling ends and pad-less islands; router.py
then reconnects what is missing. Parts are not moved."""
import json, sys
from shapely.geometry import LineString, Point, box
from shapely.strtree import STRtree
from shapely.ops import unary_union
from common import *
from geom import Board, LAYERS

D = json.load(open(sys.argv[1])); B = Board(D)
segs = [dict(net=l['Net'] or '', layer=l['Layer'], w=mm(l['LineWidth']), a=(mm(l['StartX']), mm(l['StartY'])), b=(mm(l['EndX']), mm(l['EndY']))) for l in D['lines'] if l['Layer'] in LAYERS]
vias = [dict(net=v['Net'] or '', x=mm(v['X']), y=mm(v['Y']), d=mm(v['Diameter']), h=mm(v['HoleDiameter'])) for v in D['vias']]
def sg(s): return (LineString([s['a'], s['b']]) if tuple(s['a']) != tuple(s['b']) else Point(s['a'])).buffer(s['w'] / 2, 8)
def vg(v): return Point(v['x'], v['y']).buffer(v['d'] / 2, 16)
TT, PAD, HOLE, SLOT_C = 0.11, 0.16, 0.3, 0.35
slot = box(*SLOT).union(unary_union([Point(*p).buffer(0.4) for p in PEGS]))
holes = [Point(p['x'], p['y']).buffer(0.3) for p in B.pads if p['hole']]   # rough: PTH/NPTH centres
# pass 1: vias vs pads/holes/slot/other vias
bad_v = set()
for i, v in enumerate(vias):
    g = vg(v)
    if g.distance(slot) < SLOT_C: bad_v.add(i); continue
    if any(p['net'] != v['net'] and g.distance(p['g']) < PAD for p in B.pads): bad_v.add(i); continue
    if any(p['hole'] and Point(p['x'], p['y']).distance(Point(v['x'], v['y'])) < v['h'] / 2 + 0.3 + 0.3 and p['net'] != v['net'] for p in B.pads): bad_v.add(i); continue
for i, v in enumerate(vias):
    for j in range(i + 1, len(vias)):
        w = vias[j]
        dd = ((v['x'] - w['x']) ** 2 + (v['y'] - w['y']) ** 2) ** .5
        if dd - v['h'] / 2 - w['h'] / 2 < 0.25 or (v['net'] != w['net'] and dd - v['d'] / 2 - w['d'] / 2 < TT):
            bad_v.add(j if j not in bad_v else i)
vias = [v for i, v in enumerate(vias) if i not in bad_v]
# pass 2: tracks vs pads/vias/slot, then track vs track (drop both)
bad_s = set()
for i, s in enumerate(segs):
    g = sg(s)
    if g.distance(slot) < SLOT_C: bad_s.add(i); continue
    if any(s['layer'] in p['layers'] and p['net'] != s['net'] and g.distance(p['g']) < PAD for p in B.pads): bad_s.add(i); continue
    if any(v['net'] != s['net'] and g.distance(vg(v)) < TT for v in vias): bad_s.add(i); continue
geo = [sg(s) for s in segs]; tree = STRtree(geo)
for i, s in enumerate(segs):
    for j in tree.query(geo[i].buffer(TT)):
        if j <= i: continue
        o = segs[j]
        if o['layer'] == s['layer'] and o['net'] != s['net'] and geo[i].distance(geo[j]) < TT: bad_s.add(i); bad_s.add(j)
keep_s = [s for i, s in enumerate(segs) if i not in bad_s]; keep_v = vias
print('dropped', len(bad_s), 'segs', len(bad_v), 'vias')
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
            if o['a'] != o['b'] and LineString([o['a'], o['b']]).distance(P) < 0.05: return True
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
json.dump({'segs': keep_s, 'vias': keep_v}, open(sys.argv[2], 'w'))
print('kept', len(keep_s), 'segments', len(keep_v), 'vias')
