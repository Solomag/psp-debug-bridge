/*
 * Who may use the Wi-Fi link: the `allow=` addresses and the `password=` of pspdb.ini.
 * Plain functions, shared with the host tests.
 *
 * The password never crosses the network: the PSP sends 16 fresh bytes, the client answers
 * with HMAC-SHA1(password, those bytes). This proves who connects; the traffic after it is
 * neither encrypted nor signed (see SECURITY.md).
 */
#ifndef RC_AUTH_H
#define RC_AUTH_H

#define RC_ALLOW_MAX    8
#define RC_PASSWORD_MAX 63

typedef struct {
    unsigned int addr[RC_ALLOW_MAX], mask[RC_ALLOW_MAX];   /* host byte order */
    int n;
    int on;         /* an allow= line was there, even a bad one: nobody else gets in */
    int bad;        /* lines that could not be read */
} rc_allow;

static int rc_auth_end(char c) { return !c || c == '\r' || c == '\n' || c == ' ' || c == '\t'; }

/*
 * Whether an ini line's key is this one. More forgiving than the other settings: "Allow =" or a
 * byte order mark before it must not leave the PSP open to everybody without a word in the log.
 */
static int rc_key_is(const char *line, const char *key)
{
    if ((unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB && (unsigned char)line[2] == 0xBF) line += 3;
    while (*line == ' ' || *line == '\t') line++;
    for (; *key; key++, line++)
        if ((*line | 0x20) != *key) return 0;
    while (*line == ' ' || *line == '\t') line++;
    return !*line;
}

/* "a.b.c.d" or "a.b.c.d/bits"; 0, or -1 */
static int rc_ip_parse(const char *s, unsigned int *addr, unsigned int *mask)
{
    unsigned int a = 0;
    int part, bits = 32;
    while (*s == ' ' || *s == '\t') s++;
    for (part = 0; part < 4; part++) {
        unsigned int v = 0;
        int digits = 0;
        while (*s >= '0' && *s <= '9' && digits < 4) { v = v * 10 + (unsigned int)(*s++ - '0'); digits++; }
        if (!digits || v > 255) return -1;
        a = a << 8 | v;
        if (part < 3 && *s++ != '.') return -1;
    }
    if (*s == '/') {
        int digits = 0;
        bits = 0;
        s++;
        while (*s >= '0' && *s <= '9' && digits < 3) { bits = bits * 10 + (*s++ - '0'); digits++; }
        if (!digits || bits > 32) return -1;
    }
    if (!rc_auth_end(*s)) return -1;
    *mask = bits ? 0xFFFFFFFFu << (32 - bits) : 0;
    *addr = a & *mask;
    return 0;
}

static void rc_allow_add(rc_allow *l, const char *v)
{
    unsigned int a, m;
    l->on = 1;
    if (l->n >= RC_ALLOW_MAX || rc_ip_parse(v, &a, &m) < 0) { l->bad++; return; }
    l->addr[l->n] = a;
    l->mask[l->n++] = m;
}

static int rc_allowed(const rc_allow *l, unsigned int addr)
{
    int i;
    if (!l->on) return 1;
    for (i = 0; i < l->n; i++)
        if ((addr & l->mask[i]) == l->addr[i]) return 1;
    return 0;
}

/*
 * The value of password=, without the line end and the spaces around it. -1: longer than
 * RC_PASSWORD_MAX; the cut word is kept, so that nobody gets in rather than everybody.
 */
static int rc_password_set(char out[RC_PASSWORD_MAX + 1], const char *v)
{
    int n = 0, end;
    while (*v == ' ' || *v == '\t') v++;
    for (end = 0; v[end] && v[end] != '\r' && v[end] != '\n'; end++) { }
    while (end && (v[end - 1] == ' ' || v[end - 1] == '\t')) end--;
    for (; n < end && n < RC_PASSWORD_MAX; n++) out[n] = v[n];
    out[n] = 0;
    return end > RC_PASSWORD_MAX ? -1 : 0;
}

typedef void (*rc_sha1_fn)(const unsigned char *data, unsigned int size, unsigned char digest[20]);

/* HMAC-SHA1 of a message of at most 32 bytes, keyed with the password */
static void rc_auth_proof(const char *password, const unsigned char *msg, int n, unsigned char out[20], rc_sha1_fn sha1)
{
    unsigned char block[64 + 32], inner[20];
    int i, k = 0;
    if (n > 32) n = 32;
    while (password[k] && k < 64) k++;
    for (i = 0; i < 64; i++) block[i] = (unsigned char)((i < k ? password[i] : 0) ^ 0x36);
    for (i = 0; i < n; i++) block[64 + i] = msg[i];
    sha1(block, 64 + n, inner);
    for (i = 0; i < 64; i++) block[i] = (unsigned char)((i < k ? password[i] : 0) ^ 0x5C);
    for (i = 0; i < 20; i++) block[64 + i] = inner[i];
    sha1(block, 64 + 20, out);
}

/* the same time whatever differs */
static int rc_auth_same(const unsigned char *a, const unsigned char *b, int n)
{
    unsigned char d = 0;
    int i;
    for (i = 0; i < n; i++) d |= a[i] ^ b[i];
    return !d;
}

#endif
