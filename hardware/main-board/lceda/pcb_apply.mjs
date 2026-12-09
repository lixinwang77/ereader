// node pcb_apply.mjs  -> draws outline / antenna keep-out / mounting holes and applies pcb_place.json in the open PCB
import fs from 'node:fs';
const run = async code => { const r = await fetch('http://127.0.0.1:49620/execute',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({code, timeout:300000})}); return r.json(); };
const M = v => +(v * 39.37007874).toFixed(3);
const W = 67, H = 39.5, RB = 4.5, RT = 1;
const outline = [M(RB),0,'L',M(W-RB),0,'ARC',90,M(W),M(RB),'L',M(W),M(H-RT),'ARC',90,M(W-RT),M(H),'L',M(RT),M(H),'ARC',90,0,M(H-RT),'L',0,M(RB),'ARC',90,M(RB),0];
const ant = ['R', M(60.0), M(39.5), M(7.0), M(21.0), 0, 0];      // x 60-67, y 18.5-39.5 (R uses top-left)
const holes = [[2.4, 9.2], [64.8, 9.0], [23.6, 2.4]];
const place = JSON.parse(fs.readFileSync('pcb_place.json'));
const code = `
for (const p of await eda.pcb_PrimitivePolyline.getAll(undefined, 11)) await eda.pcb_PrimitivePolyline.delete([p.getState_PrimitiveId()]);
for (const r of await eda.pcb_PrimitiveRegion.getAll()) await eda.pcb_PrimitiveRegion.delete([r.getState_PrimitiveId()]);
for (const p of await eda.pcb_PrimitivePad.getAll()) if (String(p.getState_PadNumber()).startsWith('MH')) await eda.pcb_PrimitivePad.delete([p.getState_PrimitiveId()]);
const ol = await eda.pcb_PrimitivePolyline.create('', 11, eda.pcb_MathPolygon.createPolygon(${JSON.stringify(outline)}), 10);
const kz = await eda.pcb_PrimitiveRegion.create(12, eda.pcb_MathPolygon.createPolygon(${JSON.stringify(ant)}), [5,6,7], 'ANTENNA_KEEPOUT');
const hs = [];
for (const [i,[x,y]] of ${JSON.stringify(holes.map(([x,y])=>[M(x),M(y)]))}.entries()) {
  hs.push(!!await eda.pcb_PrimitivePad.create(12, 'MH'+(i+1), x, y, 0, ['ELLIPSE', ${M(3.2)}, ${M(3.2)}], '', ['ROUND', ${M(1.7)}], 0, 0, 0, false));
}
const comps = await eda.pcb_PrimitiveComponent.getAll(); const miss = [];
const P = ${JSON.stringify(Object.fromEntries(Object.entries(place).map(([r,[l,x,y,rot]])=>[r,[l,M(x),M(y),rot]])))};
for (const c of comps) { const p = P[c.getState_Designator()]; if (!p) { miss.push(c.getState_Designator()); continue; }
  await eda.pcb_PrimitiveComponent.modify(c.getState_PrimitiveId(), {layer: p[0], x: p[1], y: p[2], rotation: p[3]}); }
return {outline: !!ol, keepout: !!kz, holes: hs, moved: comps.length - miss.length, miss};`;
console.log(JSON.stringify(await run(code)));
