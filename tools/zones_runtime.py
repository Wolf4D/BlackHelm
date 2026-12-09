"""Replica of the DLL zone model. usage: zones_runtime.py <level zip> <universe.txt> <BlackHelm.log> [x,y,z ...]
Closed doors = portalblock ON lines (last state per e) from the log."""
import re, sys, math
from fpmb import load
import rooms
from rooms import DSU, DX, DY
from openings import load_universe, openings, area_crossings
src, uni, logf = sys.argv[1:4]
cells = load(src); A = load_universe(uni)
op = openings(cells, A, rooms.wall) | area_crossings(cells, A, rooms.wall)
opset = op | {(l, x + DX[s], y + DY[s], (s + 2) % 4) for (l, x, y, s) in op}
st = {}
for L in open(logf, errors='replace'):
    m = re.search(r'portalblock ON  e=(\d+) pos=\(([-\d.]+) ([-\d.]+) ([-\d.]+)\)', L)
    if m: st[int(m.group(1))] = tuple(map(float, m.groups()[1:]))
    m = re.search(r'portalblock OFF e=(\d+)', L)
    if m: st.pop(int(m.group(1)), None)
cut = {}
for n, p in st.items():
    e = rooms.door_edge(p)
    if e: l, x, y, s = e; cut[(l, x, y, s)] = n; cut[(l, x + DX[s], y + DY[s], (s + 2) % 4)] = n
d = DSU()
for l in range(21):
    for y in range(-1, 42):
        for x in range(-1, 42):
            a = (l, x, y); d.f(a)
            for s in (1, 2):
                b = (l, x + DX[s], y + DY[s])
                if (l, x, y, s) in cut: continue
                if (l, x, y, s) not in opset and (rooms.wall(cells.get(a), s) or rooms.wall(cells.get(b), (s + 2) % 4)): continue
                d.u(a, b)
            if l + 1 < 21:
                cu = cells.get((l + 1, x, y))
                if cu is None or cu['sym'] == 1: d.u(a, (l + 1, x, y))
roots = {}
def cid(k): return roots.setdefault(d.f(k), len(roots))
print('closed doors', sorted(st))
def cell(p): return (int(math.floor(p[1] / 100)), int(math.floor(p[0] / 100)), int(math.floor(-p[2] / 100)))
for t in sys.argv[4:]:
    p = tuple(map(float, t.split(','))); c = cell(p); print(t, c, 'comp', cid(c), cells.get(c))
# print floor map of components for layer given by env
import os
for l in map(int, os.environ.get('LAYERS', '').split(',') if os.environ.get('LAYERS') else []):
    print('layer', l)
    for y in range(17, 41):
        print(f'{y:2} ' + ''.join((chr(ord('A') + cid((l, x, y)) % 26) if (l, x, y) in cells else '.') for x in range(0, 23)))
