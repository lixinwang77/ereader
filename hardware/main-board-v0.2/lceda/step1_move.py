"""Delete pours/keep-out/outline, then move components: stretch group up by D, relocate P1, panel caps, key passives, Q10/C22."""
import json, sys
from common import *
R = json.load(open(sys.argv[1]))
cid = {c['PrimitiveId']: c for c in R['comps']}
pady = {}
for p in R['pads']:
    for k, c in cid.items():
        if p['PrimitiveId'].startswith(k): pady.setdefault(c['Designator'], []).append(mm(p['Y']))
RELOC = {  # ref: (layer, x, y, rot)
    'P1': (2, 33.5, 14.9, 0),
    'C3': (2, 26.6, 19.9, 90), 'C4': (2, 28.35, 19.9, 90),
    'C2': (2, 33.8, 19.9, 90), 'C13': (2, 35.55, 19.9, 90), 'C5': (2, 37.3, 19.9, 90), 'C6': (2, 39.05, 19.9, 90),
    'C7': (2, 40.8, 19.9, 90), 'C8': (2, 42.55, 19.9, 90), 'C9': (2, 44.3, 19.9, 90),
    'Q10': (2, 47.0, 14.7, 0), 'C22': (2, 51.2, 14.7, 0),
    # key pull-up / series / debounce: left band (PREV + POWER), right band (OK + NEXT)
    'R23': (2, 6.0, 14.6, 0), 'R24': (2, 6.0, 16.6, 0), 'C29': (2, 6.0, 18.6, 0),
    'R29': (2, 10.5, 14.6, 0), 'R30': (2, 10.5, 16.6, 0), 'C32': (2, 10.5, 18.6, 0),
    'R25': (2, 51.0, 18.4, 0), 'R26': (2, 51.0, 20.4, 0), 'C30': (2, 51.0, 22.4, 0),
    'R27': (2, 55.5, 18.4, 0), 'R28': (2, 55.5, 20.4, 0), 'C31': (2, 55.5, 22.4, 0),
}
moves = {}
for c in R['comps']:
    d = c['Designator']
    if d in RELOC: moves[d] = RELOC[d]; continue
    ys = pady.get(d, [mm(c['Y'])])
    if min(ys) >= Y1: moves[d] = (c['Layer'], mm(c['X']), mm(c['Y']) + D, c['Rotation'])
    elif max(ys) > Y0: print('WARN component in band', d, min(ys), max(ys))
P = {d: [l, mil(x), mil(y), r] for d, (l, x, y, r) in moves.items()}
json.dump({d: [l, round(x, 3), round(y, 3), r] for d, (l, x, y, r) in moves.items()}, open('moves.json', 'w'), indent=0)
code = f"""
for (const p of await eda.pcb_PrimitivePour.getAll()) await eda.pcb_PrimitivePour.delete([p.getState_PrimitiveId()]);
for (const r of await eda.pcb_PrimitiveRegion.getAll()) await eda.pcb_PrimitiveRegion.delete([r.getState_PrimitiveId()]);
for (const p of await eda.pcb_PrimitivePolyline.getAll(undefined, 11)) await eda.pcb_PrimitivePolyline.delete([p.getState_PrimitiveId()]);
const P = {json.dumps(P)}; const done = []; const fail = [];
for (const c of await eda.pcb_PrimitiveComponent.getAll()) {{ const p = P[c.getState_Designator()]; if (!p) continue;
  const r = await eda.pcb_PrimitiveComponent.modify(c.getState_PrimitiveId(), {{layer: p[0], x: p[1], y: p[2], rotation: p[3]}});
  (r ? done : fail).push(c.getState_Designator()); }}
return {{done: done.length, fail}};"""
print(len(P), 'moves'); print(run(code))
