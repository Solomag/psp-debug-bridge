/*
 * The screenshot code of plugin/kernel/main.c on the PC: run.sh cuts it out
 * into shot_code.inc. deflate only copies here, so what comes out is the raw
 * stream; test_delta.py feeds frames in and unpacks that with pspdb's Screen.
 *
 * stdin, per shot: u32 flags, have, next, strips (1: no memory for a whole
 * frame), then 480 x 272 u16 pixels. stdout: i32 result, u32 length, bytes.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../plugin/common/rc_protocol.h"

typedef int SceUID;
typedef void *voidpf;
typedef unsigned int uInt;
typedef unsigned char Bytef;
typedef struct {
    Bytef *next_in; uInt avail_in;
    Bytef *next_out; uInt avail_out;
    voidpf (*zalloc)(voidpf, uInt, uInt);
    void (*zfree)(voidpf, voidpf);
} z_stream;
#define Z_NULL 0
#define Z_OK 0
#define Z_STREAM_END 1
#define Z_BUF_ERROR (-5)
#define Z_NO_FLUSH 0
#define Z_FINISH 4
#define Z_DEFLATED 8
#define Z_DEFAULT_STRATEGY 0
#define PSP_SMEM_High 1

static int deflateInit2(z_stream *z, int a, int b, int c, int d, int e) { (void)z; (void)a; (void)b; (void)c; (void)d; (void)e; return Z_OK; }
static int deflateEnd(z_stream *z) { (void)z; return Z_OK; }
static int deflate(z_stream *z, int flush)
{
    uInt n = z->avail_in < z->avail_out ? z->avail_in : z->avail_out;
    memcpy(z->next_out, z->next_in, n);
    z->next_in += n; z->avail_in -= n;
    z->next_out += n; z->avail_out -= n;
    return flush == Z_FINISH && !z->avail_in ? Z_STREAM_END : Z_OK;
}

static void *s_blocks[16];
static int s_nblocks, s_strips;
static SceUID sceKernelAllocPartitionMemory(int p, const char *name, int t, unsigned int size, void *a)
{
    (void)p; (void)name; (void)t; (void)a;
    s_blocks[s_nblocks % 16] = malloc(size);
    return s_nblocks++ % 16;
}
static void *sceKernelGetBlockHeadAddr(SceUID id) { return s_blocks[id]; }
static void sceKernelFreePartitionMemory(SceUID id) { free(s_blocks[id]); s_blocks[id] = NULL; }
static unsigned int sceKernelPartitionMaxFreeMemSize(int p) { (void)p; return s_strips ? 0 : 1u << 24; }
static int pspSdkSetK1(int k1) { return k1; }
static int caller_buf_ok(int k1, const void *p, int n) { (void)k1; (void)p; (void)n; return 1; }
static void log_msg(const char *fmt, ...) { (void)fmt; }

static unsigned short s_screen[272][480];
static int read_rows(int y, int n, void *dst, int step)
{
    unsigned short *d = dst;
    int row, x;
    for (row = 0; row < n; row += step)
        for (x = 0; x < 480; x += step)
            *d++ = s_screen[y + row][x];
    return RC_FMT_565;
}

#include "shot_code.inc"

int main(void)
{
    unsigned int q[4];
    static unsigned char out[1 << 20];
    while (fread(q, sizeof(q), 1, stdin) == 1) {
        if (fread(s_screen, sizeof(s_screen), 1, stdin) != 1) return 1;
        s_strips = q[3];
        int ret = rcShotBegin((int)q[0], q[1], q[2]);
        unsigned int len = 0;
        /* odd chunk size: pieces of a tile must carry over */
        for (int n; ret >= 0 && (n = rcShotRead(out + len, 1009)) != 0; len += n)
            if (n < 0) return 2;
        rcShotEnd();
        fwrite(&ret, 4, 1, stdout);
        fwrite(&len, 4, 1, stdout);
        fwrite(out, 1, len, stdout);
        fflush(stdout);
    }
    return 0;
}
