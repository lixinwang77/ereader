# Compare the EDA netlist (netlist.json) with the expected nets in layout.py
import json
from collections import defaultdict
import layout
n = json.load(open('netlist.json'))
act = {}
for c in n['components'].values():
    d = c['props'].get('Designator')
    for num, p in (c.get('pinInfoMap') or {}).items():
        act[f'{d}.{num}'] = p.get('net') or ''
exp = {}
for c in layout.P.comps.values():
    for num in c['pins']:
        exp[f"{c['ref']}.{num}"] = c['nets'].get(num, 'NC')
errs = []
missing = set(exp) - set(act)
if missing: errs.append(f'missing pins in EDA: {sorted(missing)[:20]}')
# map expected net -> actual net names
m = defaultdict(set)
for pn, net in exp.items():
    if pn in act and net != 'NC':
        m[net].add(act[pn])
rev = defaultdict(set)
for net, a in m.items():
    if len(a) != 1: errs.append(f'{net} -> several EDA nets {a}')
    for x in a: rev[x].add(net)
for a, nets in rev.items():
    if len(nets) > 1: errs.append(f'EDA net {a} merges {nets}')
for net, a in m.items():
    a = next(iter(a))
    if not a.startswith('$') and a != net:
        errs.append(f'{net} named {a} in EDA')
# NC pins must be alone
cnt = defaultdict(int)
for pn, a in act.items(): cnt[a] += 1
for pn, net in exp.items():
    if net == 'NC' and pn in act and act[pn] and cnt[act[pn]] > 1:
        errs.append(f'NC pin {pn} on {act[pn]}')
print('\n'.join(errs) or f'NETLIST MATCH: {len(m)} nets, {len(exp)} pins')
