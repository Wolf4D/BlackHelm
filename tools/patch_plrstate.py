"""Add FPI actions `saveplrstate` and `loadplrstate` to a BIMA v3.5 exe that already has the portalblock patch.

Both call BlackHelm.dll BH_PlrState(id, codebase, &table, count, 0) through the DLL slot the portalblock patch
loads (237). The table (in the cave, after the code) holds the addresses of the engine globals the DLL reads and writes
(PS_VARS, one reloc type 3 each: DBPro globals are not one contiguous table). To give weapons the DLL calls engine
subroutines at codebase + offset (codebase = run-time address of code offset 0, found with call/pop in the cave).

  1. Keywords: the portalblock init cave ends with `jmp SITE_INIT_RET`; that jump goes to cave D, which sets
     actword$(1901) = "saveplrstate", actword$(1902) = "loadplrstate" and jumps on.
  2. Dispatcher: the final `jmp endselect` (0x193456) points at the portalblock cave B; it is pointed at cave C,
     which handles 1901/1902 and passes every other ID on to cave B.
  3. Level load: SITE_PRELOAD (start of the gun load loop) jumps to cave E, which calls BH_PlrState(1903) so the DLL
     marks the guns in plrstate.ini as needed; they are then loaded like guns placed on the map.
Usage: python patch_plrstate.py <in exe> <out exe>   (already patched -> copied as is)
"""
import sys, os, bisect
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dbpro_exe as D
from patch_portalblock import (Asm, add_lit, find_func, set_rel, EXPECT_VERSION, SITE_INIT_RET, SITE_DISPATCH_JMP,
                               END_SELECT, VAR_ACTWORD, DLL_SLOT)

ACT_SAVE, ACT_LOAD = 1901, 1902
ACT_PRELOAD = 1903       # not an FPI word: id passed by the level-load hook
# level load: after the engine marks the guns this level needs (gun(id) +0x10 = 1, from the start slots and the
# entities), the loop at SITE_PRELOAD loads the marked ones. The hook lets the DLL mark the guns in plrstate.ini first.
SITE_PRELOAD = 0x298fa2  # mov eax,1 (start of the gun load loop)
# variables the DLL needs, in this order (PlrState.inc PS_* indexes); DBPro globals are not one table
PS_VARS = [0x595, 0x904, 0x759, 0x749, 0x751, 0x489, 0x131c, 0x1435, 0x4ad6, 0x2a23, 0x411, 0x11d4]


def reloc_at(v, off):
    i = bisect.bisect_left(v['rel_off'], off)
    if i < len(v['rel_off']) and v['rel_off'][i] == off:
        return v['rel_typ'][i], v['rel_val'][i]
    return None


def patch(v):
    assert EXPECT_VERSION in v['lits'], 'not BIMA v3.5 _virtual.dat'
    if b'saveplrstate' in v['lits']:
        return None
    assert b'portalblock' in v['lits'], 'needs the portalblock patch first (patch_portalblock.py)'
    code = v['code']
    r = reloc_at(v, SITE_DISPATCH_JMP + 1)
    assert r and r[0] == 5, 'dispatcher jump not patched'
    caveB = r[1]
    init_jmp = [off - 1 for off, t, val in zip(v['rel_off'], v['rel_typ'], v['rel_val'])
                if t == 5 and val == SITE_INIT_RET and code[off - 1] == 0xe9]
    assert len(init_jmp) == 1, 'portalblock init cave not found'
    init_jmp = init_jmp[0]

    f_equss = find_func(v, '?EquateSS@@YAKKK@Z')
    f_calldll5 = find_func(v, '?_CallDLL@@YAXHKKKKKK@Z', dll_from='?CallDLL@@YAKHKK@Z')
    l_save = add_lit(v, 'saveplrstate')
    l_load = add_lit(v, 'loadplrstate')
    l_fn = add_lit(v, 'BH_PlrState')

    # ---- cave D: keywords ----
    caveD = len(code)
    d = Asm(caveD)
    for act, lit in ((ACT_SAVE, l_save), (ACT_LOAD, l_load)):
        d.mov_eax_var(VAR_ACTWORD); d.mov_eax_elem_imm(act)
        d.push_eax(); d.push_str(lit); d.raw('ff30')          # push dword [eax] (old string)
        d.call_func(f_equss); d.add_esp(8)
        d.pop_ecx(); d.mov_ptr_ecx_eax()
    d.jmp_code(SITE_INIT_RET)

    # ---- cave C: dispatcher ----
    caveC = caveD + len(d.b)
    c = Asm(caveC)
    c.cmp_eax(ACT_SAVE); c.raw('740c')                        # je +12 -> handler (skip cmp, je, jmp)
    c.cmp_eax(ACT_LOAD); c.raw('7405')                        # je +5
    c.jmp_code(caveB)
    # handler: BH_PlrState(id, codebase, &table, count, 0); table = addresses of PS_VARS (reloc type 3 each)
    c.push_imm(0)
    c.push_imm(len(PS_VARS))
    c.raw('e800000000')                                       # call $+5
    pop_at = c.pc
    c.raw('59')                                               # pop ecx  (= run-time address of pop_at)
    c.raw('8d91'); tbl_disp = len(c.b); c.i32(0)              # lea edx, [ecx + (table - pop_at)]
    c.raw('52')                                               # push edx
    c.raw('81e9'); c.i32(pop_at)                              # sub ecx, pop_at  -> code base
    c.raw('51')                                               # push ecx
    c.push_eax()                                              # action id
    c.push_str(l_fn); c.push_imm(DLL_SLOT)
    c.call_func(f_calldll5); c.add_esp(28)
    c.jmp_code(END_SELECT)
    table = c.pc
    c.b[tbl_disp:tbl_disp + 4] = (table - pop_at).to_bytes(4, 'little')
    for var in PS_VARS:
        c.r32(3, var)

    # ---- cave E: level load, before the gun load loop: BH_PlrState(1903, ...) marks the carried guns ----
    caveE = caveC + len(c.b)
    e = Asm(caveE)
    e.raw('60')                                               # pushad
    e.push_imm(0)
    e.push_imm(len(PS_VARS))
    e.raw('e800000000')                                       # call $+5
    pop2 = e.pc
    e.raw('59')
    e.raw('8d91'); e.i32(table - pop2)                        # lea edx, [ecx + (table - pop2)]
    e.raw('52')
    e.raw('81e9'); e.i32(pop2)
    e.raw('51')
    e.push_imm(ACT_PRELOAD)
    e.push_str(l_fn); e.push_imm(DLL_SLOT)
    e.call_func(f_calldll5); e.add_esp(28)
    e.raw('61')                                               # popad
    e.raw('b801000000')                                       # original: mov eax,1
    e.jmp_code(SITE_PRELOAD + 5)
    assert code[SITE_PRELOAD:SITE_PRELOAD + 5].hex() == 'b801000000', 'preload site mismatch'
    assert not any(SITE_PRELOAD <= o < SITE_PRELOAD + 5 for o in v['rel_off'][bisect.bisect_left(v['rel_off'], SITE_PRELOAD):][:2])
    code[SITE_PRELOAD:SITE_PRELOAD + 5] = bytes.fromhex('e9ffffffff')

    code += d.b + c.b + e.b
    set_rel(v, d.rel + c.rel + e.rel + [(init_jmp + 1, 5, caveD), (SITE_DISPATCH_JMP + 1, 5, caveC),
                                         (SITE_PRELOAD + 1, 5, caveE)])
    return caveD, caveC


if __name__ == '__main__':
    src, dst = sys.argv[1], sys.argv[2]
    ex = D.read_exe(src)
    e = D.get_entry(ex, '_virtual.dat')
    v = D.parse_virtual(e[1])
    r = patch(v)
    if r is None:
        print('already patched: %s' % src)
    else:
        e[1] = D.write_virtual(v)
        print('patched -> %s  caveD=%#x caveC=%#x code=%#x' % (dst, r[0], r[1], len(v['code'])))
    if r is not None or os.path.abspath(src) != os.path.abspath(dst):
        D.write_exe(ex, dst)
