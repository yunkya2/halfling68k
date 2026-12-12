#!/usr/bin/env python3
"""Build the Halfling68k boot disk image (X68000 2HD, FAT12).

Layout: [boot sector][FAT][FAT][root directory][data area]
The shell program is a normal file, HALFLING.SYS, in the root
directory, allocated contiguously at the start of the data area
(the boot sector loads it from its first cluster for its file
length, as with HUMAN.SYS).  The volume is a plain FAT12 file
system, readable/writable from Human68k or a PC.
"""
import struct
import sys

SECTOR = 1024
TOTAL = 1232            # 77 cyl * 2 head * 8 sec
NFATS = 2
SPF = 2                 # sectors per FAT
ROOT_ENTRIES = 192
ROOT_SECTORS = ROOT_ENTRIES * 32 // SECTOR   # 6

FAT_DATE = ((2026 - 1980) << 9) | (12 << 5) | 12
FAT_TIME = (12 << 11)


class Fat12Image:
    def __init__(self, reserved):
        self.reserved = reserved
        self.img = bytearray(TOTAL * SECTOR)
        self.data_start = reserved + NFATS * SPF + ROOT_SECTORS
        self.nclusters = TOTAL - self.data_start
        self.fat = [0] * (self.nclusters + 2)
        self.fat[0] = 0xFFE          # media 0xFE
        self.fat[1] = 0xFFF
        self.next_cluster = 2
        self.root = []               # list of 32-byte entries

    def alloc_chain(self, data):
        """Store data in clusters, return first cluster number."""
        n = max(1, (len(data) + SECTOR - 1) // SECTOR)
        first = self.next_cluster
        for i in range(n):
            cl = self.next_cluster
            self.next_cluster += 1
            self.fat[cl] = cl + 1 if i < n - 1 else 0xFFF
            lba = self.data_start + (cl - 2)
            chunk = data[i * SECTOR:(i + 1) * SECTOR]
            self.img[lba * SECTOR:lba * SECTOR + len(chunk)] = chunk
        return first

    @staticmethod
    def entry(name11, attr, cluster, size):
        e = bytearray(32)
        e[0:11] = name11
        e[11] = attr
        struct.pack_into('<H', e, 14, FAT_TIME)   # creation time
        struct.pack_into('<H', e, 16, FAT_DATE)   # creation date
        struct.pack_into('<H', e, 18, FAT_DATE)   # last access date
        struct.pack_into('<H', e, 22, FAT_TIME)   # write time
        struct.pack_into('<H', e, 24, FAT_DATE)   # write date
        struct.pack_into('<H', e, 26, cluster)
        struct.pack_into('<I', e, 28, size)
        return bytes(e)

    def add_file(self, entries, name11, data, attr=0x20):
        cl = self.alloc_chain(data) if data else 0
        entries.append(self.entry(name11, attr, cl, len(data)))

    def add_dir(self, entries, name11, parent_cluster):
        """Create a subdirectory; returns its entry list to fill.
        The caller must call finish_dir() after adding files."""
        cl = self.next_cluster
        self.next_cluster += 1
        self.fat[cl] = 0xFFF
        entries.append(self.entry(name11, 0x10, cl, 0))
        sub = [self.entry(b'.          ', 0x10, cl, 0),
               self.entry(b'..         ', 0x10, parent_cluster, 0)]
        return cl, sub

    def finish_dir(self, cluster, entries):
        data = b''.join(entries)
        data = data.ljust(SECTOR, b'\x00')
        lba = self.data_start + (cluster - 2)
        self.img[lba * SECTOR:(lba + 1) * SECTOR] = data

    def pack_fat(self):
        out = bytearray(SPF * SECTOR)
        for i, v in enumerate(self.fat):
            off = i * 3 // 2
            if i % 2 == 0:
                out[off] = v & 0xFF
                out[off + 1] = (out[off + 1] & 0xF0) | ((v >> 8) & 0x0F)
            else:
                out[off] = (out[off] & 0x0F) | ((v << 4) & 0xF0)
                out[off + 1] = (v >> 4) & 0xFF
        return bytes(out)

    def finish(self):
        fat = self.pack_fat()
        for i in range(NFATS):
            lba = self.reserved + i * SPF
            self.img[lba * SECTOR:(lba + SPF) * SECTOR] = fat
        root = b''.join(self.root).ljust(ROOT_SECTORS * SECTOR, b'\x00')
        lba = self.reserved + NFATS * SPF
        self.img[lba * SECTOR:(lba + ROOT_SECTORS) * SECTOR] = root
        return bytes(self.img)


def name11(name, ext):
    return name.encode('ascii').ljust(8, b' ')[:8] + \
        ext.encode('ascii').ljust(3, b' ')[:3]


def main():
    boot = bytearray(open(sys.argv[1], 'rb').read())
    shell = open(sys.argv[2], 'rb').read()
    out_path = sys.argv[3]
    assert len(boot) == SECTOR, len(boot)

    reserved = 1
    fs = Fat12Image(reserved)
    fs.img[0:SECTOR] = boot

    readme = (
        "Halfling68k - standalone FAT OS for X68000\r\n"
        "==========================================\r\n"
        "\r\n"
        "This disk boots without Human68k. The boot sector loads the\r\n"
        "shell (HALFLING.SYS) from the FAT volume, and the shell\r\n"
        "provides file operations using FatFs (ChaN) over IOCS disk I/O.\r\n"
        "\r\n"
        "Drive A: is this boot disk. Drive B: is the other floppy drive.\r\n"
        "Type HELP for the command list.\r\n"
        "\r\n"
    ).encode('ascii') + \
        "日本語のファイル名や内容も扱えます。\r\n".encode('shift_jis')

    hello = b"Hello from Halfling68k!\r\nThis file lives on a FAT12 volume\r\n" \
            b"that was booted without Human68k.\r\n"

    notes = b"Notes in a subdirectory.\r\n" \
            b"CD DOCS, then DIR and TYPE NOTES.TXT.\r\n"

    sjis_text = "これはShift_JISのテキストファイルです。\r\n" \
                "TYPEコマンドで表示できます。\r\n".encode('shift_jis')

    big = b''.join(b"Line %05d: 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ\r\n" % i
                   for i in range(600))     # ~29 KB, multi-cluster

    fs.root.append(fs.entry(b'HALFLING   ', 0x08, 0, 0))   # volume label
    # shell program: first file in the data area, contiguous clusters
    fs.add_file(fs.root, name11('HALFLING', 'SYS'), shell)
    fs.add_file(fs.root, name11('README', 'TXT'), readme)
    fs.add_file(fs.root, name11('HELLO', 'TXT'), hello)
    docs_cl, docs = fs.add_dir(fs.root, name11('DOCS', ''), 0)
    fs.add_file(docs, name11('NOTES', 'TXT'), notes)
    fs.finish_dir(docs_cl, docs)
    sjis_name = 'テスト'.encode('shift_jis').ljust(8, b' ') + b'TXT'
    fs.add_file(fs.root, sjis_name, sjis_text)
    fs.add_file(fs.root, name11('BIGFILE', 'DAT'), big)
    # sample .X program for DOS _EXEC (built by the Makefile)
    import os
    hello_x = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                           'sample', 'hello.x')
    if os.path.exists(hello_x):
        fs.add_file(fs.root, name11('HELLO', 'X'),
                    open(hello_x, 'rb').read())

    img = fs.finish()
    open(out_path, 'wb').write(img)
    print(f"{out_path}: {len(img)} bytes, shell {len(shell)} bytes "
          f"as HALFLING.SYS, reserved={reserved}, "
          f"data starts LBA {fs.data_start}, "
          f"{fs.nclusters} clusters, "
          f"{fs.next_cluster - 2} clusters used")


if __name__ == '__main__':
    main()
