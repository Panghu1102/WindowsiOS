import importlib.util
import struct
import tempfile
import unittest
import zlib
from pathlib import Path

spec = importlib.util.spec_from_file_location(
    "inspect_image", Path(__file__).with_name("inspect_image.py")
)
inspect_image = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inspect_image)


def make_raw_disk(path, machine):
    sector = 512
    esp_start, esp_sectors = 2048, 80000
    data_start, data_sectors = esp_start + esp_sectors, 50000
    image_size = (data_start + data_sectors + 34) * sector
    image = bytearray(image_size)

    image[510:512] = b"\x55\xaa"
    struct.pack_into("<I", image, 446 + 4, 0xEE)
    struct.pack_into("<II", image, 446 + 8, 1, image_size // sector - 1)

    entry_size = 128
    table = bytearray(entry_size * 128)
    entries = [
        (inspect_image.EFI_SYSTEM_PARTITION, esp_start, esp_start + esp_sectors - 1),
        (inspect_image.MICROSOFT_BASIC_DATA, data_start, data_start + data_sectors - 1),
    ]
    for index, (kind, first, last) in enumerate(entries):
        offset = index * entry_size
        table[offset:offset + 16] = kind
        table[offset + 16:offset + 32] = bytes([index + 1]) * 16
        struct.pack_into("<QQ", table, offset + 32, first, last)
    image[2 * sector:2 * sector + len(table)] = table
    header = bytearray(sector)
    header[:8] = b"EFI PART"
    struct.pack_into("<I", header, 8, 0x00010000)
    struct.pack_into("<I", header, 12, 92)
    struct.pack_into("<Q", header, 24, 1)
    struct.pack_into("<Q", header, 32, image_size // sector - 1)
    struct.pack_into("<QQ", header, 40, 34, image_size // sector - 34)
    header[56:72] = bytes(range(16))
    struct.pack_into("<QIII", header, 72, 2, 128, entry_size, zlib.crc32(table) & 0xFFFFFFFF)
    header_copy = bytearray(header[:92])
    header_copy[16:20] = bytes(4)
    struct.pack_into("<I", header, 16, zlib.crc32(header_copy) & 0xFFFFFFFF)
    image[sector:2 * sector] = header

    # FAT32 layout: 32 reserved sectors, two 625-sector FATs, one-sector clusters.
    esp = esp_start * sector
    boot = bytearray(sector)
    struct.pack_into("<H", boot, 11, sector)
    boot[13] = 1
    struct.pack_into("<H", boot, 14, 32)
    boot[16] = 2
    struct.pack_into("<I", boot, 32, esp_sectors)
    struct.pack_into("<I", boot, 36, 625)
    struct.pack_into("<I", boot, 44, 2)
    boot[510:512] = b"\x55\xaa"
    image[esp:esp + sector] = boot
    fat_start = esp + 32 * sector
    fat = bytearray(625 * sector)
    for cluster in range(2, 8):
        struct.pack_into("<I", fat, cluster * 4, 0x0FFFFFFF)
    image[fat_start:fat_start + len(fat)] = fat
    image[fat_start + len(fat):fat_start + 2 * len(fat)] = fat
    data = esp + (32 + 2 * 625) * sector

    def short_entry(name, attr, cluster, size=0):
        entry = bytearray(32)
        entry[:11] = name.ljust(11, b" ")
        entry[11] = attr
        struct.pack_into("<H", entry, 26, cluster)
        struct.pack_into("<I", entry, 28, size)
        return entry

    def long_entry(name):
        units = list(name.encode("utf-16le"))
        raw_units = [units[i] | (units[i + 1] << 8) for i in range(0, len(units), 2)]
        raw_units = (raw_units + [0, 0xFFFF] * 13)[:13]
        entry = bytearray(32)
        entry[0] = 0x41
        entry[11] = 0x0F
        entry[1:11] = struct.pack("<5H", *raw_units[:5])
        entry[14:26] = struct.pack("<6H", *raw_units[5:11])
        entry[28:32] = struct.pack("<2H", *raw_units[11:13])
        return entry

    def directory(cluster, entries):
        raw = b"".join(entries + [bytearray(32)])
        image[data + (cluster - 2) * sector:data + (cluster - 1) * sector] = raw[:sector]

    directory(2, [short_entry(b"EFI", 0x10, 3)])
    directory(3, [long_entry("Microsoft"), short_entry(b"MICROSOF", 0x10, 4)])
    directory(4, [short_entry(b"BOOT", 0x10, 5)])
    directory(5, [
        long_entry("bootmgfw.efi"), short_entry(b"BOOTMG~1EFI", 0x20, 6, 128),
        short_entry(b"BCD", 0x20, 7, 8),
    ])
    pe = bytearray(128)
    pe[:2] = b"MZ"
    struct.pack_into("<I", pe, 0x3C, 64)
    pe[64:68] = b"PE\0\0"
    struct.pack_into("<H", pe, 68, machine)
    image[data + 4 * sector:data + 4 * sector + len(pe)] = pe
    image[data + 5 * sector:data + 5 * sector + 8] = b"BCD data"
    path.write_bytes(image)


class ImageValidationTests(unittest.TestCase):
    def test_accepts_arm64_raw_gpt_image(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            path = Path(temp_dir) / "windows.img"
            make_raw_disk(path, inspect_image.ARM64_PE_MACHINE)
            report = inspect_image.inspect_image(path)
            self.assertEqual(report["architecture"], "ARM64")
            self.assertEqual(report["format"], "raw")

    def test_rejects_x64_boot_manager(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            path = Path(temp_dir) / "windows.img"
            make_raw_disk(path, 0x8664)
            with self.assertRaisesRegex(inspect_image.ImageError, "not ARM64"):
                inspect_image.inspect_image(path)


if __name__ == "__main__":
    unittest.main()
