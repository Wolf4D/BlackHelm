"""Compare Altitude Editor vis-zone portals (AltitudeEditor-cli --dump-viszones) with engine portals (BlackHelm F8 dump).

    python editor_vs_engine_portals.py <viszones.txt> <test dir with BlackHelm_universe.txt>

For every editor portal (doorway/window between rooms) lists engine portals that lie in the same plane and overlap
the 100x100 doorway; EXACT = an engine portal no bigger than the doorway (what portalblock v2 can occlude).
"""
import re, sys
from occluder_sim import corners_from_dump

P = corners_from_dump(sys.argv[2])
rows = []
for l in open(sys.argv[1]):
    m = re.match(r'P (\d+) floor (\d+) \((\d+),(\d+)\)-\((\d+),(\d+)\) zone (\d+) <-> (-?\d+) (\S+) line=\((\d+),(\d+)\)-\((\d+),(\d+)\)', l)
    if m:
        rows.append(m.groups())
n_exact = n_any = 0
for pid, fl, ax_, ay_, bx_, by_, za, zb, typ, x1, y1, x2, y2 in rows:
    fl = int(fl); x1, y1, x2, y2 = map(float, (x1, y1, x2, y2)); y0, yt = fl * 100, fl * 100 + 100
    if x1 == x2:   # plane x = X, extends along world z = -y
        ax, pv, lat, lo, hi = 0, x1, 2, -max(y1, y2), -min(y1, y2)
    else:          # plane z = -Y, extends along x
        ax, pv, lat, lo, hi = 2, -y1, 0, min(x1, x2), max(x1, x2)
    hits = set()
    for a, c, h, q in P:
        if abs(c[ax] - pv) > 2 or h[ax] > 2:
            continue
        plo, phi = c[lat] - h[lat], c[lat] + h[lat]; ylo, yhi = c[1] - h[1], c[1] + h[1]
        if phi <= lo + 1 or plo >= hi - 1 or yhi <= y0 + 1 or ylo >= yt - 1:
            continue
        hits.add((round(phi - plo), round(yhi - ylo)))
    exact = any(w <= 102 and hh <= 102 for w, hh in hits)
    n_exact += exact; n_any += bool(hits)
    axis = 'x' if ax == 0 else 'z'
    print(f'P{pid:>3} fl{fl} {typ:10} {axis}={pv:.0f} [{lo:.0f}..{hi:.0f}]  engine: {len(hits)} '
          f'{"EXACT" if exact else ("bigger" if hits else "NONE")} {sorted(hits)[:4]}')
print(f'editor portals {len(rows)}; engine has a coplanar portal for {n_any}; doorway-sized for {n_exact}')
