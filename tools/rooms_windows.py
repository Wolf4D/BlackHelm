"""rooms.py + engine openings vs editor zones/portals. usage: rooms_windows.py <fpmb|zip> <dump.json> <viszones.txt> <universe.txt>"""
import json, re, sys
from fpmb import load
import rooms
from rooms import DSU, DX, DY
from openings import load_universe, openings, area_crossings
src, dump, vz, uni = sys.argv[1:5]
cells = load(src); A = load_universe(uni)
op = openings(cells, A, rooms.wall); ac = area_crossings(cells, A, rooms.wall)
print('open edges: portals', len(op), 'area crossings', len(ac), 'union', len(op | ac))
op = op | ac
opset = op | {(l, x + DX[s], y + DY[s], (s + 2) % 4) for (l, x, y, s) in op}
ents = json.load(open(dump))['entities']
bad = r'light\.fpe|trigger|monster|glass|ammo|splinter|axe|plasma'
doors = {e['i']: tuple(e['pos']) for e in ents if re.search(r'door|airlock', (e['fpe'] + e['name']).lower()) and not re.search(bad, (e['fpe'] + e['name']).lower()) and not (e.get('aimain') or '').lower().startswith('default')}
cut = {}
for n, p in doors.items():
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
ez = [[tuple(map(int, re.split('[:,]', t))) for t in L.split()[1:]] for L in open(vz) if L.startswith('  T')]
zr = [{d.f(t) for t in z} for z in ez]
print('split editor zones', sum(len(r) > 1 for r in zr))
res = {}
for L in open(vz):
    m = re.match(r'P (\d+) floor (\d+) .*zone (\d+) <-> (\d+) (\S+)', L)
    if not m: continue
    pid, fl, za, zb, typ = m.groups(); za, zb = int(za), int(zb)
    if za == 0 or zb == 0: continue
    c = bool(zr[za - 1] & zr[zb - 1]); res.setdefault((typ, c), []).append(pid)
for k, v in sorted(res.items()): print(k[0], 'CONNECTED' if k[1] else 'SEPARATE', len(v), ' '.join(v))
print('zones', len({d.f(k) for k in cells}))
if len(sys.argv) > 5:
    for t in sys.argv[5:]:
        a, b = t.split('-'); a = tuple(map(int, a.split(','))); b = tuple(map(int, b.split(',')))
        print(t, d.f(a) == d.f(b), 'cut' if any(k[:3] in (a, b) for k in cut) else '', [k for k in cut if k[:3] in (a, b)])
