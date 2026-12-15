/* PSP Debug Bridge: crash log (crash.c, crash_asm.S). */
#ifndef CRASH_H
#define CRASH_H

#define CRASH_MAX_CTX   4           /* threads that can crash at once; more go on to the next handler */

/* context layout, shared with crash_asm.S */
#define CTX_USED        0
#define CTX_NEXT        4
#define CTX_R(n)        (8 + (n) * 4)
#define CTX_STATUS      136
#define CTX_LO          140
#define CTX_HI          144
#define CTX_BADVADDR    148
#define CTX_CAUSE       152
#define CTX_EPC         156
#define CTX_THID        160         /* set by pspdbCrashTrap */
#define CTX_SIZE        164

#ifndef __ASSEMBLER__
typedef struct crash_ctx {
    unsigned int used;
    struct crash_ctx *next;
    unsigned int r[32];
    unsigned int status, lo, hi, badvaddr, cause, epc;
    int thid;
} crash_ctx;

/* module_start: register the handler (cfg crash_log); 0 = on, < 0 = not */
int crash_init(int mode);
#endif

#endif
