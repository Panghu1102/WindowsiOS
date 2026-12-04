# Architecture audit

## Scope and evidence

This audit follows the checked-in implementation, not the previous README claims. The current source tree contains a SwiftUI/UIKit iOS shell, an ARM64-to-ARM64 dynamic binary translator, a software stage-1 MMU, and a custom virtual PC. It does not contain a Windows image, EDK2 firmware blob, or a generated Xcode project. The project is generated from `ios/project.yml` with XcodeGen.

## Startup and image flow

`WindowsiOSApp` creates `VMViewModel`; the view model installs the native bridge and tries to acquire JIT when the app becomes active. `WinIOSBridge.prepareAndStartWithLayer` requires a live JIT and user-provided `code.fd`, `vars.fd`, and a disk image. It expands an optional `.hvsparse` transfer file to a raw image, then calls `hv_winvm_create` and starts the vCPU threads. The app persists diagnostic text and periodic framebuffer snapshots in Documents.

The VM firmware is supplied externally: `devices/winvirt.c` maps `code.fd` and persistent `vars.fd` into two 64 MiB pflash devices. The board resets the primary CPU at the firmware address with an FDT pointer. The platform publishes ACPI tables and PCIe topology for the Windows guest. `host/disk.c` performs positional reads/writes against a raw file; it does not parse VHD/VHDX or QCOW2. `host/hvsparse.c` is a sparse transfer encoding, not a guest-visible block format.

The checked-in `scripts/provision_windows_arm64.py` is a macOS provisioning flow for a particular Windows 11 Pro ARM64 ESD and assumes external EDK2 firmware and host utilities. It is not a generic LTSC image installer. The app itself currently expects an already prepared raw GPT/NVMe disk.

## CPU execution and memory

`core/classify.c`, `core/operands.c`, `core/translate.c`, and `core/dispatch.c` decode guest AArch64 instructions and emit host AArch64 code into a JIT region. `host/enter.S` saves host state, loads guest state, and enters translated blocks. This is software dynamic binary translation, not Apple `Hypervisor.framework`, QEMU TCG, or an instruction interpreter. The implemented instruction set and system-register behavior are project-specific; it is not evidence that every AArch64 OS or instruction is supported.

`core/mmu.c`, `core/memop.c`, `core/sysreg.c`, and `core/exception.c` implement guest translation, software TLBs, memory access paths, system registers, and exception dispatch. The guest uses 4 KiB translation pages. The iOS allocator in `devices/winvirt.c` attempts a debugger-enabled ledger-tagged RAM mapping, then file-backed or anonymous mappings. The requested allocation is not the same as process-available memory. iOS can terminate the app under system memory pressure.

The app's JIT region is 384 MiB by default. `ios/Sources/Native/winios_jit.c` first requires the process to be marked `CS_DEBUGGED`, then obtains/sets up executable and writable aliases using debugger-mediated BRK handling on the TXM path. It runs a small executable-code self-test before declaring JIT live. A JIT failure is surfaced to the UI; there is no interpreter fallback.

## Virtual devices

`devices/winvirt.c` builds a fixed virtual ARM board with guest RAM, FDT, UEFI pflash, GICv3/ITS, PL011 UART, RTC, GPIO, ACPI GED, `fw_cfg`/ramfb, and a PCIe root complex. PCI devices include NVMe (`devices/nvme.c`), xHCI USB keyboard/tablet (`devices/xhci.c`), VirtIO network (`devices/virtio_net.c`), and Intel HDA (`devices/hda.c`). `host/net_slirp.c` connects network traffic to libslirp; `host/audio_mac.c` supplies the Apple audio backend; `devices/fb_metal.m` presents the framebuffer through Metal.

The firmware, ACPI tables, and device IDs are a custom platform contract. A Windows image must be installed for ARM64/UEFI and have a bootable EFI System Partition and BCD. Successful image inspection does not prove that a particular Windows build has working drivers or boots on this platform.

## iOS integration and device assumptions

The app targets iOS 17 and declares both iPhone and iPad device families. The screen renderer uses view bounds, framebuffer aspect ratio, and the current screen scale; iOS metadata permits portrait and landscape. `HingeSensorView.swift` uses the optional `UIHingeInteraction` only when available. It is not required for VM initialization.

The old clamshell/deck layout, hinge posture controls, demo screenshots, and `*_duo*` launch scripts are Duo-oriented UX/development artifacts. On devices without a hinge report, the normal full-screen layout is selected. There are no required Duo-specific peripherals or Duo device identifier checks in the VM engine. The personal Team ID/profile previously hardcoded in XcodeGen configuration has been removed.

`DeviceConfiguration.swift` reports the current ARM64 build architecture, iOS version, logical CPU count, physical memory, display bounds/scale, Metal availability, and the LSE/LSE2 CPU features the translator requires. Unsupported/missing atomic feature flags prevent VM start rather than risking an illegal instruction. Guest RAM defaults conservatively to 2 GiB and the UI offers only 2, 2.5, or 3 GiB options when a runtime headroom estimate permits them. The estimate reserves host memory and is not a promise that iOS will grant the allocation. A memory warning halts vCPUs and flushes the disk; the VM currently has no full teardown/release path, so closing the app may still be necessary to release its guest mapping.

## JIT, code signing, and installation

The app does not use a public iOS entitlement that grants arbitrary native JIT in ordinary distribution. The checked-in `.entitlements` file enables `get-task-allow` for development debugging; that alone is not a JIT entitlement. The current engine additionally relies on debugger state, BRK handling, and OS behavior that is outside the normal App Store API contract. `stikjit://` and the bundled helper script are an external development workflow, not an App Store-supported feature.

Consequently:

- An unsigned CI IPA is only a package for inspection/signing; it cannot be installed directly on a stock iPhone.
- A development-signed build needs a matching Apple Development certificate and device provisioning profile to install.
- JIT still requires the compatible debugger/launcher procedure documented in `docs/BUILDING.md`; ordinary App Store/TestFlight signing does not enable this code path.
- iOS updates may invalidate the private/debugger-assisted JIT path. No support guarantee is made for all iOS releases.

## Compatibility assessment

| Area | Evidence-based status |
|---|---|
| Build device family | iPhone and iPad are declared in XcodeGen metadata. |
| Minimum OS / CPU | iOS 17 deployment target; native target and guest execution path are ARM64. |
| iPhone 16 Pro Max | Primary intended conventional-phone validation target; no checked-in evidence of a physical-device run. |
| Other ARM64 iPhones | Potentially build-compatible. JIT, memory headroom, Metal, and boot behavior require testing per OS/device. |
| Windows guest | ARM64 UEFI/GPT raw disk only in the VM block path. x64 Windows cannot execute natively in this ARM64 environment. |
| Windows 11 IoT Enterprise LTSC ARM64 | Microsoft publishes an official ARM64 evaluation ISO, but this repository's current provisioner does not prepare that edition. Raw prepared images are a candidate only after boot/driver testing. |
| Windows 10 IoT Enterprise LTSC ARM64 | Microsoft documents Arm64 servicing for LTSC 2021. A suitable official installation image and this project's boot compatibility have not been verified here. |
| Storage formats | Raw directly; `.hvsparse` is unpacked to raw by the app. VHD/VHDX/QCOW2 require external `qemu-img` conversion to raw. |

## Build pipeline assessment

There was no `.github/workflows` directory or checked-in IPA workflow. The app project is defined in `ios/project.yml`; the iOS native archive is built by `make ios-lib`, and third-party static iOS libraries are staged by `scripts/build_ios_deps.sh`. The workflow added by this change runs those existing build steps, generates the Xcode project, packages/validates an IPA, and uploads build records. This environment is Linux and has no Xcode, XcodeGen, or Apple SDK, so an Apple-platform compile/sign/device launch cannot be reported as completed here.

## Known blockers and risks

1. The JIT path is debugger-assisted and depends on private/OS-version-specific behavior. It is not suitable for ordinary App Store distribution.
2. There is no checked-in EDK2 firmware and no generic Windows installer/driver preparation wizard.
3. There is no whole-VM destroy/reclaim function; the current `stopVM` halts execution and flushes storage but does not deallocate every VM resource.
4. No iPhone 16 Pro Max build, installation, JIT activation, or Windows boot was run in this environment.
5. Windows IoT LTSC image architecture and boot files can be checked locally, but actual UEFI/ACPI/NVMe/device compatibility remains an on-device test.
6. Audio, networking, external keyboard, thermal behavior, long-running suspension, and Jetsam margins vary by iOS/device and remain to be measured physically.
