/*
 * PSP Debug Bridge: the journal of started modules (`pspdb modlog`).
 *
 * `pspdb ps` shows what is loaded now. This keeps the order and the time: every module
 * started after pspdb itself (the CFW calls us before each module_start), the ones
 * unloaded since included. The last RC_MODLOG_MAX are kept, in 5 KB of our own data.
 * A module that failed to load never gets here; one whose module_start fails does.
 * We register first, so the handlers registered after us run before ours: the time is
 * taken when they are done (usb_link.c may wait for an accessory's driver there).
 */
#include <pspkernel.h>
#include <pspsdk.h>
#include <psploadcore.h>
#include <systemctrl.h>
#include <string.h>

#include "rc_protocol.h"
#include "rc_lib.h"
#include "modlog.h"
#include "kpriv.h"

static rc_modlog s_log;
static STMOD_HANDLER s_prev;

static unsigned int now_ms(void)
{
    return (unsigned int)(sceKernelGetSystemTimeWide() / 1000);
}

static int on_module_start(SceModule *mod)
{
    if (mod) {
        rc_modrec r;
        int i;
        memset(&r, 0, sizeof(r));
        r.ms = now_ms();
        r.uid = (unsigned int)mod->modid;
        r.text = mod->text_addr;
        r.text_size = mod->text_size;
        r.size = mod->text_size + mod->data_size + mod->bss_size;
        r.attr = mod->attribute;
        r.ver[0] = mod->version[0];
        r.ver[1] = mod->version[1];
        for (i = 0; i < 27 && mod->modname[i]; i++) {
            char c = mod->modname[i];
            r.name[i] = (c == '|' || c < ' ' || c > '~') ? '_' : c;
        }
        unsigned int intr = sceKernelCpuSuspendIntr();
        rc_modlog_put(&s_log, &r);
        sceKernelCpuResumeIntr(intr);
    }
    return s_prev ? s_prev(mod) : 0;
}

void modlog_boot(void)
{
    s_prev = sctrlHENSetStartModuleHandler(on_module_start);
}

/* MODLOG line idx (0 = the header, which takes the snapshot); 0 = no more, < 0 = error */
int rcModLog(int idx, char *out, int max)
{
    int k1 = pspSdkSetK1(0);
    int ret = -1, n;
    char line[128];
    if (idx < 0 || max < 2 || !caller_buf_ok(k1, out, max))
        goto out;
    if (idx == 0) {
        unsigned int intr = sceKernelCpuSuspendIntr();
        rc_modlog_snap(&s_log);
        unsigned int total = s_log.end, kept = s_log.end - s_log.first;
        sceKernelCpuResumeIntr(intr);
        n = kformat(line, sizeof(line), "H|%x|%x|%x\n", total, kept, now_ms());
    } else {
        rc_modrec r;
        unsigned int seq = 0;
        unsigned int intr = sceKernelCpuSuspendIntr();
        int got = rc_modlog_get(&s_log, (unsigned int)idx - 1, &r, &seq);
        sceKernelCpuResumeIntr(intr);
        if (got == 0) { ret = 0; goto out; }
        if (got < 0) {
            n = kformat(line, sizeof(line), "X|%x\n", seq);
        } else {
            /* still there: a module of this id at this address (ids are not given twice in a boot) */
            SceKernelModuleInfo mi;
            memset(&mi, 0, sizeof(mi));
            mi.size = sizeof(mi);
            int loaded = sceKernelQueryModuleInfo((SceUID)r.uid, &mi) >= 0 && mi.text_addr == r.text;
            n = kformat(line, sizeof(line), "S|%x|%x|%x|%s|%x|%x|%x|%x|%x|%x|%d\n", seq, r.ms, r.uid, r.name,
                        r.text, r.text_size, r.size, r.attr, r.ver[1], r.ver[0], loaded);
        }
    }
    if (n > (int)sizeof(line) - 1) n = sizeof(line) - 1;
    if (n > max - 1) n = max - 1;
    memcpy(out, line, n);
    out[n] = 0;
    ret = n;
out:
    pspSdkSetK1(k1);
    return ret;
}
