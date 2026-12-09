"""Which doors have their own portal in a BlackHelm F10 dump.

    python door_portals.py <test dir> [<test dir> ...]

Reads <dir>/BlackHelm.log (door positions from 'portalblock ON e=N pos=(x y z)') and
<dir>/BlackHelm_universe.txt (every portal: centre c, half-size h). A door "has a portal" when a
portal centre lies within R (60, the portalblock radius) of the door and the portal is door-sized
(largest half-extent <= 75, i.e. at most 150 wide/high).
"""
import re, sys, math

R, MAXH = 60.0, 75.0
num = r"([-\d.]+)"


def load(d):
    doors = {}
    for line in open(f"{d}/BlackHelm.log", encoding="utf-8", errors="replace"):
        m = re.search(rf"portalblock ON\s+e=(\d+) pos=\({num} {num} {num}\)", line)
        if m:
            doors[int(m.group(1))] = tuple(map(float, m.group(2, 3, 4)))
    portals, areas = [], 0
    for line in open(f"{d}/BlackHelm_universe.txt", encoding="utf-8", errors="replace"):
        m = re.match(r"universe=\S+ areas=(\d+)", line)
        if m:
            areas = int(m.group(1))
        m = re.search(rf"P -> area (\d+)\s+c=\({num} {num} {num}\) h=\({num} {num} {num}\)", line)
        if m:
            portals.append((tuple(map(float, m.group(2, 3, 4))), tuple(map(float, m.group(5, 6, 7)))))
    return doors, portals, areas


def main():
    res = {}
    for d in sys.argv[1:]:
        doors, portals, areas = load(d)
        print(f"== {d}: {areas} areas, {len(portals)} portal records (each opening listed from both sides), {len(doors)} doors")
        res[d] = {}
        for e, p in sorted(doors.items()):
            best = None
            for c, h in portals:
                dist = math.dist(c, p)
                if dist <= R and max(h) <= MAXH and (best is None or dist < best[0]):
                    best = (dist, c, h)
            res[d][e] = best is not None
            if best:
                print(f"  e={e:<4} pos={p}  PORTAL c={best[1]} h={best[2]} dist={best[0]:.1f}")
            else:
                print(f"  e={e:<4} pos={p}  -")
        print(f"  doors with portal: {sum(res[d].values())}/{len(doors)}")
    if len(res) == 2:
        a, b = list(res)
        gained = [e for e in res[b] if res[b][e] and not res[a].get(e)]
        lost = [e for e in res[a] if res[a][e] and not res[b].get(e)]
        print(f"gained in {b}: {gained}\nlost in {b}: {lost}")


if __name__ == "__main__":
    main()
