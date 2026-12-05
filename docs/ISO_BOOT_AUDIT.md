# Native ISO boot architecture audit

## Original storage path

Before this change, the iOS picker imported `.img`, `.raw`, and `.hvsparse`
files. Raw images were opened read/write by `host/winvm.c`; `.hvsparse` was
unpacked before startup. The primary and optional secondary image were attached
as PCIe NVMe controllers by `devices/winvirt.c`. `host/disk.c` uses bounded
positional `pread`/`pwrite` operations.

The board has a PCIe ECAM/MMIO root complex and BAR dispatch. The PCIe I/O-port
window remains unimplemented, so the new AHCI controller uses its standard
memory-mapped BAR. ISO media is attached separately from writable NVMe as an
AHCI/ATAPI CD-ROM using a positional, read-only ISO backend.

## Firmware boundary

The board maps externally supplied `code.fd` and persistent `vars.fd` files to
pflash. No EDK2 source or firmware binary is checked in, so the exact firmware
used by an app installation cannot be inspected. As a reference, upstream EDK2
`edk2-stable202611` ArmVirtQemu includes PCI/NVMe, `PartitionDxe` with El Torito,
FAT/UDF, and SCSI bus/disk modules. Its source module lists do not include
SATA-controller or ATA/ATAPI pass-through drivers. A pinned source patch adding
the latter modules is documented in `EDK2_ISO_BOOT.md`. The ATA/ATAPI INF
metadata does not establish AARCH64 build support. Exposing the standards-based
device does not prove the user's firmware can discover or boot it.

## Compatibility and lifecycle constraints

The existing NVMe disk path remains independent and writable. ISO media is a
separate read-only attachment using 2048-byte optical sectors. On final CPU0
exit, the VM joins secondary vCPUs, destroys the AHCI endpoint, then closes the
ISO and disk files. Whole-board resource destruction remains outside the
existing VM lifecycle, so this is not complete board reclamation.

## Validation boundary

The focused tests validate ISO reads and selected AHCI/ATAPI discovery, read,
capacity, reset, and write-protection behavior. They do not establish UEFI
driver compatibility or Windows Setup boot. That requires an AARCH64-compatible
firmware containing the required AHCI/ATAPI drivers and testing with a genuine
ARM64 installation ISO; neither firmware boot nor physical-device installation
has been verified.
