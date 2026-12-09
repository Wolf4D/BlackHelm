"""Offline check of the 'closed door = occluder' idea on a BlackHelm F10 dump.

    python occluder_sim.py <test dir>

For every door (positions from BlackHelm.log) the door is modelled as a rectangle in the wall plane:
plane axis inferred from the position (the coordinate that sits on a 100-unit grid line, +-2),
width 100 (half 50) centred on the door, height = the layer [floor, floor+100].
Camera points: on both sides of the door, distances 60/150/300 along the normal, lateral -40/0/+40,
eye at floor+65. A portal is "occluded" when all 4 corners are on the far side of the door plane (or on
it) and their central projections from the camera fall inside the door rectangle (+1 unit tolerance).
Prints, per door, how many distinct portals each camera point would cull and the biggest of them.
"""
import re, sys, math
from door_portals import load

num = r"([-\d.]+)"


def corners_from_dump(d):
    res = []
    for line in open(f"{d}/BlackHelm_universe.txt", encoding="utf-8", errors="replace"):
        m = re.search(r"P -> area (\d+)\s+c=\(([-\d. ]+)\) h=\(([-\d. ]+)\)\s+corners=" + r"\(([-\d. ]+)\)" * 4, line)
        if m:
            q = [tuple(map(float, m.group(k).split())) for k in range(4, 8)]
            c = tuple(map(float, m.group(2).split()))
            h = tuple(map(float, m.group(3).split()))
            res.append((int(m.group(1)), c, h, q))
    return res


def door_rect(p, half=50.0):
    x, y, z = p
    floor = math.floor((y + 1) / 100.0) * 100.0
    on_x = abs(x / 100 - round(x / 100)) * 100 <= 5
    on_z = abs(z / 100 - round(z / 100)) * 100 <= 5
    if on_x == on_z:
        return None
    if on_x:   # plane x = X, extends along z
        return dict(axis=0, plane=round(x / 100) * 100, lat=2, lc=z, half=half, y0=floor, y1=floor + 100)
    return dict(axis=2, plane=round(z / 100) * 100, lat=0, lc=x, half=half, y0=floor, y1=floor + 100)


def occluded(E, q, R, tol=1.0):
    a = R["axis"]
    dE = E[a] - R["plane"]
    if abs(dE) < 1e-3:
        return False
    for Q in q:
        dQ = Q[a] - R["plane"]
        if dQ * dE > 1e-3:          # corner on camera side
            return False
        if abs(dQ) <= 1e-3:
            P = Q
        else:
            t = dE / (dE - dQ)      # point E + t(Q-E) on the plane
            P = tuple(E[i] + t * (Q[i] - E[i]) for i in range(3))
        if abs(P[R["lat"]] - R["lc"]) > R["half"] + tol or not (R["y0"] - tol <= P[1] <= R["y1"] + tol):
            return False
    return True


def main():
    d = sys.argv[1]
    doors, _, areas = load(d)
    portals = corners_from_dump(d)
    print(f"{d}: {areas} areas, {len(portals)} portal records")
    total_any = 0
    for e, p in sorted(doors.items()):
        R = door_rect(p)
        if not R:
            print(f"  e={e:<4} pos={p}: plane not inferable - skipped")
            continue
        n = [0, 0, 0]
        n[R["axis"]] = 1.0
        best = []
        for side in (-1, 1):
            for dist in (60, 150, 300):
                for lat in (-40, 0, 40):
                    E = [0.0, R["y0"] + 65, 0.0]
                    E[R["axis"]] = R["plane"] + side * dist
                    E[R["lat"]] = R["lc"] + lat
                    hit = {}
                    for tgt, c, h, q in portals:
                        if occluded(E, q, R):
                            hit[c] = h
                    best.append((len(hit), side, dist, lat, sorted(hit.items(), key=lambda t: -max(t[1]))[:2]))
        mx = max(best)
        anyhit = sum(1 for b in best if b[0])
        total_any += 1 if anyhit else 0
        print(f"  e={e:<4} plane {'xyz'[R['axis']]}={R['plane']:.0f}  camera points culling something: {anyhit}/18, "
              f"max {mx[0]} portals (side {mx[1]:+d}, dist {mx[2]}, lat {mx[3]}) e.g. {mx[4]}")
    print(f"doors where the occluder test would cull at least one portal: {total_any}/{len(doors)}")


if __name__ == "__main__":
    main()
