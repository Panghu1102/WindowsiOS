# Building and installing WindowsiOS

## Local prerequisites

- macOS on Apple silicon, Xcode 16.x, and the iOS 17 SDK.
- XcodeGen, Meson, Ninja, pkg-config, Python 3, and the Xcode command-line tools.
- The image/firmware assets described in `WINDOWS_IMAGE_SETUP.md` for a VM run.

Build the static dependencies, native VM archive, and Xcode project:

```sh
./scripts/build_ios_deps.sh
make ios-lib
xcodegen generate --spec ios/project.yml
xcodebuild -project ios/WindowsiOS.xcodeproj -scheme WindowsiOS \
  -configuration Debug -sdk iphoneos -destination 'generic/platform=iOS' \
  CODE_SIGNING_ALLOWED=NO build
```

`build_ios_deps.sh` stages pinned source releases of libffi, GLib, and libslirp into ignored build directories. The project also uses Apple system frameworks. Do not place Windows images, firmware, certificates, or provisioning profiles in the repository.

## GitHub Actions IPA

The workflow is `.github/workflows/build-ipa.yml`. It runs on pushes to `main`, version tags (`v*`), and manual dispatch. Manual dispatch selects Debug or Release. To run it:

1. Open the repository's **Actions** tab.
2. Select **Build iOS IPA** and click **Run workflow**.
3. Choose a configuration and start the run.
4. Download the `WindowsiOS-Universal-...` artifact from the completed run.
5. Inspect the uploaded `build-records` artifact for logs, toolchain details, configuration summary, and IPA validation report.

Without signing secrets the job builds and packages an **unsigned IPA**. It is not installable directly on an iPhone. The workflow enables development signing only when all of the following repository Actions secrets are configured:

- `APPLE_CERTIFICATE_BASE64`: base64-encoded Apple Development `.p12`.
- `APPLE_CERTIFICATE_PASSWORD`: password for that certificate.
- `PROVISIONING_PROFILE_BASE64`: base64-encoded development provisioning profile matching the app bundle ID and devices.
- `KEYCHAIN_PASSWORD`: temporary CI keychain password.

The workflow reads the team/profile identifiers from the provisioning profile. Do not commit any signing material. Signed artifacts use a development profile; they are not App Store distribution builds.

## Install and activate JIT

For local development, sign with an Apple Development identity and a matching device provisioning profile, then install from Xcode or `xcrun devicectl`. Unsigned artifacts must first be signed by a supported signing/sideloading workflow; signing alone does not grant this project's JIT functionality.

The app exposes its `stikjit://` activation entry point and ships `henge-jit.js`. For a compatible development-signed install, open the app and tap **Enable JIT**; iOS asks the installed JIT launcher to activate the current process using its bundle ID, PID, and the bundled helper script. Approve/complete the debugger attachment in that launcher, return to WindowsiOS, and confirm the UI reports a live JIT. The allocator also executes an RX-code self-test before allowing VM startup. If the launcher does not handle the URL, cannot attach, or the self-test fails, that iOS/launcher combination is unsupported; there is no interpreter fallback.

The current JIT allocator depends on an external debugger/launcher setting `CS_DEBUGGED` and serving its BRK-based JIT mapping protocol. The repository's LLDB helper scripts are development tools; the older `launch_on_duo.sh` flow also embeds device-specific assumptions and is not a universal deployment tool. Neither path is an Apple-supported public JIT API.

App Store/TestFlight-style signing is not a supported JIT activation route for the current implementation. iOS restricts executable memory and debugger attachment; no code-signing or platform security restriction is bypassed by this project.
