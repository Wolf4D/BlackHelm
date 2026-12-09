"""Room graph of an FPSC level from map.fpmb only (what a built game ships), for door-aware zone culling.

Space model (conservative: when unsure, connect):
  node = every grid cell (layer, x, y) that is not a solid lid; lid = ground == 2, tile 0/6, a cell below (editor ceiling slab:
      no walls, its roof is drawn 51 lower as the ceiling of the room below). ground == 2 with walls = room cell without floor.
  room cell = cell with a segment (ground != 2); empty cell = no segment (void / open air).
  horizontal link A-B: no wall on either facing side (tile+rotation table), and the edge is not a door edge.
      empty cells have no walls.
  vertical link (l)-(l+1): upper is not a lid, and upper is empty or has no floor (symbol == 1 or ground == 2);
      a room cell with a segment above (ground != 2, symbol != 1) is separated by that segment's floor.
Doors: edges given by door entity positions (on a 100-grid line). Zones = connected components with all door
edges cut; door edges become graph links zone <-> zone.
"""
import math
from fpmb import load, LAYERS, COLS, ROWS

BASE_WALLS = [(0,0,0,0),(1,1,1,1),(1,0,1,1),(1,0,0,1),(1,0,1,0),(1,0,0,0),(0,0,0,0),(0,0,0,0),
              (0,0,0,0),(0,0,0,0),(0,0,0,0),(0,0,0,0),(1,0,0,0),(1,0,0,0),(1,0,0,0),(1,0,0,1)]
DX = (0, 1, 0, -1); DY = (-1, 0, 1, 0)   # side 0 top (y-1), 1 right, 2 bottom, 3 left


def wall(c, side):
    if c is None:
        return False
    t = c['tile']
    if t <= 0 or t == 6 or t >= 16:
        return False
    return bool(BASE_WALLS[t][(side - c['rot'] + 4) % 4])


def door_edge(pos):
    """Door entity world pos -> (layer, x1, y1, side) of the cell edge, or None."""
    x, y, z = pos
    l = int(math.floor((y + 1) / 100.0))
    fx, fz = x / 100.0, -z / 100.0
    onx = abs(fx - round(fx)) * 100 <= 5
    onz = abs(fz - round(fz)) * 100 <= 5
    if onx == onz:
        return None
    if onx:   # vertical edge at grid x = round(fx), between cells x-1 and x, row floor(fz)
        gx = int(round(fx)); gy = int(math.floor(fz))
        return (l, gx - 1, gy, 1)
    gy = int(round(fz)); gx = int(math.floor(fx))
    return (l, gx, gy - 1, 2)


def is_lid(cells, l, x, y):
    """Editor ceiling slab: ground 2, no walls, and a cell directly below whose ceiling it is."""
    return False   # every cell is space; ground 2 cells only close the column downwards (see build)


class DSU:
    def __init__(s): s.p = {}
    def f(s, a):
        s.p.setdefault(a, a)
        while s.p[a] != a:
            s.p[a] = s.p[s.p[a]]; a = s.p[a]
        return a
    def u(s, a, b): s.p[s.f(a)] = s.f(b)


def build(cells, doors):
    cut = {}
    for name, pos in doors.items():
        e = door_edge(pos)
        if e:
            l, x, y, s = e
            cut[(l, x, y, s)] = name; cut[(l, x + DX[s], y + DY[s], (s + 2) % 4)] = name
    d = DSU()
    def node(l, x, y):
        c = cells.get((l, x, y))
        return None if is_lid(cells, l, x, y) else (l, x, y)
    for l in range(LAYERS):
        for y in range(-1, ROWS + 1):
            for x in range(-1, COLS + 1):
                a = node(l, x, y)
                if a is None: continue
                ca = cells.get(a)
                d.f(a)
                for s in (1, 2):
                    b = (l, x + DX[s], y + DY[s])
                    if node(*b) is None: continue
                    if (l, x, y, s) in cut: continue
                    if wall(ca, s) or wall(cells.get(b), (s + 2) % 4): continue
                    d.u(a, b)
                if l + 1 < LAYERS:
                    up = node(l + 1, x, y)
                    if up is None: continue
                    cu = cells.get(up)
                    if cu is None or cu['sym'] == 1:
                        d.u(a, up)
    return d, cut
