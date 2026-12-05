# Native ISO boot architecture audit

## Existing storage path

The iOS picker imports `.img`, `.raw`, and `.hvsparse` files. Raw images are opened
read/write by `host/winvm.c`; `.hvsparse` is unpacked before startup. The primary
and optional secondary image are attached as PCIe NVMe controllers by
`devices/winvirt.c`. `host/disk.c` uses bounded positional `pread`/`pwrite`
operations, so the file backend can support read-only random access without
loading an image into memory.

The board has a PCIe ECAM/MMIO root complex and BAR dispatch, but the current
storage devices are NVMe only. There is no AHCI, ATAPI, SCSI CD-ROM, or optical
media implementation. The PCIe I/O-port window is currently unimplemented; an
AHCI controller can instead use its standard memory-mapped BAR.

## Firmware boundary

The board maps externally supplied `code.fd` and persistent `vars.fd` files to
pflash. No EDK2 source or firmware binary is checked in, so the exact firmware
used by an app installation cannot be inspected. As a reference, upstream EDK2
`edk2-stable202611` ArmVirtQemu includes PCI/NVMe, `PartitionDxe` with El Torito,
and FAT/UDF filesystem support, but its source module lists do not include
SATA-controller or ATA/ATAPI pass-through drivers. The required AHCI/ATAPI and
SCSI disk modules are listed in `EDK2_ISO_BOOT.md` with a pinned source patch.
The ATA/ATAPI driver architecture support remains unverified for AARCH64.
Exposing the standards-based device is necessary but does not prove that a
user's firmware contains usable drivers. Firmware boot must be verified with
the actual `code.fd`/`vars.fd`.

## Compatibility and lifecycle constraints

The existing NVMe disk path must remain independent and writable. ISO media must
be a separate read-only attachment and use 2048-byte optical sectors. The
current VM teardown is incomplete: `hv_winvm_stop` halts CPUs and flushes the
primary disk, but does not destroy the board or join every started VM thread.
An optical file descriptor must not be closed while a guest command may still be
using it; full VM resource reclamation is a broader pre-existing limitation.

## Minimum implementation changes

Native optical boot requires a streaming ISO reader, a PCIe AHCI controller with
an ATAPI packet device and optical read commands, an optional CD-ROM path in VM
configuration, and iOS import/selection of ISO media. The device must be
enumerated separately from NVMe. Testing in this repository can validate the
reader and controller protocol, but cannot establish UEFI or Windows Setup boot
without a compatible external firmware image and a genuine ARM64 installation
ISO.
