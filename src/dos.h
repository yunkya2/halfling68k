/* Halfling68k DOS-call client API.
 *
 * Human68k-style DOS calls via F-line instructions ($FFxx), trapped
 * by the handler in doscall.s and served by dos.c on top of FatFs
 * and IOCS.  Arguments are pushed on the stack (first argument at
 * the lowest address), the caller cleans up, the result is in D0
 * (negative = error), all other registers are preserved.
 *
 * Implemented subset (function numbers as in Human68k):
 *   character I/O: _GETCHAR _PUTCHAR _INPOUT _INKEY _GETC _PRINT
 *                  _KEYSNS _KFLUSH _CONCTRL
 *   file I/O:      _MKDIR _RMDIR _CHDIR _CREATE _OPEN _CLOSE _READ
 *                  _WRITE _DELETE _SEEK _CHMOD _CURDIR _FILES
 *                  _NFILES _RENAME _FILEDATE _NEWFILE
 *   drive/misc:    _CHGDRV _CURDRV _DSKFRE _GETDATE _GETTIME
 *                  _VERNUM _FFLUSH _EXIT _EXIT2 _WAIT
 *   memory/exec:   _MALLOC _MFREE _SETBLOCK _EXEC (modes 0-4)
 *                  _GETPDB _SETPDB _INTVCS _INTVCG _SUPER
 * File handles 0-4 are the standard devices; files start at 5.
 */
#ifndef HALFLING68K_DOS_H
#define HALFLING68K_DOS_H

/* file attributes (same bits as FAT / Human68k) */
#define DOS_ATR_RDO    0x01
#define DOS_ATR_HID    0x02
#define DOS_ATR_SYS    0x04
#define DOS_ATR_VOL    0x08
#define DOS_ATR_DIR    0x10
#define DOS_ATR_ARC    0x20

/* _OPEN modes */
#define DOS_OPEN_READ    0
#define DOS_OPEN_WRITE    1
#define DOS_OPEN_RW    2

/* _SEEK modes */
#define DOS_SEEK_SET    0
#define DOS_SEEK_CUR    1
#define DOS_SEEK_END    2

/* error codes (negative return values, Human68k numbering) */
#define DOS_ERR_INVALID_FN    (-1)    /* invalid function number */
#define DOS_ERR_NO_FILE        (-2)    /* file not found */
#define DOS_ERR_NO_PATH        (-3)    /* directory not found */
#define DOS_ERR_TOO_MANY    (-4)    /* too many open files */
#define DOS_ERR_DENIED        (-5)    /* access denied */
#define DOS_ERR_BAD_HANDLE    (-6)    /* invalid handle */
#define DOS_ERR_INVALID_MODE    (-12)    /* invalid open mode */
#define DOS_ERR_INVALID_NAME    (-13)    /* invalid file name */
#define DOS_ERR_INVALID_DRIVE    (-15)    /* invalid drive */
#define DOS_ERR_NO_MORE        (-18)    /* no more files */
#define DOS_ERR_WRITE_PROTECT    (-19)    /* write protected */
#define DOS_ERR_EXISTS        (-21)    /* file already exists */
#define DOS_ERR_DISK_FULL    (-23)    /* disk full */
#define DOS_ERR_SEEK        (-25)    /* cannot seek there */
#define DOS_ERR_IOCTRL        (-17)    /* device cannot IOCTRL */
#define DOS_ERR_DRIVE_NOT_READY    (-32)    /* drive not ready / no filesystem */

/* _FILES/_NFILES result buffer (layout as in Human68k dos.h) */
struct dos_filbuf {
    unsigned char    searchatr;
    unsigned char    driveno;
    unsigned long    dirsec;
    unsigned short    dirlft;
    unsigned short    dirpos;
    char        filename[8];
    char        ext[3];
    unsigned char    atr;
    unsigned short    time;
    unsigned short    date;
    unsigned int    filelen;
    char        name[23];
} __attribute__((__packed__, __aligned__(2)));

/* _DSKFRE result buffer */
struct dos_freeinf {
    unsigned short    free;    /* free clusters */
    unsigned short    max;    /* total clusters */
    unsigned short    sec;    /* sectors per cluster */
    unsigned short    byte;    /* bytes per sector */
};

/* command line passed to _EXEC (also pointed to by PSP) */
struct dos_comline {
    unsigned char    len;
    char        buffer[255];
};

/* process management pointer (PSP), layout as in Human68k dos.h.
 * The PSP sits 16 bytes after the memory block header (MCB);
 * the program image starts 256 bytes after the MCB. */
struct dos_psp {
    char        *env;
    void        *exit;
    void        *ctrlc;
    void        *errexit;
    struct dos_comline *comline;
    unsigned char    handle[12];
    void        *bss;
    void        *heap;
    void        *stack;
    void        *usp;
    void        *ssp;
    unsigned short    sr;
    unsigned short    abort_sr;
    void        *abort_ssp;
    void        *trap10;
    void        *trap11;
    void        *trap12;
    void        *trap13;
    void        *trap14;
    unsigned int    osflg;
    unsigned char    reserve_1[28];
    char        exe_path[68];
    char        exe_name[24];
    char        reserve_2[36];
};

/* ---- F-line call wrappers ---- */

#define DOS_CALL0(op)                        \
    ({ register int _d0 __asm__("d0");            \
       __asm__ __volatile__(".word " #op            \
        : "=d"(_d0) : : "cc", "memory");        \
       _d0; })

#define DOS_CALL_W(op, a)                    \
    ({ register int _d0 __asm__("d0");            \
       __asm__ __volatile__(                \
        "move.w %1,%%sp@-\n\t.word " #op "\n\t"        \
        "addq.l #2,%%sp"                \
        : "=d"(_d0) : "d"(a) : "cc", "memory");        \
       _d0; })

#define DOS_CALL_WW(op, a, b)                    \
    ({ register int _d0 __asm__("d0");            \
       __asm__ __volatile__(                \
        "move.w %2,%%sp@-\n\tmove.w %1,%%sp@-\n\t"    \
        ".word " #op "\n\taddq.l #4,%%sp"        \
        : "=d"(_d0) : "d"(a), "d"(b)            \
        : "cc", "memory");                \
       _d0; })

#define DOS_CALL_WWW(op, a, b, c)                \
    ({ register int _d0 __asm__("d0");            \
       __asm__ __volatile__(                \
        "move.w %3,%%sp@-\n\tmove.w %2,%%sp@-\n\t"    \
        "move.w %1,%%sp@-\n\t.word " #op "\n\t"        \
        "addq.l #6,%%sp"                \
        : "=d"(_d0) : "d"(a), "d"(b), "d"(c)        \
        : "cc", "memory");                \
       _d0; })

#define DOS_CALL_L(op, a)                    \
    ({ register int _d0 __asm__("d0");            \
       __asm__ __volatile__(                \
        "move.l %1,%%sp@-\n\t.word " #op "\n\t"        \
        "addq.l #4,%%sp"                \
        : "=d"(_d0) : "a"(a) : "cc", "memory");        \
       _d0; })

#define DOS_CALL_LW(op, a, b)                    \
    ({ register int _d0 __asm__("d0");            \
       __asm__ __volatile__(                \
        "move.w %2,%%sp@-\n\tmove.l %1,%%sp@-\n\t"    \
        ".word " #op "\n\taddq.l #6,%%sp"        \
        : "=d"(_d0) : "a"(a), "d"(b) : "cc", "memory");    \
       _d0; })

#define DOS_CALL_WL(op, a, b)                    \
    ({ register int _d0 __asm__("d0");            \
       __asm__ __volatile__(                \
        "move.l %2,%%sp@-\n\tmove.w %1,%%sp@-\n\t"    \
        ".word " #op "\n\taddq.l #6,%%sp"        \
        : "=d"(_d0) : "d"(a), "a"(b) : "cc", "memory");    \
       _d0; })

#define DOS_CALL_LL(op, a, b)                    \
    ({ register int _d0 __asm__("d0");            \
       __asm__ __volatile__(                \
        "move.l %2,%%sp@-\n\tmove.l %1,%%sp@-\n\t"    \
        ".word " #op "\n\taddq.l #8,%%sp"        \
        : "=d"(_d0) : "a"(a), "a"(b) : "cc", "memory"); \
       _d0; })

#define DOS_CALL_WLL(op, a, b, c)                \
    ({ register int _d0 __asm__("d0");            \
       __asm__ __volatile__(                \
        "move.l %3,%%sp@-\n\tmove.l %2,%%sp@-\n\t"    \
        "move.w %1,%%sp@-\n\t.word " #op "\n\t"        \
        "lea 10(%%sp),%%sp"                \
        : "=d"(_d0) : "d"(a), "a"(b), "d"(c)        \
        : "cc", "memory");                \
       _d0; })

#define DOS_CALL_LLW(op, a, b, c)                \
    ({ register int _d0 __asm__("d0");            \
       __asm__ __volatile__(                \
        "move.w %3,%%sp@-\n\tmove.l %2,%%sp@-\n\t"    \
        "move.l %1,%%sp@-\n\t.word " #op "\n\t"        \
        "lea 10(%%sp),%%sp"                \
        : "=d"(_d0) : "a"(a), "a"(b), "d"(c)        \
        : "cc", "memory");                \
       _d0; })

#define DOS_CALL_WLW(op, a, b, c)                \
    ({ register int _d0 __asm__("d0");            \
       __asm__ __volatile__(                \
        "move.w %3,%%sp@-\n\tmove.l %2,%%sp@-\n\t"    \
        "move.w %1,%%sp@-\n\t.word " #op "\n\t"        \
        "addq.l #8,%%sp"                \
        : "=d"(_d0) : "d"(a), "d"(b), "d"(c)        \
        : "cc", "memory");                \
       _d0; })

#define DOS_CALL_WLLL(op, a, b, c, d)                \
    ({ register int _d0 __asm__("d0");            \
       __asm__ __volatile__(                \
        "move.l %4,%%sp@-\n\tmove.l %3,%%sp@-\n\t"    \
        "move.l %2,%%sp@-\n\tmove.w %1,%%sp@-\n\t"    \
        ".word " #op "\n\tlea 14(%%sp),%%sp"        \
        : "=d"(_d0) : "d"(a), "a"(b), "a"(c), "a"(d)    \
        : "cc", "memory");                \
       _d0; })

/* character I/O */
static inline int _dos_getchar(void)        { return DOS_CALL0(0xFF01); }
static inline int _dos_putchar(int c)        { return DOS_CALL_W(0xFF02, c); }
static inline int _dos_inpout(int c)        { return DOS_CALL_W(0xFF06, c); }
static inline int _dos_inkey(void)        { return DOS_CALL0(0xFF07); }
static inline int _dos_getc(void)        { return DOS_CALL0(0xFF08); }
static inline int _dos_print(const char *s)    { return DOS_CALL_L(0xFF09, s); }
static inline int _dos_keysns(void)        { return DOS_CALL0(0xFF0B); }
static inline int _dos_kflush(int mode)        { return DOS_CALL_W(0xFF0C, mode); }
/* _CONCTRL: modes 4,5,17,18 have no extra argument. */
static inline int _dos_conctrl0(int mode)    { return DOS_CALL_W(0xFF23, mode); }
static inline int _dos_conctrlw(int mode, int value)
                        { return DOS_CALL_WW(0xFF23, mode, value); }
static inline int _dos_conctrlp(int mode, const char *text)
                        { return DOS_CALL_WL(0xFF23, mode, text); }
static inline int _dos_conctrlxy(int x, int y)
                        { return DOS_CALL_WWW(0xFF23, 3, x, y); }
static inline int _dos_conctrlscroll(int first, int count)
                        { return DOS_CALL_WWW(0xFF23, 15, first, count); }

/* drive / misc */
static inline int _dos_fflush(void)        { return DOS_CALL0(0xFF0D); }
static inline int _dos_chgdrv(int drv)        { return DOS_CALL_W(0xFF0E, drv); } /* 0=A, 1=B */
static inline int _dos_curdrv(void)        { return DOS_CALL0(0xFF19); }        /* 0=A, 1=B */
static inline int _dos_getdate(void)        { return DOS_CALL0(0xFF2A); }
static inline int _dos_gettime(void)        { return DOS_CALL0(0xFF2C); }
static inline int _dos_vernum(void)        { return DOS_CALL0(0xFF30); }
static inline int _dos_dskfre(int drv, struct dos_freeinf *buf)
                        { return DOS_CALL_WL(0xFF36, drv, buf); } /* drv 0=current,1=A,2=B */

/* file I/O */
static inline int _dos_mkdir(const char *name)    { return DOS_CALL_L(0xFF39, name); }
static inline int _dos_rmdir(const char *name)    { return DOS_CALL_L(0xFF3A, name); }
static inline int _dos_chdir(const char *name)    { return DOS_CALL_L(0xFF3B, name); }
static inline int _dos_create(const char *name, int atr)
                        { return DOS_CALL_LW(0xFF3C, name, atr); }
static inline int _dos_open(const char *name, int mode)
                        { return DOS_CALL_LW(0xFF3D, name, mode); }
static inline int _dos_close(int handle)    { return DOS_CALL_W(0xFF3E, handle); }
static inline int _dos_read(int handle, void *buf, int len)
                        { return DOS_CALL_WLL(0xFF3F, handle, buf, len); }
static inline int _dos_write(int handle, const void *buf, int len)
                        { return DOS_CALL_WLL(0xFF40, handle, buf, len); }
static inline int _dos_delete(const char *name)    { return DOS_CALL_L(0xFF41, name); }
static inline int _dos_seek(int handle, int offset, int mode)
                        { return DOS_CALL_WLW(0xFF42, handle, offset, mode); }
static inline int _dos_chmod(const char *name, int atr)
                        { return DOS_CALL_LW(0xFF43, name, atr); }
static inline int _dos_curdir(int drv, char *buf)
                        { return DOS_CALL_WL(0xFF47, drv, buf); } /* drv 0=current,1=A,2=B */
static inline int _dos_files(struct dos_filbuf *buf, const char *name, int atr)
                        { return DOS_CALL_LLW(0xFF4E, buf, name, atr); }
static inline int _dos_nfiles(struct dos_filbuf *buf)
                        { return DOS_CALL_L(0xFF4F, buf); }
static inline int _dos_rename(const char *oldname, const char *newname)
                        { return DOS_CALL_LL(0xFF86, oldname, newname); }
static inline int _dos_filedate(int handle, int datetime)
                        { return DOS_CALL_WL(0xFF87, handle, (void *)datetime); }
static inline int _dos_newfile(const char *name, int atr)
                        { return DOS_CALL_LW(0xFF8B, name, atr); }

/* memory / exec */
static inline int _dos_super(int stack)        { return DOS_CALL_L(0xFF20, (void *)stack); }
static inline void *_dos_intvcs(int intno, void *addr)
                        { return (void *)DOS_CALL_WL(0xFF25, intno, addr); }
static inline void *_dos_intvcg(int intno)    { return (void *)DOS_CALL_W(0xFF35, intno); }
static inline void *_dos_malloc(int len)    { return (void *)DOS_CALL_L(0xFF48, (void *)len); }
static inline int _dos_mfree(void *ptr)        { return DOS_CALL_L(0xFF49, ptr); }
static inline int _dos_setblock(void *ptr, int len)
                        { return DOS_CALL_LL(0xFF4A, ptr, (void *)len); }
static inline int _dos_exec2(int mode, const void *arg1, const void *arg2,
                 const void *arg3)
                        { return DOS_CALL_WLLL(0xFF4B, mode, arg1, arg2, arg3); }
static inline int _dos_loadexec(const char *file,
                const struct dos_comline *cmdline,
                const char *envptr)
                        { return DOS_CALL_WLLL(0xFF4B, 0, file, cmdline, envptr); }
static inline int _dos_load(const char *file,
                const struct dos_comline *cmdline,
                const char *envptr)
                        { return DOS_CALL_WLLL(0xFF4B, 1, file, cmdline, envptr); }
static inline int _dos_execonly(void *execadr)
                        { return DOS_CALL_WL(0xFF4B, 4, execadr); }
static inline int _dos_exit2(int code)        { return DOS_CALL_W(0xFF4C, code); }
static inline int _dos_wait(void)        { return DOS_CALL0(0xFF4D); }
static inline struct dos_psp *_dos_getpdb(void)    { return (struct dos_psp *)DOS_CALL0(0xFF81); }
static inline int _dos_setpdb(struct dos_psp *psp)
                        { return DOS_CALL_L(0xFF80, psp); }

#endif
