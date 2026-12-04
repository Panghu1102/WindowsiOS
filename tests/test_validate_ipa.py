import plistlib
import struct
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import validate_ipa


def arm64_macho():
    return b"\xcf\xfa\xed\xfe" + struct.pack("<I", validate_ipa.ARM64_CPU_TYPE) + bytes(24)


class IpaValidationTests(unittest.TestCase):
    def test_validates_unsigned_arm64_iphone_bundle(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            ipa = Path(temp_dir) / "app.ipa"
            info = {
                "CFBundleExecutable": "WindowsiOS",
                "CFBundleIdentifier": "me.ammaar.windowsios",
                "MinimumOSVersion": "17.0",
                "UIDeviceFamily": [1, 2],
            }
            with zipfile.ZipFile(ipa, "w") as archive:
                archive.writestr("Payload/WindowsiOS.app/Info.plist", plistlib.dumps(info))
                archive.writestr("Payload/WindowsiOS.app/WindowsiOS", arm64_macho())
                archive.writestr("Payload/WindowsiOS.app/henge-jit.js", "/* test resource */")
            report = validate_ipa.validate_ipa(ipa, "me.ammaar.windowsios")
            self.assertFalse(report["signed"])
            self.assertIn("arm64", report["architectures"])

    def test_rejects_missing_iphone_family(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            ipa = Path(temp_dir) / "app.ipa"
            info = {
                "CFBundleExecutable": "WindowsiOS",
                "CFBundleIdentifier": "me.ammaar.windowsios",
                "MinimumOSVersion": "17.0",
                "UIDeviceFamily": [2],
            }
            with zipfile.ZipFile(ipa, "w") as archive:
                archive.writestr("Payload/WindowsiOS.app/Info.plist", plistlib.dumps(info))
                archive.writestr("Payload/WindowsiOS.app/WindowsiOS", arm64_macho())
                archive.writestr("Payload/WindowsiOS.app/henge-jit.js", "/* test resource */")
            with self.assertRaisesRegex(validate_ipa.ValidationError, "iPhone device family"):
                validate_ipa.validate_ipa(ipa, "me.ammaar.windowsios")


if __name__ == "__main__":
    unittest.main()
