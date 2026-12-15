| Halfling68k DOS-call entry: F-line exception handler, Human68k style.
|
| Human68k DOS calls are F-line instructions ($FFxx, xx = function
| number) trapped by the F-line exception handler.  This stub
| extracts the function number and the caller's argument pointer,
| then calls the C dispatcher dos_dispatch() in dos.c, which
| implements character I/O (via IOCS) and file I/O (via FatFs).
|
| Contract, as in Human68k: arguments on the caller's stack (USP
| for user-mode callers, SSP for supervisor-mode callers), first
| argument at the lowest address, caller cleans up, result in D0,
| all other registers preserved.

    .text
    .globl      dos_install
    .globl      dos_handler
    .globl      exec_enter
    .globl      exec_exit
    .globl      super_jsr_call

| int super_jsr_call(void *addr, unsigned long *regs):
| call addr in supervisor mode with the caller's registers
| (d0-d7/a0-a6 in regs[]), store the resulting registers back
| and return d0.  Used for DOS _SUPER_JSR ($FFF6).
super_jsr_call:
    movea.l     4(%sp), %a0                     | addr
    movea.l     8(%sp), %a1                     | regs
    movem.l     %d2-%d7/%a2-%a6, %sp@-          | save C callee-saved
    move.l      %a1, %sp@-                      | regs, below return addr
    lea         1f(%pc), %a2                    | continuation
    move.l      %a2, %sp@-
    move.l      %a0, %sp@-                      | jump target for rts
    movem.l     (%a1), %d0-%d7/%a0-%a6          | caller's registers
    rts                                         | enter subroutine
1:  move.l      %a0, %sp@-                      | save a0 result
    movea.l     4(%sp), %a0                     | regs
    movem.l     %d0-%d7, (%a0)
    movem.l     %a1-%a6, 36(%a0)
    move.l      %sp@+, 32(%a0)                  | a0 result
    lea         4(%sp), %sp                     | drop regs
    movem.l     %sp@+, %d2-%d7/%a2-%a6
    rts

dos_install:
    move.l      #bus_error_handler, 0x08.w
    move.l      #address_error_handler, 0x0C.w
    tst.b       0x0CBC.w                        | 0 = 68000
    beq         1f
    | dos_install runs at boot, before any resident program, so
    | the previous vector is the ROM default, which carries the
    | vector number in its top byte (e.g. $08FF0770).  Mask it
    | off here so chaining a genuine privilege violation jumps
    | to a valid 68030 address instead of bus-erroring.
    move.l      0x20.w, %d0
    andi.l      #0x00FFFFFF, %d0
    move.l      %d0, privilege_prev
    move.l      #privilege_handler, 0x20.w       | privilege violation (vector 8)
1:
    move.l      #dos_handler, 0x2C.w            | F-line exception vector (11)
    rts

    .data
fline_prev:
    .long       0
privilege_prev:
    .long       0
dos_hook_target:
    .long       0
    .text

bus_error_handler:
    moveq       #2, %d0
    bra         fatal_error_handler

address_error_handler:
    moveq       #3, %d0

fatal_error_handler:
    | Preserve the exception frame and faulting USP before switching
    | to a private stack.  The original SSP may be nearly exhausted.
    movea.l     %sp, %a0
    move        %usp, %a1
    moveq       #0, %d1
    move.b      0x0CBC.w, %d1                   | IOCS CPU type: 0 = 68000
    lea         fatal_stack_end, %sp
    move.l      %d1, %sp@-
    move.l      %a1, %sp@-
    move.l      %a0, %sp@-
    move.l      %d0, %sp@-
    jsr         show_fatal_exception
1:          bra         1b

privilege_handler:
    | On 68030, some $FExx/$FFxx opcodes (including DOS
    | _SETBLOCK, $FF4A) are decoded as privileged coprocessor
    | instructions instead of reaching the F-line vector.
    | Keep the exception frame intact and preserve caller registers.
    move.l      %a0, %sp@-
    move.l      %d0, %sp@-
    movea.l     10(%sp), %a0                    | faulting PC in format-0 frame
    move.w      (%a0), %d0
    cmpi.w      #0xFE00, %d0
    blo         1f
    move.l      %sp@+, %d0
    movea.l     %sp@+, %a0
    bra         dos_handler
1:  move.l      %sp@+, %d0
    movea.l     %sp@+, %a0
    move.l      privilege_prev, %sp@-          | chain other violations
    rts

dos_handler:
    movem.l     %d0-%d7/%a0-%a6, %sp@-
    | Exception frame at 60(%sp): SR.w, PC.l, then a format/vector
    | word on 68010 and later. IOCS work $0CBC: 0=68000, 1+=newer.
    movea.l     62(%sp), %a0                    | PC of the F-line instruction
    move.w      (%a0)+, %d0                     | opcode $FFxx (DOS) / $FExx (FEFUNC)
    move.l      %a0, 62(%sp)                    | return to instruction after it
    cmpi.w      #0xFF00, %d0
    bhs         4f                              | DOS call
    | FEFUNC (floating point): dispatch as fn 0x100+xx so
    | Halfling can provide the FLOAT2-equivalent functions.
    andi.l      #0x00FF, %d0
    addi.l      #0x100, %d0
    bra         6f
4:          andi.l      #0x00FF, %d0            | function number (clear all of D0)
    | DOS-call hook set via _INTVCS ($FF00-$FFFF): jump to the
    | hook handler with the exception frame still on the stack,
    | as Human68k's dispatch table does.  It returns with RTE.
    move.l      %d0, %d1
    lsl.l       #2, %d1
    lea         dos_hooks, %a0
    move.l      (%a0,%d1.l), %d1
    beq         6f
    move.l      %d1, dos_hook_target
    movem.l     %sp@+, %d0-%d7/%a0-%a6
    movea.l     dos_hook_target, %a0
    jmp         (%a0)
6:
    | A1 = first word after the exception frame (supervisor args,
    | also the stack pointer returned by _SUPER).
    lea         66(%sp), %a1
    tst.b       0x0CBC.w
    beq         1f
    addq.l      #2, %a1
1:          move.l      %sp, %d1                | saved registers d0-d7/a0-a6
    move.l      %d1, %sp@-                      | regs
    move.l      %a1, %sp@-                      | frame end
    | Argument pointer: supervisor caller -> after frame, user -> USP.
    move.w      68(%sp), %d1
    btst        #13, %d1                        | SR S bit
    bne         3f
    move        %usp, %a1
3:          lea         68(%sp), %a0            | exception frame (for _SUPER)
    move.l      %a0, %sp@-                      | frame
    move.l      %a1, %sp@-                      | args
    move.l      %d0, %sp@-                      | function number
    jsr         dos_dispatch
    lea         20(%sp), %sp
    move.l      %d0, (%sp)                      | result into saved d0
    tst.l       dos_super_sp
    beq         5f
    | _SUPER entering supervisor mode: copy the exception frame
    | (at 60(%sp), 6 bytes on 68000, 8 on 68010+) to just below
    | the caller's USP so the RTE returns with SSP = USP.
    movea.l     dos_super_sp, %a0
    lea         60(%sp), %a1
    tst.b       0x0CBC.w
    bne         7f
    move.w      (%a1)+, -6(%a0)                | 68000: SR.w, PC.l
    move.l      (%a1)+, -4(%a0)
    bra         9f
7:  move.w      (%a1)+, -8(%a0)                | 68010+: SR.w, PC.l,
    move.l      (%a1)+, -6(%a0)                | format word
    move.w      (%a1)+, -2(%a0)
9:  movem.l     %sp@+, %d0-%d7/%a0-%a6
    movea.l     dos_super_sp, %sp
    clr.l       dos_super_sp
    subq.l      #6, %sp
    tst.b       0x0CBC.w
    beq         8f
    subq.l      #2, %sp
8:  rte
5:  movem.l     %sp@+, %d0-%d7/%a0-%a6
    rte

| exec_enter(ctx, entry, usp, ssp, a0, a1, a2, a3, a4)
| Save the caller's callee-saved registers, stack pointer and
| return address into ctx (struct exec_ctx in dos.c), then jump
| to the child program in user mode with its own USP/SSP and
| entry registers A0-A4 (Human68k sets A4 to the program image
| start; resident drivers such as ZMSC rely on it).  Does not
| return normally; the child's
| _EXIT/_EXIT2 calls exec_exit(), which resumes here returning
| the exit code in D0.
exec_enter:
    | ctx pointer in A0 (caller-saved): using A5 here would make
    | the movem below save the ctx address instead of the
    | caller's A5, corrupting a callee-saved register.
    movea.l     4(%sp), %a0                     | ctx
    movem.l     %d2-%d7/%a2-%a6, (%a0)
    move.l      (%sp), 48(%a0)                  | return PC
    lea         4(%sp), %a1
    move.l      %a1, 44(%a0)                    | SP after return address
    move.l      8(%sp), %d0                     | entry
    move        %usp, %a1
    move.l      %a1, 52(%a0)                    | save parent USP
    movea.l     12(%sp), %a1                    | child USP
    move        %a1, %usp
    movea.l     20(%sp), %a0                    | child A0 (MCB)
    movea.l     24(%sp), %a1                    | child A1 (program end)
    movea.l     28(%sp), %a2                    | child A2 (command line)
    movea.l     32(%sp), %a3                    | child A3 (environment)
    movea.l     36(%sp), %a4                    | child A4 (program start)
    tst.l       16(%sp)                         | child SSP (0 = parent's, below
    bne         1f                              | the exec context on it)
    lea         -0x800(%sp), %sp
    bra         2f
1:          movea.l     16(%sp), %sp
2:
    movea.l     %d0, %a5                        | entry address
    move.w      #0, %sr                         | user mode, SP becomes USP
    jmp         (%a5)

| exec_exit(ctx, code): restore the context saved by exec_enter
| and return from it with D0 = code.  Called from the _EXIT /
| _EXIT2 dispatch on the child's supervisor stack.
exec_exit:
    movea.l     4(%sp), %a5                     | ctx
    move.l      8(%sp), %d0                     | exit code
    movea.l     48(%a5), %a0                    | return PC
    movea.l     44(%a5), %sp                    | restore caller SP
    movea.l     52(%a5), %a1
    move        %a1, %usp                       | restore parent USP
    movem.l     (%a5), %d2-%d7/%a2-%a6
    jmp         (%a0)

| bus_err_copy(dst, src, size): copy size bytes, return 0, or 2
| if a bus error occurs (Human68k _BUS_ERR).  Runs in supervisor
| mode from the DOS dispatcher.  A temporary bus-error handler
| redirects the exception frame to the recovery path.
    .globl      bus_err_copy
bus_err_copy:
    movea.l     4(%sp), %a0                     | dst
    movea.l     8(%sp), %a1                     | src
    move.w      14(%sp), %d0                    | size (low word of int arg)
    move.l      0x08.w, %sp@-                   | save bus error vector
    move.l      #bus_err_handler, 0x08.w
    tst.w       %d0
    beq         2f
1:          move.b      (%a1)+, (%a0)+
    subq.w      #1, %d0
    bne         1b
2:          move.l      (%sp)+, 0x08.w          | restore vector (saved value)
    moveq       #0, %d0
    rts
bus_err_handler:
    | Replace the exception frame with SR + recovery PC, then RTE.
    tst.b       0x0CBC.w                        | CPU type: 0 = 68000
    beq         7f
    move.w      (%sp), %d0                      | SR (68010+ frame)
    bra         8f
7:          move.w      8(%sp), %d0            | SR (68000 frame: SSW/addr/IR/SR/PC)
    bra         1f
8:
    move.w      6(%sp), %d1                     | format/vector word
    andi.w      #0xF000, %d1
    cmpi.w      #0x8000, %d1
    beq         3f
    cmpi.w      #0xA000, %d1
    beq         4f
    cmpi.w      #0xB000, %d1
    beq         5f
1:          lea         14(%sp), %sp            | 68000 bus error frame
    bra         6f
3:          lea         58(%sp), %sp            | 68010 format $8
    bra         6f
4:          lea         32(%sp), %sp            | 68020 format $A
    bra         6f
5:          lea         92(%sp), %sp            | 68020 format $B
6:          move.l      #bus_err_recovery, %sp@-
    move.w      %d0, %sp@-
    rte
bus_err_recovery:
    move.l      (%sp)+, 0x08.w                  | restore vector
    moveq       #2, %d0                         | Human68k: 2 = bus error
    rts

    .bss
    .balign     4
fatal_stack:
    .space      2048
fatal_stack_end:


