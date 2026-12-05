# Building EDK2 firmware with AHCI/ATAPI support

The app does not bundle firmware. `code.fd` and `vars.fd` are user-supplied,
and their drivers and boot entries are not introspected by the app.

The EDK2 `edk2-stable202611` release (commit
`556dcfb466e9f05affeaff881d738807f8156d3c`) `ArmVirtQemu` configuration is a useful reference:
it includes PCI and NVMe support, `PartitionDxe` (including El Torito), FAT,
and UDF filesystem drivers. It does not include the SATA controller and
ATA/ATAPI pass-through drivers in its checked-in firmware module lists. The
ISO boot implementation therefore needs a firmware image built with those
modules, in addition to the app's emulated AHCI controller.

## Reproducible source configuration

Use the upstream EDK2 release tag and source patch in this repository; do not
download prebuilt firmware binaries:

```sh
git clone --depth 1 --branch edk2-stable202611 https://github.com/tianocore/edk2.git edk2
cd edk2
git submodule update --init --recursive
git apply /absolute/path/to/WindowsiOS/docs/edk2-iso-boot.patch
make -C BaseTools
. edksetup.sh
build -a AARCH64 -t GCC5 -b RELEASE -p ArmVirtPkg/ArmVirtQemu.dsc
```

The patch adds `SataControllerDxe`, `AtaAtapiPassThru`, and `AtaBusDxe` to the
firmware build and flash-volume configuration. The existing ArmVirtQemu flash
volume already includes `ScsiBusDxe` and `ScsiDiskDxe`; it also supplies PCI
discovery, El Torito partition parsing, and FAT/UDF filesystem support.

The patch is a firmware build starting point, not a claim that the resulting
binary has booted this VM. In particular, EDK2's ATA/ATAPI INF metadata does
not list AARCH64 among its reference architectures. Confirm that the selected
EDK2 revision builds these modules for AARCH64 and inspect the resulting
firmware before using it. The project CI deliberately does not fetch EDK2 or
firmware. Build output naming, NVRAM initialization, firmware layout, and
El Torito boot selection must be checked for the EDK2 revision actually built.

Copy the resulting code image and an initialized variable-store image to the
machine directory as `code.fd` and `vars.fd`. Back up any existing `vars.fd`
before replacing it: it contains persistent UEFI boot entries and other guest
firmware variables. The board maps the code and variable images into its
64 MiB pflash windows and pads a shorter image with erased-flash bytes.

For evidence, record the EDK2 commit, build command, firmware hashes, UEFI
device enumeration, El Torito boot selection, and whether the ARM64 Windows
Setup application actually starts. An IPA build alone does not verify firmware
or guest boot.
