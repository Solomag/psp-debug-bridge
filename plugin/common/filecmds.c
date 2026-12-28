/*
 * PSP Debug Bridge: the file commands behind `pspdb saves` and `pspdb plugins`
 * (pc/pspsaves.py, pc/pspplugins.py). Included by cmds.c, see there.
 */

/* RENAME: a = old path length, b = new path length, both follow; c = 1: the new name may exist
 * and is replaced (removed only once the old one is known to be there, both steps on the PSP, so
 * a dropped link cannot come between them). Same folder only: the system does not move files.
 * a = b = 0: only asks whether the plugin has RENAME, HASH, SWAP and the PLUGINS.TXT guard (-2 = yes) */
static int cmd_rename(const rc_req *q)
{
    char src[CMD_PATH_MAX], dst[CMD_PATH_MAX];
    rc_req q2 = *q;
    SceIoStat st;
    if (!q->a && !q->b) return send_resp(-2, 0);
    if (recv_path(q, src, sizeof(src)) < 0) return -1;
    q2.a = q->b;
    if (recv_path(&q2, dst, sizeof(dst)) < 0) return -1;
    if (flash_path(src) || flash_path(dst)) return send_resp(RC_ERR_PROTECTED, 0);
    memset(&st, 0, sizeof(st));
    int r = sceIoGetstat(src, &st);
    if (r >= 0) {
        /* the same name in another case is the same file: not to be removed */
        int i = 0, same;
        do {
            char x = src[i], y = dst[i];
            if (x >= 'A' && x <= 'Z') x += 32;
            if (y >= 'A' && y <= 'Z') y += 32;
            same = x == y;
        } while (same && src[i++]);
        cmd_fmt(g_put_old, sizeof(g_put_old), "%s%s", dst, PUT_OLD);
        /* (not when the source is that name itself: a file left by a power loss being put back) */
        if (q->c == 1 && !same && strcmp(src, g_put_old) && cmd_is_file(dst)) {
            /* the old one steps aside under a name of its own and goes only when the new
             * one has its name: power lost on the way leaves one of the two to find */
            sceIoRemove(g_put_old);
            r = sceIoRename(dst, g_put_old);
            if (r >= 0) {
                r = sceIoRename(src, dst);
                if (r < 0) sceIoRename(g_put_old, dst);
                else sceIoRemove(g_put_old);
            }
        } else {
            if (q->c == 1 && !same) sceIoRemove(dst);
            r = sceIoRename(src, dst);
        }
    }
    cmd_log("rename %s -> %s: %08X", src, dst, r);
    return send_resp(r < 0 ? r : 0, 0);
}

/* SWAP: a = length of "NEW\nNAME\nOLD", which follows: NAME gets the name OLD, NEW the name NAME.
 * Both renames in one command: a link lost on the way cannot leave the folder without its name */
static int cmd_swap(const rc_req *q)
{
    char t[3 * CMD_PATH_MAX], *p[3] = { t, 0, 0 };
    int i, n = 1;
    if (recv_path(q, t, sizeof(t)) < 0) return -1;
    for (i = 0; t[i]; i++)
        if (t[i] == '\n') {
            t[i] = 0;
            if (n == 3) return send_resp(-1, 0);
            p[n++] = t + i + 1;
        }
    if (n != 3) return send_resp(-1, 0);
    for (i = 0; i < 3; i++) if (flash_path(p[i])) return send_resp(RC_ERR_PROTECTED, 0);
    SceIoStat st;
    memset(&st, 0, sizeof(st));
    int r = sceIoGetstat(p[0], &st);
    if (r >= 0) r = sceIoRename(p[1], p[2]);
    if (r >= 0) {
        r = sceIoRename(p[0], p[1]);
        if (r < 0) sceIoRename(p[2], p[1]);
    }
    cmd_log("swap %s: %08X", p[1], r);
    return send_resp(r < 0 ? r : 0, 0);
}

/* SHA-1 of our own: no import that a firmware could lack */
typedef struct { unsigned int h[5], w[16], n; } sha1_ctx;     /* n: bytes so far (files < 4 GB) */

#define SHA1_ROL(x, s) (((x) << (s)) | ((x) >> (32 - (s))))

static void sha1_block(sha1_ctx *s)
{
    unsigned int a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4], f, k, t, *w = s->w;
    int i;
    for (i = 0; i < 80; i++) {
        if (i >= 16) {
            t = w[(i + 13) & 15] ^ w[(i + 8) & 15] ^ w[(i + 2) & 15] ^ w[i & 15];
            w[i & 15] = SHA1_ROL(t, 1);
        }
        if (i < 20)      { f = (b & c) | (~b & d);          k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d;                   k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
        else             { f = b ^ c ^ d;                   k = 0xCA62C1D6; }
        t = SHA1_ROL(a, 5) + f + e + k + w[i & 15];
        e = d; d = c; c = SHA1_ROL(b, 30); b = a; a = t;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e;
}

static void sha1_init(sha1_ctx *s)
{
    s->h[0] = 0x67452301; s->h[1] = 0xEFCDAB89; s->h[2] = 0x98BADCFE; s->h[3] = 0x10325476; s->h[4] = 0xC3D2E1F0;
    s->n = 0;
}

static void sha1_add(sha1_ctx *s, const unsigned char *p, int len)
{
    while (len-- > 0) {
        int i = s->n & 63;
        s->w[i >> 2] = (s->w[i >> 2] << 8) | *p++;
        s->n++;
        if (i == 63) sha1_block(s);
    }
}

static void sha1_end(sha1_ctx *s, unsigned char out[20])
{
    static const unsigned char pad[1] = { 0x80 }, zero[1] = { 0 };
    unsigned int n = s->n;
    int i;
    sha1_add(s, pad, 1);
    while ((s->n & 63) != 56) sha1_add(s, zero, 1);
    s->w[14] = n >> 29;
    s->w[15] = n << 3;
    sha1_block(s);
    for (i = 0; i < 20; i++) out[i] = s->h[i >> 2] >> (24 - 8 * (i & 3));
}

/* HASH: a = path length, path follows; status = file size (< 0: error), then 20 bytes of SHA-1 */
static int cmd_hash(const rc_req *q)
{
    CMD_IO_BUF(buf);
    char path[CMD_PATH_MAX];
    unsigned char out[20];
    sha1_ctx s;
    int n;
    if (recv_path(q, path, sizeof(path)) < 0) return -1;
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0) return send_resp(fd, 0);
    sha1_init(&s);
    while ((n = sceIoRead(fd, buf, CMD_IO_CHUNK)) > 0)
        sha1_add(&s, (unsigned char *)buf, n);
    sceIoClose(fd);
    if (n < 0) return send_resp(n, 0);
    unsigned int size = s.n;
    sha1_end(&s, out);
    if (send_resp((int)size, sizeof(out)) < 0) return -1;
    return tx_send(out, sizeof(out));
}
