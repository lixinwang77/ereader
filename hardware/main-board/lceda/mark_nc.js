const NC = {"J10": ["B8", "A8"], "SW10": ["5", "4", "3"], "U12": ["4"], "U10": ["15", "16", "24", "25", "26", "28", "29", "30", "34", "35"], "SW15": ["2", "4"], "SW16": ["2", "4"], "SW11": ["4", "2"], "SW12": ["4", "2"], "SW13": ["4", "2"], "SW14": ["4", "2"], "J12": ["9"], "P1": ["7", "6", "1"]};
const out = [];
for (const c of await eda.sch_PrimitiveComponent.getAll()) {
  const d = c.getState_Designator(); if (!NC[d]) continue;
  for (const p of await eda.sch_PrimitiveComponent.getAllPinsByPrimitiveId(c.getState_PrimitiveId())) {
    if (NC[d].includes(p.getState_PinNumber())) { await eda.sch_PrimitivePin.modify(p, {noConnected: true}); out.push(d+'.'+p.getState_PinNumber()); }
  }
}
return out.length;
