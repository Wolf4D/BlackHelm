"""Read/write DBPro (2008 runtime) executables used by BIMA (FPSC-Game.exe / Level.exe).

Layout:  [PE stub][overlay: {u32 len, name, u32 size, data}... u32 0][trailing bytes]
_virtual.dat layout is documented in C:/BlackHelm/notes/00_exe_format.md (CEXEBlock::Load @ stub 0x405d90).
"""
import struct

STUB_END_DEFAULT = None  # computed from PE section table


def _pe_end(f):
    pe = struct.unpack_from('<I', f, 0x3c)[0]
    nsec = struct.unpack_from('<H', f, pe + 6)[0]
    opt = struct.unpack_from('<H', f, pe + 20)[0]
    off = pe + 24 + opt
    end = 0
    for i in range(nsec):
        _, vs, va, rs, ra = struct.unpack_from('<8sIIII', f, off + i * 40)
        end = max(end, ra + rs)
    return end


def read_exe(path):
    f = open(path, 'rb').read()
    p = _pe_end(f)
    stub = f[:p]
    entries = []
    while True:
        l = struct.unpack_from('<I', f, p)[0]
        if l == 0 or l > 1000:
            break
        name = f[p + 4:p + 4 + l].decode('latin1'); p += 4 + l
        sz = struct.unpack_from('<I', f, p)[0]; p += 4
        entries.append([name, f[p:p + sz]]); p += sz
    trailing = f[p:]
    return {'stub': stub, 'entries': entries, 'trailing': trailing}


def write_exe(ex, path=None):
    out = bytearray(ex['stub'])
    for name, data in ex['entries']:
        nb = name.encode('latin1')
        out += struct.pack('<I', len(nb)) + nb + struct.pack('<I', len(data)) + data
    out += ex['trailing']
    if path:
        open(path, 'wb').write(out)
    return bytes(out)


class R:
    def __init__(s, d): s.d = d; s.p = 0
    def dw(s):
        v = struct.unpack_from('<I', s.d, s.p)[0]; s.p += 4; return v
    def blk(s, n):
        b = s.d[s.p:s.p + n]; s.p += n; return b
    def dws(s, n):
        a = list(struct.unpack_from('<%dI' % n, s.d, s.p)); s.p += 4 * n; return a
    def strs(s, n):
        return [s.blk(s.dw()) for _ in range(n)]


def parse_virtual(d):
    r = R(d); v = {}
    v['hdr'] = r.dws(4)
    v['appname'] = r.blk(0x100)
    n = r.dw(); v['dll_a'] = r.dws(n); v['dlls'] = r.strs(n); v['dll_b'] = r.dws(n)
    n = r.dw(); v['rel_off'] = r.dws(n); v['rel_typ'] = r.dws(n); v['rel_val'] = r.dws(n)
    n = r.dw(); v['errstr'] = r.strs(n)
    n = r.dw(); v['code'] = bytearray(r.blk(n))
    n = r.dw(); v['func_dll'] = r.dws(n); v['func_name'] = r.strs(n)
    n = r.dw(); v['lits'] = r.strs(n)
    n = r.dw(); v['t8_raw'] = r.blk(n * 10); v['t8_str'] = r.strs(n)
    v['var_size'] = r.dw(); v['v9c'] = r.dw()
    n = r.dw(); v['ta'] = r.dws(n); v['tb'] = r.dws(n)
    n = r.dw(); v['tail'] = r.blk(n)
    assert r.p == len(d), (r.p, len(d))
    return v


def write_virtual(v):
    o = bytearray()
    W = lambda x: o.extend(struct.pack('<I', x))
    def WS(a):
        for x in a: W(x)
    def WSTR(a):
        for s in a: W(len(s)); o.extend(s)
    WS(v['hdr']); o.extend(v['appname'])
    W(len(v['dlls'])); WS(v['dll_a']); WSTR(v['dlls']); WS(v['dll_b'])
    W(len(v['rel_off'])); WS(v['rel_off']); WS(v['rel_typ']); WS(v['rel_val'])
    W(len(v['errstr'])); WSTR(v['errstr'])
    W(len(v['code'])); o.extend(v['code'])
    W(len(v['func_name'])); WS(v['func_dll']); WSTR(v['func_name'])
    W(len(v['lits'])); WSTR(v['lits'])
    W(len(v['t8_str'])); o.extend(v['t8_raw']); WSTR(v['t8_str'])
    W(v['var_size']); W(v['v9c'])
    W(len(v['ta'])); WS(v['ta']); WS(v['tb'])
    W(len(v['tail'])); o.extend(v['tail'])
    return bytes(o)


def get_entry(ex, name):
    for e in ex['entries']:
        if e[0].lower() == name.lower():
            return e
    raise KeyError(name)


if __name__ == '__main__':
    import sys, hashlib
    src = sys.argv[1]
    ex = read_exe(src)
    vd = get_entry(ex, '_virtual.dat')
    v = parse_virtual(vd[1])
    assert write_virtual(v) == vd[1], 'virtual roundtrip mismatch'
    vd[1] = write_virtual(v)
    b = write_exe(ex)
    a = open(src, 'rb').read()
    print('roundtrip identical:', a == b, hashlib.md5(a).hexdigest(), hashlib.md5(b).hexdigest())
