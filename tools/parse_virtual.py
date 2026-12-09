"""Parser for DBPro _virtual.dat (CEXEBlock::Load at 0x405d90 in DBPro stub, 2008 build).
Usage: python parse_virtual.py <_virtual.dat> <outdir>"""
import struct, sys, os, json
d=open(sys.argv[1],'rb').read(); out=sys.argv[2]; os.makedirs(out,exist_ok=True)
p=0
def dw():
    global p; v=struct.unpack_from('<I',d,p)[0]; p+=4; return v
def blk(n):
    global p; b=d[p:p+n]; p+=n; return b
def dws(n):
    global p; a=list(struct.unpack_from('<%dI'%n,d,p)); p+=4*n; return a
def strs(n):
    r=[]
    for _ in range(n):
        l=dw(); r.append(blk(l).decode('latin1'))
    return r
H={}
H['h08'],H['h0c'],H['h10'],H['h14']=dw(),dw(),dw(),dw()
H['appname']=blk(0x100).split(b'\0')[0].decode('latin1')
nd=dw(); H['dll_a']=dws(nd); H['dlls']=strs(nd); H['dll_b']=dws(nd)
nc=dw(); H['cmd_count']=nc; ca=dws(nc); cb=dws(nc); cc=dws(nc)
ns=dw(); cmds=strs(ns)
H['code_size']=cs=dw(); H['code_off']=p; code=blk(cs)
n6=dw(); a6=dws(n6); s6=strs(n6)
n7=dw(); s7=strs(n7)
n8=dw(); H['n8_off']=p; b8=blk(n8*10); s8=strs(n8)
H['v90'],H['v9c']=dw(),dw(); na=dw(); aa=dws(na); ab=dws(na)
nb=dw(); H['tail_off']=p; tail=blk(nb)
H['end']=p; H['filelen']=len(d)
H.update(n6=n6,n7=n7,n8=n8,na=na,nb=nb,ns=ns)
open(os.path.join(out,'code.bin'),'wb').write(code)
open(os.path.join(out,'tail.bin'),'wb').write(tail)
with open(os.path.join(out,'commands.txt'),'w',encoding='utf-8') as f:
    for i,s in enumerate(cmds): f.write(f'{i}\t{s}\n')
with open(os.path.join(out,'table6.txt'),'w',encoding='utf-8') as f:
    for i,(a,s) in enumerate(zip(a6,s6)): f.write(f'{i}\t{a:#x}\t{s}\n')
with open(os.path.join(out,'table7.txt'),'w',encoding='utf-8') as f:
    for i,s in enumerate(s7): f.write(f'{i}\t{s!r}\n')
with open(os.path.join(out,'table8.txt'),'w',encoding='utf-8') as f:
    for i,s in enumerate(s8): f.write(f'{i}\t{b8[i*10:i*10+10].hex()}\t{s!r}\n')
json.dump({'cmd_a':ca[:50],'cmd_b':cb[:50],'cmd_c':cc[:50],'aa':aa[:50],'ab':ab[:50]},open(os.path.join(out,'tables_head.json'),'w'))
json.dump(H,open(os.path.join(out,'header.json'),'w'),indent=1)
print(json.dumps({k:v for k,v in H.items() if not isinstance(v,list)},indent=1)); print('dlls',H['dlls'])
