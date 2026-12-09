import fs from 'node:fs';
const code = `const ok = await eda.sch_Document.save();
const f = await eda.sch_ManufactureData.getExportDocumentFile('ereader-main-lceda', 'PDF', {theme:'Default'}, 'Current Schematic Page');
const b = new Uint8Array(await f.arrayBuffer()); let s=''; for (let i=0;i<b.length;i+=8192) s+=String.fromCharCode.apply(null,b.subarray(i,i+8192)); return {ok, name:f.name, data:btoa(s)};`;
const r = await (await fetch('http://127.0.0.1:49620/execute',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({code})})).json();
if (!r.success) { console.log(r); process.exit(1); }
fs.writeFileSync(process.argv[2], Buffer.from(r.result.data,'base64')); console.log('saved', r.result.ok, r.result.name);
