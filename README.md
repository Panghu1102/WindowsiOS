# WindowsiOS

WindowsiOS is an ARM64 iOS application and software virtualization project. It combines an ARM64-to-ARM64 dynamic binary translator, a software MMU, and a custom UEFI/ACPI/PCIe virtual machine board to run a user-provided ARM64 guest disk. The app targets iPhone and iPad build families and uses a responsive display surface; the prior foldable/Duo screenshots and helper scripts are not evidence of compatibility on conventional iPhones.

**Compatibility status:** iOS 17 or later and ARM64 are the project build targets. iPhone 16 Pro Max is the primary conventional-device validation target, but this repository has not established a physical-device build, JIT activation, install, or Windows boot on that phone. A successful IPA build does not prove that Windows boots. See [`docs/ARCHITECTURE_AUDIT.md`](docs/ARCHITECTURE_AUDIT.md) and [`docs/TESTING.md`](docs/TESTING.md).

## What is implemented

- ARM64 guest instruction decoding/translation and a 4 KiB software MMU (`core/`).
- UEFI pflash, ACPI, GICv3/ITS, PCIe, NVMe, xHCI keyboard/tablet, VirtIO network, HDA, and Metal framebuffer (`devices/`).
- iOS SwiftUI/UIKit front end with orientation-aware display geometry, file import for prepared disks, dynamic device diagnostics, and conservative guest RAM choices (`ios/`).
- Raw disk I/O. `.hvsparse` is a sparse file-transfer wrapper that the app expands before opening the raw disk (`host/`).

The VM does not use Apple's Hypervisor.framework and does not emulate x64 guest CPUs. It is not a generic PC emulator: only the guest CPU instructions and virtual hardware implemented in this code are available.

## Build an IPA with GitHub Actions

The workflow is [`.github/workflows/build-ipa.yml`](.github/workflows/build-ipa.yml). It runs on pushes to `main`, `v*` tags, and manual dispatch.

1. Open **Actions** in GitHub and select **Build iOS IPA**.
2. Click **Run workflow** and choose Debug or Release.
3. Download the `WindowsiOS-Universal-...` artifact from the completed run.
4. Download `WindowsiOS-build-records-...` for toolchain details, logs, configuration, and the IPA validation report.

Unsigned IPA packaging is the default. **An unsigned IPA cannot be installed directly on a normal iPhone.** To enable a development-signed build, configure the repository Actions secrets `APPLE_CERTIFICATE_BASE64`, `APPLE_CERTIFICATE_PASSWORD`, `PROVISIONING_PROFILE_BASE64`, and `KEYCHAIN_PASSWORD`. The provisioning profile must match the app bundle identifier `me.ammaar.windowsios`. Signing does not activate the debugger-assisted JIT. See [`docs/BUILDING.md`](docs/BUILDING.md) for signing, installation, and JIT notes.

## Windows image preparation

The VM accepts raw GPT disks with an ARM64 UEFI boot manager. It does not directly open VHD/VHDX/QCOW2 or ISO/ESD install media. Use `tools/windows-image/convert-image.sh` to convert a licensed VHD/VHDX/QCOW2 to raw with `qemu-img`, then validate and prepare it:

```sh
python3 tools/windows-image/inspect_image.py /path/to/windows-arm64.raw
make build/hvsparse
tools/windows-image/prepare-image.sh windows-arm64.raw windows-arm64.hvsparse
```

Windows and EDK2 firmware are not included. Microsoft publishes an ARM64 Windows 11 IoT Enterprise LTSC 2024 evaluation edition, but the repository's existing installer script prepares a separate Windows 11 Pro ARM64 configuration. LTSC boot and device-driver compatibility on this virtual board have not been established. Read [`docs/WINDOWS_IMAGE_SETUP.md`](docs/WINDOWS_IMAGE_SETUP.md) before preparing or importing an image.

## Local development

Requires Apple-silicon macOS, Xcode 16.x, XcodeGen, Meson, Ninja, pkg-config, and Python 3:

```sh
./scripts/build_ios_deps.sh
make ios-lib test-core
xcodegen generate --spec ios/project.yml
xcodebuild -project ios/WindowsiOS.xcodeproj -scheme WindowsiOS \
  -configuration Debug -sdk iphoneos -destination 'generic/platform=iOS' \
  CODE_SIGNING_ALLOWED=NO build
```

Portable image/IPA checks:

```sh
python3 -m unittest tools/windows-image/test_inspect_image.py tests/test_validate_ipa.py
```

## JIT and platform restrictions

The VM requires executable JIT memory. The current iOS implementation checks debugger state and uses a debugger-assisted/private BRK-based mapping path; it does not fall back to an interpreter. Ordinary App Store/TestFlight signing is not a supported JIT activation route. A development provisioning profile and compatible external JIT/debugger workflow are required, and OS updates may break that workflow. See [`docs/BUILDING.md`](docs/BUILDING.md).

## Project documentation

- [Architecture and compatibility audit](docs/ARCHITECTURE_AUDIT.md)
- [Windows image setup](docs/WINDOWS_IMAGE_SETUP.md)
- [Build, signing, install, and JIT](docs/BUILDING.md)
- [Automated and physical-device testing](docs/TESTING.md)
- [Third-party notices](THIRD_PARTY_NOTICES.md)

## License

GPL-2.0-or-later. See [`LICENSE`](LICENSE) and [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
