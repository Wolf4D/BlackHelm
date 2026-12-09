"""Disassemble an exported function of a DLL. Usage: dis_export.py dll name_substring [count]"""
import pefile,capstone,sys
pe=pefile.PE(sys.argv[1]); base=pe.OPTIONAL_HEADER.ImageBase
n=int(sys.argv[3]) if len(sys.argv)>3 else 60
md=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_32)
img=pe.get_memory_mapped_image()
for e in pe.DIRECTORY_ENTRY_EXPORT.symbols:
    if e.name and sys.argv[2] in e.name.decode():
        print('==',e.name.decode(),hex(base+e.address))
        for k,i in enumerate(md.disasm(img[e.address:e.address+n*8],base+e.address)):
            print(f'  {i.address:08x} {i.mnemonic} {i.op_str}')
            if k>=n: break
