/* Console I/O via DOS calls (F-line exception, see doscall.s).
 * Cursor control still goes to IOCS directly, as there is
 * no plain DOS equivalent in the implemented subset. */
#ifndef CONSOLE_H
#define CONSOLE_H

void con_putc(int c);            /* DOS _PUTCHAR ($FF02) */
void con_puts(const char *s);        /* DOS _PRINT ($FF09, SJIS aware) */
void con_printf(const char *fmt, ...);
int con_getkey(void);            /* DOS _INKEY ($FF07): ASCII byte */
int con_keysns(void);            /* DOS _KEYSNS ($FF0B): nonzero if key waiting */
void con_locate(int x, int y);        /* IOCS _B_LOCATE */
void con_cursor_on(void);             /* IOCS _OS_CURON */
void con_cls(void);
int con_check_ctrl_c(void);        /* consume a pending Ctrl-C, return 1 if seen */

#endif
