#!/usr/bin/env python3
"""Build a bootable X68000 2HD XDF from a directory tree."""

import argparse
from pathlib import Path
import struct
import time

SECTOR = 1024
TOTAL = 1232            # 77 cyl * 2 head * 8 sec
NFATS = 2
SPF = 2                 # sectors per FAT
ROOT_ENTRIES = 192
ROOT_SECTORS = ROOT_ENTRIES * 32 // SECTOR   # 6

def fat_datetime(mtime):
    """Convert a Unix mtime to FAT (date, time) fields."""
    t = time.localtime(mtime)
    year = min(max(t.tm_year, 1980), 2107)
    date = ((year - 1980) << 9) | (t.tm_mon << 5) | t.tm_mday
    tm = (t.tm_hour << 11) | (t.tm_min << 5) | (t.tm_sec // 2)
    return date, tm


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
    def entry(name11, attr, cluster, size, mtime=0):
        e = bytearray(32)
        e[0:11] = name11
        e[11] = attr
        date, tm = fat_datetime(mtime)
        struct.pack_into('<H', e, 14, tm)     # creation time
        struct.pack_into('<H', e, 16, date)   # creation date
        struct.pack_into('<H', e, 18, date)   # last access date
        struct.pack_into('<H', e, 22, tm)     # write time
        struct.pack_into('<H', e, 24, date)   # write date
        struct.pack_into('<H', e, 26, cluster)
        struct.pack_into('<I', e, 28, size)
        return bytes(e)

    def add_file(self, entries, name11, data, attr=0x20, mtime=0):
        cl = self.alloc_chain(data) if data else 0
        entries.append(self.entry(name11, attr, cl, len(data), mtime))

    def add_dir(self, entries, name11, parent_cluster, mtime=0):
        """Create a subdirectory; returns its entry list to fill.
        The caller must call finish_dir() after adding files."""
        cl = self.next_cluster
        self.next_cluster += 1
        self.fat[cl] = 0xFFF
        entries.append(self.entry(name11, 0x10, cl, 0, mtime))
        sub = [self.entry(b'.          ', 0x10, cl, 0, mtime),
               self.entry(b'..         ', 0x10, parent_cluster, 0, mtime)]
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




class DirectoryImage(Fat12Image):
    def alloc_chain(self, data):
        needed = max(1, (len(data) + SECTOR - 1) // SECTOR)
        if self.next_cluster + needed > len(self.fat):
            raise ValueError("files do not fit in the XDF image")
        return super().alloc_chain(data)

    def add_dir(self, entries, name11, parent_cluster, mtime=0):
        if self.next_cluster >= len(self.fat):
            raise ValueError("directories do not fit in the XDF image")
        return super().add_dir(entries, name11, parent_cluster)

    def finish_dir(self, cluster, entries):
        data = b"".join(entries)
        extra = (len(data) + SECTOR - 1) // SECTOR - 1
        if extra:
            self.fat[cluster] = self.alloc_chain(b"\0" * (extra * SECTOR))
        for offset in range(0, max(len(data), 1), SECTOR):
            sector = data[offset:offset + SECTOR]
            lba = self.data_start + cluster - 2
            self.img[lba * SECTOR:lba * SECTOR + len(sector)] = sector
            cluster = self.fat[cluster]


def short_name(filename):
    parts = filename.upper().split(".")
    if len(parts) > 2 or not parts[0]:
        raise ValueError(f"invalid FAT filename: {filename}")
    stem = parts[0]
    ext = parts[1] if len(parts) == 2 else ""
    if any(ord(c) < 32 or c in '"*/:<>?\\|+,;=[]' for c in stem + ext):
        raise ValueError(f"invalid FAT filename: {filename}")

    def fit(text, width):
        result = bytearray()
        for char in text:
            encoded = char.encode("shift_jis")
            if len(result) + len(encoded) > width:
                break
            result.extend(encoded)
        return bytes(result).ljust(width, b" ")

    return fit(stem, 8) + fit(ext, 3)


def add_tree(fs, directory, entries, parent_cluster, output, shell):
    for child in sorted(directory.iterdir(), key=lambda p: p.name.upper()):
        if child.resolve() in (output, shell) or child.name.upper() == "HALFLING.SYS" or not (child.is_file() or child.is_dir()):
            continue
        name = short_name(child.name)
        if any(entry[:11] == name for entry in entries):
            raise ValueError(f"8.3 filename collision: {child}")
        if child.is_dir():
            cluster, sub = fs.add_dir(entries, name, parent_cluster,
                                      child.stat().st_mtime)
            add_tree(fs, child, sub, cluster, output, shell)
            fs.finish_dir(cluster, sub)
        else:
            fs.add_file(entries, name, child.read_bytes(),
                        mtime=child.stat().st_mtime)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="files to put in the image")
    parser.add_argument("output", type=Path, help="output XDF file")
    base = Path(__file__).resolve().parent
    parser.add_argument("--boot", type=Path, default=base / "sys/boot.bin")
    parser.add_argument("--shell", type=Path, default=base / "sys/halfling.bin")
    parser.add_argument("--label", help="volume label (default: none)")
    args = parser.parse_args()

    source = args.directory.resolve()
    output = args.output.resolve()
    if not source.is_dir():
        parser.error(f"not a directory: {source}")
    boot = args.boot.read_bytes()
    if len(boot) != SECTOR:
        raise ValueError(f"boot sector must be {SECTOR} bytes")
    shell = args.shell.resolve()

    fs = DirectoryImage(reserved=1)
    fs.img[:SECTOR] = boot
    if args.label:
        label = args.label.upper().encode("shift_jis")[:11].ljust(11, b" ")
        fs.root.append(fs.entry(label, 0x08, 0, 0,
                                source.stat().st_mtime))
    fs.add_file(fs.root, short_name("HALFLING.SYS"), shell.read_bytes(),
                mtime=shell.stat().st_mtime)
    add_tree(fs, source, fs.root, 0, output, shell)
    if len(fs.root) > ROOT_ENTRIES:
        raise ValueError("too many files in the root directory")
    image = fs.finish()
    if len(image) != TOTAL * SECTOR:
        raise ValueError("invalid XDF image size")
    output.write_bytes(image)
    print(f"{output}: {len(image)} bytes, "
          f"{fs.next_cluster - 2} clusters used, "
          f"{len(fs.fat) - fs.next_cluster} clusters free")


if __name__ == "__main__":
    main()
