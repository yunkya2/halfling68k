| Halfling68k boot sector for X68000 (2HD, 1024 bytes/sector)
|
| The IPL ROM loads this sector at $2000 and jumps to it.
| The shell program is a normal FAT file, HALFLING.SYS, in the root
| directory.  This boot code reads the BPB, loads the root directory
| to $3000, searches it for HALFLING.SYS, then loads the file from
| its first cluster for its file length (the file is assumed to be
| allocated contiguously, as HUMAN.SYS is) to $6800 via IOCS
| _B_READ and jumps there.
| On entry to the shell, D7.w holds the IOCS pda_mode of the boot drive.

    .text
    .globl      _start
_start:
    bra.s       code                            | 0x00: m68k BRA.S
    .byte       0x90                            | 0x02: padding (as in Human68k IPL)
    .ascii      "HALFLING"                      | 0x03: OEM name

    | ---- BPB (little endian fields, written as raw bytes) ----
    .byte       0x00, 0x04                      | 0x0B bytes/sector = 1024
    .byte       1                               | 0x0D sectors/cluster = 1
    .byte       1, 0                            | 0x0E reserved sectors = 1
    .byte       2                               | 0x10 number of FATs = 2
    .byte       0xC0, 0x00                      | 0x11 root entries = 192
    .byte       0xD0, 0x04                      | 0x13 total sectors = 1232
    .byte       0xFE                            | 0x15 media descriptor
    .byte       2, 0                            | 0x16 sectors/FAT = 2
    .byte       8, 0                            | 0x18 sectors/track = 8
    .byte       2, 0                            | 0x1A heads = 2
    .byte       0, 0, 0, 0                      | 0x1C hidden sectors = 0
    .byte       0, 0, 0, 0                      | 0x20 total sectors 32 = 0
    | ---- EBPB ----
    .byte       0                               | 0x24 drive number
    .byte       0                               | 0x25 reserved
    .byte       0x29                            | 0x26 boot signature
    .byte       0x68, 0x00, 0x12, 0x09          | 0x27 volume ID
    .ascii      "HALFLING   "                   | 0x2B volume label (11)
    .ascii      "FAT12   "                      | 0x36 file system type (8)
    .byte       0, 0                            | 0x3E padding
    | ---- code (offset 0x40) ----
code:
    movea.l     #0x2000, %sp                    | stack below boot sector
    lea         msg_load(%pc), %a1
    moveq       #0x21, %d0                      | IOCS _B_PRINT
    trap        #15

    moveq       #-114, %d0                      | IOCS _BOOTINF (0x8E)
    trap        #15                             | D0.b = boot PDA
    moveq       #0x70, %d7                      | mode: MFM | retry | seek
    lslw        #8, %d0
    orw         %d0, %d7                        | D7.w = pda_mode

    | ---- BPB: root directory and data area LBAs ----
    lea         0x2000, %a0                     | boot sector / BPB base
    moveq       #0, %d5
    move.w      14(%a0), %d5                    | reserved sectors (LE)
    rorw        #8, %d5
    moveq       #0, %d0
    move.b      16(%a0), %d0                    | number of FATs
    moveq       #0, %d1
    move.w      22(%a0), %d1                    | sectors per FAT (LE)
    rorw        #8, %d1
    mulu        %d1, %d0
    add.l       %d0, %d5                        | D5 = root directory LBA
    moveq       #0, %d6
    move.b      17(%a0), %d6                    | root entries (LE, unaligned)
    moveq       #0, %d0
    move.b      18(%a0), %d0
    lslw        #8, %d0
    orw         %d0, %d6
    move.l      %d6, %d3                        | D3 = root entry count
    lsr.l       #5, %d6                         | root sectors = entries*32/1024
    move.l      %d5, %a4
    adda.l      %d6, %a4                        | A4 = data area LBA

    | ---- load root directory to $3000 ----
    movea.l     #0x3000, %a2
1:          bsr         read_sector             | D5 = LBA, A2 = buffer
    adda.l      #1024, %a2
    addq.l      #1, %d5
    subq.l      #1, %d6
    bne         1b

    | ---- search root directory for HALFLING.SYS ----
    movea.l     #0x3000, %a3
2:          tst.b       (%a3)                   | end of directory?
    beq         not_found
    lea         sys_name(%pc), %a1
    movea.l     %a3, %a2
    moveq       #11-1, %d0
3:          cmpm.b      (%a1)+, (%a2)+
    dbne        %d0, 3b
    beq         found
    adda.l      #32, %a3                        | next entry
    subq.l      #1, %d3
    bne         2b
    bra         not_found

found:
    | first cluster (LE word at +26), file size (LE long at +28)
    moveq       #0, %d5
    move.w      26(%a3), %d5
    rorw        #8, %d5
    subq.l      #2, %d5                         | cluster - 2
    lea         0x2000, %a0
    moveq       #0, %d0
    move.b      13(%a0), %d0                    | sectors per cluster
    mulu        %d0, %d5
    add.l       %a4, %d5                        | D5 = file first sector LBA
    move.l      28(%a3), %d6                    | file size (LE)
    rolw        #8, %d6                         | byte swap
    swap        %d6
    rolw        #8, %d6
    add.l       #1023, %d6
    lsr.l       #8, %d6
    lsr.l       #2, %d6                         | D6 = sectors to load

    | ---- load HALFLING.SYS to $6800 ----
    movea.l     #0x6800, %a2
4:          bsr         read_sector
    adda.l      #1024, %a2
    addq.l      #1, %d5
    subq.l      #1, %d6
    bne         4b
    jmp         0x6800                          | enter shell (D7.w = pda_mode)

    | read one 1024-byte sector: D5 = LBA, A2 = buffer, D7 = pda_mode
    | preserves D3, D5, D6, D7, A2-A4
read_sector:
    move.l      %d3, %sp@-                      | preserve caller's D3
    | pos = (3<<24) | (cyl<<16) | (head<<8) | sector
    | cyl = LBA>>4, head = (LBA>>3)&1, sector = (LBA&7)+1
    move.l      %d5, %d2
    lsr.l       #4, %d2
    swap        %d2                             | cyl << 16
    move.l      %d5, %d4
    lsr.l       #3, %d4
    andi.l      #1, %d4
    lsl.l       #8, %d4                         | head << 8
    or.l        %d4, %d2
    move.l      %d5, %d4
    andi.l      #7, %d4
    addq.l      #1, %d4                         | sector (1-based)
    or.l        %d4, %d2
    ori.l       #0x03000000, %d2                | sector length code N=3 (1024)
    move.w      %d7, %d1                        | pda_mode
    move.l      #1024, %d3                      | byte count
    movea.l     %a2, %a1                        | buffer
    moveq       #0x46, %d0                      | IOCS _B_READ
    trap        #15
    btst        #30, %d0                        | ST0 IC bits: abnormal termination?
    bne         error
    btst        #31, %d0
    bne         error
    move.l      %sp@+, %d3
    rts

not_found:
    lea         msg_notfound(%pc), %a1
    bra         print_halt
error:
    lea         msg_err(%pc), %a1
print_halt:
    moveq       #0x21, %d0                      | IOCS _B_PRINT
    trap        #15
5:          bra         5b

msg_load:
    .ascii      "Halfling68k loading...\r\n\0"
msg_err:
    .ascii      "\r\nBoot load error. Press RESET.\r\n\0"
msg_notfound:
    .ascii      "\r\nHALFLING.SYS not found. Press RESET.\r\n\0"
sys_name:
    .ascii      "HALFLINGSYS"                   | 8.3 name of the shell file

    | pad to 510, then boot signature, then pad to 1024
    .org        510
    .byte       0x55, 0xAA
    .org        1024
