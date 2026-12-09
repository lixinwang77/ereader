await eda.pcb_PrimitivePour.rebuildAllCopperRegions?.();
const r = await eda.pcb_Drc.check(true, false, true);
return r;
