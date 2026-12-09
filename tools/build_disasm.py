"""Rebuild relocated code image from DBPro _virtual.dat and produce annotated disassembly.
Reloc types (empirically): 1=plugin func idx (table6), 2=string literal idx (table7), 3=variable offset (data space),
4=immediate constant (value as-is), 5=code offset (abs target; rel32 for jmp/jcc/call).
Usage: python build_disasm.py <_virtual.dat> <parsed_dir> <out_dir>"""
import struct, sys, numpy as np, capstone, os, re, pickle
vd, pdir, out = sys.argv[1:4]
d=open(vd,'rb').read()
n=struct.unpack_from('<I',d,0x5a5)[0]; o=0x5a9
off=np.frombuffer(d,'<u4',n,o); typ=np.frombuffer(d,'<u4',n,o+4*n); val=np.frombuffer(d,'<u4',n,o+8*n)
code=bytearray(open(os.path.join(pdir,'code.bin'),'rb').read())
funcs=[l.rstrip('\n').split('\t')[2] for l in open(os.path.join(pdir,'table6.txt'),encoding='utf-8')]
strs=[eval(l.rstrip('\n').split('\t',1)[1]) for l in open(os.path.join(pdir,'table7.txt'),encoding='utf-8')]
CB=0x10000000; VB=0x20000000; SB=0x30000000; FB=0x40000000
sym={}
for a,t,v in zip(off.tolist(),typ.tolist(),val.tolist()):
    if t==1: x=FB+v*16; sym[a]=('F',v)
    elif t==2: x=SB+v*16; sym[a]=('S',v)
    elif t==3: x=VB+v; sym[a]=('V',v)
    elif t==4: x=v; sym[a]=('K',v)
    elif t==5:
        op=code[a-1]; op2=code[a-2]
        if op in (0xe8,0xe9) or (op2==0x0f and 0x80<=op<=0x8f): x=(v-(a+4))&0xffffffff
        else: x=CB+v
        sym[a]=('C',v)
    struct.pack_into('<I',code,a,x&0xffffffff)
open(os.path.join(out,'code_relocated.bin'),'wb').write(code)
pickle.dump(sym,open(os.path.join(out,'relocs.pkl'),'wb'))
md=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_32)
md.skipdata=True
def ann(ins):
    c=[]
    for a in range(ins.address-CB, ins.address-CB+ins.size-3):
        s=sym.get(a)
        if not s: continue
        k,v=s
        if k=='F': c.append('CALLDLL '+funcs[v])
        elif k=='S': c.append('STR '+repr(strs[v])[:80])
        elif k=='V': c.append(f'var_{v:x}')
        elif k=='C': c.append(f'-> L_{v:x}')
    return ' ; '+' | '.join(c) if c else ''
with open(os.path.join(out,'engine_disasm.txt'),'w',encoding='utf-8') as f:
    for ins in md.disasm(bytes(code),CB):
        ops=re.sub(r'0x2([0-9a-f]{7})\b',lambda m:'var_%x'%int(m.group(1),16),ins.op_str)
        f.write(f'{ins.address-CB:06x}: {ins.mnemonic} {ops}{ann(ins)}\n')
print('done')
