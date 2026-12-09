// v0.2: SW14 (power, wired to J13.4/5 instead), SW15 (EN/reset) and SW16 (IO0/boot) removed; SW15/SW16 keep two bare pads each, shorted with tweezers
const doc = await eda.dmt_SelectControl.getCurrentDocumentInfo(); if (doc.uuid !== '16aea9f4c4fae8e6') throw new Error('wrong doc');
const M = mm => mm / 0.0254;
const comps = await eda.pcb_PrimitiveComponent.getAll();
const ids = comps.filter(c => ['SW14', 'SW15', 'SW16'].includes(c.getState_Designator())).map(c => c.getState_PrimitiveId());
if (ids.length) await eda.pcb_PrimitiveComponent.delete(ids);
const R = ['RECT', 25.6, 47.2, 0]; const out = [];
for (const [n, x, y, net] of [['EN', 1573.8, 1151.6, '$1N2833'], ['G', 1489.2, 1151.6, 'GND'], ['BOOT', 1428.2, 1120.1, '$1N2863'], ['G', 1343.5, 1120.1, 'GND']])
  out.push(!!await eda.pcb_PrimitivePad.create(2, n, x, y, 0, R, net));
// KEY_POWER_RAW: SW14.1 was a junction, bridge the two track ends it joined; GND stub into SW14.3 removed
await eda.pcb_PrimitiveLine.create('KEY_POWER_RAW', 2, M(30.05), M(43.32), M(30.05), M(43.33), M(0.2));
for (const l of await eda.pcb_PrimitiveLine.getAll('GND')) { const ys = [l.getState_StartY(), l.getState_EndY()].map(v => v * 0.0254), xs = [l.getState_StartX(), l.getState_EndX()].map(v => v * 0.0254);
  if (l.getState_Layer() === 2 && xs.every(x => Math.abs(x - 34.55) < 0.01) && ys.some(y => Math.abs(y - 43.33) < 0.01)) await eda.pcb_PrimitiveLine.delete([l.getState_PrimitiveId()]); }
for (const [t, x, y] of [['EN', 38.9, 30.45], ['BOOT', 35.2, 29.65]])
  out.push(!!await eda.pcb_PrimitiveString.create(4, M(x), M(y), t, 'default', 28, 5, 5, 0, false, 0, false, false));
await eda.pcb_PrimitivePour.rebuildAllCopperRegions?.();
return {deleted: ids.length, out};
