import json, sys
from geom import Board
from conn import islands
B = Board(json.load(open(sys.argv[1]))); T = json.load(open(sys.argv[2]))
segs = [dict(s, a=tuple(s['a']), b=tuple(s['b'])) for s in T['segs']]
isl = islands(B.pads, segs, T['vias'])
tot = 0
for net, groups in sorted(isl.items()):
    g = [x for x in groups if any(i[0] == 'P' for i in x)]
    if len(g) > 1: tot += len(g) - 1; print(net, len(g) - 1, [sorted({str(B.pads[i[1]]['ref']) + '.' + B.pads[i[1]]['num'] for i in x if i[0] == 'P'})[:4] for x in g][:6])
print('missing connections', tot)
