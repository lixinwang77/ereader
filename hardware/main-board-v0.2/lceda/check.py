"""check.py dump.json tracks.json : own clearance check (different nets, same layer) + outline/slot"""
import json, sys
from shapely.geometry import Point, LineString, box
from shapely.strtree import STRtree
from common import *
from geom import Board
B = Board(json.load(open(sys.argv[1]))); T = json.load(open(sys.argv[2]))
LIM = float(sys.argv[3]) if len(sys.argv) > 3 else 0.1
objs = []
for p in B.pads:
    for L in p['layers']: objs.append((L, p['net'] or '#' + str(id(p)), p['g'], 'pad ' + str(p['ref']) + '.' + p['num']))
for i, s in enumerate(T['segs']):
    g = (LineString([s['a'], s['b']]) if tuple(s['a']) != tuple(s['b']) else Point(s['a'])).buffer(s['w'] / 2, 8)
    objs.append((s['layer'], s['net'], g, f"seg{i}"))
for i, v in enumerate(T['vias']):
    g = Point(v['x'], v['y']).buffer(v['d'] / 2, 16)
    for L in (1, 15, 16, 2): objs.append((L, v['net'], g, f"via{i}"))
tree = STRtree([o[2] for o in objs]); bad = []
for i, (L, n, g, name) in enumerate(objs):
    for j in tree.query(g.buffer(LIM)):
        if j <= i: continue
        L2, n2, g2, name2 = objs[j]
        if L2 != L or n2 == n: continue
        d = g.distance(g2)
        if d < LIM: bad.append((round(d, 3), L, n, name, n2, name2, [round(c, 2) for c in g.intersection(g2.buffer(LIM)).centroid.coords[0]] if d < LIM else None))
for b in sorted(bad)[:40]: print(b)
print(len(bad), 'violations <', LIM)
