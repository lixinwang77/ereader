// usage: node run.mjs file.js  -> POSTs code to the EasyEDA bridge, prints result JSON
import fs from 'node:fs';
const code = fs.readFileSync(process.argv[2], 'utf8');
const r = await fetch('http://127.0.0.1:49620/execute', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({code, timeout: 300000})});
const t = await r.text();
try { console.log(JSON.stringify(JSON.parse(t), null, 1)); } catch { console.log(t); }
