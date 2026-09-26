"""Decode ST712x opt-in 7×7 difference packets (protocol section 6.10)."""

from dataclasses import dataclass
import struct

INFO = struct.Struct("<BBHIQIIB")
PACKET_BYTES = 101


@dataclass(frozen=True)
class MatrixInfo:
    state: int
    packet_count: int
    base_address: int
    sequence: int
    timestamp_us: int
    read_us: int
    errors: int
    proximity_supported: int


@dataclass(frozen=True)
class MatrixPacket:
    packet_id: int
    tx_start: int
    rx_start: int
    values: tuple[int, ...]
    checksum: int
    raw: bytes


@dataclass(frozen=True)
class MatrixSnapshot:
    info: MatrixInfo
    packets: tuple[MatrixPacket, ...]
    nodes: dict[tuple[int, int], int]


@dataclass(frozen=True)
class ProfileSnapshot:
    info: MatrixInfo
    mode: int
    values: tuple[int, ...]
    raw: bytes


def decode_info(payload: bytes) -> MatrixInfo:
    if len(payload) != INFO.size:
        raise ValueError("Invalid matrix metadata length")
    return MatrixInfo(*INFO.unpack(payload))


def decode_packet(data: bytes) -> MatrixPacket:
    if len(data) != PACKET_BYTES:
        raise ValueError("Invalid ST712x difference packet length")
    rx = data[0] & 0x3f
    tx = ((data[1] & 0x0f) << 2) | (data[0] >> 6)
    packet_id = data[1] >> 4
    values = struct.unpack_from(">49h", data, 2)
    return MatrixPacket(packet_id, tx, rx, values, data[100], data)


def assemble(info: MatrixInfo, raw_packets: list[bytes]) -> MatrixSnapshot:
    if len(raw_packets) != info.packet_count:
        raise ValueError("Missing difference packet")
    packets = tuple(decode_packet(data) for data in raw_packets)
    nodes = {}
    for packet in packets:
        for ry in range(7):
            for tx in range(7):
                nodes[(packet.tx_start + tx, packet.rx_start + ry)] = (
                    packet.values[ry * 7 + tx])
    return MatrixSnapshot(info, packets, nodes)


def decode_profile(info: MatrixInfo, raw: bytes) -> ProfileSnapshot:
    if len(raw) != 145:
        raise ValueError("Invalid ST712x proximity raw length")
    values = struct.unpack_from(">72H", raw, 1)
    return ProfileSnapshot(info, raw[0] & 1, values, raw)
