import json
import math
import os
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import uwn_iq  # noqa: E402


def header(samples=8, rate=250000, trigger=0, segments=()):
    b = bytearray(80)
    b[0:5] = b"UWNIQ"
    b[5] = 1
    b[6] = 0
    b[7] = trigger
    struct.pack_into("<7I", b, 8, 868300000, rate, 117300, samples, 3, 1, 1767225600)
    struct.pack_into("<2H", b, 36, len(segments), 300)
    b[40], b[41], b[42], b[43] = 0x5F, 0xE4, 1, 80
    b[44:44 + 6] = b"4.2.6x"
    struct.pack_into("<I2H", b, 64, 2500000, 5, 20)
    for s in segments:
        b += struct.pack("<3I", *s)
    return bytes(b)


class UwnIqTest(unittest.TestCase):
    def test_header(self):
        h = uwn_iq.parse_header(header())
        self.assertEqual(h["centre_hz"], 868300000)
        self.assertEqual(h["sample_rate"], 250000)
        self.assertEqual(h["trigger"], "now")
        self.assertEqual(h["segments"], [])
        self.assertEqual((h["mux_old"], h["mux_new"], h["layout"]), (0x5F, 0xE4, 1))
        self.assertEqual(h["firmware"], "4.2.6x")

    def test_signal_parts(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "s.uwniq")
            with open(p, "wb") as f:
                f.write(header(samples=8, trigger=1, segments=[(0, 4, 1000), (4, 4, 250000)]) + bytes([0b11100100, 0x1B]))
            h = uwn_iq.parse_header(open(p, "rb").read())
            self.assertEqual(h["trigger"], "signal")
            self.assertEqual((h["threshold"], h["pre_ms"], h["post_ms"], h["stream_samples"]), (0.3, 5, 20, 2500000))
            self.assertEqual(h["segments"][1], {"data_start": 4, "length": 4, "stream_start": 250000})
            self.assertEqual(uwn_iq.main([p]), 0)
            self.assertEqual(os.path.getsize(os.path.join(d, "s.cf32")), 8 * 8)
            with open(os.path.join(d, "s.sigmf-meta")) as f:
                m = json.load(f)
            self.assertEqual([c["core:sample_start"] for c in m["captures"]], [0, 4])
            self.assertEqual(m["captures"][0]["core:datetime"], "2026-01-01T00:00:00.004000Z")
            self.assertEqual(m["captures"][1]["uwn:offset_s"], 1.0)

    def test_rejects(self):
        with self.assertRaises(uwn_iq.FormatError):
            uwn_iq.parse_header(b"nope" + bytes(60))
        b = bytearray(header())
        b[5] = 2
        with self.assertRaises(uwn_iq.FormatError):
            uwn_iq.parse_header(bytes(b))
        b = bytearray(header())
        b[43] = 64   # the older 64-byte header
        with self.assertRaises(uwn_iq.FormatError):
            uwn_iq.parse_header(bytes(b))

    def test_unpack_order(self):
        # byte 0b11_10_01_00: samples (I,Q) = (-,-) (+,-) (-,+) (+,+)
        data = bytes([0b11100100])
        self.assertEqual(list(uwn_iq.samples(data, 4)), [(-1, -1), (1, -1), (-1, 1), (1, 1)])
        f = struct.unpack("<8f", uwn_iq.to_cf32(data, 4))
        a = 1 / math.sqrt(2)
        self.assertEqual([round(x, 6) for x in f], [round(x, 6) for x in (-a, -a, a, -a, -a, a, a, a)])

    def test_convert(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "c.uwniq")
            with open(p, "wb") as f:
                f.write(header(samples=8) + bytes([0b11100100, 0x1B]))
            self.assertEqual(uwn_iq.main([p]), 0)
            self.assertEqual(os.path.getsize(os.path.join(d, "c.cf32")), 8 * 8)
            with open(os.path.join(d, "c.sigmf-meta")) as f:
                m = json.load(f)
            self.assertEqual(m["global"]["core:datatype"], "cf32_le")
            self.assertEqual(m["global"]["core:sample_rate"], 250000)
            self.assertEqual(m["captures"][0]["core:frequency"], 868300000)
            self.assertEqual(m["captures"][0]["core:datetime"], "2026-01-01T00:00:00.000000Z")
            self.assertNotIn("core:extensions", m["global"])


if __name__ == "__main__":
    unittest.main()
