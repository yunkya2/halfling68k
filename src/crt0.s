| Halfling68k startup: entered from the boot sector at $6800
| (the same load address as HUMAN.SYS).
| D7.w = IOCS pda_mode of the boot drive.
    .text
    .globl    _start
_start:
    | Shell stack: bottom (end) of the 64 KiB block that
    | mem_init() allocates for the shell at mem_start()
    | (= align(_end + 32 KiB, 8 KiB)); child processes are
    | allocated from the free memory after that block.
    lea    _end, %sp
    adda.l    #0x8000, %sp
    move.l    %sp, %d0
    addi.l    #0x1FFF, %d0
    andi.l    #0xFFFFE000, %d0
    movea.l    %d0, %sp
    adda.l    #0x10000, %sp
    move.w    %d7, boot_pda_mode    | save boot drive pda_mode

    | clear BSS
    lea    __bss_start, %a0
    lea    _end, %a1
1:    cmpa.l    %a1, %a0
    bhs    2f
    clr.l    (%a0)+
    bra    1b
2:
    jsr    dos_install        | F-line DOS-call handler
    jsr    main
3:    bra    3b            | main never returns

    .data
    .globl    boot_pda_mode
boot_pda_mode:
    .word    0x9070            | default FD0, overwritten at entry
