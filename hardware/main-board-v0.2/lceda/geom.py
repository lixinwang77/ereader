"""Geometry model of the EDA PCB dump (mm): pads, segments, vias as shapely shapes."""
import json, math
from shapely.geometry import Point, LineString, Polygon, box
from shapely import affinity
from common import MIL, mm
LAYERS = (1, 15, 16, 2)            # top, inner1 (GND plane), inner2, bottom

def pad_shape(p):
    s = p['Pad']; x, y = mm(p['X']), mm(p['Y'])
    if s[0] == 'ELLIPSE':
        d = mm(max(s[1], s[2])); return Point(x, y).buffer(d / 2, 32)
    w, h = mm(s[1]), mm(s[2])
    if s[0] == 'OVAL':
        r = min(w, h) / 2
        if w >= h: g = LineString([(x - w / 2 + r, y), (x + w / 2 - r, y)]).buffer(r, 16)
        else: g = LineString([(x, y - h / 2 + r), (x, y + h / 2 - r)]).buffer(r, 16)
    elif s[0] == 'RECT':
        g = box(x - w / 2, y - h / 2, x + w / 2, y + h / 2)
    else:
        raise ValueError(s)
    return affinity.rotate(g, p['Rotation'] or 0, origin=(x, y))

def pad_layers(p):
    return set(LAYERS) if p['Layer'] == 12 else {p['Layer']}

class Board:
    def __init__(self, dump):
        self.d = dump
        cid = {c['PrimitiveId']: c['Designator'] for c in dump['comps']}
        self.pads = []
        for p in dump['pads']:
            ref = next((v for k, v in cid.items() if p['PrimitiveId'].startswith(k)), None)
            self.pads.append(dict(ref=ref, num=p['PadNumber'], net=p['Net'] or '', layers=pad_layers(p), g=pad_shape(p),
                                  x=mm(p['X']), y=mm(p['Y']), hole=p['Hole']))
