const doc = await eda.dmt_SelectControl.getCurrentDocumentInfo(); if (doc.uuid !== '16aea9f4c4fae8e6') throw new Error('wrong doc');
let n = 0;
for (const v of await eda.pcb_PrimitiveVia.getAll()) { const x = v.getState_X(); let a = v.toAsync(); a.setState_X(x + 0.001); await a.done(); n++; }
for (const v of await eda.pcb_PrimitiveVia.getAll()) { const x = v.getState_X(); let a = v.toAsync(); a.setState_X(Math.round((x - 0.001) * 10000) / 10000); await a.done(); }
return n;
