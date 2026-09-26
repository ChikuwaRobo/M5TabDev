"""Decode the ST712x coordinate register image returned by Bulk command 0x06."""

from dataclasses import dataclass
import struct

META = struct.Struct("<IQIBBBBHH")
HEADER_BYTES = 4
SLOT_BYTES = 7
MAX_SLOTS = 10


@dataclass(frozen=True)
class Contact:
    slot: int
    valid: bool
    raw_x: int
    raw_y: int
    screen_x: int
    screen_y: int
    area: int
    intensity: int
    reserved: int


@dataclass(frozen=True)
class RawReport:
    sequence: int
    timestamp_us: int
    read_us: int
    result: int
    firmware: int
    slots: int
    max_x: int
    max_y: int
    data: bytes
    contacts: tuple[Contact, ...]

    @property
    def with_coordinates(self):
        return bool(self.data[0] & 0x08)

    @property
    def active(self):
        return tuple(point for point in self.contacts if point.valid)


def decode(payload: bytes) -> RawReport:
    if len(payload) < META.size:
        raise ValueError("Truncated raw report metadata")
    seq, timestamp, read_us, result, firmware, slots, length, max_x, max_y = META.unpack_from(payload)
    if not 1 <= slots <= MAX_SLOTS or length != HEADER_BYTES + SLOT_BYTES * slots:
        raise ValueError("Invalid ST712x slot count or register length")
    if len(payload) != META.size + length:
        raise ValueError("Truncated or oversized ST712x register image")
    data = payload[META.size:]
    contacts = []
    for slot in range(slots):
        part = data[HEADER_BYTES + SLOT_BYTES * slot:
                    HEADER_BYTES + SLOT_BYTES * (slot + 1)]
        raw_x = ((part[0] & 0x3f) << 8) | part[1]
        raw_y = ((part[2] & 0x3f) << 8) | part[3]
        contacts.append(Contact(slot, bool(part[0] & 0x80), raw_x, raw_y,
                                max_y - 1 - raw_y, raw_x,
                                part[4], part[5], part[6]))
    return RawReport(seq, timestamp, read_us, result, firmware, slots,
                     max_x, max_y, data, tuple(contacts))


def csv_rows(report: RawReport):
    """One row per physical slot, including invalid slots and uninterpreted bytes."""
    for point in report.contacts:
        yield (report.sequence, report.timestamp_us, report.read_us,
               report.result, report.firmware, report.data[0],
               report.data[1:4].hex(" "), point.slot, int(point.valid),
               point.raw_x, point.raw_y, point.screen_x, point.screen_y,
               point.area, point.intensity, point.reserved,
               report.data.hex(" "))


CSV_HEADER = ("sequence", "timestamp_us", "i2c_read_us", "decode_result",
              "firmware", "report_flags", "report_header_rest", "slot",
              "valid", "raw_x", "raw_y", "screen_x", "screen_y",
              "touch_area", "touch_intensity", "reserved_byte", "register_bytes")
