"""Disassemble a VA range of a PE. Usage: dis_range.py pe start_hex end_hex"""
import pefile,capstone,sys
pe=pefile.PE(sys.argv[1]); base=pe.OPTIONAL_HEADER.ImageBase; img=pe.get_memory_mapped_image()
s=int(sys.argv[2],16); e=int(sys.argv[3],16)
md=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_32)
for i in md.disasm(img[s-base:e-base],s): print(f'{i.address:08x} {i.mnemonic} {i.op_str}')
