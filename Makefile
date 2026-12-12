# Halfling68k build (elf2x68k toolchain, freestanding m68k)
# Link with -specs=x68knodos.specs (the elf2x68k way for Human68k-less
# binaries, cf. elf2x68k-sample/hellosys) and place code with -Ttext.
# A custom -T linker script does NOT work here: the specs add their own
# -dT x68k.ld, which silently wins and links at base 0.
# -nostartfiles/-nostdlib: we provide our own crt0 (it must capture the
# boot drive pda_mode from D7) and minilibc, so no crt0nodos/libgloss.
TC      := .
#export PATH := $(TC):$(PATH)
CC      := m68k-xelf-gcc
NM      := m68k-xelf-nm
OBJCOPY := m68k-xelf-objcopy
ELF2X   := elf2x68k.py
CFLAGS  := -m68000 -Os -ffreestanding -fno-builtin -Wall -Wextra \
	   -Wno-unused-parameter -I fatfs -I src
LDFLAGS := -m68000 -nostdlib -nostartfiles -specs=x68knodos.specs

SHELL_OBJS := src/crt0.o src/doscall.o src/dos.o src/shell.o src/console.o src/minilibc.o \
	      src/diskio_x68k.o fatfs/ff.o

all: halfling68k.xdf

boot/boot.bin: boot/boot.s
	$(CC) -m68000 -c boot/boot.s -o boot/boot.o
	$(CC) $(LDFLAGS) -Ttext=0x2000 boot/boot.o -o boot/boot.elf
	@$(NM) boot/boot.elf | grep -q '^00002000 T _start$$' || \
		{ echo "boot _start is not at 0x2000"; exit 1; }
	$(OBJCOPY) -O binary boot/boot.elf boot/boot.bin.tmp
	@# x68k.ld appends init/fini stubs after .text; the boot sector
	@# proper is the first 1024 bytes (boot.s pads itself to 1024).
	dd if=boot/boot.bin.tmp of=boot/boot.bin bs=1024 count=1 status=none
	rm -f boot/boot.bin.tmp
	@test $$(stat -c%s boot/boot.bin) -eq 1024 || \
		{ echo "boot.bin is not 1024 bytes"; exit 1; }

halfling.elf: $(SHELL_OBJS)
	$(CC) $(LDFLAGS) -Ttext=0x6800 $(SHELL_OBJS) -lgcc -o halfling.elf
	@$(NM) halfling.elf | grep -q '^00006800 T _start$$' || \
		{ echo "shell _start is not at 0x6800"; exit 1; }

halfling.bin: halfling.elf
	$(OBJCOPY) -O binary halfling.elf halfling.bin
	@ls -la halfling.bin

halfling.x: halfling.elf
	$(ELF2X) halfling.elf -o $@

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

%.o: %.s
	$(CC) -m68000 -c $< -o $@

sample/hello.x: sample/hello.c
	$(CC) -O2 -Wall -o $@ $<

halfling68k.xdf: boot/boot.bin halfling.bin sample/hello.x mkimage.py
	python3 mkimage.py boot/boot.bin halfling.bin halfling68k.xdf

clean:
	rm -f boot/*.o boot/*.elf boot/boot.bin boot/boot.x src/*.o fatfs/*.o \
	      halfling.elf halfling.bin halfling.x halfling.x halfling68k.xdf sample/hello.x sample/hello.x.elf

.PHONY: all clean
