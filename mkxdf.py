#!/usr/bin/env python3
"""Build a bootable X68000 2HD XDF from a directory tree."""

import argparse
from pathlib import Path
import shutil

from mkimage import Fat12Image, ROOT_ENTRIES, SECTOR, TOTAL


class DirectoryImage(Fat12Image):
    def alloc_chain(self, data):
        needed = max(1, (len(data) + SECTOR - 1) // SECTOR)
        if self.next_cluster + needed > len(self.fat):
            raise ValueError("files do not fit in the XDF image")
        return super().alloc_chain(data)

    def add_dir(self, entries, name11, parent_cluster):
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
        if child.resolve() in (output, shell) or not (child.is_file() or child.is_dir()):
            continue
        name = short_name(child.name)
        if any(entry[:11] == name for entry in entries):
            raise ValueError(f"8.3 filename collision: {child}")
        if child.is_dir():
            cluster, sub = fs.add_dir(entries, name, parent_cluster)
            add_tree(fs, child, sub, cluster, output, shell)
            fs.finish_dir(cluster, sub)
        else:
            fs.add_file(entries, name, child.read_bytes())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="files to put in the image")
    parser.add_argument("output", type=Path, help="output XDF file")
    base = Path(__file__).resolve().parent
    parser.add_argument("--boot", type=Path, default=base / "boot/boot.bin")
    parser.add_argument("--shell", type=Path, default=base / "halfling.bin")
    args = parser.parse_args()

    source = args.directory.resolve()
    output = args.output.resolve()
    if not source.is_dir():
        parser.error(f"not a directory: {source}")
    boot = args.boot.read_bytes()
    if len(boot) != SECTOR:
        raise ValueError(f"boot sector must be {SECTOR} bytes")
    candidates = [p for p in source.iterdir()
                  if p.name.upper() == "HALFLING.SYS"]
    if len(candidates) > 1:
        raise ValueError("multiple HALFLING.SYS files in the source directory")
    shell = candidates[0] if candidates else source / "HALFLING.SYS"
    if args.shell.resolve() != shell.resolve():
        shutil.copyfile(args.shell, shell)

    fs = DirectoryImage(reserved=1)
    fs.img[:SECTOR] = boot
    fs.root.append(fs.entry(b"HALFLING   ", 0x08, 0, 0))
    fs.add_file(fs.root, short_name(shell.name), shell.read_bytes())
    add_tree(fs, source, fs.root, 0, output, shell.resolve())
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
