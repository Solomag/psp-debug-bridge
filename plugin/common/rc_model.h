/*
 * PSP Debug Bridge: which PSP this is, and on which of its drives the plugin lives. No SDK
 * here: both modules use it, tests/host/test_host.c checks it.
 */
#ifndef RC_MODEL_H
#define RC_MODEL_H

/* sceKernelGetModel() -> the name on the box; the code itself is sent too (model_code) */
static inline const char *rc_model_name(int code)
{
    switch (code) {
    case 0: return "PSP-1000";
    case 1: return "PSP-2000";
    case 2: case 3: case 6: case 8: return "PSP-3000";
    case 4: return "PSP Go";
    case 10: return "PSP-E1000";
    }
    return "unknown";
}

/*
 * A number that tells one PSP from another, made from the six bytes of its Wi-Fi address
 * so that the address itself does not show in an `info` pasted into a bug report (no more
 * than that: who knows the recipe can find the address by trying them all):
 * FNV-1a, 64 bits, of which 48 are kept. out: 12 hex digits and the 0.
 */
static inline void rc_psp_id(const unsigned char mac[6], char out[13])
{
    static const char salt[] = "pspdb-id";
    unsigned long long h = 0xCBF29CE484222325ull;
    int i;
    for (i = 0; i < 8 + 6; i++) {
        h ^= i < 8 ? (unsigned char)salt[i] : mac[i - 8];
        h *= 0x100000001B3ull;
    }
    h ^= h >> 48;
    for (i = 0; i < 12; i++) {
        int d = (int)(h >> (44 - 4 * i)) & 15;
        out[i] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
    }
    out[12] = 0;
}

/*
 * The drive of a path as "ms0:" (the Memory Stick) or "ef0:" (the PSP Go's own memory),
 * lower case; anything else (host0:, no drive) counts as the Memory Stick.
 */
static inline const char *rc_root(const char *path)
{
    if (path && (path[0] == 'e' || path[0] == 'E') && (path[1] == 'f' || path[1] == 'F')
        && path[2] == '0' && path[3] == ':')
        return "ef0:";
    return "ms0:";
}

#endif
