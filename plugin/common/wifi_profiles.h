/* Which saved Wi-Fi connection to try: pspdb.ini may name several networks (one ssid= line
 * each), so the same card works at the router, on a phone's hotspot and on a Linux access
 * point. Plain C, also checked on the PC (tests/host). */
#ifndef RC_WIFI_PROFILES_H
#define RC_WIFI_PROFILES_H

#include <string.h>

#define RC_SSIDS    4
#define RC_PROFILES 10   /* saved connections the PSP's parameters are read for: 1..10 */

typedef struct {
    int n;
    char s[RC_SSIDS][33];
} rc_ssids;

/* one "ssid=" value (up to the end of the line); empty, repeated or one too many is dropped */
static void rc_ssid_add(rc_ssids *l, const char *v)
{
    char s[33];
    int i, k = 0;
    while (v[k] && v[k] != '\r' && v[k] != '\n' && k < 32) { s[k] = v[k]; k++; }
    s[k] = 0;
    if (!k || l->n >= RC_SSIDS) return;
    for (i = 0; i < l->n; i++)
        if (!strcmp(l->s[i], s)) return;
    memcpy(l->s[l->n++], s, sizeof(s));
}

/* saved: the connection's SSID and name, "" for an empty slot; index 0 = connection 1.
 * The connections named in pspdb.ini in its order, one per try, round and round;
 * none of them saved: the first saved one, or 1. */
static int rc_pick_profile(const rc_ssids *l, const char ssid[][33], const char name[][33],
                           const int *saved, int attempt)
{
    int found[RC_SSIDS], n = 0, first = 0, i, p, k;
    for (p = 0; p < RC_PROFILES; p++)
        if (saved[p] && !first) first = p + 1;
    for (i = 0; i < l->n; i++) {
        for (p = 0; p < RC_PROFILES; p++) {
            if (!saved[p] || (strcmp(ssid[p], l->s[i]) && strcmp(name[p], l->s[i]))) continue;
            for (k = 0; k < n && found[k] != p + 1; k++) ;
            if (k == n) found[n++] = p + 1;
            break;
        }
    }
    if (n) return found[(unsigned)attempt % n];
    return first ? first : 1;
}

#endif
