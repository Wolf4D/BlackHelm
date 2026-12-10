// leveladvfix=1 (default): keep one `leveladv=` line in setup.ini.
// `nextlevel=N` in a standalone game rewrites setup.ini and puts `leveladv=N` into the first empty line after the
// level list; it never replaces the old line. The engine reads the last one, so it works, but every level change
// adds a line and uses up an empty one. At process start (not in build mode) this keeps the value of the last
// `leveladv=` line in place of the first one and drops the others. The file is rewritten only when there were two
// or more lines; line endings are kept as they are (FPSC needs CRLF), the new file is written next to the old one
// and moved over it.
static int g_levelAdvFix = 1;

static void LevelAdvFix()
{
    char path[MAX_PATH]; _snprintf(path, MAX_PATH, "%ssetup.ini", g_dir);
    FILE* f = fopen(path, "rb"); if (!f) return;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > 1 << 20) { fclose(f); return; }
    char* d = (char*)malloc(n + 1); size_t got = fread(d, 1, n, f); fclose(f);
    if ((long)got != n) { free(d); return; }
    d[n] = 0;
    // line starts of every `leveladv=` line (case-insensitive, at column 0)
    int idx[64], cnt = 0;
    for (long i = 0; i < n && cnt < 64; i++)
        if ((i == 0 || d[i - 1] == '\n') && _strnicmp(d + i, "leveladv=", 9) == 0) idx[cnt++] = (int)i;
    if (cnt < 2) { free(d); return; }
    auto lineEnd = [&](int s) { int e = s; while (e < n && d[e] != '\n') e++; return e < n ? e + 1 : e; };   // past '\n'
    int ls = idx[cnt - 1], le = lineEnd(ls), ve = ls + 9;
    while (ve < le && d[ve] != '\r' && d[ve] != '\n') ve++;
    char val[64]; int vl = ve - (ls + 9); if (vl > 60) vl = 60; memcpy(val, d + ls + 9, vl); val[vl] = 0;
    char* o = (char*)malloc(n + 128); long w = 0, r = 0;
    for (int k = 0; k < cnt; k++)
    {
        int s = idx[k], e = lineEnd(s);
        memcpy(o + w, d + r, s - r); w += s - r;
        if (k == 0)
        {
            int ce = s + 9; while (ce < e && d[ce] != '\r' && d[ce] != '\n') ce++;   // keep this line's own ending
            w += sprintf(o + w, "leveladv=%s", val);
            memcpy(o + w, d + ce, e - ce); w += e - ce;
        }
        r = e;
    }
    memcpy(o + w, d + r, n - r); w += n - r;
    char tmp[MAX_PATH]; _snprintf(tmp, MAX_PATH, "%ssetup.ini.bhtmp", g_dir);
    FILE* t = fopen(tmp, "wb");
    bool ok = t && fwrite(o, 1, w, t) == (size_t)w; if (t) ok = (fclose(t) == 0) && ok;
    if (ok && MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        Log("leveladvfix: setup.ini had %d leveladv lines, kept one: leveladv=%s", cnt, val);
    else { DeleteFileA(tmp); Log("leveladvfix: could not rewrite setup.ini (%lu)", GetLastError()); }
    free(o); free(d);
}
