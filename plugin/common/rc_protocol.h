/*
 * RemoteControl: protocol between the PC tool (pc/psp.py) and the PSP plugin.
 *
 * TCP, port RC_TCP_PORT. All integers little-endian.
 * PC -> PSP: rc_req (20 bytes). PSP -> PC: rc_resp header, then payload.
 * If rc_resp.len == RC_LEN_CHUNKED the payload is a series of
 * [u32 n][n bytes] chunks ending with n == 0.
 *
 * Discovery: UDP datagram "RCFIND" to port RC_UDP_PORT (broadcast);
 * the PSP answers with the same text as PING.
 */
#ifndef RC_PROTOCOL_H
#define RC_PROTOCOL_H

#define RC_VERSION      "1.6"

/* rcNetLoad: the program loaded network modules while we were loading them; still loading after 10 s
 * (the next call waits for that load and gives its result) */
#define RC_NETLOAD_PROGRAM (-2)
#define RC_NETLOAD_TIMEOUT (-3)
#define RC_TCP_PORT     5560
#define RC_UDP_PORT     5561

#define RC_REQ_MAGIC    0x31435250u  /* "PRC1" */
#define RC_RESP_MAGIC   0x31525250u  /* "PRR1" */
#define RC_LEN_CHUNKED  0xFFFFFFFFu

enum {
    RC_CMD_PING  = 1,  /* -> text info */
    RC_CMD_SHOT  = 2,  /* a = 1: half size (240 x 136); -> rc_shot_hdr + zlib stream of rows (chunked) */
    RC_CMD_INPUT = 3,  /* a = buttons, b = duration ms, c = lx | ly<<8 | analog<<16; replies after release */
    RC_CMD_HOME  = 4,  /* HOME menu (in a game) */
    RC_CMD_EXIT  = 5,  /* quit the game to the XMB */
    RC_CMD_GETFILE = 6, /* a = path length, path follows; status = size, then chunked bytes */
    RC_CMD_PUTFILE = 7, /* a = path length, b = size; path, then b bytes follow; status = bytes written */
    RC_CMD_DELETE  = 8, /* a = path length, path follows; file or empty folder; status = result */
    RC_CMD_LIST    = 9, /* a = path length, path follows; status < 0 error, else chunked "D|F size name\n" */
    RC_CMD_MKDIR   = 10, /* a = path length, path follows; status = result (exists = ok) */
    RC_CMD_INFO    = 11, /* -> text "key=value" lines */
    RC_CMD_REBOOT  = 12, /* a = RC_REBOOT_*; replies, then acts after ~0.5 s */
    RC_CMD_RUN     = 13, /* a = path length, b = RC_RUN_*; path follows; replies, then starts it */
    RC_CMD_SCREEN  = 14, /* a = 1 on, 0 off (backlight; Wi-Fi stays on); status = result */
    RC_CMD_PS      = 15, /* -> chunked text lines, see rcPsItem */
    RC_CMD_LOAD    = 16, /* a = path length, b = RC_LOAD_*; path follows; status = module id or error */
    RC_CMD_PAD     = 17, /* like INPUT but replies at once: hold a until b ms from now (live view) */
    RC_CMD_FPS     = 18, /* a = window ms (100..10000); -> 3 x u32: flips, vblanks, elapsed us */
};

#define RC_LOAD_START   0   /* load and start a .prx */
#define RC_LOAD_STOP    1   /* stop and unload a .prx this plugin loaded (same path) */

/* rcLoad errors of its own (others are the system's 0x8002xxxx codes) */
#define RC_LOAD_ERR_PATH     (-2)   /* empty or too long path */
#define RC_LOAD_ERR_BUSY     (-3)   /* an earlier load/stop is still running */
#define RC_LOAD_ERR_LOADED   (-4)   /* that path is loaded already */
#define RC_LOAD_ERR_UNKNOWN  (-5)   /* stop: this plugin did not load that path */
#define RC_LOAD_ERR_FULL     (-6)   /* too many loaded modules */
#define RC_LOAD_ERR_TIMEOUT  (-7)   /* module_start/stop still running after 10 s */

/*
 * PS lines (one per module / thread, fields separated by '|'):
 *   M|uid|name|text_addr|text_size|data_size|bss_size|attribute
 *   T|uid|name|cur_priority|status|attr|stack_size|wait_type
 *   E|kind|error   (listing that kind failed)
 * Numbers are hex.
 */
#define RC_PS_MODULES   0
#define RC_PS_THREADS   1

#define RC_REBOOT_XMB   0   /* leave the game / restart the XMB */
#define RC_REBOOT_COLD  1   /* full reboot */
#define RC_REBOOT_OFF   2   /* power off */

#define RC_RUN_EBOOT    0   /* homebrew EBOOT.PBP */
#define RC_RUN_ISO      1   /* ISO / CSO via ARK's Inferno driver */

/* rcInfo() array */
enum {
    RC_INFO_BATT_PERCENT, RC_INFO_BATT_MINUTES, RC_INFO_BATT_MV, RC_INFO_BATT_TEMP, RC_INFO_BATT_EXISTS,
    RC_INFO_CHARGING, RC_INFO_AC, RC_INFO_CPU_MHZ, RC_INFO_BUS_MHZ, RC_INFO_FW, RC_INFO_HEN,
    RC_INFO_HEN_MINOR, RC_INFO_APITYPE, RC_INFO_COUNT
};

typedef struct {
    unsigned int magic;
    unsigned int cmd;
    unsigned int a, b, c;
} rc_req;

typedef struct {
    unsigned int magic;
    int status;            /* >= 0 ok, < 0 error code */
    unsigned int len;      /* payload length or RC_LEN_CHUNKED */
} rc_resp;

/* Pixel formats of the frame rows (same numbers as PSP_DISPLAY_PIXEL_FORMAT_*) */
#define RC_FMT_565   0
#define RC_FMT_5551  1
#define RC_FMT_4444  2

typedef struct {
    unsigned short w, h;   /* 480 x 272 */
    unsigned short fmt;    /* RC_FMT_*; rows are w * 2 bytes */
    unsigned short src_fmt;/* framebuffer format before conversion (3 = 8888) */
} rc_shot_hdr;

#define RC_MAX_HOLD_MS 30000

#endif
