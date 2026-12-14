/* Halfling68k - standalone FAT OS for X68000.
 *
 * Boots from floppy without Human68k (see boot/boot.s).  All file
 * and character I/O goes through Human68k-style DOS calls (F-line
 * exception, see dos.h / doscall.s / dos.c); the DOS layer uses
 * FatFs (ChaN, R0.15) and IOCS ROM services underneath.
 * Drive A: is the boot floppy, B: is the other one.
 * 2HD media (1024 bytes/sector), FAT12, 8.3 SJIS file names.
 */
#include "console.h"
#include "dos.h"
#include "minilibc.h"

void dos_mem_info(unsigned long *, unsigned long *, unsigned long *);
void dos_table_init(void);

#ifndef VERSION
#define VERSION "0.1"
#endif
#define MAXCOLLECT 64

static unsigned char copybuf[8192];

/* ---------- small helpers ---------- */

static const char *err_text(int err)
{
    switch (err) {
    case 0:                return "OK";
    case DOS_ERR_INVALID_FN:    return "Invalid function";
    case DOS_ERR_NO_FILE:        return "File not found";
    case DOS_ERR_NO_PATH:        return "Path not found";
    case DOS_ERR_TOO_MANY:        return "Too many open files";
    case DOS_ERR_DENIED:        return "Access denied";
    case DOS_ERR_BAD_HANDLE:    return "Invalid handle";
    case DOS_ERR_INVALID_MODE:    return "Invalid open mode";
    case DOS_ERR_INVALID_NAME:    return "Invalid name";
    case DOS_ERR_INVALID_DRIVE:    return "Invalid drive";
    case DOS_ERR_NO_MORE:        return "No more files";
    case DOS_ERR_WRITE_PROTECT:    return "Write protected";
    case DOS_ERR_EXISTS:        return "Already exists";
    case DOS_ERR_DISK_FULL:        return "Disk full";
    case DOS_ERR_SEEK:        return "Seek error";
    case DOS_ERR_DRIVE_NOT_READY:    return "Drive not ready / no FAT filesystem";
    default:            return "Error";
    }
}

static void print_err(int err)
{
    con_printf("Error: %s (%d)\r\n", err_text(err), err);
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

static const char *base_name(const char *path)
{
    const char *sep = last_sep(path);
    if (sep)
        return sep + 1;
    if (path[0] && path[1] == ':')
        return path + 2;
    return path;
}

/* path that names a directory by form alone: "B:", "/", "B:/", "DOCS\".
 * Needed because _CHMOD (like f_stat) cannot report the root/origin
 * directory, so the attribute bit cannot be relied on for those. */
static int is_dir_path(const char *path)
{
    size_t len = strlen(path);
    const char *sep;

    if (len == 2 && path[1] == ':')
        return 1;
    sep = last_sep(path);
    return sep != NULL && sep == path + len - 1;
}

static int has_wildcard(const char *s)
{
    /* '*' and '?' can never be SJIS trail bytes */
    return strchr(s, '*') != NULL || strchr(s, '?') != NULL;
}

/* drive letter ('A'/'B') a path refers to, or 0 for current drive */
static int path_drive(const char *path)
{
    if (path && path[0] && path[1] == ':') {
        int c = path[0];
        if (c >= 'a' && c <= 'z')
            c -= 32;
        if (c == 'A' || c == 'B')
            return c;
    }
    return 0;
}

static int cur_drive_letter(void)
{
    return 'A' + _dos_curdrv();
}

/* attribute of a path via DOS _CHMOD, or negative error */
static int path_attr(const char *path)
{
    return _dos_chmod(path, -1);
}

static int is_dir(const char *path)
{
    int atr;
    if (is_dir_path(path))
        return 1;
    atr = path_attr(path);
    return atr >= 0 && (atr & DOS_ATR_DIR);
}

static int ask_yesno(const char *msg)
{
    int k;
    con_puts(msg);
    for (;;) {
        k = con_getkey() & 0xFF;
        if (k == 'y' || k == 'Y') {
            con_puts("y\r\n");
            return 1;
        }
        if (k == 'n' || k == 'N' || k == 0x03) {
            con_puts("n\r\n");
            return 0;
        }
    }
}

/* join dir + name into buf (dir may be "", "B:", "B:\\SUB", ...) */
static void join_path(char *buf, const char *dir, const char *name)
{
    size_t len;
    strcpy(buf, dir);
    len = strlen(buf);
    if (len > 0 && buf[len - 1] != ':' && buf[len - 1] != '/' &&
        buf[len - 1] != '\\')
        strcat(buf, "/");
    strcat(buf, name);
}

/* split path into dir part (into dirbuf) and name pattern (returned).
 * "B:\\SUB\\*.TXT" -> dir "B:\\SUB", name "*.TXT"
 * "B:*.TXT"       -> dir "B:",     name "*.TXT"
 * "*.TXT"         -> dir ".",      name "*.TXT"  */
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
            /* "B:\\" root: keep the separator */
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

/* collect file names matching a wildcard pattern via _FILES/_NFILES.
 * Returns count, or -1 on error (message printed). */
static char collect_names[MAXCOLLECT][23];    /* 18+3 name + NUL */
static int collect(const char *pattern, int want_dirs)
{
    struct dos_filbuf fb;
    int r, n = 0;

    r = _dos_files(&fb, pattern,
               DOS_ATR_HID | DOS_ATR_SYS |
               (want_dirs ? DOS_ATR_DIR : 0));
    if (r < 0) {
        if (r == DOS_ERR_NO_MORE)
            return 0;
        print_err(r);
        return -1;
    }
    for (;;) {
        int isdir = (fb.atr & DOS_ATR_DIR) != 0;
        if (isdir == want_dirs && n < MAXCOLLECT)
            strcpy(collect_names[n++], fb.name);
        r = _dos_nfiles(&fb);
        if (r < 0)
            break;
    }
    return n;
}

/* ---------- commands ---------- */

static void cmd_help(void)
{
    con_puts(
"Commands:\r\n"
"  DIR [path]        list directory (wildcards OK)   LS = DIR\r\n"
"  CD [path]         change / show current directory\r\n"
"  A:  /  B:         switch drive (A:=boot disk, B:=other floppy)\r\n"
"  TYPE file         display file contents\r\n"
"  COPY src dst      copy file (wildcards OK, dst may be a directory)\r\n"
"  DEL file          delete file (wildcards OK)\r\n"
"  REN old new       rename file or directory\r\n"
"  MKDIR dir         create directory\r\n"
"  RMDIR dir         remove empty directory\r\n"
"  FREE [drive]      show free space\r\n"
"  MEMFREE           show free memory\r\n"
"  RUN file [args]   run .X/.R program (DOS _EXEC)\r\n"
"  CLS               clear screen\r\n"
"  DATE              show date and time\r\n"
"  VER               version\r\n"
"  HELP              this list\r\n"
"Paths use \\ or / as separator. File names are 8.3 (SJIS).\r\n");
}

static void print_entry(const struct dos_filbuf *fb)
{
    int year = 1980 + (fb->date >> 9);
    int mon = (fb->date >> 5) & 0x0F;
    int day = fb->date & 0x1F;
    int hour = fb->time >> 11;
    int min = (fb->time >> 5) & 0x3F;

    if (fb->atr & DOS_ATR_DIR)
        con_printf("%-14s <DIR>      %04d-%02d-%02d %02d:%02d\r\n",
               fb->name, year, mon, day, hour, min);
    else
        con_printf("%-14s %10lu %04d-%02d-%02d %02d:%02d\r\n",
               fb->name, (unsigned long)fb->filelen,
               year, mon, day, hour, min);
}

static void cmd_dir(const char *arg)
{
    char pattern[176];
    char dirbuf[160];
    struct dos_filbuf fb;
    int letter, r, nfile = 0, ndir = 0;
    unsigned long bytes = 0;

    letter = path_drive(arg);
    if (letter == 0)
        letter = cur_drive_letter();

    if (!arg || !*arg) {
        strcpy(pattern, "*");
        strcpy(dirbuf, ".");
    } else if (has_wildcard(arg)) {
        strcpy(pattern, arg);
        split_path(arg, dirbuf);
    } else if (is_dir(arg)) {
        join_path(pattern, arg, "*");
        strcpy(dirbuf, arg);
    } else {
        strcpy(pattern, arg);
        split_path(arg, dirbuf);
    }

    /* volume label via _FILES with the volume attribute */
    {
        char labpat[8];
        labpat[0] = (char)letter;
        labpat[1] = ':';
        labpat[2] = '/';
        labpat[3] = '*';
        labpat[4] = 0;
        r = _dos_files(&fb, labpat, DOS_ATR_VOL);
        if (r >= 0 && (fb.atr & DOS_ATR_VOL))
            con_printf(" Volume in drive %c: %s\r\n",
                   letter, fb.name);
        else
            con_printf(" Volume in drive %c: (no label)\r\n",
                   letter);
        if (r >= 0)
            while (_dos_nfiles(&fb) >= 0)    /* drain search slot */
                ;
    }
    if (!strcmp(dirbuf, ".")) {
        char cwd[160];
        if (_dos_curdir(0, cwd) >= 0)
            con_printf(" Directory of %c:\\%s\r\n\r\n",
                   cur_drive_letter(), cwd);
        else
            con_printf(" Directory of %s\r\n\r\n", dirbuf);
    } else
        con_printf(" Directory of %s\r\n\r\n", dirbuf);

    r = _dos_files(&fb, pattern, DOS_ATR_HID | DOS_ATR_SYS | DOS_ATR_DIR);
    if (r < 0) {
        if (r == DOS_ERR_NO_MORE)
            con_puts("File not found\r\n");
        else
            print_err(r);
    } else {
        for (;;) {
            print_entry(&fb);
            if (fb.atr & DOS_ATR_DIR)
                ndir++;
            else {
                nfile++;
                bytes += fb.filelen;
            }
            if (con_check_ctrl_c()) {
                con_puts("^C\r\n");
                while (_dos_nfiles(&fb) >= 0)
                    ;
                break;
            }
            r = _dos_nfiles(&fb);
            if (r < 0)
                break;
        }
    }

    con_printf(" %8d file(s) %10lu bytes\r\n", nfile, bytes);
    if (ndir)
        con_printf(" %8d dir(s)\r\n", ndir);
    {
        struct dos_freeinf fi;
        if (_dos_dskfre(letter - 'A' + 1, &fi) >= 0)
            con_printf(" %8lu KB free\r\n",
                   (unsigned long)fi.free * fi.sec *
                   (fi.byte / 1024));
    }
}

static void cmd_cd(const char *arg)
{
    char cwd[160];
    int r;

    if (!arg || !*arg) {
        if (_dos_curdir(0, cwd) >= 0)
            con_printf("%c:\\%s\r\n", cur_drive_letter(), cwd);
        return;
    }
    r = _dos_chdir(arg);
    if (r < 0)
        print_err(r);
}

static void cmd_type(const char *arg)
{
    int handle, r, lines = 0, prev_cr = 0;
    /* Output is buffered and sent via DOS _PRINT (con_puts) rather
     * than per-character _PUTCHAR: fewer calls, one stream. */
    static char outbuf[1024];
    int outlen = 0;

    if (!arg || !*arg) {
        con_puts("Usage: TYPE file\r\n");
        return;
    }
    handle = _dos_open(arg, DOS_OPEN_READ);
    if (handle < 0) {
        print_err(handle);
        return;
    }
    for (;;) {
        int i;
        r = _dos_read(handle, copybuf, sizeof copybuf);
        if (r < 0) {
            print_err(r);
            break;
        }
        if (r == 0)
            break;
        for (i = 0; i < r; i++) {
            unsigned char c = copybuf[i];
            if (c == 0x1A)    /* EOF: stop without displaying it */
                goto flush;
            if (c == '\n' && !prev_cr)
                outbuf[outlen++] = '\r';
            outbuf[outlen++] = c ? (char)c : '.';
            prev_cr = (c == '\r');
            if (c == '\n')
                lines++;
            if (outlen > (int)sizeof outbuf - 4 || lines >= 30) {
                outbuf[outlen] = 0;
                con_puts(outbuf);
                outlen = 0;
                if (lines >= 30) {
                    int k;
                    lines = 0;
                    con_puts("--More-- (any key, q=quit)");
                    k = con_getkey() & 0xFF;
                    con_puts("\r                                \r");
                    if (k == 'q' || k == 'Q' || k == 0x03)
                        goto done;
                }
            }
        }
        if (con_check_ctrl_c()) {
            if (outlen) {
                outbuf[outlen] = 0;
                con_puts(outbuf);
                outlen = 0;
            }
            con_puts("^C\r\n");
            break;
        }
    }
flush:
    if (outlen) {
        outbuf[outlen] = 0;
        con_puts(outbuf);
    }
done:
    _dos_close(handle);
    con_puts("\r\n");
}

static int copy_one(const char *src, const char *dst)
{
    int fin, fout, r = 0;
    unsigned long total = 0;

    if (!strcasecmp(src, dst)) {
        con_printf("%s: same file\r\n", src);
        return 0;
    }
    fin = _dos_open(src, DOS_OPEN_READ);
    if (fin < 0) {
        con_printf("%s: ", src);
        print_err(fin);
        return 0;
    }
    fout = _dos_create(dst, DOS_ATR_ARC);
    if (fout < 0) {
        con_printf("%s: ", dst);
        print_err(fout);
        _dos_close(fin);
        return 0;
    }
    for (;;) {
        int br = _dos_read(fin, copybuf, sizeof copybuf);
        if (br < 0) {
            r = br;
            break;
        }
        if (br == 0)
            break;
        r = _dos_write(fout, copybuf, br);
        if (r < 0)
            break;
        if (r < br) {
            r = DOS_ERR_DISK_FULL;    /* short write */
            break;
        }
        total += br;
        if (con_check_ctrl_c()) {
            con_puts("^C\r\n");
            r = DOS_ERR_DENIED;
            break;
        }
    }
    _dos_close(fin);
    _dos_close(fout);
    if (r < 0) {
        print_err(r);
        return 0;
    }
    con_printf("%s -> %s (%lu bytes)\r\n", src, dst, total);
    return 1;
}

static void cmd_copy(const char *src, const char *dst)
{
    char dstpath[176];
    int dst_is_dir;

    if (!src || !*src || !dst || !*dst) {
        con_puts("Usage: COPY src dst\r\n");
        return;
    }
    dst_is_dir = is_dir(dst);

    if (has_wildcard(src)) {
        char dirbuf[160];
        int n, i, done = 0;
        if (!dst_is_dir) {
            con_puts("COPY: destination must be a directory\r\n");
            return;
        }
        split_path(src, dirbuf);
        n = collect(src, 0);
        if (n < 0)
            return;
        if (n == 0) {
            con_puts("No files matched\r\n");
            return;
        }
        for (i = 0; i < n; i++) {
            char srcpath[176];
            int atr;
            join_path(srcpath, dirbuf, collect_names[i]);
            join_path(dstpath, dst, collect_names[i]);
            atr = path_attr(dstpath);
            if (atr >= 0 && !(atr & DOS_ATR_DIR)) {
                char msg[192];
                sprintf(msg, "%s exists. Overwrite? (y/n) ",
                    dstpath);
                if (!ask_yesno(msg))
                    continue;
            }
            done += copy_one(srcpath, dstpath);
        }
        con_printf("%d file(s) copied\r\n", done);
        return;
    }

    if (dst_is_dir)
        join_path(dstpath, dst, base_name(src));
    else
        strcpy(dstpath, dst);

    {
        int atr = path_attr(dstpath);
        if (atr >= 0 && !(atr & DOS_ATR_DIR)) {
            char msg[192];
            sprintf(msg, "%s exists. Overwrite? (y/n) ", dstpath);
            if (!ask_yesno(msg))
                return;
        }
    }
    copy_one(src, dstpath);
}

static void cmd_del(const char *arg)
{
    if (!arg || !*arg) {
        con_puts("Usage: DEL file\r\n");
        return;
    }
    if (has_wildcard(arg)) {
        char dirbuf[160];
        int n, i, done = 0;
        split_path(arg, dirbuf);
        n = collect(arg, 0);
        if (n < 0)
            return;
        if (n == 0) {
            con_puts("No files matched\r\n");
            return;
        }
        if (n > 1) {
            char msg[64];
            sprintf(msg, "Delete %d file(s)? (y/n) ", n);
            if (!ask_yesno(msg))
                return;
        }
        for (i = 0; i < n; i++) {
            char path[176];
            int r;
            join_path(path, dirbuf, collect_names[i]);
            r = _dos_delete(path);
            if (r < 0) {
                con_printf("%s: ", path);
                print_err(r);
            } else {
                con_printf("Deleted %s\r\n", path);
                done++;
            }
        }
        con_printf("%d file(s) deleted\r\n", done);
        return;
    }
    {
        int r = _dos_delete(arg);
        if (r < 0)
            print_err(r);
        else
            con_printf("Deleted %s\r\n", arg);
    }
}

static void cmd_ren(const char *oldname, const char *newname)
{
    int r;
    if (!oldname || !*oldname || !newname || !*newname) {
        con_puts("Usage: REN old new\r\n");
        return;
    }
    r = _dos_rename(oldname, newname);
    if (r < 0)
        print_err(r);
}

static void cmd_mkdir(const char *arg)
{
    int r;
    if (!arg || !*arg) {
        con_puts("Usage: MKDIR dir\r\n");
        return;
    }
    r = _dos_mkdir(arg);
    if (r < 0)
        print_err(r);
}

static void cmd_rmdir(const char *arg)
{
    int atr, r;
    if (!arg || !*arg) {
        con_puts("Usage: RMDIR dir\r\n");
        return;
    }
    atr = path_attr(arg);
    if (atr < 0 || !(atr & DOS_ATR_DIR)) {
        con_puts("Not a directory\r\n");
        return;
    }
    r = _dos_rmdir(arg);
    if (r < 0)
        print_err(r);
}

/* drive letter argument: "B", "B:", or NULL for current drive */
static int drive_arg(const char *arg)
{
    int letter = path_drive(arg);
    if (letter == 0 && arg && arg[0] && !arg[1]) {
        letter = arg[0];
        if (letter >= 'a' && letter <= 'z')
            letter -= 32;
    }
    if (letter == 0)
        letter = cur_drive_letter();
    return letter;
}

static void cmd_free(const char *arg)
{
    int letter = drive_arg(arg);
    struct dos_freeinf fi;
    int r;

    if (letter < 'A' || letter > 'B') {
        con_puts("Invalid drive\r\n");
        return;
    }
    r = _dos_dskfre(letter - 'A' + 1, &fi);
    if (r < 0) {
        print_err(r);
        return;
    }
    con_printf("Drive %c: %lu KB free / %lu KB total\r\n", letter,
           (unsigned long)fi.free * fi.sec * (fi.byte / 1024),
           (unsigned long)fi.max * fi.sec * (fi.byte / 1024));
}

/* run an .X program via DOS _EXEC; args is the command line string */
static int run_program(const char *file, const char *args)
{
    static struct dos_comline comline;
    int len = args ? (int)strlen(args) : 0;
    int r;

    if (len > 253)
        len = 253;
    /* Human68k command line: leading space, CR terminated */
    comline.len = (unsigned char)(len + 1);
    comline.buffer[0] = ' ';
    memcpy(comline.buffer + 1, args ? args : "", len);
    comline.buffer[len + 1] = 0;
    r = _dos_loadexec(file, &comline, NULL);
    if (r < 0)
        print_err(r);
    return r;
}

static void run_batch(const char *file, const char *args);
static int has_ext(const char *file, const char *ext);
static void cmd_run(const char *file, const char *args)
{
    if (!file || !*file) {
        con_puts("Usage: RUN file [args]\r\n");
        return;
    }
    if (has_ext(file, "BAT"))
        run_batch(file, args);
    else
        run_program(file, args);
}

static void cmd_date(void)
{
    int date = _dos_getdate();
    int time = _dos_gettime();
    con_printf("%04d-%02d-%02d %02d:%02d:%02d\r\n",
           1980 + (date >> 9), (date >> 5) & 0x0F, date & 0x1F,
           time >> 11, (time >> 5) & 0x3F, (time & 0x1F) * 2);
}

/* ---------- line input and dispatch ---------- */

static void read_line(char *buf, int maxlen)
{
    int len = 0;
    for (;;) {
        int k = con_getkey();
        int c = k & 0xFF;
        if (c == '\r' || c == '\n') {
            con_puts("\r\n");
            buf[len] = 0;
            return;
        }
        if (c == 0x03) {    /* Ctrl-C */
            con_puts("^C\r\n");
            buf[0] = 0;
            return;
        }
        if (c == 0x08 || c == 0x7F) {    /* BS / DEL */
            if (len > 0) {
                len--;
                con_puts("\b \b");
            }
            continue;
        }
        if (c >= 0x20 && c < 0x7F && len < maxlen - 1) {
            buf[len++] = (char)c;
            con_putc(c);
        }
    }
}

static void print_prompt(void)
{
    char cwd[160];
    if (_dos_curdir(0, cwd) < 0)
        strcpy(cwd, "");
    con_printf("%c:\\%s> ", cur_drive_letter(), cwd);
}

static void dispatch(char *line);
static int batch_depth;
static int batch_echo = 1;

/* Run a .BAT file: each line is dispatched as a shell command.
 * %0 is the batch file name, %1-%9 are its arguments. */
static void run_batch(const char *file, const char *args)
{
    static char bufs[4][4096];
    static char lines[4][256];
    char *buf, *line;
    char argv[10][64];
    int argc = 0, h, n, i, len, depth = batch_depth;

    if (depth >= 4) {
        con_puts("Batch nesting too deep\r\n");
        return;
    }
    buf = bufs[depth];
    line = lines[depth];
    strncpy(argv[0], file, sizeof argv[0] - 1);
    argv[0][sizeof argv[0] - 1] = 0;
    if (args) {
        const char *p = args;
        while (*p && argc < 9) {
            int j = 0;
            while (*p == ' ' || *p == '\t')
                p++;
            if (!*p)
                break;
            while (*p && *p != ' ' && *p != '\t' &&
                   j < (int)sizeof argv[0] - 1)
                argv[argc + 1][j++] = *p++;
            argv[argc + 1][j] = 0;
            argc++;
            while (*p && *p != ' ' && *p != '\t')
                p++;
        }
    }
    h = _dos_open(file, DOS_OPEN_READ);
    if (h < 0) {
        print_err(h);
        return;
    }
    n = _dos_read(h, buf, 4095);
    _dos_close(h);
    if (n <= 0)
        return;
    buf[n] = 0;
    batch_depth++;
    len = 0;
    for (i = 0; i <= n; i++) {
        char c = buf[i];
        if (c == '\r' || c == '\n' || c == 0x1A || c == 0) {
            if (len > 0) {
                char expanded[160];
                int j, k = 0;
                line[len] = 0;
                for (j = 0; line[j] && k < 159; j++) {
                    if (line[j] == '%' && line[j + 1] >= '0' &&
                        line[j + 1] <= '9') {
                        int idx = line[j + 1] - '0';
                        const char *v = idx <= argc ? argv[idx] : "";
                        while (*v && k < 159)
                            expanded[k++] = *v++;
                        j++;
                    } else
                        expanded[k++] = line[j];
                }
                expanded[k] = 0;
                if (batch_echo) {
                    print_prompt();
                    con_printf("%s\r\n", expanded);
                }
                dispatch(expanded);
                len = 0;
            }
            if (c == 0x1A || c == 0)
                break;
        } else if (len < 159) {
            line[len++] = c;
        }
    }
    batch_depth--;
}

static int has_ext(const char *file, const char *ext)
{
    const char *dot = NULL, *p;
    for (p = file; *p; p++)
        if (*p == '.')
            dot = p;
    return dot && !strcasecmp(dot + 1, ext);
}

/* split line into command and up to two arguments (in place) */
static void dispatch(char *line)
{
    char *p = line, *cmd, *arg1 = NULL, *arg2 = NULL;

    while (*p == ' ' || *p == '\t')
        p++;
    if (*p == '@')
        p++;    /* batch line: suppress echo */
    if (!*p)
        return;
    cmd = p;
    while (*p && *p != ' ' && *p != '\t')
        p++;
    if (*p) {
        *p++ = 0;
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p) {
            arg1 = p;
            while (*p && *p != ' ' && *p != '\t')
                p++;
            if (*p) {
                *p++ = 0;
                while (*p == ' ' || *p == '\t')
                    p++;
                if (*p)
                    arg2 = p;
            }
        }
    }

    /* drive switch "A:" / "B:" */
    if (cmd[0] && cmd[1] == ':' && cmd[2] == 0) {
        int letter = cmd[0];
        int r;
        if (letter >= 'a' && letter <= 'z')
            letter -= 32;
        if (letter != 'A' && letter != 'B') {
            con_puts("Invalid drive\r\n");
            return;
        }
        r = _dos_chgdrv(letter - 'A');
        if (r < 0)
            con_printf("Drive %c: cannot mount (%s)\r\n",
                   letter, err_text(r));
        return;
    }

    if (!strcasecmp(cmd, "REM"))
        return;
    else if (!strcasecmp(cmd, "ECHO")) {
        if (arg1 && !strcasecmp(arg1, "ON"))
            batch_echo = 1;
        else if (arg1 && !strcasecmp(arg1, "OFF"))
            batch_echo = 0;
        else if (arg1)
            con_printf("%s%s%s\r\n", arg1, arg2 ? " " : "",
                       arg2 ? arg2 : "");
        else
            con_printf("ECHO is %s\r\n", batch_echo ? "ON" : "OFF");
    }
    else if (!strcasecmp(cmd, "PAUSE")) {
        con_puts("Press any key to continue . . .");
        con_getkey();
        con_puts("\r\n");
    }
    else if (!strcasecmp(cmd, "HELP") || !strcmp(cmd, "?"))
        cmd_help();
    else if (!strcasecmp(cmd, "DIR") || !strcasecmp(cmd, "LS"))
        cmd_dir(arg1);
    else if (!strcasecmp(cmd, "CD") || !strcasecmp(cmd, "CHDIR"))
        cmd_cd(arg1);
    else if (!strcasecmp(cmd, "TYPE") || !strcasecmp(cmd, "CAT"))
        cmd_type(arg1);
    else if (!strcasecmp(cmd, "COPY") || !strcasecmp(cmd, "CP"))
        cmd_copy(arg1, arg2);
    else if (!strcasecmp(cmd, "DEL") || !strcasecmp(cmd, "RM") ||
         !strcasecmp(cmd, "ERASE"))
        cmd_del(arg1);
    else if (!strcasecmp(cmd, "REN") || !strcasecmp(cmd, "RENAME") ||
         !strcasecmp(cmd, "MV"))
        cmd_ren(arg1, arg2);
    else if (!strcasecmp(cmd, "MKDIR") || !strcasecmp(cmd, "MD"))
        cmd_mkdir(arg1);
    else if (!strcasecmp(cmd, "RMDIR") || !strcasecmp(cmd, "RD"))
        cmd_rmdir(arg1);
    else if (!strcasecmp(cmd, "FREE") || !strcasecmp(cmd, "DF"))
        cmd_free(arg1);
    else if (!strcasecmp(cmd, "MEMFREE")) {
        unsigned long total, freeb, largest;
        dos_mem_info(&total, &freeb, &largest);
        con_printf("Memory: %lu KB free / %lu KB total, "
                   "largest block %lu KB\r\n",
                   freeb / 1024, total / 1024, largest / 1024);
    }
    else if (!strcasecmp(cmd, "CLS"))
        con_cls();
    else if (!strcasecmp(cmd, "DATE") || !strcasecmp(cmd, "TIME"))
        cmd_date();
    else if (!strcasecmp(cmd, "RUN"))
        cmd_run(arg1, arg2);
    else if (!strcasecmp(cmd, "VER"))
        con_printf("Halfling68k for X680x0 version %s\r\n", VERSION);
    else {
        /* COMMAND.X style: try to run it as an .X program */
        char prog[176];
        char args[160];
        args[0] = 0;
        if (arg1) {
            strcpy(args, arg1);
            if (arg2) {
                strcat(args, " ");
                strcat(args, arg2);
            }
        }
        if (strchr(cmd, '.'))
            strcpy(prog, cmd);
        else {
            strcpy(prog, cmd);
            strcat(prog, ".X");
        }
        if (path_attr(prog) < 0 && !strchr(cmd, '.')) {
            strcpy(prog, cmd);
            strcat(prog, ".R");
        }
        if (path_attr(prog) < 0 && !strchr(cmd, '.')) {
            strcpy(prog, cmd);
            strcat(prog, ".BAT");
        }
        if (path_attr(prog) >= 0 && has_ext(prog, "BAT"))
            run_batch(prog, args);
        else if (path_attr(prog) >= 0)
            run_program(prog, args);
        else
            con_printf("Unknown command: %s (HELP for list)\r\n",
                   cmd);
    }
}

/* Run AUTOEXEC.BAT from the boot drive if present, COMMAND.X style: each line is
   echoed after the prompt and dispatched as a shell command. */
static void run_autoexec(int boot_idx)
{
    static char buf[1024];
    static char line[160];
    char path[16];
    int h, n, i, len;

    path[0] = 'A' + boot_idx;
    path[1] = ':';
    path[2] = '\\';
    strcpy(path + 3, "AUTOEXEC.BAT");
    h = _dos_open(path, DOS_OPEN_READ);
    if (h < 0)
        return;
    n = _dos_read(h, buf, sizeof buf - 1);
    _dos_close(h);
    if (n <= 0)
        return;
    buf[n] = 0;
    len = 0;
    for (i = 0; i <= n; i++) {
        char c = buf[i];
        if (c == '\r' || c == '\n' || c == 0x1A || c == 0) {
            if (len > 0) {
                line[len] = 0;
                print_prompt();
                con_printf("%s\r\n", line);
                dispatch(line);
                len = 0;
            }
            if (c == 0x1A || c == 0)
                break;
        } else if (len < (int)sizeof line - 1) {
            line[len++] = c;
        }
    }
}

int main(void)
{
    static char line[160];
    int r;

    dos_table_init();
    con_cursor_on();
    con_puts("\x1b[2J\x1b[1mHalfling68k for X680x0\x1b[m version " VERSION "\r\n"
         "Copyright 2026 Yuichi Nakamura (@yunkya2)\r\n"
         "Based upon FatFs R0.15 by ChaN\r\n\r\n");

    {
        extern unsigned short boot_pda_mode;
        int boot = (boot_pda_mode >> 8) & 0xFF;
        int boot_idx = boot == 0x91 ? 1 : 0;    /* A:=FD0, B:=FD1 */

        r = _dos_chgdrv(boot_idx);    /* current drive = boot drive */
        if (r < 0)
            con_printf("Drive %c: cannot mount (%s)\r\n",
                   'A' + boot_idx, err_text(r));
        else
            run_autoexec(boot_idx);
    }

    for (;;) {
        print_prompt();
        read_line(line, sizeof line);
        dispatch(line);
    }
    return 0;
}
