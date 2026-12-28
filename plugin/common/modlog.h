/*
 * PSP Debug Bridge: the journal of started modules, as a ring. No SDK here: the kernel
 * module fills and reads it (plugin/kernel/modlog.c), tests/host/test_host.c checks it.
 * The caller keeps interrupts off around every call.
 */
#ifndef RC_MODLOG_H
#define RC_MODLOG_H

#define RC_MODLOG_MAX 96

typedef struct {
    unsigned int ms;            /* since the kernel started */
    unsigned int uid, text, text_size, size;    /* size: text + data + bss */
    unsigned short attr;
    unsigned char ver[2];       /* minor, major */
    char name[28];
} rc_modrec;

typedef struct {
    rc_modrec r[RC_MODLOG_MAX];
    unsigned int count;         /* all modules seen; the ring keeps the last RC_MODLOG_MAX */
    unsigned int first, end;    /* what the reader was promised: see rc_modlog_snap */
} rc_modlog;

static inline void rc_modlog_put(rc_modlog *l, const rc_modrec *r)
{
    l->r[l->count % RC_MODLOG_MAX] = *r;
    l->count++;
}

/* a reader starts: it gets the records first..end-1, whatever is started meanwhile */
static inline void rc_modlog_snap(rc_modlog *l)
{
    l->end = l->count;
    l->first = l->count > RC_MODLOG_MAX ? l->count - RC_MODLOG_MAX : 0;
}

/* record idx of the reader's: 1 = *out filled, 0 = no more, -1 = written over since the snap */
static inline int rc_modlog_get(const rc_modlog *l, unsigned int idx, rc_modrec *out, unsigned int *seq)
{
    unsigned int s = l->first + idx;
    if (idx >= l->end - l->first) return 0;
    *seq = s;
    if (l->count - s > RC_MODLOG_MAX) return -1;
    *out = l->r[s % RC_MODLOG_MAX];
    return 1;
}

#endif
