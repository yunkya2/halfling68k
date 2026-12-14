| Halfling68k startup: entered from the boot sector at $6800
| (the same load address as HUMAN.SYS).
| D7.w = IOCS pda_mode of the boot drive.
    .text
    .globl      _start
_start:
    | Supervisor stack: below the OS load address $6800,
    | growing toward lower addresses, as in Human68k.
    lea         0x6800, %sp
    move.w      %d7, boot_pda_mode              | save boot drive pda_mode

    | clear BSS
    lea         __bss_start, %a0
    lea         _end, %a1
1:          cmpa.l      %a1, %a0
    bhs         2f
    clr.l       (%a0)+
    bra         1b
2:
    | Clear the Human68k work area $1C00-$1FFF: Halfling does
    | not use it, and programs must not observe values left
    | behind by a previously booted Human68k.
    lea         0x1C00, %a0
    lea         0x2000, %a1
4:          cmpa.l      %a1, %a0
    bhs         5f
    clr.l       (%a0)+
    bra         4b
5:
    jsr         dos_install                     | F-line DOS-call handler
    jsr         main
3:          bra         3b                      | main never returns

    .data
    .globl      boot_pda_mode
boot_pda_mode:
    .word       0x9070                          | default FD0, overwritten at entry
