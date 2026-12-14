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
VERSION := $(shell git describe --tags --always 2>/dev/null || echo unknown)
CFLAGS  := -m68000 -Os -ffreestanding -fno-builtin -Wall -Wextra \
	   -Wno-unused-parameter -I fatfs -I src -I sys
LDFLAGS := -m68000 -nostdlib -nostartfiles -specs=x68knodos.specs

SHELL_OBJS := src/crt0.o src/doscall.o src/dos.o src/fefunc.o src/shell.o src/console.o src/minilibc.o \
	      src/diskio_x68k.o fatfs/ff.o

all: halfling68k.xdf

sys/boot.bin: boot/boot.s
	mkdir -p sys
	$(CC) -m68000 -c boot/boot.s -o boot/boot.o
	$(CC) $(LDFLAGS) -Ttext=0x2000 boot/boot.o -o boot/boot.elf
	@$(NM) boot/boot.elf | grep -q '^00002000 T _start$$' || \
		{ echo "boot _start is not at 0x2000"; exit 1; }
	$(OBJCOPY) -O binary boot/boot.elf sys/boot.bin.tmp
	@# x68k.ld appends init/fini stubs after .text; the boot sector
	@# proper is the first 1024 bytes (boot.s pads itself to 1024).
	dd if=sys/boot.bin.tmp of=sys/boot.bin bs=1024 count=1 status=none
	rm -f sys/boot.bin.tmp
	@test $$(stat -c%s sys/boot.bin) -eq 1024 || \
		{ echo "boot.bin is not 1024 bytes"; exit 1; }

halfling.elf: $(SHELL_OBJS)
	$(CC) $(LDFLAGS) -Ttext=0x6800 $(SHELL_OBJS) -lgcc -o halfling.elf
	@$(NM) halfling.elf | grep -q '^00006800 T _start$$' || \
		{ echo "shell _start is not at 0x6800"; exit 1; }

sys/halfling.bin: halfling.elf
	mkdir -p sys
	$(OBJCOPY) -O binary halfling.elf sys/halfling.bin
	@ls -la sys/halfling.bin

halfling.x: halfling.elf
	$(ELF2X) halfling.elf -o $@

sys/version.h: FORCE
	@mkdir -p sys
	@printf '#define VERSION "%s"\n' '$(VERSION)' > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@
	@rm -f $@.tmp

src/shell.o: sys/version.h

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

%.o: %.s
	$(CC) -m68000 -c $< -o $@

sample/hello.x: sample/hello.c
	$(CC) -O2 -Wall -o $@ $<

halfling68k.xdf: sys/boot.bin sys/halfling.bin sample/hello.x mkxdf.py
	mkdir -p disk
	cp sample/hello.x disk/HELLO.X
	python3 mkxdf.py disk halfling68k.xdf --label HALFLING

clean:
	rm -f boot/*.o boot/*.elf boot/boot.x src/*.o fatfs/*.o \
	      halfling.elf sys/boot.bin sys/halfling.bin sys/version.h halfling.x halfling.x halfling68k.xdf sample/hello.x sample/hello.x.elf

.PHONY: all clean release FORCE
release: halfling68k.xdf mkxdf.py README.md COMPATIBILITY.md LICENSE
	rm -rf release/halfling68k-$(VERSION) release/halfling68k-$(VERSION).zip
	mkdir -p release/halfling68k-$(VERSION)/sys release/halfling68k-$(VERSION)/sample
	cp mkxdf.py README.md COMPATIBILITY.md LICENSE halfling68k.xdf release/halfling68k-$(VERSION)/
	cp sys/boot.bin sys/halfling.bin release/halfling68k-$(VERSION)/sys/
	cp sample/hello.x release/halfling68k-$(VERSION)/sample/HELLO.X
	cd release && zip -qr halfling68k-$(VERSION).zip halfling68k-$(VERSION)
	@ls -la release/halfling68k-$(VERSION).zip
