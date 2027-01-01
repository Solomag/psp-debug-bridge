/*
 * PSP Debug Bridge: the commands, shared by both links. Included (#include)
 * by the Wi-Fi module (plugin/net/main.c, user mode, through the kernel
 * syscalls) and by the kernel module for USB (plugin/kernel/usb_link.c,
 * calling the same functions directly).
 *
 * The includer provides:
 *   int  tx_send(const void *p, int n);        0, or < 0: drop the client
 *   int  tx_recv(void *p, int n, int ms);      0, or < 0: timeout / gone
 *   int  tx_nap(int ms);                       sleep; 1 = give up at once (link going away)
 *   void cmd_log(const char *f, ...);
 *   int  cmd_fmt(char *o, int max, const char *f, ...);   %s %d %u %X %08X %c
 *   unsigned cmd_free_kb(void);                largest free block in the program's partition
 *   int  cmd_status_text(char *t, int max);    the PING line
 *   const char *cmd_mode(void), *cmd_game(void), *cmd_ip(void), *cmd_net(void), *cmd_link(void);
 *   int  cmd_usb(int mode);                    RC_CMD_USB
 * and the rc* kernel functions (rc_protocol.h). Optional:
 *   CMD_TX_FLUSH()                             push out what tx_send buffered: 0 or < 0
 */

#define CMD_W 480
#define CMD_H 272
#define CMD_RELEASE_GAP_MS 70
#define CMD_PATH_MAX 200
#ifndef CMD_IO_CHUNK
#define CMD_IO_CHUNK 1024      /* file read/write block, a multiple of 512 (the Memory Stick sector).
                                  On Wi-Fi a GET sends it with its 4-byte length in one tx_send; a
                                  bigger block made PUT (recv then write, serialized) slower, not faster */
#endif
#ifdef CMD_IO_STATIC           /* one serving thread (USB): the file buffer is static, not on its stack */
static char g_io_buf[CMD_IO_CHUNK] __attribute__((aligned(64)));
#define CMD_IO_BUF(name) char *name = g_io_buf
#else                          /* Wi-Fi: the data is 64-byte aligned (fast card I/O), with 64 bytes of
                                  headroom, so a chunk's 4-byte length sits just before the data and the
                                  two leave in one tx_send (one burst, not a 4-byte packet of its own) */
#define CMD_IO_BUF(name) char name##_store[64 + CMD_IO_CHUNK] __attribute__((aligned(64))); \
                         char *name = name##_store + 64
#endif
#ifndef CMD_TX_FLUSH
#define CMD_TX_FLUSH() 0
#endif

static int send_resp(int status, unsigned int len)
{
    rc_resp r = { RC_RESP_MAGIC, status, len };
    return tx_send(&r, sizeof(r));
}

static int send_chunk(const void *data, unsigned int n)
{
    if (tx_send(&n, 4) < 0) return -1;
    return n ? tx_send(data, n) : 0;
}

/* a non-empty file chunk out of a CMD_IO_BUF buffer. Wi-Fi: its length and its data leave in one
 * tx_send, one TCP segment (a separate 4-byte length would be a packet of its own under TCP_NODELAY);
 * USB: the two-part send_chunk, as its own framing coalesces and its buffer is DMA-aligned and static */
#ifdef CMD_IO_STATIC
#define send_read_chunk(buf, n) send_chunk((buf), (n))
#else
static int send_read_chunk(char *buf, int n)
{
    memcpy(buf - 4, &n, 4);
    return tx_send(buf - 4, n + 4);
}
#endif

/* the kernel module grabs and compresses the frame; we only send it */
static int cmd_shot(const rc_req *q)
{
    char buf[4 + 1456];       /* a chunk with its length, one TCP segment */
    int half = q->a == 1;
    rcPowerTick();
    int fmt = rcShotBegin((half ? RC_SHOT_HALF : 0) | (q->cmd == RC_CMD_DELTA ? RC_SHOT_DELTA : 0), q->b, q->c);
    if (fmt < 0) {
        cmd_log("shot: %08X", fmt);
        return send_resp(fmt, 0);
    }
    int ok = send_resp(0, RC_LEN_CHUNKED) == 0;
    rc_shot_hdr hdr = { half ? CMD_W / 2 : CMD_W, half ? CMD_H / 2 : CMD_H, fmt & 0xFF, (fmt >> 8) & 0xFF };
    if (ok) ok = send_chunk(&hdr, sizeof(hdr)) == 0;
    while (ok) {
        int n = rcShotRead(buf + 4, sizeof(buf) - 4);
        if (n < 0) { cmd_log("shot read %d", n); ok = 0; break; }
        if (n == 0) break;
        memcpy(buf, &n, 4);   /* one send: a separate length is a packet of its own on Wi-Fi */
        ok = tx_send(buf, n + 4) == 0;
    }
    rcShotEnd();
    if (ok) ok = send_chunk(NULL, 0) == 0;
    return ok ? 0 : -1;
}

/* put, copy, delete and mkdir never touch the PSP's own flash or raw storage devices (flash0:
 * flash1: lflash0:0,1 fatfmt0: ipl: msstor0p1: ...): a wrong write there can brick the PSP.
 * Refused when the device part (before the first ':'), compared without case, contains one of
 * the names; and when "flashN:" / "lflash" shows up anywhere (a path that wanders into a device). */
static int ci_has(const char *s, const char *end, const char *w)
{
    for (; s < end; s++) {
        int i = 0;
        for (; w[i] && s + i < end; i++) {
            char c = s[i];
            if (c >= 'A' && c <= 'Z') c += 32;
            if (c != w[i]) break;
        }
        if (!w[i]) return 1;
    }
    return 0;
}

static int flash_path(const char *p)
{
    static const char *const dev[] = { "flash", "fatfmt", "ipl", "msstor", "fatmsfmt", 0 };
    const char *end = p;
    while (*end && *end != ':') end++;
    const char *all = p;
    while (*all) all++;
    int i;
    if (*end == ':')
        for (i = 0; dev[i]; i++) if (ci_has(p, end, dev[i])) return 1;
    return ci_has(p, all, "flash0:") || ci_has(p, all, "flash1:") || ci_has(p, all, "flash2:")
        || ci_has(p, all, "flash3:") || ci_has(p, all, "lflash");
}

/* path of a.length bytes follows the request */
static int recv_path(const rc_req *q, char *path, int max)
{
    if (q->a == 0 || q->a >= (unsigned)max) return -1;
    if (tx_recv(path, q->a, 10000) < 0) return -1;
    path[q->a] = 0;
    return 0;
}

/* GET: status = file size, then the bytes chunked */
static int cmd_getfile(const rc_req *q)
{
    CMD_IO_BUF(buf);
    char path[CMD_PATH_MAX];
    if (recv_path(q, path, sizeof(path)) < 0) return -1;
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0) return send_resp(fd, 0);
    SceOff whole = sceIoLseek(fd, 0, PSP_SEEK_END);
    if (whole > 0x7FFFFFFF) {           /* the status is the size, and a signed one */
        sceIoClose(fd);
        return send_resp(RC_ERR_TOO_BIG, 0);
    }
    int size = (int)whole;
    sceIoLseek(fd, 0, PSP_SEEK_SET);
    int ok = send_resp(size, RC_LEN_CHUNKED) == 0;
    int n;
    while (ok && (n = sceIoRead(fd, buf, CMD_IO_CHUNK)) > 0)
        ok = send_read_chunk(buf, n) == 0;
    sceIoClose(fd);
    if (ok) ok = send_chunk(NULL, 0) == 0;
    return ok ? 0 : -1;
}

/*
 * A file gets its name only when it is whole (PUT, COPY): the content comes in under a
 * name of its own and then takes the place of the old file, if there is one. A transfer
 * that fails leaves the old file as it was, and nothing where there was none.
 */
#define PUT_NEW ".pspdb-new"
#define PUT_OLD ".pspdb-old"
static char g_put_new[CMD_PATH_MAX + 12], g_put_old[CMD_PATH_MAX + 12];
static char g_put_left[CMD_PATH_MAX + 12];     /* what a PC that took the stick mid-transfer left of it */

static int cmd_is_file(const char *path)
{
    SceIoStat st;
    memset(&st, 0, sizeof(st));
    return sceIoGetstat(path, &st) >= 0 && !FIO_S_ISDIR(st.st_mode);
}

static SceUID put_open(const char *path)
{
    cmd_fmt(g_put_new, sizeof(g_put_new), "%s%s", path, PUT_NEW);
    return sceIoOpen(g_put_new, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
}

/* the stick is ours again: the half of a file that could not be removed then goes now */
static void put_sweep(void)
{
    if (!g_put_left[0] || (rcStatus() & RC_STATUS_STORAGE)) return;
    int r = sceIoRemove(g_put_left);
    cmd_log("put: %s left by a transfer the PC cut, removed: %08X", g_put_left, r);
    if (r >= 0 || r == (int)0x80010002) g_put_left[0] = 0;
}

/* after the file is closed. whole: it gets the name (0, or < 0 and the old file is back);
 * not whole: what came is removed */
static int put_done(const char *path, int whole)
{
    int r;
    if (rcStatus() & RC_STATUS_STORAGE) {       /* the stick is the PC's: nothing to do now */
        memcpy(g_put_left, g_put_new, sizeof(g_put_left));
        return RC_ERR_STORAGE;
    }
    if (!whole) {
        sceIoRemove(g_put_new);
        return 0;
    }
    if (!cmd_is_file(path)) {
        r = sceIoRename(g_put_new, path);
    } else {
        cmd_fmt(g_put_old, sizeof(g_put_old), "%s%s", path, PUT_OLD);
        sceIoRemove(g_put_old);
        r = sceIoRename(path, g_put_old);
        if (r >= 0) {
            r = sceIoRename(g_put_new, path);
            if (r < 0) sceIoRename(g_put_old, path);
            else sceIoRemove(g_put_old);
        }
    }
    if (r < 0) sceIoRemove(g_put_new);
    return r;
}

/* PUT: b = size; the bytes follow the path; status = bytes written.
 * c != 0: acknowledged every c bytes (RC_PUT_ACK), the data only after the first one */
static int put_ack(unsigned int got)
{
    if (send_resp(RC_PUT_ACK, got) < 0) return -1;
    return CMD_TX_FLUSH();
}

static int cmd_putfile(const rc_req *q)
{
    CMD_IO_BUF(buf);
    char path[CMD_PATH_MAX];
    unsigned int win = q->c, got = 0, left = q->b;
    int fill = 0, written = 0;
    if (recv_path(q, path, sizeof(path)) < 0) return -1;
    SceUID fd = flash_path(path) ? (SceUID)RC_ERR_PROTECTED : put_open(path);
    if (win) {
        if (fd < 0) return send_resp(fd, 0);    /* refused: no data comes */
        if (put_ack(0) < 0) { sceIoClose(fd); put_done(path, 0); return -1; }
    }
    while (left) {
        int n = left > (unsigned)(CMD_IO_CHUNK - fill) ? CMD_IO_CHUNK - fill : (int)left;
        if (win && (unsigned)n > win - got % win) n = win - got % win;
        if (tx_recv(buf + fill, n, 30000) < 0) {
            if (fd >= 0) { sceIoClose(fd); put_done(path, 0); }
            return -1;
        }
        fill += n;
        got += n;
        left -= n;
        /* acknowledged before the write: the PC sends on meanwhile */
        if (win && (got % win == 0 || !left) && put_ack(got) < 0) {
            if (fd >= 0) { sceIoClose(fd); put_done(path, 0); }
            return -1;
        }
        if (fill == CMD_IO_CHUNK || !left) {
            if (fd >= 0 && (rcStatus() & RC_STATUS_STORAGE)) {
                sceIoClose(fd);         /* a PC took the stick meanwhile: the rest is only received */
                put_done(path, 0);
                fd = RC_ERR_STORAGE;
            }
            if (fd >= 0 && sceIoWrite(fd, buf, fill) == fill) written += fill;
            fill = 0;
        }
    }
    if (fd < 0) return send_resp(fd, 0);
    int whole = sceIoClose(fd) >= 0 && written == (int)q->b;
    int r = put_done(path, whole);
    cmd_log("put %s: %d bytes, %08X", path, written, r);
    return send_resp(r < 0 ? r : whole ? written : -4, 0);
}

/* COPY: a = source path length, b = target path length (PSPLink: host0: to the Memory Stick) */
static int cmd_copy(const rc_req *q)
{
    CMD_IO_BUF(buf);
    char src[CMD_PATH_MAX], dst[CMD_PATH_MAX];
    rc_req q2 = *q;
    if (recv_path(q, src, sizeof(src)) < 0) return -1;
    q2.a = q->b;
    if (recv_path(&q2, dst, sizeof(dst)) < 0) return -1;
    if (flash_path(dst)) return send_resp(RC_ERR_PROTECTED, 0);
    SceUID in = sceIoOpen(src, PSP_O_RDONLY, 0);
    if (in < 0) return send_resp(in, 0);
    SceUID out = put_open(dst);
    if (out < 0) { sceIoClose(in); return send_resp(out, 0); }
    int n, total = 0, err = 0;
    while ((n = sceIoRead(in, buf, CMD_IO_CHUNK)) > 0) {
        if (rcStatus() & RC_STATUS_STORAGE) { err = RC_ERR_STORAGE; break; }
        if (tx_nap(0)) { err = -4; break; }      /* the network is wanted elsewhere */
        int w = sceIoWrite(out, buf, n);
        if (w != n) { err = w < 0 ? w : -4; break; }
        total += n;
    }
    if (n < 0) err = n;
    sceIoClose(in);
    if (sceIoClose(out) < 0 && !err) err = -4;
    int r = put_done(dst, !err);
    if (r < 0 && !err) err = r;
    cmd_log("copy %s -> %s: %d bytes, %08X", src, dst, total, err);
    return send_resp(err ? err : total, 0);
}

/* DELETE: a file, or an empty folder; status = result of sceIoRemove / sceIoRmdir */
static int cmd_delete(const rc_req *q)
{
    char path[CMD_PATH_MAX];
    if (recv_path(q, path, sizeof(path)) < 0) return -1;
    if (flash_path(path)) return send_resp(RC_ERR_PROTECTED, 0);
    int r = sceIoRemove(path);
    if (r < 0) {
        int r2 = sceIoRmdir(path);
        if (r2 >= 0) r = r2;
    }
    cmd_log("delete %s: %08X", path, r);
    return send_resp(r, 0);
}

/* LIST: status = entries, then chunked text lines "D|F <size> <name>\n" */
static SceIoDirent g_dent;
static int cmd_list(const rc_req *q)
{
    char path[CMD_PATH_MAX], line[300];
    if (recv_path(q, path, sizeof(path)) < 0) return -1;
    SceUID d = sceIoDopen(path);
    if (d < 0) return send_resp(d, 0);
    int ok = send_resp(0, RC_LEN_CHUNKED) == 0;
    for (;;) {
        memset(&g_dent, 0, sizeof(g_dent));
        if (!ok) break;
        int more = sceIoDread(d, &g_dent);
        if (more < 0) {
            /* a short list must not pass for the whole folder (a backup is made from it): the
             * error ends it, for a client that asked for that; any other is dropped instead */
            cmd_log("list %s: read %08X", path, more);
            if (q->b == RC_LIST_ERRORS) {
                unsigned int mark[2] = { RC_CHUNK_ERROR, (unsigned int)more };
                sceIoDclose(d);
                return tx_send(mark, sizeof(mark));
            }
            ok = 0;
        }
        if (more <= 0) break;
        if (!strcmp(g_dent.d_name, ".") || !strcmp(g_dent.d_name, "..")) continue;
        int n = cmd_fmt(line, sizeof(line), "%c %u %s\n", FIO_S_ISDIR(g_dent.d_stat.st_mode) ? 'D' : 'F',
                        (unsigned)g_dent.d_stat.st_size, g_dent.d_name);
        if (n > (int)sizeof(line) - 1) n = sizeof(line) - 1;
        ok = send_chunk(line, n) == 0;
    }
    sceIoDclose(d);
    if (ok) ok = send_chunk(NULL, 0) == 0;
    return ok ? 0 : -1;
}

static int cmd_mkdir(const rc_req *q)
{
    char path[CMD_PATH_MAX];
    if (recv_path(q, path, sizeof(path)) < 0) return -1;
    if (flash_path(path)) return send_resp(RC_ERR_PROTECTED, 0);
    int r = sceIoMkdir(path, 0777);
    if (r == (int)0x80010011) r = 0;   /* already exists */
    return send_resp(r, 0);
}

#include "filecmds.c"      /* RENAME, HASH, SWAP */

static int cmd_run(const rc_req *q)
{
    char path[CMD_PATH_MAX];
    if (recv_path(q, path, sizeof(path)) < 0) return -1;
    int r = rcRun(path, q->b);
    cmd_log("run %s (%d): %08X", path, q->b, r);
    return send_resp(r, 0);
}

#include "rc_model.h"

/* INFO: key=value lines (battery, clocks, firmware, ARK, Memory Stick, memory, which PSP) */
static int cmd_info(void)
{
    int v[RC_INFO_COUNT];
    char t[896];
    memset(v, 0, sizeof(v));
    v[RC_INFO_MODEL] = v[RC_INFO_MAC_HI] = -1;      /* a kernel module older than 2.15 leaves them */
    rcInfo(v, RC_INFO_COUNT);
    /* Memory Stick space: devctl 0x02425818 fills cluster counts */
    struct { u32 max_clusters, free_clusters, max_sectors, sector_size, sectors_per_cluster; } ms;
    void *pms = &ms;
    unsigned int ms_free_mb = 0, ms_total_mb = 0;
    memset(&ms, 0, sizeof(ms));
    if (sceIoDevctl("ms0:", 0x02425818, &pms, sizeof(pms), NULL, 0) >= 0) {
        unsigned int cl_kb = ms.sector_size * ms.sectors_per_cluster / 1024;
        ms_free_mb = ms.free_clusters / 1024 * cl_kb + (ms.free_clusters % 1024) * cl_kb / 1024;
        ms_total_mb = ms.max_clusters / 1024 * cl_kb + (ms.max_clusters % 1024) * cl_kb / 1024;
    }
    /* the PSP Go's own memory, where there is one */
    unsigned int ef_free_mb = 0, ef_total_mb = 0;
    memset(&ms, 0, sizeof(ms));
    int ef = sceIoDevctl("ef0:", 0x02425818, &pms, sizeof(pms), NULL, 0) >= 0;
    if (ef) {
        unsigned int cl_kb = ms.sector_size * ms.sectors_per_cluster / 1024;
        ef_free_mb = ms.free_clusters / 1024 * cl_kb + (ms.free_clusters % 1024) * cl_kb / 1024;
        ef_total_mb = ms.max_clusters / 1024 * cl_kb + (ms.max_clusters % 1024) * cl_kb / 1024;
    }
    char id[13] = "";
    if (v[RC_INFO_MAC_HI] >= 0) {
        unsigned char mac[6];
        int i;
        for (i = 0; i < 4; i++) mac[i] = (unsigned char)((unsigned int)v[RC_INFO_MAC_LO] >> (8 * i));
        mac[4] = (unsigned char)v[RC_INFO_MAC_HI];
        mac[5] = (unsigned char)(v[RC_INFO_MAC_HI] >> 8);
        rc_psp_id(mac, id);
    }
    int n = cmd_fmt(t, sizeof(t),
        "version=%s\nlink=%s\nmode=%s\ngame=%s\nip=%s\nnet=%s\n"
        "battery=%d%%\nbattery_minutes=%d\nbattery_mv=%d\nbattery_temp=%d\nbattery_present=%d\n"
        "battery_full_mah=%d\nbattery_remain_mah=%d\n"
        "charging=%d\nac=%d\ncpu_mhz=%d\nbus_mhz=%d\nfirmware=%X\nhen_api=%X\nhen_api_minor=%X\napitype=%X\n"
        "ms_free_mb=%u\nms_total_mb=%u\nram_free_kb=%u\nkernel_free_kb=%d\nusb=%s\n",
        RC_VERSION, cmd_link(), cmd_mode(), cmd_game(), cmd_ip(), cmd_net(),
        v[RC_INFO_BATT_PERCENT], v[RC_INFO_BATT_MINUTES], v[RC_INFO_BATT_MV], v[RC_INFO_BATT_TEMP],
        v[RC_INFO_BATT_EXISTS], v[RC_INFO_BATT_FULL_MAH], v[RC_INFO_BATT_REMAIN_MAH], v[RC_INFO_CHARGING], v[RC_INFO_AC], v[RC_INFO_CPU_MHZ], v[RC_INFO_BUS_MHZ],
        v[RC_INFO_FW], v[RC_INFO_HEN], v[RC_INFO_HEN_MINOR], v[RC_INFO_APITYPE],
        ms_free_mb, ms_total_mb, cmd_free_kb(), v[RC_INFO_KFREE_KB],
        rc_usb_state_name(rcStatus() >> RC_STATUS_USB_SHIFT & 15));
    if (n > (int)sizeof(t) - 1) n = sizeof(t) - 1;
    /* which PSP, and the drive the plugin and its PLUGINS.TXT are on */
    n += cmd_fmt(t + n, sizeof(t) - n, "model=%s\nmodel_code=%d\nid=%s\nroot=%s\n",
                 rc_model_name(v[RC_INFO_MODEL]), v[RC_INFO_MODEL], id, rc_root(g_dir));
    if (n > (int)sizeof(t) - 1) n = sizeof(t) - 1;
    if (ef) n += cmd_fmt(t + n, sizeof(t) - n, "ef_free_mb=%u\nef_total_mb=%u\n", ef_free_mb, ef_total_mb);
    if (n > (int)sizeof(t) - 1) n = sizeof(t) - 1;
#ifdef CMD_INFO_EXTRA               /* the net module adds its pool numbers here (nothing on USB) */
    n += CMD_INFO_EXTRA(t + n, sizeof(t) - n);
    if (n > (int)sizeof(t) - 1) n = sizeof(t) - 1;
#endif
    int r = send_resp(0, n);
    return r == 0 ? tx_send(t, n) : r;
}

/* MODLOG: the journal of started modules, text lines batched into chunks */
static int cmd_modlog(void)
{
    char buf[1024];
    char line[128];
    int used = 0, idx;
    int n = rcModLog(0, line, sizeof(line));
    if (n <= 0) return send_resp(n < 0 ? n : -1, 0);
    int ok = send_resp(0, RC_LEN_CHUNKED) == 0;
    for (idx = 1; ok && n > 0; idx++) {
        if (used + n > (int)sizeof(buf)) {
            ok = send_chunk(buf, used) == 0;
            used = 0;
        }
        memcpy(buf + used, line, n);
        used += n;
        n = rcModLog(idx, line, sizeof(line));
    }
    if (ok && used) ok = send_chunk(buf, used) == 0;
    if (ok) ok = send_chunk(NULL, 0) == 0;
    return ok ? 0 : -1;
}

/*
 * OUTPUT: the program's captured stdout/stderr, from a cursor (q->a = bytes the
 * PC already has). First chunk is a header of two u32 { total, dropped }; the
 * data chunks that follow are the bytes from max(cursor, dropped) up to total.
 * rcOutput(RC_OUTPUT_GRAB) freezes the ring into a kernel-side snapshot in one
 * atomic step, and we stream that frozen window out in pieces: it does not move
 * between pieces, so a chatty program cannot wrap the ring and leave a silent gap,
 * and the 16 KB buffer stays in the kernel, not in this shared code that the
 * memory-tight Wi-Fi module also compiles. The header's `dropped`/`first` matches
 * the snapshot exactly.
 */
static int cmd_output(const rc_req *q)
{
    char buf[1024];
    rc_out_stat st;
    int len = rcOutput(RC_OUTPUT_GRAB, NULL, 0, &st);
    if (!st.active) return send_resp(RC_OUTPUT_OFF, 0);
    if (send_resp(0, RC_LEN_CHUNKED) != 0) return -1;

    unsigned int hdr[2] = { st.total, st.first };
    int ok = send_chunk(hdr, sizeof(hdr)) == 0;
    unsigned int skip = q->a > st.first ? q->a - st.first : 0;   /* bytes the PC already has */
    int off = skip > (unsigned int)len ? len : (int)skip;
    while (ok && off < len) {
        int n = rcOutput((unsigned int)off, buf, sizeof(buf), 0);
        if (n <= 0) break;
        ok = send_chunk(buf, n) == 0;
        off += n;
    }
    if (ok) ok = send_chunk(NULL, 0) == 0;
    return ok ? 0 : -1;
}

/* PS: modules, then threads, as text lines batched into chunks */
static int cmd_ps(void)
{
    char buf[1024];
    char line[160];
    int used = 0, kind, idx;
    int ok = send_resp(0, RC_LEN_CHUNKED) == 0;
    for (kind = RC_PS_MODULES; ok && kind <= RC_PS_THREADS; kind++) {
        for (idx = 0; ok; idx++) {
            int n = rcPsItem(kind, idx, line, sizeof(line)), err = n < 0;
            if (n == 0) break;
            if (err) {
                /* "E|kind|code": the PC shows it instead of an empty list */
                cmd_log("ps %d/%d: %08X", kind, idx, n);
                n = cmd_fmt(line, sizeof(line), "E|%d|%08X\n", kind, n);
            }
            if (used + n > (int)sizeof(buf)) {
                ok = send_chunk(buf, used) == 0;
                used = 0;
            }
            memcpy(buf + used, line, n);
            used += n;
            if (err) break;
        }
    }
    if (ok && used) ok = send_chunk(buf, used) == 0;
    if (ok) ok = send_chunk(NULL, 0) == 0;
    return ok ? 0 : -1;
}

/* MEM: the partitions and memory blocks, as text lines batched into chunks */
static int cmd_mem(void)
{
    char buf[1024];
    char line[160];
    int used = 0, idx;
    int ok = send_resp(0, RC_LEN_CHUNKED) == 0;
    for (idx = 0; ok; idx++) {
        int n = rcMemItem(idx, line, sizeof(line));
        if (n == 0) break;
        if (n < 0) {
            cmd_log("mem %d: %08X", idx, n);
            n = cmd_fmt(line, sizeof(line), "E|mem|%08X\n", n);
        }
        if (used + n > (int)sizeof(buf)) {
            ok = send_chunk(buf, used) == 0;
            used = 0;
        }
        memcpy(buf + used, line, n);
        used += n;
        if (line[0] == 'E' && line[2] == 'm' && line[3] == 'e') break;   /* E|mem: rcMemItem failed */
    }
    if (ok && used) ok = send_chunk(buf, used) == 0;
    if (ok) ok = send_chunk(NULL, 0) == 0;
    return ok ? 0 : -1;
}

/* PEEK: a = address, b = length; status = length or the error, then the bytes chunked */
static int cmd_peek(const rc_req *q)
{
    char buf[4 + 1024];       /* a chunk with its length, as in cmd_shot */
    unsigned int addr = q->a, left = q->b;
    if (left == 0 || left > 32 * 1024 * 1024) return send_resp(-1, 0);
    /* the whole range first, so a refusal comes before any data */
    int r = rcPeek(addr, NULL, (int)left);
    if (r < 0) return send_resp(r, 0);
    int ok = send_resp(q->b, RC_LEN_CHUNKED) == 0;
    while (ok && left) {
        int n = left > sizeof(buf) - 4 ? (int)sizeof(buf) - 4 : (int)left;
        n = rcPeek(addr, buf + 4, n);
        if (n <= 0) { ok = 0; break; }
        memcpy(buf, &n, 4);
        ok = tx_send(buf, n + 4) == 0;
        addr += n;
        left -= n;
    }
    if (ok) ok = send_chunk(NULL, 0) == 0;
    return ok ? 0 : -1;
}

static int cmd_freeze(const rc_req *q)
{
    rc_freeze list[RC_FREEZE_MAX];
    int op = q->c >> 8;
    int n = rcFreeze(op, q->a, q->b, q->c & 0xFF, list, sizeof(list));
    if (op != RC_FREEZE_LIST || n < 0)
        return send_resp(n, 0);
    int r = send_resp(n, n * sizeof(list[0]));
    return r == 0 && n ? tx_send(list, n * sizeof(list[0])) : r;
}

static int cmd_macro(const rc_req *q)
{
    rc_step buf[RC_MACRO_CHUNK];
    if (q->a == RC_MACRO_LOAD) {
        if (q->c > sizeof(buf) || q->c % sizeof(buf[0]))
            return -1;                  /* cannot tell where the next request starts */
        if (q->c && tx_recv(buf, q->c, 30000) < 0)
            return -1;
        return send_resp(rcMacro(RC_MACRO_LOAD, q->b, buf, q->c), 0);
    }
    if (q->a == RC_MACRO_STATUS) {
        rc_macro_status st;
        int r = rcMacro(RC_MACRO_STATUS, 0, &st, sizeof(st));
        if (r < 0) return send_resp(r, 0);
        r = send_resp(0, sizeof(st));
        return r == 0 ? tx_send(&st, sizeof(st)) : r;
    }
    if (q->a != RC_MACRO_READ)
        return send_resp(rcMacro(q->a, q->b, NULL, 0), 0);
    int first = 0, n = rcMacro(RC_MACRO_READ, 0, buf, sizeof(buf));
    if (n < 0) return send_resp(n, 0);
    int ok = send_resp(0, RC_LEN_CHUNKED) == 0;
    while (ok && n > 0) {
        ok = send_chunk(buf, n * sizeof(buf[0])) == 0;
        first += n;
        n = rcMacro(RC_MACRO_READ, first, buf, sizeof(buf));
    }
    if (ok) ok = send_chunk(NULL, 0) == 0;
    return ok ? 0 : -1;
}

/* TRACE: a = RC_TRACE_*, b = its argument */
static int cmd_trace(const rc_req *q)
{
    char buf[RC_TRACE_CHUNK];
    if (q->a == RC_TRACE_STATUS) {
        rc_trace_status st;
        int r = rcTrace(RC_TRACE_STATUS, 0, &st, sizeof(st));
        if (r < 0) return send_resp(r, 0);
        r = send_resp(0, sizeof(st));
        return r == 0 ? tx_send(&st, sizeof(st)) : r;
    }
    if (q->a != RC_TRACE_READ)
        return send_resp(rcTrace(q->a, q->b, NULL, 0), 0);
    int first = q->b, ok = send_resp(0, RC_LEN_CHUNKED) == 0;
    while (ok) {
        int n = rcTrace(RC_TRACE_READ, first, buf, sizeof(buf));
        if (n <= 0) break;
        ok = send_chunk(buf, n) == 0;
        first += n / sizeof(rc_trace_rec);
    }
    if (ok) ok = send_chunk(NULL, 0) == 0;
    return ok ? 0 : -1;
}

#include "cmd_prof.h"

static int cmd_load(const rc_req *q)
{
    char path[CMD_PATH_MAX];
    if (recv_path(q, path, sizeof(path)) < 0) return -1;
    int r = rcLoad(path, q->b);
    cmd_log("load %s (%d): %08X", path, q->b, r);
    return send_resp(r, 0);
}

/* PAD: hold buttons until b ms from now and answer at once (live view sends it again while keys are down) */
static int cmd_pad(const rc_req *q)
{
    rcInput(q->a, q->b > RC_MAX_HOLD_MS ? RC_MAX_HOLD_MS : q->b, q->c);
    return send_resp(0, 0);
}

static int cmd_input(const rc_req *q)
{
    unsigned int ms = q->b > RC_MAX_HOLD_MS ? RC_MAX_HOLD_MS : q->b;
    rcInput(q->a, ms, q->c);
    /* the link is going away: release and drop the client (no answer) */
    if (ms && tx_nap(ms)) { rcInput(0, 0, 0); return -1; }
    rcInput(0, 0, 0);
    tx_nap(CMD_RELEASE_GAP_MS);   /* let the game see the release */
    return send_resp(0, 0);
}

/* FPS: a = window ms; payload flips, vblanks, elapsed us */
static int cmd_fps(const rc_req *q)
{
    int v[3] = { 0, 0, 0 };
    int r = rcFps((int)(q->a ? q->a : 1000), v);
    if (r < 0) return send_resp(r, 0);
    r = send_resp(0, sizeof(v));
    return r == 0 ? tx_send(v, sizeof(v)) : r;
}

static int cmd_ping(void)
{
    char t[240];
    int n = cmd_status_text(t, sizeof(t));
    rcPowerTick();
    int r = send_resp(0, n);
    return r == 0 ? tx_send(t, n) : r;
}

/* a command's request payload (path, file bytes) when it is refused: read and drop it */
/* how many bytes follow a request before its answer */
static unsigned int payload_size(const rc_req *q)
{
    unsigned int left = 0;
    switch (q->cmd) {
    case RC_CMD_GETFILE: case RC_CMD_DELETE: case RC_CMD_LIST: case RC_CMD_MKDIR:
    case RC_CMD_RUN: case RC_CMD_LOAD: case RC_CMD_HASH: case RC_CMD_SWAP:
        left = q->a; break;
    case RC_CMD_PUTFILE:            /* acknowledged: the data comes only after the first ack */
        left = q->c ? q->a : q->a + q->b; break;
    case RC_CMD_COPY: case RC_CMD_RENAME:
        left = q->a + q->b; break;
    case RC_CMD_MACRO:
        left = q->a == RC_MACRO_LOAD ? q->c : 0; break;
    }
    return left;
}

static int skip_payload(const rc_req *q)
{
    char sink[256];
    unsigned int left = payload_size(q);
    while (left) {
        int n = left > sizeof(sink) ? (int)sizeof(sink) : (int)left;
        if (tx_recv(sink, n, 30000) < 0) return -1;
        left -= n;
    }
    return 0;
}

/* refused while the Memory Stick is a USB drive: it touches the stick, or
 * (reboot / power off) would pull it from the PC in the middle of a write */
static int uses_ms(unsigned int cmd)
{
    return cmd == RC_CMD_GETFILE || cmd == RC_CMD_PUTFILE || cmd == RC_CMD_DELETE || cmd == RC_CMD_LIST
        || cmd == RC_CMD_MKDIR || cmd == RC_CMD_RUN || cmd == RC_CMD_LOAD || cmd == RC_CMD_REBOOT
        || cmd == RC_CMD_COPY || cmd == RC_CMD_RENAME || cmd == RC_CMD_HASH || cmd == RC_CMD_SWAP;
}

/*
 * One request: < 0 = drop the client. One command at a time across both
 * links (rcLock): a screenshot or a load in progress is the kernel's single
 * one. PING, PAD, USB and SYNC never wait for the lock.
 */
static int cmd_dispatch(const rc_req *q)
{
    int r, locked = 0;
    if (q->cmd != RC_CMD_PING && q->cmd != RC_CMD_PAD && q->cmd != RC_CMD_USB && q->cmd != RC_CMD_SYNC) {
        if (rcLock(1) < 0) {
            if (skip_payload(q) < 0) return -1;
            return send_resp(RC_ERR_BUSY, 0);
        }
        locked = 1;
        put_sweep();
        if (uses_ms(q->cmd) && (rcStatus() & RC_STATUS_STORAGE)) {
            rcLock(0);
            if (skip_payload(q) < 0) return -1;
            return send_resp(RC_ERR_STORAGE, 0);
        }
    }
    switch (q->cmd) {
    case RC_CMD_PING:    r = cmd_ping(); break;
    case RC_CMD_SHOT:
    case RC_CMD_DELTA:   r = cmd_shot(q); break;
    case RC_CMD_INPUT:   r = cmd_input(q); break;
    case RC_CMD_HOME:    r = send_resp(rcHome(), 0); break;
    case RC_CMD_EXIT:    r = send_resp(rcExitGame(), 0); break;
    case RC_CMD_GETFILE: r = cmd_getfile(q); break;
    case RC_CMD_PUTFILE: r = cmd_putfile(q); break;
    case RC_CMD_DELETE:  r = cmd_delete(q); break;
    case RC_CMD_LIST:    r = cmd_list(q); break;
    case RC_CMD_MKDIR:   r = cmd_mkdir(q); break;
    case RC_CMD_INFO:    r = cmd_info(); break;
    case RC_CMD_REBOOT:  r = send_resp(rcReboot(q->a), 0); break;
    case RC_CMD_RUN:     r = cmd_run(q); break;
    case RC_CMD_SCREEN:  r = send_resp(rcScreen(q->a), 0); break;
    case RC_CMD_BRIGHT:  r = send_resp(rcBright((int)q->a, (int)q->b), 0); break;
    case RC_CMD_PANEL:   r = send_resp(rcPanel(q->a), 0); break;
    case RC_CMD_PS:      r = cmd_ps(); break;
    case RC_CMD_LOAD:    r = cmd_load(q); break;
    case RC_CMD_PAD:     r = cmd_pad(q); break;
    case RC_CMD_FPS:     r = cmd_fps(q); break;
    case RC_CMD_USB:     r = send_resp(cmd_usb((int)q->a), 0); break;
    case RC_CMD_COPY:    r = cmd_copy(q); break;
    case RC_CMD_SYNC:    r = send_resp(RC_USB_RESET_ACK, q->a); break;
    case RC_CMD_MEM:     r = cmd_mem(); break;
    case RC_CMD_PEEK:    r = cmd_peek(q); break;
    case RC_CMD_POKE:    r = send_resp(rcPoke(q->a, q->b, (int)q->c), 0); break;
    case RC_CMD_TRACE:   r = cmd_trace(q); break;
    case RC_CMD_FREEZE:  r = cmd_freeze(q); break;
    case RC_CMD_MACRO:   r = cmd_macro(q); break;
    case RC_CMD_PROF:    r = cmd_prof(q); break;
    case RC_CMD_RENAME:  r = cmd_rename(q); break;
    case RC_CMD_HASH:    r = cmd_hash(q); break;
    case RC_CMD_SWAP:    r = cmd_swap(q); break;
    case RC_CMD_MODLOG:  r = cmd_modlog(); break;
    case RC_CMD_OUTPUT:  r = cmd_output(q); break;
    default:             r = send_resp(-1, 0); break;
    }
    if (locked) rcLock(0);
    return r;
}
