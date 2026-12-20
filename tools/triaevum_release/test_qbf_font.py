import struct
import unittest

from tools.oot3d.decomp_support.scripts.qbf_font import parse_qbf


def font_bytes(size=16, records=((32, 0, b"\x06\x04\0\0"), (42, 1, b"\x05\x06\0\0"))):
    glyphs = max(item[1] for item in records) + 1
    header = struct.pack("<4sHHHHBBBB", b"QBF1", len(records), glyphs, 42, 0, 4, size, size, 2)
    directory = b"".join(struct.pack("<HH", code, glyph) + metrics for code, glyph, metrics in records)
    pixels = b"".join(bytes([0x1f + index]) * (size * size // 2) for index in range(glyphs))
    return header + directory + pixels


class QbfFontTests(unittest.TestCase):
    def test_native_dimensions_metrics_and_nibble_order(self):
        font = parse_qbf(font_bytes())
        self.assertEqual((font.width, font.height, font.fallback_code), (16, 16, 42))
        self.assertEqual(font.characters[0].metrics, b"\x06\x04\0\0")
        self.assertEqual(font.glyph_coverage(0), bytes([17, 255]) * 128)

    def test_negative_and_outside_glyph_rejected(self):
        font = parse_qbf(font_bytes())
        for index in (-1, 2):
            with self.assertRaises(ValueError):
                font.glyph_coverage(index)

    def test_truncations_and_extra_data_rejected(self):
        data = font_bytes()
        for size in (0, 4, 15, 16, 25, len(data) - 1):
            with self.subTest(size=size), self.assertRaises(ValueError):
                parse_qbf(data[:size])
        with self.assertRaises(ValueError):
            parse_qbf(data + b"\0")

    def test_invalid_fields_rejected(self):
        for offset, value in ((0, 0), (4, 255), (6, 0), (8, 99), (12, 8),
                              (13, 0), (14, 15), (15, 4), (18, 255), (24, 32)):
            data = bytearray(font_bytes())
            data[offset] = value
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                parse_qbf(bytes(data))


if __name__ == "__main__":
    unittest.main()
