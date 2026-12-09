"""apply.py routed.json : replace all tracks/vias in the open PCB, draw outline + FPC slot + antenna keep-out + mounting holes, GND pours on 4 layers"""
import json, sys
from common import *
T = json.load(open(sys.argv[1]))
M = mil
RB, RT = 4.5, 1.0
outline = [M(RB), 0, 'L', M(W - RB), 0, 'ARC', 90, M(W), M(RB), 'L', M(W), M(H - RT), 'ARC', 90, M(W - RT), M(H), 'L', M(RT), M(H), 'ARC', 90, 0, M(H - RT), 'L', 0, M(RB), 'ARC', 90, M(RB), 0]
x0, y0, x1, y1 = SLOT; r = (y1 - y0) / 2
slot = [M(x0 + r), M(y0), 'L', M(x1 - r), M(y0), 'ARC', 180, M(x1 - r), M(y1), 'L', M(x0 + r), M(y1), 'ARC', 180, M(x0 + r), M(y0)]
ant = ['R', M(60.0), M(H), M(W - 60.0), M(H - ANT_Y), 0, 0]
# pour: board outline minus the antenna notch
pour = [M(RB), 0, 'ARC', -90, 0, M(RB), 'L', 0, M(H - RT), 'ARC', -90, M(RT), M(H), 'L', M(59.7), M(H), M(59.7), M(ANT_Y - 0.3), M(W), M(ANT_Y - 0.3), M(W), M(RB), 'ARC', -90, M(W - RB), 0, 'L', M(RB), 0]
pre = f"""
const doc = await eda.dmt_SelectControl.getCurrentDocumentInfo(); if (doc.uuid !== '16aea9f4c4fae8e6') throw new Error('wrong document ' + doc.uuid);
for (const l of await eda.pcb_PrimitiveLine.getAll()) await eda.pcb_PrimitiveLine.delete([l.getState_PrimitiveId()]);
for (const v of await eda.pcb_PrimitiveVia.getAll()) await eda.pcb_PrimitiveVia.delete([v.getState_PrimitiveId()]);
for (const p of await eda.pcb_PrimitivePour.getAll()) await eda.pcb_PrimitivePour.delete([p.getState_PrimitiveId()]);
for (const r of await eda.pcb_PrimitiveRegion.getAll()) await eda.pcb_PrimitiveRegion.delete([r.getState_PrimitiveId()]);
for (const p of await eda.pcb_PrimitivePolyline.getAll(undefined, 11)) await eda.pcb_PrimitivePolyline.delete([p.getState_PrimitiveId()]);
const a = !!await eda.pcb_PrimitivePolyline.create('', 11, eda.pcb_MathPolygon.createPolygon({json.dumps(outline)}), 10);
for (const f of await eda.pcb_PrimitiveFill.getAll()) if (f.getState_Layer() === 12) await eda.pcb_PrimitiveFill.delete([f.getState_PrimitiveId()]);
const b = !!await eda.pcb_PrimitiveFill.create(12, eda.pcb_MathPolygon.createPolygon({json.dumps(slot)}), '', undefined, 0, false);   // multi-layer fill = slot region (cut-out); a closed line on the outline layer is not shown as a cut in 3D
const c = !!await eda.pcb_PrimitiveRegion.create(12, eda.pcb_MathPolygon.createPolygon({json.dumps(ant)}), [5,6,7], 'ANTENNA_KEEPOUT');
return [a,b,c];"""
START = int(sys.argv[2]) if len(sys.argv) > 2 else -1
if START < 0: print('outline/slot/keepout', run(pre))
segs = T['segs']; vias = T['vias']
for i in range(max(START, 0), len(segs), 400):
    L = [[s['net'], s['layer'], M(s['a'][0]), M(s['a'][1]), M(s['b'][0]), M(s['b'][1]), M(s['w'])] for s in segs[i:i + 400] if (M(s['a'][0]), M(s['a'][1])) != (M(s['b'][0]), M(s['b'][1]))]
    code = f"let n=0; const bad=[]; for (const s of {json.dumps(L)}) {{ try {{ if (await eda.pcb_PrimitiveLine.create(...s)) n++; else bad.push(s); }} catch(e) {{ bad.push([String(e)].concat(s)); }} }} return [n, bad.slice(0,5)];"
    print('lines', i, run(code))
V = [[v['net'], M(v['x']), M(v['y']), M(v['h']), M(v['d'])] for v in vias]
for i in range(0, len(V), 300):
    code = f"let n=0; for (const v of {json.dumps(V[i:i + 300])}) if (await eda.pcb_PrimitiveVia.create(v[0], v[1], v[2], v[3], v[4])) n++; return n;"
    print('vias', i, run(code))
print('touch vias', run(open('touch_vias.js').read()))
if START > 0: sys.exit()
code = f"""for (const p of await eda.pcb_PrimitivePour.getAll()) await eda.pcb_PrimitivePour.delete([p.getState_PrimitiveId()]);
const out=[]; for (const L of [1, 15, 16, 2]) out.push(!!await eda.pcb_PrimitivePour.create('GND', L, eda.pcb_MathPolygon.createPolygon({json.dumps(pour)}), 'solid', false, 'GND_'+L, 1, 0.2));
await eda.pcb_PrimitivePour.rebuildAllCopperRegions?.(); return out;"""
print('pours', run(code))
