import json, sys
sys.path.insert(0, '/Users/wlx/Projects/ereader/hardware/main-board-v0.2/lceda')
from common import mm
from geom import LAYERS
D = json.load(open(sys.argv[1]))
segs = [dict(net=l['Net'] or '', layer=l['Layer'], w=mm(l['LineWidth']), a=(mm(l['StartX']), mm(l['StartY'])), b=(mm(l['EndX']), mm(l['EndY']))) for l in D['lines'] if l['Layer'] in LAYERS]
vias = [dict(net=v['Net'] or '', x=mm(v['X']), y=mm(v['Y']), d=mm(v['Diameter']), h=mm(v['HoleDiameter'])) for v in D['vias']]
json.dump({'segs': segs, 'vias': vias}, open(sys.argv[2], 'w'))
