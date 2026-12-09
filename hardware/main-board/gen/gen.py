import uuid, sexpdata as sx
from sexpdata import Symbol as S
from libload import get, pins as libpins

def U(): return str(uuid.uuid4())
ROOT=U(); PROJ='ereader-main'
def q(s): return '"'+str(s).replace('\\','\\\\').replace('"','\\"')+'"'
def f(v): 
    v=round(float(v),4); return ('%g'%v)

# ---------- custom symbols ----------
def rect_symbol(name, left, right, top=(), bottom=(), w=10.16, ref='U', value=None, fp=''):
    """left/right: list of (num,name,type) top->bottom; top/bottom: list of (num,name,type) left->right"""
    n=max(len(left),len(right),1); h=(n+1)*2.54
    h=max(h,5.08)
    y0=h/2
    lines=[f'(symbol {q(name)} (pin_names (offset 1.016)) (in_bom yes) (on_board yes)',
           f'(property "Reference" {q(ref)} (at 0 {f(y0+2.54)} 0) (effects (font (size 1.27 1.27))))',
           f'(property "Value" {q(value or name)} (at 0 {f(-y0-2.54)} 0) (effects (font (size 1.27 1.27))))',
           f'(property "Footprint" {q(fp)} (at 0 0 0) (effects (font (size 1.27 1.27)) hide))',
           f'(property "Datasheet" "" (at 0 0 0) (effects (font (size 1.27 1.27)) hide))',
           f'(symbol {q(name+"_0_1")} (rectangle (start {f(-w/2)} {f(y0)}) (end {f(w/2)} {f(-y0)}) (stroke (width 0.254) (type default)) (fill (type background))))',
           f'(symbol {q(name+"_1_1")}']
    pl=[]
    for i,(num,nm,t) in enumerate(left):
        y=y0-2.54*(i+1); x=-w/2-2.54
        lines.append(f'(pin {t} line (at {f(x)} {f(y)} 0) (length 2.54) (name {q(nm)} (effects (font (size 1.27 1.27)))) (number {q(num)} (effects (font (size 1.27 1.27)))))')
    for i,(num,nm,t) in enumerate(right):
        y=y0-2.54*(i+1); x=w/2+2.54
        lines.append(f'(pin {t} line (at {f(x)} {f(y)} 180) (length 2.54) (name {q(nm)} (effects (font (size 1.27 1.27)))) (number {q(num)} (effects (font (size 1.27 1.27)))))')
    for i,(num,nm,t) in enumerate(bottom):
        x=-2.54*(len(bottom)-1)/2+2.54*i; y=-y0-2.54
        lines.append(f'(pin {t} line (at {f(x)} {f(y)} 90) (length 2.54) (name {q(nm)} (effects (font (size 1.27 1.27)))) (number {q(num)} (effects (font (size 1.27 1.27)))))')
    lines.append(')'); lines.append(')')
    return '\n'.join(lines)

CUSTOM={}
CUSTOM['TP4056']=rect_symbol('TP4056',
    left=[('4','VCC','power_in'),('8','CE','input'),('1','TEMP','input'),('2','PROG','passive')],
    right=[('5','BAT','power_out'),('7','~{CHRG}','open_collector'),('6','~{STDBY}','open_collector')],
    bottom=[('3','GND','power_in'),('9','EP','passive')], w=20.32, value='TP4056',
    fp='Package_SO:SOIC-8-1EP_3.9x4.9mm_P1.27mm_EP2.29x3mm')
CUSTOM['RT9080-33GJ5']=rect_symbol('RT9080-33GJ5',
    left=[('1','VIN','power_in'),('3','EN','input'),('4','NC','no_connect')],
    right=[('5','VOUT','power_out')], bottom=[('2','GND','power_in')], w=10.16,
    fp='Package_TO_SOT_SMD:TSOT-23-5')

def custom_pins(name):
    tree=sx.loads(CUSTOM[name]); return libpins(tree)

# ---------- schematic objects ----------
libsyms={}; items=[]; refs=set()
def need(libid):
    if libid in libsyms: return
    lib,name=libid.split(':')
    if lib=='ereader': txt=CUSTOM[name]
    else: txt=sx.dumps(get(lib,name))
    tree=sx.loads(txt); tree[1]=libid
    libsyms[libid]=sx.dumps(tree)
def pinlist(libid):
    lib,name=libid.split(':')
    return custom_pins(name) if lib=='ereader' else libpins(get(lib,name))

LABEL_ANG={0:180,180:0,90:270,270:90}
labelpos={}
def label(net,x,y,ang):
    key=(round(x,3),round(y,3))
    if key in labelpos:
        assert labelpos[key]==net,(net,labelpos[key],key); return
    labelpos[key]=net
    just='right' if ang in (180,270) else 'left'
    items.append(f'(label {q(net)} (at {f(x)} {f(y)} {ang}) (fields_autoplaced) (effects (font (size 1.27 1.27)) (justify {just})) (uuid {U()}))')

def place(ref,libid,value,x,y,nets,fp='',extra=None,hide_val=False):
    assert ref not in refs,ref; refs.add(ref); need(libid)
    pl=pinlist(libid)
    props=[('Reference',ref),('Value',value),('Footprint',fp),('Datasheet','~')]+list((extra or {}).items())
    pr=[]
    above=any(p['x']>0 and int(p['rot'])==180 for p in pl)
    top=max([p['y'] for p in pl]+[2.54])
    for i,(k,v) in enumerate(props):
        hide=' hide' if k not in ('Reference','Value') or (k=='Value' and hide_val) else ''
        if above:
            yy={'Reference':-top-8.89,'Value':-top-6.35}.get(k,0)
            pr.append(f'(property {q(k)} {q(v)} (at {f(x)} {f(y+yy)} 0) (effects (font (size 1.27 1.27)){hide}))')
        else:
            dy={'Reference':-1,'Value':1}.get(k,0)*1.27
            pr.append(f'(property {q(k)} {q(v)} (at {f(x+5.08 if k in ("Reference","Value") else x)} {f(y+dy)} 0) (effects (font (size 1.27 1.27)) (justify left){hide}))')
    pinu=' '.join(f'(pin {q(p["num"])} (uuid {U()}))' for p in pl)
    items.append(f'(symbol (lib_id {q(libid)}) (at {f(x)} {f(y)} 0) (unit 1) (in_bom yes) (on_board yes) (dnp no) (uuid {U()})\n  '+'\n  '.join(pr)+f'\n  {pinu}\n  (instances (project {q(PROJ)} (path "/{ROOT}" (reference {q(ref)}) (unit 1)))))')
    seen=set(); used=set()
    for p in pl:
        px=x+p['x']; py=y-p['y']; key=(round(px,3),round(py,3))
        net=nets.get(p['num'])
        if net is None and p['type']=='no_connect': net='NC'
        if key in seen:
            continue
        seen.add(key)
        # stacked pins share position: pick net from any of them
        if net is None:
            for p2 in pl:
                if (round(x+p2['x'],3),round(y-p2['y'],3))==key and nets.get(p2['num']): net=nets[p2['num']]
        if net is None: raise SystemExit(f'{ref} pin {p["num"]} {p["name"]} unassigned')
        if net=='NC':
            items.append(f'(no_connect (at {f(px)} {f(py)}) (uuid {U()}))')
        else:
            label(net,px,py,LABEL_ANG[int(p['rot'])])
    for k in nets: assert any(p['num']==k for p in pl),(ref,k)

def text(s,x,y,size=2.0):
    items.append(f'(text {q(s)} (at {f(x)} {f(y)} 0) (effects (font (size {size} {size}) bold) (justify left bottom)) (uuid {U()}))')

def write(path, title):
    out=[f'(kicad_sch (version 20230121) (generator eeschema)',f'(uuid {ROOT})','(paper "A1")',
         f'(title_block (title {q(title)}) (date "2026-12-07") (rev "v0.1") (company "ereader"))',
         '(lib_symbols']+[libsyms[k] for k in sorted(libsyms)]+[')']+items+[
         f'(sheet_instances (path "/" (page "1")))',')']
    open(path,'w').write('\n'.join(out))
