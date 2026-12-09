#!/bin/sh
cd "$(dirname "$0")"
node -e "
const fs=require('fs');
(async()=>{const r=await (await fetch('http://127.0.0.1:49620/execute',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({code:'return await eda.sch_Netlist.getNetlist();'})})).json();
fs.writeFileSync('netlist.json', r.result); console.log('components in netlist:', Object.keys(JSON.parse(r.result).components).length);})()"
python3 compare.py
echo 'return await eda.sch_Drc.check(true, false, true);' > q.js
node run.mjs q.js > drc.json
node -e "const r=require('./drc.json').result; console.log('ERC items:', r.length, 'errors:', r.filter(e=>e.type==='error').length); for(const e of r) console.log(' ', e.type, e.rule, e.primitives.map(p=>(p.designator||'')+':'+p.name).join(' '))"
