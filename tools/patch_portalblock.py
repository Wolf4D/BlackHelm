"""Add FPI action `portalblock=X` to a BIMA v3.5 FPSC-Game.exe.

What it does (all offsets are code offsets inside _virtual.dat, BIMA v3.5 / 13/07/2025):
  1. Keyword init subroutine end (0x13e694): jump to cave A, which
       - sets actword$(1900) = "portalblock"   (ID 1900 is unused; parser loops 0..1984)
       - if DLL slot 237 is empty: load dll "BlackHelm.dll", 237
  2. Action dispatcher (select chain 0x191776..0x193456): the final `jmp endselect` (0x193456)
     goes to cave B, which on ID 1900 calls
       BH_PortalBlock(e, entityelement(e).x, .y, .z, aiactionseq(seq).value)  via _CallDLL (slot 237)
Usage: python patch_portalblock.py <in FPSC-Game.exe> <out exe>
"""
import struct, sys, bisect
sys.path.insert(0, __import__('os').path.dirname(__file__))
import dbpro_exe as D

# ---- v3.5 constants (verified in disasm_v35/engine_disasm.txt) ----
EXPECT_VERSION = b'v3.5'
SITE_INIT = 0x13e694          # mov dword ptr [var_10], 0x3cbc  (10 bytes)
SITE_INIT_RET = 0x13e69e
SITE_DISPATCH_JMP = 0x193456  # jmp L_247afd (E9 rel32)
END_SELECT = 0x247afd
VAR_ACTWORD = 0x31d           # actword$() array var
VAR_AIACTSEQ = 0x325          # aiactionseq() array var
VAR_SEQ = 0x2f47              # seq
VAR_ENTEL = 0x411             # entityelement() array var
VAR_E = 0x10f4                # e
VAR_LINE = 0x10
OFF_ACT_VALUE = 4             # aiactionseq().value  (float)
OFF_ENT_X, OFF_ENT_Y, OFF_ENT_Z = 0x444, 0x448, 0x44c
NEW_ACT_ID = 1900
DLL_SLOT = 237


class Asm:
    """Tiny x86 emitter producing DBPro relocations (type, value) at absolute code offsets."""
    def __init__(s, base):
        s.base = base; s.b = bytearray(); s.rel = []
    @property
    def pc(s): return s.base + len(s.b)
    def raw(s, h): s.b += bytes.fromhex(h)
    def r32(s, typ, val):                     # relocated dword placeholder
        s.rel.append((s.pc, typ, val)); s.b += b'\xff\xff\xff\xff'
    def i32(s, v): s.b += struct.pack('<I', v & 0xffffffff)
    # instructions
    def mov_eax_var(s, var): s.raw('a1'); s.r32(3, var)
    def mov_ebx_var(s, var): s.raw('8b1d'); s.r32(3, var)
    def eax_elem_ebx(s): s.raw('8b0498')                  # mov eax,[eax+ebx*4]
    def mov_eax_elem_imm(s, idx): s.raw('8b80'); s.i32(idx * 4)  # mov eax,[eax+idx*4]
    def push_eax(s): s.raw('50')
    def pop_ecx(s): s.raw('59')
    def push_imm(s, v): s.raw('68'); s.i32(v)
    def push_str(s, lit): s.raw('68'); s.r32(2, lit)
    def push_deref_eax(s, disp): s.raw('ffb0'); s.i32(disp)    # push dword [eax+disp32]
    def push_var(s, var): s.raw('ff35'); s.r32(3, var)
    def call_func(s, fidx): s.raw('bb'); s.r32(1, fidx); s.raw('ffd3')
    def add_esp(s, n): s.raw('83c4'); s.b.append(n)
    def mov_ptr_ecx_eax(s): s.raw('8901')
    def test_eax(s): s.raw('85c0')
    def cmp_eax(s, v): s.raw('3d'); s.i32(v)
    def jne_code(s, tgt): s.raw('0f85'); s.r32(5, tgt)
    def jmp_code(s, tgt): s.raw('e9'); s.r32(5, tgt)
    def mov_var_imm(s, var, imm):              # mov dword ptr [var], imm (imm as type-4 reloc like DBPro)
        s.raw('c705'); s.r32(3, var); s.r32(4, imm)
    def jnz_short(s): s.raw('75'); s.b.append(0); return len(s.b) - 1
    def fix_short(s, at): s.b[at] = len(s.b) - at - 1


def add_lit(v, text):
    b = text.encode('latin1')
    v['lits'].append(b); return len(v['lits']) - 1


def find_func(v, name, dll_from=None):
    nb = name.encode()
    if nb in v['func_name']:
        return v['func_name'].index(nb)
    dll = v['func_dll'][v['func_name'].index(dll_from.encode())]
    v['func_name'].append(nb); v['func_dll'].append(dll)
    return len(v['func_name']) - 1


def set_rel(v, items):
    """Replace/insert relocations; items: list of (off, typ, val); typ None = delete."""
    offs, typs, vals = v['rel_off'], v['rel_typ'], v['rel_val']
    for off, typ, val in items:
        i = bisect.bisect_left(offs, off)
        exists = i < len(offs) and offs[i] == off
        if typ is None:
            if exists: del offs[i]; del typs[i]; del vals[i]
        elif exists:
            typs[i] = typ; vals[i] = val
        else:
            offs.insert(i, off); typs.insert(i, typ); vals.insert(i, val)


def patch(v):
    assert EXPECT_VERSION in v['lits'], 'not BIMA v3.5 _virtual.dat'
    code = v['code']
    assert code[SITE_INIT:SITE_INIT + 10].hex() == 'c705ffffffffffffffff', 'init site mismatch'
    assert code[SITE_DISPATCH_JMP:SITE_DISPATCH_JMP + 5].hex() == 'e9ffffffff', 'dispatch site mismatch'
    assert NEW_ACT_ID * 4 < 0x10000000

    f_equss = find_func(v, '?EquateSS@@YAKKK@Z')
    f_dllload = find_func(v, '?DLLLoad@@YAXKH@Z')
    f_dllexist = find_func(v, '?DLLExist@@YAHH@Z')
    f_calldll5 = find_func(v, '?_CallDLL@@YAXHKKKKKK@Z', dll_from='?CallDLL@@YAKHKK@Z')
    l_kw = add_lit(v, 'portalblock')
    l_dll = add_lit(v, 'BlackHelm.dll')
    l_fn = add_lit(v, 'BH_PortalBlock')

    # ---- cave A: keyword + dll load ----
    caveA = len(code)
    a = Asm(caveA)
    a.mov_eax_var(VAR_ACTWORD); a.mov_eax_elem_imm(NEW_ACT_ID)
    a.push_eax()                      # element ptr
    a.push_str(l_kw)                  # src
    a.raw('ff30')                     # push dword [eax]  (old string)
    a.call_func(f_equss); a.add_esp(8)
    a.pop_ecx(); a.mov_ptr_ecx_eax()
    a.push_imm(DLL_SLOT); a.call_func(f_dllexist); a.add_esp(4)
    a.test_eax(); j = a.jnz_short()
    a.push_imm(DLL_SLOT); a.push_str(l_dll); a.call_func(f_dllload); a.add_esp(8)
    a.fix_short(j)
    a.mov_var_imm(VAR_LINE, 0x3cbc)   # original instruction
    a.jmp_code(SITE_INIT_RET)

    # ---- cave B: dispatcher case ----
    caveB = caveA + len(a.b)
    b = Asm(caveB)
    b.cmp_eax(NEW_ACT_ID); b.jne_code(END_SELECT)
    b.mov_eax_var(VAR_AIACTSEQ); b.mov_ebx_var(VAR_SEQ); b.eax_elem_ebx(); b.push_deref_eax(OFF_ACT_VALUE)
    b.mov_eax_var(VAR_ENTEL); b.mov_ebx_var(VAR_E); b.eax_elem_ebx()
    b.push_deref_eax(OFF_ENT_Z); b.push_deref_eax(OFF_ENT_Y); b.push_deref_eax(OFF_ENT_X)
    b.push_var(VAR_E)
    b.push_str(l_fn); b.push_imm(DLL_SLOT)
    b.call_func(f_calldll5); b.add_esp(28)
    b.jmp_code(END_SELECT)

    code += a.b + b.b
    rel = [(o, t, val) for (o, t, val) in a.rel + b.rel]

    # ---- hook sites ----
    # init: jmp caveA ; 5x nop   (drop original relocs at +2 and +6)
    code[SITE_INIT:SITE_INIT + 10] = bytes.fromhex('e9ffffffff9090909090')
    rel += [(SITE_INIT + 2, None, 0), (SITE_INIT + 6, None, 0), (SITE_INIT + 1, 5, caveA)]
    # dispatcher: retarget final jmp
    rel += [(SITE_DISPATCH_JMP + 1, 5, caveB)]
    set_rel(v, rel)
    return caveA, caveB


if __name__ == '__main__':
    src, dst = sys.argv[1], sys.argv[2]
    ex = D.read_exe(src)
    e = D.get_entry(ex, '_virtual.dat')
    v = D.parse_virtual(e[1])
    ca, cb = patch(v)
    e[1] = D.write_virtual(v)
    D.write_exe(ex, dst)
    print('patched -> %s  caveA=%#x caveB=%#x code=%#x relocs=%d' % (dst, ca, cb, len(v['code']), len(v['rel_off'])))
