/* the little of the PSP SDK that guard.c and filecmds.c use, for tests/host/test_host.c */
#pragma once
#include <stddef.h>
typedef int SceUID;
typedef unsigned int SceSize;
typedef struct { int st_size; } SceIoStat;
#define PSP_O_RDONLY 1
#define PSP_O_WRONLY 2
#define PSP_O_CREAT 0x200
#define PSP_O_TRUNC 0x400
#define PSP_SEEK_SET 0
int sceIoGetstat(const char *, SceIoStat *);
int sceIoOpen(const char *, int, int);
int sceIoRead(int, void *, int);
int sceIoWrite(int, const void *, int);
int sceIoClose(int);
int sceIoLseek32(int, int, int);
int sceIoRemove(const char *);
int sceIoRename(const char *, const char *);
int sceKernelDelayThread(int);
int sceKernelDelayThreadCB(int);
SceUID sceKernelCreateCallback(const char *, int (*)(int, int, void *), void *);
int sceKernelDeleteCallback(SceUID);
int sceKernelExitDeleteThread(int);
int sceKernelInitApitype(void);
void *sceKernelFindModuleByName(const char *);
int sceKernelCreateThread(const char *, int (*)(SceSize, void *), int, int, int, void *);
int sceKernelStartThread(int, int, void *);
unsigned int sctrlHENFindFunction(const char *, const char *, unsigned int);
