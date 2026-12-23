/*
 * PSP Debug Bridge: memory inspection, for comparing the PSP's memory layout
 * with an emulator's.
 *
 *  - rcMemItem: the memory partitions and every memory block in them, with
 *    its UID, address, size and name;
 *  - rcPeek: read memory;
 *  - rcTrace: a log of what allocates memory (partition blocks, thread stacks,
 *    FPL / VPL / message pipe / TLS pools, module loads and starts), recorded
 *    by hooks from the plugin's start (trace=1) or on request.
 *
 * Nothing here allocates in the user partition: the trace buffer and our
 * tables are in kernel memory, so the program under test gets the same user
 * memory as without the plugin.
 */
#include <pspkernel.h>
#include <pspsdk.h>
#include <pspsysmem_kernel.h>
#include <psputilsforkernel.h>
#include <pspthreadman.h>
#include <psploadcore.h>
#include <systemctrl.h>
#include <string.h>
#include <stdarg.h>

#include "rc_protocol.h"
#include "rc_lib.h"
#include "kpriv.h"

/* sceKernelQueryMemoryBlockInfo's result (uOFW's SceSysmemMemoryBlockInfo) */
typedef struct {
    SceSize size;
    char name[32];
    u32 attr;
    u32 addr;
    SceSize mem_size;
    u32 size_locked;
    u32 unused;
} BlockInfo;

/* in the SDK's 6.60 SysMemForKernel stubs, not in its headers */
int sceKernelQueryMemoryBlockInfo(SceUID uid, BlockInfo *info);
int sceKernelQueryMemoryInfo(u32 addr, SceUID *pid, SceUID *uid);

static int mformat(char *out, int max, const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    int n = kvformat(out, max, f, ap);
    va_end(ap);
    return n > max - 1 ? max - 1 : n;
}

/* a pointer into kernel RAM (UID control blocks, their names) */
static int kptr_ok(const void *p)
{
    u32 a = (u32)p;
    return a >= 0x88000000 && a < 0x8C000000;
}

/* a buffer from the caller: any address from a kernel caller (k1 = 0), else user memory only */
static int caller_buf_ok(int k1, const void *p, unsigned int len)
{
    u32 a = (u32)p;
    if (!(k1 & 0x100000))
        return p != NULL;
    return a && !(a & 0x80000000) && !((a + len) & 0x80000000) && a + len >= a;
}

/* ------------------------------------------------------------------ */
/* which memory can be read                                            */
/* ------------------------------------------------------------------ */

static u32 s_ram_end;   /* physical end of RAM: 0x0A000000 (32 MB) or 0x0C000000 (64 MB) */

static u32 ram_end(void)
{
    if (!s_ram_end) {
        u32 end = 0x0A000000;
        int pid;
        for (pid = 1; pid <= 12; pid++) {
            PspSysmemPartitionInfo pi;
            memset(&pi, 0, sizeof(pi));
            pi.size = sizeof(pi);
            if (sceKernelQueryMemoryPartitionInfo(pid, &pi) >= 0) {
                u32 e = (pi.startaddr & 0x1FFFFFFF) + pi.memsize;
                if (e > end && e <= 0x0C000000) end = e;
            }
        }
        s_ram_end = end;
    }
    return s_ram_end;
}

/* RAM, VRAM or scratchpad, through a cached or uncached, user or kernel segment */
static int readable(u32 a, u32 n)
{
    u32 seg = a & 0xE0000000, p = a & 0x1FFFFFFF;
    if (seg != 0 && seg != 0x40000000 && seg != 0x80000000 && seg != 0xA0000000)
        return 0;
    if (!n || p + n < p)
        return 0;
    return (p >= 0x08000000 && p + n <= ram_end())
        || (p >= 0x04000000 && p + n <= 0x04200000)
        || (p >= 0x00010000 && p + n <= 0x00014000);
}

/* a name for a text line or a record: printable, no '|', from readable memory only */
static void copy_name(char *d, const char *s, int max)
{
    int i = 0;
    if (s && readable((u32)s, 1)) {
        for (; i < max - 1 && readable((u32)s + i, 1) && s[i]; i++)
            d[i] = (s[i] == '|' || s[i] < ' ' || s[i] > '~') ? '_' : s[i];
    }
    d[i] = 0;
}

int rcPeek(unsigned int addr, void *dst, int n)
{
    int k1 = pspSdkSetK1(0);
    int ret;
    if (!dst)       /* only check that the whole range can be read */
        ret = n > 0 && readable(addr, n) ? n : -2;
    else if (n <= 0 || n > 0x10000 || !caller_buf_ok(k1, dst, n))
        ret = -1;
    else if (!readable(addr, n))
        ret = -2;
    else {
        memcpy(dst, (const void *)addr, n);
        ret = n;
    }
    pspSdkSetK1(k1);
    return ret;
}

/* 0 = width bytes at addr are user memory (partition 2) and aligned; -2 = not, -3 = width */
static int writable(u32 addr, int width)
{
    u32 seg = addr & 0xE0000000, p = addr & 0x1FFFFFFF;
    PspSysmemPartitionInfo pi;
    memset(&pi, 0, sizeof(pi));
    pi.size = sizeof(pi);
    if (width != 1 && width != 2 && width != 4)
        return -3;
    if (sceKernelQueryMemoryPartitionInfo(2, &pi) < 0
        || (seg != 0 && seg != 0x40000000) || (addr & (width - 1))
        || p < (pi.startaddr & 0x1FFFFFFF) || p + width > (pi.startaddr & 0x1FFFFFFF) + pi.memsize)
        return -2;
    return 0;
}

static void write_value(u32 addr, u32 value, int width)
{
    u32 p = addr & 0x1FFFFFFF;
    /* through the cache even for an uncached address: writing back a dirty
     * line afterwards would otherwise undo the write */
    if (width == 1)      *(volatile u8 *)p = value;
    else if (width == 2) *(volatile u16 *)p = value;
    else                 *(volatile u32 *)p = value;
    /* the game may read it uncached, or run it (a patched instruction) */
    sceKernelDcacheWritebackInvalidateRange((void *)(p & ~63u), 64);
    sceKernelIcacheInvalidateRange((void *)(p & ~63u), 64);
}

/* Write 1, 2 or 4 bytes of user memory (where a game keeps its values and code) */
int rcPoke(unsigned int addr, unsigned int value, int width)
{
    int k1 = pspSdkSetK1(0);
    int ret = writable(addr, width);
    if (ret == 0)
        write_value(addr, value, width);
    pspSdkSetK1(k1);
    return ret;
}

/* Frozen values: written again every frame by our own thread, so they hold while
 * the PC is busy or gone. Gone with the program (the plugin reloads).
 * width 0 = a free slot; it is set last and cleared first. */
static struct { u32 addr, value; volatile int width; } s_frozen[RC_FREEZE_MAX];
static SceUID s_freeze_thread = -1;

static int freeze_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    for (;;) {
        int i;
        for (i = 0; i < RC_FREEZE_MAX; i++) {
            int w = s_frozen[i].width;
            if (w)
                write_value(s_frozen[i].addr, s_frozen[i].value, w);
        }
        sceKernelDelayThread(16000);
    }
    return 0;
}

/* op: RC_FREEZE_*. LIST copies rc_freeze entries to dst and returns their number;
 * the others return 0 or < 0 (-2 not there, -3 width, -4 table full) */
int rcFreeze(int op, unsigned int addr, unsigned int value, int width, void *dst, int max)
{
    int k1 = pspSdkSetK1(0);
    int ret = 0, i, slot = -1;
    if (op == RC_FREEZE_LIST) {
        rc_freeze *out = dst;
        if (max < (int)(RC_FREEZE_MAX * sizeof(*out)) || !caller_buf_ok(k1, dst, max))
            ret = -1;
        else
            for (i = 0; i < RC_FREEZE_MAX; i++)
                if (s_frozen[i].width) {
                    out[ret].addr = s_frozen[i].addr;
                    out[ret].value = s_frozen[i].value;
                    out[ret].width = s_frozen[i].width;
                    ret++;
                }
    } else if (op == RC_FREEZE_CLEAR) {
        for (i = 0; i < RC_FREEZE_MAX; i++)
            s_frozen[i].width = 0;
    } else if (op == RC_FREEZE_REMOVE) {
        ret = -2;
        for (i = 0; i < RC_FREEZE_MAX; i++)
            if (s_frozen[i].width && s_frozen[i].addr == addr) {
                s_frozen[i].width = 0;
                ret = 0;
            }
    } else if (op == RC_FREEZE_ADD && (ret = writable(addr, width)) == 0) {
        for (i = RC_FREEZE_MAX - 1; i >= 0; i--)
            if (!s_frozen[i].width)
                slot = i;
        for (i = 0; i < RC_FREEZE_MAX; i++)
            if (s_frozen[i].width && s_frozen[i].addr == addr)
                slot = i;
        if (slot < 0)
            ret = -4;
        else {
            if (s_freeze_thread < 0) {
                s_freeze_thread = sceKernelCreateThread("pspdb_freeze", freeze_thread, 0x20, 0x800, 0, NULL);
                if (s_freeze_thread >= 0)
                    sceKernelStartThread(s_freeze_thread, 0, NULL);
            }
            if (s_freeze_thread < 0)
                ret = s_freeze_thread;
            else {
                s_frozen[slot].width = 0;
                s_frozen[slot].addr = addr;
                s_frozen[slot].value = value;
                s_frozen[slot].width = width;
            }
        }
    } else if (op != RC_FREEZE_ADD)
        ret = -1;
    pspSdkSetK1(k1);
    return ret;
}

/* ------------------------------------------------------------------ */
/* memory blocks                                                       */
/* ------------------------------------------------------------------ */

/* the block an address is in, < 0 if none */
static SceUID block_at(u32 a)
{
    SceUID pid = 0, uid = 0;
    if (sceKernelQueryMemoryInfo(a, &pid, &uid) < 0)
        return -1;
    return uid;
}

/* sceKernelGetBlockHeadAddr: 0 or an error code (0x800200xx) when uid is not a memory block */
static u32 block_head(SceUID uid)
{
    u32 h = (u32)sceKernelGetBlockHeadAddr(uid);
    return (h & 0xFFFF0000) == 0x80020000 ? 0 : h;
}

/*
 * How far from addr sceKernelQueryMemoryInfo answers with the same block:
 * doubling steps, then halving (blocks are whole multiples of 256 bytes).
 * Independent of BlockInfo's layout, as a check on it.
 */
static u32 block_extent(SceUID uid, u32 addr, u32 limit)
{
    u32 in = addr, out, step = 0x100;
    if (block_at(addr) != uid)
        return 0;
    for (;;) {
        u32 p = addr + step;
        if (p >= limit || p < addr) { out = limit; break; }
        if (block_at(p) != uid) { out = p; break; }
        in = p;
        step <<= 1;
    }
    while (out - in > 0x100) {
        u32 mid = in + (((out - in) >> 1) & ~0xFFu);
        if (mid <= in) break;
        if (block_at(mid) == uid) in = mid; else out = mid;
    }
    return out - addr;
}

/* address, size and name of a block; 0 if uid is not one */
static int block_info(SceUID uid, u32 *addr, u32 *size, u32 *attr, char *name, int name_max)
{
    BlockInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.size = sizeof(bi);
    if (sceKernelQueryMemoryBlockInfo(uid, &bi) >= 0 && bi.addr) {
        *addr = bi.addr;
        *size = bi.mem_size;
        if (attr) *attr = bi.attr;
        if (name) { char raw[33]; memcpy(raw, bi.name, 32); raw[32] = 0; copy_name(name, raw, name_max); }
        return 1;
    }
    /* the struct may differ on this firmware: the head address and the UID's name will do */
    u32 h = block_head(uid);
    if (!h)
        return 0;
    *addr = h;
    *size = 0;
    if (attr) *attr = 0;
    if (name) {
        SceUidControlBlock *cb = NULL;
        name[0] = 0;
        if (sceKernelGetUIDcontrolBlock(uid, &cb) >= 0 && kptr_ok(cb))
            copy_name(name, cb->name, name_max);
    }
    return 1;
}

#define MEM_MAX_PARTS  12
#define MEM_MAX_TYPES  64
#define MEM_MAX_BLOCKS 1024

static struct { int pid; u32 start, size, attr; } s_part[MEM_MAX_PARTS];
static struct { char name[32]; int count; } s_type[MEM_MAX_TYPES];
static SceUID s_blk[MEM_MAX_BLOCKS];
static int s_npart, s_ntype, s_nblk, s_nblk_seen, s_walk_err;

#define MEM_MAX_GAPS 128
/* runs between the listed blocks, and what sceKernelQueryMemoryInfo says about them */
static struct { int pid; u32 start, end; int ret; SceUID uid; } s_gap[MEM_MAX_GAPS];
static u32 s_baddr[MEM_MAX_BLOCKS], s_bsize[MEM_MAX_BLOCKS];
static int s_ngap;

static int has_text(const char *s, const char *w)
{
    int i, j;
    for (i = 0; s[i]; i++) {
        for (j = 0; w[j] && s[i + j] == w[j]; j++)
            ;
        if (!w[j]) return 1;
    }
    return 0;
}

/*
 * Walk sysmem's UID tree (as PSPLink's uidlist does): types are a ring through
 * nextEntry, each type's objects a ring through nextChild. Collects the UIDs of
 * the memory block type, or of every type when all is set. Interrupts are off
 * so nothing changes the rings meanwhile; every pointer is checked first.
 */
static void uid_walk(int all)
{
    s_ntype = s_nblk = s_nblk_seen = 0;
    s_walk_err = 0;
    int intr = pspSdkDisableInterrupts();
    SceUidControlBlock *root = sceKernelGetUidmanCB();
    if (!kptr_ok(root) || !kptr_ok(root->parent)) {
        pspSdkEnableInterrupts(intr);
        s_walk_err = -1;
        return;
    }
    SceUidControlBlock *start = root->parent, *t = start->nextEntry;
    int guard = 0;
    while (kptr_ok(t) && t != start && guard++ < 256) {
        int count = 0, take = all, g = 0;
        if (!take && kptr_ok(t->name)) {
            char nm[32];
            copy_name(nm, t->name, sizeof(nm));
            take = has_text(nm, "MemoryBlock");
        }
        SceUidControlBlock *c = t->nextChild;
        while (kptr_ok(c) && c != t && g++ < 20000) {
            count++;
            if (take) {
                if (s_nblk < MEM_MAX_BLOCKS) s_blk[s_nblk++] = c->UID;
                s_nblk_seen++;
            }
            c = c->nextChild;
        }
        if (!all && s_ntype < MEM_MAX_TYPES) {
            if (kptr_ok(t->name)) copy_name(s_type[s_ntype].name, t->name, 32);
            else strcpy(s_type[s_ntype].name, "?");
            s_type[s_ntype].count = count;
            s_ntype++;
        }
        t = t->nextEntry;
    }
    if (!kptr_ok(t) || guard >= 256) s_walk_err = -2;
    pspSdkEnableInterrupts(intr);
}

static int blk_known(SceUID uid)
{
    int i;
    for (i = 0; i < s_nblk; i++)
        if (s_blk[i] == uid) return 1;
    return 0;
}

static int same_answer(u32 a, int ret, SceUID uid)
{
    SceUID p = 0, u = 0;
    int r = sceKernelQueryMemoryInfo(a, &p, &u);
    return r == ret && (r < 0 || u == uid);
}

/* where the run from a that sceKernelQueryMemoryInfo answers with (ret, uid) ends, at most limit */
static u32 run_end(u32 a, u32 limit, int ret, SceUID uid)
{
    u32 in = a, out, step = 0x100;
    for (;;) {
        u32 p = a + step;
        if (p >= limit || p < a) { out = limit; break; }
        if (!same_answer(p, ret, uid)) { out = p; break; }
        in = p;
        step <<= 1;
    }
    while (out - in > 0x100) {
        u32 mid = in + (((out - in) >> 1) & ~0xFFu);
        if (mid <= in) break;
        if (same_answer(mid, ret, uid)) in = mid; else out = mid;
    }
    return out > a ? out : a + 0x100;
}

/*
 * Memory that is allocated without a block of the walked type (the game's VPL
 * is one) shows only as a gap. Ask sysmem about every gap: a block found there
 * joins the list, anything else is kept as a run with sysmem's raw answer.
 */
static void probe_gaps(void)
{
    int i, j, guard = 0;
    s_ngap = 0;
    for (i = 0; i < s_nblk; i++) {
        u32 a = 0, s = 0;
        block_info(s_blk[i], &a, &s, NULL, NULL, 0);
        s_baddr[i] = a & 0x1FFFFFFF;
        s_bsize[i] = s ? s : 0x100;
    }
    for (i = 0; i < s_npart; i++) {
        u32 seg = s_part[i].start & 0xE0000000, a = s_part[i].start & 0x1FFFFFFF, end = a + s_part[i].size;
        for (j = 0; j < i; j++)
            if ((s_part[j].start & 0x1FFFFFFF) == a) break;
        if (j < i)
            continue;   /* the same range as an earlier partition */
        while (a < end && guard++ < 4096) {
            u32 next = end;
            int inside = 0;
            for (j = 0; j < s_nblk; j++) {
                if (a >= s_baddr[j] && a - s_baddr[j] < s_bsize[j]) { a = s_baddr[j] + s_bsize[j]; inside = 1; break; }
                if (s_baddr[j] > a && s_baddr[j] < next) next = s_baddr[j];
            }
            if (inside)
                continue;
            SceUID p = 0, u = 0;
            u32 ba = 0, bs = 0;
            int r = sceKernelQueryMemoryInfo(seg | a, &p, &u);
            if (r >= 0 && u > 0 && !blk_known(u) && s_nblk < MEM_MAX_BLOCKS
                && block_info(u, &ba, &bs, NULL, NULL, 0) && bs) {
                s_blk[s_nblk] = u;
                s_baddr[s_nblk] = ba & 0x1FFFFFFF;
                s_bsize[s_nblk] = bs;
                s_nblk++;
                continue;
            }
            u32 e = run_end(seg | a, seg | next, r, u) & 0x1FFFFFFF;
            if (s_ngap < MEM_MAX_GAPS) {
                s_gap[s_ngap].pid = s_part[i].pid;
                s_gap[s_ngap].start = seg | a;
                s_gap[s_ngap].end = seg | e;
                s_gap[s_ngap].ret = r;
                s_gap[s_ngap].uid = r >= 0 ? u : 0;
                s_ngap++;
            }
            a = e;
        }
    }
}

static void mem_snapshot(void)
{
    int pid, i, n;
    ram_end();      /* before the walk: it queries sysmem, which must not happen with interrupts off */
    s_npart = 0;
    for (pid = 1; pid <= 12; pid++) {
        PspSysmemPartitionInfo pi;
        memset(&pi, 0, sizeof(pi));
        pi.size = sizeof(pi);
        if (sceKernelQueryMemoryPartitionInfo(pid, &pi) >= 0 && pi.memsize && s_npart < MEM_MAX_PARTS) {
            s_part[s_npart].pid = pid;
            s_part[s_npart].start = pi.startaddr;
            s_part[s_npart].size = pi.memsize;
            s_part[s_npart].attr = pi.attr;
            s_npart++;
        }
    }
    uid_walk(0);
    if (!s_walk_err && !s_nblk) {
        /* no type named like a memory block: try every UID and keep the blocks */
        int ntype = s_ntype;
        uid_walk(1);
        s_ntype = ntype;
        for (i = n = 0; i < s_nblk; i++)
            if (block_head(s_blk[i]))
                s_blk[n++] = s_blk[i];
        s_nblk = n;
    }
    probe_gaps();
}

/*
 * The partition number an address is in. sceKernelQueryMemoryInfo gives the
 * partition's UID instead. Some partitions share a range (1, 3 and 12; 2 and 6):
 * the lowest number wins. Sets *end to the partition's end.
 */
static int part_of(u32 addr, u32 *end)
{
    int i;
    u32 a = addr & 0x1FFFFFFF;
    for (i = 0; i < s_npart; i++) {
        u32 s = s_part[i].start & 0x1FFFFFFF;
        if (a >= s && a - s < s_part[i].size) {
            *end = addr + (s + s_part[i].size - a);
            return s_part[i].pid;
        }
    }
    *end = addr + 0x100;
    return 0;
}

int rcMemItem(int idx, char *out, int max)
{
    int k1 = pspSdkSetK1(0);
    int ret = -1, n = 0;
    char line[160];
    if (idx < 0 || max < 2 || !caller_buf_ok(k1, out, max))
        goto out;
    if (idx == 0)
        mem_snapshot();
    if (s_walk_err) {
        if (idx == 0) { n = mformat(line, sizeof(line), "E|uidwalk|%x\n", s_walk_err); goto put; }
        idx--;
    }
    if (s_nblk_seen > MEM_MAX_BLOCKS) {
        if (idx == 0) { n = mformat(line, sizeof(line), "E|blocks|%x of %x listed\n", MEM_MAX_BLOCKS, s_nblk_seen); goto put; }
        idx--;
    }
    if (idx < s_npart) {
        int pid = s_part[idx].pid;
        n = mformat(line, sizeof(line), "P|%x|%x|%x|%x|%x|%x\n", pid, s_part[idx].start, s_part[idx].size,
                    s_part[idx].attr, sceKernelPartitionMaxFreeMemSize(pid), sceKernelPartitionTotalFreeMemSize(pid));
        goto put;
    }
    idx -= s_npart;
    if (idx < s_ntype) {
        n = mformat(line, sizeof(line), "Y|%s|%x\n", s_type[idx].name, s_type[idx].count);
        goto put;
    }
    idx -= s_ntype;
    if (idx < s_nblk) {
        SceUID uid = s_blk[idx];
        int pid;
        u32 addr = 0, size = 0, attr = 0, ext, end;
        char name[33];
        if (!block_info(uid, &addr, &size, &attr, name, sizeof(name))) {
            /* a block sysmem won't describe: the raw answers, to see why */
            BlockInfo bi;
            memset(&bi, 0, sizeof(bi));
            bi.size = sizeof(bi);
            int q = sceKernelQueryMemoryBlockInfo(uid, &bi);
            n = mformat(line, sizeof(line), "E|block|uid %x: QueryMemoryBlockInfo %x addr %x, GetBlockHeadAddr %x\n",
                        uid, q, bi.addr, sceKernelGetBlockHeadAddr(uid));
            goto put;
        }
        pid = part_of(addr, &end);
        ext = block_extent(uid, addr, end);
        n = mformat(line, sizeof(line), "B|%x|%x|%x|%x|%x|%x|%s\n", uid, pid, addr, size, attr, ext, name);
        goto put;
    }
    idx -= s_nblk;
    if (idx < s_ngap) {
        n = mformat(line, sizeof(line), "G|%x|%x|%x|%x|%x\n", s_gap[idx].pid, s_gap[idx].start, s_gap[idx].end,
                    s_gap[idx].ret, s_gap[idx].uid);
        goto put;
    }
    ret = 0;
    goto out;
put:
    if (n > max - 1) n = max - 1;
    memcpy(out, line, n);
    out[n] = 0;
    ret = n;
out:
    pspSdkSetK1(k1);
    return ret;
}

/* ------------------------------------------------------------------ */
/* allocation trace                                                    */
/* ------------------------------------------------------------------ */

static rc_trace_rec *s_tr;
static SceUID s_tr_mem = -1;
static u32 s_tr_cap, s_tr_count, s_tr_dropped, s_tr_seq;
static volatile int s_tr_armed;
static int s_tr_hooks, s_tr_installed;

/* hooked calls running per thread, for rc_trace_rec.depth */
#define NEST_MAX 32
static struct { int thid, depth; } s_nest[NEST_MAX];

typedef struct { u32 seq, time, ra; int thid, depth, user; } TrCall;

static int tr_enter(TrCall *c, u32 ra)
{
    int i, free_slot = -1, intr;
    if (!s_tr_armed)
        return 0;
    c->ra = ra;
    c->user = (pspSdkGetK1() & 0x100000) != 0;
    c->thid = sceKernelGetThreadId();
    c->depth = 255;
    intr = pspSdkDisableInterrupts();
    c->seq = s_tr_seq++;
    for (i = 0; i < NEST_MAX; i++) {
        if (s_nest[i].depth && s_nest[i].thid == c->thid) break;
        if (!s_nest[i].depth && free_slot < 0) free_slot = i;
    }
    if (i == NEST_MAX && free_slot >= 0) {
        i = free_slot;
        s_nest[i].thid = c->thid;
    }
    if (i < NEST_MAX) c->depth = s_nest[i].depth++;
    pspSdkEnableInterrupts(intr);
    c->time = sceKernelGetSystemTimeLow();
    return 1;
}

static void tr_put(const TrCall *c, int ev, u32 a0, u32 a1, u32 a2, u32 a3, int ret, u32 addr, u32 size,
                   const char *name)
{
    rc_trace_rec r;
    int i, intr;
    memset(&r, 0, sizeof(r));
    r.seq = c->seq;
    r.time = c->time;
    r.ev = ev;
    r.depth = c->depth > 255 ? 255 : c->depth;
    r.flags = c->user ? RC_TRACE_USER : 0;
    r.thid = c->thid;
    r.ra = c->ra;
    r.arg[0] = a0; r.arg[1] = a1; r.arg[2] = a2; r.arg[3] = a3;
    r.ret = ret;
    r.addr = addr;
    r.size = size;
    if (name) copy_name(r.name, name, sizeof(r.name));
    intr = pspSdkDisableInterrupts();
    if (c->depth != 255)
        for (i = 0; i < NEST_MAX; i++)
            if (s_nest[i].depth && s_nest[i].thid == c->thid) { s_nest[i].depth--; break; }
    if (s_tr && s_tr_count < s_tr_cap) s_tr[s_tr_count++] = r;
    else s_tr_dropped++;
    pspSdkEnableInterrupts(intr);
}

/* a block's address and size, for the record; k1 0 so the kernel queries take our buffers */
static void rec_block(SceUID uid, u32 *addr, u32 *size, char *name, int name_max)
{
    int k1 = pspSdkSetK1(0);
    *addr = *size = 0;
    if (name) name[0] = 0;
    if (uid > 0) block_info(uid, addr, size, NULL, name, name_max);
    pspSdkSetK1(k1);
}

static void rec_thread(SceUID thid, u32 *stack, u32 *size, char *name, int name_max)
{
    int k1 = pspSdkSetK1(0);
    SceKernelThreadInfo ti;
    *stack = *size = 0;
    if (name) name[0] = 0;
    memset(&ti, 0, sizeof(ti));
    ti.size = sizeof(ti);
    if (thid > 0 && sceKernelReferThreadStatus(thid, &ti) >= 0) {
        *stack = (u32)ti.stack;
        *size = ti.stackSize;
        if (name) { char raw[33]; memcpy(raw, ti.name, 32); raw[32] = 0; copy_name(name, raw, name_max); }
    }
    pspSdkSetK1(k1);
}

#define RA() ((u32)__builtin_return_address(0))

/* sysmem */
static SceUID (*o_alloc_k)(int, const char *, int, SceSize, void *);
static SceUID (*o_alloc_u)(int, const char *, int, SceSize, void *);
static int (*o_free_k)(SceUID);
static int (*o_free_u)(SceUID);
static SceUID (*o_alloc_block)(const char *, int, SceSize, void *);
static int (*o_free_block)(SceUID);

static SceUID alloc_common(SceUID (*o)(int, const char *, int, SceSize, void *), int ev, u32 ra,
                           int pid, const char *name, int type, SceSize size, void *addr)
{
    TrCall c;
    int on = tr_enter(&c, ra);
    SceUID r = o(pid, name, type, size, addr);
    if (on) {
        u32 a, s;
        rec_block(r, &a, &s, NULL, 0);
        tr_put(&c, ev, pid, type, size, (u32)addr, r, a, s, name);
    }
    return r;
}

static SceUID h_alloc_k(int pid, const char *name, int type, SceSize size, void *addr)
{
    return alloc_common(o_alloc_k, RC_EV_ALLOC_K, RA(), pid, name, type, size, addr);
}

static SceUID h_alloc_u(int pid, const char *name, int type, SceSize size, void *addr)
{
    return alloc_common(o_alloc_u, RC_EV_ALLOC_U, RA(), pid, name, type, size, addr);
}

static int free_common(int (*o)(SceUID), int ev, u32 ra, SceUID uid)
{
    TrCall c;
    u32 a = 0, s = 0;
    char name[32];
    int on = tr_enter(&c, ra);
    if (on) rec_block(uid, &a, &s, name, sizeof(name));
    int r = o(uid);
    if (on) tr_put(&c, ev, uid, 0, 0, 0, r, a, s, name);
    return r;
}

static int h_free_k(SceUID uid) { return free_common(o_free_k, RC_EV_FREE_K, RA(), uid); }
static int h_free_u(SceUID uid) { return free_common(o_free_u, RC_EV_FREE_U, RA(), uid); }
static int h_free_block(SceUID uid) { return free_common(o_free_block, RC_EV_FREE_BLOCK, RA(), uid); }

static SceUID h_alloc_block(const char *name, int type, SceSize size, void *params)
{
    TrCall c;
    int on = tr_enter(&c, RA());
    SceUID r = o_alloc_block(name, type, size, params);
    if (on) {
        u32 a, s;
        rec_block(r, &a, &s, NULL, 0);
        tr_put(&c, RC_EV_ALLOC_BLOCK, type, size, (u32)params, 0, r, a, s, name);
    }
    return r;
}

/* threads */
static SceUID (*o_create_thread)(const char *, SceKernelThreadEntry, int, int, SceUInt, SceKernelThreadOptParam *);
static int (*o_delete_thread)(SceUID);
static int (*o_terminate_delete_thread)(SceUID);
static int (*o_exit_delete_thread)(int);

static SceUID h_create_thread(const char *name, SceKernelThreadEntry entry, int prio, int stack, SceUInt attr,
                              SceKernelThreadOptParam *opt)
{
    TrCall c;
    int on = tr_enter(&c, RA());
    SceUID r = o_create_thread(name, entry, prio, stack, attr, opt);
    if (on) {
        u32 a, s;
        rec_thread(r, &a, &s, NULL, 0);
        tr_put(&c, RC_EV_THREAD_CREATE, (u32)entry, prio, stack, attr, r, a, s, name);
    }
    return r;
}

static int delete_common(int (*o)(SceUID), u32 ra, SceUID thid, int terminate)
{
    TrCall c;
    u32 a = 0, s = 0;
    char name[32];
    int on = tr_enter(&c, ra);
    if (on) rec_thread(thid, &a, &s, name, sizeof(name));
    int r = o(thid);
    if (on) tr_put(&c, RC_EV_THREAD_DELETE, thid, terminate, 0, 0, r, a, s, name);
    return r;
}

static int h_delete_thread(SceUID thid) { return delete_common(o_delete_thread, RA(), thid, 0); }
static int h_terminate_delete_thread(SceUID thid) { return delete_common(o_terminate_delete_thread, RA(), thid, 1); }

/* does not return: recorded before the call */
static int h_exit_delete_thread(int status)
{
    TrCall c;
    if (tr_enter(&c, RA())) {
        u32 a, s;
        char name[32];
        rec_thread(c.thid, &a, &s, name, sizeof(name));
        tr_put(&c, RC_EV_THREAD_EXIT_DELETE, status, 0, 0, 0, 0, a, s, name);
    }
    return o_exit_delete_thread(status);
}

/* the pools: create (name, pid, attr, x, y, opt), delete (uid) */
static SceUID (*o_create_fpl)(const char *, int, int, u32, u32, void *);
static SceUID (*o_create_tlspl)(const char *, int, int, u32, u32, void *);
static SceUID (*o_create_vpl)(const char *, int, int, u32, void *);
static SceUID (*o_create_msgpipe)(const char *, int, int, u32, void *);
static int (*o_delete_fpl)(SceUID);
static int (*o_delete_vpl)(SceUID);
static int (*o_delete_msgpipe)(SceUID);
static int (*o_delete_tlspl)(SceUID);

static SceUID h_create_fpl(const char *name, int pid, int attr, u32 bsize, u32 count, void *opt)
{
    TrCall c;
    int on = tr_enter(&c, RA());
    SceUID r = o_create_fpl(name, pid, attr, bsize, count, opt);
    if (on) tr_put(&c, RC_EV_FPL_CREATE, pid, attr, bsize, count, r, 0, 0, name);
    return r;
}

static SceUID h_create_tlspl(const char *name, int pid, int attr, u32 bsize, u32 count, void *opt)
{
    TrCall c;
    int on = tr_enter(&c, RA());
    SceUID r = o_create_tlspl(name, pid, attr, bsize, count, opt);
    if (on) tr_put(&c, RC_EV_TLSPL_CREATE, pid, attr, bsize, count, r, 0, 0, name);
    return r;
}

static SceUID h_create_vpl(const char *name, int pid, int attr, u32 size, void *opt)
{
    TrCall c;
    int on = tr_enter(&c, RA());
    SceUID r = o_create_vpl(name, pid, attr, size, opt);
    if (on) tr_put(&c, RC_EV_VPL_CREATE, pid, attr, size, 0, r, 0, 0, name);
    return r;
}

static SceUID h_create_msgpipe(const char *name, int pid, int attr, u32 size, void *opt)
{
    TrCall c;
    int on = tr_enter(&c, RA());
    SceUID r = o_create_msgpipe(name, pid, attr, size, opt);
    if (on) tr_put(&c, RC_EV_MSGPIPE_CREATE, pid, attr, size, 0, r, 0, 0, name);
    return r;
}

static int uid_call(int (*o)(SceUID), int ev, u32 ra, SceUID uid)
{
    TrCall c;
    int on = tr_enter(&c, ra);
    int r = o(uid);
    if (on) tr_put(&c, ev, uid, 0, 0, 0, r, 0, 0, NULL);
    return r;
}

static int h_delete_fpl(SceUID uid) { return uid_call(o_delete_fpl, RC_EV_FPL_DELETE, RA(), uid); }
static int h_delete_vpl(SceUID uid) { return uid_call(o_delete_vpl, RC_EV_VPL_DELETE, RA(), uid); }
static int h_delete_msgpipe(SceUID uid) { return uid_call(o_delete_msgpipe, RC_EV_MSGPIPE_DELETE, RA(), uid); }
static int h_delete_tlspl(SceUID uid) { return uid_call(o_delete_tlspl, RC_EV_TLSPL_DELETE, RA(), uid); }

/* modules */
static SceUID (*o_load_module)(const char *, int, SceKernelLMOption *);
static SceUID (*o_load_module_by_id)(SceUID, int, SceKernelLMOption *);
static int (*o_unload_module)(SceUID);

/* the end of a path: the file name is what tells modules apart */
static const char *path_tail(const char *p, int keep)
{
    int n = 0;
    if (!p || !readable((u32)p, 1)) return p;
    while (n < 256 && readable((u32)p + n, 1) && p[n]) n++;
    return n > keep ? p + n - keep : p;
}

static SceUID h_load_module(const char *path, int flags, SceKernelLMOption *opt)
{
    TrCall c;
    int on = tr_enter(&c, RA());
    SceUID r = o_load_module(path, flags, opt);
    if (on) tr_put(&c, RC_EV_MODULE_LOAD, flags, (u32)opt, 0, 0, r, 0, 0, path_tail(path, 31));
    return r;
}

static SceUID h_load_module_by_id(SceUID fid, int flags, SceKernelLMOption *opt)
{
    TrCall c;
    int on = tr_enter(&c, RA());
    SceUID r = o_load_module_by_id(fid, flags, opt);
    if (on) tr_put(&c, RC_EV_MODULE_LOAD_ID, fid, flags, (u32)opt, 0, r, 0, 0, NULL);
    return r;
}

static int h_unload_module(SceUID modid) { return uid_call(o_unload_module, RC_EV_MODULE_UNLOAD, RA(), modid); }

static STMOD_HANDLER s_prev_start;

static int psplink_name(const char *name);
static void trace_give_way(void);

static int on_module_start(SceModule *mod)
{
    TrCall c;
    if (mod && psplink_name(mod->modname))
        trace_give_way();   /* before PSPLink allocates */
    if (mod && tr_enter(&c, 0))
        tr_put(&c, RC_EV_MODULE_START, mod->modid, mod->mem_id, mod->text_size, mod->data_size + mod->bss_size,
               0, mod->text_addr, mod->text_size + mod->data_size + mod->bss_size, mod->modname);
    return s_prev_start ? s_prev_start(mod) : 0;
}

/* sceUtility's module loaders: kind 0 module, 1 Av, 2 Net, 3 Usb */
static int (*o_util_load[4])(int);
static int (*o_util_unload[4])(int);

static int util_call(int unload, int kind, u32 ra, int id)
{
    TrCall c;
    int on = tr_enter(&c, ra);
    int r = (unload ? o_util_unload : o_util_load)[kind](id);
    if (on) tr_put(&c, unload ? RC_EV_UTIL_UNLOAD : RC_EV_UTIL_LOAD, id, kind, 0, 0, r, 0, 0, NULL);
    return r;
}

static int h_util_load0(int id) { return util_call(0, 0, RA(), id); }
static int h_util_load1(int id) { return util_call(0, 1, RA(), id); }
static int h_util_load2(int id) { return util_call(0, 2, RA(), id); }
static int h_util_load3(int id) { return util_call(0, 3, RA(), id); }
static int h_util_unload0(int id) { return util_call(1, 0, RA(), id); }
static int h_util_unload1(int id) { return util_call(1, 1, RA(), id); }
static int h_util_unload2(int id) { return util_call(1, 2, RA(), id); }
static int h_util_unload3(int id) { return util_call(1, 3, RA(), id); }

/*
 * Hijacking the function itself catches every caller: the game through its
 * syscalls and the kernel's own modules (threadman allocating a stack, the
 * module manager loading a module) calling the exports directly. The first two
 * instructions move to a trampoline that jumps back to the third; the function
 * starts with a jump to the hook. Our own, so it works on any CFW (ARK-5's
 * sctrlHENHijackFunction is not in ARK-4 or PRO).
 */
#define HOOKS_MAX 40
static u32 s_tramp[HOOKS_MAX][4] __attribute__((aligned(16)));
static u32 s_hooked[HOOKS_MAX];
static int s_npatch;

/* a PC-relative branch: it would go somewhere else from the trampoline */
static int pc_relative(u32 i)
{
    u32 op = i >> 26, rs = (i >> 21) & 31;
    if (op == 1) return 1;                              /* bltz bgez bltzal ... */
    if (op >= 4 && op <= 7) return 1;                   /* beq bne blez bgtz */
    if (op >= 0x14 && op <= 0x17) return 1;             /* the likely forms */
    if ((op == 0x11 || op == 0x12) && rs == 8) return 1;  /* bc1x, VFPU bvf / bvt */
    return 0;
}

static int hook(const char *mod, const char *lib, u32 nid, void *repl, void **orig)
{
    u32 f = sctrlHENFindFunction(mod, lib, nid);
    int i;
    if (!f) {
        log_msg("trace: %s %X not found", lib, nid);
        return 0;
    }
    for (i = 0; i < s_npatch; i++) {
        if (s_hooked[i] == f) {   /* user and kernel export of one function: hooked once */
            log_msg("trace: %s %X is hooked already", lib, nid);
            return 0;
        }
    }
    if (s_npatch >= HOOKS_MAX)
        return 0;
    u32 *p = (u32 *)f, *t = s_tramp[s_npatch];
    if (pc_relative(p[0]) || pc_relative(p[1])) {
        log_msg("trace: %s %X starts with a branch (%X %X), not hooked", lib, nid, p[0], p[1]);
        return 0;
    }
    t[0] = p[0];
    t[1] = p[1];
    t[2] = 0x08000000 | (((f + 8) >> 2) & 0x03FFFFFF);   /* j f + 8 */
    t[3] = 0;
    *orig = t;
    int intr = pspSdkDisableInterrupts();
    p[0] = 0x08000000 | (((u32)repl >> 2) & 0x03FFFFFF);  /* j repl */
    p[1] = 0;
    sctrlFlushCache();
    pspSdkEnableInterrupts(intr);
    s_hooked[s_npatch++] = f;
    s_tr_hooks++;
    return 1;
}

static int trace_install(void)
{
    static const char *const sysmem = "sceSystemMemoryManager", *const thman = "sceThreadManager",
                             *const modmgr = "sceModuleManager", *const util = "sceUtility_Driver";
    if (s_tr_installed)
        return s_tr_hooks;
    s_tr_installed = 1;
    ram_end();      /* now: the hooks' name checks must not query sysmem */
    /* the kernel exports first (6.60 NIDs): when the user export turns out to be the same function, it is a kernel event */
    hook(sysmem, "SysMemForKernel", 0x7158CE7E, h_alloc_k, (void **)&o_alloc_k);
    hook(sysmem, "SysMemForKernel", 0xC1A26C6F, h_free_k, (void **)&o_free_k);
    hook(sysmem, "SysMemUserForUser", 0x237DBD4F, h_alloc_u, (void **)&o_alloc_u);
    hook(sysmem, "SysMemUserForUser", 0xB6D61D02, h_free_u, (void **)&o_free_u);
    hook(sysmem, "SysMemUserForUser", 0xFE707FDF, h_alloc_block, (void **)&o_alloc_block);
    hook(sysmem, "SysMemUserForUser", 0x50F61D8A, h_free_block, (void **)&o_free_block);

    hook(thman, "ThreadManForUser", 0x446D8DE6, h_create_thread, (void **)&o_create_thread);
    hook(thman, "ThreadManForUser", 0x9FA03CD3, h_delete_thread, (void **)&o_delete_thread);
    hook(thman, "ThreadManForUser", 0x383F7BCC, h_terminate_delete_thread, (void **)&o_terminate_delete_thread);
    hook(thman, "ThreadManForUser", 0x809CE29B, h_exit_delete_thread, (void **)&o_exit_delete_thread);
    hook(thman, "ThreadManForUser", 0xC07BB470, h_create_fpl, (void **)&o_create_fpl);
    hook(thman, "ThreadManForUser", 0xED1410E0, h_delete_fpl, (void **)&o_delete_fpl);
    hook(thman, "ThreadManForUser", 0x56C039B5, h_create_vpl, (void **)&o_create_vpl);
    hook(thman, "ThreadManForUser", 0x89B3D48C, h_delete_vpl, (void **)&o_delete_vpl);
    hook(thman, "ThreadManForUser", 0x7C0DC2A0, h_create_msgpipe, (void **)&o_create_msgpipe);
    hook(thman, "ThreadManForUser", 0xF0B7DA1C, h_delete_msgpipe, (void **)&o_delete_msgpipe);
    hook(thman, "ThreadManForUser", 0x8DAFF657, h_create_tlspl, (void **)&o_create_tlspl);
    hook(thman, "ThreadManForUser", 0x32BF938E, h_delete_tlspl, (void **)&o_delete_tlspl);

    hook(modmgr, "ModuleMgrForUser", 0x977DE386, h_load_module, (void **)&o_load_module);
    hook(modmgr, "ModuleMgrForUser", 0xB7F46618, h_load_module_by_id, (void **)&o_load_module_by_id);
    hook(modmgr, "ModuleMgrForUser", 0x2E0911AA, h_unload_module, (void **)&o_unload_module);

    hook(util, "sceUtility", 0x2A2B3DE0, h_util_load0, (void **)&o_util_load[0]);
    hook(util, "sceUtility", 0xC629AF26, h_util_load1, (void **)&o_util_load[1]);
    hook(util, "sceUtility", 0x1579A159, h_util_load2, (void **)&o_util_load[2]);
    hook(util, "sceUtility", 0x0D5BC6D2, h_util_load3, (void **)&o_util_load[3]);
    hook(util, "sceUtility", 0xE49BFE92, h_util_unload0, (void **)&o_util_unload[0]);
    hook(util, "sceUtility", 0xF7D8D092, h_util_unload1, (void **)&o_util_unload[1]);
    hook(util, "sceUtility", 0x64D50C56, h_util_unload2, (void **)&o_util_unload[2]);
    hook(util, "sceUtility", 0xF64910F0, h_util_unload3, (void **)&o_util_unload[3]);

    s_prev_start = sctrlHENSetStartModuleHandler(on_module_start);
    sctrlFlushCache();
    log_msg("trace: %d functions hooked", s_tr_hooks);
    return s_tr_hooks;
}

/*
 * Kernel memory the trace leaves free. A program started after us needs some,
 * PSPLink much more: its main thread alone has a 64 KB kernel stack, and without
 * it PSPLink loads nothing (no USBHostFS) and says nothing.
 */
#define TRACE_KEEP_FREE    (128 * 1024)
#define TRACE_KEEP_PSPLINK (384 * 1024)

static const char *const s_psplink_mods[] = { "PSPLINKLOADER", "PSPLINK", "USBHostFS" };
#define PSPLINK_N ((int)(sizeof(s_psplink_mods) / sizeof(s_psplink_mods[0])))
static int s_tr_kb, s_tr_for_psplink;   /* the size asked for; the buffer leaves PSPLink its memory */

static int psplink_name(const char *name)
{
    int i;
    for (i = 0; i < PSPLINK_N; i++)
        if (!strcmp(name, s_psplink_mods[i])) return 1;
    return 0;
}

static int psplink_loaded(void)
{
    int i;
    for (i = 0; i < PSPLINK_N; i++)
        if (sceKernelFindModuleByName(s_psplink_mods[i])) return 1;
    return 0;
}

/* the buffer, in kernel memory; smaller if that much is not free */
static int trace_alloc(int kb, int psplink)
{
    if (s_tr)
        return 0;
    if (kb < 16) kb = 16;
    s_tr_kb = kb;
    s_tr_for_psplink = psplink;
    int keep = psplink ? TRACE_KEEP_PSPLINK : TRACE_KEEP_FREE;
    SceSize fr = sceKernelPartitionMaxFreeMemSize(PSP_MEMORY_PARTITION_KERNEL);
    for (; kb >= 16; kb /= 2) {
        if (kb * 1024 + keep > fr)
            continue;
        SceUID m = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_KERNEL, "pspdb_trace", PSP_SMEM_High,
                                                 kb * 1024, NULL);
        if (m >= 0) {
            s_tr_mem = m;
            s_tr = sceKernelGetBlockHeadAddr(m);
            s_tr_cap = kb * 1024 / sizeof(rc_trace_rec);
            log_msg("trace: %d KB buffer at %X, %d records", kb, (u32)s_tr, s_tr_cap);
            return 0;
        }
    }
    log_msg("trace: no kernel memory for the buffer (%d KB free, %d KB kept for others)",
            (int)(fr / 1024), keep / 1024);
    return -1;
}

/*
 * PSPLink starts and the buffer was sized without it: give the memory back.
 * The records start over in a smaller buffer (or stop if none fits).
 */
static void trace_give_way(void)
{
    if (!s_tr || s_tr_for_psplink)
        return;
    if (sceKernelPartitionMaxFreeMemSize(PSP_MEMORY_PARTITION_KERNEL) >= TRACE_KEEP_PSPLINK) {
        s_tr_for_psplink = 1;   /* it has room: what it takes from now on is not our concern */
        return;
    }
    int armed = s_tr_armed;
    s_tr_armed = 0;
    int intr = pspSdkDisableInterrupts();
    s_tr = NULL;
    s_tr_cap = s_tr_count = s_tr_dropped = 0;
    pspSdkEnableInterrupts(intr);
    sceKernelFreePartitionMemory(s_tr_mem);
    s_tr_mem = -1;
    log_msg("trace: PSPLink starts, the buffer makes room for it (the records start over)");
    /*
     * PSPLink has loaded part of itself by now, maybe right below our buffer, so the
     * largest free block can be no bigger than what we just gave back: a small buffer
     * with the usual margin still leaves PSPLink its 64 KB stack and more.
     */
    if (trace_alloc(s_tr_kb < 64 ? s_tr_kb : 64, 0) == 0)
        s_tr_armed = armed;
    s_tr_for_psplink = 1;   /* once */
}

/* module_start with trace=1: hooks and buffer before the game loads */
void trace_boot(int kb)
{
    if (trace_alloc(kb, psplink_loaded()) < 0 || trace_install() <= 0)
        return;
    s_tr_armed = 1;
}

int rcTrace(int op, int arg, void *dst, int max)
{
    int k1 = pspSdkSetK1(0);
    int ret = 0;
    if (op == RC_TRACE_STATUS) {
        rc_trace_status st;
        if ((u32)max < sizeof(st) || !caller_buf_ok(k1, dst, sizeof(st))) { ret = -1; goto out; }
        st.count = s_tr_count;
        st.dropped = s_tr_dropped;
        st.capacity = s_tr_cap;
        st.armed = s_tr_armed;
        st.hooks = s_tr_hooks;
        st.rec_size = sizeof(rc_trace_rec);
        st.seq = s_tr_seq;
        st.buffer = (u32)s_tr;
        memcpy(dst, &st, sizeof(st));
        ret = sizeof(st);
    } else if (op == RC_TRACE_START) {
        if (trace_alloc(arg > 0 ? arg : 256, psplink_loaded()) < 0) { ret = -2; goto out; }
        if (trace_install() <= 0) { ret = -3; goto out; }
        int intr = pspSdkDisableInterrupts();
        s_tr_count = s_tr_dropped = 0;
        s_tr_armed = 1;
        pspSdkEnableInterrupts(intr);
        ret = s_tr_hooks;
    } else if (op == RC_TRACE_STOP) {
        s_tr_armed = 0;
    } else if (op == RC_TRACE_READ) {
        u32 first = arg, n, k;
        if (max <= 0 || !caller_buf_ok(k1, dst, max)) { ret = -1; goto out; }
        int intr = pspSdkDisableInterrupts();   /* trace_give_way frees the buffer */
        n = s_tr ? s_tr_count : 0;  /* records below the count are complete: copy them as they are */
        k = first < n ? (u32)max / sizeof(rc_trace_rec) : 0;
        if (k && k > n - first) k = n - first;
        if (k) memcpy(dst, s_tr + first, k * sizeof(rc_trace_rec));
        pspSdkEnableInterrupts(intr);
        ret = k * sizeof(rc_trace_rec);
    } else {
        ret = -1;
    }
out:
    pspSdkSetK1(k1);
    return ret;
}
