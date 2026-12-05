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
pflash. No EDK2 source, firmware binary, or firmware build configuration is
checked in. Therefore the exact firmware's PCI/AHCI, ATAPI, ISO filesystem,
El Torito, and ARM64 EFI application support cannot be established from this
repository. Exposing a standards-based AHCI/ATAPI device is necessary but does
not prove that a user's firmware contains the drivers needed to discover and
boot it. Firmware boot must be verified with the actual `code.fd`/`vars.fd`.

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
