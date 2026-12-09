// node exec.mjs [start] : runs plan.json ops against EDA in chunks
import fs from 'node:fs';
const LIB = '0819f05c4eef4c71ace90d822a990e87';
const ops = JSON.parse(fs.readFileSync('plan.json'));
const run = async code => (await (await fetch('http://127.0.0.1:49620/execute',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({code})})).json());
const js = op => {
  const [k, ...a] = op; const J = JSON.stringify;
  if (k==='rect') return `await eda.sch_PrimitiveRectangle.create(${a[0]},${a[1]},${a[2]},${a[3]},0,0,'#3355AA',null,1,1);`;
  if (k==='text') return `await eda.sch_PrimitiveText.create(${a[0]},${a[1]},${J(a[2])},0,'#3355AA',null,${a[3]});`;
  if (k==='comp') { const [lib, uu] = a[1].includes(':') ? a[1].split(':') : [LIB, a[1]]; return `{const c=await eda.sch_PrimitiveComponent.create({libraryUuid:'${lib}',uuid:'${uu}'},${a[2]},${a[3]},undefined,${a[4]},${a[5]},true,true); await eda.sch_PrimitiveComponent.modify(c.getState_PrimitiveId(),{designator:${J(a[0])}});}`; }
  if (k==='props') { const {value, ...pr} = a[1]; return `{const c=(await eda.sch_PrimitiveComponent.getAll()).find(x=>x.getState_Designator()===${J(a[0])}); const pr=${J(pr)}; ${value ? `pr.otherProperty=Object.assign({}, c.getState_OtherProperty(), {Value:${J(value)}});` : ''} await eda.sch_PrimitiveComponent.modify(c.getState_PrimitiveId(), pr);}`; }
  if (k==='wire') return `await eda.sch_PrimitiveWire.create(${J(a[0])});`;
  if (k==='flag') return `await eda.sch_PrimitiveComponent.createNetFlag(${J(a[0])},${J(a[1])},${a[2]},${a[3]},${a[4]},false);`;
  if (k==='label') return `await eda.sch_PrimitiveAttribute.createNetLabel(${a[0]},${a[1]},${J(a[2])});`;
};
let i = +(process.argv[2]||0);
const N = +(process.argv[3]||12);
while (i < ops.length) {
  const chunk = ops.slice(i, i+N);
  const t0 = Date.now();
  const r = await run(chunk.map(js).join('\n') + '\nreturn 1;');
  if (!r.success) { console.log('FAIL at', i, r.error); process.exit(1); }
  i += chunk.length;
  fs.writeFileSync('exec.state', String(i));
  console.log(i, '/', ops.length, (Date.now()-t0)+'ms', chunk[0][0]);
}
