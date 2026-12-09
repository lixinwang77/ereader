import fs from 'node:fs';
const D = JSON.parse(fs.readFileSync('devices.json'));
const LIB='0819f05c4eef4c71ace90d822a990e87';
const run = async code => { const r = await fetch('http://127.0.0.1:49620/execute',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({code})}); return r.json(); };
const keys = process.argv.slice(2).length ? process.argv.slice(2) : Object.keys(D);
const out = fs.existsSync('pins.json') ? JSON.parse(fs.readFileSync('pins.json')) : {};
for (const k of keys) {
  const code = `const c = await eda.sch_PrimitiveComponent.create({libraryUuid:'${LIB}',uuid:'${D[k]}'}, 0, 0, undefined, 0, false, true, true);
  const id = c.getState_PrimitiveId();
  const g = await eda.sch_PrimitiveComponent.getAllPinsByPrimitiveId(id);
  const r = g.map(p=>[p.getState_PinNumber(),p.getState_PinName(),p.getState_X(),p.getState_Y(),p.getState_Rotation(),p.getState_PinLength()]);
  await eda.sch_PrimitiveComponent.delete([id]);
  return r;`;
  const r = await run(code);
  out[k] = r.result ?? r;
  console.log(k, JSON.stringify(out[k]).slice(0,300));
}
fs.writeFileSync('pins.json', JSON.stringify(out,null,0));
