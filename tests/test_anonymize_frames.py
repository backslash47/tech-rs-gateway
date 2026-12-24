# SPDX-License-Identifier: MIT
import contextlib
import importlib.util
import io
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("anonymizer", ROOT / "tools/anonymize_frames.py")
anonymizer = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(anonymizer)
codec = anonymizer.frame_codec


def field(tag, value):
    padding = b"\0" * (-len(value) % 4)
    return bytes.fromhex(tag) + len(value).to_bytes(2, "big") + value + padding


def module_frame(data):
    body = b"\x02\x26\xff\xf4" + field("1788", bytes.fromhex("04 00 00 00 ff ff"))
    body += field("0400", data) + b"\x02\x18"
    return body + codec.crc16(body[:-2]).to_bytes(2, "big")


class AnonymizeFramesTests(unittest.TestCase):
    def test_replacement_keeps_length_and_fixes_crc(self):
        private = bytes.fromhex("03 01 06 02 00 0a 00 00 05")
        packet = module_frame(private)
        pair = anonymizer.parse_replacement("0a000005=c000020a")
        result = anonymizer.anonymize(packet, [pair])
        self.assertEqual(len(result), len(packet))
        self.assertNotIn(bytes.fromhex("0a000005"), result)
        decoded = codec.decode(result)
        self.assertTrue(decoded["crc_valid"])
        self.assertEqual(decoded["fields"][1]["value"], "03 01 06 02 00 c0 00 02 0a")

    def test_quoted_ascii_and_rejected_pairs(self):
        self.assertEqual(
            anonymizer.parse_replacement('"ABCD1234"="00000000"'), (b"ABCD1234", b"00000000")
        )
        with self.assertRaises(ValueError):
            anonymizer.parse_replacement("0a0b=0a")
        with self.assertRaises(ValueError):
            anonymizer.parse_replacement("=")

    def test_idle_frames_are_recognized(self):
        self.assertTrue(anonymizer.is_idle(module_frame(bytes.fromhex("03 02"))))
        self.assertFalse(anonymizer.is_idle(module_frame(bytes.fromhex("03 01"))))
        self.assertFalse(anonymizer.is_idle(b"\x02\x26"))

    def test_listing_becomes_a_fixture(self):
        kept = module_frame(bytes.fromhex("03 01 06 02 00 0a 00 00 05"))
        listing = "\n".join(
            [
                "0.10 M 0049 ignored transfer line",
                f"# 1.2345 M OK {kept.hex(' ')}",
                f"# 1.3000 M OK {module_frame(bytes.fromhex('03 02')).hex(' ')}",
                f"# 1.4000 C BAD {kept.hex(' ')}",
            ]
        )
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "frames.txt"
            path.write_text(listing, encoding="utf-8")
            output = io.StringIO()
            arguments = ["anonymize_frames.py", str(path), "--replace", "0a000005=c000020a"]
            with contextlib.redirect_stdout(output):
                previous = sys.argv
                sys.argv = arguments
                try:
                    self.assertEqual(anonymizer.main(), 0)
                finally:
                    sys.argv = previous
        lines = output.getvalue().splitlines()
        self.assertEqual(len(lines), 1)
        time_s, direction, packet = lines[0].split()
        self.assertEqual((time_s, direction), ("1.2345", "M"))
        self.assertIn("c000020a", packet)
        self.assertTrue(codec.decode(bytes.fromhex(packet))["crc_valid"])


if __name__ == "__main__":
    unittest.main()
