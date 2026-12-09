"""Which doors separate zones (rooms.py) — door entities from an AltitudeEditor --dump-map json."""
import json, re, sys
from rooms import build, door_edge, DX, DY
from fpmb import load
cells = load(sys.argv[1]); ents = json.load(open(sys.argv[2]))['entities']
bad = r'light\.fpe|trigger|monster|glass|ammo|splinter|axe|plasma'
doors = {e['i']: (tuple(e['pos']), e['name']) for e in ents if re.search(r'door|airlock', (e['fpe'] + e['name']).lower()) and not re.search(bad, (e['fpe'] + e['name']).lower())}
d, cut = build(cells, {k: v[0] for k, v in doors.items()})
roots = {}
for k in cells: roots.setdefault(d.f(k), []).append(k)
names = {r: f'Z{i+1}' for i, r in enumerate(sorted(roots, key=lambda r: -len(roots[r])))}
for r in sorted(roots, key=lambda r: -len(roots[r]))[:8]:
    print(names[r], len(roots[r]), 'cells, layers', sorted({c[0] for c in roots[r]}))
n = 0
for i, (pos, nm) in doors.items():
    e = door_edge(pos)
    if not e: print(f'#{i} {nm}: no edge'); continue
    l, x, y, s = e; a, b = (l, x, y), (l, x + DX[s], y + DY[s])
    za = names.get(d.f(a), 'void'); zb = names.get(d.f(b), 'void')
    n += za != zb
    print(f'#{i:>3} {nm[:26]:26} {za:>5} | {zb:<5} {"SEPARATES" if za != zb else "same zone"}')
print('doors separating zones:', n, 'of', len(doors))
