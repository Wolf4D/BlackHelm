// Per-frame revisit cut for the engine portal walk (traversal #1, 0x3f11c). Included from BlackHelm.cpp.
// The engine walks every simple path of portals (depth <= 18), so dense areas cost 10-20k portal tests/s.
// Rendering is already deduplicated per frame (mesh stamp = universe+0x15c), only the walk is repeated.
// Rule: within one frame, a portal that was already accepted at depth <= current depth is not walked again.
// dedupe=1: apply the rule.  dedupe=2: shadow mode - walk as usual, but count areas that ONLY the walks the
// rule would cut reach in that frame ("lost"); lost must stay 0 for the rule to be safe.  F6 cycles 2 -> 1 -> 0 -> 2.

static int g_dedupe = 0, g_dedupeIni = 0;
static int g_dedupeKey = VK_F6;
static const BYTE* volatile g_dPortal = 0;   // portal struct at the site-1 call (ebx)
static const BYTE* volatile g_dArea = 0;     // area being expanded ([ebp+10h])
struct DRec { const BYTE* p; DWORD frame; DWORD depth; };
static DRec g_dTab[4096];
static const int kDA = 4096;
static unsigned char g_seenReal[kDA], g_seenShadow[kDA];
static DWORD g_dFrame = 0xFFFFFFFF;
static int g_shadowDepth = -1;
static const BYTE* g_dRootPtr = 0;
static volatile LONG g_statSkip = 0, g_statWould = 0, g_statLost = 0, g_statFrames = 0, g_statLostMax = 0;
static int g_lostLogs = 0;
static volatile LONG g_ovLost = 0;   // lost areas for the overlay (Overlay.inc)

static DRec* DFind(const BYTE* p)
{
    DWORD h = ((DWORD)(size_t)p >> 4) * 2654435761u;
    for (int i = 0; i < kDA; i++)
    {
        DRec* r = &g_dTab[(h + i) & (kDA - 1)];
        if (r->p == p || r->p == 0) { r->p = p; return r; }
    }
    return 0;
}

static int DAreaIndex(BYTE* u, const BYTE* a)
{
    BYTE** ab = *(BYTE***)(u + 0x1b4 + 0x0c);
    BYTE** ae = *(BYTE***)(u + 0x1b4 + 0x10);
    int n = (int)(ae - ab);
    for (int i = 0; i < n && i < kDA; i++) if (ab[i] == a) return i;
    return -1;
}

static void DFrameEnd()
{
    if (g_dFrame == 0xFFFFFFFF) return;
    LONG lost = 0;
    for (int i = 0; i < kDA; i++) if (g_seenShadow[i] && !g_seenReal[i])
    {
        lost++;
        if (g_lostLogs < 20) { g_lostLogs++; Log("dedupe shadow: area %d reached only by a cut walk (frame %u)", i, g_dFrame); }
    }
    g_statLost += lost; g_ovLost += lost; if (lost > g_statLostMax) g_statLostMax = lost;
    g_statFrames++;
}

// returns true = skip this portal (dedupe=1 only); call before the engine box test
static bool DedupePre(DWORD depth, bool* wouldSkip, DRec** rec)
{
    *wouldSkip = false; *rec = 0;
    const BYTE* p = g_dPortal;
    BYTE* u = *(BYTE**)(g_base + RVA_UNIVERSE_PTR);
    if (!p || !u) return false;
    DWORD frame = *(DWORD*)(u + 0x15c);
    if (frame != g_dFrame)
    {
        DFrameEnd();
        g_dFrame = frame; g_shadowDepth = -1;
        memset(g_seenReal, 0, sizeof(g_seenReal)); memset(g_seenShadow, 0, sizeof(g_seenShadow));
        g_dRootPtr = 0;
    }
    if (g_shadowDepth >= 0 && (int)depth <= g_shadowDepth) g_shadowDepth = -1;   // cut subtree finished
    if (depth == 0 && g_dArea && g_dArea != g_dRootPtr)
    {
        g_dRootPtr = g_dArea;
        int ri = DAreaIndex(u, g_dArea);
        if (ri >= 0) g_seenReal[ri] = 1;
    }
    DRec* r = DFind(p); *rec = r;
    if (!r) return false;
    *wouldSkip = r->frame == frame && r->depth <= depth;
    if (*wouldSkip) g_statWould++;
    if (*wouldSkip && g_dedupe == 1) { g_statSkip++; return true; }
    return false;
}

static void DedupePost(DWORD depth, bool accepted, bool wouldSkip, DRec* r)
{
    const BYTE* p = g_dPortal;
    if (!p || !accepted) return;
    int t = *(const int*)p;
    bool inShadow = g_shadowDepth >= 0;
    if (t >= 0 && t < kDA) { if (inShadow) g_seenShadow[t] = 1; else g_seenReal[t] = 1; }
    if (inShadow) return;                                   // records as if the cut walk never ran
    if (wouldSkip) { if (g_dedupe == 2) g_shadowDepth = (int)depth; return; }
    if (r) { r->frame = g_dFrame; r->depth = depth; }
}
