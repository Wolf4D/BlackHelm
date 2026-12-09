"""Open wall edges (windows, holes) from the engine universe dump: an engine portal is a hole between two BSP areas,
so where a portal lies on a cell edge that the fpmb tile model calls a wall, the wall has an opening there.
World mapping: x = cellx*100, z = -celly*100, y = layer*100. Cell (l,x,y) spans x[100x,100x+100], z[-100y-100,-100y]."""
import re, math

def load_universe(path):
    areas = {}; cur = None
    for l in open(path):
        m = re.match(r'area (\d+) portals', l)
        if m: cur = int(m.group(1)); areas[cur] = {'raw': {}, 'p': []}; continue
        if l.startswith('  RAW'):
            for t in l.split()[1:]:
                k, v = t.split(':'); areas[cur]['raw'][int(k, 16)] = float(v[1:]) if v[0] == 'i' else float(v)
        m = re.match(r'  P -> area (\d+).*corners=(.*)', l)
        if m:
            pts = [tuple(map(float, c.split())) for c in re.findall(r'\(([^)]*)\)', m.group(2))]
            areas[cur]['p'].append((int(m.group(1)), pts))
    return areas

def portal_edges(pts, eps=1.0):
    """Cell edges (l, x, y, side) covered by a vertical axis-aligned portal on a 100-grid line."""
    xs = [p[0] for p in pts]; ys = [p[1] for p in pts]; zs = [p[2] for p in pts]
    out = []
    y0, y1 = min(ys), max(ys)
    layers = [l for l in range(int(math.floor(y0 / 100)), int(math.ceil(y1 / 100)))
              if min(y1, l * 100 + 100) - max(y0, l * 100) > eps]
    if max(xs) - min(xs) < eps and abs(xs[0] / 100 - round(xs[0] / 100)) < 0.01:
        gx = int(round(xs[0] / 100)); r0, r1 = -max(zs) / 100, -min(zs) / 100
        for row in range(int(math.floor(r0)), int(math.ceil(r1))):
            if min(r1, row + 1) - max(r0, row) > eps / 100:
                out += [(l, gx - 1, row, 1) for l in layers]
    elif max(zs) - min(zs) < eps and abs(zs[0] / 100 - round(zs[0] / 100)) < 0.01:
        gy = int(round(-zs[0] / 100)); c0, c1 = min(xs) / 100, max(xs) / 100
        for col in range(int(math.floor(c0)), int(math.ceil(c1))):
            if min(c1, col + 1) - max(c0, col) > eps / 100:
                out += [(l, col, gy - 1, 2) for l in layers]
    return out

def openings(cells, areas, wall):
    DX = (0, 1, 0, -1); DY = (-1, 0, 1, 0)
    op = set()
    for a, d in areas.items():
        for t, pts in d['p']:
            for (l, x, y, s) in portal_edges(pts):
                b = cells.get((l, x + DX[s], y + DY[s]))
                if wall(cells.get((l, x, y)), s) or wall(b, (s + 2) % 4):
                    op.add((l, x, y, s))
    return op

def area_crossings(cells, areas, wall, m=5.0):
    """Wall edges that lie strictly inside an engine area's box: a BSP area is empty convex space, so it passes through
    the wall there (a window or hole with no portal on the wall line)."""
    DX = (0, 1, 0, -1); DY = (-1, 0, 1, 0)
    op = set()
    for a, d in areas.items():
        r = d['raw']; x0, y0, z0, x1, y1, z1 = r[0], r[4], r[8], r[12], r[16], r[20]
        layers = [l for l in range(21) if min(y1, l * 100 + 100) - max(y0, l * 100) > m]
        for gx in range(int(math.ceil((x0 + m) / 100)), int(math.floor((x1 - m) / 100)) + 1):   # x = gx*100 inside
            for row in range(41):
                if min(-z0, row * 100 + 100) - max(-z1, row * 100) > m:
                    for l in layers:
                        if wall(cells.get((l, gx - 1, row)), 1) or wall(cells.get((l, gx, row)), 3):
                            op.add((l, gx - 1, row, 1))
        for gy in range(int(math.ceil((-z1 + m) / 100)), int(math.floor((-z0 - m) / 100)) + 1):  # z = -gy*100 inside
            for col in range(41):
                if min(x1, col * 100 + 100) - max(x0, col * 100) > m:
                    for l in layers:
                        if wall(cells.get((l, col, gy - 1)), 2) or wall(cells.get((l, col, gy)), 0):
                            op.add((l, col, gy - 1, 2))
    return op
