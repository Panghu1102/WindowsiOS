# Testing and evidence levels

## Automated checks

Run the portable image/IPA structure tests:

```sh
python3 -m unittest tools/windows-image/test_inspect_image.py tests/test_validate_ipa.py
```

On Apple silicon macOS with Xcode, dependencies, and XcodeGen:

```sh
./scripts/build_ios_deps.sh
make ios-lib test-core
xcodegen generate --spec ios/project.yml
xcodebuild -project ios/WindowsiOS.xcodeproj -scheme WindowsiOS \
  -configuration Debug -sdk iphoneos -destination 'generic/platform=iOS' \
  CODE_SIGNING_ALLOWED=NO build
```

The CI workflow runs the dependency build, native iOS archive, Xcode archive/package, and `tools/validate_ipa.py`. The image inspector unit tests use a synthetic GPT/FAT32 disk and reject an x64 EFI boot manager.

## Physical-device procedure

Use an iPhone 16 Pro Max as the primary conventional-phone target. Record exact device model, iOS build, Xcode version, signing method, JIT launcher version, and guest-image SHA-256. Also test a portrait/landscape transition and, where available, a lower-memory ARM64 iPhone.

1. Install a development-signed build with a matching Apple Development provisioning profile. Confirm the app opens and the Files picker imports a supported raw or `.hvsparse` disk.
2. Copy compatible `code.fd` and `vars.fd` to `Documents/Machines/Win11`; retain a backup because guest operation mutates the selected raw disk and NVRAM.
3. Launch the supported external debugger/JIT workflow for that iOS version. Confirm the JIT self-test reports live. Confirm that a standard unsigned or App Store-style build does not claim JIT.
4. Start the guest at the conservative 2 GiB default. Capture `boot_status.txt`, app logs, available-memory values, framebuffer size, and errors. Increase RAM only if headroom and stability allow.
5. Separately observe UEFI entry, Windows boot, NVMe reads/writes, display, touch, virtual keyboard, external keyboard, network, audio, shutdown, background suspension, thermal behavior, and memory-warning response.
6. Repeat cold boot and warm reboot. Verify disk/NVRAM persistence and that system pressure does not cause unexpected Jetsam termination.

## Report each result independently

Do not treat these as equivalent:

1. **Compiled:** Xcode produced the iOS executable.
2. **Packaged:** the IPA contains a correctly formed `Payload/WindowsiOS.app`.
3. **Signed:** codesign verification succeeded with the configured identity/profile.
4. **Installed:** a physical device accepted the signed app.
5. **Launched:** the app stayed running on the physical device.
6. **JIT activated:** the executable-code self-test passed on that device/iOS build.
7. **Windows booted:** the guest reached Windows on that physical device.

This repository environment is Linux and has no Xcode or iOS SDK. The local automated result here can cover portable validators/tests only; CI or physical-device steps must be reported from their actual run results. The GitHub Actions workflow does not download Windows media and cannot prove that Windows boots.
