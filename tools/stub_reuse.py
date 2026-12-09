"""Patch a DBPro game exe stub so it extracts its engine (_virtual.dat, 39 plugin DLLs) into %TEMP% once and
reuses that folder on later launches, instead of a new %TEMP%\\dbpdataN every time.

usage: python stub_reuse.py <in.exe> [<out.exe>] [--cave cave.obj]

Why: freshly written DLLs are scanned by the antivirus on first load (~1.2 s per launch here) and writing and
unpacking take ~0.7 s more; the stub also leaves a 28 MB folder behind every time the game is killed.

What changes (the stub of BIMA / FPSC games, checked byte by byte before patching):
- 0x401810 "pick the first free dbpdataN, create it"  -> jmp ChooseFolder: folder %TEMP%\\dbpbh_<exe size>_<exe time>;
  if it holds the marker bh_<N> where N = number of files in it, extraction is skipped (FLAG = 1).
- the two "delete every file in the new folder" calls after choosing it (0x401d4f, 0x401e1f) -> nop.
- call 0x402730 "copy overlay to _virtual.pck" -> CopyPck: skipped when FLAG.
- call 0x402960 "unpack _virtual.pck into the folder" -> Unpack: skipped when FLAG; otherwise old markers are
  deleted first and bh_<N> is written after a successful unpack.
- the two exit calls that delete the extracted files (0x402184, 0x40218b) -> nop (they also free memory at exit).
If anything in the folder goes missing, the file count no longer matches the marker and the next launch extracts again.
Code goes into the zero slack of .text (VirtualSize 0x1438e, raw 0x15000); the overlay at 0x1F000 does not move.
The cave code is cave.c next to this script, compiled with: cl /c /O1 /GS- /Gs999999 /Zl cave.c
"""
import struct, sys, os

TEXT_RVA, TEXT_RAW = 0x1000, 0x1000
BASE = 0x400000
STR_AT = 0x415400
STRINGS = [(0x415400, b'dbpbh_%08x_%08x\0'), (0x415410, b'%s\\*\0'), (0x415418, b'%s\\bh_%d\0'),
           (0x415428, b'%s\\%s\0'), (0x415430, b'%s\\bh_*\0')]
CODE_AT = 0x415440
FLAG_VA = 0x41d980

# expected original bytes at each patch site
SITES = {
    0x401810: bytes.fromhex('81ec08010000'),        # sub esp, 0x108
    0x401d4f: bytes.fromhex('e81cf9ffff'),          # call 0x401670
    0x401e1f: bytes.fromhex('e84cf8ffff'),          # call 0x401670
    0x401ea2: bytes.fromhex('e889080000'),          # call 0x402730
    0x401f08: bytes.fromhex('e8530a0000'),          # call 0x402960
    0x402184: bytes.fromhex('e877030000'),          # call 0x402500
    0x40218b: bytes.fromhex('e8f0040000'),          # call 0x402680
}


def coff_functions(path):
    """Raw bytes of each function of an MSVC x86 .obj (one COMDAT section per function); refuses relocations."""
    d = open(path, 'rb').read()
    nsec, symptr, nsym = struct.unpack_from('<H', d, 2)[0], *struct.unpack_from('<II', d, 8)
    secs = []
    for i in range(nsec):
        o = 20 + i * 40
        name = d[o:o + 8].rstrip(b'\0')
        size, rawptr, relptr = struct.unpack_from('<III', d, o + 16)
        nrel = struct.unpack_from('<H', d, o + 32)[0]
        secs.append((name, d[rawptr:rawptr + size], nrel))
    strtab = symptr + nsym * 18
    out, i = {}, 0
    while i < nsym:
        o = symptr + i * 18
        raw = d[o:o + 8]
        name = (d[strtab + struct.unpack_from('<I', raw, 4)[0]:].split(b'\0')[0] if raw[:4] == b'\0\0\0\0' else raw.rstrip(b'\0')).decode()
        value, sec = struct.unpack_from('<Ih', d, o + 8)
        typ, cls, aux = d[o + 14] | d[o + 15] << 8, d[o + 16], d[o + 17]
        if cls == 2 and typ == 0x20 and sec > 0:
            sname, data, nrel = secs[sec - 1]
            if sname == b'.text$mn':
                if nrel: raise SystemExit(f'{name}: {nrel} relocations in code, cannot place it')
                out[name] = data[value:]
        i += 1 + aux
    return out


def rel32(frm, to): return struct.pack('<i', to - (frm + 5))


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    cave = sys.argv[sys.argv.index('--cave') + 1] if '--cave' in sys.argv else os.path.join(os.path.dirname(__file__), 'stub_cave', 'cave.obj')
    if '--cave' in sys.argv: args.remove(cave)
    src = args[0]; dst = args[1] if len(args) > 1 else src
    b = bytearray(open(src, 'rb').read())
    off = lambda va: va - BASE - TEXT_RVA + TEXT_RAW

    if b[off(SITES[0x401810][0] and 0x401810):off(0x401810) + 5][:1] == b'\xe9':
        print('already patched'); return
    for va, exp in SITES.items():
        if bytes(b[off(va):off(va) + len(exp)]) != exp:
            raise SystemExit(f'unexpected bytes at {va:#x}: {bytes(b[off(va):off(va)+len(exp)]).hex()} (want {exp.hex()})')

    fn = coff_functions(cave)
    need = ['_ChooseFolder', '@CopyPck@16', '@Unpack@12']
    for n in need:
        if n not in fn: raise SystemExit(f'{n} missing in {cave}')
    # place strings and functions
    if any(b[off(STR_AT):off(0x416000 - 1)]): raise SystemExit('slack of .text is not empty')
    for va, s in STRINGS: b[off(va):off(va) + len(s)] = s
    at, addr = CODE_AT, {}
    for n in need:
        code = fn[n]; addr[n] = at
        b[off(at):off(at) + len(code)] = code
        at = (at + len(code) + 15) & ~15
    if at > BASE + 0x16000: raise SystemExit('cave too big')

    # hooks
    p = lambda va, data: b.__setitem__(slice(off(va), off(va) + len(data)), data)
    p(0x401810, b'\xe9' + rel32(0x401810, addr['_ChooseFolder']))
    p(0x401d4f, b'\x90' * 5)
    p(0x401e1f, b'\x90' * 5)
    p(0x401ea2, b'\xe8' + rel32(0x401ea2, addr['@CopyPck@16']))
    p(0x401f08, b'\xe8' + rel32(0x401f08, addr['@Unpack@12']))
    p(0x402184, b'\x90' * 5)
    p(0x40218b, b'\x90' * 5)

    # section sizes: .text VirtualSize covers the cave, .data VirtualSize covers FLAG
    pe = struct.unpack_from('<I', b, 0x3c)[0]
    nsec = struct.unpack_from('<H', b, pe + 6)[0]; opt = struct.unpack_from('<H', b, pe + 20)[0]
    for i in range(nsec):
        o = pe + 24 + opt + i * 40
        name = bytes(b[o:o + 8]).rstrip(b'\0')
        if name == b'.text': struct.pack_into('<I', b, o + 8, at - BASE - TEXT_RVA)
        if name == b'.data':
            vs, rva = struct.unpack_from('<II', b, o + 8)
            if BASE + rva + vs <= FLAG_VA: struct.pack_into('<I', b, o + 8, FLAG_VA + 16 - BASE - rva)
    open(dst, 'wb').write(b)
    print(f'patched {dst}: ChooseFolder {addr["_ChooseFolder"]:#x}, CopyPck {addr["@CopyPck@16"]:#x}, Unpack {addr["@Unpack@12"]:#x}, cave ends {at:#x}')


if __name__ == '__main__':
    main()
