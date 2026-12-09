// Harness: runs the DLL's MakeRect/Occludes on portals from a F10 dump and prints the cull count per
// door and camera point, in the same order as tools/occluder_sim.py (for cross-checking).
#include "../BlackHelm.cpp"
#include <vector>
struct P { float c[3], h[3]; };
int main(int argc, char** argv)
{
    FILE* f = fopen(argv[1], "r"); char line[1024]; std::vector<P> ps;
    while (fgets(line, sizeof line, f)) {
        const char* s = strstr(line, "c=("); if (!s) continue; P p;
        if (sscanf(s, "c=(%f %f %f) h=(%f %f %f)", &p.c[0], &p.c[1], &p.c[2], &p.h[0], &p.h[1], &p.h[2]) == 6) ps.push_back(p);
    }
    fclose(f);
    float doors[][3] = { {499,550,-2350},{301,547,-2350},{650,650,-2800},{750,650,-2800},{850,650,-3699},
                         {999,447,-2850},{950,450,-2999},{150,550,-3601},{250,550,-3501},{299,550,-3650},{1999,750,-3050} };
    for (auto& d : doors) {
        Blocker b = {}; b.x = d[0]; b.y = d[1]; b.z = d[2]; MakeRect(b, 50);
        printf("door (%g %g %g) rect=%d axis=%d plane=%g:", d[0], d[1], d[2], b.rect, b.axis, b.plane);
        for (int side = -1; side <= 1; side += 2) for (int dist : {60, 150, 300}) for (int lat : {-40, 0, 40}) {
            float eye[3] = { 0, b.y0 + 65, 0 }; eye[b.axis] = b.plane + side * dist; eye[b.lat] = b.lc + lat;
            std::vector<long long> seen; int n = 0;
            for (auto& p : ps) if (Occludes(b, eye, p.c, p.h)) {
                long long k = (long long)(p.c[0] * 7 + p.c[1] * 131 + p.c[2] * 977);
                bool dup = false; for (auto s2 : seen) if (s2 == k) dup = true;
                if (!dup) { seen.push_back(k); n++; }
            }
            printf(" %d", n);
        }
        printf("\n");
    }
}
