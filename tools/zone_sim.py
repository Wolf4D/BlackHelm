"""Offline ZoneBlocked over all engine portals for one eye. usage: zone_sim.py <zip> <universe> <log> x,y,z [areaFilter x,y,z]"""
import sys, math, subprocess, re
sys.argv_saved = sys.argv[:]
eye = tuple(map(float, sys.argv[4].split(',')))
sys.argv = sys.argv[:4]
exec(open('zones_runtime.py').read())
def comp(p):
    c = (math.floor(p[1] / 100), math.floor(p[0] / 100), math.floor(-p[2] / 100))
    if not (0 <= c[0] < 21 and -1 <= c[1] <= 41 and -1 <= c[2] <= 41): return None
    return d.f(c)
ce = comp(eye)
def blocked(c, h):
    n = [a for a in range(3) if h[a] < 0.5]
    if len(n) != 1: return False
    n = n[0]; dd = c[n] - eye[n]
    if abs(dd) < 1: return False
    a1, a2 = [a for a in range(3) if a != n]
    s1, s2 = math.ceil(h[a1] / 25), math.ceil(h[a2] / 25)
    for i in range(s1 + 1):
        for j in range(s2 + 1):
            p = [0, 0, 0]; p[n] = c[n] + (5 if dd > 0 else -5)
            t1 = -1 + 2 * i / s1 if s1 else 0; t2 = -1 + 2 * j / s2 if s2 else 0
            p[a1] = c[a1] + t1 * max(h[a1] - 2, 0); p[a2] = c[a2] + t2 * max(h[a2] - 2, 0)
            cp = comp(p)
            if cp is None or cp == ce: return False
    return True
pt = tuple(map(float, sys.argv_saved[5].split(','))) if len(sys.argv_saved) > 5 else None
for a, dd in A.items():
    r = dd['raw']
    inside = pt and r[0] <= pt[0] <= r[12] and r[4] <= pt[1] <= r[16] and r[8] <= pt[2] <= r[20]
    for t, pts in dd['p']:
        xs = [q[0] for q in pts]; ys = [q[1] for q in pts]; zs = [q[2] for q in pts]
        c = ((min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2, (min(zs) + max(zs)) / 2)
        h = ((max(xs) - min(xs)) / 2, (max(ys) - min(ys)) / 2, (max(zs) - min(zs)) / 2)
        tr = A[t]['raw']; tin = pt and tr[0] <= pt[0] <= tr[12] and tr[4] <= pt[1] <= tr[16] and tr[8] <= pt[2] <= tr[20]
        if tin:
            print(f'portal area {a} -> {t} (target holds point) c={c} h={h} blocked={blocked(c, h)}')
