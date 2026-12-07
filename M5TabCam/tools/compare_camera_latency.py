# /// script
# requires-python = ">=3.10"
# dependencies = ["numpy", "opencv-python", "pyserial"]
# ///
import argparse
import csv
import sys
import threading
import time
from pathlib import Path

import cv2
import numpy as np
import serial

from tab5_camera import VideoReader, detect_ball, find_port, first_frame, stop_stream

clock = time.perf_counter_ns
BGR_LUMA = np.array([.114, .587, .299], dtype=np.float32)


def measure_scene(image):
    h, w = image.shape[:2]
    roi = image[3*h//8:5*h//8:2, 3*w//8:5*w//8:2]
    b, g, r = cv2.mean(roi)[:3]
    ball, _ = detect_ball(image, (2, 30, 75, 20), max(14, w*h*.001), .34)
    ball_area = ball[0] / (w*h) if ball else 0
    b_all, g_all, r_all = cv2.mean(image[::4, ::4])[:3]
    tiles = cv2.resize(image, (8, 6), interpolation=cv2.INTER_AREA).astype(np.float32)
    grid = tiles @ BGR_LUMA
    return (.114*b + .587*g + .299*r, .114*b_all + .587*g_all + .299*r_all, ball_area, *grid.flat)


def uvc_capture(index, args, samples, stop):
    cap = cv2.VideoCapture(index, cv2.CAP_DSHOW)
    try:
        if not cap.isOpened():
            raise RuntimeError(f"DirectShow index {index} could not be opened")
        cap.set(cv2.CAP_PROP_FRAME_WIDTH, args.width)
        cap.set(cv2.CAP_PROP_FRAME_HEIGHT, args.height)
        cap.set(cv2.CAP_PROP_FPS, args.fps)
        cap.set(cv2.CAP_PROP_FOURCC, cv2.VideoWriter_fourcc(*args.fourcc))
        fourcc = int(cap.get(cv2.CAP_PROP_FOURCC)).to_bytes(4, "little").decode("ascii", errors="replace")
        print(f"UVC {index}: {cap.get(cv2.CAP_PROP_FRAME_WIDTH):g}x{cap.get(cv2.CAP_PROP_FRAME_HEIGHT):g}, "
              f"{cap.get(cv2.CAP_PROP_FPS):g} fps requested {args.fps}, {fourcc!r}", flush=True)
        seq = 0
        while not stop.is_set():
            ok, frame = cap.read()
            stamp = clock()
            if not ok:
                raise RuntimeError(f"DirectShow index {index} returned no frame")
            seq += 1
            samples.append((stamp, seq, *measure_scene(frame)))
    finally:
        cap.release()


def tab_capture(args, samples, stop, flash):
    with serial.Serial(args.port, 115200, timeout=.04, write_timeout=.5) as link:
        reader = VideoReader(link)
        command = str(args.gain).encode() + (b"S" if args.detail else b"s")
        try:
            frame = first_frame(link, reader, command)
            print(f"Tab5 {args.port}: {frame.image.shape[1]}x{frame.image.shape[0]}, {args.gain}x gain", flush=True)
            while not stop.is_set():
                if flash.is_set():
                    flash.clear()
                    print(f"Starting Tab5 backlight sequence at {clock()} ns", flush=True)
                    link.write(b"l")
                frame = reader.read()
                stamp = clock()
                samples.append((stamp, frame.sequence, *measure_scene(frame.image)))
        finally:
            stop_stream(link)


def main():
    parser = argparse.ArgumentParser(description="Timestamp a shared scene in the Tab5 and Windows UVC streams")
    parser.add_argument("--uvc", type=int, nargs="+", required=True, help="DirectShow index of each available UVC camera")
    parser.add_argument("--port", help="Tab5 USB Serial/JTAG port, such as COM40")
    parser.add_argument("--width", type=int, default=640)
    parser.add_argument("--height", type=int, default=480)
    parser.add_argument("--fps", type=int, default=30)
    parser.add_argument("--fourcc", default="MJPG")
    parser.add_argument("--gain", type=int, choices=(1, 2, 4, 8), default=4)
    parser.add_argument("--detail", action="store_true")
    parser.add_argument("--tab5-light", action="store_true", help="flash the Tab5 LCD during capture")
    parser.add_argument("--seconds", type=int, default=45)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if (len(args.fourcc) != 4 or args.seconds < 1 or args.fps < 1
            or args.width < 1 or args.height < 1 or len(set(args.uvc)) != len(args.uvc)):
        parser.error("Invalid format, dimensions, frame rate or comparison targets")
    args.port = args.port or find_port()
    samples = {name: [] for name in ("Tab5", *(f"UVC{index}" for index in args.uvc))}
    errors = []
    stop = threading.Event()
    flash = threading.Event()
    started = clock()
    def capture(callback, *args):
        try:
            callback(*args)
        except Exception as error:
            errors.append(str(error))
            print(str(error), file=sys.stderr, flush=True)
    workers = [
        threading.Thread(target=capture, args=(tab_capture, args, samples["Tab5"], stop, flash), daemon=True),
        *(threading.Thread(target=capture, args=(uvc_capture, i,args,samples[f"UVC{i}"],stop), daemon=True)
          for i in args.uvc),
    ]
    for worker in workers:
        worker.start()
    try:
        while not errors and not all(len(rows) >= 15 for rows in samples.values()):
            if clock() - started > 20_000_000_000:
                raise RuntimeError("Timed out waiting for both camera streams")
            time.sleep(.05)
        if not errors:
            print(f"Recording shared scene for {args.seconds} seconds", flush=True)
            start_capture = clock()
            if args.tab5_light:
                stop.wait(2)
                flash.set()
            stop.wait(args.seconds)
    finally:
        stop.set()
        for worker in workers:
            worker.join(3)
    if errors:
        raise SystemExit(1)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    with args.out.open("w", newline="") as file:
        writer = csv.writer(file)
        writer.writerow(("camera", "receive_ns", "sequence", "center_luma", "global_luma", "orange_area",
                         *(f"tile_{row}_{column}" for row in range(6) for column in range(8))))
        for name, rows in samples.items():
            rows = [row for row in rows if row[0] >= start_capture]
            writer.writerows((name,*row) for row in rows)
            if len(rows)>1:
                print(name, f"{len(rows)} frames, {(len(rows)-1)*1e9/(rows[-1][0]-rows[0][0]):.2f} fps, "
                      f"luma {min(row[2] for row in rows):.2f}..{max(row[2] for row in rows):.2f}, "
                      f"ball {sum(row[4]>0 for row in rows)} frames", flush=True)

if __name__ == "__main__":
    main()
