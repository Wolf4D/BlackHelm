"""Start the game at the level named by setup.ini `leveladv` with the right level number (BIMA v3.5).

One exe holding all levels, restarted by a launcher between levels: `nextlevel=N` writes `leveladv=N` into setup.ini,
and on the next start the loader (0x3eefc6) unpacks levelbank\\level<leveladv>.zip. But the level number `gamelevel`
(var_2245) stays 1, so `levelequal`, the win zone ("next" = gamelevel + 1) and the per-level loading page see level 1.
`-reloadstandalone` copies leveladv into gamelevel (0x1dcbe), but before setup.ini is read, so it gets 1 as well.

Patch: at the start of a game the engine sets gamelevel = 1 (0x3f124e, outside build mode). It is replaced with
gamelevel = leveladv if leveladv > 0, else 1. leveladv is read from setup.ini long before (0x24d6b).
Usage: python patch_leveladv.py <in exe> <out exe>   (in = out is fine; a patched exe is left as is)
"""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dbpro_exe as D
from patch_portalblock import Asm, set_rel, EXPECT_VERSION

SITE = 0x3f124e        # b8 01000000 / a3 <var_2245>   mov eax, 1 / mov [var_2245], eax   (10 bytes)
SITE_RET = SITE + 10
VAR_LEVELADV = 0x2249
VAR_GAMELEVEL = 0x2245


def reloc_at(v, off):
    import bisect
    i = bisect.bisect_left(v['rel_off'], off)
    if i < len(v['rel_off']) and v['rel_off'][i] == off:
        return v['rel_typ'][i], v['rel_val'][i]
    return None


def patch(v):
    assert EXPECT_VERSION in v['lits'], 'not BIMA v3.5 _virtual.dat'
    code = v['code']
    if code[SITE] == 0xe9:
        return None                                       # already patched
    assert code[SITE:SITE + 6].hex() == 'b801000000a3' and reloc_at(v, SITE + 6) == (3, VAR_GAMELEVEL), 'gamelevel site mismatch'
    cave = len(code)
    a = Asm(cave)
    a.mov_eax_var(VAR_LEVELADV)                            # mov eax, [var_2249]
    a.test_eax()
    a.raw('7f05')                                         # jg +5
    a.raw('b801000000')                                   # mov eax, 1
    a.raw('a3'); a.r32(3, VAR_GAMELEVEL)                   # mov [var_2245], eax
    a.jmp_code(SITE_RET)
    code += a.b
    code[SITE:SITE + 10] = bytes.fromhex('e9ffffffff9090909090')
    set_rel(v, a.rel + [(SITE + 6, None, 0), (SITE + 1, 5, cave)])
    return cave


if __name__ == '__main__':
    src, dst = sys.argv[1], sys.argv[2]
    ex = D.read_exe(src)
    e = D.get_entry(ex, '_virtual.dat')
    v = D.parse_virtual(e[1])
    cave = patch(v)
    if cave is None:
        print('already patched: %s' % src)
        if os.path.abspath(src) != os.path.abspath(dst):
            D.write_exe(ex, dst)
        sys.exit(0)
    e[1] = D.write_virtual(v)
    D.write_exe(ex, dst)
    print('patched -> %s  cave=%#x code=%#x relocs=%d' % (dst, cave, len(v['code']), len(v['rel_off'])))
