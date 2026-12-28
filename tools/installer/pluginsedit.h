/* PLUGINS.TXT editing for the pspdb installer: plain C, no PSP calls (tested on the PC). */
#ifndef PLUGINSEDIT_H
#define PLUGINSEDIT_H

enum { PE_INSTALL = 0, PE_DISABLE = 1 };

typedef struct {
    int found;      /* pspdb lines found */
    int was_on;     /* pspdb lines that were on in the input */
    int enabled;    /* pspdb lines now on */
    int turned_on;  /* pspdb lines switched off -> on (install) */
    int turned_off; /* pspdb lines switched on -> off (disable) */
    int added;      /* pspdb lines appended (install) */
    int old_off;    /* RemoteControl 1.x lines switched on -> off (install) */
    int other_off;  /* pspdb lines of the other drive switched on -> off (install) */
    int old_on;     /* RemoteControl 1.x lines still on (disable keeps them) */
} pe_report;

/* Edit the text `in` (inlen bytes) into `out` (outmax bytes, not NUL-terminated by the
 * caller's need: a NUL is added when there is room). Returns the output length, or -1 when
 * `out` is too small. `rep` can be NULL. The result for an unchanged file equals the input. */
int pe_edit(const char *in, int inlen, char *out, int outmax, int mode, pe_report *rep);

/* The drive of the lines pe_edit adds: "ms0:" (the default) or "ef0:" (PSP Go storage). */
void pe_set_drive(const char *drv);

#endif
