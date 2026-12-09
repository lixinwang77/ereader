import sexpdata as sx, os
from sexpdata import Symbol as S
LIBDIR='/usr/share/kicad/symbols'
_cache={}
def lib(name):
    if name not in _cache:
        _cache[name]=sx.loads(open(f'{LIBDIR}/{name}.kicad_sym').read())
    return _cache[name]
def find(tree,name):
    for e in tree[1:]:
        if isinstance(e,list) and e and e[0]==S('symbol') and e[1]==name: return e
    raise KeyError(name)
def get(libname,name):
    t=lib(libname); s=find(t,name)
    ext=[e for e in s if isinstance(e,list) and e and e[0]==S('extends')]
    if ext:
        parent=get(libname,ext[0][1])
        # take parent's body, child's properties
        props={e[1]:e for e in s if isinstance(e,list) and e and e[0]==S('property')}
        new=[S('symbol'),name]
        for e in parent[2:]:
            if isinstance(e,list) and e and e[0]==S('property') and e[1] in props: new.append(props[e[1]])
            elif isinstance(e,list) and e and e[0]==S('symbol'):
                sub=list(e); sub[1]=sub[1].replace(parent[1],name,1); new.append(sub)
            else: new.append(e)
        return new
    return s
def pins(sym):
    out=[]
    def walk(e,unit):
        for c in e:
            if isinstance(c,list) and c:
                if c[0]==S('symbol'):
                    nm=c[1]; parts=nm.rsplit('_',2); u=int(parts[-2]); conv=int(parts[-1])
                    if conv in (0,1): walk(c,u)
                elif c[0]==S('pin'):
                    at=[x for x in c if isinstance(x,list) and x[0]==S('at')][0]
                    name=[x for x in c if isinstance(x,list) and x[0]==S('name')][0][1]
                    num=[x for x in c if isinstance(x,list) and x[0]==S('number')][0][1]
                    hidden=any(x==S('hide') for x in c)
                    out.append(dict(name=name,num=num,x=at[1],y=at[2],rot=at[3] if len(at)>3 else 0,type=str(c[1]),unit=unit,hidden=hidden))
    walk(sym,0); return out
