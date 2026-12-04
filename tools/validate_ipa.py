#!/usr/bin/env python3
"""Check that a WindowsiOS IPA contains a correctly formed iPhone app bundle."""

import argparse
import json
import plistlib
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ARM64_CPU_TYPE = 0x0100000C


class ValidationError(Exception):
    pass


def macho_architectures(binary):
    if len(binary) < 8:
        raise ValidationError("application executable is too small to be a Mach-O binary")
    magic = binary[:4]
    if magic in (b"\xcf\xfa\xed\xfe", b"\xfe\xed\xfa\xcf"):
        endian = "<" if magic == b"\xcf\xfa\xed\xfe" else ">"
        cpu_type = struct.unpack_from(endian + "I", binary, 4)[0]
        return {cpu_type}
    if magic in (b"\xca\xfe\xba\xbe", b"\xbe\xba\xfe\xca"):
        endian = ">" if magic == b"\xca\xfe\xba\xbe" else "<"
        count = struct.unpack_from(endian + "I", binary, 4)[0]
        if count == 0 or count > 64 or 8 + count * 20 > len(binary):
            raise ValidationError("invalid universal Mach-O header")
        return {struct.unpack_from(endian + "I", binary, 8 + index * 20)[0]
                for index in range(count)}
    raise ValidationError("application executable does not have a supported Mach-O header")


def validate_ipa(path, expected_bundle_id):
    ipa = Path(path)
    if not ipa.is_file():
        raise ValidationError(f"IPA not found: {ipa}")
    try:
        with zipfile.ZipFile(ipa) as archive:
            names = set(archive.namelist())
            for name in names:
                member = Path(name)
                if member.is_absolute() or ".." in member.parts:
                    raise ValidationError("IPA contains a path that escapes the app bundle")
            app_roots = sorted(name for name in names
                               if name.startswith("Payload/") and name.endswith(".app/Info.plist"))
            if len(app_roots) != 1:
                raise ValidationError("IPA must contain exactly one Payload/*.app/Info.plist")
            info_path = app_roots[0]
            app_root = info_path[:-len("Info.plist")]
            info = plistlib.loads(archive.read(info_path))
            executable_name = info.get("CFBundleExecutable")
            if not isinstance(executable_name, str) or not executable_name:
                raise ValidationError("Info.plist has no CFBundleExecutable")
            executable_path = app_root + executable_name
            if executable_path not in names:
                raise ValidationError(f"application executable is missing: {executable_name}")
            bundle_id = info.get("CFBundleIdentifier")
            if not bundle_id or (expected_bundle_id and bundle_id != expected_bundle_id):
                raise ValidationError(f"unexpected bundle identifier: {bundle_id!r}")
            minimum_ios = info.get("MinimumOSVersion")
            if not minimum_ios:
                raise ValidationError("Info.plist has no MinimumOSVersion")
            try:
                min_version = tuple(int(part) for part in str(minimum_ios).split("."))
            except ValueError as error:
                raise ValidationError(f"invalid MinimumOSVersion: {minimum_ios!r}") from error
            if min_version < (17, 0):
                raise ValidationError(f"minimum iOS version must be at least 17.0, got {minimum_ios}")
            device_families = info.get("UIDeviceFamily")
            if not isinstance(device_families, list) or 1 not in device_families:
                raise ValidationError("application does not declare the iPhone device family")
            architectures = macho_architectures(archive.read(executable_path))
            if ARM64_CPU_TYPE not in architectures:
                raise ValidationError("application executable does not contain an arm64 slice")
            if "henge-jit.js" not in {Path(name).name for name in names if name.startswith(app_root)}:
                raise ValidationError("required henge-jit.js resource is missing")
            signature_path = app_root + "_CodeSignature/CodeResources"
            is_signed = signature_path in names
    except zipfile.BadZipFile as error:
        raise ValidationError(f"not a valid ZIP/IPA archive: {error}") from error

    signature_verified = False
    if is_signed:
        if not __import__("shutil").which("codesign"):
            raise ValidationError("signed IPA validation requires Apple's codesign tool")
        with tempfile.TemporaryDirectory() as temp_dir:
            with zipfile.ZipFile(ipa) as archive:
                archive.extractall(temp_dir)
            app_path = Path(temp_dir) / app_root.rstrip("/")
            result = subprocess.run(
                ["codesign", "--verify", "--deep", "--strict", str(app_path)],
                capture_output=True, text=True, check=False
            )
            if result.returncode:
                raise ValidationError(f"codesign verification failed: {result.stderr.strip()}")
            signature_verified = True
    return {
        "ipa": str(ipa),
        "bundle_identifier": bundle_id,
        "minimum_ios_version": str(minimum_ios),
        "device_families": device_families,
        "architectures": ["arm64" if arch == ARM64_CPU_TYPE else f"0x{arch:08x}"
                          for arch in sorted(architectures)],
        "required_jit_resource": True,
        "signed": is_signed,
        "signature_verified": signature_verified,
        "installable_without_signing": False,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ipa")
    parser.add_argument("--expected-bundle-id", default="me.ammaar.windowsios")
    parser.add_argument("--report", help="write the JSON validation report to this path")
    args = parser.parse_args()
    try:
        report = validate_ipa(args.ipa, args.expected_bundle_id)
    except (OSError, ValidationError, KeyError, plistlib.InvalidFileException) as error:
        print(f"IPA validation failed: {error}", file=sys.stderr)
        return 1
    encoded = json.dumps(report, indent=2)
    print(encoded)
    if args.report:
        Path(args.report).write_text(encoded + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
