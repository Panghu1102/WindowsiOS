# Preparing a Windows ARM64 image

The VM's NVMe backend (`host/disk.c`) accepts a **raw disk file**. `.hvsparse` is the project's sparse file-transfer container; it is expanded to raw before the NVMe controller opens it. VHD, VHDX, QCOW2, ESD, and WIM are not direct VM disk formats.

Installer mode accepts an ISO-9660 `.iso` separately and attaches it as a
read-only 2048-byte ATAPI optical medium behind the emulated PCIe AHCI
controller. It is not attached as NVMe and is not converted or extracted. The
streaming backend validates the ISO-9660 primary volume descriptor and uses
positional reads.

## Licensing and candidate editions

Obtain Windows media from Microsoft using a license/account that permits the intended use. The official Windows 11 IoT Enterprise LTSC 2024 Evaluation Center page offers an ARM64 edition: [Microsoft Evaluation Center](https://www.microsoft.com/en-us/evalcenter/download-windows-11-iot-enterprise-ltsc-eval). Microsoft documents that IoT Enterprise on Arm is a native ARM64 product and that device drivers must be built for Arm64: [Windows IoT Enterprise on Arm](https://learn.microsoft.com/en-us/windows/iot/iot-enterprise/arm64/arm_overview). Do not redistribute that media or include it in this repository, releases, or CI artifacts.

Microsoft documents Windows 10 IoT Enterprise LTSC 2021 Arm64 servicing, but this repository has not verified a legally obtainable ARM64 installation ISO for that release or tested its boot flow: [IoT Enterprise release history](https://learn.microsoft.com/en-us/windows/iot/iot-enterprise/whats-new/release-history). Do not infer install-media availability from update-package architecture.

The existing `scripts/provision_windows_arm64.py` is tied to a specific Windows 11 Pro ARM64 ESD/index and macOS utilities. It is not a supported IoT LTSC installer. LTSC needs an independently prepared, licensed guest image. Do not select x64 media: this engine runs ARM64 guest instructions on an ARM64 host and does not provide x64 CPU emulation.

The legacy `scripts/optimize_windows_lite.py` changes Windows offline registry settings, including disabling Defender protections and Windows Update services. It is not run by the app or CI and should not be used on a network-connected guest without understanding and accepting those security consequences. No such changes are required by the VM.

## Required disk layout and boot assumptions

For installed-Windows mode, prepare the guest as a GPT raw disk with:

- A FAT32 EFI System Partition.
- `EFI/Microsoft/Boot/bootmgfw.efi` built for ARM64 and an EFI BCD store.
- A Windows data partition.
- Windows installed for ARM64 UEFI, with storage and platform drivers available for the VM's ACPI/PCIe/NVMe board.

The existing board provides EDK2-compatible pflash, ACPI, GICv3/ITS, PCIe, and NVMe. The image must be prepared for that firmware/platform; a valid PE/COFF ARM64 boot manager alone does not establish that Windows will boot. The VM does not bundle firmware or Windows drivers.

## Import and install from ISO

Import the ISO and choose **Windows Installer (ISO)**. The ISO remains stored in
the machine directory and is mounted read-only. The guest keeps its separately
configured writable NVMe disk; to avoid changing an existing installation,
create a new blank 64 GiB NVMe target in the app before booting Setup. Windows
Setup can partition that empty disk. After installation, shut down the guest
and switch to **Installed Windows** mode. The ISO stays available for repair or
reinstallation.

The VM firmware is user-supplied. Its exact contents are not inspectable or
controlled by this app. A compatible UEFI image must include PCIe enumeration,
an AHCI/ATAPI driver, optical Block I/O, El Torito support, and a filesystem
driver capable of opening the ARM64 EFI boot application on the disc. Use the
firmware boot manager if it does not select the CD-ROM automatically. Merely
attaching the virtual CD-ROM does not guarantee that the supplied firmware can
boot it. See [the ISO architecture audit](ISO_BOOT_AUDIT.md).

## Inspect, convert, validate, and transfer

The image inspector is standard-library Python and validates GPT CRCs, EFI partition FAT32, the ARM64 Windows boot manager, BCD presence, and a Windows basic-data partition:

```sh
python3 tools/windows-image/inspect_image.py /path/to/windows-arm64.raw
python3 -m unittest tools/windows-image/test_inspect_image.py
```

Convert a user-provided VHDX, QCOW2, or VHD container to raw with QEMU's `qemu-img`, then validate:

```sh
tools/windows-image/convert-image.sh source.vhdx windows-arm64.raw
```

Only the converted raw file is consumed by NVMe. Complete installation and
driver injection using a licensed ARM64 installation workflow before
conversion/inspection. Do not overwrite an existing output file with the
conversion script.

To create the app's transfer container:

```sh
make build/hvsparse
tools/windows-image/prepare-image.sh windows-arm64.raw windows-arm64.hvsparse
```

Import `.img`, `.raw`, `.hvsparse`, or `.iso` from the Files picker. The app
stores media under `Documents/Machines/Win11`; `.hvsparse` is unpacked to raw on
first boot. ISO files are validated and copied without loading the complete
image into memory. Supply compatible `code.fd` and `vars.fd` in that same
directory using Files/iTunes File Sharing. Firmware and NVRAM are not bundled.

## LTSC validation status

The official Windows 11 IoT Enterprise LTSC 2024 evaluation media has an ARM64 edition, so it is a candidate for a licensed test image. No LTSC image was downloaded, altered, or booted as part of this repository change. The inspector determines the EFI boot-manager architecture and basic disk layout; it does not inspect every Windows system binary, verify licensing, install drivers, or prove bootability. A physical iPhone test must separately verify firmware initialization, Windows boot, NVMe, display, input, networking, audio, shutdown, and stability.
