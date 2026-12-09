"""Grid router for the v0.2 main board.

Reads the EDA dump (pads) and tracks.json (segments + vias, mm), finds nets that are split into islands,
and joins them with an A* search on a 0.05 mm grid over the top / inner-2 / bottom layers
(inner 1 is the GND plane: only GND vias touch it). GND islands are finished with a via drop to the plane.

python3 router.py dump.json tracks.json [out.json]
"""
import json, sys, math, heapq, time, collections
import numpy as np
from PIL import Image, ImageDraw
from shapely.geometry import Point, LineString, box, Polygon
from shapely.ops import unary_union
from common import *
from geom import Board
from conn import islands

G = 0.05
NX, NY = int(round(W / G)) + 1, int(round(H / G)) + 1
RL = (1, 16, 2)                 # routing layers
ALL = (1, 15, 16, 2)
CLR = 0.16
VIA_D, VIA_H = 0.6, 0.3
VIA_COST = 60                   # in grid steps (3 mm)
WIDTH = {'VBUS': 0.6, 'VBAT': 0.6, 'VSYS': 0.5, 'VBUS_IN': 0.45, 'USB_DP': 0.3, 'USB_DN': 0.3,
         '+3V3': 0.4, 'EPD_3V3': 0.3, 'GND': 0.3}
def width(net): return WIDTH.get(net, 0.2)

def outline_poly():
    rb, rt = 4.5, 1.0
    g = box(0, 0, W, H)
    for cx, cy, r in ((rb, rb, rb), (W - rb, rb, rb), (rt, H - rt, rt), (W - rt, H - rt, rt)):
        corner = box(cx - r if cx < W / 2 else cx, cy - r if cy < H / 2 else cy, cx if cx < W / 2 else cx + r, cy if cy < H / 2 else cy + r)
        g = g.difference(corner.difference(Point(cx, cy).buffer(r, 64)))
    return g

def raster(shapes, value=1, arr=None, dtype=np.uint8):
    """cells whose centre (i*G, j*G) lies inside a shape"""
    img = Image.new('I', (NX, NY), 0) if arr is None else None
    d = ImageDraw.Draw(img)
    for g in shapes:
        polys = [g] if g.geom_type == 'Polygon' else list(g.geoms)
        for p in polys:
            pts = [(x / G + 0.5, y / G + 0.5) for x, y in p.exterior.coords]
            if len(pts) >= 3: d.polygon(pts, fill=value)
            for hole in p.interiors:
                d.polygon([(x / G + 0.5, y / G + 0.5) for x, y in hole.coords], fill=0)
    return np.array(img, dtype=np.int32).T          # [x, y]

def disk(r):
    return [(dx, dy) for dx in range(-r, r + 1) for dy in range(-r, r + 1) if dx * dx + dy * dy <= r * r]

def dilate(mask, r):
    out = mask.copy()
    for dx, dy in disk(r):
        if dx == 0 and dy == 0: continue
        sx = slice(max(dx, 0), NX + min(dx, 0)); tx = slice(max(-dx, 0), NX + min(-dx, 0))
        sy = slice(max(dy, 0), NY + min(dy, 0)); ty = slice(max(-dy, 0), NY + min(-dy, 0))
        out[sx, sy] |= mask[tx, ty]
    return out

class State:
    def __init__(self, dump, tracks):
        self.B = Board(dump)
        self.pads = self.B.pads
        self.segs = [dict(s, a=tuple(s['a']), b=tuple(s['b'])) for s in tracks['segs']]
        self.vias = list(tracks['vias'])
        self.nets = sorted({p['net'] for p in self.pads if p['net']} | {s['net'] for s in self.segs} | {v['net'] for v in self.vias})
        self.nid = {n: i + 1 for i, n in enumerate(self.nets)}
        ol = outline_poly()
        self.forbid = box(-5, -5, W + 5, H + 5).difference(ol)          # outside the board
        self.slot = box(*SLOT)
        self.ant = box(60.0, ANT_Y, W + 1, H + 1)
        self.build()

    def seg_shape(self, s, extra=0.0):
        a, b = s['a'], s['b']
        return (LineString([a, b]) if a != b else Point(a)).buffer(s['w'] / 2 + extra, 8)

    def build(self):
        """owner rasters: net id per cell per layer (0 = free, -1 = hard keep-out)"""
        self.own = {L: np.zeros((NX, NY), np.int32) for L in ALL}
        for L in ALL:
            arr = self.own[L]
            by = collections.defaultdict(list)
            for p in self.pads:
                if L in p['layers']: by[self.nid.get(p['net'], -2) if p['net'] else -2].append(p['g'])
            for s in self.segs:
                if s['layer'] == L: by[self.nid[s['net']]].append(self.seg_shape(s))
            for v in self.vias:
                by[self.nid[v['net']]].append(Point(v['x'], v['y']).buffer(v['d'] / 2, 16))
            for p in self.pads:            # drilled holes (NPTH / THT) block every layer
                if p['hole'] and L not in p['layers']: by[-2].append(p['g'])
            for k, shapes in by.items():
                r = raster(shapes, value=1)
                arr[r > 0] = k
        pegs = [Point(30.61, 6.3).buffer(0.55, 16), Point(36.39, 6.3).buffer(0.55, 16)]     # J10 NPTH pegs (~0.7 mm) + clearance
        self.hard = raster([self.forbid.buffer(0.3), self.slot.buffer(0.25), self.ant] + pegs) > 0
        hs = [Point(v['x'], v['y']).buffer(v['h'] / 2 + 0.3 + VIA_H / 2, 12) for v in self.vias]
        for p in self.pads:
            if p['hole']:
                hd = (p['hole'][1] if isinstance(p['hole'][1], (int, float)) else 30) * MIL
                hs.append(Point(p['x'], p['y']).buffer(max(hd, 0.3) / 2 + 0.3 + VIA_H / 2, 12))
        hs += [Point(30.61, 6.3).buffer(0.35 + 0.3 + VIA_H / 2, 12), Point(36.39, 6.3).buffer(0.35 + 0.3 + VIA_H / 2, 12)]
        self.holes = raster(hs) > 0

    def blocked(self, net, w):
        """per-layer boolean masks of cells a centreline of width w (net) may not use"""
        me = self.nid[net]
        r = int(math.ceil((CLR + w / 2) / G)) + 1
        out = {}
        for L in RL:
            o = self.own[L]
            other = (o != 0) & (o != me)
            m = dilate(other, r) | dilate(self.hard, int(math.ceil(w / 2 / G)))
            out[L] = m
        rv = int(math.ceil((CLR + VIA_D / 2) / G)) + 1
        vb = dilate(self.hard, int(math.ceil(VIA_D / 2 / G)) + 1)
        for L in ALL:
            o = self.own[L]
            other = (o != 0) & (o != me)
            if L == 15 and net == 'GND': continue
            vb |= dilate(other, rv)
        out['via'] = vb | self.holes
        return out

    def add_path(self, net, w, path):
        """path: list of (x, y, L) grid cells; adds segments + vias"""
        segs, vias = [], []
        run = [path[0]]
        def flush(run):
            if len(run) < 2: return
            pts = [run[0]]
            for i in range(1, len(run) - 1):
                d0 = (run[i][0] - pts[-1][0], run[i][1] - pts[-1][1]); d1 = (run[i + 1][0] - run[i][0], run[i + 1][1] - run[i][1])
                if d0[0] * d1[1] - d0[1] * d1[0] != 0: pts.append(run[i])
            pts.append(run[-1])
            for p, q in zip(pts, pts[1:]):
                segs.append(dict(net=net, layer=run[0][2], w=w, a=(round(p[0] * G, 4), round(p[1] * G, 4)), b=(round(q[0] * G, 4), round(q[1] * G, 4))))
        for c in path[1:]:
            if c[2] != run[-1][2]:
                flush(run); vias.append(dict(net=net, x=round(c[0] * G, 4), y=round(c[1] * G, 4), d=VIA_D, h=VIA_H)); run = [c]
            else: run.append(c)
        flush(run)
        self.segs += segs; self.vias += vias
        me = self.nid[net]
        for s in segs:
            r = raster([self.seg_shape(s)]); self.own[s['layer']][r > 0] = me
        for v in vias: self.mark_via(v)
        return segs, vias

    def mark_via(self, v):
        r = raster([Point(v['x'], v['y']).buffer(VIA_D / 2, 16)])
        for L in ALL: self.own[L][r > 0] = self.nid[v['net']]
        self.holes |= raster([Point(v['x'], v['y']).buffer(VIA_H + 0.3, 12)]) > 0

    def item_cells(self, items):
        """cells (per layer) covered by an island's copper"""
        out = {L: np.zeros((NX, NY), bool) for L in RL}
        for t, i in items:
            if t == 'P':
                p = self.pads[i]; r = raster([p['g']]) > 0
                for L in RL:
                    if L in p['layers']: out[L] |= r
                if 15 in p['layers'] and len(p['layers']) == 1: pass
            elif t == 'S':
                s = self.segs[i]
                if s['layer'] in RL: out[s['layer']] |= raster([self.seg_shape(s, -s['w'] / 2 + 0.01)]) > 0
            else:
                v = self.vias[i]; r = raster([Point(v['x'], v['y']).buffer(0.12, 8)]) > 0
                for L in RL: out[L] |= r
        return out

def astar(src, dst, blk, net, gnd_drop=False, margin=8.0, bbox=None):
    """src/dst: {L: bool mask}; returns list of (i, j, L) or None"""
    L_index = {L: k for k, L in enumerate(RL)}
    xs, ys = [], []
    for m in list(src.values()) + ([] if dst is None else list(dst.values())):
        ii, jj = np.nonzero(m)
        if len(ii): xs += [ii.min(), ii.max()]; ys += [jj.min(), jj.max()]
    mg = int(margin / G)
    x0, x1 = max(min(xs) - mg, 0), min(max(xs) + mg, NX - 1)
    y0, y1 = max(min(ys) - mg, 0), min(max(ys) + mg, NY - 1)
    sub = lambda m: m[x0:x1 + 1, y0:y1 + 1]
    free = np.stack([~sub(blk[L]) for L in RL])
    viaok = ~sub(blk['via'])
    S = np.stack([sub(src[L]) for L in RL])
    T = np.stack([sub(dst[L]) for L in RL]) if dst is not None else np.zeros_like(S)
    free |= S | T                                   # own copper is always passable
    nx, ny = x1 - x0 + 1, y1 - y0 + 1
    if dst is not None:
        ti = np.argwhere(T)
        tx = ti[:, 1]; ty = ti[:, 2]
        tb = (tx.min(), tx.max(), ty.min(), ty.max())
        def h(x, y):
            dx = max(tb[0] - x, 0, x - tb[1]); dy = max(tb[2] - y, 0, y - tb[3])
            return max(dx, dy) + 0.414 * min(dx, dy)
    else:
        h = lambda x, y: 0
    INF = 1e18
    dist = np.full((3, nx, ny), INF)
    prev = {}
    pq = []
    for k, x, y in np.argwhere(S):
        # start only on the island's border cells to keep the queue small
        dist[k, x, y] = 0
        heapq.heappush(pq, (h(x, y), 0.0, int(k), int(x), int(y), -1))
    D8 = [(1, 0, 1.0), (-1, 0, 1.0), (0, 1, 1.0), (0, -1, 1.0), (1, 1, 1.4142), (1, -1, 1.4142), (-1, 1, 1.4142), (-1, -1, 1.4142)]
    goal = None; n = 0
    while pq:
        f_, g_, k, x, y, d = heapq.heappop(pq)
        if g_ > dist[k, x, y]: continue
        n += 1
        if T[k, x, y] and not S[k, x, y]: goal = (k, x, y); break
        if gnd_drop and viaok[x, y] and not S[k, x, y]: goal = (k, x, y, 'via'); break
        if n > 3_000_000: break
        for di, (dx, dy, c) in enumerate(D8):
            X, Y = x + dx, y + dy
            if not (0 <= X < nx and 0 <= Y < ny) or not free[k, X, Y]: continue
            if dx and dy and not (free[k, x + dx, y] or free[k, x, y + dy]): continue
            cost = c + (0.3 if d != -1 and d != di else 0)
            ng = g_ + cost
            if ng < dist[k, X, Y]:
                dist[k, X, Y] = ng; prev[(k, X, Y)] = (k, x, y)
                heapq.heappush(pq, (ng + h(X, Y), ng, k, X, Y, di))
        if viaok[x, y] and not S[k, x, y] or (viaok[x, y] and S[k, x, y] and False):
            for K in range(3):
                if K == k or not free[K, x, y]: continue
                ng = g_ + VIA_COST
                if ng < dist[K, x, y]:
                    dist[K, x, y] = ng; prev[(K, x, y)] = (k, x, y)
                    heapq.heappush(pq, (ng + h(x, y), ng, K, x, y, -1))
    if goal is None: return None
    drop = len(goal) == 4
    cur = goal[:3]; path = []
    while True:
        k, x, y = cur
        path.append((x + x0, y + y0, RL[k]))
        if cur not in prev: break
        cur = prev[cur]
    path.reverse()
    return path, drop

def route(st, net, items_a, items_b, w, gnd=False):
    blk = st.blocked(net, w)
    src = st.item_cells(items_a)
    dst = None if gnd else st.item_cells([it for grp in items_b for it in grp])
    for mg in (6.0, 15.0, 80.0):
        r = astar(src, dst, blk, net, gnd_drop=gnd, margin=mg)
        if r: break
    if not r: return False
    path, drop = r
    segs, vias = st.add_path(net, w, path) if len(path) > 1 else ([], [])
    ends = [(path[0], items_a)] + ([] if drop else [(path[-1], [it for grp in items_b for it in grp])])
    for (x, y, L), items in ends:
        P = Point(x * G, y * G); best = None
        for t, i in items:
            if t == 'P':
                if L not in st.pads[i]['layers']: continue
                g = st.pads[i]['g']
            elif t == 'S':
                s = st.segs[i]
                if s['layer'] != L: continue
                g = LineString([s['a'], s['b']]) if s['a'] != s['b'] else Point(s['a'])
            else:
                g = Point(st.vias[i]['x'], st.vias[i]['y'])
            dd = g.distance(P)
            if best is None or dd < best[0]: best = (dd, g)
        if best and best[0] > 0.001:
            from shapely.ops import nearest_points
            q = nearest_points(best[1], P)[0]
            stub = dict(net=net, layer=L, w=w, a=(round(P.x, 4), round(P.y, 4)), b=(round(q.x, 4), round(q.y, 4)))
            st.segs.append(stub)
    if drop:
        x, y, L = path[-1]
        v = dict(net=net, x=round(x * G, 4), y=round(y * G, 4), d=VIA_D, h=VIA_H)
        st.vias.append(v); st.mark_via(v)
    return True

def net_todo(st, net):
    isl = islands(st.pads, st.segs, st.vias).get(net, [])
    g = [x for x in isl if any(i[0] == 'P' for i in x)]
    if net == 'GND':
        return [(x, None) for x in g if not any(i[0] == 'V' or (i[0] == 'P' and len(st.pads[i[1]]['layers']) > 1) for i in x)]
    if len(g) < 2: return []
    g.sort(key=len)
    return [(g[k], g[:k] + g[k + 1:]) for k in range(len(g))]

def route_net(st, net):
    """join every island of net; returns True when done"""
    for _ in range(40):
        todo = net_todo(st, net)
        if not todo: return True
        progressed = False
        for a, b in todo:
            for w in ([width(net)] + ([0.3, 0.2] if width(net) > 0.3 else ([0.2] if width(net) > 0.2 else []))):
                if route(st, net, a, b, w, gnd=(net == 'GND')): progressed = True; break
            if progressed and net != 'GND': break
        if not progressed: return False
    return False

def main():
    dump = json.load(open(sys.argv[1])); tracks = json.load(open(sys.argv[2]))
    out = sys.argv[3] if len(sys.argv) > 3 else 'routed.json'
    st = State(dump, tracks)
    nets = sorted(n for n in st.nets if n and net_todo(st, n))
    order = sorted(nets, key=lambda n: (n == 'GND', n))
    if len(sys.argv) > 4: order = sys.argv[4].split(',') + [n for n in order if n not in sys.argv[4].split(',')]
    best = None
    for ps in range(8):
        if ps: st = State(dump, tracks)
        fails = []
        for net in order:
            t0 = time.time(); ok = route_net(st, net)
            print(f'pass {ps} {net:16s} {"ok " if ok else "FAIL"} {time.time() - t0:.1f}s', flush=True)
            if not ok: fails.append(net)
        if best is None or len(fails) < best[0]:
            best = (len(fails), fails); json.dump({'segs': st.segs, 'vias': st.vias}, open(out, 'w'))
        print('pass', ps, 'fails', fails, flush=True)
        if not fails: break
        order = fails + [n for n in order if n not in fails]
    print('best', best)

if __name__ == '__main__':
    main()
