#!/usr/bin/env python3
"""Validate a raw Windows ARM64 GPT disk image for this project's NVMe path."""

import argparse
import json
import struct
import sys
import zlib
from pathlib import Path

SECTOR_SIZE = 512
EFI_SYSTEM_PARTITION = bytes.fromhex("28732ac1f81fd211ba4b00a0c93ec93b")
MICROSOFT_BASIC_DATA = bytes.fromhex("a2a0d0eb e5b9 3344 87c0 68b6b72699c7".replace(" ", ""))
ARM64_PE_MACHINE = 0xAA64


class ImageError(Exception):
    pass


def read_at(stream, offset, length):
    stream.seek(offset)
    data = stream.read(length)
    if len(data) != length:
        raise ImageError(f"short read at byte offset {offset}")
    return data


def gpt_partitions(stream, image_size):
    if image_size < 3 * SECTOR_SIZE:
        raise ImageError("image is too small to contain a GPT")
    header = read_at(stream, SECTOR_SIZE, SECTOR_SIZE)
    if header[:8] != b"EFI PART":
        raise ImageError("missing primary GPT header")

    header_size, header_crc = struct.unpack_from("<II", header, 12)
    if header_size < 92 or header_size > SECTOR_SIZE:
        raise ImageError("invalid GPT header size")
    header_copy = bytearray(header[:header_size])
    header_copy[16:20] = b"\0" * 4
    if zlib.crc32(header_copy) & 0xFFFFFFFF != header_crc:
        raise ImageError("GPT header CRC mismatch")

    entries_lba, entry_count, entry_size, entries_crc = struct.unpack_from("<QIII", header, 72)
    if entry_count == 0 or entry_count > 4096 or entry_size < 128 or entry_size > 4096:
        raise ImageError("unsupported GPT partition table dimensions")
    table_length = entry_count * entry_size
    table_offset = entries_lba * SECTOR_SIZE
    if table_offset + table_length > image_size:
        raise ImageError("GPT partition table exceeds image bounds")
    table = read_at(stream, table_offset, table_length)
    if zlib.crc32(table) & 0xFFFFFFFF != entries_crc:
        raise ImageError("GPT partition table CRC mismatch")

    partitions = []
    for index in range(entry_count):
        entry = table[index * entry_size:(index + 1) * entry_size]
        kind = entry[:16]
        if kind == bytes(16):
            continue
        first, last = struct.unpack_from("<QQ", entry, 32)
        if last < first or (last + 1) * SECTOR_SIZE > image_size:
            raise ImageError(f"GPT partition {index + 1} exceeds image bounds")
        partitions.append({
            "type": kind,
            "first_lba": first,
            "last_lba": last,
        })
    return partitions


class Fat32:
    def __init__(self, stream, partition):
        self.stream = stream
        self.start = partition["first_lba"] * SECTOR_SIZE
        self.length = (partition["last_lba"] - partition["first_lba"] + 1) * SECTOR_SIZE
        boot = read_at(stream, self.start, SECTOR_SIZE)
        if boot[510:512] != b"\x55\xaa":
            raise ImageError("EFI System Partition has no FAT boot signature")
        self.bytes_per_sector = struct.unpack_from("<H", boot, 11)[0]
        self.sectors_per_cluster = boot[13]
        self.reserved_sectors = struct.unpack_from("<H", boot, 14)[0]
        self.fat_count = boot[16]
        self.fat_sectors = struct.unpack_from("<I", boot, 36)[0]
        self.root_cluster = struct.unpack_from("<I", boot, 44)[0] & 0x0FFFFFFF
        if (self.bytes_per_sector != SECTOR_SIZE or self.sectors_per_cluster == 0
                or self.sectors_per_cluster & (self.sectors_per_cluster - 1)
                or self.reserved_sectors == 0 or self.fat_count == 0
                or self.fat_sectors == 0 or self.root_cluster < 2):
            raise ImageError("EFI System Partition is not a supported FAT32 volume")
        self.cluster_size = self.bytes_per_sector * self.sectors_per_cluster
        self.fat_offset = self.start + self.reserved_sectors * self.bytes_per_sector
        self.data_offset = self.fat_offset + self.fat_count * self.fat_sectors * self.bytes_per_sector
        if self.data_offset >= self.start + self.length:
            raise ImageError("FAT32 data area is outside the EFI partition")

    def cluster_offset(self, cluster):
        offset = self.data_offset + (cluster - 2) * self.cluster_size
        if cluster < 2 or offset + self.cluster_size > self.start + self.length:
            raise ImageError("FAT32 cluster is outside the EFI partition")
        return offset

    def cluster_chain(self, first):
        cluster = first
        visited = set()
        while cluster < 0x0FFFFFF8:
            if cluster < 2 or cluster in visited or len(visited) > 1_000_000:
                raise ImageError("invalid or cyclic FAT32 cluster chain")
            visited.add(cluster)
            yield cluster
            fat_entry = read_at(self.stream, self.fat_offset + cluster * 4, 4)
            cluster = struct.unpack("<I", fat_entry)[0] & 0x0FFFFFFF

    def directory_entries(self, cluster):
        data = b"".join(read_at(self.stream, self.cluster_offset(c), self.cluster_size)
                        for c in self.cluster_chain(cluster))
        long_names = {}
        for offset in range(0, len(data), 32):
            entry = data[offset:offset + 32]
            if len(entry) < 32 or entry[0] == 0:
                break
            if entry[0] == 0xE5:
                long_names.clear()
                continue
            if entry[11] == 0x0F:
                order = entry[0] & 0x1F
                units = entry[1:11] + entry[14:26] + entry[28:32]
                long_names[order] = units
                continue
            if entry[11] & 0x08:
                long_names.clear()
                continue
            if long_names:
                name = b"".join(long_names[index] for index in sorted(long_names))
                display_name = name.decode("utf-16le", errors="ignore").split("\0", 1)[0].rstrip("\uffff")
            else:
                short = entry[:8].decode("ascii", errors="ignore").rstrip()
                suffix = entry[8:11].decode("ascii", errors="ignore").rstrip()
                display_name = f"{short}.{suffix}" if suffix else short
            first_cluster = (struct.unpack_from("<H", entry, 20)[0] << 16) | struct.unpack_from("<H", entry, 26)[0]
            size = struct.unpack_from("<I", entry, 28)[0]
            yield display_name, entry[11], first_cluster, size
            long_names.clear()

    def find(self, path):
        components = [part for part in path.strip("/").split("/") if part]
        cluster = self.root_cluster
        for index, component in enumerate(components):
            found = next((entry for entry in self.directory_entries(cluster)
                          if entry[0].casefold() == component.casefold()), None)
            if found is None:
                raise ImageError(f"EFI System Partition is missing {path}")
            name, attributes, next_cluster, size = found
            if index < len(components) - 1:
                if not attributes & 0x10:
                    raise ImageError(f"{name} in {path} is not a directory")
                cluster = next_cluster
        return found

    def read_file(self, path):
        _, attributes, first_cluster, size = self.find(path)
        if attributes & 0x10 or size == 0 or size > (128 << 20):
            raise ImageError(f"{path} is not a supported regular file")
        data = b"".join(read_at(self.stream, self.cluster_offset(cluster), self.cluster_size)
                        for cluster in self.cluster_chain(first_cluster))
        return data[:size]


def pe_machine(data):
    if len(data) < 64 or data[:2] != b"MZ":
        raise ImageError("Windows boot file is not a PE/COFF executable")
    pe_offset = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_offset + 6 > len(data) or data[pe_offset:pe_offset + 4] != b"PE\0\0":
        raise ImageError("Windows boot file has an invalid PE signature")
    return struct.unpack_from("<H", data, pe_offset + 4)[0]


def inspect_image(path):
    image = Path(path)
    if not image.is_file():
        raise ImageError(f"image does not exist: {image}")
    size = image.stat().st_size
    if size < 64 * 1024 * 1024:
        raise ImageError("raw disk image is smaller than the supported 64 MiB minimum")
    with image.open("rb") as stream:
        if read_at(stream, 510, 2) != b"\x55\xaa":
            raise ImageError("missing protective MBR signature")
        partitions = gpt_partitions(stream, size)
        esp = next((part for part in partitions if part["type"] == EFI_SYSTEM_PARTITION), None)
        data_partitions = [part for part in partitions if part["type"] == MICROSOFT_BASIC_DATA]
        if esp is None:
            raise ImageError("GPT has no EFI System Partition")
        if not data_partitions:
            raise ImageError("GPT has no Microsoft basic-data partition for Windows")
        fat = Fat32(stream, esp)
        bootloader_path = "EFI/Microsoft/Boot/bootmgfw.efi"
        bootloader = fat.read_file(bootloader_path)
        machine = pe_machine(bootloader)
        if machine != ARM64_PE_MACHINE:
            raise ImageError(f"Windows UEFI boot manager is not ARM64 (PE machine 0x{machine:04x})")
        fat.find("EFI/Microsoft/Boot/BCD")
    return {
        "path": str(image),
        "format": "raw",
        "size_bytes": size,
        "architecture": "ARM64",
        "partition_table": "GPT",
        "efi_system_partition": "FAT32",
        "windows_partition_count": len(data_partitions),
        "bootloader": bootloader_path,
        "bootloader_pe_machine": f"0x{machine:04x}",
        "boot_configuration": "present",
        "valid_for_project_raw_nvme_path": True,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", help="user-provided raw GPT disk image (.img or .raw)")
    parser.add_argument("--json", action="store_true", help="print a machine-readable report")
    args = parser.parse_args()
    try:
        report = inspect_image(args.image)
    except (OSError, ImageError) as error:
        print(f"image validation failed: {error}", file=sys.stderr)
        return 1
    if args.json:
        print(json.dumps(report, indent=2))
    else:
        print(f"Validated {report['architecture']} Windows UEFI boot disk: {report['path']}")
        print(f"Format: RAW; partitioning: GPT; EFI: FAT32; Windows data partitions: {report['windows_partition_count']}")
        print("This verifies the ARM64 boot manager and GPT/EFI structure, not that Windows boots on an iPhone.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
