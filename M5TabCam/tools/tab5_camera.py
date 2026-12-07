# /// script
# requires-python = ">=3.10"
# dependencies = ["numpy", "opencv-python", "pyserial"]
# ///

import argparse
import csv
import math
import struct
import sys
import time
from collections import deque
from contextlib import nullcontext
from dataclasses import dataclass
from pathlib import Path
from statistics import median

import cv2
import numpy as np
import serial
from serial.tools.list_ports import comports


HEADER = struct.Struct("<4sHHHHIQI")
MAGIC = b"T5F1"
TRAILER = b"T5EN"
WINDOW = "M5TabCam"
CLOSE_KERNEL = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (3, 3))


@dataclass
class Frame:
    sequence: int
    ready_us: int
    step: int
    image: np.ndarray


class VideoReader:
    def __init__(self, port):
        self.port = port
        self.buffer = bytearray()

    def fill(self, size, deadline):
        while len(self.buffer) < size:
            if time.monotonic() >= deadline:
                raise TimeoutError("No complete Tab5 video frame received")
            want = max(size - len(self.buffer), self.port.in_waiting)
            self.buffer.extend(self.port.read(min(want, 65536)))

    def read(self, timeout=2):
        deadline = time.monotonic() + timeout
        while True:
            self.fill(len(MAGIC), deadline)
            start = self.buffer.find(MAGIC)
            if start < 0:
                del self.buffer[:-(len(MAGIC) - 1)]
                continue
            del self.buffer[:start]
            self.fill(HEADER.size, deadline)
            _, version, width, height, step, sequence, ready_us, payload_size = HEADER.unpack_from(self.buffer)
            if (version != 1 or step not in (4, 8) or not 1 <= width <= 400
                    or not 1 <= height <= 300 or payload_size != 2 * width * height):
                del self.buffer[0]
                continue
            end = HEADER.size + payload_size
            self.fill(end + len(TRAILER), deadline)
            if self.buffer[end:end + len(TRAILER)] != TRAILER:
                del self.buffer[0]
                continue
            packed = np.frombuffer(bytes(self.buffer[HEADER.size:end]), dtype=np.uint8)
            del self.buffer[:end + len(TRAILER)]
            image = cv2.cvtColor(packed.reshape(height, width, 2), cv2.COLOR_BGR5652BGR)
            return Frame(sequence, ready_us, step, image)


def detect_ball(image, hsv_limits, min_area, min_roundness):
    hue_min, hue_max, saturation_min, value_min = hsv_limits
    hsv = cv2.cvtColor(image, cv2.COLOR_BGR2HSV)
    mask = cv2.inRange(hsv, (hue_min, saturation_min, value_min), (hue_max, 255, 255))
    mask = cv2.morphologyEx(mask, cv2.MORPH_CLOSE, CLOSE_KERNEL)
    contours, _ = cv2.findContours(mask, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
    best = None
    for contour in contours:
        area = cv2.contourArea(contour)
        if area < min_area or (best and area <= best[0]):
            continue
        x, y, width, height = cv2.boundingRect(contour)
        if min(width, height) < 3 or max(width, height) > 1.7 * min(width, height):
            continue
        perimeter = cv2.arcLength(contour, True)
        roundness = 4 * math.pi * area / (perimeter * perimeter)
        if roundness < min_roundness:
            continue
        moments = cv2.moments(contour)
        center = (round(moments["m10"] / moments["m00"]), round(moments["m01"] / moments["m00"]))
        best = (area, x, y, width, height, center)
    return best, mask


def find_port():
    ports = [p.device for p in comports() if (p.vid, p.pid) == (0x303A, 0x1001)]
    if len(ports) != 1:
        raise RuntimeError("Specify --port COMx; a unique USB Serial/JTAG port was not found")
    return ports[0]


def stop_stream(link):
    link.write(b"x")
    # Drain the current packet before closing or starting another serial session.
    deadline = time.monotonic() + 0.6
    tail = b""
    while time.monotonic() < deadline:
        chunk = link.read(max(1, min(link.in_waiting, 65536)))
        if b"FRAME," in tail + chunk:
            return
        tail = (tail + chunk)[-5:]


def first_frame(link, reader, command):
    stop_stream(link)
    for _ in range(6):
        link.write(command)
        try:
            return reader.read(timeout=1)
        except TimeoutError:
            continue
    raise TimeoutError("Tab5 did not start the video stream. Check the firmware and close other serial monitors.")


def parse_args():
    parser = argparse.ArgumentParser(description="Stream Tab5 RGB565 frames and detect orange balls on the PC")
    parser.add_argument("--port", help="USB Serial/JTAG port, such as COM40")
    parser.add_argument("--resolution", choices=("fast", "detail"), default="fast",
                        help="fast 160x90 or detail 320x180")
    parser.add_argument("--gain", type=int, choices=(1, 2, 4, 8), default=4, help="fixed sensor gain")
    parser.add_argument("--hue", type=int, nargs=2, default=(2, 30), metavar=("MIN", "MAX"))
    parser.add_argument("--saturation", type=int, default=75, help="minimum HSV saturation")
    parser.add_argument("--value", type=int, default=20, help="minimum HSV value")
    parser.add_argument("--min-area", type=float, default=20, help="minimum contour area at 160x90")
    parser.add_argument("--roundness", type=float, default=0.38, help="minimum contour roundness, 0 to 1")
    parser.add_argument("--headless", action="store_true", help="run without the OpenCV window")
    parser.add_argument("--frames", type=int, default=0, help="stop after this many frames (0 runs continuously)")
    parser.add_argument("--csv", type=Path, help="save frame timings and ball coordinates")
    parser.add_argument("--snapshot", type=Path, help="save the last raw frame, for example frame.png")
    args = parser.parse_args()
    if (not 0 <= args.hue[0] <= args.hue[1] <= 179 or not 0 <= args.saturation <= 255
            or not 0 <= args.value <= 255 or args.min_area <= 0 or not 0 <= args.roundness <= 1
            or args.frames < 0):
        parser.error("thresholds or frame count are outside their valid range")
    return args


def main():
    args = parse_args()
    port = args.port or find_port()
    controls = [("Hue min", args.hue[0], 179), ("Hue max", args.hue[1], 179),
                ("Sat min", args.saturation, 255), ("Value min", args.value, 255)]
    if not args.headless:
        cv2.namedWindow(WINDOW, cv2.WINDOW_NORMAL)
        cv2.resizeWindow(WINDOW, 960, 350)
        for name, value, maximum in controls:
            cv2.createTrackbar(name, WINDOW, value, maximum, lambda _: None)
    thresholds = (*args.hue, args.saturation, args.value)
    csv_file = args.csv.open("w", newline="", encoding="utf8") if args.csv else nullcontext(None)
    command = str(args.gain).encode("ascii") + (b"s" if args.resolution == "fast" else b"S")
    timings = deque(maxlen=1000)
    frame_count = detections = 0
    first_time = last_time = 0
    last_image = None

    with csv_file as file, serial.Serial(port, 115200, timeout=0.04, write_timeout=0.5) as link:
        writer = csv.writer(file) if file else None
        if writer:
            writer.writerow(("sequence", "ready_us", "host_receive_ns", "detect_us", "frame_width",
                             "frame_height", "step", "ball_x_sensor", "ball_y_sensor", "area"))
        reader = VideoReader(link)
        try:
            frame = first_frame(link, reader, command)
            # The gain is written immediately before streaming. Allow a few exposures to settle.
            for _ in range(3):
                frame = reader.read()
            print(f"{port} {frame.image.shape[1]}x{frame.image.shape[0]} RGB565, gain {args.gain}x", flush=True)
            while True:
                received = time.perf_counter_ns()
                if not frame_count:
                    first_time = received
                last_time = received
                if not args.headless:
                    thresholds = tuple(cv2.getTrackbarPos(name, WINDOW) for name, _, _ in controls)
                started = time.perf_counter_ns()
                ball, mask = detect_ball(frame.image, thresholds,
                                         args.min_area * (8 / frame.step) ** 2, args.roundness)
                elapsed = (time.perf_counter_ns() - started) / 1000
                timings.append(elapsed)
                frame_count += 1
                last_image = frame.image
                sensor_x = sensor_y = area = ""
                if ball:
                    detections += 1
                    area, x, y, width, height, center = ball
                    sensor_x, sensor_y = (point * frame.step + frame.step // 2 for point in center)
                if writer:
                    writer.writerow((frame.sequence, frame.ready_us, received, round(elapsed, 1),
                                     frame.image.shape[1], frame.image.shape[0], frame.step,
                                     sensor_x, sensor_y, area))
                if not args.headless:
                    preview = frame.image.copy()
                    if ball:
                        cv2.rectangle(preview, (x, y), (x + width - 1, y + height - 1), (0, 255, 0), 1)
                        cv2.circle(preview, center, 2, (0, 255, 0), -1)
                    mask_bgr = cv2.cvtColor(mask, cv2.COLOR_GRAY2BGR)
                    cv2.imshow(WINDOW, np.hstack((preview, mask_bgr)))
                    if ((cv2.pollKey() & 0xff) in (27, ord("q"))
                            or cv2.getWindowProperty(WINDOW, cv2.WND_PROP_VISIBLE) < 1):
                        break
                if args.frames and frame_count >= args.frames:
                    break
                frame = reader.read()
        finally:
            try:
                stop_stream(link)
            except serial.SerialException:
                pass
            if not args.headless:
                cv2.destroyAllWindows()

    if args.snapshot and last_image is not None and not cv2.imwrite(str(args.snapshot), last_image):
        raise RuntimeError(f"Could not save {args.snapshot}")
    if frame_count:
        fps = (frame_count - 1) * 1e9 / max(1, last_time - first_time)
        print(f"{detections}/{frame_count} detections, {fps:.1f} USB fps, "
              f"{median(timings):.3f} us median detection", flush=True)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
    except (OSError, RuntimeError, cv2.error) as error:
        print(f"M5TabCam: {error}", file=sys.stderr)
        sys.exit(1)
