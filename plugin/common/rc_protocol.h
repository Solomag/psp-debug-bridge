/*
 * PSP Debug Bridge: protocol between the PC tool (pc/pspdb.py) and the PSP plugin.
 *
 * Wi-Fi: TCP, port RC_TCP_PORT. USB: the same byte stream over one bulk OUT
 * (PC -> PSP) and one bulk IN endpoint (see RC_USB_*). All integers little-endian.
 * PC -> PSP: rc_req (20 bytes). PSP -> PC: rc_resp header, then payload.
 * If rc_resp.len == RC_LEN_CHUNKED the payload is a series of
 * [u32 n][n bytes] chunks ending with n == 0.
 *
 * Discovery: UDP datagram "RCFIND" to port RC_UDP_PORT (broadcast);
 * the PSP answers with the same text as PING.
 */
#ifndef RC_PROTOCOL_H
#define RC_PROTOCOL_H

#define RC_VERSION      "2.19.0"
#define RC_PRODUCT      "PSP Debug Bridge"

/* rcNetLoad: the program loaded network modules while we were loading them; still loading after 10 s
 * (the next call waits for that load and gives its result) */
#define RC_NETLOAD_PROGRAM (-2)
#define RC_NETLOAD_TIMEOUT (-3)
#define RC_TCP_PORT     5560
#define RC_UDP_PORT     5561

#define RC_REQ_MAGIC    0x31435250u  /* "PRC1" */
#define RC_RESP_MAGIC   0x31525250u  /* "PRR1" */
#define RC_LEN_CHUNKED  0xFFFFFFFFu
/* In place of a chunk's length, and only for a request that asked for it (LIST with
 * b = RC_LIST_ERRORS): the command failed halfway. A 4-byte error code follows and ends
 * the payload; the link stays in step. */
#define RC_CHUNK_ERROR  0xFFFFFFFFu
#define RC_LIST_ERRORS  1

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
    RC_CMD_USB     = 19, /* a = RC_USBMODE_*: USB mass storage on / back to the debug link (XMB only) */
    RC_CMD_COPY    = 20, /* a = source path length, b = target path length; both follow; status = bytes copied */
    RC_CMD_SYNC    = 21, /* a = the PC's session number; -> rc_resp { magic, RC_USB_RESET_ACK, a } */
    RC_CMD_MEM     = 22, /* -> chunked text lines, see rcMemItem */
    RC_CMD_PEEK    = 23, /* a = address, b = length; status = length, then the bytes chunked */
    RC_CMD_TRACE   = 24, /* a = RC_TRACE_*; see below */
    RC_CMD_POKE    = 25, /* a = address, b = value, c = width 1|2|4: write user memory; status = result */
    RC_CMD_FREEZE  = 26, /* a = address, b = value, c = RC_FREEZE_* << 8 | width.
                          * LIST: status = count, then count rc_freeze */
    RC_CMD_MACRO  = 27,  /* a = RC_MACRO_*, b = its argument; see below */
    RC_CMD_DELTA   = 28, /* a = 1: half size; b = number of the delta shot the PC has (0: none),
                          * c = number of this one; -> rc_shot_hdr + zlib stream (chunked):
                          * for every 16-row band of the screen (17, top down) a u32 mask of its
                          * 30 tiles of 16 x 16 pixels (8 x 8 at half size), then the pixels of
                          * the set tiles, lowest bit (leftmost) first */
    RC_CMD_PROF    = 40, /* a = RC_PROF_*; see below */
    RC_CMD_RENAME  = 45, /* a, b = old and new path length, both follow; c = 1: replace; a = b = 0: -2 */
    RC_CMD_HASH    = 46, /* a = path length, path follows; status = file size, then its SHA-1 (20 bytes) */
    RC_CMD_AUTH    = 48, /* Wi-Fi only, see RC_AUTH_* below */
    RC_CMD_MODLOG  = 49, /* -> chunked text lines, see MODLOG below */
    RC_CMD_SWAP    = 47,/* a = length of "NEW\nNAME\nOLD": NAME becomes OLD and NEW becomes NAME */
    RC_CMD_OUTPUT  = 50, /* a = cursor (bytes already read); see OUTPUT below */
    RC_CMD_BRIGHT  = 51, /* a = value, b = RC_BRIGHT_*; set the LCD brightness; status = value applied (0..100) */
    RC_CMD_PANEL   = 52, /* a = 1 on, 0 off: power the LCD panel itself (matrix) off/on, links stay up;
                          * status = new state (1/0). Unlike SCREEN (backlight only) the panel is
                          * depowered, so a still image cannot burn in. A plugin older than 2.18 answers -1 */
};

/*
 * BRIGHT: how the value in `a` is read.
 *   RC_BRIGHT_LEVEL: a is a level 0..3, mapped as the PSP's own brightness button (impose)
 *     does, to {24, 40, 72, 100}. Level 3 (100) is normally only reachable on AC power.
 *   RC_BRIGHT_RAW:   a is a raw brightness 0..100 passed straight to sceDisplaySetBrightness.
 * A plugin older than 2.18 answers -1 (no such command).
 */
#define RC_BRIGHT_LEVEL 0
#define RC_BRIGHT_RAW   1

enum { RC_FREEZE_ADD = 0, RC_FREEZE_REMOVE = 1, RC_FREEZE_CLEAR = 2, RC_FREEZE_LIST = 3 };
#define RC_FREEZE_MAX   16
/* MACRO: RECORD (b = seconds, 0 = until STOP), STOP, PLAY -> status; STATUS -> rc_macro_status;
 * READ -> status 0, then the steps chunked; LOAD: b = first step, c = bytes, they follow */
enum { RC_MACRO_STATUS = 0, RC_MACRO_RECORD = 1, RC_MACRO_STOP = 2, RC_MACRO_PLAY = 3,
       RC_MACRO_READ = 4, RC_MACRO_LOAD = 5 };
enum { RC_MACRO_IDLE = 0, RC_MACRO_RECORDING = 1, RC_MACRO_PLAYING = 2 };
#define RC_MACRO_MAX    2048     /* steps */
#define RC_MACRO_CHUNK  64       /* steps in one LOAD */
/* SELECT..SQUARE, HOME, VOL+/-, SCREEN, NOTE */
#define RC_MACRO_BUTTONS 0x00F1F3F9u
typedef struct { unsigned short frames; unsigned char lx, ly; unsigned int buttons; } rc_step;
typedef struct { unsigned int state, count, pos; } rc_macro_status;
typedef struct { unsigned int addr, value, width; } rc_freeze;

/*
 * MEM lines (fields separated by '|', numbers hex):
 *   P|pid|start|size|attr|max_free|total_free    a memory partition
 *   Y|type_name|count                            a UID type and how many objects it has
 *   B|uid|pid|addr|size|attr|extent|name         a memory block (sceKernelQueryMemoryBlockInfo);
 *                                                extent: how far sceKernelQueryMemoryInfo finds the
 *                                                same block from addr (should equal size)
 *   G|pid|start|end|ret|uid                      a run between the listed blocks, with what
 *                                                sceKernelQueryMemoryInfo returns there (ret < 0:
 *                                                an error; else uid is the block it names)
 *   E|what|error                                (E|blocks: more blocks than the plugin lists)
 */

/*
 * TRACE: allocation events recorded by hooks in sysmem, threadman, modulemgr and
 * the utility module loader, from the plugin's start (trace=1 in pspdb.ini) or
 * from RC_TRACE_START.
 *   RC_TRACE_STATUS: payload rc_trace_status
 *   RC_TRACE_START:  clear and record; status = result (< 0: no buffer, no hooks)
 *   RC_TRACE_STOP:   stop recording (the hooks stay, passing calls through)
 *   RC_TRACE_READ:   b = first record; chunked rc_trace_rec from there to the last
 */
#define RC_TRACE_STATUS 0
#define RC_TRACE_START  1
#define RC_TRACE_STOP   2
#define RC_TRACE_READ   3
#define RC_TRACE_CHUNK  (25 * 80)   /* records per READ chunk: 25 (fits the links' stacks) */

enum {
    RC_EV_ALLOC_K = 1,      /* SysMemForKernel sceKernelAllocPartitionMemory: arg pid, type, size, addr */
    RC_EV_FREE_K,           /* SysMemForKernel sceKernelFreePartitionMemory: arg uid */
    RC_EV_ALLOC_U,          /* SysMemUserForUser sceKernelAllocPartitionMemory */
    RC_EV_FREE_U,
    RC_EV_ALLOC_BLOCK,      /* sceKernelAllocMemoryBlock: arg type, size, params */
    RC_EV_FREE_BLOCK,       /* sceKernelFreeMemoryBlock: arg uid */
    RC_EV_THREAD_CREATE,    /* arg entry, priority, stack size, attr; addr/size: the stack */
    RC_EV_THREAD_DELETE,    /* arg uid (also TerminateDelete) */
    RC_EV_THREAD_EXIT_DELETE, /* arg exit status; the current thread */
    RC_EV_FPL_CREATE,       /* arg pid, attr, block size, count */
    RC_EV_FPL_DELETE,
    RC_EV_VPL_CREATE,       /* arg pid, attr, size */
    RC_EV_VPL_DELETE,
    RC_EV_MSGPIPE_CREATE,   /* arg pid, attr, size */
    RC_EV_MSGPIPE_DELETE,
    RC_EV_TLSPL_CREATE,     /* arg pid, attr, block size, count */
    RC_EV_TLSPL_DELETE,
    RC_EV_MODULE_LOAD,      /* ModuleMgrForUser sceKernelLoadModule: name = path; arg flags */
    RC_EV_MODULE_LOAD_ID,   /* sceKernelLoadModuleByID: arg fid, flags */
    RC_EV_MODULE_UNLOAD,    /* arg modid */
    RC_EV_MODULE_START,     /* any module about to start: addr = text, size = text + data + bss; arg modid */
    RC_EV_UTIL_LOAD,        /* sceUtilityLoadModule and the Av/Net/Usb variants: arg id, kind */
    RC_EV_UTIL_UNLOAD,
};

/* rc_trace_rec.flags */
#define RC_TRACE_USER    1  /* the caller was in user mode (a syscall) */

typedef struct {
    unsigned int seq;       /* order of entry into the hooks; records are written when the call returns */
    unsigned int time;      /* sceKernelGetSystemTimeLow() at entry, us */
    unsigned short ev;      /* RC_EV_* */
    unsigned char depth;    /* hooked calls already running on this thread (0: the outermost) */
    unsigned char flags;    /* RC_TRACE_* */
    int thid;               /* the calling thread */
    unsigned int ra;        /* return address of the call (kernel side for a syscall) */
    unsigned int arg[4];
    int ret;
    unsigned int addr;      /* the block, stack or module the call made or freed */
    unsigned int size;
    char name[32];
} rc_trace_rec;             /* 80 bytes */

typedef struct {
    unsigned int count;     /* records */
    unsigned int dropped;   /* events after the buffer filled */
    unsigned int capacity;
    unsigned int armed;     /* recording */
    unsigned int hooks;     /* functions hooked */
    unsigned int rec_size;  /* sizeof(rc_trace_rec) */
    unsigned int seq;       /* next sequence number */
    unsigned int buffer;    /* where the buffer is */
} rc_trace_status;

/*
 * PROF: a sampling profiler. A hardware timer notes where the CPU is, b times a
 * second, until the buffer (kernel memory) is full or RC_PROF_STOP.
 *   RC_PROF_STATUS:  payload rc_prof_status
 *   RC_PROF_START:   b = rate in Hz, c = samples; status = samples there is room for
 *                    (fewer than c: the rate was lowered to cover the same time), < 0 error
 *   RC_PROF_STOP:    status = samples taken
 *   RC_PROF_READ:    b = first sample; chunked rc_prof_sample from there to the last
 *   RC_PROF_FREE:    stop and give the memory back
 *   RC_PROF_THREADS: chunked rc_prof_thread, every thread there is now
 */
enum { RC_PROF_STATUS = 0, RC_PROF_START, RC_PROF_STOP, RC_PROF_READ, RC_PROF_FREE, RC_PROF_THREADS };
#define RC_PROF_RATE_MIN    10
#define RC_PROF_RATE_MAX    10000
#define RC_PROF_ERR_ARG     (-2)
#define RC_PROF_ERR_MEMORY  (-3)    /* no kernel memory for the samples */
#define RC_PROF_ERR_TIMER   (-4)    /* the firmware's timer functions were not found */
#define RC_PROF_ERR_BUSY    (-5)    /* all hardware timers are taken */

typedef struct {
    unsigned int pc;        /* the interrupted instruction */
    unsigned int ra;        /* the thread's $ra then: a caller only if pc's function had not saved it yet */
    unsigned int thread;    /* the thread's context (see rc_prof_thread), 0: another interrupt was running */
    unsigned int caller;    /* pc in the kernel for a syscall: where it returns to in user code; else 0 */
} rc_prof_sample;

typedef struct { unsigned int thread; int uid; char name[32]; } rc_prof_thread;

typedef struct {
    unsigned int running, count, capacity;
    unsigned int rate;          /* Hz, as set */
    unsigned int elapsed_us;    /* from the start to the last sample */
} rc_prof_status;

/*
 * PUTFILE with c != 0 (the PSPLink channel: what the PC sends must not overflow
 * the PSP's 4 KB buffer): the PSP first answers rc_resp { magic, RC_PUT_ACK, 0 }
 * (or the final answer if it refuses: then no data is sent), then one
 * { magic, RC_PUT_ACK, bytes received so far } after every c bytes and after
 * the last, then the final answer.
 */
#define RC_PUT_ACK          (-31)

#define RC_USBMODE_LINK     0   /* our USB device (the debug link) */
#define RC_USBMODE_STORAGE  1   /* Memory Stick as a USB drive; replies, then switches after ~0.5 s */

/* errors of the USB command */
#define RC_USB_ERR_MODE     (-2)   /* not in the XMB (a game or homebrew uses the Memory Stick) */
#define RC_USB_ERR_OFF      (-3)   /* usb=0 in the ini */
#define RC_USB_ERR_CABLE    (-4)   /* no cable */
#define RC_USB_ERR_XMB      (-5)   /* the XMB's own USB Connection has the port */
#define RC_USB_ERR_PSPLINK  (-6)   /* PSPLink has the port (pspdb uses its channel) */

/* a command refused: another link (USB or Wi-Fi) runs one; storage mode is on */
#define RC_ERR_BUSY         (-20)
#define RC_ERR_STORAGE      (-21)
/* a write to the PSP's own flash (flash0: flash1: ...) refused: no setting turns this off */
#define RC_ERR_PROTECTED    (-22)
/*
 * pspdb.ini has a password= and this Wi-Fi connection has not proved it knows it. Only PING and
 * AUTH are served before that (PING's text ends in " auth=1" on such a PSP). The request's data
 * is read and dropped and the connection stays, so a client may log in and ask again.
 *
 * RC_CMD_AUTH, a = RC_AUTH_HELLO: status 0 and 16 bytes, new for each HELLO; status RC_AUTH_NONE
 *   and no data when the PSP has no password.
 * a = RC_AUTH_PROOF, b = 20, then HMAC-SHA1(password, those 16 bytes): status 0, the connection
 *   may use every command; RC_AUTH_NONE without a password; RC_ERR_AUTH after a second, and the
 *   PSP closes the connection.
 * A plugin older than 2.13 answers -1 (no such command) and needs no password. USB never asks.
 */
#define RC_ERR_AUTH         (-23)
/* OUTPUT: capture of the program's stdout/stderr is off (XMB, or output_log=0 in the ini) */
#define RC_OUTPUT_OFF       (-24)
#define RC_AUTH_HELLO       0
#define RC_AUTH_PROOF       1
#define RC_AUTH_NONE        1
#define RC_AUTH_NONCE       16
#define RC_AUTH_DIGEST      20
/* GET of a file of 2 GB or more: its size does not fit the status (the system's "file too large") */
#define RC_ERR_TOO_BIG      ((int)0x8001001B)

/*
 * USB: vendor-specific interface 0, bulk IN 0x81, bulk OUT 0x02. The PC needs
 * the WinUSB driver for this ID (Zadig) on Windows. Neither side ever sends a
 * transfer whose length is a multiple of 64 (full-speed packet size): one such
 * would not end the other side's read; the last byte goes in a transfer of its own.
 */
#define RC_USB_VID          0x054C   /* Sony: the PSP's USB bus driver sets it */
#define RC_USB_PID          0x01CE   /* PSPLink uses 0x01C9, pspcap 0x01CF */
#define RC_USB_EP_IN        0x81
#define RC_USB_EP_OUT       0x02
#define RC_USB_PACKET       64
/* vendor control request (type 0x41, no data): the PC starts a new session;
 * the PSP drops what it is doing and buffered input, then sends one
 * rc_resp { RC_RESP_MAGIC, RC_USB_RESET_ACK, wValue } before anything else
 * (wValue: the PC's session number, so an ack for an older session is skipped) */
#define RC_USB_REQ_RESET    1
#define RC_USB_RESET_ACK    (-30)

/*
 * PSPLink: with its USBHostFS module loaded, pspdb leaves the port to it and
 * uses one of its asynchronous channels (preferably RC_PSPLINK_CHANNEL); the
 * PC's usbhostfs_pc serves channel N as TCP port RC_PSPLINK_PORT0 + N. The
 * stream is the same as over Wi-Fi; a session starts with RC_CMD_SYNC.
 */
#define RC_PSPLINK_CHANNEL  7
#define RC_PSPLINK_PORT0    10000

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
 *   T|uid|name|cur_priority|status|attr|stack_size|wait_type|stack|gp|entry|init_priority
 *   E|kind|error   (listing that kind failed)
 * Numbers are hex.
 */
/*
 * MODLOG lines: the modules started since pspdb was, oldest first (numbers hex):
 *   H|total|kept|now_ms       first: how many were started, how many of them follow (the last
 *                             RC_MODLOG_MAX at most), milliseconds since the kernel started
 *   S|seq|ms|uid|name|text_addr|text_size|size|attribute|major|minor|loaded
 *                             seq: its number from 0; size: text + data + bss; loaded: 1 if it is
 *                             still loaded
 *   X|seq                     written over by a newer one while the list was read
 */
/*
 * OUTPUT: the program's own stdout and stderr, captured into a ring buffer in
 * kernel memory from the moment the game / homebrew starts (output_log=1 in the
 * ini; never in the XMB). The PC keeps a cursor: the number of bytes it has
 * already taken. rcOutput / RC_CMD_OUTPUT, a = that cursor.
 *   status RC_OUTPUT_OFF: capture is not running (XMB, or output_log=0).
 *   status 0, len RC_LEN_CHUNKED: the first chunk is a header of two u32,
 *     { total, dropped }: total = bytes ever written to the ring; dropped =
 *     oldest byte still kept (bytes lost to wrap below the cursor). The data
 *     chunks that follow are the bytes from max(cursor, dropped) to total.
 *   The PC sets its new cursor to total. If total < cursor the program was
 *     restarted (the ring was cleared): the PC resets its cursor to 0 first.
 * A plugin older than 2.17 answers -1 (no such command): the PC says so.
 */
#define RC_OUTPUT_RING_MIN  1       /* KB, output_kb clamp */
#define RC_OUTPUT_RING_MAX  16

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
    RC_INFO_HEN_MINOR, RC_INFO_APITYPE, RC_INFO_KFREE_KB,
    RC_INFO_USB_CHARGE,     /* unused (usb_charge removed): 0; the slot keeps the indices after it */
    RC_INFO_XMB_USB_CHARGE, /* unused: 0 */
    RC_INFO_BATT_FULL_MAH,  /* full capacity the battery reports (mAh), < 0 unreadable */
    RC_INFO_BATT_REMAIN_MAH,/* remaining capacity (mAh) */
    RC_INFO_MODEL,          /* sceKernelGetModel(): see rc_model.h */
    RC_INFO_MAC_LO,         /* the Wi-Fi address, bytes 0..3 (little-endian) and 4..5; RC_INFO_MAC_HI < 0: */
    RC_INFO_MAC_HI,         /* not readable. Only its hash leaves the PSP (id= in INFO) */
    RC_INFO_COUNT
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

/* rcShotBegin flags */
#define RC_SHOT_HALF    1
#define RC_SHOT_DELTA   2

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

/* rcStatus(): hooks count | bits below */
#define RC_STATUS_VSH       0x100   /* XMB button hook on */
#define RC_STATUS_STORAGE   0x200   /* the Memory Stick is a USB drive: no file access */
#define RC_STATUS_USB       0x400   /* a PC holds our USB device (configured) */
#define RC_STATUS_USB_SHIFT 12      /* bits 12..15: RC_USBST_* */

/* who has the USB port (rcStatus() >> RC_STATUS_USB_SHIFT & 15) */
enum {
    RC_USBST_OFF,       /* usb=0, or our driver failed to start */
    RC_USBST_NO_CABLE,
    RC_USBST_CABLE,     /* cable in, the PC has not configured our device (driver? hub? power?) */
    RC_USBST_PC,        /* the PC has configured our device */
    RC_USBST_STORAGE,   /* pspdb usb storage: the Memory Stick is a USB drive */
    RC_USBST_XMB_CONN,  /* the XMB's own USB Connection */
    RC_USBST_SYSTEM,    /* pspdb could not take the port back from the XMB's USB Connection */
    RC_USBST_PSPLINK,   /* PSPLink has the port: pspdb uses its channel (PSPLINK_* below) */
    RC_USBST_ACCESSORY, /* a USB accessory app (Go!Cam "Camera") has the port: pspdb steps aside */
};

static inline const char *rc_usb_state_name(int st)
{
    static const char *const n[] = { "off", "no_cable", "cable", "pc", "storage", "xmb_usb_connection", "system", "psplink", "accessory" };
    return st >= 0 && st < (int)(sizeof(n) / sizeof(n[0])) ? n[st] : "?";
}

#endif
