const c = await eda.sch_PrimitiveComponent.getAllPrimitiveId(); if (c.length) await eda.sch_PrimitiveComponent.delete(c);
const w = await eda.sch_PrimitiveWire.getAllPrimitiveId(); if (w.length) await eda.sch_PrimitiveWire.delete(w);
const t = await eda.sch_PrimitiveText.getAllPrimitiveId(); if (t.length) await eda.sch_PrimitiveText.delete(t);
const r = await eda.sch_PrimitiveRectangle.getAllPrimitiveId(); if (r.length) await eda.sch_PrimitiveRectangle.delete(r);
const a = await eda.sch_PrimitiveAttribute.getAllPrimitiveId(); 
return {c:c.length,w:w.length,t:t.length,r:r.length,a:a.length};
