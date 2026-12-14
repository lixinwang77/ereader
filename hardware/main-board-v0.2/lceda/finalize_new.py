import json, sys
sys.path.insert(0, '/Users/wlx/Projects/ereader/hardware/main-board-v0.2/lceda')
from shapely.geometry import Point
from common import mm
from geom import Board, LAYERS
D = json.load(open(sys.argv[1])); B = Board(D); T = json.load(open(sys.argv[2]))
r = lambda v: round(v, 3)
def ks(net, layer, a, b, w):
    p, q = (r(a[0]), r(a[1])), (r(b[0]), r(b[1])); return (net, layer, min(p, q), max(p, q), r(w))
old = {ks(l['Net'] or '', l['Layer'], (mm(l['StartX']), mm(l['StartY'])), (mm(l['EndX']), mm(l['EndY'])), mm(l['LineWidth'])) for l in D['lines'] if l['Layer'] in LAYERS}
oldv = {(r(mm(v['X'])), r(mm(v['Y']))) for v in D['vias']}
MINW = {n: 0.4 for n in ('VBUS', 'VBUS_IN', 'VSYS', 'VBAT')} | {'+3V3': 0.3, 'EPD_3V3': 0.25, 'SD_3V3': 0.25, 'GND': 0.25}
new = [s for s in T['segs'] if ks(s['net'], s['layer'], s['a'], s['b'], s['w']) not in old]
add = 0
for s in new:
    if s['w'] < MINW.get(s['net'], 0) - 1e-6: s['w'] = MINW[s['net']]
for s in list(new):
    for pt in (s['a'], s['b']):
        P = Point(pt)
        for p in B.pads:
            if p['net'] != s['net'] or s['layer'] not in p['layers']: continue
            if p['g'].distance(P) < s['w'] / 2 and p['g'].exterior.distance(P) < 0.05:
                c = p['g'].centroid; x0, y0, x1, y1 = p['g'].bounds
                w = max(min(s['w'], x1 - x0, y1 - y0), MINW.get(s['net'], 0.2))
                T['segs'].append(dict(net=s['net'], layer=s['layer'], w=w, a=tuple(pt), b=(round(c.x, 4), round(c.y, 4)))); add += 1
                break
for v in T['vias']:
    if (r(v['x']), r(v['y'])) not in oldv and v['d'] < 0.51: v['d'] = 0.51
json.dump(T, open(sys.argv[3], 'w')); print('new segs', len(new), 'stubs', add)
