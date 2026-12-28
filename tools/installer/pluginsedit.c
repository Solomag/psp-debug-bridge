#include <string.h>
#include "pluginsedit.h"

static char g_line[48] = ", ms0:/SEPLUGINS/pspdb/pspdb.prx, on";

void pe_set_drive(const char *drv)
{
    if (strcmp(drv, "ms0:") && strcmp(drv, "ef0:")) return;
    memcpy(g_line + 2, drv, 4);
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

static int ends_with_ci(const char *s, int n, const char *suf)
{
    int m = (int)strlen(suf);
    if (n < m) return 0;
    for (int i = 0; i < m; i++)
        if (lower(s[n - m + i]) != suf[i]) return 0;
    return 1;
}

typedef struct { char *o; int n, max, bad; } sink;

static void put(sink *k, const char *s, int n)
{
    if (k->n + n > k->max) { k->bad = 1; return; }
    memcpy(k->o + k->n, s, n);
    k->n += n;
}

/* one line (without its end of line) split as "game, path, state"; 1 when it has 3 fields */
static int split3(const char *l, int n, const char **g, int *gn, const char **p, int *pn, const char **s, int *sn)
{
    int c1 = -1, c2 = -1;
    for (int i = 0; i < n; i++)
        if (l[i] == ',') { if (c1 < 0) c1 = i; else if (c2 < 0) c2 = i; else return 0; }
    if (c2 < 0) return 0;
    *g = l; *gn = c1;
    *p = l + c1 + 1; *pn = c2 - c1 - 1;
    *s = l + c2 + 1; *sn = n - c2 - 1;
    while (*gn > 0 && (**g == ' ' || **g == '\t')) { (*g)++; (*gn)--; }
    while (*gn > 0 && ((*g)[*gn - 1] == ' ' || (*g)[*gn - 1] == '\t')) (*gn)--;
    while (*pn > 0 && (**p == ' ' || **p == '\t')) { (*p)++; (*pn)--; }
    while (*pn > 0 && ((*p)[*pn - 1] == ' ' || (*p)[*pn - 1] == '\t')) (*pn)--;
    while (*sn > 0 && (**s == ' ' || **s == '\t')) { (*s)++; (*sn)--; }
    while (*sn > 0 && ((*s)[*sn - 1] == ' ' || (*s)[*sn - 1] == '\t')) (*sn)--;
    return 1;
}

static int is_on(const char *s, int n) { return n >= 1 && (s[0] == '1' || (n >= 2 && lower(s[0]) == 'o' && lower(s[1]) == 'n')); }

/* which of vsh(1) umd(2) homebrew(4) a group field covers: "game" = umd + homebrew, "always" = all three */
static int eq_ci(const char *s, int n, const char *w)
{
    if ((int)strlen(w) != n) return 0;
    for (int i = 0; i < n; i++) if (lower(s[i]) != w[i]) return 0;
    return 1;
}

static int games(const char *g, int n)
{
    if (eq_ci(g, n, "vsh")) return 1;
    if (eq_ci(g, n, "umd")) return 2;
    if (eq_ci(g, n, "homebrew")) return 4;
    if (eq_ci(g, n, "game")) return 6;
    if (eq_ci(g, n, "always")) return 7;
    return 0;
}

int pe_edit(const char *in, int inlen, char *out, int outmax, int mode, pe_report *rep)
{
    pe_report r;
    memset(&r, 0, sizeof(r));
    sink k = { out, 0, outmax > 0 ? outmax - 1 : 0, 0 };   /* room for the NUL */
    const char *eol = "\r\n";
    for (int i = 0; i < inlen; i++) if (in[i] == '\n' && (i == 0 || in[i - 1] != '\r')) { eol = "\n"; break; }
    int eoln = (int)strlen(eol), covered = 0, p = 0, last_nl = 1;
    if (inlen >= 3 && (unsigned char)in[0] == 0xEF && (unsigned char)in[1] == 0xBB && (unsigned char)in[2] == 0xBF) {
        put(&k, in, 3);   /* UTF-8 BOM: kept, not part of the first line */
        p = 3;
    }
    while (p < inlen) {
        int e = p;
        while (e < inlen && in[e] != '\n') e++;
        int has_nl = e < inlen;
        int ln = e - p;
        if (ln > 0 && in[p + ln - 1] == '\r') ln--;
        const char *l = in + p, *g, *pa, *s;
        int gn, pn, sn;
        char name[24];
        int handled = 0;
        char c0 = ln > 0 ? l[0] : 0;
        if (c0 != '#' && c0 != ';' && !(ln > 1 && l[0] == '/' && l[1] == '/')
            && split3(l, ln, &g, &gn, &pa, &pn, &s, &sn)) {
            int ours = ends_with_ci(pa, pn, "pspdb/pspdb.prx");
            int old = ends_with_ci(pa, pn, "remotecontrol/remotectrl.prx");
            /* pspdb on the other drive (a list copied from a card to a PSP Go, or back): the files
             * are written to this drive, and two copies must never both load */
            int other = ours && pn > 4 && pa[3] == ':' && (lower(pa[0]) != g_line[2] || lower(pa[1]) != g_line[3]);
            if (other && mode == PE_INSTALL) ours = 0;
            int tn = 0;   /* the state word itself; a comment after it ("on ; note") stays */
            while (tn < sn && s[tn] != ' ' && s[tn] != '\t' && s[tn] != '#' && s[tn] != ';') tn++;
            int on = is_on(s, tn);
            if (ours) {
                r.found++;
                handled = 1;
                int want = mode == PE_INSTALL;
                if (on) r.was_on++;
                if (on != want && tn <= 3) {
                    /* same line, only the state changed: "game, path, on|off" keeps game and path as written */
                    int sfx = (int)(s - l);
                    put(&k, l, sfx);
                    put(&k, want ? "on" : "off", want ? 2 : 3);
                    put(&k, s + tn, ln - (int)(s - l) - tn);
                    if (want) r.turned_on++; else r.turned_off++;
                    on = want;
                } else {
                    put(&k, l, ln);
                }
                if (on) { r.enabled++; if (mode == PE_INSTALL) covered |= games(g, gn); }
                else if (mode == PE_DISABLE) { /* nothing */ }
            } else if ((old || other) && mode == PE_INSTALL && on) {
                int sfx = (int)(s - l);
                put(&k, l, sfx);
                put(&k, "off", 3);
                put(&k, s + tn, ln - (int)(s - l) - tn);
                if (old) r.old_off++; else r.other_off++;
                handled = 1;
            } else if (old && on) {
                r.old_on++;
            }
        }
        (void)name;
        if (!handled) put(&k, l, ln);
        if (has_nl) {
            /* keep the line's own end of line */
            put(&k, (p + ln < inlen && in[p + ln] == '\r') ? "\r\n" : "\n", (p + ln < inlen && in[p + ln] == '\r') ? 2 : 1);
        }
        last_nl = has_nl;
        p = e + (has_nl ? 1 : 0);
    }
    if (mode == PE_INSTALL) {
        static const struct { const char *g; int bit; } need[] = { { "vsh", 1 }, { "umd", 2 }, { "homebrew", 4 } };
        for (int i = 0; i < 3; i++) {
            if (covered & need[i].bit) continue;
            if (inlen > 0 && !last_nl) put(&k, eol, eoln);
            last_nl = 1;
            put(&k, need[i].g, (int)strlen(need[i].g));
            put(&k, g_line, (int)strlen(g_line));
            put(&k, eol, eoln);
            r.added++; r.found++; r.enabled++;
        }
    }
    if (k.bad) return -1;
    if (outmax > 0) out[k.n] = 0;
    if (rep) *rep = r;
    return k.n;
}
