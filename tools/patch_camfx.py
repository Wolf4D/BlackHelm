"""Add the FPI action `camfx=X` to a BIMA v3.5 exe that already has the portalblock patch.

camfx=1 switches BlackHelm's camera motion (roll, bob, landing dip; Camera.inc) on, camfx=0 off. The action calls
BlackHelm.dll BH_CamFx(value, 0, 0, 0, 0) through the DLL slot the portalblock patch loads (237).

  1. Keyword: the last init cave ends with `jmp SITE_INIT_RET`; that jump goes to cave F, which sets
     actword$(1904) = "camfx" and jumps on.
  2. Dispatcher: the final jump of the chain (0x193456) is pointed at cave G, which handles 1904 and passes every
     other ID on to the cave it pointed at before.
Works before or after patch_plrstate.py. Usage: python patch_camfx.py <in exe> <out exe>   (already patched -> copied as is)
"""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dbpro_exe as D
from patch_portalblock import (Asm, add_lit, find_func, set_rel, EXPECT_VERSION, SITE_INIT_RET, SITE_DISPATCH_JMP,
                               END_SELECT, VAR_ACTWORD, VAR_AIACTSEQ, VAR_SEQ, OFF_ACT_VALUE, DLL_SLOT)
from patch_plrstate import reloc_at

ACT_CAMFX = 1904


def patch(v):
    assert EXPECT_VERSION in v['lits'], 'not BIMA v3.5 _virtual.dat'
    if b'BH_CamFx' in v['lits']:
        return None
    assert b'portalblock' in v['lits'], 'needs the portalblock patch first (patch_portalblock.py)'
    code = v['code']
    r = reloc_at(v, SITE_DISPATCH_JMP + 1)
    assert r and r[0] == 5, 'dispatcher jump not patched'
    init_jmp = [off - 1 for off, t, val in zip(v['rel_off'], v['rel_typ'], v['rel_val'])
                if t == 5 and val == SITE_INIT_RET and code[off - 1] == 0xe9]
    assert len(init_jmp) == 1, 'init cave not found'

    f_equss = find_func(v, '?EquateSS@@YAKKK@Z')
    f_calldll5 = find_func(v, '?_CallDLL@@YAXHKKKKKK@Z', dll_from='?CallDLL@@YAKHKK@Z')
    l_kw = add_lit(v, 'camfx')
    l_fn = add_lit(v, 'BH_CamFx')

    caveF = len(code)
    f = Asm(caveF)
    f.mov_eax_var(VAR_ACTWORD); f.mov_eax_elem_imm(ACT_CAMFX)
    f.push_eax(); f.push_str(l_kw); f.raw('ff30')             # push dword [eax] (old string)
    f.call_func(f_equss); f.add_esp(8)
    f.pop_ecx(); f.mov_ptr_ecx_eax()
    f.jmp_code(SITE_INIT_RET)

    caveG = caveF + len(f.b)
    g = Asm(caveG)
    g.cmp_eax(ACT_CAMFX); g.jne_code(r[1])
    for _ in range(4):
        g.push_imm(0)
    g.mov_eax_var(VAR_AIACTSEQ); g.mov_ebx_var(VAR_SEQ); g.eax_elem_ebx(); g.push_deref_eax(OFF_ACT_VALUE)
    g.push_str(l_fn); g.push_imm(DLL_SLOT)
    g.call_func(f_calldll5); g.add_esp(28)
    g.jmp_code(END_SELECT)

    code += f.b + g.b
    set_rel(v, f.rel + g.rel + [(init_jmp[0] + 1, 5, caveF), (SITE_DISPATCH_JMP + 1, 5, caveG)])
    return caveF, caveG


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
        print('patched -> %s  caveF=%#x caveG=%#x code=%#x' % (dst, r[0], r[1], len(v['code'])))
    if r is not None or os.path.abspath(src) != os.path.abspath(dst):
        D.write_exe(ex, dst)
