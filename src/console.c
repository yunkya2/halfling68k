#include "console.h"
#include "dos.h"
#include "minilibc.h"
#include <stdarg.h>

/* Character I/O goes through DOS calls (F-line exception, see
 * dos.h / doscall.s / dos.c), Human68k style. */

void con_putc(int c)
{
    _dos_putchar(c);
}

void con_puts(const char *s)
{
    _dos_print(s);
}

void con_printf(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsprintf(buf, fmt, ap);
    va_end(ap);
    con_puts(buf);
}

int con_getkey(void)
{
    return _dos_inkey();
}

int con_keysns(void)
{
    return _dos_keysns();
}

/* Cursor control has no equivalent in the implemented DOS
 * subset, so it still calls IOCS directly (D0 = function, trap #15). */
void con_cursor_on(void)
{
    register int _d0 __asm__("d0") = 0xAE;    /* IOCS _OS_CURON */
    __asm__ __volatile__("trap #15" : "+d"(_d0) : : "cc", "memory");
}

void con_locate(int x, int y)
{
    register int _d0 __asm__("d0") = 0x23;    /* IOCS _B_LOCATE */
    register int _d1 __asm__("d1") = x;
    register int _d2 __asm__("d2") = y;
    __asm__ __volatile__("trap #15"
                 : "+d"(_d0), "+d"(_d1), "+d"(_d2)
                 :
                 : "cc", "memory");
}

void con_cls(void)
{
    /* IOCS clears the screen and moves the cursor home. */
    con_puts("\x1b[2J");
}

int con_check_ctrl_c(void)
{
    if (con_keysns()) {
        int k = con_getkey();
        if ((k & 0xFF) == 0x03)    /* Ctrl-C */
            return 1;
        /* other keys are discarded during long operations */
    }
    return 0;
}
