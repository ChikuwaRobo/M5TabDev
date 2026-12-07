"""Synthetic checks for the documented ST712x difference packet layout."""

import struct
import unittest

from touch_matrix import INFO, assemble, decode_info, decode_packet, decode_profile


class MatrixTests(unittest.TestCase):
    def test_packet_coordinates_and_signed_differences(self):
        tx, rx, packet_id = 10, 12, 3
        header = bytes(((tx & 3) << 6 | rx, (packet_id << 4) | (tx >> 2)))
        values = tuple(range(-24, 25))
        raw = header + struct.pack(">49h", *values) + b"\xa5"
        packet = decode_packet(raw)
        self.assertEqual((packet.tx_start, packet.rx_start, packet.packet_id),
                         (tx, rx, packet_id))
        self.assertEqual(packet.values, values)
        self.assertEqual(packet.checksum, 0xa5)
        info = decode_info(INFO.pack(2, 1, 0x200, 9, 12345, 5000, 0, 1))
        matrix = assemble(info, [raw])
        self.assertEqual(matrix.nodes[(10, 12)], -24)
        self.assertEqual(matrix.nodes[(16, 18)], 24)

    def test_rejects_incomplete_packets(self):
        with self.assertRaises(ValueError):
            decode_packet(bytes(100))
        info = decode_info(INFO.pack(2, 2, 0x200, 9, 12345, 5000, 0, 1))
        with self.assertRaises(ValueError):
            assemble(info, [bytes(101)])

    def test_profile_words_and_mode(self):
        info = decode_info(INFO.pack(5, 0, 0x5a, 3, 12345, 3500, 0, 1))
        raw = b"\x01" + struct.pack(">72H", *range(72))
        profile = decode_profile(info, raw)
        self.assertEqual(profile.mode, 1)
        self.assertEqual(profile.values[0], 0)
        self.assertEqual(profile.values[-1], 71)


if __name__ == "__main__":
    unittest.main()
