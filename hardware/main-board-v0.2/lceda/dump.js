const s = o => { const r = {}; for (const k of Object.getOwnPropertyNames(Object.getPrototypeOf(o))) if (k.startsWith('getState_')) { try { const v = o[k](); if (typeof v !== 'function' && typeof v !== 'object' || Array.isArray(v) || v === null) r[k.slice(9)] = v; else r[k.slice(9)] = JSON.parse(JSON.stringify(v)); } catch(e){} } return r; };
const lines = (await eda.pcb_PrimitiveLine.getAll()).map(s);
const arcs = (await eda.pcb_PrimitiveArc.getAll()).map(s);
const vias = (await eda.pcb_PrimitiveVia.getAll()).map(s);
const pads = (await eda.pcb_PrimitivePad.getAll()).map(s);
const comps = [];
for (const c of await eda.pcb_PrimitiveComponent.getAll()) { const o = s(c); delete o.Pads; const pins = await eda.pcb_PrimitiveComponent.getAllPinsByPrimitiveId(c.getState_PrimitiveId()); o.pins = (pins||[]).map(s); comps.push(o); }
const pours = (await eda.pcb_PrimitivePour.getAll()).map(s);
const regions = (await eda.pcb_PrimitiveRegion.getAll()).map(s);
const polylines = (await eda.pcb_PrimitivePolyline.getAll()).map(s);
return {lines, arcs, vias, pads, comps, pours, regions, polylines};
