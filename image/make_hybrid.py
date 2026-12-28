#!/usr/bin/env python3
"""Build a hybrid ChromeOS arm64 disk: R129 generic EFI/kernel + cherry ChromeOS rootfs + fresh STATE.

Spike tool, not production. Layout follows R129 GPT with ROOT-A enlarged and STATE moved after it.
"""
import os
import struct
import uuid
import zlib

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = os.path.join(HERE, "images/cros-r129-arm64-test.bin")
CHERRY_ROOT = os.path.join(HERE, "work/cherry-root.img")
EFI = os.path.join(HERE, "work/efi-hybrid.img")
STATE = os.path.join(HERE, "work/state.img")
OUT = os.path.join(HERE, "images/chromeos.bin")

CHERRY_ROOT_PARTUUID = uuid.UUID("2bf73fd4-b34a-854b-8292-31f6ca028bbc")
ROOT_A_START = 712704
ROOT_A_SECTORS = 8388608            # 4 GiB
STATE_START = ROOT_A_START + ROOT_A_SECTORS   # 9101312
STATE_SECTORS = 16777216            # 8 GiB


def read_gpt_entries(f):
    f.seek(2 * 512)
    return bytearray(f.read(128 * 128))


def write_gpt(path, total_sectors, entries, disk_guid):
    entries_crc = zlib.crc32(bytes(entries)) & 0xFFFFFFFF
    last_usable = total_sectors - 34

    def header(current, backup, entries_lba):
        h = bytearray(92)
        struct.pack_into("<8sIIIIQQQQ16sQIII", h, 0,
                         b"EFI PART", 0x00010000, 92, 0, 0,
                         current, backup, 34, last_usable,
                         disk_guid, entries_lba, 128, 128, entries_crc)
        crc = zlib.crc32(bytes(h)) & 0xFFFFFFFF
        struct.pack_into("<I", h, 16, crc)
        return bytes(h)

    with open(path, "r+b") as f:
        # protective MBR
        mbr = bytearray(512)
        mbr[446:462] = bytes([0x00, 0x00, 0x02, 0x00, 0xEE, 0xFF, 0xFF, 0xFF, 0x01, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF])
        struct.pack_into("<H", mbr, 510, 0xAA55)
        f.seek(0); f.write(mbr)
        f.seek(512); f.write(header(1, total_sectors - 1, 2))
        f.seek(2 * 512); f.write(entries)
        backup_entries_lba = total_sectors - 33
        f.seek(backup_entries_lba * 512); f.write(entries)
        f.seek((total_sectors - 1) * 512)
        f.write(header(total_sectors - 1, 1, backup_entries_lba))


def copy_range(src, src_off, dst, dst_off, length):
    """Copy bytes; skip all-zero chunks so the raw image stays sparse on APFS."""
    with open(src, "rb") as s, open(dst, "r+b") as d:
        s.seek(src_off)
        pos = dst_off
        remaining = length
        while remaining > 0:
            chunk = s.read(min(remaining, 16 * 1024 * 1024))
            if not chunk:
                break
            if chunk.count(0) != len(chunk):
                d.seek(pos)
                d.write(chunk)
            pos += len(chunk)
            remaining -= len(chunk)
        # If the source was shorter than length the destination is already zeroed by truncate.


def main():
    with open(BASE, "rb") as f:
        f.seek(512)
        hdr = f.read(92)
        disk_guid = hdr[56:72]
        entries = read_gpt_entries(f)

    def entry(i):
        return entries[(i - 1) * 128:i * 128]

    # 1. STATE: relocate + resize
    e = bytearray(entry(1))
    struct.pack_into("<QQ", e, 32, STATE_START, STATE_START + STATE_SECTORS - 1)
    entries[0:128] = e

    # 2. ROOT-A: enlarge to 4GiB, adopt cherry's PARTUUID
    e = bytearray(entry(3))
    struct.pack_into("<QQ", e, 32, ROOT_A_START, ROOT_A_START + ROOT_A_SECTORS - 1)
    e[16:32] = CHERRY_ROOT_PARTUUID.bytes_le
    entries[256:384] = e

    total_sectors = STATE_START + STATE_SECTORS + 33
    print("total sectors", total_sectors, "=", round(total_sectors * 512 / 1e9, 2), "GB")

    if os.path.exists(OUT):
        os.remove(OUT)
    with open(OUT, "wb") as f:
        f.truncate(total_sectors * 512)
    write_gpt(OUT, total_sectors, entries, disk_guid)

    # write partition payloads from R129 base (sector offsets)
    r129 = {
        4: (151552, 131072),    # KERN-B
        5: (708608, 4096),      # ROOT-B
        8: (282624, 32768),     # OEM
        11: (64, 16384),        # RWFW
    }
    for part, (start, count) in r129.items():
        copy_range(BASE, start * 512, OUT, start * 512, count * 512)
        print("copied R129 partition", part, "at", start)

    # EFI-SYSTEM (modified grub, no verity, root=cherry)
    copy_range(EFI, 0, OUT, 446464 * 512, os.path.getsize(EFI))
    print("wrote EFI-SYSTEM")

    # ROOT-A = cherry rootfs (pad to full 4GiB)
    root_len = os.path.getsize(CHERRY_ROOT)
    copy_range(CHERRY_ROOT, 0, OUT, ROOT_A_START * 512, root_len)
    print("wrote cherry rootfs", root_len)
    # ensure tail of partition is zeroed (ftruncate already zeroed, nothing to do)

    # STATE = fresh ext4
    copy_range(STATE, 0, OUT, STATE_START * 512, os.path.getsize(STATE))
    print("wrote fresh STATE")

    # drop backup GPT last
    write_gpt(OUT, total_sectors, entries, disk_guid)
    print("done:", OUT)


if __name__ == "__main__":
    main()
