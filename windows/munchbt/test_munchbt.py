"""Tests for the package builder:  python -m unittest

None of Qualcomm's files are needed.  Two optional folders make the tests stricter:
  MUNCH_SIGNED_DRIVERS   munchuart-arm64 and munchbtprobe-arm64 as CI builds them with Microsoft's tools
  MUNCH_QUALCOMM_FILES   qcbtfmuart8250.sys, htbtfw20.tlv and htnv20.bin"""
import contextlib
import io
import os
import struct
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import authenticode as a
import build_package as b
import qualcomm_files as q
from der import body, children, oid

SIGNED_DRIVERS = os.environ.get("MUNCH_SIGNED_DRIVERS")
QUALCOMM_FILES = os.environ.get("MUNCH_QUALCOMM_FILES")
INF = (b.HERE / b.INF).read_bytes()


def small_pe(size=1001):
    data = bytearray(range(256)) * (size // 256 + 1)
    data[:0x200] = bytes(0x200)
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 0x3C, 0x80)
    data[0x80:0x84] = b"PE\0\0"
    struct.pack_into("<H", data, 0x80 + 24, 0x20B)
    return bytes(data[:size])


def tlv_file(kind, content):
    return bytes([kind]) + len(content).to_bytes(3, "little") + content


def firmware_patch(product=0x0010, rom=0x0200):
    return tlv_file(1, bytes(12) + struct.pack("<HH", product, rom) + b"code")


def settings(speed=0x11, sleep=0x01, tags=None):
    tags = tags or [(2, bytes(6)), (17, bytes([0x15, speed, 0x22])), (27, bytes([sleep, 1, 10]))]
    return tlv_file(2, b"".join(struct.pack("<HH8x", tag, len(data)) + data for tag, data in tags))


class Signing(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.signer = a.Signer("unit test")

    def test_signed_file_verifies_and_keeps_its_hash(self):
        for size in (1000, 1001, 1004):
            plain = small_pe(size)
            signed = a.pe_sign(plain, self.signer)
            self.assertEqual(a.verify_pe(signed), self.signer.certificate)
            self.assertEqual(a.pe_hash(signed), a.pe_hash(plain))

    def test_signing_again_replaces_the_signature(self):
        once = a.pe_sign(small_pe(), self.signer)
        self.assertEqual(len(a.pe_sign(once, self.signer)), len(once))

    def test_changed_or_unsigned_file_is_rejected(self):
        signed = bytearray(a.pe_sign(small_pe(), self.signer))
        signed[0x300] ^= 1
        for data in (bytes(signed), small_pe(), b"no program"):
            with self.assertRaises(ValueError):
                a.verify_pe(data)

    def test_signature_of_another_key_is_rejected(self):
        good = self.signer.signed_data(a.CATALOG, oid("1.2.3"))
        with self.assertRaisesRegex(ValueError, "wrong signature"):
            a.verify(good[:-1] + bytes([good[-1] ^ 1]))


    def test_damaged_data_is_a_value_error(self):
        signed = a.pe_sign(small_pe(), self.signer)
        for size in (0, 1, 2, 0x40, 0x90, len(signed) - 8):
            with self.subTest(size), self.assertRaises(ValueError):
                a.verify_pe(signed[:size])
        for data in (b"", b"\x30", b"\x30\x00", b"\x30\x82"):
            with self.subTest(data), self.assertRaises(ValueError):
                a.verify(data)


class Settings(unittest.TestCase):
    def test_only_speed_and_sleep_change(self):
        self.assertEqual(q.patch_settings(settings()), settings(speed=0x0E, sleep=0x00))

    def test_right_values_stay(self):
        ready = settings(speed=0x0E, sleep=0x00)
        self.assertEqual(q.patch_settings(ready), ready)

    def test_unknown_or_damaged_files_are_refused(self):
        bad = {"unknown speed": settings(speed=0x13), "unknown sleep value": settings(sleep=0x03),
               "tag missing": settings(tags=[(17, b"\x15\x11")]), "tag too short": settings(tags=[(17, b"\x15")]),
               "tag twice": settings(tags=[(17, b"\x15\x11"), (17, b"\x15\x11"), (27, b"\x01")]),
               "cut off": settings()[:-1], "other kind": b"\x01" + settings()[1:], "empty": b"",
               "stray bytes": tlv_file(2, settings()[4:] + b"\0\0"),
               "tag longer than the file": tlv_file(2, struct.pack("<HH8x", 17, 500) + b"\x15\x11")}
        for name, data in bad.items():
            with self.subTest(name), self.assertRaises(ValueError):
                q.patch_settings(data)

    def test_firmware_patch_is_checked_and_not_changed(self):
        self.assertEqual(q.check_patch(firmware_patch()), firmware_patch())
        for data in (b"", settings(), firmware_patch()[:-1], tlv_file(1, b"abc"), firmware_patch(product=8),
                     firmware_patch(rom=0x0100)):
            with self.assertRaises(ValueError):
                q.check_patch(data)


class Package(unittest.TestCase):
    def test_another_driver_version_is_refused(self):
        with self.assertRaisesRegex(ValueError, "not the version"):
            q.patch_driver(small_pe())

    def make(self):
        with mock.patch.object(b, "patch_driver", side_effect=bytes):       # the real driver is Qualcomm's
            return b.make_package(small_pe(), firmware_patch(), settings(), INF)

    def test_package_is_complete_and_verifies(self):
        files = self.make()
        b.check_package(files)
        listed = {line.split("=")[0].strip() for line in INF.decode().splitlines() if line.strip().endswith("= 1,,")}
        self.assertEqual(set(files), listed | {b.INF, b.CATALOG, b.CERTIFICATE})

    def test_changed_member_is_noticed(self):
        for name in (b.PATCH, b.SETTINGS, b.INF, b.DRIVER):
            files = self.make()
            with self.subTest(name), self.assertRaises(ValueError):
                b.check_package({**files, name: files[name][:-1] + b"?"})

    def test_hardware_ids_match_the_inf(self):
        for hardware_id in b.HARDWARE_IDS:
            self.assertIn(hardware_id, INF.decode().lower())

    def run_main(self, folder, output):
        folder = Path(folder)
        for name, data in (("d", small_pe()), ("p", firmware_patch()), ("s", settings())):
            (folder / name).write_bytes(data)
        with contextlib.redirect_stderr(io.StringIO()), contextlib.redirect_stdout(io.StringIO()):
            return b.main(["--driver", str(folder / "d"), "--patch", str(folder / "p"),
                           "--settings", str(folder / "s"), "--output", str(output)])

    def test_command_line(self):
        with tempfile.TemporaryDirectory() as folder:
            output = Path(folder) / "out"
            self.assertEqual(self.run_main(folder, output), 1)              # wrong driver
            self.assertFalse(output.exists())
            with mock.patch.object(b, "patch_driver", side_effect=bytes):
                self.assertEqual(self.run_main(folder, output), 0)
            self.assertEqual(len(list(output.iterdir())), 6)
            self.assertEqual({p.name for p in Path(folder).iterdir()}, {"d", "p", "s", "out"})
            with mock.patch.object(b, "patch_driver", side_effect=bytes), \
                    mock.patch.object(b, "check_package", side_effect=ValueError("bad")):
                self.assertEqual(self.run_main(folder, Path(folder) / "failed"), 1)
            self.assertFalse((Path(folder) / "failed").exists())            # nothing half done stays
            with self.assertRaises(SystemExit):                             # never overwrites
                self.run_main(folder, output)


@unittest.skipUnless(SIGNED_DRIVERS, "MUNCH_SIGNED_DRIVERS is not set")
class AgainstMicrosoftsTools(unittest.TestCase):
    DRIVERS = (("munchuart", r"acpi\muar0001"), ("munchbtprobe", r"acpi\mubt0001"))

    def files(self, name):
        folder = Path(SIGNED_DRIVERS) / f"{name}-arm64"
        return [(folder / (name + end)).read_bytes() for end in (".sys", ".inf", ".cat", "-test.cer")]

    def test_their_signatures_verify(self):
        for name, _ in self.DRIVERS:
            driver, _, catalog, certificate = self.files(name)
            self.assertEqual(a.verify_pe(driver), certificate)
            self.assertEqual(a.verify(catalog)[::2], (a.CATALOG, certificate))

    def test_catalog_is_the_same_byte_for_byte(self):
        for name, hardware_id in self.DRIVERS:
            driver, inf, catalog, _ = self.files(name)
            content = a.verify(catalog)[1]
            fields = children(body(content))
            ours = a.catalog_content({f"{name}.inf": inf, f"{name}.sys": driver}, [hardware_id], b.SYSTEMS,
                                     body(fields[1]), body(fields[2]).decode())
            self.assertEqual(ours, content)


@unittest.skipUnless(QUALCOMM_FILES, "MUNCH_QUALCOMM_FILES is not set")
class WithTheRealFiles(unittest.TestCase):
    def test_package(self):
        folder = Path(QUALCOMM_FILES)
        names = ("qcbtfmuart8250.sys", "htbtfw20.tlv", "htnv20.bin")
        b.check_package(b.make_package(*((folder / name).read_bytes() for name in names), INF))


if __name__ == "__main__":
    unittest.main()
