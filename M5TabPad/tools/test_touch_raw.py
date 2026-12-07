"""Run with: python -m unittest discover -s tools -p test_touch_raw.py"""

import struct
import unittest

from touch_raw import CSV_HEADER, META, csv_rows, decode


class RawReportTests(unittest.TestCase):
    def packet(self, data, slots=2, result=2):
        return META.pack(17, 1234567, 1820, result, 3, slots,
                         len(data), 720, 1280) + data

    def test_slots_keep_physical_ids_and_raw_bytes(self):
        header = bytes((0x08, 0x22, 0x33, 0x44))
        slot0 = bytes((0x81, 0x23, 0x82, 0x34, 0x55, 0x66, 0x77))
        slot1 = bytes((0x00, 0x00, 0x00, 0x00, 0xaa, 0xbb, 0xcc))
        report = decode(self.packet(header + slot0 + slot1))
        self.assertEqual(report.sequence, 17)
        self.assertEqual(report.data, header + slot0 + slot1)
        self.assertEqual(len(report.active), 1)
        self.assertEqual(report.active[0].slot, 0)
        self.assertEqual((report.active[0].raw_x, report.active[0].raw_y),
                         (0x123, 0x234))
        self.assertEqual((report.active[0].screen_x, report.active[0].screen_y),
                         (1279 - 0x234, 0x123))
        self.assertEqual((report.contacts[1].area,
                          report.contacts[1].intensity,
                          report.contacts[1].reserved), (0xaa, 0xbb, 0xcc))
        self.assertEqual(len(tuple(csv_rows(report))), 2)
        self.assertEqual(len(CSV_HEADER), len(next(csv_rows(report))))

    def test_no_coordinate_update_is_explicit(self):
        report = decode(self.packet(bytes(18), result=1))
        self.assertFalse(report.with_coordinates)
        self.assertEqual(report.result, 1)

    def test_rejects_bad_size(self):
        with self.assertRaises(ValueError):
            decode(b"short")
        with self.assertRaises(ValueError):
            decode(self.packet(bytes(18))[:-1])
        with self.assertRaises(ValueError):
            decode(self.packet(bytes(18), slots=11))


if __name__ == "__main__":
    unittest.main()
