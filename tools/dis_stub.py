"""Disassemble the DBPro stub (the small x86 part at the start of a game exe).
Usage: python tools/dis_stub.py <FPSC-Game.exe> notes/stub_disasm.txt > notes/stub_imports.txt
The code goes to the given file, the sections and the imports to stdout. The same in every BIMA exe; not in git."""
import pefile, capstone, sys
pe=pefile.PE(sys.argv[1])
base=pe.OPTIONAL_HEADER.ImageBase
for s in pe.sections: print(s.Name, hex(base+s.VirtualAddress), hex(s.Misc_VirtualSize))
# imports
for e in pe.DIRECTORY_ENTRY_IMPORT:
    for i in e.imports: print('IMP',hex(i.address), e.dll.decode(), i.name.decode() if i.name else i.ordinal)
txt=pe.sections[0]
md=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_32)
code=txt.get_data()
with open(sys.argv[2],'w') as o:
    for ins in md.disasm(code, base+txt.VirtualAddress):
        o.write(f'{ins.address:08x}: {ins.bytes.hex():20s} {ins.mnemonic} {ins.op_str}\n')
