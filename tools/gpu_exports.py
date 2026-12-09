"""Add the hybrid-GPU hint exports to a game exe so NVIDIA Optimus / AMD PowerXpress laptops run it on the discrete GPU.

    python gpu_exports.py <in.exe> [<out.exe>]      (one path = patch in place; already patched = no change)

Exports (DWORD = 1, read by the NVIDIA / AMD drivers from the process's main module):
    NvOptimusEnablement, AmdPowerXpressRequestHighPerformance
The export directory and the two DWORDs go into the slack at the end of .rdata (raw space past VirtualSize), so no
section moves and the appended DBPro data (overlay after the PE image) keeps its offset. Refuses exes that already
have an export directory or no room.
"""
import struct, sys, pefile


def has_gpu_exports(pe):
    if not pe.OPTIONAL_HEADER.DATA_DIRECTORY[0].VirtualAddress:
        return False
    pe.parse_data_directories([0])
    names = {e.name for e in getattr(pe, 'DIRECTORY_ENTRY_EXPORT', None).symbols} if hasattr(pe, 'DIRECTORY_ENTRY_EXPORT') else set()
    return b'NvOptimusEnablement' in names


def patch(src, dst):
    """Returns True when it wrote dst, False when src already carries the exports (dst untouched). src may equal dst."""
    pe = pefile.PE(data=open(src, 'rb').read())
    data = bytearray(pe.__data__)
    if has_gpu_exports(pe):
        print('exports already present')
        return False
    if pe.OPTIONAL_HEADER.DATA_DIRECTORY[0].VirtualAddress:
        raise SystemExit('exe already has an export directory')
    sec = next(s for s in pe.sections if s.Name.rstrip(b'\0') == b'.rdata')
    start_rva = (sec.VirtualAddress + sec.Misc_VirtualSize + 15) & ~15
    room = sec.VirtualAddress + sec.SizeOfRawData - start_rva
    names = [b'AmdPowerXpressRequestHighPerformance', b'NvOptimusEnablement']   # sorted (binary search by loader)
    dll = (dst.replace('\\', '/').rsplit('/', 1)[-1]).encode()
    # layout: [values 8][dir 40][funcs 8][names 8][ords 4][dllname][name0][name1]. The values must lie OUTSIDE the range the
    # export data directory covers: an export address inside that range is a forwarder string, and GetProcAddress fails.
    o_vals, o_dir, o_funcs, o_names, o_ords = 0, 8, 48, 56, 64
    o_str = 68
    strs = [dll] + names
    offs = []; cur = o_str
    for s in strs:
        offs.append(cur); cur += len(s) + 1
    total = cur
    if total > room:
        raise SystemExit(f'no room in .rdata slack: need {total}, have {room}')
    rva = lambda off: start_rva + off
    blob = bytearray(total)
    struct.pack_into('<IIHHIIIIIII', blob, o_dir, 0, 0, 0, 0, rva(offs[0]), 1, 2, 2, rva(o_funcs), rva(o_names), rva(o_ords))
    struct.pack_into('<II', blob, o_funcs, rva(o_vals), rva(o_vals + 4))
    struct.pack_into('<II', blob, o_names, rva(offs[1]), rva(offs[2]))
    struct.pack_into('<HH', blob, o_ords, 0, 1)
    struct.pack_into('<II', blob, o_vals, 1, 1)
    for s, off in zip(strs, offs):
        blob[off:off + len(s)] = s
    file_off = sec.PointerToRawData + (start_rva - sec.VirtualAddress)
    if any(data[file_off:file_off + total]):
        raise SystemExit('.rdata slack is not zero - refusing')
    data[file_off:file_off + total] = blob
    # .rdata VirtualSize covers the new bytes; export data directory points at them
    new_vsize = start_rva + total - sec.VirtualAddress
    struct.pack_into('<I', data, sec.get_file_offset() + 8, new_vsize)
    dd = pe.OPTIONAL_HEADER.DATA_DIRECTORY[0]
    struct.pack_into('<II', data, dd.get_file_offset(), rva(o_dir), total - o_dir)
    chk = pefile.PE(data=bytes(data))
    got = {e.name.decode(): struct.unpack_from('<I', chk.get_data(e.address, 4))[0] for e in chk.DIRECTORY_ENTRY_EXPORT.symbols}
    d0 = chk.OPTIONAL_HEADER.DATA_DIRECTORY[0]
    assert got == {'AmdPowerXpressRequestHighPerformance': 1, 'NvOptimusEnablement': 1}, got
    assert all(not (d0.VirtualAddress <= e.address < d0.VirtualAddress + d0.Size) for e in chk.DIRECTORY_ENTRY_EXPORT.symbols)
    assert pe.get_overlay_data_start_offset() == chk.get_overlay_data_start_offset() and len(data) == len(pe.__data__)
    open(dst, 'wb').write(data)
    print('exports:', got, 'at rva 0x%x (%d bytes), overlay offset %s' % (start_rva, total, pe.get_overlay_data_start_offset()))
    return True


if __name__ == '__main__':
    if len(sys.argv) not in (2, 3):
        raise SystemExit(__doc__)
    patch(sys.argv[1], sys.argv[-1])
