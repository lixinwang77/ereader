"""finalize.py dump.json routed.json final.json : endpoints that only touch a pad edge get a short stub to the pad centre; via >= 0.5 mm"""
import json, sys
from shapely.geometry import Point
from geom import Board
B = Board(json.load(open(sys.argv[1]))); T = json.load(open(sys.argv[2]))
add = 0
MINW = {n: 0.4 for n in ('VBUS', 'VBUS_IN', 'VSYS', 'VBAT')} | {'+3V3': 0.3, 'EPD_3V3': 0.25, 'SD_3V3': 0.25, 'GND': 0.25}
for s in list(T['segs']):
    for pt in (s['a'], s['b']):
        P = Point(pt)
        for p in B.pads:
            if p['net'] != s['net'] or s['layer'] not in p['layers']: continue
            d = p['g'].distance(P)
            if d < s['w'] / 2 and p['g'].exterior.distance(P) < 0.05:
                c = p['g'].centroid; x0, y0, x1, y1 = p['g'].bounds
                w = max(min(s['w'], x1 - x0, y1 - y0), MINW.get(s['net'], 0.2))
                T['segs'].append(dict(net=s['net'], layer=s['layer'], w=w, a=tuple(pt), b=(round(c.x, 4), round(c.y, 4)))); add += 1
                break
# power nets: bring router fallback widths up to the class minimum
for s in T['segs']:
    if s['w'] < MINW.get(s['net'], 0) - 1e-6: s['w'] = MINW[s['net']]
# drop copper islands that touch no pad (non-GND)
from conn import islands
isl = islands(B.pads, T['segs'], T['vias'])
ds, dv = set(), set()
for net, groups in isl.items():
    if net == 'GND': continue
    for g in groups:
        if not any(t == 'P' for t, i in g):
            ds |= {i for t, i in g if t == 'S'}; dv |= {i for t, i in g if t == 'V'}
T['segs'] = [s for i, s in enumerate(T['segs']) if i not in ds]; T['vias'] = [v for i, v in enumerate(T['vias']) if i not in dv]
print('padless islands removed', len(ds), 'segs', len(dv), 'vias')
for v in T['vias']:
    if v['d'] < 0.51: v['d'] = 0.51
json.dump(T, open(sys.argv[3], 'w'))
print('stubs to pad centre', add)
