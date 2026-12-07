import xml.etree.ElementTree as ET, csv, collections, re, sys
t=ET.parse('out/net.xml'); net={}
for n in t.findall('.//nets/net'):
    for x in n.findall('node'): net[(x.get('ref'),x.get('pin'))]=n.get('name').lstrip('/')
exp={('U10','27'):'IO0',('U10','12'):'EPD_RST',('U10','17'):'EPD_DC',('U10','18'):'EPD_CS',('U10','19'):'EPD_DIN',('U10','20'):'EPD_SCK',('U10','21'):'EPD_BUSY',
 ('U10','4'):'KEY_PREV',('U10','7'):'KEY_POWER',('U10','22'):'SD_CLK',('U10','13'):'USB_DN',('U10','14'):'USB_DP',('P1','9'):'EPD_BUSY',('P1','14'):'EPD_DIN',
 ('Q1','1'):'GDR',('P1','2'):'GDR',('P1','3'):'RESE',('Q1','2'):'RESE',('L1','2'):'SWN',('Q1','3'):'SWN',('P1','21'):'PREVGH',('P1','23'):'PREVGL',
 ('U12','5'):'+3V3',('U12','1'):'VSYS',('Q10','2'):'VSYS',('Q10','3'):'VBAT_SW',('U11','5'):'VBAT_CELL',('J12','4'):'SD_3V3',('P1','15'):'EPD_3V3'}
bad=[(k,net.get(k),v) for k,v in exp.items() if net.get(k)!=v]
print('mismatch',bad); 
g=collections.OrderedDict()
for c in t.findall('.//components/comp'):
    ref=c.get('ref'); val=c.findtext('value'); fp=c.findtext('footprint') or ''
    lcsc=next((p.get('value') for p in c.findall('.//property') if p.get('name')=='LCSC'),'')
    g.setdefault((val,fp,lcsc),[]).append(ref)
def key(r): m=re.match(r'([A-Z#]+)(\d+)',r); return (m.group(1),int(m.group(2)))
with open('out/BOM.csv','w',newline='',encoding='utf-8-sig') as fh:
    w=csv.writer(fh); w.writerow(['Designator','Qty','Value','Footprint','LCSC'])
    for (val,fp,l),refs in sorted(g.items(),key=lambda kv:key(sorted(kv[1],key=key)[0])): w.writerow([','.join(sorted(refs,key=key)),len(refs),val,fp.split(':')[-1],l])
print('bom lines',len(g), 'parts',sum(len(v) for v in g.values()))
