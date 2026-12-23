/*
 * Recording and replaying the buttons. Both run on the PSP, one sample per
 * vblank, so the timing does not depend on the link. A recording is a list of
 * "this state for N frames" steps; the PC fetches it, edits it, sends it back.
 */
#include <pspkernel.h>
#include <pspsdk.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspsysmem_kernel.h>
#include <string.h>

#include "rc_protocol.h"
#include "rc_lib.h"
#include "kpriv.h"

static rc_step *s_steps;                 /* allocated on first use, kept */
static volatile int s_state, s_stop, s_count, s_pos;
static unsigned int s_limit;             /* frames to record, 0 = until stopped */

/* the stick never rests at exactly the same value */
static unsigned char stick(unsigned char v)
{
    return v > 128 - 24 && v < 128 + 24 ? 128 : v & 0xFC;
}

static int record_thread(SceSize args, void *argp)
{
    unsigned int frames = 0;
    (void)args; (void)argp;
    while (!s_stop) {
        SceCtrlData pad;
        sceDisplayWaitVblankStart();
        if (ctrl_sample(&pad) < 0)
            break;
        unsigned int b = pad.Buttons & RC_MACRO_BUTTONS;
        unsigned char lx = stick(pad.Lx), ly = stick(pad.Ly);
        rc_step *last = s_count ? &s_steps[s_count - 1] : NULL;
        if (last && last->buttons == b && last->lx == lx && last->ly == ly && last->frames < 0xFFFF)
            last->frames++;
        else if (s_count < RC_MACRO_MAX) {
            rc_step *s = &s_steps[s_count];
            s->frames = 1; s->lx = lx; s->ly = ly; s->buttons = b;
            s_count++;
        } else
            break;
        if (s_limit && ++frames >= s_limit)
            break;
    }
    s_state = RC_MACRO_IDLE;
    sceKernelExitDeleteThread(0);
    return 0;
}

static int play_thread(SceSize args, void *argp)
{
    int i, f;
    (void)args; (void)argp;
    for (i = 0; i < s_count && !s_stop; i++) {
        const rc_step *s = &s_steps[i];
        unsigned int analog = s->lx != 128 || s->ly != 128 ? s->lx | s->ly << 8 | 1 << 16 : 0;
        s_pos = i;
        for (f = 0; f < s->frames && !s_stop; f++) {
            rcInput(s->buttons, 100, analog);
            sceDisplayWaitVblankStart();
        }
    }
    rcInput(0, 0, 0);
    s_state = RC_MACRO_IDLE;
    sceKernelExitDeleteThread(0);
    return 0;
}

static int start(int state)
{
    s_stop = 0;
    s_pos = 0;
    s_state = state;
    SceUID t = sceKernelCreateThread("pspdb_macro", state == RC_MACRO_RECORDING ? record_thread : play_thread,
                                     0x20, 0x1000, 0, NULL);
    int ret = t < 0 ? t : sceKernelStartThread(t, 0, NULL);
    if (ret < 0) {
        if (t >= 0)
            sceKernelDeleteThread(t);
        s_state = RC_MACRO_IDLE;
    }
    return ret < 0 ? ret : 0;
}

/* op: RC_MACRO_*. -1 bad call, -2 busy, -3 nothing recorded, -4 too long */
int rcMacro(int op, unsigned int arg, void *buf, int size)
{
    int k1 = pspSdkSetK1(0);
    int ret = -1, i;

    if (!s_steps && (op == RC_MACRO_RECORD || op == RC_MACRO_LOAD)) {
        SceUID b = sceKernelAllocPartitionMemory(1, "pspdb_macro", PSP_SMEM_High,
                                                 RC_MACRO_MAX * sizeof(rc_step), NULL);
        if (b < 0) { ret = b; goto out; }
        s_steps = sceKernelGetBlockHeadAddr(b);
    }
    switch (op) {
    case RC_MACRO_STATUS:
        if (size >= (int)sizeof(rc_macro_status) && caller_buf_ok(k1, buf, size)) {
            rc_macro_status *st = buf;
            st->state = s_state;
            st->count = s_count;
            st->pos = s_pos;
            ret = 0;
        }
        break;
    case RC_MACRO_STOP:
        s_stop = 1;
        for (i = 0; i < 100 && s_state != RC_MACRO_IDLE; i++)
            sceKernelDelayThread(10000);
        ret = s_state == RC_MACRO_IDLE ? s_count : -2;
        break;
    case RC_MACRO_RECORD:
        if (s_state != RC_MACRO_IDLE)
            ret = -2;
        else {
            s_count = 0;
            s_limit = arg * 60;
            ret = start(RC_MACRO_RECORDING);
        }
        break;
    case RC_MACRO_PLAY:
        ret = s_state != RC_MACRO_IDLE ? -2 : !s_count ? -3 : start(RC_MACRO_PLAYING);
        break;
    case RC_MACRO_READ:
        if (s_state != RC_MACRO_IDLE)
            ret = -2;
        else if (size > 0 && caller_buf_ok(k1, buf, size)) {
            int n = arg < (unsigned int)s_count ? s_count - (int)arg : 0;
            if (n > size / (int)sizeof(rc_step))
                n = size / sizeof(rc_step);
            if (n)
                memcpy(buf, s_steps + arg, n * sizeof(rc_step));
            ret = n;
        }
        break;
    case RC_MACRO_LOAD: {                /* arg = where the chunk goes; 0 starts over */
        unsigned int n = size / sizeof(rc_step);
        if (s_state != RC_MACRO_IDLE)
            ret = -2;
        else if (arg > (unsigned int)s_count || size < 0 || !caller_buf_ok(k1, buf, size))
            ret = -1;
        else if (arg + n > RC_MACRO_MAX)
            ret = -4;
        else {
            memcpy(s_steps + arg, buf, n * sizeof(rc_step));
            ret = s_count = arg + n;
        }
        break;
    }
    }
out:
    pspSdkSetK1(k1);
    return ret;
}
