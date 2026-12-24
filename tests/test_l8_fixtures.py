# SPDX-License-Identifier: MIT
"""Consistency checks for the anonymized TECH L-8 frame captures."""

import importlib.util
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "tests/fixtures/l8"
SPEC = importlib.util.spec_from_file_location("decoder", ROOT / "tools/decode_frames.py")
decoder = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(decoder)

LINE = re.compile(r"^(\d+\.\d{4}) ([CM]) ((?:[0-9a-f]{2})+)$")
NAMES = tuple(f"recording-{number}.frames" for number in range(1, 6))
ANNOUNCE = bytes.fromhex("0101")
DATA = bytes.fromhex("0301")
TEXT_TRANSFER = 0x0049
BINARY_TRANSFER = 0x0050


def read(name):
    """Return (time, direction, decoded frame) for every line of one capture."""
    rows = []
    for line in (FIXTURES / name).read_text().splitlines():
        match = LINE.match(line)
        if not match:
            raise AssertionError(f"{name}: malformed line {line!r}")
        rows.append((float(match[1]), match[2], decoder.decode(bytes.fromhex(match[3]))))
    return rows


def parts(direction, frame):
    """Return the (route, data) values of a frame; the tags swap with the direction."""
    values = {field["tag"]: bytes.fromhex(field["value"]) for field in frame.get("fields", [])}
    route_tag, data_tag = ("0400", "1788") if direction == "C" else ("1788", "0400")
    return values.get(route_tag), values.get(data_tag)


def transfers(name):
    """Reassemble announced transfers as (direction, selector, payload)."""
    result = []
    current = {}
    for _, direction, frame in read(name):
        _, data = parts(direction, frame)
        if not data:
            continue
        if data[:2] == ANNOUNCE and len(data) == 8:
            selector = int.from_bytes(data[4:6], "big")
            current[direction] = [selector, int.from_bytes(data[6:8], "big"), b""]
        elif data[:2] == DATA and len(data) > 2 and direction in current:
            transfer = current[direction]
            transfer[2] += data[2:]
            if len(transfer[2]) >= transfer[1]:
                result.append((direction, transfer[0], transfer[2]))
                del current[direction]
    return result


def metadata(payload):
    """Split a binary transfer into (record ID, value) pairs."""
    records = []
    position = 0
    while position < len(payload):
        length = payload[position]
        record_id = int.from_bytes(payload[position + 1 : position + 3], "little")
        records.append((record_id, payload[position + 3 : position + 1 + length]))
        position += 1 + length
    if position != len(payload):
        raise AssertionError(f"metadata overruns payload: {payload.hex()}")
    return records


class L8FixtureTests(unittest.TestCase):
    def test_every_frame_is_valid_and_in_order(self):
        for name in NAMES:
            previous = 0.0
            for time_s, _, frame in read(name):
                self.assertTrue(frame["crc_valid"], name)
                self.assertEqual(frame["address"], "fff4")
                self.assertGreaterEqual(time_s, previous, name)
                previous = time_s

    def test_power_up_exchange_matches_the_notes(self):
        rows = read("recording-1.frames")
        self.assertEqual([frame.get("bootstrap_code") for _, _, frame in rows[:2]], ["0000"] * 2)
        self.assertEqual([direction for _, direction, _ in rows[:12]], list("CM" * 6))
        expected = [
            ("", "0101000000010200"),
            ("0201ffff", "0101000000010001"),
            ("0201ffff", None),
            ("04008a01ffff", "030100"),
            ("04000103ffff", None),
            ("04011001ffff", "0301"),
            ("04000000ffff", None),
            ("04019601ffff", "010100000050004d"),
            ("0201ffff", None),
            ("04020003ffff", None),
        ]
        sent = 0
        for (_, direction, frame), (route_hex, data_hex) in zip(rows[2:12], expected):
            route, data = parts(direction, frame)
            self.assertEqual(route.hex(), route_hex)
            if data_hex is not None:
                self.assertEqual(data.hex(), data_hex)
            elif direction == "C":
                self.assertEqual(data[:2], DATA)
                self.assertFalse(any(data[2:]))
                sent += len(data) - 2
        self.assertEqual(sent, 0x0200)

    def test_texts_are_the_documented_groups_and_commands(self):
        groups = set()
        commands = set()
        for name in NAMES:
            for direction, selector, payload in transfers(name):
                if selector != TEXT_TRANSFER:
                    continue
                text = payload.decode("ascii")
                self.assertTrue(text.startswith("<") and text.endswith(">"), text)
                if direction == "C":
                    groups.add(text[1:].split("|")[0])
                else:
                    commands.add("|".join(text.split("|")[:2]))
        self.assertEqual(groups, {"INIT", "LISTWY", "MI", "SU"})
        self.assertEqual(commands, {"<PW>", "<X|0.0.1", "<X|1.2.13"})

    def test_first_text_is_the_initialization_record(self):
        texts = [
            payload.decode("ascii")
            for direction, selector, payload in transfers("recording-1.frames")
            if direction == "C" and selector == TEXT_TRANSFER
        ]
        self.assertEqual(texts[0], "<INIT|6|1|>")

    def test_identities_are_anonymized(self):
        seen = set()
        for name in NAMES:
            for direction, selector, payload in transfers(name):
                if direction == "C" and selector == TEXT_TRANSFER and b',"L-8",' in payload:
                    self.assertIn(b',"L-8",00000000', payload)
                if direction != "M" or selector != BINARY_TRANSFER:
                    continue
                for record_id, value in metadata(payload):
                    seen.add(record_id)
                    if record_id in (0x0002, 0x0004):
                        self.assertIn(value[:3].hex(), ("000000", "c00002"), name)
                    elif record_id == 0x0014:
                        self.assertFalse(any(value), name)
                    elif record_id == 0x002B:
                        self.assertEqual(value.hex(), "43000000", name)
                    elif record_id == 0x000C:
                        self.assertEqual(int.from_bytes(value, "little"), 12345, name)
        self.assertLessEqual({0x0002, 0x0004, 0x000C, 0x0014, 0x002B}, seen)


if __name__ == "__main__":
    unittest.main()
