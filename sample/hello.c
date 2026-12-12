/* Sample program for Halfling68k's DOS _EXEC.
 * Build: m68k-xelf-gcc -O2 -o hello.x hello.c
 * Run from Halfling68k: RUN HELLO.X [arg]  (or just HELLO [arg]) */
#include <x68k/dos.h>

int main(int argc, char **argv)
{
    _dos_print("Hello from HELLO.X\r\n");
    if (argc > 1) {
        _dos_print("arg1=");
        _dos_print(argv[1]);
        _dos_print("\r\n");
    }
    return 7;
}
