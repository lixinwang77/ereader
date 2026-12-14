"""diffapply.py dump.json final.json [--go] : delete EDA tracks/vias not in final, create the ones that are new; outline/pours untouched"""
import json, sys
sys.path.insert(0, '/Users/wlx/Projects/ereader/hardware/main-board-v0.2/lceda')
from common import mm, mil, run
from geom import LAYERS
D = json.load(open(sys.argv[1])); T = json.load(open(sys.argv[2]))
r = lambda v: round(v, 3)
def ks(net, layer, a, b, w):
    p, q = (r(a[0]), r(a[1])), (r(b[0]), r(b[1]))
    return (net, layer, min(p, q), max(p, q), r(w))
eda_l = {}
for l in D['lines']:
    if l['Layer'] in LAYERS: eda_l.setdefault(ks(l['Net'] or '', l['Layer'], (mm(l['StartX']), mm(l['StartY'])), (mm(l['EndX']), mm(l['EndY'])), mm(l['LineWidth'])), []).append(l['PrimitiveId'])
eda_v = {}
for v in D['vias']: eda_v.setdefault((v['Net'] or '', r(mm(v['X'])), r(mm(v['Y']))), []).append(v['PrimitiveId'])
want_l = {}
for s in T['segs']: want_l.setdefault(ks(s['net'], s['layer'], s['a'], s['b'], s['w']), []).append(s)
want_v = {}
for v in T['vias']: want_v.setdefault((v['net'], r(v['x']), r(v['y'])), []).append(v)
del_l = [i for k, ids in eda_l.items() for i in ids[len(want_l.get(k, [])):]]
add_l = [s for k, ss in want_l.items() for s in ss[len(eda_l.get(k, [])):]]
del_v = [i for k, ids in eda_v.items() for i in ids[len(want_v.get(k, [])):]]
add_v = [v for k, vs in want_v.items() for v in vs[len(eda_v.get(k, [])):]]
print('delete', len(del_l), 'lines', len(del_v), 'vias; add', len(add_l), 'lines', len(add_v), 'vias')
if '--go' not in sys.argv: sys.exit()
M = mil
print('del', run(f"const doc = await eda.dmt_SelectControl.getCurrentDocumentInfo(); if (doc.uuid !== '16aea9f4c4fae8e6') throw new Error('wrong doc'); let a=0,b=0; for (const i of {json.dumps(del_l)}) if (await eda.pcb_PrimitiveLine.delete([i])) a++; for (const i of {json.dumps(del_v)}) if (await eda.pcb_PrimitiveVia.delete([i])) b++; return [a,b];"))
L = [[s['net'], s['layer'], M(s['a'][0]), M(s['a'][1]), M(s['b'][0]), M(s['b'][1]), M(s['w'])] for s in add_l if (M(s['a'][0]), M(s['a'][1])) != (M(s['b'][0]), M(s['b'][1]))]
for i in range(0, len(L), 400):
    print('lines', run(f"let n=0; const bad=[]; for (const s of {json.dumps(L[i:i+400])}) {{ try {{ if (await eda.pcb_PrimitiveLine.create(...s)) n++; else bad.push(s); }} catch(e) {{ bad.push([String(e)].concat(s)); }} }} return [n, bad.slice(0,5)];"))
V = [[v['net'], M(v['x']), M(v['y']), M(v['h']), M(v['d'])] for v in add_v]
print('vias', run(f"let n=0; for (const v of {json.dumps(V)}) if (await eda.pcb_PrimitiveVia.create(v[0], v[1], v[2], v[3], v[4])) n++; return n;"))
