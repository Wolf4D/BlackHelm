"""Check rooms.py zones against Altitude Editor zones: no editor zone may be split (that would cull visible rooms)."""
import json, re, sys
from rooms import build, door_edge
from fpmb import load
fpmb, dump, vz = sys.argv[1:4]
cells = load(fpmb)
ents = json.load(open(dump))['entities']
bad = r'light\.fpe|trigger|monster|glass|ammo|splinter|axe|plasma'
doors = {e['i']: tuple(e['pos']) for e in ents if re.search(r'door|airlock', (e['fpe'] + e['name']).lower()) and not re.search(bad, (e['fpe'] + e['name']).lower())}
d, cut = build(cells, doors)
ez = [[tuple(map(int, re.split('[:,]', t))) for t in l.split()[1:]] for l in open(vz) if l.startswith('  T')]
split = 0
for i, tiles in enumerate(ez):
    g = {}
    for t in tiles:
        g.setdefault(d.f(t) if t in d.p else None, []).append(t)
    if len(g) > 1:
        split += 1; print('editor zone', i + 1, 'split:', [sorted(v)[:5] for v in g.values()])
from rooms import is_lid
roots = {d.f(k) for k in cells if not is_lid(cells, *k)}
print(f'doors {len(doors)} door edges {len(cut)//2}; editor zones {len(ez)}, split {split}; my zones with cells {len(roots)}')
