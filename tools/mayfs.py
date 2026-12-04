#!/usr/bin/env python3
"""Read, write and check a MayOS filesystem image from the host.

  mayfs.py IMAGE mkfs --sectors N   new disk: MBR with one partition, formatted
  mayfs.py IMAGE ls [PATH]
  mayfs.py IMAGE get PATH [OUT]
  mayfs.py IMAGE put SRC PATH      create or replace a regular file
  mayfs.py IMAGE install SRCDIR [DEST]   copy a host directory tree (default /)
  mayfs.py IMAGE mkdir [-p] PATH
  mayfs.py IMAGE rm PATH           regular file or empty directory
  mayfs.py IMAGE check             consistency check, exits 1 on errors

IMAGE is a whole disk with an MBR partition table; --part N picks primary
partition N (default 1, i.e. sdb1). Never use it on an image QEMU has open.

The on-disk format mirrors src/fs: 512-byte blocks, 64-byte inodes with 12
direct blocks, a single-indirect and a double-indirect block (directories
use the first two kinds only), 24-byte directory entries. All block
addresses are absolute disk LBAs. Block bitmap bit i is the block at
data_start_lba + i; inode bitmap bit i is inode i.
"""

import argparse
import os
import struct
import sys

SECTOR = 512
FS_MAGIC = 0x19590319     # 0x19590318: the old 76-byte inode layout
MAX_FILES = 4096           # inodes per partition (MAX_FILES_PER_PART)
BITS_PER_SECTOR = SECTOR * 8
PART_START = 2048          # first sector of the partition mkfs creates
INODE_SIZE = 64
# i_number, i_size, i_sectors[14] (struct disk_inode in src/include/fs/inode.h)
INODE_FMT = "<2I14I"
INODE_SECTORS = 14
DIRENT_SIZE = 24
DIRENT_FMT = "<16sII"
FT_UNKNOWN, FT_REGULAR, FT_DIRECTORY = 0, 1, 2
NAME_MAX = 15          # filename[16] keeps a NUL terminator
DIRECT = 12                # i_sectors[0..11]: data blocks
INDIRECT = 12              # i_sectors[12]: a block of PTRS_PER_BLOCK data block numbers
DOUBLE = 13                # i_sectors[13]: a block of PTRS_PER_BLOCK INDIRECT-like blocks
PTRS_PER_BLOCK = SECTOR // 4
MAX_BLOCKS = DIRECT + PTRS_PER_BLOCK + PTRS_PER_BLOCK * PTRS_PER_BLOCK
DIR_MAX_BLOCKS = DIRECT + PTRS_PER_BLOCK   # directories never use the double-indirect block
ENTRIES_PER_BLOCK = SECTOR // DIRENT_SIZE

assert struct.calcsize(INODE_FMT) == INODE_SIZE
assert struct.calcsize(DIRENT_FMT) == DIRENT_SIZE


class FsError(Exception):
    pass


class Inode:
    def __init__(self, no, size, sectors):
        self.no = no
        self.size = size
        self.sectors = list(sectors)


def div_round_up(a, b):
    return (a + b - 1) // b


def mkfs(path, total_sectors):
    """Create a disk with one primary partition and format it with the same
    layout as partition_format() in src/fs/fs.c."""
    part_start, part_cnt = PART_START, total_sectors - PART_START
    if part_cnt < 2048:
        raise FsError("disk too small")
    with open(path, "wb") as f:
        f.truncate(total_sectors * SECTOR)

        mbr = bytearray(SECTOR)
        mbr[446:462] = struct.pack("<8B2I", 0, 0, 0, 0, 0x83, 0, 0, 0, part_start, part_cnt)
        mbr[510:512] = b"\x55\xaa"
        f.seek(0)
        f.write(mbr)

        inode_bitmap_secs = div_round_up(MAX_FILES, BITS_PER_SECTOR)
        inode_table_secs = div_round_up(INODE_SIZE * MAX_FILES, SECTOR)
        free_secs = part_cnt - (2 + inode_bitmap_secs + inode_table_secs)
        bb_secs = div_round_up(free_secs, BITS_PER_SECTOR)
        nblocks = free_secs - bb_secs          # usable data blocks
        bb_secs = div_round_up(nblocks, BITS_PER_SECTOR)

        bb_lba = part_start + 2                # 0: boot sector, 1: super block
        ib_lba = bb_lba + bb_secs
        it_lba = ib_lba + inode_bitmap_secs
        data_lba = it_lba + inode_table_secs
        sb = struct.pack("<13I", FS_MAGIC, part_cnt, MAX_FILES, part_start,
                         bb_lba, bb_secs, ib_lba, inode_bitmap_secs,
                         it_lba, inode_table_secs, data_lba, 0, DIRENT_SIZE)
        f.seek((part_start + 1) * SECTOR)
        f.write(sb + bytes(SECTOR - len(sb)))

        # block 0 holds the root directory; bits past the last block are "used"
        bb = bytearray(bb_secs * SECTOR)
        for i in [0] + list(range(nblocks, bb_secs * BITS_PER_SECTOR)):
            bb[i // 8] |= 1 << (i % 8)
        f.seek(bb_lba * SECTOR)
        f.write(bb)

        ib = bytearray(inode_bitmap_secs * SECTOR)
        ib[0] = 1                              # inode 0: root directory
        f.seek(ib_lba * SECTOR)
        f.write(ib)

        root = struct.pack(INODE_FMT, 0, 2 * DIRENT_SIZE, data_lba, *([0] * (INODE_SECTORS - 1)))
        f.seek(it_lba * SECTOR)
        f.write(root)

        f.seek(data_lba * SECTOR)
        f.write(struct.pack(DIRENT_FMT, b".", 0, FT_DIRECTORY)
                + struct.pack(DIRENT_FMT, b"..", 0, FT_DIRECTORY))


class Fs:
    def __init__(self, path, part_no=1):
        self.f = open(path, "r+b")
        mbr = self.read(0)
        if mbr[510:512] != b"\x55\xaa":
            raise FsError("disk has no MBR signature")
        ent = mbr[446 + 16 * (part_no - 1):446 + 16 * part_no]
        start, count = struct.unpack("<II", ent[8:16])
        if ent[4] == 0 or count == 0:
            raise FsError(f"partition {part_no} does not exist")
        (self.magic, self.sec_cnt, self.inode_cnt, self.part_lba,
         self.bb_lba, self.bb_secs, self.ib_lba, self.ib_secs,
         self.it_lba, self.it_secs, self.data_lba, self.root_ino,
         self.de_size) = struct.unpack("<13I", self.read(start + 1)[:52])
        if self.magic != FS_MAGIC:
            raise FsError(f"partition {part_no} has no MayOS filesystem")
        if self.de_size != DIRENT_SIZE:
            raise FsError(f"unexpected directory entry size {self.de_size}")
        self.block_bitmap = bytearray(self.read(self.bb_lba, self.bb_secs))
        self.inode_bitmap = bytearray(self.read(self.ib_lba, self.ib_secs))

    # -- raw I/O ----------------------------------------------------------

    def read(self, lba, n=1):
        self.f.seek(lba * SECTOR)
        data = self.f.read(n * SECTOR)
        if len(data) != n * SECTOR:
            raise FsError(f"short read at LBA {lba}")
        return data

    def write(self, lba, data):
        assert len(data) % SECTOR == 0
        self.f.seek(lba * SECTOR)
        self.f.write(data)

    def flush(self):
        self.write(self.bb_lba, bytes(self.block_bitmap))
        self.write(self.ib_lba, bytes(self.inode_bitmap))
        self.f.flush()

    # -- bitmaps ----------------------------------------------------------

    @staticmethod
    def _test(bm, i):
        return bm[i // 8] >> (i % 8) & 1

    @staticmethod
    def _set(bm, i, v):
        if v:
            bm[i // 8] |= 1 << (i % 8)
        else:
            bm[i // 8] &= ~(1 << (i % 8)) & 0xff

    def alloc_block(self):
        for i in range(len(self.block_bitmap) * 8):
            if not self._test(self.block_bitmap, i):
                lba = self.data_lba + i
                if lba >= self.part_lba + self.sec_cnt:
                    break
                self._set(self.block_bitmap, i, 1)
                self.write(lba, bytes(SECTOR))
                return lba
        raise FsError("no free blocks")

    def free_block(self, lba):
        self._set(self.block_bitmap, lba - self.data_lba, 0)

    def alloc_inode(self):
        for i in range(self.inode_cnt):
            if not self._test(self.inode_bitmap, i):
                self._set(self.inode_bitmap, i, 1)
                return i
        raise FsError("no free inodes")

    # -- inodes -----------------------------------------------------------

    def _inode_pos(self, ino):
        off = ino * INODE_SIZE
        lba, off = self.it_lba + off // SECTOR, off % SECTOR
        return lba, off, (2 if off + INODE_SIZE > SECTOR else 1)

    def read_inode(self, ino):
        lba, off, n = self._inode_pos(ino)
        f = struct.unpack(INODE_FMT, self.read(lba, n)[off:off + INODE_SIZE])
        return Inode(f[0], f[1], f[2:2 + INODE_SECTORS])

    def write_inode(self, inode):
        lba, off, n = self._inode_pos(inode.no)
        data = bytearray(self.read(lba, n))
        data[off:off + INODE_SIZE] = struct.pack(
            INODE_FMT, inode.no, inode.size, *inode.sectors)
        self.write(lba, bytes(data))

    def clear_inode(self, ino):
        lba, off, n = self._inode_pos(ino)
        data = bytearray(self.read(lba, n))
        data[off:off + INODE_SIZE] = bytes(INODE_SIZE)
        self.write(lba, bytes(data))

    def _table(self, lba):
        return list(struct.unpack(f"<{PTRS_PER_BLOCK}I", self.read(lba))) if lba \
            else [0] * PTRS_PER_BLOCK

    def index_blocks(self, inode):
        """The blocks of an inode that hold block numbers, not data."""
        tables = [lba for lba in (inode.sectors[INDIRECT], inode.sectors[DOUBLE]) if lba]
        tables += [lba for lba in self._table(inode.sectors[DOUBLE]) if lba]
        return tables

    def block_list(self, inode):
        """Every data block slot of an inode, in file order (0 = unallocated)."""
        blocks = list(inode.sectors[:DIRECT]) + self._table(inode.sectors[INDIRECT])
        if inode.sectors[DOUBLE]:
            for table in self._table(inode.sectors[DOUBLE]):
                blocks += self._table(table)
        return blocks

    def _new_table(self):
        lba = self.alloc_block()
        self.write(lba, bytes(SECTOR))
        return lba

    def _set_in_table(self, table, slot, lba):
        entries = self._table(table)
        entries[slot] = lba
        self.write(table, struct.pack(f"<{PTRS_PER_BLOCK}I", *entries))

    def set_block(self, inode, idx, lba):
        if idx < DIRECT:
            inode.sectors[idx] = lba
            return
        idx -= DIRECT
        if idx < PTRS_PER_BLOCK:
            if not inode.sectors[INDIRECT]:
                inode.sectors[INDIRECT] = self._new_table()
            self._set_in_table(inode.sectors[INDIRECT], idx, lba)
            return
        idx -= PTRS_PER_BLOCK
        if not inode.sectors[DOUBLE]:
            inode.sectors[DOUBLE] = self._new_table()
        table = self._table(inode.sectors[DOUBLE])[idx // PTRS_PER_BLOCK]
        if not table:
            table = self._new_table()
            self._set_in_table(inode.sectors[DOUBLE], idx // PTRS_PER_BLOCK, table)
        self._set_in_table(table, idx % PTRS_PER_BLOCK, lba)

    def free_inode_blocks(self, inode):
        for lba in self.block_list(inode) + self.index_blocks(inode):
            if lba:
                self.free_block(lba)

    # -- directories ------------------------------------------------------

    def entries(self, dir_inode):
        """Yield (block index, slot, name, ino, ftype) for used entries."""
        for bidx, lba in enumerate(self.block_list(dir_inode)):
            if not lba:
                continue
            data = self.read(lba)
            for slot in range(ENTRIES_PER_BLOCK):
                raw, ino, ftype = struct.unpack_from(DIRENT_FMT, data, slot * DIRENT_SIZE)
                if ftype != FT_UNKNOWN:
                    yield bidx, slot, raw.split(b"\0", 1)[0].decode("latin-1"), ino, ftype

    def lookup(self, dir_inode, name):
        for _, _, n, ino, ftype in self.entries(dir_inode):
            if n == name:
                return ino, ftype
        return None

    def resolve(self, path):
        """Return (inode number, file type) of an absolute path."""
        ino, ftype = self.root_ino, FT_DIRECTORY
        for part in [p for p in path.split("/") if p]:
            if ftype != FT_DIRECTORY:
                raise FsError(f"{path}: not a directory")
            found = self.lookup(self.read_inode(ino), part)
            if found is None:
                raise FsError(f"{path}: no such file or directory")
            ino, ftype = found
        return ino, ftype

    def split_parent(self, path):
        parts = [p for p in path.split("/") if p]
        if not parts:
            raise FsError("path must name a file below /")
        name = parts[-1]
        if len(name) > NAME_MAX:
            raise FsError(f"{name}: name longer than {NAME_MAX} characters")
        pino, ptype = self.resolve("/" + "/".join(parts[:-1]))
        if ptype != FT_DIRECTORY:
            raise FsError(f"{path}: parent is not a directory")
        return self.read_inode(pino), name

    def add_entry(self, dir_inode, name, ino, ftype):
        entry = struct.pack(DIRENT_FMT, name.encode("latin-1"), ino, ftype)
        blocks = self.block_list(dir_inode)
        for bidx in range(DIR_MAX_BLOCKS):
            lba = blocks[bidx]
            if not lba:
                lba = self.alloc_block()
                self.set_block(dir_inode, bidx, lba)
                self.write(lba, entry + bytes(SECTOR - DIRENT_SIZE))
                break
            data = bytearray(self.read(lba))
            for slot in range(ENTRIES_PER_BLOCK):
                if struct.unpack_from(DIRENT_FMT, data, slot * DIRENT_SIZE)[2] == FT_UNKNOWN:
                    data[slot * DIRENT_SIZE:(slot + 1) * DIRENT_SIZE] = entry
                    self.write(lba, bytes(data))
                    break
            else:
                continue
            break
        else:
            raise FsError("directory is full")
        dir_inode.size += DIRENT_SIZE
        self.write_inode(dir_inode)

    def remove_entry(self, dir_inode, name):
        blocks = self.block_list(dir_inode)
        for bidx, slot, n, _, _ in self.entries(dir_inode):
            if n != name:
                continue
            lba = blocks[bidx]
            data = bytearray(self.read(lba))
            data[slot * DIRENT_SIZE:(slot + 1) * DIRENT_SIZE] = bytes(DIRENT_SIZE)
            self.write(lba, bytes(data))
            # like the kernel, release a block that became empty (never block 0)
            if bidx and not any(struct.unpack_from(DIRENT_FMT, data, s * DIRENT_SIZE)[2]
                                for s in range(ENTRIES_PER_BLOCK)):
                self.free_block(lba)
                self.set_block(dir_inode, bidx, 0)
            dir_inode.size -= DIRENT_SIZE
            self.write_inode(dir_inode)
            return
        raise FsError(f"{name}: no such entry")

    # -- commands ---------------------------------------------------------

    def ls(self, path):
        ino, ftype = self.resolve(path)
        if ftype != FT_DIRECTORY:
            return [(path.rsplit("/", 1)[-1], ino, ftype, self.read_inode(ino).size)]
        return [(n, i, t, self.read_inode(i).size)
                for _, _, n, i, t in self.entries(self.read_inode(ino))]

    def get(self, path):
        ino, ftype = self.resolve(path)
        if ftype != FT_REGULAR:
            raise FsError(f"{path}: not a regular file")
        inode = self.read_inode(ino)
        out = bytearray()
        for lba in self.block_list(inode)[:(inode.size + SECTOR - 1) // SECTOR]:
            out += self.read(lba) if lba else bytes(SECTOR)
        return bytes(out[:inode.size])

    def put(self, data, path):
        nblocks = (len(data) + SECTOR - 1) // SECTOR
        if nblocks > MAX_BLOCKS:
            raise FsError(f"{path}: {len(data)} bytes exceeds the {MAX_BLOCKS * SECTOR}-byte file limit")
        parent, name = self.split_parent(path)
        found = self.lookup(parent, name)
        if found is not None:
            if found[1] != FT_REGULAR:
                raise FsError(f"{path}: exists and is not a regular file")
            self.rm(path)
            parent = self.read_inode(parent.no)
        inode = Inode(self.alloc_inode(), len(data), [0] * INODE_SECTORS)
        for i in range(nblocks):
            lba = self.alloc_block()
            chunk = data[i * SECTOR:(i + 1) * SECTOR]
            self.write(lba, chunk + bytes(SECTOR - len(chunk)))
            self.set_block(inode, i, lba)
        self.write_inode(inode)
        self.add_entry(parent, name, inode.no, FT_REGULAR)

    def mkdir(self, path, parents=False):
        if parents:
            parts = [p for p in path.split("/") if p]
            for i in range(1, len(parts) + 1):
                sub = "/" + "/".join(parts[:i])
                found = self.lookup(self.read_inode(self.resolve(
                    "/" + "/".join(parts[:i - 1]))[0]), parts[i - 1])
                if found is None:
                    self.mkdir(sub)
                elif found[1] != FT_DIRECTORY:
                    raise FsError(f"{sub}: exists and is not a directory")
            return
        parent, name = self.split_parent(path)
        if self.lookup(parent, name) is not None:
            raise FsError(f"{path}: already exists")
        inode = Inode(self.alloc_inode(), 2 * DIRENT_SIZE, [0] * INODE_SECTORS)
        lba = self.alloc_block()
        inode.sectors[0] = lba
        self.write(lba, struct.pack(DIRENT_FMT, b".", inode.no, FT_DIRECTORY)
                   + struct.pack(DIRENT_FMT, b"..", parent.no, FT_DIRECTORY)
                   + bytes(SECTOR - 2 * DIRENT_SIZE))
        self.write_inode(inode)
        self.add_entry(parent, name, inode.no, FT_DIRECTORY)

    def install(self, src_dir, dest="/"):
        """Copy the host directory tree src_dir to dest, creating directories
        and replacing files. Names and sizes are checked before anything is
        written."""
        dest = "/" + dest.strip("/")
        for dirpath, dirnames, filenames in os.walk(src_dir):
            for name in dirnames + filenames:
                if len(name) > NAME_MAX:
                    raise FsError(f"{os.path.join(dirpath, name)}: name longer than {NAME_MAX} characters")
            for name in filenames:
                size = os.path.getsize(os.path.join(dirpath, name))
                if size > MAX_BLOCKS * SECTOR:
                    raise FsError(f"{os.path.join(dirpath, name)}: {size} bytes exceeds the "
                                  f"{MAX_BLOCKS * SECTOR}-byte file limit")
        for dirpath, dirnames, filenames in os.walk(src_dir):
            dirnames.sort()
            rel = os.path.relpath(dirpath, src_dir)
            target = dest if rel == "." else (dest.rstrip("/") + "/" + rel.replace(os.sep, "/"))
            if target != "/":
                self.mkdir(target, parents=True)
            for name in sorted(filenames):
                with open(os.path.join(dirpath, name), "rb") as f:
                    self.put(f.read(), target.rstrip("/") + "/" + name)

    def rm(self, path):
        parent, name = self.split_parent(path)
        found = self.lookup(parent, name)
        if found is None:
            raise FsError(f"{path}: no such file or directory")
        inode = self.read_inode(found[0])
        if found[1] == FT_DIRECTORY and inode.size != 2 * DIRENT_SIZE:
            raise FsError(f"{path}: directory not empty")
        self.free_inode_blocks(inode)
        self._set(self.inode_bitmap, inode.no, 0)
        self.clear_inode(inode.no)
        self.remove_entry(parent, name)

    def check(self):
        """Walk the tree and compare it with the bitmaps. Returns error strings."""
        errors, warnings = [], []
        used_blocks, used_inodes = {}, {}

        def claim_block(lba, owner):
            if not (self.data_lba <= lba < self.part_lba + self.sec_cnt):
                errors.append(f"{owner}: block LBA {lba} is outside the data area")
                return
            if lba in used_blocks:
                errors.append(f"{owner}: block LBA {lba} also used by {used_blocks[lba]}")
            used_blocks[lba] = owner

        def walk(ino, path, parent_ino):
            if ino in used_inodes:
                errors.append(f"{path}: inode {ino} also used by {used_inodes[ino]}")
                return
            used_inodes[ino] = path
            inode = self.read_inode(ino)
            if inode.no != ino:
                errors.append(f"{path}: inode {ino} stores i_number {inode.no}")
            for table in self.index_blocks(inode):
                claim_block(table, path + " (index block)")
            blocks = self.block_list(inode)
            for lba in blocks:
                if lba:
                    claim_block(lba, path)
            entries = list(self.entries(inode)) if self._is_dir(path, ino) else None
            if entries is None:
                needed = (inode.size + SECTOR - 1) // SECTOR
                if any(not lba for lba in blocks[:needed]):
                    errors.append(f"{path}: size {inode.size} but missing data blocks")
                return
            if inode.size != len(entries) * DIRENT_SIZE:
                errors.append(f"{path}: size {inode.size} but {len(entries)} entries")
            names = {}
            for _, _, name, child, ftype in entries:
                if name in names:
                    errors.append(f"{path}: duplicate entry {name}")
                names[name] = (child, ftype)
            if names.get(".", (None,))[0] != ino:
                errors.append(f"{path}: '.' does not point to itself")
            if names.get("..", (None,))[0] != parent_ino:
                errors.append(f"{path}: '..' does not point to the parent")
            for name, (child, ftype) in names.items():
                if name in (".", ".."):
                    continue
                child_path = path.rstrip("/") + "/" + name
                self._types[child] = ftype
                if ftype not in (FT_REGULAR, FT_DIRECTORY):
                    errors.append(f"{child_path}: bad file type {ftype}")
                    continue
                walk(child, child_path, ino)

        self._types = {self.root_ino: FT_DIRECTORY}
        walk(self.root_ino, "/", self.root_ino)

        for ino, path in used_inodes.items():
            if not self._test(self.inode_bitmap, ino):
                errors.append(f"{path}: inode {ino} is not marked in the inode bitmap")
        for ino in range(self.inode_cnt):
            if self._test(self.inode_bitmap, ino) and ino not in used_inodes:
                warnings.append(f"inode {ino} is marked used but unreachable")
        for lba, owner in used_blocks.items():
            if not self._test(self.block_bitmap, lba - self.data_lba):
                errors.append(f"{owner}: block LBA {lba} is not marked in the block bitmap")
        for i in range(self.part_lba + self.sec_cnt - self.data_lba):
            if self._test(self.block_bitmap, i) and self.data_lba + i not in used_blocks:
                warnings.append(f"block LBA {self.data_lba + i} is marked used but unreferenced")
        return errors, warnings, len(used_inodes), len(used_blocks)

    def _is_dir(self, path, ino):
        return self._types.get(ino) == FT_DIRECTORY


def main():
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("image")
    p.add_argument("--part", type=int, default=1, help="primary partition number (default 1)")
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("mkfs").add_argument("--sectors", type=int, required=True)
    sub.add_parser("ls").add_argument("path", nargs="?", default="/")
    g = sub.add_parser("get")
    g.add_argument("path")
    g.add_argument("out", nargs="?")
    pu = sub.add_parser("put")
    pu.add_argument("src")
    pu.add_argument("path")
    md = sub.add_parser("mkdir")
    md.add_argument("-p", dest="parents", action="store_true")
    md.add_argument("path")
    ins = sub.add_parser("install")
    ins.add_argument("src")
    ins.add_argument("dest", nargs="?", default="/")
    sub.add_parser("rm").add_argument("path")
    sub.add_parser("check")
    args = p.parse_args()

    fs = None
    try:
        if args.cmd == "mkfs":
            mkfs(args.image, args.sectors)
            return 0
        fs = Fs(args.image, args.part)
        if args.cmd == "ls":
            for name, ino, ftype, size in fs.ls(args.path):
                kind = "d" if ftype == FT_DIRECTORY else "-"
                print(f"{kind} {ino:5d} {size:8d} {name}")
        elif args.cmd == "get":
            data = fs.get(args.path)
            if args.out:
                with open(args.out, "wb") as f:
                    f.write(data)
            else:
                sys.stdout.buffer.write(data)
        elif args.cmd == "put":
            with open(args.src, "rb") as f:
                fs.put(f.read(), args.path)
        elif args.cmd == "mkdir":
            fs.mkdir(args.path, args.parents)
        elif args.cmd == "install":
            fs.install(args.src, args.dest)
        elif args.cmd == "rm":
            fs.rm(args.path)
        elif args.cmd == "check":
            errors, warnings, ninodes, nblocks = fs.check()
            for w in warnings:
                print("warning: " + w)
            for e in errors:
                print("error: " + e)
            print(f"{ninodes} inodes, {nblocks} blocks in use, "
                  f"{len(errors)} errors, {len(warnings)} warnings")
            return 1 if errors else 0
    except FsError as e:
        print(f"mayfs: {e}", file=sys.stderr)
        return 1
    finally:
        # Inodes, blocks and directory entries go to disk as they are made;
        # the bitmaps only here. Write them even after an error, so whatever
        # was linked in is also marked used (at worst a failed file's blocks
        # leak; they are never handed out twice).
        if fs is not None and args.cmd in ("put", "mkdir", "install", "rm"):
            fs.flush()
    return 0


if __name__ == "__main__":
    sys.exit(main())
