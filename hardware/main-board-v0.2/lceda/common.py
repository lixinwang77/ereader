"""Shared constants for main board v0.2 (mm, origin board bottom-left, seen from the front)."""
import json, urllib.request, urllib.error
MIL = 0.0254
def mm(v): return v * MIL
def mil(v): return round(v / MIL, 4)
W, H0, D = 67.0, 39.5, 8.0          # v1 width/height, lengthening
H = H0 + D
Y0, Y1 = 13.0, 18.9                 # stretch band (v1 coords) -> [Y0, Y1 + D]
def f(y):
    if y <= Y0: return y
    if y >= Y1: return y + D
    return Y0 + (y - Y0) * (Y1 + D - Y0) / (Y1 - Y0)
SCREEN_Y = 11.0                     # screen bottom edge (chin 12.5 on the device, board bottom 1.5 above it)
SLOT = (22.4, 9.1, 44.4, 10.3)      # FPC slot x0,y0,x1,y1 (FPC 24P 0.8 mm pitch, ~19.5 wide)
PEGS = ((30.61, 5.64), (36.39, 5.64))   # J10 NPTH pegs (J10 moved 0.66 mm outward by hand)
ANT_Y = 25.5                        # antenna keep-out x>=60, y>=ANT_Y
def run(code, timeout=600000):
    req = urllib.request.Request('http://127.0.0.1:49620/execute', data=json.dumps({'code': code, 'timeout': timeout}).encode(), headers={'Content-Type': 'application/json'})
    try:
        r = json.load(urllib.request.urlopen(req, timeout=timeout / 1000 + 30))
    except urllib.error.HTTPError as e:
        raise RuntimeError(e.read().decode()[:2000])
    if not r.get('success'): raise RuntimeError(str(r)[:2000])
    return r['result']
