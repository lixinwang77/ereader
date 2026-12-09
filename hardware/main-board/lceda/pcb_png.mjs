// node pcb_png.mjs top|bottom|all out.png  -> renders the open PCB (layers of that side + outline + multi-layer)
import fs from 'node:fs';
const [side, out] = process.argv.slice(2);
const L = {top: [1, 3, 5, 11, 12, 13, 48], bottom: [2, 4, 6, 11, 12, 14, 48], all: null}[side];
const code = `
${L ? `await eda.pcb_Layer.setLayerVisible(${JSON.stringify(L)}, true);` : `await eda.pcb_Layer.setLayerVisible([1,2,3,4,5,6,11,12,13,14,48], false);`}
await new Promise(r=>setTimeout(r,800));
await eda.pcb_Document.zoomToBoardOutline();
await new Promise(r=>setTimeout(r,1200));
const img = await eda.dmt_EditorControl.getCurrentRenderedAreaImage();
const u = new Uint8Array(await img.arrayBuffer()); let s=''; for (let i=0;i<u.length;i++) s+=String.fromCharCode(u[i]);
return btoa(s);`;
const r = await (await fetch('http://127.0.0.1:49620/execute',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({code, timeout:120000})})).json();
if (!r.success) { console.log(r); process.exit(1); }
fs.writeFileSync(out, Buffer.from(r.result, 'base64')); console.log('saved', out);
