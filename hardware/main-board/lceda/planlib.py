# Plan builder + connectivity checker for the 嘉立创EDA schematic.
# Units are EasyEDA schematic units (10 mil), y axis points up.
import json, os
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
PINS = json.load(open(os.path.join(HERE, 'pins.json')))
DEVS = json.load(open(os.path.join(HERE, 'devices.json')))

DIRS = {'L': (-1, 0), 'R': (1, 0), 'U': (0, 1), 'D': (0, -1)}
GND_ROT = {'D': 0, 'L': 90, 'U': 180, 'R': 270}
PWR_ROT = {'U': 0, 'R': 90, 'D': 180, 'L': 270}


def xform(px, py, rot, mirror):
    if mirror:
        px = -px
    for _ in range((rot // 90) % 4):
        px, py = py, -px
    return px, py


class Plan:
    def __init__(self):
        self.comps = {}      # ref -> dict
        self.wires = []      # list of polylines [(x,y),...]
        self.flags = []      # (kind, net, x, y, rot)
        self.labels = []     # (x, y, net)
        self.texts = []      # (x, y, text, size)
        self.rects = []      # (x0, y0, x1, y1)
        self.props = {}      # ref -> extra component properties (modify)

    # ---- components ----
    def comp(self, ref, dev, x, y, rot=0, mirror=False, nets=None, value=None):
        assert ref not in self.comps, ref
        pins = {}
        for num, name, px, py, prot, plen in PINS[dev]:
            dx, dy = xform(px, py, rot, mirror)
            pins[num] = (x + dx, y + dy)
        self.comps[ref] = dict(ref=ref, dev=dev, x=x, y=y, rot=rot, mirror=mirror,
                               nets=dict(nets or {}), pins=pins, value=value)
        return ref

    def pin(self, ref, num):
        return self.comps[ref]['pins'][str(num)]

    # ---- wires ----
    def wire(self, *pts):
        pts = [tuple(p) for p in pts]
        for a, b in zip(pts, pts[1:]):
            assert a[0] == b[0] or a[1] == b[1], ('diagonal wire', a, b)
        self.wires.append(pts)
        return pts[-1]

    def go(self, p, d, n):
        dx, dy = DIRS[d]
        return (p[0] + dx * n, p[1] + dy * n)

    def gnd(self, p, d='D', n=10):
        e = self.go(p, d, n) if n else p
        if n:
            self.wire(p, e)
        self.flags.append(('Ground', 'GND', e[0], e[1], GND_ROT[d]))
        return e

    def pwr(self, p, net, d='U', n=10):
        e = self.go(p, d, n) if n else p
        if n:
            self.wire(p, e)
        self.flags.append(('Power', net, e[0], e[1], PWR_ROT[d]))
        return e

    def label(self, p, net, d='R', n=40):
        e = self.go(p, d, n) if n else p
        if n:
            self.wire(p, e)
        self.labels.append((e[0], e[1], net))
        return e

    def text(self, x, y, s, size=None):
        self.texts.append((x, y, s, size))

    def rect(self, x0, y0, x1, y1, title=None):
        self.rects.append((x0, y0, x1, y1))
        if title:
            self.text(x0 + 10, y1 - 25, title, 14)

    # ---- geometry post-processing ----
    def segments(self):
        segs = []
        for w in self.wires:
            for a, b in zip(w, w[1:]):
                if a != b:
                    segs.append((a, b))
        # split at every wire endpoint / label / flag point lying strictly inside a segment
        pts = set()
        for a, b in segs:
            pts.add(a); pts.add(b)
        for x, y, _ in self.labels:
            pts.add((x, y))
        for _, _, x, y, _ in self.flags:
            pts.add((x, y))
        out = []
        for a, b in segs:
            inner = [p for p in pts if on_inner(p, a, b)]
            chain = sorted([a, b] + inner, key=lambda p: (p[0] - a[0]) ** 2 + (p[1] - a[1]) ** 2)
            out += list(zip(chain, chain[1:]))
        return out

    # ---- connectivity check ----
    def check(self):
        segs = self.segments()
        errors = []
        parent = {}

        def f(p):
            parent.setdefault(p, p)
            while parent[p] != p:
                parent[p] = parent[parent[p]]
                p = parent[p]
            return p

        def u(a, b):
            parent[f(a)] = f(b)

        for a, b in segs:
            u(a, b)
        endpoints = set(p for s in segs for p in s)
        pinpts = {}
        for c in self.comps.values():
            for num, p in c['pins'].items():
                if p in pinpts:
                    errors.append(f'pins overlap: {pinpts[p]} and {c["ref"]}.{num} at {p}')
                pinpts[p] = f'{c["ref"]}.{num}'
                f(p)
        # pins lying inside a wire segment (not at an end) => EDA will not connect them
        for p, name in pinpts.items():
            for a, b in segs:
                if on_inner(p, a, b):
                    errors.append(f'pin {name} {p} touches the middle of wire {a}-{b}')
        names = defaultdict(set)
        for kind, net, x, y, _ in self.flags:
            if (x, y) not in endpoints and (x, y) not in pinpts:
                errors.append(f'flag {net} at {(x, y)} not on a wire end or pin')
            names[f((x, y))].add(net)
        for x, y, net in self.labels:
            if (x, y) not in endpoints:
                errors.append(f'label {net} at {(x, y)} not on a wire end')
            names[f((x, y))].add(net)
        # group pins
        groups = defaultdict(list)
        for p, name in pinpts.items():
            groups[f(p)].append(name)
        # nets by name across groups (labels/flags with the same name join)
        name_groups = defaultdict(set)
        for g, ns in names.items():
            if len(ns) > 1:
                errors.append(f'group has several names {ns}')
            for n in ns:
                name_groups[n].add(g)
        actual = {}   # pin -> net id
        gid_of = {}
        for g in set(f(p) for p in list(parent)):
            ns = names.get(g)
            gid_of[g] = ('N:' + sorted(ns)[0]) if ns else ('G:%s,%s' % g)
        for p, name in pinpts.items():
            actual[name] = gid_of[f(p)]
        # dangling wire ends (endpoint touching nothing else)
        deg = defaultdict(int)
        for a, b in segs:
            deg[a] += 1; deg[b] += 1
        lblpts = set((x, y) for x, y, _ in self.labels) | set((x, y) for _, _, x, y, _ in self.flags)
        for p, d in deg.items():
            if d == 1 and p not in pinpts and p not in lblpts:
                errors.append(f'dangling wire end at {p}')
        # expected
        exp = {}
        for c in self.comps.values():
            for num, net in c['nets'].items():
                assert num in c['pins'], (c['ref'], num, list(c['pins']))
                exp[f'{c["ref"]}.{num}'] = net
        by_exp = defaultdict(set)
        for pn, net in exp.items():
            if net != 'NC':
                by_exp[net].add(pn)
        by_act = defaultdict(set)
        for pn, gid in actual.items():
            by_act[gid].add(pn)
        for net, pset in by_exp.items():
            gids = set(actual[p] for p in pset)
            if len(gids) != 1:
                errors.append(f'net {net} split into {[sorted(by_act[g] & pset) for g in gids]}')
                continue
            gid = gids.pop()
            extra = by_act[gid] - pset
            if extra:
                errors.append(f'net {net} also contains {sorted(extra)}')
            if gid.startswith('N:') and gid[2:] != net:
                errors.append(f'net {net} is named {gid[2:]} in the drawing')
        for pn, gid in actual.items():
            if exp.get(pn, 'NC') == 'NC' and len(by_act[gid]) > 1:
                errors.append(f'NC pin {pn} is connected to {sorted(by_act[gid])}')
            if exp.get(pn, 'NC') == 'NC' and gid.startswith('N:'):
                errors.append(f'NC pin {pn} is on net {gid}')
        for pn in exp:
            if exp[pn] != 'NC' and len(by_exp[exp[pn]]) == 1 and not actual[pn].startswith('N:'):
                errors.append(f'single-pin net {exp[pn]} at {pn} has no label')
        return errors, segs


def on_inner(p, a, b):
    (x, y), (x1, y1), (x2, y2) = p, a, b
    if p == a or p == b:
        return False
    if x1 == x2 == x:
        return min(y1, y2) < y < max(y1, y2)
    if y1 == y2 == y:
        return min(x1, x2) < x < max(x1, x2)
    return False
