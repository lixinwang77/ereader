"""render.py dump.json tracks.json out.png [x0 y0 x1 y1] : top/inner2/bottom copper views (front view, mm grid)"""
import json, sys
from PIL import Image, ImageDraw
from shapely.geometry import Point, LineString, box
from common import *
from geom import Board
S = 20
dump = json.load(open(sys.argv[1])); T = json.load(open(sys.argv[2])); out = sys.argv[3]
win = list(map(float, sys.argv[4:8])) if len(sys.argv) > 7 else [0, 0, W, H]
B = Board(dump)
hl = set(sys.argv[8].split(',')) if len(sys.argv) > 8 else set()
ww, hh = int((win[2] - win[0]) * S), int((win[3] - win[1]) * S)
COL = {1: (220, 60, 60), 15: (90, 160, 90), 16: (200, 140, 40), 2: (60, 90, 230)}
panels = []
for L in (1, 16, 2):
    im = Image.new('RGB', (ww, hh), (25, 25, 25)); d = ImageDraw.Draw(im)
    tr = lambda x, y: ((x - win[0]) * S, (win[3] - y) * S)
    def poly(g, fill):
        for p in ([g] if g.geom_type == 'Polygon' else g.geoms): d.polygon([tr(*c) for c in p.exterior.coords], fill=fill)
    for x in range(int(win[0]), int(win[2]) + 1):
        d.line([tr(x, win[1]), tr(x, win[3])], fill=(45, 45, 45) if x % 5 else (70, 70, 70))
    for y in range(int(win[1]), int(win[3]) + 1):
        d.line([tr(win[0], y), tr(win[2], y)], fill=(45, 45, 45) if y % 5 else (70, 70, 70))
    poly(box(*SLOT), (120, 120, 120))
    for p in B.pads:
        if L in p['layers']: poly(p['g'], (240, 240, 0) if p['net'] in hl else (150, 150, 150))
    for s in T['segs']:
        if s['layer'] == L:
            g = LineString([s['a'], s['b']]).buffer(s['w'] / 2) if s['a'] != s['b'] else Point(s['a']).buffer(s['w'] / 2)
            poly(g, (255, 255, 0) if s['net'] in hl else COL[L])
    for v in T['vias']:
        poly(Point(v['x'], v['y']).buffer(v['d'] / 2), (255, 255, 0) if v['net'] in hl else (230, 230, 230))
    d.text((5, 5), {1: 'TOP', 16: 'INNER2', 2: 'BOTTOM'}[L], fill=(255, 255, 255))
    panels.append(im)
full = Image.new('RGB', (ww * 3 + 20, hh), (0, 0, 0))
for i, im in enumerate(panels): full.paste(im, (i * (ww + 10), 0))
full.save(out)
