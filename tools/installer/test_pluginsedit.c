/* host test: gcc -Wall -o t test_pluginsedit.c pluginsedit.c && ./t */
#include <stdio.h>
#include <string.h>
#include "pluginsedit.h"
static int fails;
static void check(const char *name, const char *in, int mode, const char *want, int found, int added)
{
    char out[2048];
    pe_report r;
    int n = pe_edit(in, (int)strlen(in), out, sizeof(out), mode, &r);
    int ok = n >= 0 && !strcmp(out, want) && r.found == found && r.added == added;
    if (!ok) { fails++; printf("FAIL %s\n got [%s] found=%d added=%d\n want [%s]\n", name, n < 0 ? "(err)" : out, r.found, r.added, want); }
    else printf("ok   %s\n", name);
    if (ok) {   /* installing twice changes nothing; disable after install leaves 3 off lines */
        char o2[2048];
        int n2 = pe_edit(out, n, o2, sizeof(o2), mode, NULL);
        if (n2 != n || memcmp(out, o2, n)) { fails++; printf("FAIL %s: not idempotent\n", name); }
    }
}
#define P "ms0:/SEPLUGINS/pspdb/pspdb.prx"
int main(void)
{
    check("empty", "", PE_INSTALL, "vsh, " P ", on\r\numd, " P ", on\r\nhomebrew, " P ", on\r\n", 3, 3);
    check("lf-file", "game, ms0:/seplugins/x.prx, on\n", PE_INSTALL,
          "game, ms0:/seplugins/x.prx, on\nvsh, " P ", on\numd, " P ", on\nhomebrew, " P ", on\n", 3, 3);
    check("no-final-newline", "vsh, ms0:/seplugins/x.prx, on", PE_INSTALL,
          "vsh, ms0:/seplugins/x.prx, on\r\nvsh, " P ", on\r\numd, " P ", on\r\nhomebrew, " P ", on\r\n", 3, 3);
    check("already", "vsh, " P ", on\r\numd, " P ", on\r\nhomebrew, " P ", on\r\n", PE_INSTALL,
          "vsh, " P ", on\r\numd, " P ", on\r\nhomebrew, " P ", on\r\n", 3, 0);
    check("off-to-on", "vsh, " P ", off\r\numd, " P ", on\r\nhomebrew, " P ", off\r\n", PE_INSTALL,
          "vsh, " P ", on\r\numd, " P ", on\r\nhomebrew, " P ", on\r\n", 3, 0);
    check("game-covers", "game, " P ", on\r\nvsh, " P ", on\r\n", PE_INSTALL,
          "game, " P ", on\r\nvsh, " P ", on\r\n", 2, 0);
    check("always-covers", "always, " P ", on\r\n", PE_INSTALL, "always, " P ", on\r\n", 1, 0);
    check("comment-after-state", "vsh, " P ", off ; note\r\numd, " P ", on # x\r\nhomebrew, " P ", on\r\n", PE_INSTALL,
          "vsh, " P ", on ; note\r\numd, " P ", on # x\r\nhomebrew, " P ", on\r\n", 3, 0);
    check("disable-comment", "vsh, " P ", on ; note\r\n", PE_DISABLE, "vsh, " P ", off ; note\r\n", 1, 0);
    check("upper-case", "VSH, " P ", ON\r\nUMD, " P ", ON\r\nHomebrew, " P ", ON\r\n", PE_INSTALL,
          "VSH, " P ", ON\r\nUMD, " P ", ON\r\nHomebrew, " P ", ON\r\n", 3, 0);
    check("bom", "\xEF\xBB\xBFvsh, " P ", on\r\numd, " P ", on\r\nhomebrew, " P ", on\r\n", PE_INSTALL,
          "\xEF\xBB\xBFvsh, " P ", on\r\numd, " P ", on\r\nhomebrew, " P ", on\r\n", 3, 0);
    check("one-missing", "vsh, " P ", on\r\numd, " P ", on\r\n", PE_INSTALL,
          "vsh, " P ", on\r\numd, " P ", on\r\nhomebrew, " P ", on\r\n", 3, 1);
    check("old-off", "vsh, ms0:/SEPLUGINS/RemoteControl/remotectrl.prx, on\r\n", PE_INSTALL,
          "vsh, ms0:/SEPLUGINS/RemoteControl/remotectrl.prx, off\r\nvsh, " P ", on\r\numd, " P ", on\r\nhomebrew, " P ", on\r\n", 3, 3);
    check("comment-kept", "# my plugins\r\n// vsh, " P ", on\r\n", PE_INSTALL,
          "# my plugins\r\n// vsh, " P ", on\r\nvsh, " P ", on\r\numd, " P ", on\r\nhomebrew, " P ", on\r\n", 3, 3);
    check("disable", "vsh, " P ", on\r\numd, " P ", on\r\nhomebrew, " P ", on\r\nvsh, other.prx, on\r\n", PE_DISABLE,
          "vsh, " P ", off\r\numd, " P ", off\r\nhomebrew, " P ", off\r\nvsh, other.prx, on\r\n", 3, 0);
    check("disable-none", "vsh, other.prx, on\r\n", PE_DISABLE, "vsh, other.prx, on\r\n", 0, 0);
    check("numeric-state", "vsh, " P ", 0\r\n", PE_INSTALL,
          "vsh, " P ", on\r\numd, " P ", on\r\nhomebrew, " P ", on\r\n", 3, 2);
    char small[10];
    if (pe_edit("", 0, small, sizeof(small), PE_INSTALL, NULL) != -1) { fails++; printf("FAIL small buffer\n"); }
#define E "ef0:/SEPLUGINS/pspdb/pspdb.prx"
    pe_set_drive("ef0:");   /* started from the storage of a PSP Go */
    check("go-empty", "", PE_INSTALL, "vsh, " E ", on\r\numd, " E ", on\r\nhomebrew, " E ", on\r\n", 3, 3);
    check("go-disable", "vsh, " E ", on\r\numd, " E ", on\r\n", PE_DISABLE, "vsh, " E ", off\r\numd, " E ", off\r\n", 2, 0);
    check("go-card-line", "vsh, " P ", on\r\ngame, " P ", off\r\n", PE_INSTALL,
          "vsh, " P ", off\r\ngame, " P ", off\r\nvsh, " E ", on\r\numd, " E ", on\r\nhomebrew, " E ", on\r\n", 3, 3);
    check("go-card-line-off", "vsh, " P ", on\r\nvsh, " E ", on\r\n", PE_DISABLE, "vsh, " P ", off\r\nvsh, " E ", off\r\n", 2, 0);
    pe_set_drive("flash0:");   /* anything else is ignored */
    check("go-kept", "", PE_INSTALL, "vsh, " E ", on\r\numd, " E ", on\r\nhomebrew, " E ", on\r\n", 3, 3);
    pe_set_drive("ms0:");
    check("card-again", "", PE_INSTALL, "vsh, " P ", on\r\numd, " P ", on\r\nhomebrew, " P ", on\r\n", 3, 3);
    printf(fails ? "%d FAILED\n" : "all ok\n", fails);
    return fails != 0;
}
