// node pcb_rules.mjs -> track-width classes for the main board (JLC 2-layer rules as base)
const run = async code => (await (await fetch('http://127.0.0.1:49620/execute',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({code, timeout:120000})})).json());
const CLASSES = {   // name: [min, default, max] mm
  PWR: [0.4, 0.6, 2.54], V33: [0.3, 0.4, 2.54], V33S: [0.25, 0.3, 2.54], USB: [0.2, 0.3, 0.5], SIG: [0.15, 0.2, 2.54] };
const NETS = { PWR: ['VBUS', 'VBUS_IN', 'VSYS', 'VBAT'], V33: ['+3V3'], V33S: ['EPD_3V3', 'SD_3V3', 'GND'], USB: ['USB_DP', 'USB_DN'] };
const code = `
const cfg = await eda.pcb_Drc.getCurrentRuleConfiguration();
const T = cfg.config.Physics.Track; const base = T.copperThickness1oz;
for (const [n, [mn, df, mx]] of Object.entries(${JSON.stringify(CLASSES)})) {
  T[n] = JSON.parse(JSON.stringify(base)); T[n].editName = n; T[n].isSetDefault = false; T[n].form.data['1'] = {minValue: mn, defaultValue: df, maxValue: mx};
}
T.copperThickness1oz.isSetDefault = false; T.SIG.isSetDefault = true;
const V = cfg.config.Physics['Via Size'].viaSize.form; V.viaOuterdiameterDefault = 0.6; V.viaInnerdiameterDefault = 0.3;
const ok1 = await eda.pcb_Drc.overwriteCurrentRuleConfiguration(cfg.config);
const nr = await eda.pcb_Drc.getNetRules(); const map = {};
for (const [cls, nets] of Object.entries(${JSON.stringify(NETS)})) for (const n of nets) map[n] = cls;
for (const r of nr) r.Track = map[r.name] || 'default';
const ok2 = await eda.pcb_Drc.overwriteNetRules(nr);
const chk = (await eda.pcb_Drc.getNetRules()).filter(r=>map[r.name]).map(r=>r.name+':'+r.Track);
return {ok1, ok2, chk, tracks: Object.keys((await eda.pcb_Drc.getCurrentRuleConfiguration()).config.Physics.Track)};`;
console.log(JSON.stringify(await run(code)));
