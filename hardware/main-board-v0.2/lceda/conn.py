"""Connectivity: union-find over pads, segments and vias per net; GND vias/THT pads joined through the inner-1 plane."""
import collections
from shapely.geometry import Point, LineString
E = 0.02

class UF:
    def __init__(s): s.p = {}
    def f(s, a):
        s.p.setdefault(a, a)
        while s.p[a] != a: s.p[a] = s.p[s.p[a]]; a = s.p[a]
        return a
    def u(s, a, b): s.p[s.f(a)] = s.f(b)

def islands(pads, segs, vias):
    """returns {net: [ [items...], ... ]} where items are ('P',i) / ('S',i) / ('V',i)"""
    uf = UF()
    by = collections.defaultdict(list)
    for i, p in enumerate(pads):
        if p['net']: by[p['net']].append(('P', i))
    for i, s in enumerate(segs): by[s['net']].append(('S', i))
    for i, v in enumerate(vias): by[v['net']].append(('V', i))
    out = {}
    for net, items in by.items():
        if not net: continue
        for it in items: uf.f(it)
        sg = [(it, LineString([segs[it[1]]['a'], segs[it[1]]['b']]) if segs[it[1]]['a'] != segs[it[1]]['b'] else Point(segs[it[1]]['a'])) for it in items if it[0] == 'S']
        pd = [it for it in items if it[0] == 'P']; vs = [it for it in items if it[0] == 'V']
        for it, g in sg:
            s = segs[it[1]]
            for jt in pd:
                p = pads[jt[1]]
                if s['layer'] in p['layers'] and p['g'].distance(g) < s['w'] / 2 - 0.01: uf.u(it, jt)
            for jt in vs:
                v = vias[jt[1]]
                if g.distance(Point(v['x'], v['y'])) < v['d'] / 2 + s['w'] / 2 - 0.01: uf.u(it, jt)
            for jt, h in sg:
                if jt <= it: continue
                if segs[jt[1]]['layer'] != s['layer']: continue
                if g.distance(h) < (s['w'] + segs[jt[1]]['w']) / 2 - 0.01: uf.u(it, jt)
        for it in vs:
            v = vias[it[1]]
            for jt in pd:
                if pads[jt[1]]['g'].distance(Point(v['x'], v['y'])) < v['d'] / 2 - 0.01 and (len(pads[jt[1]]['layers']) > 1 or True): uf.u(it, jt)
        if net == 'GND':                      # inner-1 plane
            anchor = None
            for it in vs + [jt for jt in pd if len(pads[jt[1]]['layers']) > 1]:
                if anchor is None: anchor = it
                else: uf.u(it, anchor)
        grp = collections.defaultdict(list)
        for it in items: grp[uf.f(it)].append(it)
        out[net] = list(grp.values())
    return out
