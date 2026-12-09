"""Read FPSC map.fpmb (the cell grid the standard editor saves; also shipped in a built game's levelbank zip).

Layout (from AltitudeEditor FPMReader): i32 header[2] (header[1] = cell count), then cells as i32 pairs (second = mapid),
cell index i -> layer = i % 21... (layers fastest), x = (i // layers) % cols, y = (i // layers) // cols.
mapid bits: seg = >>20 & 0xFFF, rotate = >>12 & 3, ground = >>14 & 3, orient = >>10 & 3, symbol = >>4 & 0x3F, tile = & 0xF.
"""
import struct, zipfile, io

LAYERS, COLS, ROWS = 21, 41, 41


def load(src):
    if src.lower().endswith('.zip') or src.lower().endswith('.fpm'):
        z = zipfile.ZipFile(src)
        name = next(n for n in z.namelist() if n.lower().endswith('map.fpmb'))
        data = z.read(name, pwd=b'mypassword')
    else:
        data = open(src, 'rb').read()
    n = struct.unpack_from('<i', data, 4)[0]
    cells = {}
    avail = (len(data) - 8) // 8
    for i in range(min(n, avail)):
        mapid = struct.unpack_from('<i', data, 8 + i * 8 + 4)[0]
        if not mapid:
            continue
        l = i % LAYERS; r = i // LAYERS; x = r % COLS; y = r // COLS
        seg = (mapid >> 20) & 0xFFF
        if seg <= 0:
            continue
        cells[(l, x, y)] = dict(seg=seg, rot=(mapid >> 12) & 3, ground=(mapid >> 14) & 3, orient=(mapid >> 10) & 3,
                                sym=(mapid >> 4) & 0x3F, tile=mapid & 0xF)
    return cells
