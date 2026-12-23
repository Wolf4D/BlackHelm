"""Set the thread stack size in a game exe's header: python tools/patch_stack.py <in.exe> <out.exe> [KB, default 2048]

The engine's exe asks for 10 MB of address space per stack, and Windows uses that number for every thread started without
a size of its own: ~40 threads, 406 MB of the 4 GB, 366 MB of them below 2 GB, 1.6 MB really used (deepest 128 KB).
Most of these threads start before BlackHelm.dll is loaded, so this is a change of the file, not of the DLL."""
import os
import struct
import sys


def patch(data, kb):
    b = bytearray(data)
    pe = struct.unpack_from("<I", b, 0x3C)[0]
    if b[:2] != b"MZ" or b[pe:pe + 4] != b"PE\0\0" or struct.unpack_from("<H", b, pe + 24)[0] != 0x10B:
        raise ValueError("not a 32-bit exe")
    at = pe + 24 + 72   # OptionalHeader.SizeOfStackReserve, then SizeOfStackCommit
    was, commit = struct.unpack_from("<II", b, at)
    if kb < 1024 or kb * 1024 < commit:
        raise ValueError("stack size too small")
    struct.pack_into("<I", b, at, kb * 1024)
    return bytes(b), was // 1024



def patch_file(path, kb=2048):
    """In place; a stack that is already as small stays. Returns (old, new) in KB."""
    with open(path, "rb") as f:
        data = f.read()
    out, old = patch(data, kb)
    if old <= kb:
        return old, old
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(out)
    os.replace(tmp, path)
    return old, kb


if __name__ == "__main__":
    if len(sys.argv) not in (3, 4):
        sys.exit(__doc__)
    size = int(sys.argv[3]) if len(sys.argv) == 4 else 2048
    with open(sys.argv[1], "rb") as f:
        out, old = patch(f.read(), size)
    with open(sys.argv[2], "wb") as f:
        f.write(out)
    print(f"{sys.argv[2]}: stack of a thread {old} -> {size} KB")
