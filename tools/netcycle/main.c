/*
 * NetCycle: a test program for RemoteControl's shared network. Like a
 * homebrew with its own Wi-Fi (ARK's FTP), it loads the network modules,
 * connects, keeps the connection a while, then disconnects, terms and
 * unloads everything; three times, then it exits to the XMB. No buttons
 * needed. Log: netcycle.log next to the EBOOT.
 * Hold times: first 75 s (the plugin starts after homebrew_delay), then 45 s.
 *
 * The same EBOOT in a folder named NETLATE (ms0:/PSP/GAME/NETLATE) tests the
 * plugin's OWN network instead: it waits 60 s, so the plugin has brought its
 * Wi-Fi up first (like ARK's FTP started from the launcher), and waits 40 s
 * between cycles, so the plugin inits its network again in between.
 * In a folder named NETQUICK it starts as late but waits only 8 s between
 * cycles: the program brings the network up again while the plugin is still
 * waiting after its term, and the plugin must use it, not init over it.
 */
#include <pspkernel.h>
#include <psputility.h>
#include <pspnet.h>
#include <pspnet_inet.h>
#include <pspnet_apctl.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

PSP_MODULE_INFO("NetCycle", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);
PSP_HEAP_SIZE_KB(1024);

static char LOG[256] = "ms0:/PSP/GAME/NETCYCLE/netcycle.log";
static unsigned int t0;

static void say(const char *f, ...)
{
    char b[256];
    int n = snprintf(b, sizeof(b), "[%6.1f] ", (sceKernelGetSystemTimeLow() - t0) / 1e6);
    va_list a;
    va_start(a, f);
    n += vsnprintf(b + n, sizeof(b) - n - 2, f, a);
    va_end(a);
    b[n++] = '\n';
    int fd = sceIoOpen(LOG, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (fd >= 0) { sceIoWrite(fd, b, n); sceIoClose(fd); }
}

/* the profile whose SSID is the ssid= of RemoteControl's ini, else 1 */
static int profile(void)
{
    char ini[2048], want[64] = "";
    int fd = sceIoOpen("ms0:/SEPLUGINS/RemoteControl/remotectrl.ini", PSP_O_RDONLY, 0);
    if (fd >= 0) {
        int n = sceIoRead(fd, ini, sizeof(ini) - 1);
        sceIoClose(fd);
        ini[n > 0 ? n : 0] = 0;
        char *p = strstr(ini, "\nssid=");
        if (p) {
            int i = 0;
            for (p += 6; *p && *p != '\r' && *p != '\n' && i < 63; p++) want[i++] = *p;
            want[i] = 0;
        }
    }
    int i;
    for (i = 1; i <= 10 && want[0]; i++) {
        netData ssid;
        if (sceUtilityCheckNetParam(i) != 0) continue;
        memset(&ssid, 0, sizeof(ssid));
        sceUtilityGetNetParam(i, PSP_NETPARAM_SSID, &ssid);
        if (!strcmp(ssid.asString, want)) return i;
    }
    return 1;
}

static int state(void)
{
    int st = -1;
    int r = sceNetApctlGetState(&st);
    return r < 0 ? r : st;
}

int main(int argc, char *argv[])
{
    int late = 0, quick = 0;
    t0 = sceKernelGetSystemTimeLow();
    if (argc > 0 && argv[0] && strlen(argv[0]) < sizeof(LOG) - 16) {
        char *slash = strrchr(argv[0], '/');
        if (slash) {
            int n = slash - argv[0] + 1;
            memcpy(LOG, argv[0], n);
            strcpy(LOG + n, "netcycle.log");
        }
        quick = strstr(argv[0], "NETQUICK") != NULL;
        late = quick || strstr(argv[0], "NETLATE") != NULL;
    }
    sceIoRemove(LOG);
    say("netcycle start%s", quick ? " (quick: the plugin's own network first, short gaps)" : late ? " (late: the plugin's own network first)" : "");
    if (late) {
        sceKernelDelayThread(60 * 1000 * 1000);
        say("waited 60 s");
    }
    int c;
    for (c = 1; c <= 3; c++) {
        say("cycle %d: load %08X %08X", c,
            sceUtilityLoadNetModule(PSP_NET_MODULE_COMMON), sceUtilityLoadNetModule(PSP_NET_MODULE_INET));
        say("init net %08X inet %08X apctl %08X",
            sceNetInit(128 * 1024, 42, 4 * 1024, 42, 4 * 1024), sceNetInetInit(), sceNetApctlInit(0x8000, 48));
        int prof = profile(), t, st = 0, k;
        for (k = 0; k < 3 && st != PSP_NET_APCTL_STATE_GOT_IP; k++) {
            /* the first connect after start often fails: retry */
            if (k) { sceNetApctlDisconnect(); sceKernelDelayThread(2 * 1000 * 1000); }
            say("connect profile %d: %08X", prof, sceNetApctlConnect(prof));
            for (t = 0; t < 200; t++) {             /* 20 s */
                st = state();
                if (st == PSP_NET_APCTL_STATE_GOT_IP) break;
                sceKernelDelayThread(100 * 1000);
            }
            say("state %d after %d ms", st, t * 100);
        }
        int hold = c == 1 ? 75 : 45;
        for (t = 0; t < hold; t++) {
            sceKernelDelayThread(1000 * 1000);
            if (t % 15 == 14) say("holding, state %d", state());
        }
        say("down: disconnect %08X", sceNetApctlDisconnect());
        say("apctl term %08X", sceNetApctlTerm());
        say("inet term %08X", sceNetInetTerm());
        say("net term %08X", sceNetTerm());
        say("unload inet %08X common %08X",
            sceUtilityUnloadNetModule(PSP_NET_MODULE_INET), sceUtilityUnloadNetModule(PSP_NET_MODULE_COMMON));
        sceKernelDelayThread((late && !quick ? 40 : 8) * 1000 * 1000);
    }
    say("netcycle done, exit");
    sceKernelExitGame();
    return 0;
}
