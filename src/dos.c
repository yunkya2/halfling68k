/* Halfling68k DOS-call server: F-line dispatch on top of FatFs + IOCS.
 *
 * The F-line entry stub (doscall.s) extracts the function number
 * from the $FFxx opcode and calls dos_dispatch() with a pointer to
 * the caller's stack arguments (first argument at the lowest
 * address).  Character I/O goes to IOCS ROM services; file I/O
 * goes to FatFs volumes A: (boot floppy) and B: (other floppy),
 * mounted lazily on first access.
 */
#include "../fatfs/ff.h"
#include "../fatfs/diskio.h"
#include "dos.h"
#include "minilibc.h"
#include "console.h"

#ifndef AM_VOL
#define AM_VOL    0x08    /* volume label attribute (not in FatFs) */
#endif

/* Human68k-style device chain head.  Resident drivers such as
 * ZMUSIC.X locate the chain by scanning memory from $6800 for the
 * NUL device header (name at +14, attributes 0x8024 at +4) and
 * append their own header at the end of the chain.  Provide that
 * header so such drivers can register themselves; the chain is
 * not otherwise used by Halfling68k. */
struct device_header {
    struct device_header *next;
    unsigned short attr;
    void *strategy;
    void *interrupt;
    char name[8];
};
static void nul_device_rts(void) {}
struct device_header nul_device = {
    (struct device_header *)-1, 0x8024,
    nul_device_rts, nul_device_rts, { 'N', 'U', 'L', ' ', ' ', ' ', ' ', ' ' }
};

/* ---------- IOCS helpers ---------- */

static int iocs0(int fn)
{
    register int _d0 __asm__("d0") = fn;
    __asm__ __volatile__("trap #15" : "+d"(_d0) : : "cc", "memory");
    return _d0;
}

static int iocs1(int fn, int d1)
{
    register int _d0 __asm__("d0") = fn;
    register int _d1 __asm__("d1") = d1;
    __asm__ __volatile__("trap #15"
                 : "+d"(_d0), "+d"(_d1)
                 :
                 : "cc", "memory");
    return _d0;
}

static int iocs2(int fn, int d1, int d2)
{
    register int _d0 __asm__("d0") = fn;
    register int _d1 __asm__("d1") = d1;
    register int _d2 __asm__("d2") = d2;
    __asm__ __volatile__("trap #15"
                 : "+d"(_d0), "+d"(_d1), "+d"(_d2)
                 :
                 : "cc", "memory");
    return _d0;
}

static void iocs_consol(int *start, int *range)
{
    register int _d0 __asm__("d0") = 0x2E;    /* IOCS _B_CONSOL */
    register int _d1 __asm__("d1") = *start;
    register int _d2 __asm__("d2") = *range;
    __asm__ __volatile__("trap #15"
                 : "+d"(_d0), "+d"(_d1), "+d"(_d2)
                 :
                 : "cc", "memory");
    *start = _d1;
    *range = _d2;
}

static int iocs_a1(int fn, const void *a1)
{
    register int _d0 __asm__("d0") = fn;
    register const void *_a1 __asm__("a1") = a1;
    __asm__ __volatile__("trap #15"
                 : "+d"(_d0), "+a"(_a1)
                 :
                 : "cc", "memory");
    return _d0;
}

static void iocs_putmes(int attr, int col, int row, int width,
            const char *message)
{
    register int _d0 __asm__("d0") = 0x2F;    /* IOCS _B_PUTMES */
    register int _d1 __asm__("d1") = attr;
    register int _d2 __asm__("d2") = col;
    register int _d3 __asm__("d3") = row;
    register int _d4 __asm__("d4") = width - 1;
    register const char *_a1 __asm__("a1") = message;
    __asm__ __volatile__("trap #15"
                 : "+d"(_d0), "+d"(_d1), "+d"(_d2),
                   "+d"(_d3), "+d"(_d4), "+a"(_a1)
                 :
                 : "cc", "memory");
}

static void show_unsupported_dos_call(int fn)
{
    char message[40];
    int width = sprintf(message, " Unsupported DOS call $FF%02X ", fn);

    /* IPL text mode is 96 columns by 32 rows.  _B_PUTMES does not
     * move the cursor or scroll the text display. */
    iocs_putmes(11, (96 - width) / 2, 15, width, message);
}

/* Called from the bus/address error vectors on a private stack.
 * 68000 has a 14-byte group-0 frame with PC at +10.  Later CPUs
 * put PC at +2 and identify the frame length at +6. */
void __attribute__((noreturn)) show_fatal_exception(int vector,
            const unsigned char *frame, unsigned long usp, int cpu)
{
    unsigned short sr = *(const unsigned short *)frame;
    unsigned long pc;
    unsigned long sp;
    int frame_size = 14;
    char message[80];
    int width;

    if (cpu == 0) {
        pc = *(const unsigned long *)(frame + 10);
    } else {
        int format = (*(const unsigned short *)(frame + 6) >> 12) & 15;
        pc = *(const unsigned long *)(frame + 2);
        if (format == 8)       /* 68010 bus/address error */
            frame_size = 58;
        else if (format == 10) /* 68020/68030 short bus fault */
            frame_size = 32;
        else if (format == 11) /* 68020/68030 long bus fault */
            frame_size = 92;
        else
            frame_size = 8;
    }
    sp = (sr & 0x2000) ? (unsigned long)(frame + frame_size) : usp;

    width = sprintf(message, " %s ",
                vector == 2 ? "Bus error" : "Address error");
    iocs_putmes(11, (96 - width) / 2, 14, width, message);
    width = sprintf(message, " SP=$%08lX  PC=$%08lX  ADDR=$%08lX IR=$%04X ",
                sp, pc,
                cpu == 0 ? *(const unsigned long *)(frame + 2) : 0UL,
                cpu == 0 ? *(const unsigned short *)(frame + 6) : 0);
    iocs_putmes(11, (96 - width) / 2, 15, width, message);
    for (;;)
        ;
}

/* Only the scrollable row count is changed by mode 14. */
static int function_row_mode = 3;    /* IPL uses all 32 rows */
static int screen_mode;              /* IPL's 768x512 text mode */

static int conctrl_function_row(int mode)
{
    int previous = function_row_mode;
    int start = -1, range = -1;

    if (mode == -1)
        return previous;
    if (mode < 0 || mode > 3)
        return DOS_ERR_INVALID_MODE;
    iocs_consol(&start, &range);    /* preserve the column count */
    start = 0;
    range = (range & 0xFFFF0000) | (mode == 3 ? 31 : 30);
    iocs_consol(&start, &range);
    function_row_mode = mode;
    return previous;
}

static int conctrl_scroll_range(int first, int count)
{
    int start = -1, range = -1;
    int last = function_row_mode == 3 ? 32 : 31;

    if (first < 0 || count <= 0 || first + count > last)
        return DOS_ERR_INVALID_MODE;
    iocs_consol(&start, &range);    /* preserve the column count */
    start = first << 4;            /* text row to pixel Y coordinate */
    range = (range & 0xFFFF0000) | (count - 1);
    iocs_consol(&start, &range);
    return 0;
}

static int conctrl_screen_mode(int mode)
{
    static const unsigned char crt_modes[] = { 0x10, 0x10, 4, 4, 8, 12 };
    int previous = screen_mode;
    int start = -1, range = -1;

    if (mode == -1)
        return previous;
    if (mode < 0 || mode >= (int)sizeof crt_modes)
        return DOS_ERR_INVALID_MODE;
    iocs1(0x10, crt_modes[mode]);    /* IOCS _CRTMOD */
    if (mode & 1 || mode >= 4)
        iocs0(0x90);            /* IOCS _G_CLR_ON */
    screen_mode = mode;
    if (function_row_mode != 3) {
        iocs_consol(&start, &range);
        range = (range & 0xFFFF0000) | ((range & 0xFFFF) - 1);
        iocs_consol(&start, &range);
    }
    return previous;
}

/* ---------- volumes ---------- */

static FATFS fs[2];
static int mounted[2];

/* IOCS _B_DRVCHK with D2=8 (OS eject check): D0 is -1 if the
 * disk was ejected since the previous check, 1 if not.  Returns
 * nonzero if the disk may have been swapped. */
static int disk_swapped(int idx)
{
    extern unsigned short boot_pda_mode;
    int boot = (boot_pda_mode >> 8) & 0xFF;
    int pda;
    register int d0 __asm__("d0") = 0x4E;
    register int d1 __asm__("d1");
    register int d2 __asm__("d2") = 8;
    if (boot < 0x90 || boot > 0x91)
        boot = 0x90;
    pda = idx == 0 ? boot : (boot ^ 1);
    d1 = pda << 8;
    __asm__ __volatile__("trap #15" : "+d"(d0), "+d"(d1), "+d"(d2)
                 :: "cc", "memory");
    return d0 < 0;
}

static int dos_err(FRESULT r)
{
    switch (r) {
    case FR_OK:            return 0;
    case FR_NO_FILE:        return DOS_ERR_NO_FILE;
    case FR_NO_PATH:        return DOS_ERR_NO_PATH;
    case FR_INVALID_NAME:        return DOS_ERR_INVALID_NAME;
    case FR_DENIED:            return DOS_ERR_DENIED;
    case FR_EXIST:            return DOS_ERR_EXISTS;
    case FR_INVALID_DRIVE:        return DOS_ERR_INVALID_DRIVE;
    case FR_WRITE_PROTECTED:    return DOS_ERR_WRITE_PROTECT;
    case FR_TOO_MANY_OPEN_FILES:    return DOS_ERR_TOO_MANY;
    case FR_INVALID_PARAMETER:    return DOS_ERR_INVALID_FN;
    default:            return DOS_ERR_DRIVE_NOT_READY;
    }
}

/* drive index 0/1 a path refers to, or -1 for current drive */
static int path_drive_idx(const char *path)
{
    if (path && path[0] && path[1] == ':') {
        int c = path[0];
        if (c >= 'a' && c <= 'z')
            c -= 32;
        if (c == 'A' || c == 'B')
            return c - 'A';
        return -2;    /* invalid drive letter */
    }
    return -1;
}

static int cur_drive_idx(void)
{
    char cwd[160];    /* must hold the full "B:/QUICKSTA" path */
    if (f_getcwd(cwd, sizeof cwd) == FR_OK && cwd[1] == ':')
        return cwd[0] - 'A';
    return 0;
}

static void invalidate_drive(int idx);    /* defined below */

/* mount drive idx if needed; return 0 or DOS error */
static int ensure_mounted_idx(int idx)
{
    char drv[3];
    FRESULT r;

    if (idx < 0 || idx > 1)
        return DOS_ERR_INVALID_DRIVE;
    if (mounted[idx]) {
        if (!disk_swapped(idx))
            return 0;
        mounted[idx] = 0;    /* swapped: fall through and remount */
        invalidate_drive(idx);
    }
    drv[0] = (char)('A' + idx);
    drv[1] = ':';
    drv[2] = 0;
    r = f_mount(&fs[idx], drv, 1);
    if (r != FR_OK)
        return dos_err(r);
    mounted[idx] = 1;
    disk_swapped(idx);    /* clear the eject flag */
    return 0;
}

/* make sure the drive a path refers to is mounted */
static int ensure_mounted_path(const char *path)
{
    int idx = path_drive_idx(path);
    if (idx == -2)
        return DOS_ERR_INVALID_DRIVE;
    if (idx < 0)
        idx = cur_drive_idx();
    return ensure_mounted_idx(idx);
}

struct dos_psp;
static struct dos_psp *cur_psp;    /* defined with memory manager below */

/* Set by _SUPER when entering supervisor mode: dos_handler
 * relocates the exception frame so the RTE returns with
 * SSP = USP, as Human68k does (USP is copied to SSP). */
unsigned long dos_super_sp;

/* _INTVCS pseudo-vectors $FFF0-$FFF2 (exit / Ctrl-C / error
 * jump targets).  Stored so programs can set and read them
 * back; Halfling does not jump to them. */
static unsigned long pseudo_vectors[3];

/* ---------- file handles ---------- */

#define MAX_HANDLES    16
#define HANDLE_BASE    5    /* 0-4 are standard devices */

static struct {
    FIL fil;
    int used;
    void *owner;        /* PSP of the opener */
    int drive;          /* volume index 0/1 */
    char name[176];
} handles[MAX_HANDLES];

/* Fake FCBs returned by _GET_FCB_ADR: some libc startup code
 * copies the 96-byte FCB of each standard handle and faults
 * or exits if the call fails.  Layout follows union dos_fcb
 * (chr/blk): dupcnt, devattr, deventry, ..., openmode at +14,
 * name1 at +36. */
static unsigned char fake_fcb[5 + MAX_HANDLES][96];

static int alloc_handle(void)
{
    int i;
    for (i = 0; i < MAX_HANDLES; i++)
        if (!handles[i].used)
            return i;
    return -1;
}


/* Human68k file names are 18+3 but only the first 8+3 are
 * significant, so programs may pass longer names to DOS calls.
 * Truncate each path component to 8+3 before handing it to
 * FatFs (non-LFN), which would otherwise reject the name. */
static char norm_buf[2][192];
static int norm_idx;

static int sjis_lead(unsigned char c)
{
    return (c >= 0x81 && c <= 0x9F) || (c >= 0xE0 && c <= 0xFC);
}

static const char *norm_path(const char *path)
{
    char *out = norm_buf[norm_idx];
    const char *p = path;
    char *o = out;
    norm_idx ^= 1;
    if (!path)
        return path;
    if (p[0] && p[1] == ':') {    /* drive */
        *o++ = *p++;
        *o++ = *p++;
    }
    while (*p) {
        const char *comp = p, *dot = 0, *end;
        if (o - out > 176)
            break;    /* a component adds at most 13 bytes */
        int stem, ext, i;
        while (*p && *p != '/' && *p != '\\') {
            if (*p == '.')
                dot = p;
            p++;
        }
        end = p;
        if (end - comp == 1 && comp[0] == '.')
            dot = 0;
        if (end - comp == 2 && comp[0] == '.' && comp[1] == '.')
            dot = 0;
        stem = dot ? dot - comp : end - comp;
        if (stem > 8) {
            stem = 8;
            /* do not split a SJIS double-byte character */
            for (i = 0; i < stem; i++)
                if (sjis_lead((unsigned char)comp[i])) {
                    if (i == stem - 1)
                        stem--;
                    i++;
                }
        }
        while (stem > 0 && comp[stem - 1] == ' ')
            stem--;    /* Human68k ignores padding spaces */
        memcpy(o, comp, stem);
        o += stem;
        if (dot) {
            ext = end - dot - 1;
            if (ext > 3)
                ext = 3;
            while (ext > 0 && dot[ext] == ' ')
                ext--;
            *o++ = '.';
            memcpy(o, dot + 1, ext);
            o += ext;
        }
        if (*p)
            *o++ = *p++;
    }
    *o = 0;
    return out;
}

static int open_common(const char *name, BYTE mode)
{
    int idx, err;
    FRESULT r;

    name = norm_path(name);
    err = ensure_mounted_path(name);
    if (err)
        return err;
    idx = alloc_handle();
    if (idx < 0)
        return DOS_ERR_TOO_MANY;
    r = f_open(&handles[idx].fil, name, mode);
    if (r != FR_OK)
        return dos_err(r);
    handles[idx].used = 1;
    handles[idx].owner = cur_psp;
    handles[idx].drive = path_drive_idx(name);
    if (handles[idx].drive < 0)
        handles[idx].drive = cur_drive_idx();
    strncpy(handles[idx].name, name, sizeof handles[idx].name - 1);
    handles[idx].name[sizeof handles[idx].name - 1] = 0;
    return idx + HANDLE_BASE;
}

static int handle_idx(int handle)
{
    int idx = handle - HANDLE_BASE;
    if (idx < 0 || idx >= MAX_HANDLES || !handles[idx].used)
        return -1;
    return idx;
}

/* ---------- file search (_FILES/_NFILES) ---------- */

#define MAX_SEARCHES    16
#define SEARCH_MAGIC    0x4653484CUL    /* "FSHL" in filbuf.dirsec */

static struct {
    DIR dj;
    int used;
    int atr;        /* attribute mask */
    int label_pending;    /* volume label not yet returned */
    char label[16];
    int drive;            /* volume index 0/1 */
    void *owner;          /* PSP of the searching process */
    struct dos_filbuf *buf; /* caller's search buffer */
} searches[MAX_SEARCHES];

/* The disk in drive idx was swapped: open files and searches
 * on it refer to the old volume's clusters, so close them
 * before remounting instead of letting writes hit the new
 * disk at stale cluster positions. */
static void invalidate_drive(int idx)
{
    int i;
    for (i = 0; i < MAX_HANDLES; i++)
        if (handles[i].used && handles[i].drive == idx) {
            f_close(&handles[i].fil);
            handles[i].used = 0;
        }
    for (i = 0; i < MAX_SEARCHES; i++)
        if (searches[i].used && searches[i].drive == idx) {
            f_closedir(&searches[i].dj);
            searches[i].used = 0;
        }
}

static int is_sjis_lead(unsigned char c)
{
    return (c >= 0x81 && c <= 0x9F) || (c >= 0xE0 && c <= 0xFC);
}

/* last path separator that is not an SJIS trail byte, or NULL */
static const char *last_sep(const char *s)
{
    const char *last = NULL;
    while (*s) {
        unsigned char c = (unsigned char)*s;
        if (is_sjis_lead(c) && s[1]) {
            s += 2;
            continue;
        }
        if (c == '/' || c == '\\')
            last = s;
        s++;
    }
    return last;
}

/* split path into dir part (into dirbuf) and name pattern (returned) */
static const char *split_path(const char *path, char *dirbuf)
{
    const char *sep = last_sep(path);
    if (sep) {
        size_t n = (size_t)(sep - path);
        if (n == 0)
            strcpy(dirbuf, "/");
        else {
            strncpy(dirbuf, path, n);
            dirbuf[n] = 0;
            if (n == 2 && dirbuf[1] == ':') {
                dirbuf[2] = path[2];
                dirbuf[3] = 0;
            }
        }
        return sep + 1;
    }
    if (path[0] && path[1] == ':') {
        dirbuf[0] = path[0];
        dirbuf[1] = ':';
        dirbuf[2] = 0;
        return path + 2;
    }
    strcpy(dirbuf, ".");
    return path;
}

static void fill_filbuf(struct dos_filbuf *buf, const FILINFO *fno)
{
    const char *dot = strrchr(fno->fname, '.');
    int i;

    memset(buf->filename, ' ', 8);
    memset(buf->ext, ' ', 3);
    if (dot && dot != fno->fname) {
        int n = (int)(dot - fno->fname);
        if (n > 8)
            n = 8;
        memcpy(buf->filename, fno->fname, n);
        for (i = 0; i < 3 && dot[1 + i]; i++)
            buf->ext[i] = dot[1 + i];
    } else {
        int n = (int)strlen(fno->fname);
        if (n > 8)
            n = 8;
        memcpy(buf->filename, fno->fname, n);
    }
    buf->atr = fno->fattrib;
    buf->time = fno->ftime;
    buf->date = fno->fdate;
    buf->filelen = (unsigned int)fno->fsize;
    strncpy(buf->name, fno->fname, sizeof buf->name - 1);
    buf->name[sizeof buf->name - 1] = 0;
}

/* attribute mask test, MS-DOS style: normal files always match;
 * hidden/system/volume/directory entries need their bit in mask */
static int atr_match(int entry_atr, int mask)
{
    /* a search including the volume attribute finds only the label */
    if (mask & AM_VOL)
        return (entry_atr & AM_VOL) != 0;
    return ((entry_atr & (AM_HID | AM_SYS | AM_VOL | AM_DIR)) & ~mask) == 0;
}

static int search_next(int slot, struct dos_filbuf *buf)
{
    FILINFO fno;
    FRESULT r;

    if (searches[slot].label_pending) {
        searches[slot].label_pending = 0;
        memset(&fno, 0, sizeof fno);
        strcpy(fno.fname, searches[slot].label);
        fno.fattrib = AM_VOL;
        fill_filbuf(buf, &fno);
        return 0;
    }
    for (;;) {
        r = f_findnext(&searches[slot].dj, &fno);
        if (r != FR_OK)
            return dos_err(r);
        if (!fno.fname[0]) {
            f_closedir(&searches[slot].dj);
            searches[slot].used = 0;
            return DOS_ERR_NO_MORE;
        }
        if (atr_match(fno.fattrib, searches[slot].atr)) {
            fill_filbuf(buf, &fno);
            return 0;
        }
    }
}

static int dos_files(struct dos_filbuf *buf, const char *name, int atr)
{
    char dirbuf[200];    /* normalized path is at most ~190 */
    const char *pattern;
    int slot, err, idx;
    FILINFO fno;
    FRESULT r;

    err = ensure_mounted_path(name);
    if (err)
        return err;
    /* A new _FILES on the same buffer replaces the old search. */
    for (slot = 0; slot < MAX_SEARCHES; slot++)
        if (searches[slot].used && searches[slot].owner == cur_psp &&
            searches[slot].buf == buf) {
            f_closedir(&searches[slot].dj);
            searches[slot].used = 0;
            break;
        }
    for (slot = 0; slot < MAX_SEARCHES; slot++)
        if (!searches[slot].used)
            break;
    if (slot >= MAX_SEARCHES)
        return DOS_ERR_TOO_MANY;

    idx = path_drive_idx(name);
    if (idx < 0)
        idx = cur_drive_idx();
    searches[slot].atr = atr;
    searches[slot].owner = cur_psp;
    searches[slot].buf = buf;
    searches[slot].drive = idx;
    searches[slot].label_pending = 0;
    if (atr & AM_VOL) {
        char drv[3] = { (char)('A' + idx), ':', 0 };
        DWORD serial;
        if (f_getlabel(drv, searches[slot].label, &serial) == FR_OK &&
            searches[slot].label[0])
            searches[slot].label_pending = 1;
    }

    pattern = split_path(name, dirbuf);
    if (!*pattern)
        pattern = "*";
    r = f_findfirst(&searches[slot].dj, &fno, dirbuf, pattern);
    if (r != FR_OK) {
        if (!searches[slot].label_pending)
            return dos_err(r);
        /* label only: set up an exhausted search */
        memset(&searches[slot].dj, 0, sizeof searches[slot].dj);
        searches[slot].used = 1;
        buf->searchatr = (unsigned char)atr;
        buf->driveno = (unsigned char)(idx + 1);
        buf->dirsec = SEARCH_MAGIC;
        buf->dirpos = (unsigned short)slot;
        return search_next(slot, buf);
    }
    searches[slot].used = 1;
    buf->searchatr = (unsigned char)atr;
    buf->driveno = (unsigned char)(idx + 1);
    buf->dirsec = SEARCH_MAGIC;
    buf->dirpos = (unsigned short)slot;

    if (searches[slot].label_pending)
        return search_next(slot, buf);
    if (!fno.fname[0]) {
        f_closedir(&searches[slot].dj);
        searches[slot].used = 0;
        return DOS_ERR_NO_MORE;
    }
    if (atr_match(fno.fattrib, atr)) {
        fill_filbuf(buf, &fno);
        return 0;
    }
    return search_next(slot, buf);
}

static int dos_nfiles(struct dos_filbuf *buf)
{
    int slot;
    if (buf->dirsec != SEARCH_MAGIC)
        return DOS_ERR_INVALID_FN;
    slot = buf->dirpos;
    if (slot < 0 || slot >= MAX_SEARCHES || !searches[slot].used ||
        searches[slot].owner != cur_psp || searches[slot].buf != buf)
        return DOS_ERR_NO_MORE;
    return search_next(slot, buf);
}

/* ---------- character I/O ---------- */

static int keyin(void)
{
    return iocs0(0x00) & 0xFF;    /* IOCS _B_KEYINP */
}

static int dos_getchar(void)
{
    int c = keyin();
    iocs1(0x20, c);            /* IOCS _B_PUTC: echo */
    return c;
}

/* ---------- memory management and _EXEC ---------- */

/* Memory region for _MALLOC and child programs: from the end of
 * the shell image rounded up to 8 KiB, to the installed RAM end
 * recorded in SRAM at $ED0008.  The OS stack grows below $6800.
 * Blocks carry a 16-byte Human68k-style header (MCB: prev, parent/owner,
 * block end, next); the usable area follows it.  For a program
 * block the PSP is at MCB+16 and the image at MCB+256. */
extern char _end;            /* end of shell BSS */
#define SRAM_RAM_END    (*(volatile const unsigned long *)0xED0008UL)
#define MAX_RAM_END     0xC00000UL

struct mcb {
    struct mcb *prev;
    void *parent;            /* owner PSP, NULL = free */
    void *block_end;
    struct mcb *next;
};

static struct dos_psp shell_psp;
/* cur_psp declared above; initialized in dos_init_psp() */
static int mem_ready;
static struct mcb *mem_head;
static int last_exit_code;

static char *mem_start(void)
{
    /* shell stack occupies 32 KiB above _end (see crt0.s) */
    return (char *)(((unsigned long)&_end + 0x8000UL + 0x1FFFUL) & ~0x1FFFUL);
}

static void mem_init(void)
{
    unsigned long end;
    if (mem_ready)
        return;
    mem_ready = 1;
    end = SRAM_RAM_END;
    if (end < 0x100000UL || end > MAX_RAM_END ||
        end < (unsigned long)mem_start() + 16)
        return;
    /* Allocate the shell's own block first (64 KiB, stack at
     * its end; see crt0.s), like COMMAND.X under Human68k.
     * Child processes use the free memory after it. */
    mem_head = (struct mcb *)mem_start();
    mem_head->prev = NULL;
    mem_head->parent = &shell_psp;
    mem_head->block_end = mem_start() + 0x10000;
    mem_head->next = (struct mcb *)mem_head->block_end;
    mem_head->next->prev = mem_head;
    mem_head->next->parent = NULL;
    mem_head->next->block_end = (void *)end;
    mem_head->next->next = NULL;
}

/* allocate a block with at least `size` usable bytes for owner;
 * returns MCB or NULL.  size < 0: return largest free usable size
 * encoded as a pointer-sized integer via *out_size instead. */
static struct mcb *mem_alloc(unsigned long size, void *owner)
{
    struct mcb *m, *best = NULL;
    unsigned long need = ((size + 15) & ~15UL) + 16;

    mem_init();
    for (m = mem_head; m; m = m->next) {
        unsigned long avail;
        if ((char *)m->block_end <= (char *)m)
            continue;    /* corrupted MCB */
        avail = (char *)m->block_end - (char *)m;
        if (!m->parent && avail >= need &&
            (!best || avail < (unsigned long)((char *)best->block_end - (char *)best)))
            best = m;
    }
    if (!best)
        return NULL;
    if ((unsigned long)((char *)best->block_end - (char *)best) > need + 32) {
        struct mcb *rest = (struct mcb *)((char *)best + need);
        rest->prev = best;
        rest->parent = NULL;
        rest->block_end = best->block_end;
        rest->next = best->next;
        if (rest->next)
            rest->next->prev = rest;
        best->next = rest;
        best->block_end = rest;
    }
    best->parent = owner;
    return best;
}

static unsigned long mem_largest_free(void)
{
    struct mcb *m;
    unsigned long best = 0;
    mem_init();
    for (m = mem_head; m; m = m->next) {
        if (!m->parent && (char *)m->block_end > (char *)m + 16) {
            unsigned long avail =
                (char *)m->block_end - (char *)m - 16;
            if (avail > best)
                best = avail;
        }
    }
    return best;
}

/* Give a process the largest contiguous free block.  Keep the size
 * check here so an image cannot overlap its own stack. */
/* total/free/largest-free usable bytes for the MEMFREE command */
void dos_mem_info(unsigned long *total, unsigned long *free_bytes,
                  unsigned long *largest)
{
    struct mcb *m;
    mem_init();
    *total = *free_bytes = *largest = 0;
    for (m = mem_head; m; m = m->next) {
        unsigned long usable =
            (unsigned long)((char *)m->block_end - (char *)m - 16);
        *total += usable;
        if (!m->parent) {
            *free_bytes += usable;
            if (usable > *largest)
                *largest = usable;
        }
    }
}

static struct mcb *mem_alloc_largest(unsigned long minimum, void *owner)
{
    struct mcb *m, *best = NULL;
    unsigned long largest = 0;

    mem_init();
    for (m = mem_head; m; m = m->next) {
        unsigned long size;
        if ((char *)m->block_end <= (char *)m)
            continue;    /* corrupted MCB: size would underflow */
        size = (char *)m->block_end - (char *)m;
        if (!m->parent && size >= minimum && size > largest) {
            best = m;
            largest = size;
        }
    }
    if (best)
        best->parent = owner;
    return best;
}

static void mem_coalesce(struct mcb *m)
{
    if (m->next && !m->next->parent &&
        (char *)m->block_end == (char *)m->next) {
        m->block_end = m->next->block_end;
        m->next = m->next->next;
        if (m->next)
            m->next->prev = m;
    }
    if (m->prev && !m->prev->parent &&
        (char *)m->prev->block_end == (char *)m) {
        m->prev->block_end = m->block_end;
        m->prev->next = m->next;
        if (m->next)
            m->next->prev = m->prev;
    }
}

/* find MCB for a usable-area pointer, or NULL */
static struct mcb *mem_find(void *ptr)
{
    struct mcb *m;
    mem_init();
    for (m = mem_head; m; m = m->next)
        if ((char *)m + 16 == (char *)ptr)
            return m;
    return NULL;
}

static int mem_free(void *ptr)
{
    struct mcb *m = mem_find(ptr);
    if (!m || !m->parent)
        return DOS_ERR_INVALID_FN;
    m->parent = NULL;
    mem_coalesce(m);
    return 0;
}

static int mem_setblock(void *ptr, unsigned long size)
{
    struct mcb *m = mem_find(ptr);
    unsigned long need = ((size + 15) & ~15UL) + 16;
    unsigned long cur;

    if (!m)
        return DOS_ERR_INVALID_FN;
    cur = (char *)m->block_end - (char *)m;
    if (need <= cur) {
        if (cur > need + 32) {
            struct mcb *rest = (struct mcb *)((char *)m + need);
            rest->prev = m;
            rest->parent = NULL;
            rest->block_end = m->block_end;
            rest->next = m->next;
            if (rest->next)
                rest->next->prev = rest;
            m->next = rest;
            m->block_end = rest;
            mem_coalesce(rest);
        }
        return 0;
    }
    /* grow into adjacent free block */
    if (m->next && !m->next->parent &&
        (char *)m->block_end == (char *)m->next &&
        (char *)m->next->block_end - (char *)m >= (long)need) {
        void *end = m->next->block_end;
        struct mcb *next = m->next->next;
        m->block_end = end;
        m->next = next;
        if (next)
            next->prev = m;
        /* shrink back to exact need, releasing the tail */
        return mem_setblock(ptr, size);
    }
    /* Cannot grow to the requested size: Human68k grows the
     * block as far as possible and returns $81xxxxxx, where
     * xxxxxx is the maximum usable size (programs pass
     * $FFFFFF to claim all remaining RAM, then retry with
     * the returned size). */
    if (m->next && !m->next->parent &&
        (char *)m->block_end == (char *)m->next) {
        m->block_end = m->next->block_end;
        m->next = m->next->next;
        if (m->next)
            m->next->prev = m;
    }
    return (int)(0x81000000UL |
                 ((char *)m->block_end - (char *)m - 16));
}

static void mem_free_owner(void *owner)
{
    struct mcb *m;
    mem_init();
    for (m = mem_head; m; ) {
        struct mcb *next = m->next;
        if (m->parent == owner) {
            m->parent = NULL;
            mem_coalesce(m);
        }
        m = next;
    }
}

/* ---------- program loading (_EXEC) ---------- */

struct xheader {
    char magic[2];            /* "HU" */
    unsigned short reserved;
    unsigned long base;        /* base address */
    unsigned long entry;        /* entry offset from base */
    unsigned long text_size;
    unsigned long data_size;
    unsigned long bss_size;
    unsigned long reloc_size;
    unsigned long sym_size;
};

static unsigned long get_be32(const unsigned char *p)
{
    return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) |
           ((unsigned long)p[2] << 8) | p[3];
}

/* loaded-but-not-executed program (_LOAD), for _EXECONLY */
#define MAX_LOADED    4
static struct {
    struct mcb *mcb;
    void *entry;
    void *a1;            /* program end (BSS end) */
    void *prog;          /* program image start (entry A4) */
    char *env;
    struct dos_comline *comline;
} loaded[MAX_LOADED];

struct exec_ctx {
    long regs[11];            /* d2-d7, a2-a6 */
    void *sp;
    void *pc;
    void *usp;                /* parent USP, restored on exit */
};

int exec_enter(struct exec_ctx *ctx, void *entry, void *usp, void *ssp,
           void *a0, void *a1, void *a2, void *a3, void *a4);
void exec_exit(struct exec_ctx *ctx, int code);
int bus_err_copy(void *dst, const void *src, int size);

#define MAX_EXEC_DEPTH    4
static struct {
    struct exec_ctx ctx;
    struct dos_psp *child_psp;
    struct dos_psp *saved_psp;
    unsigned long vectors[256];
    int keeppr;            /* child exited via _KEEPPR: stay resident */
    int keeppr_child;      /* a nested child stayed resident */
    unsigned long keeppr_size;
    int slot;
} exec_stack[MAX_EXEC_DEPTH];
static int exec_depth;

/* read exactly len bytes from fil at current position */
static int read_exact(FIL *fil, void *buf, unsigned long len)
{
    unsigned char *p = buf;
    while (len > 0) {
        UINT br;
        unsigned long chunk = len > 8192 ? 8192 : len;
        if (f_read(fil, p, (UINT)chunk, &br) != FR_OK || br == 0)
            return -1;
        p += br;
        len -= br;
    }
    return 0;
}

/* load an .X file into a fresh memory block; on success returns
 * slot index in loaded[] or negative DOS error.  If loadaddr is
 * non-NULL (mode 3), load there instead without PSP/block. */
static int load_program(const char *file,
            const struct dos_comline *cmdline,
            const char *envptr,
            void *loadaddr, unsigned long limit)
{
    FIL fil;
    unsigned char hdrbuf[64];
    struct xheader hdr;
    unsigned long image_size, minimum_size, env_len = 0;
    struct mcb *mcb = NULL;
    struct mcb *cm = NULL, *em = NULL;
    struct dos_psp *psp = NULL;
    const char *env_src = envptr;
    static const char default_env[] = "PATH=A:\\\0\0";
    char *prog, *bss_end;
    int slot = -1, i, err, is_r = 0;
    FRESULT r;

    err = ensure_mounted_path(file);
    if (err)
        return err;
    r = f_open(&fil, norm_path(file), FA_READ);
    if (r != FR_OK)
        return dos_err(r);
    if (read_exact(&fil, hdrbuf, 64) < 0 ||
        hdrbuf[0] != 'H' || hdrbuf[1] != 'U') {
        /* .R: relative-address executable, no header; the
         * whole file is the image and entry is at offset 0. */
        const char *dot = file;
        const char *p;
        for (p = file; *p; p++)
            if (*p == '.')
                dot = p;
        if (!(dot[0] == '.' && (dot[1] == 'R' || dot[1] == 'r') &&
              dot[2] == 0)) {
            f_close(&fil);
            return DOS_ERR_INVALID_FN;    /* not an .X/.R file */
        }
        is_r = 1;
        memset(&hdr, 0, sizeof hdr);
        hdr.text_size = (unsigned long)f_size(&fil);
        if (f_lseek(&fil, 64) != FR_OK) {
            f_close(&fil);
            return DOS_ERR_DRIVE_NOT_READY;
        }
        /* fall through with hdr zeroed except text_size;
         * the 64 header bytes are part of the image and are
         * copied after the main read below */
        image_size = hdr.text_size;
        goto have_header;
    }
    hdr.base = get_be32(hdrbuf + 4);
    hdr.entry = get_be32(hdrbuf + 8);
    hdr.text_size = get_be32(hdrbuf + 12);
    hdr.data_size = get_be32(hdrbuf + 16);
    hdr.bss_size = get_be32(hdrbuf + 20);
    hdr.reloc_size = get_be32(hdrbuf + 24);
    hdr.sym_size = get_be32(hdrbuf + 28);
    if (hdr.text_size > MAX_RAM_END ||
        hdr.data_size > MAX_RAM_END - hdr.text_size) {
        f_close(&fil);
        return DOS_ERR_INVALID_FN;
    }
    image_size = hdr.text_size + hdr.data_size;
    if (hdr.bss_size > MAX_RAM_END - image_size ||
        hdr.entry >= image_size) {
        f_close(&fil);
        return DOS_ERR_INVALID_FN;
    }
have_header:

    if (loadaddr) {
        prog = loadaddr;
        if (limit && image_size + hdr.bss_size > limit) {
            f_close(&fil);
            return DOS_ERR_DENIED;
        }
    } else {
        for (i = 0; i < MAX_LOADED; i++)
            if (!loaded[i].mcb) {
                slot = i;
                break;
            }
        if (slot < 0) {
            f_close(&fil);
            return DOS_ERR_TOO_MANY;
        }
        /* Reserve these first; the program receives the largest
         * remaining contiguous block, including its stack and heap. */
        if (!env_src)
            env_src = default_env;
        while (env_len < 4096 &&
               !(env_src[env_len] == 0 && env_src[env_len + 1] == 0))
            env_len++;
        env_len += 2;
        cm = mem_alloc(256, (void *)-1);
        em = mem_alloc(env_len, (void *)-1);
        if (!cm || !em) {
            if (cm)
                mem_free((char *)cm + 16);
            if (em)
                mem_free((char *)em + 16);
            f_close(&fil);
            return DOS_ERR_DENIED;
        }
        /* MCB+PSP (256), image, BSS, and at least 16 KiB for stacks. */
        minimum_size = 256 + image_size + hdr.bss_size + 0x10000;
        mcb = mem_alloc_largest(minimum_size, (void *)-1);
        if (!mcb) {
            mem_free((char *)cm + 16);
            mem_free((char *)em + 16);
            f_close(&fil);
            return DOS_ERR_DENIED;    /* out of memory */
        }
        psp = (struct dos_psp *)((char *)mcb + 16);
        mcb->parent = psp;
        cm->parent = psp;
        em->parent = psp;
        loaded[slot].comline =
            (struct dos_comline *)((char *)cm + 16);
        if (cmdline)
            memcpy(loaded[slot].comline, cmdline, 256);
        else
            memset(loaded[slot].comline, 0, 256);
        loaded[slot].env = (char *)em + 16;
        memcpy(loaded[slot].env, env_src, env_len);
        prog = (char *)mcb + 256;
    }

    if (is_r) {
        /* .R: first 64 bytes already in hdrbuf */
        memcpy(prog, hdrbuf, image_size < 64 ? image_size : 64);
        if (image_size > 64 &&
            read_exact(&fil, prog + 64, image_size - 64) < 0)
            goto read_fail;
    } else if (read_exact(&fil, prog, image_size) < 0) {
    read_fail:
        f_close(&fil);
        if (mcb) {
            mem_free(psp);
            mem_free((char *)cm + 16);
            mem_free((char *)em + 16);
        }
        return DOS_ERR_DRIVE_NOT_READY;
    }
    bss_end = prog + image_size + hdr.bss_size;
    memset(prog + image_size, 0, hdr.bss_size);

    /* relocation: word deltas, 1 = long delta follows */
    {
        unsigned long addr = (unsigned long)prog;
        unsigned long left = hdr.reloc_size;
        long delta_base = (long)prog - (long)hdr.base;
        unsigned char buf[1024];
        unsigned long pos = 0, avail = 0;
        int fail = 0;

        while (left > 0 && !fail) {
            unsigned long w, delta;
            int k;
            /* read one word (streaming) */
            w = 0;
            for (k = 0; k < 2; k++) {
                if (pos >= avail) {
                    UINT br;
                    unsigned long chunk =
                        left > sizeof buf ?
                        sizeof buf : left;
                    if (f_read(&fil, buf, (UINT)chunk,
                           &br) != FR_OK || br == 0) {
                        fail = 1;
                        break;
                    }
                    avail = br;
                    pos = 0;
                }
                w = (w << 8) | buf[pos++];
                left--;
            }
            if (fail)
                break;
            if (w == 1) {
                delta = 0;
                for (k = 0; k < 4; k++) {
                    if (pos >= avail) {
                        UINT br;
                        unsigned long chunk =
                            left > sizeof buf ?
                            sizeof buf : left;
                        if (f_read(&fil, buf,
                               (UINT)chunk, &br) !=
                            FR_OK || br == 0) {
                            fail = 1;
                            break;
                        }
                        avail = br;
                        pos = 0;
                    }
                    delta = (delta << 8) | buf[pos++];
                    left--;
                }
                if (fail)
                    break;
            } else
                delta = w;
            addr += delta;
            if ((addr & 1) || addr < (unsigned long)prog ||
                addr + 4 > (unsigned long)prog + image_size) {
                fail = 1;    /* corrupt relocation table */
                break;
            }
            *(unsigned long *)addr += delta_base;
        }
        if (fail) {
            f_close(&fil);
            if (mcb) {
                mem_free(psp);
                mem_free((char *)cm + 16);
                mem_free((char *)em + 16);
            }
            return DOS_ERR_DRIVE_NOT_READY;
        }
    }
    f_close(&fil);

    if (loadaddr)
        return (int)(prog + hdr.entry);

    /* PSP setup */
    memset(psp, 0, sizeof *psp);
    psp->env = loaded[slot].env;
    psp->comline = loaded[slot].comline;
    for (i = 0; i < 12; i++)
        psp->handle[i] = i < 5 ? (unsigned char)i : 0xFF;
    psp->bss = prog + image_size;
    /* The child starts on the shell's user stack (bottom of
     * the shell block allocated in mem_init), like a process
     * launched from COMMAND.X.  Most programs then set up
     * their own user stack inside their block; small ones
     * simply keep using the shell's, which stays reserved.
     * A stack at the end of free RAM would sit in memory the
     * program frees with _SETBLOCK and later allocations
     * would overwrite it. */
    /* Human68k sets heap to the BSS start and stack to the
     * BSS end (verified against 3.02 with a 64 KiB BSS);
     * crt0 code copies argv strings to the stack field
     * address and places its heap after them, so pointing
     * it at the block end faults when the block reaches the
     * end of RAM, and pointing it at the BSS start puts the
     * stack inside a large BSS. */
    psp->heap = psp->bss;
    psp->stack = prog + image_size + hdr.bss_size;
    psp->usp = mem_start() + 0x10000;
    psp->ssp = (void *)0x6800;    /* parent's supervisor stack */
    psp->sr = 0;
    /* PSP exe_path is the absolute path in Human68k; programs
     * parse the drive letter and directory out of it. */
    if (file[0] && file[1] == ':') {
        strncpy(psp->exe_path, file, sizeof psp->exe_path - 1);
    } else {
        char cwd[128];
        if (f_getcwd(cwd, sizeof cwd) != FR_OK)
            strcpy(cwd, "A:/");
        {
            size_t n = strlen(cwd);
            if (n > sizeof psp->exe_path - 1)
                n = sizeof psp->exe_path - 1;
            memcpy(psp->exe_path, cwd, n);
            psp->exe_path[n] = 0;
            if (n > 0 && psp->exe_path[n - 1] != '/' &&
                n < sizeof psp->exe_path - 1) {
                psp->exe_path[n++] = '/';
                psp->exe_path[n] = 0;
            }
            strncat(psp->exe_path, file,
                    sizeof psp->exe_path - 1 - strlen(psp->exe_path));
        }
    }
    {
        char *p, *slash = 0;
        for (p = psp->exe_path; *p; p++) {
            if (*p == '/')
                *p = '\\';
            if (*p == '\\')
                slash = p;
        }
        /* exe_path holds the directory part only; the file
         * name is in exe_name. */
        if (slash)
            slash[1] = 0;
    }
    {
        const char *base = file;
        const char *p;
        for (p = file; *p; p++)
            if (*p == '/' || *p == '\\' || *p == ':')
                base = p + 1;
        strncpy(psp->exe_name, base, sizeof psp->exe_name - 1);
    }

    loaded[slot].mcb = mcb;
    loaded[slot].entry = prog + hdr.entry;
    loaded[slot].a1 = bss_end;
    loaded[slot].prog = prog;
    return slot;
}

/* run a loaded program; returns its exit code */
static int run_loaded(int slot)
{
    struct mcb *mcb = loaded[slot].mcb;
    struct dos_psp *psp = (struct dos_psp *)((char *)mcb + 16);
    int depth = exec_depth;
    int code, i;

    if (depth >= MAX_EXEC_DEPTH)
        return DOS_ERR_TOO_MANY;
    exec_stack[depth].child_psp = psp;
    exec_stack[depth].saved_psp = cur_psp;
    exec_stack[depth].slot = slot;
    memcpy(exec_stack[depth].vectors, (void *)0, 256 * 4);
    cur_psp = psp;
    exec_depth = depth + 1;

    /* The child keeps using the parent's supervisor stack
     * (below $6800); run_loaded's locals may be overwritten
     * by the child's DOS calls, so state lives in
     * exec_stack and depth/slot are recomputed on return. */
    code = exec_enter(&exec_stack[depth].ctx, loaded[slot].entry,
          psp->usp, 0,
          mcb, loaded[slot].a1,
          loaded[slot].comline, loaded[slot].env,
          loaded[slot].prog);
    depth = exec_depth - 1;
    slot = exec_stack[depth].slot;

    psp = exec_stack[depth].child_psp;
    mcb = (struct mcb *)((char *)psp - 16);

    /* child exited via _EXIT/_EXIT2/_KEEPPR (cleanup done there);
     * restore vectors and current PSP here, unless the child
     * stayed resident with _KEEPPR (its vectors and program
     * block must remain). */
    /* Human68k does not restore interrupt vectors on process
     * exit: a loader may EXEC a resident driver, install API
     * vectors pointing into it, and then exit itself. */
    cur_psp = exec_stack[depth].saved_psp;
    exec_depth = depth;
    last_exit_code = code;
    loaded[slot].mcb = NULL;
    /* _EXEC mode 1 (load only) + mode 4 (exec only) leaves the
     * mode-1 slot pointing at the same MCB; clear it too or the
     * loaded[] table fills up after a few resident drivers. */
    for (i = 0; i < MAX_LOADED; i++)
        if (loaded[i].mcb == mcb)
            loaded[i].mcb = NULL;
    for (i = 0; i < MAX_HANDLES; i++)
        if (handles[i].used && handles[i].owner == psp) {
            f_close(&handles[i].fil);
            handles[i].used = 0;
        }
    /* A search left open at exit (FILES without NFILES to
     * exhaustion) must not leak its slot. */
    for (i = 0; i < MAX_SEARCHES; i++)
        if (searches[i].used && searches[i].owner == psp) {
            f_closedir(&searches[i].dj);
            searches[i].used = 0;
        }
    if (exec_stack[depth].keeppr) {
        /* shrink the program block to the resident size and keep
         * it allocated; free the child's other blocks (env etc.) */
        struct mcb *mm;
        /* _KEEPPR size is measured from the program image start
         * (MCB+256); mem_setblock measures from the PSP (MCB+16). */
        mem_setblock(psp, exec_stack[depth].keeppr_size + 240);
        /* The resident block must survive the parent process
         * exiting too (a loader may EXEC a driver that stays
         * resident, then exit itself): reparent it to the shell
         * and tell the parent level not to restore vectors. */
        mcb->parent = &shell_psp;
        if (depth > 0)
            exec_stack[depth - 1].keeppr_child = 1;
        exec_stack[depth].keeppr_child = 0;
        for (mm = mem_head; mm; mm = mm->next)
            if (mm->parent == psp && mm != mcb) {
                if ((char *)mm + 16 == psp->env) {
                    mm->parent = NULL;    /* environment block */
                    mem_coalesce(mm);
                } else
                    /* Blocks the resident program allocated (e.g.
                     * a music driver's MML buffer) stay allocated. */
                    mm->parent = &shell_psp;
            }
        exec_stack[depth].keeppr = 0;
    } else {
        mem_free_owner(psp);
    }
    return code;
}

/* _EXIT/_EXIT2 from a child: clean up and resume the parent */
static void child_exit(int code)
{
    int depth = exec_depth - 1;
    struct dos_psp *psp = exec_stack[depth].child_psp;
    int i;

    for (i = 0; i < MAX_HANDLES; i++)
        if (handles[i].used && handles[i].owner == psp) {
            f_close(&handles[i].fil);
            handles[i].used = 0;
        }
    /* Note: vectors/PSP/memory are restored by run_loaded()
     * after exec_exit resumes it, on the parent's stack. */
    exec_exit(&exec_stack[depth].ctx, code);
    for (;;)
        ;
}

static int dos_exec(int mode, const void *arg1, const void *arg2,
            const void *arg3)
{
    int slot;

    switch (mode) {
    case 0:        /* _LOADEXEC: load and execute */
        slot = load_program(arg1, arg2, arg3, NULL, 0);
        if (slot < 0)
            return slot;
        return run_loaded(slot);
    case 1:        /* _LOAD: load only, return MCB address */
        slot = load_program(arg1, arg2, arg3, NULL, 0);
        if (slot < 0)
            return slot;
        return (int)loaded[slot].mcb;
    case 2: {    /* _PATHCHK: check the file can be found */
        char path[176];
        FILINFO fno;
        if (ensure_mounted_path(arg1) == 0 &&
            f_stat(norm_path(arg1), &fno) == FR_OK)
            return 0;
        strncpy(path, arg1, sizeof path - 5);
        path[sizeof path - 5] = 0;
        strcat(path, ".X");
        if (ensure_mounted_path(path) == 0 &&
            f_stat(norm_path(path), &fno) == FR_OK)
            return 0;
        return DOS_ERR_NO_FILE;
    }
    case 3:        /* _LOADONLY: load at specified address */
        return load_program(arg1, NULL, NULL,
                    (void *)arg2, (unsigned long)arg3);
    case 4: {    /* _EXECONLY: execute a loaded program */
        int i;
        for (i = 0; i < MAX_LOADED; i++)
            if (loaded[i].mcb &&
                (void *)loaded[i].mcb == arg1)
                return run_loaded(i);
        return DOS_ERR_INVALID_FN;
    }
    default:
        return DOS_ERR_INVALID_FN;
    }
}

/* ---------- dispatch ---------- */

/* argument accessors: first argument at lowest address */
#define ARG_W(off)    (*(const short *)((const char *)args + (off)))
#define ARG_L(off)    (*(const long *)((const char *)args + (off)))
#define ARG_P(off)    ((void *)ARG_L(off))


/* ---- FEFUNC ($FExx): FLOAT2-equivalent floating point package ----
 * Register interface: d0-d7 in regs[0..7], a0-a6 in regs[8..14].
 * Result in d0 (and d1 for double), condition codes in frame SR.
 * Implemented: integer mul/div/mod, rand/srand/randomize,
 * string<->integer conversions, int/float/double conversions and
 * double arithmetic/comparison.  Others return -1 with C set. */
static unsigned short rand_table[55];
static int rand_ptr = -1;
static unsigned long rnd_table[55];
static int rnd_ptr = -1;

static void rand_shuffle(void)
{
    int i;
    for (i = 0; i < 24; i++)
        rand_table[i] -= rand_table[i + 31];
}
static void rand_init(int t)
{
    int i;
    for (i = 0; i < 55; i++) {
        t = (short)t * 15625 + 1;
        rand_table[i] = (unsigned short)t;
    }
    rand_ptr = 54;
    rand_shuffle();
}
static void rnd_shuffle(void)
{
    int i;
    for (i = 0; i < 24; i++)
        rnd_table[i] -= rnd_table[i + 31];
    for (i = 24; i < 55; i++)
        rnd_table[i] -= rnd_table[i - 24];
}
static void rnd_init(int t)
{
    int i;
    for (i = 0; i < 55; i++) {
        t = (short)t * 15625 + 1;
        rnd_table[i] = ((unsigned long)t << 16) | (unsigned short)t;
    }
    rnd_ptr = 54;
    rnd_shuffle();
    rnd_shuffle();
    rnd_shuffle();
}

#define CCR_C 0x01
#define CCR_V 0x02
#define CCR_Z 0x04
#define CCR_N 0x08

static double fe_sin(double x)
{
    double term, sum;
    int i;
    while (x > 3.14159265358979323846) x -= 2 * 3.14159265358979323846;
    while (x < -3.14159265358979323846) x += 2 * 3.14159265358979323846;
    term = x; sum = x;
    for (i = 1; i < 12; i++) {
        term *= -x * x / ((2 * i) * (2 * i + 1));
        sum += term;
    }
    return sum;
}
static double fe_cos(double x)
{
    double term = 1, sum = 1;
    int i;
    while (x > 3.14159265358979323846) x -= 2 * 3.14159265358979323846;
    while (x < -3.14159265358979323846) x += 2 * 3.14159265358979323846;
    for (i = 1; i < 12; i++) {
        term *= -x * x / ((2 * i - 1) * (2 * i));
        sum += term;
    }
    return sum;
}
static double fe_atan(double x)
{
    double term, sum;
    int i, inv = 0;
    if (x > 1) { x = 1 / x; inv = 1; }
    else if (x < -1) { x = 1 / x; inv = -1; }
    term = x; sum = x;
    for (i = 1; i < 40; i++) {
        term *= -x * x;
        sum += term / (2 * i + 1);
    }
    if (inv > 0) sum = 3.14159265358979323846 / 2 - sum;
    else if (inv < 0) sum = -3.14159265358979323846 / 2 - sum;
    return sum;
}
static double fe_log(double x)
{
    double y, term, sum;
    int i, e = 0;
    if (x <= 0) return 0;
    while (x > 1.5) { x /= 2; e++; }
    while (x < 0.75) { x *= 2; e--; }
    y = (x - 1) / (x + 1);
    term = y; sum = y;
    for (i = 1; i < 30; i++) {
        term *= y * y;
        sum += term / (2 * i + 1);
    }
    return 2 * sum + e * 0.69314718055994530942;
}
static double fe_exp(double x)
{
    double term = 1, sum = 1;
    int i, e = 0;
    while (x > 0.5) { x -= 0.69314718055994530942; e++; }
    while (x < -0.5) { x += 0.69314718055994530942; e--; }
    for (i = 1; i < 20; i++) {
        term *= x / i;
        sum += term;
    }
    while (e > 0) { sum *= 2; e--; }
    while (e < 0) { sum /= 2; e++; }
    return sum;
}

/* String <-> double helpers for __VAL/__STOD/__DTOS/__ECVT/__FCVT/__GCVT/__USING */
static const char *fe_parse_double(const char *p, double *out,
                                   int *intflag, long *intval, int *err)
{
    int neg = 0, any = 0, isint = 1, exp10 = 0, eneg = 0;
    double v = 0, scale = 1;
    unsigned long iv = 0;
    int iovf = 0;
    *err = 0; *intflag = 0; *intval = 0;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); p++; }
    for (; *p >= '0' && *p <= '9'; p++) {
        any = 1;
        v = v * 10 + (*p - '0');
        if (iv > (0xFFFFFFFFUL - 9) / 10) iovf = 1;
        iv = iv * 10 + (*p - '0');
    }
    if (*p == '.') {
        isint = 0;
        for (p++; *p >= '0' && *p <= '9'; p++) {
            any = 1;
            scale /= 10;
            v += (*p - '0') * scale;
        }
    }
    if (!any) { *err = 1; *out = 0; return p; }
    if (*p == 'E' || *p == 'e' || *p == 'D' || *p == 'd') {
        const char *q = p + 1;
        int eany = 0;
        if (*q == '+' || *q == '-') { eneg = (*q == '-'); q++; }
        for (; *q >= '0' && *q <= '9'; q++) {
            eany = 1;
            if (exp10 < 10000) exp10 = exp10 * 10 + (*q - '0');
        }
        if (eany) { isint = 0; p = q; }
    }
    if (eneg) exp10 = -exp10;
    while (exp10 > 0) { v *= 10; exp10--; }
    while (exp10 < 0) { v /= 10; exp10++; }
    if (neg) v = -v;
    *out = v;
    if (isint && !iovf &&
        iv <= (neg ? 0x80000000UL : 0x7FFFFFFFUL)) {
        *intflag = -1;
        *intval = neg ? -(long)iv : (long)iv;
    }
    return p;
}

/* Format |v| as ndig significant digits (no sign, no point).
   Returns decimal point position (digits before point), sign in *sign.
   Digits written to buf (NUL terminated), trailing zeros kept. */
static int fe_digits(double v, int ndig, char *buf, int *sign)
{
    int exp10 = 0, i;
    *sign = 0;
    if (v < 0) { *sign = 1; v = -v; }
    if (v == 0) {
        for (i = 0; i < ndig; i++) buf[i] = '0';
        buf[ndig] = 0;
        return 0;
    }
    while (v >= 10) { v /= 10; exp10++; }
    while (v < 1) { v *= 10; exp10--; }
    /* v in [1,10), point position = exp10+1 */
    for (i = 0; i < ndig; i++) {
        int d = (int)v;
        if (d > 9) d = 9;
        buf[i] = '0' + d;
        v = (v - d) * 10;
    }
    buf[ndig] = 0;
    /* round on next digit */
    if ((int)v >= 5) {
        i = ndig - 1;
        while (i >= 0 && buf[i] == '9') { buf[i] = '0'; i--; }
        if (i < 0) { buf[0] = '1'; exp10++; }
        else buf[i]++;
    }
    return exp10 + 1;
}

static int fefunc(int fn, unsigned long *regs, unsigned short *frame,
                  const void *args)
{
    long x = (long)regs[0], y = (long)regs[1];
    unsigned long ux = regs[0], uy = regs[1];
    int ccr = 0;
    union { double d; unsigned long long u; } du;
    double xd, yd, zd;

    switch (fn) {
    case 0x00: {    /* __LMUL */
        long long z = (long long)x * y;
        regs[0] = (unsigned long)z;
        if (z != (long)z) ccr = CCR_V | CCR_C;
        break;
    }
    case 0x01:    /* __LDIV */
        if (y == 0) ccr = CCR_Z | CCR_C;
        else if (x == -2147483647L - 1 && y == -1) {
            regs[0] = 0x7FFFFFFF; ccr = CCR_V | CCR_C;
        } else regs[0] = (unsigned long)(x / y);
        break;
    case 0x02:    /* __LMOD */
        if (y == 0) ccr = CCR_Z | CCR_C;
        else regs[0] = (unsigned long)(x % y);
        break;
    case 0x04: {    /* __UMUL */
        unsigned long long z = (unsigned long long)ux * uy;
        regs[0] = (unsigned long)z;
        if (z >> 32) ccr = CCR_V | CCR_C;
        break;
    }
    case 0x05:    /* __UDIV */
        if (uy == 0) ccr = CCR_Z | CCR_C;
        else regs[0] = ux / uy;
        break;
    case 0x06:    /* __UMOD */
        if (uy == 0) ccr = CCR_Z | CCR_C;
        else regs[0] = ux % uy;
        break;
    case 0x0C:    /* __RANDOMIZE */
        rnd_init((int)regs[0]);
        regs[0] = 0;
        break;
    case 0x0D:    /* __SRAND */
        rand_init((int)regs[0]);
        regs[0] = 0;
        break;
    case 0x0E:    /* __RAND */
        if (rand_ptr < 0) rand_init(51);
        if (rand_ptr == 54) { rand_shuffle(); rand_ptr = 0; }
        else rand_ptr++;
        regs[0] = rand_table[rand_ptr] & 0x7FFF;
        break;
    case 0x40:    /* __RND (double 0<=x<1) */
        if (rnd_ptr < 0) rnd_init(111);
        if (rnd_ptr == 54) { rnd_shuffle(); rnd_ptr = 0; }
        else rnd_ptr++;
        du.d = (double)(rnd_table[rnd_ptr] >> 8) / 16777216.0;
        regs[0] = (unsigned long)(du.u >> 32);
        regs[1] = (unsigned long)du.u;
        break;
    case 0x10: case 0x12: case 0x14: case 0x16: {
        /* __STOL/__STOH/__STOO/__STOB: string -> int */
        const char *p = (const char *)regs[8];
        int base = fn == 0x10 ? 10 : fn == 0x12 ? 16 :
                   fn == 0x14 ? 8 : 2;
        unsigned long v = 0;
        int any = 0, ovf = 0;
        if (fn == 0x10 && (*p == '+' || *p == '-')) p++;
        for (;; p++) {
            int c = *p, digit;
            if (c >= '0' && c <= '9') digit = c - '0';
            else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
            else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
            else break;
            if (digit >= base) break;
            any = 1;
            if (v > (0xFFFFFFFFUL - digit) / (unsigned)base) ovf = 1;
            v = v * base + digit;
        }
        regs[8] = (unsigned long)p;
        if (!any) ccr = CCR_N | CCR_C;
        else if (ovf) ccr = CCR_V | CCR_C;
        else regs[0] = v;
        break;
    }
    case 0x11: case 0x13: case 0x15: case 0x17: {
        /* __LTOS/__HTOS/__OTOS/__BTOS: int -> string */
        char *p = (char *)regs[8];
        int base = fn == 0x11 ? 10 : fn == 0x13 ? 16 :
                   fn == 0x15 ? 8 : 2;
        char tmp[33];
        int i = 0;
        unsigned long v = ux;
        do {
            int digit = v % base;
            tmp[i++] = digit < 10 ? '0' + digit : 'A' + digit - 10;
            v /= base;
        } while (v);
        while (i > 0) *p++ = tmp[--i];
        *p = 0;
        regs[8] = (unsigned long)p;
        break;
    }
    case 0x1A:    /* __LTOD */
        du.d = (double)x;
        regs[0] = (unsigned long)(du.u >> 32);
        regs[1] = (unsigned long)du.u;
        break;
    case 0x1B:    /* __DTOL */
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        regs[0] = (unsigned long)(long)du.d;
        break;
    case 0x1C: {  /* __LTOF */
        union { float f; unsigned long u; } fu;
        fu.f = (float)x;
        regs[0] = fu.u;
        break;
    }
    case 0x1D: {  /* __FTOL */
        union { float f; unsigned long u; } fu;
        fu.u = regs[0];
        regs[0] = (unsigned long)(long)fu.f;
        break;
    }
    case 0x1E: {  /* __FTOD */
        union { float f; unsigned long u; } fu;
        fu.u = regs[0];
        du.d = (double)fu.f;
        regs[0] = (unsigned long)(du.u >> 32);
        regs[1] = (unsigned long)du.u;
        break;
    }
    case 0x1F: {  /* __DTOF */
        union { float f; unsigned long u; } fu;
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        fu.f = (float)du.d;
        regs[0] = fu.u;
        break;
    }
    case 0x20: case 0x22: {    /* __VAL / __STOD */
        const char *p = (const char *)regs[8];
        int intflag, err, base = 0;
        long intval;
        double v;
        if (fn == 0x20 && p[0] == '&' &&
            (p[1] == 'H' || p[1] == 'h' || p[1] == 'O' || p[1] == 'o' ||
             p[1] == 'B' || p[1] == 'b')) {
            base = (p[1] | 0x20) == 'h' ? 16 : (p[1] | 0x20) == 'o' ? 8 : 2;
            p += 2;
            {
                unsigned long uv = 0;
                int any = 0;
                for (;; p++) {
                    int c = *p, digit;
                    if (c >= '0' && c <= '9') digit = c - '0';
                    else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
                    else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
                    else break;
                    if (digit >= base) break;
                    any = 1;
                    uv = uv * base + digit;
                }
                if (!any) { ccr = CCR_N | CCR_C; break; }
                v = (double)uv;
                regs[2] = 0;
                regs[3] = 0;
            }
        } else {
            p = fe_parse_double(p, &v, &intflag, &intval, &err);
            if (err) { ccr = CCR_N | CCR_C; break; }
            regs[2] = (unsigned long)(long)(short)intflag;
            regs[3] = (unsigned long)intval;
        }
        du.d = v;
        regs[0] = (unsigned long)(du.u >> 32);
        regs[1] = (unsigned long)du.u;
        regs[8] = (unsigned long)p;
        break;
    }
    case 0x23: {    /* __DTOS */
        char *p = (char *)regs[8];
        char dig[20];
        int sign, point, i, ndig = 15;
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        point = fe_digits(du.d, ndig, dig, &sign);
        while (ndig > 1 && dig[ndig - 1] == '0') dig[--ndig] = 0;
        if (sign) *p++ = '-';
        if (point <= 0) {
            *p++ = '0'; *p++ = '.';
            for (i = 0; i < -point; i++) *p++ = '0';
            for (i = 0; i < ndig; i++) *p++ = dig[i];
        } else if (point >= ndig) {
            for (i = 0; i < ndig; i++) *p++ = dig[i];
            for (i = ndig; i < point; i++) *p++ = '0';
        } else {
            for (i = 0; i < point; i++) *p++ = dig[i];
            *p++ = '.';
            for (i = point; i < ndig; i++) *p++ = dig[i];
        }
        *p = 0;
        regs[8] = (unsigned long)p;
        break;
    }
    case 0x24: case 0x26: {    /* __ECVT / __GCVT */
        char *p = (char *)regs[8];
        char dig[40];
        int sign, point, ndig = regs[2] & 0xFF;
        if (ndig < 1) ndig = 1;
        if (ndig > 30) ndig = 30;
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        point = fe_digits(du.d, ndig, dig, &sign);
        if (fn == 0x26) {
            /* __GCVT: fixed or exponential with sign */
            char *q = p;
            int i;
            while (ndig > 1 && dig[ndig - 1] == '0') dig[--ndig] = 0;
            if (sign) *q++ = '-';
            if (point < -3 || point > ndig + 1) {
                *q++ = dig[0];
                if (ndig > 1) {
                    *q++ = '.';
                    for (i = 1; i < ndig; i++) *q++ = dig[i];
                }
                *q++ = 'E';
                {
                    int e = point - 1;
                    if (e < 0) { *q++ = '-'; e = -e; }
                    else *q++ = '+';
                    if (e >= 100) *q++ = '0' + e / 100;
                    *q++ = '0' + (e / 10) % 10;
                    *q++ = '0' + e % 10;
                }
            } else if (point <= 0) {
                *q++ = '0'; *q++ = '.';
                for (i = 0; i < -point; i++) *q++ = '0';
                for (i = 0; i < ndig; i++) *q++ = dig[i];
            } else if (point >= ndig) {
                for (i = 0; i < ndig; i++) *q++ = dig[i];
                for (i = ndig; i < point; i++) *q++ = '0';
            } else {
                for (i = 0; i < point; i++) *q++ = dig[i];
                *q++ = '.';
                for (i = point; i < ndig; i++) *q++ = dig[i];
            }
            *q = 0;
            regs[8] = (unsigned long)q;
        } else {
            int i;
            for (i = 0; i < ndig; i++) p[i] = dig[i];
            p[ndig] = 0;
        }
        regs[0] = (unsigned long)(long)point;
        regs[1] = sign;
        break;
    }
    case 0x25: {    /* __FCVT */
        char *p = (char *)regs[8];
        char dig[64];
        int sign, point, frac = regs[2] & 0xFF, ndig, i, n = 0;
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        /* enough digits to cover integer part + frac */
        {
            double av = du.d < 0 ? -du.d : du.d;
            int ip = 0;
            while (av >= 10) { av /= 10; ip++; }
            ndig = ip + 1 + frac;
            if (ndig < 1) ndig = 1;
            if (ndig > 40) ndig = 40;
        }
        point = fe_digits(du.d, ndig, dig, &sign);
        if (point <= 0) {
            /* skip leading zeros of fraction */
            int skip = -point;
            for (i = 0; i < ndig && i + skip < frac; i++)
                p[n++] = dig[i];
        } else {
            for (i = 0; i < ndig && i < point + frac; i++)
                p[n++] = dig[i];
            while (n < point + frac) p[n++] = '0';
        }
        p[n] = 0;
        regs[0] = (unsigned long)(long)point;
        regs[1] = sign;
        break;
    }
    case 0x21: {    /* __USING */
        char *p = (char *)regs[8];
        char dig[64], body[96];
        int sign, point, intdig = (int)regs[2], fracdig = (int)(regs[3] & 0xFF);
        unsigned long attr = regs[4];
        int ndig, i, n = 0, intlen;
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        ndig = intdig + fracdig + 2;
        if (ndig < 4) ndig = 4;
        if (ndig > 40) ndig = 40;
        point = fe_digits(du.d, ndig, dig, &sign);
        if (attr & 0x08) {
            /* exponential form */
            body[n++] = dig[0];
            if (fracdig > 0) {
                body[n++] = '.';
                for (i = 1; i <= fracdig && i < ndig; i++) body[n++] = dig[i];
                while (i <= fracdig) { body[n++] = '0'; i++; }
            }
            body[n++] = 'E';
            {
                int e = point - 1;
                if (e < 0) { body[n++] = '-'; e = -e; }
                else body[n++] = '+';
                body[n++] = '0' + (e / 10) % 10;
                body[n++] = '0' + e % 10;
            }
            intlen = n;
        } else {
            /* integer part */
            char ip[64];
            int ipn = 0;
            if (point <= 0) ip[ipn++] = '0';
            else {
                for (i = 0; i < point && i < ndig; i++) ip[ipn++] = dig[i];
                while (i < point) { ip[ipn++] = '0'; i++; }
            }
            /* pad to intdig */
            {
                int want = intdig;
                if (attr & 0x02) want--;    /* room for backslash */
                if ((attr & 0x10) || sign) want--;
                while (ipn < want) {
                    /* shift right */
                    int j;
                    for (j = ipn; j > 0; j--) ip[j] = ip[j - 1];
                    ip[0] = (attr & 0x01) ? '*' : ' ';
                    ipn++;
                }
            }
            if (attr & 0x02) body[n++] = '\\';
            if (sign) body[n++] = '-';
            else if (attr & 0x10) body[n++] = '+';
            for (i = 0; i < ipn; i++) {
                if ((attr & 0x04) && i > 0 && ip[i] != ' ' && ip[i] != '*' &&
                    (ipn - i) % 3 == 0)
                    body[n++] = ',';
                body[n++] = ip[i];
            }
            if (fracdig > 0 || (regs[3] & 0x80000000UL) == 0) {
                if (fracdig > 0) {
                    body[n++] = '.';
                    for (i = 0; i < fracdig; i++) {
                        int idx = point + i;
                        body[n++] = (idx >= 0 && idx < ndig) ? dig[idx] : '0';
                    }
                }
            }
            intlen = n;
        }
        if (attr & 0x20) body[n++] = sign ? '-' : '+';
        else if (attr & 0x40) body[n++] = sign ? '-' : ' ';
        body[n] = 0;
        (void)intlen;
        for (i = 0; i <= n; i++) p[i] = body[i];
        break;
    }
    case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C:
    case 0x2D: case 0x2E: case 0x2F: {
        /* double tst/cmp/neg/add/sub/mul/div/mod */
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        xd = du.d;
        du.u = ((unsigned long long)regs[2] << 32) | regs[3];
        yd = du.d;
        if (fn == 0x28) {           /* __DTST */
            ccr = xd < 0 ? CCR_N : xd == 0 ? CCR_Z : 0;
            break;
        }
        if (fn == 0x29) {           /* __DCMP */
            ccr = xd < yd ? CCR_N | CCR_C : xd == yd ? CCR_Z : 0;
            break;
        }
        zd = fn == 0x2A ? -xd : fn == 0x2B ? xd + yd :
             fn == 0x2C ? xd - yd : fn == 0x2D ? xd * yd :
             fn == 0x2E ? xd / yd : xd - (long)(xd / yd) * yd;
        du.d = zd;
        regs[0] = (unsigned long)(du.u >> 32);
        regs[1] = (unsigned long)du.u;
        break;
    }
    case 0x08: {    /* __IMUL: d0:d1 = d0*d1 unsigned */
        unsigned long long z = (unsigned long long)ux * uy;
        regs[0] = (unsigned long)(z >> 32);
        regs[1] = (unsigned long)z;
        break;
    }
    case 0x09:    /* __IDIV: d0=quotient, d1=remainder */
        if (uy == 0) ccr = CCR_Z | CCR_C;
        else { regs[0] = ux / uy; regs[1] = ux % uy; }
        break;
    case 0x30: case 0x31: case 0x32: case 0x33: case 0x34:
    case 0x35: case 0x3C: case 0x3D: case 0x3E:
    case 0x4B: case 0x4C: case 0x4D: {
        /* double abs/ceil/fix/floor/frac/sgn/sqr/pi/npi/addone/subone/divtwo */
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        xd = du.d;
        if (fn == 0x30) zd = xd < 0 ? -xd : xd;
        else if (fn == 0x31) { long t = (long)xd; zd = xd > t ? t + 1 : t; }
        else if (fn == 0x32) zd = (long)xd;
        else if (fn == 0x33) { long t = (long)xd; zd = xd < t ? t - 1 : t; }
        else if (fn == 0x34) zd = xd - (long)xd;
        else if (fn == 0x35) zd = xd > 0 ? 1 : xd < 0 ? -1 : 0;
        else if (fn == 0x3C) {
            zd = xd <= 0 ? 0 : xd;
            if (zd > 0) { int i; double g = zd > 1 ? zd : 1;
                for (i = 0; i < 60; i++) g = (g + zd / g) / 2;
                zd = g; }
        }
        else if (fn == 0x3D) zd = 3.14159265358979323846;
        else if (fn == 0x3E) zd = xd * 3.14159265358979323846;
        else if (fn == 0x4B) zd = xd + 1;
        else if (fn == 0x4C) zd = xd - 1;
        else zd = xd / 2;
        du.d = zd;
        regs[0] = (unsigned long)(du.u >> 32);
        regs[1] = (unsigned long)du.u;
        break;
    }
    case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C:
    case 0x5D: case 0x5E: case 0x5F: case 0x60: case 0x61:
    case 0x62: case 0x63: case 0x64: case 0x65: case 0x6C:
    case 0x6D: case 0x6E: case 0x7B: case 0x7C: case 0x7D: {
        /* float tst/cmp/neg/add/sub/mul/div/mod/abs/ceil/fix/
         * floor/frac/sgn/sqr/pi/npi/addone/subone/divtwo */
        union { float f; unsigned long u; } fu;
        float xf, yf, zf;
        fu.u = regs[0]; xf = fu.f;
        fu.u = regs[1]; yf = fu.f;
        if (fn == 0x58) { ccr = xf < 0 ? CCR_N : xf == 0 ? CCR_Z : 0; break; }
        if (fn == 0x59) { ccr = xf < yf ? CCR_N | CCR_C : xf == yf ? CCR_Z : 0; break; }
        if (fn == 0x5A) zf = -xf;
        else if (fn == 0x5B) zf = xf + yf;
        else if (fn == 0x5C) zf = xf - yf;
        else if (fn == 0x5D) zf = xf * yf;
        else if (fn == 0x5E) zf = xf / yf;
        else if (fn == 0x5F) zf = xf - (long)(xf / yf) * yf;
        else if (fn == 0x60) zf = xf < 0 ? -xf : xf;
        else if (fn == 0x61) { long t = (long)xf; zf = xf > t ? t + 1 : t; }
        else if (fn == 0x62) zf = (long)xf;
        else if (fn == 0x63) { long t = (long)xf; zf = xf < t ? t - 1 : t; }
        else if (fn == 0x64) zf = xf - (long)xf;
        else if (fn == 0x65) zf = xf > 0 ? 1 : xf < 0 ? -1 : 0;
        else if (fn == 0x6C) {
            zf = xf <= 0 ? 0 : xf;
            if (zf > 0) { int i; float g = zf > 1 ? zf : 1;
                for (i = 0; i < 40; i++) g = (g + zf / g) / 2;
                zf = g; }
        }
        else if (fn == 0x6D) zf = 3.14159265358979323846f;
        else if (fn == 0x6E) zf = xf * 3.14159265358979323846f;
        else if (fn == 0x7B) zf = xf + 1;
        else if (fn == 0x7C) zf = xf - 1;
        else zf = xf / 2;
        fu.f = zf;
        regs[0] = fu.u;
        break;
    }
    case 0x70: {    /* __FRND (float 0<=x<1) */
        union { float f; unsigned long u; } fu;
        if (rnd_ptr < 0) rnd_init(111);
        if (rnd_ptr == 54) { rnd_shuffle(); rnd_ptr = 0; }
        else rnd_ptr++;
        fu.f = (float)(rnd_table[rnd_ptr] >> 8) / 16777216.0f;
        regs[0] = fu.u;
        break;
    }
    case 0x36: case 0x37: case 0x38: case 0x39: case 0x3A:
    case 0x3B: case 0x3F: case 0x41: case 0x42: case 0x43:
    case 0x45: case 0x46: case 0x47: case 0x48: {
        /* double sin/cos/tan/atan/log/exp/power/sinh/cosh/tanh/
         * asin/acos/log10/log2 */
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        xd = du.d;
        du.u = ((unsigned long long)regs[2] << 32) | regs[3];
        yd = du.d;
        if (fn == 0x36) zd = fe_sin(xd);
        else if (fn == 0x37) zd = fe_cos(xd);
        else if (fn == 0x38) zd = fe_sin(xd) / fe_cos(xd);
        else if (fn == 0x39) zd = fe_atan(xd);
        else if (fn == 0x3A) zd = fe_log(xd);
        else if (fn == 0x3B) zd = fe_exp(xd);
        else if (fn == 0x3F) zd = xd <= 0 ? 0 : fe_exp(yd * fe_log(xd));
        else if (fn == 0x41) zd = (fe_exp(xd) - fe_exp(-xd)) / 2;
        else if (fn == 0x42) zd = (fe_exp(xd) + fe_exp(-xd)) / 2;
        else if (fn == 0x43) { double a = fe_exp(xd), b = fe_exp(-xd); zd = (a - b) / (a + b); }
        else if (fn == 0x45) zd = fe_atan(xd / (xd >= 1 || xd <= -1 ? 1e-30 :
            ({ double g = 1 - xd * xd; int i; double r = g > 1 ? g : 1;
               for (i = 0; i < 60; i++) r = (r + g / r) / 2;
               r; })));
        else if (fn == 0x46) zd = 3.14159265358979323846 / 2 -
            fe_atan(xd / (xd >= 1 || xd <= -1 ? 1e-30 :
            ({ double g = 1 - xd * xd; int i; double r = g > 1 ? g : 1;
               for (i = 0; i < 60; i++) r = (r + g / r) / 2;
               r; })));
        else if (fn == 0x47) zd = fe_log(xd) / 2.30258509299404568402;
        else zd = fe_log(xd) / 0.69314718055994530942;
        du.d = zd;
        regs[0] = (unsigned long)(du.u >> 32);
        regs[1] = (unsigned long)du.u;
        break;
    }
    case 0x66: case 0x67: case 0x68: case 0x69: case 0x6A:
    case 0x6B: case 0x6F: case 0x71: case 0x72: case 0x73:
    case 0x75: case 0x76: case 0x77: case 0x78: {
        /* float versions of the above */
        union { float f; unsigned long u; } fu;
        double xf, yf;
        fu.u = regs[0]; xf = fu.f;
        fu.u = regs[1]; yf = fu.f;
        if (fn == 0x66) zd = fe_sin(xf);
        else if (fn == 0x67) zd = fe_cos(xf);
        else if (fn == 0x68) zd = fe_sin(xf) / fe_cos(xf);
        else if (fn == 0x69) zd = fe_atan(xf);
        else if (fn == 0x6A) zd = fe_log(xf);
        else if (fn == 0x6B) zd = fe_exp(xf);
        else if (fn == 0x6F) zd = xf <= 0 ? 0 : fe_exp(yf * fe_log(xf));
        else if (fn == 0x71) zd = (fe_exp(xf) - fe_exp(-xf)) / 2;
        else if (fn == 0x72) zd = (fe_exp(xf) + fe_exp(-xf)) / 2;
        else if (fn == 0x73) { double a = fe_exp(xf), b = fe_exp(-xf); zd = (a - b) / (a + b); }
        else if (fn == 0x75) zd = fe_atan(xf / (xf >= 1 || xf <= -1 ? 1e-30 :
            ({ double g = 1 - xf * xf; int i; double r = 1;
               for (i = 0; i < 60; i++) r = (r + g / r) / 2;
               r; })));
        else if (fn == 0x76) zd = 3.14159265358979323846 / 2 -
            fe_atan(xf / (xf >= 1 || xf <= -1 ? 1e-30 :
            ({ double g = 1 - xf * xf; int i; double r = 1;
               for (i = 0; i < 60; i++) r = (r + g / r) / 2;
               r; })));
        else if (fn == 0x77) zd = fe_log(xf) / 2.30258509299404568402;
        else zd = fe_log(xf) / 0.69314718055994530942;
        fu.f = (float)zd;
        regs[0] = fu.u;
        break;
    }
    case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE4:
    case 0xE5: case 0xE6: case 0xE7: case 0xE8: case 0xE9:
    case 0xEA: case 0xEB: case 0xEC: case 0xED: case 0xEE:
    case 0xEF: case 0xF0: case 0xF1: case 0xF2: case 0xF3:
    case 0xF4: case 0xF5: case 0xF6: case 0xF7: case 0xF8:
    case 0xF9: case 0xFA: case 0xFB: case 0xFC: case 0xFD: {
        /* C-stack forms: operands at (sp), (4,sp), ... */
        unsigned long *sp = (unsigned long *)args;
        union { float f; unsigned long u; } fu;
        if (fn <= 0xE5) {
            long a = (long)sp[0], b = (long)sp[1];
            unsigned long ua = sp[0], ub = sp[1];
            if (fn == 0xE0) sp[0] = (unsigned long)(a * b);
            else if (fn == 0xE1) sp[0] = b ? (unsigned long)(a / b) : 0;
            else if (fn == 0xE2) sp[0] = b ? (unsigned long)(a % b) : 0;
            else if (fn == 0xE3) sp[0] = ua * ub;
            else if (fn == 0xE4) sp[0] = ub ? ua / ub : 0;
            else sp[0] = ub ? ua % ub : 0;
            regs[0] = sp[0];
        } else if (fn == 0xE6) {
            du.d = (double)(long)sp[0];
            sp[0] = (unsigned long)(du.u >> 32);
            sp[1] = (unsigned long)du.u;
            regs[0] = sp[0]; regs[1] = sp[1];
        } else if (fn == 0xE7) {
            du.u = ((unsigned long long)sp[0] << 32) | sp[1];
            sp[0] = (unsigned long)(long)du.d;
            regs[0] = sp[0];
        } else if (fn == 0xE8) {
            fu.f = (float)(long)sp[0];
            sp[0] = fu.u; regs[0] = sp[0];
        } else if (fn == 0xE9) {
            fu.u = sp[0];
            sp[0] = (unsigned long)(long)fu.f;
            regs[0] = sp[0];
        } else if (fn == 0xEA) {
            fu.u = sp[0];
            du.d = (double)fu.f;
            sp[0] = (unsigned long)(du.u >> 32);
            sp[1] = (unsigned long)du.u;
            regs[0] = sp[0]; regs[1] = sp[1];
        } else if (fn == 0xEB) {
            du.u = ((unsigned long long)sp[0] << 32) | sp[1];
            fu.f = (float)du.d;
            sp[0] = fu.u; regs[0] = sp[0];
        } else if (fn >= 0xEC && fn <= 0xF1) {
            du.u = ((unsigned long long)sp[0] << 32) | sp[1];
            xd = du.d;
            du.u = ((unsigned long long)sp[2] << 32) | sp[3];
            yd = du.d;
            if (fn == 0xEC) {
                ccr = xd < yd ? CCR_N | CCR_C : xd == yd ? CCR_Z : 0;
                break;
            }
            zd = fn == 0xED ? xd + yd : fn == 0xEE ? xd - yd :
                 fn == 0xEF ? xd * yd : fn == 0xF0 ? xd / yd :
                 xd - (long)(xd / yd) * yd;
            du.d = zd;
            sp[0] = (unsigned long)(du.u >> 32);
            sp[1] = (unsigned long)du.u;
            regs[0] = sp[0]; regs[1] = sp[1];
        } else if (fn >= 0xF2 && fn <= 0xF7) {
            float xf, yf, zf;
            fu.u = sp[0]; xf = fu.f;
            fu.u = sp[1]; yf = fu.f;
            if (fn == 0xF2) {
                ccr = xf < yf ? CCR_N | CCR_C : xf == yf ? CCR_Z : 0;
                break;
            }
            zf = fn == 0xF3 ? xf + yf : fn == 0xF4 ? xf - yf :
                 fn == 0xF5 ? xf * yf : fn == 0xF6 ? xf / yf :
                 xf - (long)(xf / yf) * yf;
            fu.f = zf;
            sp[0] = fu.u; regs[0] = sp[0];
        } else if (fn == 0xF8) {
            du.u = ((unsigned long long)sp[0] << 32) | sp[1];
            ccr = du.d < 0 ? CCR_N : du.d == 0 ? CCR_Z : 0;
        } else if (fn == 0xF9) {
            fu.u = sp[0];
            ccr = fu.f < 0 ? CCR_N : fu.f == 0 ? CCR_Z : 0;
        } else if (fn == 0xFA || fn == 0xFC) {
            du.u = ((unsigned long long)sp[0] << 32) | sp[1];
            du.d += fn == 0xFA ? 1 : -1;
            sp[0] = (unsigned long)(du.u >> 32);
            sp[1] = (unsigned long)du.u;
            regs[0] = sp[0]; regs[1] = sp[1];
        } else {
            fu.u = sp[0];
            fu.f += fn == 0xFB ? 1 : -1;
            sp[0] = fu.u; regs[0] = sp[0];
        }
        break;
    }
    default:
        con_printf("[fefunc %02x unimplemented]\r\n", fn);
        regs[0] = (unsigned long)-1;
        ccr = CCR_C;
        break;
    }
    frame[0] = (frame[0] & 0xFF00) | ccr;
    return (int)regs[0];
}

int dos_dispatch(int fn, const void *args, unsigned short *frame,
         const void *frame_end, unsigned long *regs)
{
    int err, idx;
    FRESULT r;

    if (!cur_psp)
        cur_psp = &shell_psp;
    switch (fn) {
    /* ----- character I/O ----- */
    case 0x01:    /* _GETCHAR */
        return dos_getchar();
    case 0x02:    /* _PUTCHAR */
        iocs1(0x20, ARG_W(0));
        return ARG_W(0) & 0xFF;
    case 0x06:    /* _INPOUT */
        if (ARG_W(0) == 0x00FF) {
            if (!iocs0(0x01))    /* _B_KEYSNS */
                return 0;
            return keyin();
        }
        iocs1(0x20, ARG_W(0));
        return ARG_W(0) & 0xFF;
    case 0x07:    /* _INKEY */
    case 0x08:    /* _GETC */
        return keyin();
    case 0x09:    /* _PRINT */
        iocs_a1(0x21, ARG_P(0));    /* IOCS _B_PRINT */
        return 0;
    case 0x0B:    /* _KEYSNS */
        return iocs0(0x01) ? 0xFF : 0;
    case 0x0C:    /* _KFLUSH */
        while (iocs0(0x01))
            iocs0(0x00);
        if (ARG_W(0) == 0x01)
            return dos_getchar();
        if (ARG_W(0) == 0x07 || ARG_W(0) == 0x08)
            return keyin();
        return 0;
    case 0x23: {    /* _CONCTRL */
        int mode = ARG_W(0);
        switch (mode) {
        case 0:    return iocs1(0x20, ARG_W(2));  /* _B_PUTC */
        case 1:    return iocs_a1(0x21, ARG_P(2)); /* _B_PRINT */
        case 2:    return iocs1(0x22, ARG_W(2));  /* _B_COLOR */
        case 3:    return iocs2(0x23, ARG_W(2), ARG_W(4));
        case 4:    return iocs0(0x24);           /* _B_DOWN_S */
        case 5:    return iocs0(0x25);           /* _B_UP_S */
        case 6: case 7: case 8: case 9:
            return iocs1(0x20 + mode, ARG_W(2));
        case 10: case 11: case 12: case 13:
            return iocs1(0x20 + mode, ARG_W(2));
        case 14:   return conctrl_function_row(ARG_W(2));
        case 15:   return conctrl_scroll_range(ARG_W(2), ARG_W(4));
        case 16:   return conctrl_screen_mode(ARG_W(2));
        case 17:   iocs0(0xAE); return 0; /* _OS_CURON */
        case 18:   iocs0(0xAF); return 0; /* _OS_CUROF */
        default:   return DOS_ERR_INVALID_MODE;
        }
    }

    /* ----- drive / misc ----- */
    case 0x00:    /* _EXIT */
        if (exec_depth > 0)
            child_exit(0);
        for (;;)    /* shell itself: nowhere to return to */
            ;
    case 0x4C:    /* _EXIT2 */
        if (exec_depth > 0)
            child_exit(ARG_W(0) & 0xFF);
        for (;;)
            ;
    case 0x4D:    /* _WAIT */
        return last_exit_code;
    case 0x31:    /* _KEEPPR: stay resident, exit with code */
        if (exec_depth > 0) {
            exec_stack[exec_depth - 1].keeppr = 1;
            exec_stack[exec_depth - 1].keeppr_size =
                (unsigned long)ARG_L(0);
            child_exit(ARG_W(4) & 0xFF);
        }
        for (;;)
            ;
    case 0xF7:    /* _BUS_ERR: copy, 2 if bus error */
        return bus_err_copy(ARG_P(4), ARG_P(0), ARG_W(8));
    case 0x0D:    /* _FFLUSH */
        for (idx = 0; idx < MAX_HANDLES; idx++)
            if (handles[idx].used)
                f_sync(&handles[idx].fil);
        return 0;
    case 0x0E:    /* _CHGDRV: 0=A, 1=B; returns number of drives */
        idx = ARG_W(0);
        if (idx < 0 || idx > 1)
            return DOS_ERR_INVALID_DRIVE;
        err = ensure_mounted_idx(idx);    /* remounts if swapped */
        if (err)
            return err;
        {
            char drv[3] = { (char)('A' + idx), ':', 0 };
            r = f_chdrive(drv);
            if (r != FR_OK)
                return dos_err(r);
        }
        return 2;
    case 0x19:    /* _CURDRV */
        return cur_drive_idx();
    case 0x2A:    /* _GETDATE */
        return (int)(get_fattime() >> 16);
    case 0x2C:    /* _GETTIME */
        return (int)(get_fattime() & 0xFFFF);
    case 0x30:    /* _VERNUM: '68'<<16 | major<<8 | minor (3.02) */
        return 0x36380302;
    case 0x36: {    /* _DSKFRE: drv 0=current,1=A,2=B */
        struct dos_freeinf *buf = ARG_P(2);
        DWORD nclst;
        FATFS *fsp;
        char drv[3];
        idx = ARG_W(0) == 0 ? cur_drive_idx() : ARG_W(0) - 1;
        err = ensure_mounted_idx(idx);
        if (err)
            return err;
        drv[0] = (char)('A' + idx);
        drv[1] = ':';
        drv[2] = 0;
        r = f_getfree(drv, &nclst, &fsp);
        if (r != FR_OK)
            return dos_err(r);
        buf->free = (unsigned short)(nclst > 0xFFFF ? 0xFFFF : nclst);
        buf->max = (unsigned short)(fsp->n_fatent - 2 > 0xFFFF ?
                        0xFFFF : fsp->n_fatent - 2);
        buf->sec = (unsigned short)fsp->csize;
        buf->byte = 1024;
        /* Human68k returns the free byte count in D0 */
        return (int)(nclst * fsp->csize * 1024);
    }

    /* ----- file I/O ----- */
    case 0x29: {  /* _NAMESTS: flg, drive, path[65], name1[8],
                     ext[3], name2[10] (Human68k layout) */
        const char *name = ARG_P(0);
        unsigned char *buf = ARG_P(4);
        const char *p = name, *slash = NULL, *dot = NULL;
        int i, n;
        memset(buf, 0, 88);
        if (p[0] && p[1] == ':') {
            buf[1] = (p[0] | 0x20) - 'a';    /* drive 0 = A: */
            p += 2;
        } else {
            buf[1] = cur_drive_idx();
        }
        for (const char *q = p; *q; q++)
            if (*q == '\\' || *q == '/')
                slash = q;
        buf[2] = '\\';
        if (slash) {
            n = slash - p;
            if (n > 62) n = 62;
            for (i = 0; i < n; i++)
                buf[3 + i] = p[i] == '/' ? '\\' : p[i];
            buf[3 + n] = '\\';
            p = slash + 1;
        }
        for (const char *q = p; *q; q++)
            if (*q == '.')
                dot = q;
        n = dot && dot != p ? dot - p : (int)strlen(p);
        for (i = 0; i < 8; i++)
            buf[67 + i] = i < n ? p[i] : ' ';
        if (n > 8) {
            int m = n - 8;
            if (m > 10) m = 10;
            memcpy(buf + 78, p + 8, m);
        }
        for (i = 0; i < 3; i++)
            buf[75 + i] = dot && dot[1 + i] ? dot[1 + i] : ' ';
        return 0;
    }
    case 0x37: {    /* _NAMECK: expand filename into buffer
                       drive[2] path[65] name[19] ext[5] */
        const char *name = ARG_P(0);
        char *buf = ARG_P(4);
        const char *p = name, *slash = NULL, *dot = NULL;
        int n;
        memset(buf, 0, 92);
        if (p[0] && p[1] == ':') {
            buf[0] = p[0];
            buf[1] = ':';
            p += 2;
        }
        for (const char *q = p; *q; q++)
            if (*q == '\\' || *q == '/')
                slash = q;
        if (slash) {
            n = slash - p + 1;
            if (n > 64) n = 64;
            memcpy(buf + 2, p, n);
            p = slash + 1;
        }
        for (const char *q = p; *q; q++)
            if (*q == '.')
                dot = q;
        if (dot && dot != p) {
            n = dot - p;
            if (n > 18) n = 18;
            memcpy(buf + 67, p, n);
            strncpy(buf + 86, dot, 4);
        } else {
            strncpy(buf + 67, p, 18);
        }
        return 0;
    }
    case 0x39:    /* _MKDIR */
        err = ensure_mounted_path(ARG_P(0));
        if (err)
            return err;
        return dos_err(f_mkdir(norm_path(ARG_P(0))));
    case 0x3A:    /* _RMDIR */
        err = ensure_mounted_path(ARG_P(0));
        if (err)
            return err;
        {
            FILINFO fno;
            r = f_stat(norm_path(ARG_P(0)), &fno);
            if (r != FR_OK)
                return dos_err(r);
            if (!(fno.fattrib & AM_DIR))
                return DOS_ERR_DENIED;
        }
        return dos_err(f_unlink(norm_path(ARG_P(0))));
    case 0x3B:    /* _CHDIR */
        err = ensure_mounted_path(ARG_P(0));
        if (err)
            return err;
        return dos_err(f_chdir(norm_path(ARG_P(0))));
    case 0x3C:    /* _CREATE */
        if (ARG_W(4) & (AM_VOL | AM_DIR))
            return DOS_ERR_DENIED;
        return open_common(ARG_P(0), FA_WRITE | FA_CREATE_ALWAYS);
    case 0x5B:    /* _NEWFILE (v2 numbering) */
    case 0x8B:    /* _NEWFILE */
        if (ARG_W(4) & (AM_VOL | AM_DIR))
            return DOS_ERR_DENIED;
        return open_common(ARG_P(0), FA_WRITE | FA_CREATE_NEW);
    case 0x3D: {    /* _OPEN */
        BYTE mode;
        switch (ARG_W(4) & 0x0F) {
        case 0:        mode = FA_READ; break;
        case 1:        mode = FA_WRITE; break;
        case 2:        mode = FA_READ | FA_WRITE; break;
        default:    return DOS_ERR_INVALID_MODE;
        }
        return open_common(ARG_P(0), mode);
    }
    case 0x3E:    /* _CLOSE */
        idx = handle_idx(ARG_W(0));
        if (idx < 0)
            return DOS_ERR_BAD_HANDLE;
        r = f_close(&handles[idx].fil);
        handles[idx].used = 0;
        return dos_err(r);
    case 0x3F: {    /* _READ */
        UINT br;
        if (ARG_W(0) == 0) {    /* stdin */
            char *buf = ARG_P(2);
            int len = ARG_L(6), n = 0;
            while (n < len) {
                int c = keyin();
                buf[n++] = (char)c;
                if (c == '\r' || c == '\n')
                    break;
            }
            return n;
        }
        idx = handle_idx(ARG_W(0));
        if (idx < 0)
            return DOS_ERR_BAD_HANDLE;
        /* Programs may pass a huge length (even $FFFFFFFF) to
         * read to end of file; Human68k treats it as unsigned
         * and stops at EOF.  Clamp to the remaining size. */
        {
            FSIZE_t left = f_size(&handles[idx].fil) -
                           f_tell(&handles[idx].fil);
            unsigned long want = (unsigned long)ARG_L(6);
            if (want > left)
                want = (unsigned long)left;
            r = f_read(&handles[idx].fil, ARG_P(2), (UINT)want, &br);
        }
        if (r != FR_OK)
            return dos_err(r);
        return (int)br;
    }
    case 0x40: {    /* _WRITE */
        UINT bw;
        if (ARG_W(0) == 1 || ARG_W(0) == 2) {    /* stdout/stderr */
            const char *buf = ARG_P(2);
            int len = ARG_L(6), i;
            for (i = 0; i < len; i++)
                iocs1(0x20, (unsigned char)buf[i]);
            return len;
        }
        if (ARG_L(6) < 0)
            return DOS_ERR_INVALID_FN;
        idx = handle_idx(ARG_W(0));
        if (idx < 0)
            return DOS_ERR_BAD_HANDLE;
        r = f_write(&handles[idx].fil, ARG_P(2), (UINT)ARG_L(6), &bw);
        if (r != FR_OK)
            return dos_err(r);
        if (bw < (UINT)ARG_L(6))
            return DOS_ERR_DISK_FULL;
        return (int)bw;
    }
    case 0x41:    /* _DELETE */
        err = ensure_mounted_path(ARG_P(0));
        if (err)
            return err;
        return dos_err(f_unlink(norm_path(ARG_P(0))));
    case 0x42: {    /* _SEEK */
        FSIZE_t pos;
        idx = handle_idx(ARG_W(0));
        if (idx < 0)
            return DOS_ERR_BAD_HANDLE;
        switch (ARG_W(6)) {
        case 0:    pos = (FSIZE_t)ARG_L(2); break;
        case 1:    pos = f_tell(&handles[idx].fil) + ARG_L(2); break;
        case 2:    pos = f_size(&handles[idx].fil) + ARG_L(2); break;
        default: return DOS_ERR_INVALID_FN;
        }
        if ((long)pos < 0)
            return DOS_ERR_SEEK;
        r = f_lseek(&handles[idx].fil, pos);
        if (r != FR_OK)
            return DOS_ERR_SEEK;
        return (int)f_tell(&handles[idx].fil);
    }
    case 0x43: {    /* _CHMOD: atr -1 = get */
        FILINFO fno;
        err = ensure_mounted_path(ARG_P(0));
        if (err)
            return err;
        if (ARG_W(4) < 0) {
            r = f_stat(norm_path(ARG_P(0)), &fno);
            if (r != FR_OK)
                return dos_err(r);
            return fno.fattrib;
        }
        r = f_chmod(norm_path(ARG_P(0)), (BYTE)ARG_W(4),
                AM_RDO | AM_HID | AM_SYS | AM_ARC);
        if (r != FR_OK)
            return dos_err(r);
        return ARG_W(4);
    }
    case 0x47: {    /* _CURDIR: drv 0=current,1=A,2=B */
        char *buf = ARG_P(2);
        char cwd[160];
        int cur, i;
        idx = ARG_W(0) == 0 ? cur_drive_idx() : ARG_W(0) - 1;
        err = ensure_mounted_idx(idx);
        if (err)
            return err;
        cur = cur_drive_idx();
        if (idx != cur) {
            char drv[3] = { (char)('A' + idx), ':', 0 };
            f_chdrive(drv);
        }
        r = f_getcwd(cwd, sizeof cwd);
        if (idx != cur) {
            char drv[3] = { (char)('A' + cur), ':', 0 };
            f_chdrive(drv);
        }
        if (r != FR_OK)
            return dos_err(r);
        /* "A:/DOCS" -> "DOCS", "A:/" -> "" (Human68k form) */
        {
            const char *p = cwd;
            if (p[1] == ':')
                p += 2;
            if (*p == '/' || *p == '\\')
                p++;
            strcpy(buf, p);
        }
        for (i = 0; buf[i]; i++)
            if (buf[i] == '/')
                buf[i] = '\\';
        return 0;
    }
    case 0x4E:    /* _FILES */
        return dos_files(ARG_P(0), norm_path(ARG_P(4)), ARG_W(8));
    case 0x4F:    /* _NFILES */
        return dos_nfiles(ARG_P(0));
    case 0x56:    /* _RENAME (v2 numbering) */
    case 0x86:    /* _RENAME */
        err = ensure_mounted_path(ARG_P(0));
        if (err)
            return err;
        return dos_err(f_rename(norm_path(ARG_P(0)), norm_path(ARG_P(4))));
    case 0x57:    /* _FILEDATE (v2 numbering) */
    case 0x87: {    /* _FILEDATE: datetime -1 = get */
        FILINFO fno;
        idx = handle_idx(ARG_W(0));
        if (idx < 0)
            return DOS_ERR_BAD_HANDLE;
        if (ARG_L(2) < 0) {
            r = f_stat(handles[idx].name, &fno);
            if (r != FR_OK)
                return dos_err(r);
            return ((int)fno.fdate << 16) | fno.ftime;
        }
        memset(&fno, 0, sizeof fno);
        fno.fdate = (WORD)(ARG_L(2) >> 16);
        fno.ftime = (WORD)ARG_L(2);
        return dos_err(f_utime(handles[idx].name, &fno));
    }
    /* ----- memory / exec / process ----- */
    case 0x20:    /* _SUPER: 0=enter supervisor, else return to user */
        if (ARG_L(0) == 0) {
            unsigned long usp;
            if (frame[0] & 0x2000)
                return -1;    /* already supervisor */
            frame[0] |= 0x2000;    /* SR S bit */
            /* Human68k copies USP to SSP (USP itself is left
             * unchanged) and returns the old SSP, so the caller
             * keeps using the same stack in supervisor mode.
             * dos_handler relocates the exception frame to make
             * the RTE land with SSP = USP. */
            __asm__ __volatile__("move %%usp,%0" : "=a"(usp));
            cur_psp->usp = (void *)usp;
            dos_super_sp = usp;
            return (int)frame_end;    /* old SSP */
        }
        if (!(frame[0] & 0x2000))
            return -1;    /* not supervisor */
        frame[0] &= ~0x2000;
        /* Return to user mode with USP = current SSP (the
         * argument slot) and SSP restored to the argument,
         * which is the old SSP _SUPER(0) returned.  Leaving
         * SSP on the caller's stack instead breaks IOCS
         * _B_SUPER, whose frame copy assumes SSP is the OS
         * stack, separate from USP.  dos_handler relocates
         * the exception frame below the restored SSP. */
        __asm__ __volatile__("move %0,%%usp"
                     : : "a"(frame_end));
        dos_super_sp = ARG_L(0);
        return 0;
    case 0x25: {    /* _INTVCS: set interrupt vector */
        unsigned long *vec = (unsigned long *)0;
        unsigned long old;
        int v = (unsigned short)ARG_W(0);
        if (v >= 0xFFF0 && v <= 0xFFF2) {
            old = pseudo_vectors[v - 0xFFF0];
            pseudo_vectors[v - 0xFFF0] = (unsigned long)ARG_P(2);
            return (int)old;
        }
        if (v > 255)
            return DOS_ERR_INVALID_FN;
        old = vec[v];
        vec[v] = (unsigned long)ARG_P(2);
        return (int)old;
    }
    case 0x35: {    /* _INTVCG: get interrupt vector */
        unsigned long *vec = (unsigned long *)0;
        int v = (unsigned short)ARG_W(0);
        if (v >= 0xFFF0 && v <= 0xFFF2)
            return (int)pseudo_vectors[v - 0xFFF0];
        if (v > 255)
            return DOS_ERR_INVALID_FN;
        return (int)vec[v];
    }
    case 0x48: {    /* _MALLOC: -1 = largest free block size */
        struct mcb *m;
        int res;
        if (ARG_L(0) < 0)
            res = (int)mem_largest_free();
        else {
            m = mem_alloc((unsigned long)ARG_L(0), cur_psp);
            res = m ? (int)((char *)m + 16) : DOS_ERR_DENIED;
        }
        return res;
    }
    case 0x49: {    /* _MFREE */
        int res = mem_free(ARG_P(0));
        return res;
    }
    case 0x4A: {    /* _SETBLOCK */
        int res = ARG_L(4) < 0 ? DOS_ERR_INVALID_FN
                  : mem_setblock(ARG_P(0), (unsigned long)ARG_L(4));
        return res;
    }
    case 0x4B:    /* _EXEC */
        if (ARG_W(0) == 4)
            return dos_exec(4, ARG_P(2), NULL, NULL);
        return dos_exec(ARG_W(0), ARG_P(2), ARG_P(6), ARG_P(10));
    case 0x50:    /* _SETPDB (v2 numbering) */
    case 0x80:    /* _SETPDB */
        cur_psp = ARG_P(0);
        return 0;
    case 0x51:    /* _GETPDB (v2 numbering) */
    case 0x81:    /* _GETPDB */
        return (int)cur_psp;
    case 0xF0:    /* _EXITVC */
    case 0xF1:    /* _CTRLVC */
    case 0xF2: {    /* _ERRVC */
        void **field = fn == 0xF0 ? &cur_psp->exit :
                   fn == 0xF1 ? &cur_psp->ctrlc :
                        &cur_psp->errexit;
        void *old = *field;
        if (ARG_L(0) != -1)
            *field = ARG_P(0);
        return (int)old;
    }

    /* ----- misc character/file helpers ----- */
    case 0x0A: {    /* _GETS: line input with echo */
        struct {
            unsigned char max;
            unsigned char length;
            char buffer[256];
        } *inp = ARG_P(0);
        int n = 0;
        while (n < inp->max - 1) {
            int ch = keyin();
            if (ch == '\r' || ch == '\n')
                break;
            if (ch == 0x08 || ch == 0x7F) {
                if (n > 0) {
                    n--;
                    iocs1(0x20, '\b');
                    iocs1(0x20, ' ');
                    iocs1(0x20, '\b');
                }
                continue;
            }
            inp->buffer[n++] = (char)ch;
            iocs1(0x20, ch);
        }
        inp->buffer[n] = 0;
        inp->length = (unsigned char)n;
        iocs1(0x20, '\r');
        iocs1(0x20, '\n');
        return n;
    }
    case 0x10:    /* _CONSNS */
    case 0x12:    /* _CINSNS */
    case 0x13:    /* _COUTSNS */
    case 0x11:    /* _PRNSNS */
        return 0xFF;
    case 0x1B: {    /* _FGETC */
        unsigned char ch;
        int r;
        if (ARG_W(0) == 0)
            return keyin();
        idx = handle_idx(ARG_W(0));
        if (idx < 0)
            return DOS_ERR_BAD_HANDLE;
        {
            UINT br;
            r = f_read(&handles[idx].fil, &ch, 1, &br);
            if (r != FR_OK)
                return dos_err(r);
            return br ? ch : -1;
        }
    }
    case 0x1C: {    /* _FGETS */
        struct {
            unsigned char max;
            unsigned char length;
            char buffer[256];
        } *inp = ARG_P(0);
        int n = 0;
        idx = handle_idx(ARG_W(4));
        if (idx < 0 && ARG_W(4) != 0)
            return DOS_ERR_BAD_HANDLE;
        while (n < inp->max - 1) {
            int ch;
            if (ARG_W(4) == 0) {
                ch = keyin();
            } else {
                unsigned char c1;
                UINT br;
                if (f_read(&handles[idx].fil, &c1, 1, &br) !=
                    FR_OK || br == 0)
                    break;
                ch = c1;
            }
            inp->buffer[n++] = (char)ch;
            if (ch == '\n')
                break;
        }
        inp->buffer[n] = 0;
        inp->length = (unsigned char)n;
        return n;
    }
    case 0x1D: {    /* _FPUTC: (code, handle) */
        unsigned char ch = (unsigned char)ARG_W(0);
        UINT bw;
        if (ARG_W(2) == 1 || ARG_W(2) == 2) {
            iocs1(0x20, ch);
            return ch;
        }
        idx = handle_idx(ARG_W(2));
        if (idx < 0)
            return DOS_ERR_BAD_HANDLE;
        r = f_write(&handles[idx].fil, &ch, 1, &bw);
        return r == FR_OK ? ch : dos_err(r);
    }
    case 0x1E: {    /* _FPUTS: (string, handle) */
        const char *s = ARG_P(0);
        int len = (int)strlen(s);
        UINT bw;
        if (ARG_W(4) == 1 || ARG_W(4) == 2) {
            iocs_a1(0x21, s);
            return len;
        }
        idx = handle_idx(ARG_W(4));
        if (idx < 0)
            return DOS_ERR_BAD_HANDLE;
        r = f_write(&handles[idx].fil, s, (UINT)len, &bw);
        return r == FR_OK ? (int)bw : dos_err(r);
    }
    case 0x1F:    /* _ALLCLOSE */
        for (idx = 0; idx < MAX_HANDLES; idx++)
            if (handles[idx].used &&
                handles[idx].owner == cur_psp) {
                f_close(&handles[idx].fil);
                handles[idx].used = 0;
            }
        return 0;
    case 0x33:    /* _BREAKCK */
        return 0;
    case 0x44: {    /* _IOCTRL */
        switch (ARG_W(0)) {
        case 0:    /* get device info */
            switch (ARG_W(2)) {
            case 0:    return 0x81;    /* stdin: char device */
            case 1:
            case 2:    return 0x82;    /* stdout/stderr */
            case 3:
            case 4:    return 0x80;    /* aux/prn */
            default:
                idx = handle_idx(ARG_W(2));
                if (idx < 0)
                    return DOS_ERR_BAD_HANDLE;
                return 0;    /* regular file, drive A */
            }
        case 1:    /* set device info */
            return 0;
        default:
            return DOS_ERR_IOCTRL;
        }
    }
    case 0x7C:    /* _GET_FCB_ADR (v2 numbering) */
    case 0xAC: {  /* _GET_FCB_ADR: FCB pointer for a handle */
        int h = ARG_W(0);
        unsigned char *fcb;
        if (h < 0 || h >= 5 + MAX_HANDLES)
            return DOS_ERR_BAD_HANDLE;
        if (h >= HANDLE_BASE && !handles[h - HANDLE_BASE].used)
            return DOS_ERR_BAD_HANDLE;
        fcb = fake_fcb[h];
        memset(fcb, 0, 96);
        fcb[0] = 1;    /* dupcnt */
        if (h < HANDLE_BASE) {
            fcb[1] = h == 0 ? 0x81 : h <= 2 ? 0x82 : 0x80;
            memcpy(fcb + 36, h == 0 ? "CON     " : "CON     ", 8);
        } else {
            const char *base = handles[h - HANDLE_BASE].name;
            const char *slash = strrchr(base, '/');
            int i;
            if (slash)
                base = slash + 1;
            for (i = 0; i < 8 && base[i] && base[i] != '.'; i++)
                fcb[36 + i] = base[i];
            for (; i < 8; i++)
                fcb[36 + i] = ' ';
        }
        return (int)fcb;
    }
    case 0x8F: {  /* _ASSIGN: virtual drive assignment */
        /* Only A: and B: are real drives.  Other letters do
         * not exist (0) unless a resident program such as
         * LZDSYS has assigned them (0x50); such programs hook
         * the DOS calls for their drive themselves, so we
         * only need to remember the assignment here. */
        static char assign_path[26][64];
        static unsigned char assign_mode[26];
        const char *src = ARG_P(2);
        int drv = -1;
        if (src && src[0] && src[1] == ':')
            drv = (src[0] | 0x20) - 'a';
        if (drv < 0 || drv >= 26)
            return DOS_ERR_INVALID_FN;
        if (ARG_W(0) == 0) {        /* _GETASSIGN */
            char *dst = ARG_P(6);
            if (assign_mode[drv]) {
                if (dst)
                    strcpy(dst, assign_path[drv]);
                return assign_mode[drv];
            }
            if (drv >= 2)
                return 0;           /* drive does not exist */
            if (dst) {
                dst[0] = 'A' + drv;
                dst[1] = ':';
                dst[2] = '\\';
                dst[3] = 0;
            }
            return 0x40;            /* real drive */
        }
        if (ARG_W(0) == 1) {        /* _MAKEASSIGN */
            const char *path = ARG_P(6);
            int mode = ARG_W(10);
            if (!path || (mode != 0x50 && mode != 0x60))
                return DOS_ERR_INVALID_FN;
            strncpy(assign_path[drv], path,
                    sizeof assign_path[drv] - 1);
            assign_path[drv][sizeof assign_path[drv] - 1] = 0;
            assign_mode[drv] = (unsigned char)mode;
            return 0;
        }
        if (ARG_W(0) == 4) {        /* _RASSIGN */
            assign_mode[drv] = 0;
            assign_path[drv][0] = 0;
            return 0;
        }
        return DOS_ERR_INVALID_FN;
    }
    case 0x52:    /* _SETENV (v2 numbering) */
    case 0x82:    /* _SETENV */
        return DOS_ERR_INVALID_FN;    /* not implemented yet */
    case 0x53:    /* _GETENV (v2 numbering) */
    case 0x83: {  /* _GETENV: name, env (0 = own), buffer */
        const char *name = ARG_P(0);
        const char *env = ARG_P(4);
        char *buf = ARG_P(8);
        int nlen = (int)strlen(name);
        if (!env)
            env = cur_psp ? cur_psp->env : "";
        if ((unsigned long)env >= 0xC00000UL)
            return -1;
        if (buf)
            buf[0] = 0;
        {
        const char *env_end = env + 4096;
        while (env < env_end && *env) {
            const char *eq = env;
            while (*eq && *eq != '=')
                eq++;
            if (*eq == '=' && eq - env == nlen &&
                !strncasecmp(env, name, nlen)) {
                if (buf)
                    strcpy(buf, eq + 1);
                return 0;
            }
            env = eq;
            while (env < env_end && *env)
                env++;
            env++;
        }
        }
        return -1;
    }
    default:
        if (fn >= 0x100)
            return fefunc(fn - 0x100, regs, frame, args);
        show_unsupported_dos_call(fn);
        return DOS_ERR_INVALID_FN;
    }
}
