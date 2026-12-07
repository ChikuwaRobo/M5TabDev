"""Live ST712x coordinate and optional difference-matrix viewer for Windows."""

import csv
from collections import deque
from datetime import datetime
from math import sqrt
from pathlib import Path
import queue
import sys
import threading
import time
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

from tabpad_usb import WinUSB
from touch_matrix import ProfileSnapshot, assemble, decode_info, decode_profile
from touch_raw import CSV_HEADER, csv_rows, decode


def area_radius(area):
    """Keep a zero-area contact visible; make rendered disc area grow with Area."""
    return 5.0 + 27.0 * sqrt(max(0, min(255, area)) / 255.0)


def intensity_color(intensity):
    """Fixed 0..255 scale: blue -> amber -> red."""
    value = max(0, min(255, intensity))
    if value <= 128:
        low, high, ratio = (49, 130, 246), (250, 204, 21), value / 128.0
    else:
        low, high, ratio = (250, 204, 21), (239, 68, 68), (value - 128) / 127.0
    rgb = tuple(round(a + (b - a) * ratio) for a, b in zip(low, high))
    return "#{:02x}{:02x}{:02x}".format(*rgb)


class Reader(threading.Thread):
    def __init__(self, messages, stop, matrix_enabled):
        super().__init__(daemon=True)
        self.messages = messages
        self.stop = stop
        self.matrix_enabled = matrix_enabled

    def emit(self, kind, value):
        try:
            self.messages.put_nowait((kind, value))
        except queue.Full:
            try:
                self.messages.get_nowait()
                self.messages.put_nowait((kind, value))
            except queue.Empty:
                pass

    def run(self):
        last_error = None
        while not self.stop.is_set():
            try:
                with WinUSB(timeout_ms=1500) as device:
                    self.emit("status", "Tab5 connected")
                    last_error = None
                    cursor = 0xffffffff
                    last_matrix_seq = 0
                    matrix_sent = False
                    heartbeat_at = 0.0
                    info_at = 0.0
                    stats_at = 0.0
                    try:
                        while not self.stop.is_set():
                            now = time.monotonic()
                            if now >= stats_at:
                                stats = device.stats()
                                self.emit("scan_rate", stats[7] if len(stats) >= 9 else None)
                                stats_at = now + 1.0
                            wanted = self.matrix_enabled.is_set()
                            if wanted != matrix_sent or (wanted and now >= heartbeat_at):
                                device.matrix_control(wanted)
                                matrix_sent = wanted
                                heartbeat_at = now + 1.0
                                if not wanted:
                                    self.emit("matrix_state", None)
                            if wanted and now >= info_at:
                                info = decode_info(device.matrix_info())
                                self.emit("matrix_state", info)
                                info_at = now + 0.1
                                if info.sequence != last_matrix_seq:
                                    if info.base_address == 0x005a:
                                        raw = device.matrix_profile(info.sequence)
                                        if raw is not None:
                                            self.emit("matrix", decode_profile(info, raw))
                                            last_matrix_seq = info.sequence
                                    elif info.packet_count:
                                        packets = [device.matrix_packet(info.sequence, index)
                                                   for index in range(info.packet_count)]
                                        if all(packet is not None for packet in packets):
                                            self.emit("matrix", assemble(info, packets))
                                            last_matrix_seq = info.sequence
                            packet = device.touch_raw(cursor)
                            if packet is None:
                                self.stop.wait(0.005)
                                continue
                            report = decode(packet)
                            cursor = (report.sequence + 1) & 0xffffffff
                            self.emit("frame", report)
                    finally:
                        if matrix_sent:
                            try:
                                device.matrix_control(False)
                            except (OSError, RuntimeError):
                                pass
            except (OSError, RuntimeError, ValueError) as exc:
                error = str(exc)
                if error != last_error:
                    self.emit("status", f"Disconnected: {error}")
                    last_error = error
                self.stop.wait(1.5)


class App:
    def __init__(self, root):
        self.root = root
        root.title("Tab5 touch IC raw report")
        root.geometry("1100x820")
        self.messages = queue.Queue(maxsize=1024)
        self.stop = threading.Event()
        self.matrix_enabled = threading.Event()
        self.matrix_checked = tk.BooleanVar(value=False)
        self.profile_split = tk.IntVar(value=32)
        self.history = deque(maxlen=20000)
        self.matrix_history = deque(maxlen=100)
        self.last_seq = None
        self.last_coordinates = None
        self.latest_matrix = None
        self.gaps = 0
        self.paused = False
        self.status = tk.StringVar(value="Connecting to Tab5…")
        self.rate = tk.StringVar(value="I²C reports: 0 Hz   IC scan: measuring   Coordinates: 0 Hz   Matrix: off")
        self.sensor_scan_hz = None
        self.metrics = tk.StringVar(value="Waiting for report")
        self.details = tk.StringVar(value="")
        self.matrix_details = tk.StringVar(value="Matrix acquisition is off")
        self.read_times = deque()
        self.update_times = deque()
        self.matrix_times = deque()

        bar = ttk.Frame(root, padding=8)
        bar.pack(fill="x")
        ttk.Label(bar, textvariable=self.status).pack(side="left")
        ttk.Button(bar, text="CSV 保存", command=self.save_csv).pack(side="right", padx=3)
        ttk.Button(bar, text="履歴消去", command=self.clear).pack(side="right", padx=3)
        self.pause_button = ttk.Button(bar, text="表示を一時停止", command=self.toggle_pause)
        self.pause_button.pack(side="right", padx=3)
        ttk.Checkbutton(root, text="マトリクス／X・Y 分布を取得（有効時のみ IC の追加 I²C 読み取り）",
                        variable=self.matrix_checked, command=self.toggle_matrix,
                        padding=(10, 2)).pack(anchor="w")
        ttk.Label(root, textvariable=self.rate, padding=(10, 2)).pack(anchor="w")
        ttk.Label(root, textvariable=self.metrics, padding=(10, 0)).pack(anchor="w")

        notebook = ttk.Notebook(root)
        notebook.pack(fill="both", expand=True, padx=8, pady=6)
        coordinate_tab = ttk.Frame(notebook)
        matrix_tab = ttk.Frame(notebook)
        notebook.add(coordinate_tab, text="座標レポート")
        notebook.add(matrix_tab, text="差分マトリクス")

        self.canvas = tk.Canvas(coordinate_tab, background="#17212b", height=300,
                                highlightthickness=0)
        self.canvas.pack(fill="both", expand=True, padx=4, pady=6)
        self.canvas.bind("<Configure>", lambda _event: self.render_latest())
        self.legend_canvas = tk.Canvas(coordinate_tab, height=40,
                                       background="#17212b", highlightthickness=0)
        self.legend_canvas.pack(fill="x", padx=4, pady=(0, 4))
        self.legend_canvas.bind("<Configure>", lambda _event: self.render_legend())
        ttk.Label(coordinate_tab, textvariable=self.details).pack(anchor="w", padx=4)
        columns = ("slot", "valid", "raw_x", "raw_y", "screen_x", "screen_y",
                   "area", "intensity", "reserved")
        self.table = ttk.Treeview(coordinate_tab, columns=columns,
                                  show="headings", height=10)
        for name, label, width in zip(
                columns,
                ("ID/slot", "Valid", "Raw X", "Raw Y", "画面 X", "画面 Y",
                 "Touch Area", "Intensity", "Reserved"),
                (75, 65, 90, 90, 90, 90, 105, 105, 100)):
            self.table.heading(name, text=label)
            self.table.column(name, width=width, anchor="center")
        self.table.pack(fill="x", padx=4)
        ttk.Label(coordinate_tab, text="0x0010 からのレジスタ値（16 進）").pack(anchor="w", padx=4)
        self.hex_view = tk.Text(coordinate_tab, height=6, wrap="none",
                                font=("Consolas", 10))
        self.hex_view.pack(fill="x", padx=4, pady=(0, 4))
        self.hex_view.configure(state="disabled")

        matrix_bar = ttk.Frame(matrix_tab, padding=4)
        matrix_bar.pack(fill="x")
        ttk.Label(matrix_bar, textvariable=self.matrix_details).pack(side="left")
        ttk.Button(matrix_bar, text="マトリクス CSV 保存",
                   command=self.save_matrix_csv).pack(side="right")
        ttk.Spinbox(matrix_bar, from_=1, to=71, width=4,
                    textvariable=self.profile_split,
                    command=self.render_matrix).pack(side="right", padx=4)
        ttk.Label(matrix_bar, text="Y チャンネル数（1D 時の仮境界）").pack(side="right")
        self.matrix_canvas = tk.Canvas(matrix_tab, background="#17212b",
                                       highlightthickness=0)
        self.matrix_canvas.pack(fill="both", expand=True, padx=4, pady=4)
        self.matrix_canvas.bind("<Configure>", lambda _event: self.render_matrix())

        self.reader = Reader(self.messages, self.stop, self.matrix_enabled)
        self.reader.start()
        root.after(30, self.drain)
        root.after(250, self.update_rate)
        root.protocol("WM_DELETE_WINDOW", self.close)

    def toggle_matrix(self):
        if self.matrix_checked.get():
            self.matrix_enabled.set()
            self.matrix_details.set("Waiting for the next coordinate update…")
        else:
            self.matrix_enabled.clear()
            self.latest_matrix = None
            self.matrix_details.set("Matrix acquisition is off")
            self.matrix_canvas.delete("all")

    def drain(self):
        coordinate_changed = False
        matrix_changed = False
        for _ in range(300):
            try:
                kind, value = self.messages.get_nowait()
            except queue.Empty:
                break
            if kind == "status":
                self.status.set(value)
                if value.startswith("Disconnected"):
                    self.sensor_scan_hz = None
                    self.last_seq = None
                    self.last_coordinates = None
                    self.read_times.clear()
                    self.update_times.clear()
                    self.matrix_times.clear()
            elif kind == "scan_rate":
                self.sensor_scan_hz = value
            elif kind == "frame":
                now = time.monotonic()
                self.read_times.append(now)
                if value.result == 2:
                    self.update_times.append(now)
                if self.last_seq is not None and value.sequence > self.last_seq + 1:
                    self.gaps += value.sequence - self.last_seq - 1
                self.last_seq = value.sequence
                if value.result == 2 and value.with_coordinates:
                    self.last_coordinates = value
                self.history.append(value)
                coordinate_changed = True
            elif kind == "matrix_state" and self.matrix_checked.get():
                if value is not None:
                    label = {0: "off", 1: "2D waiting", 2: "2D ready",
                             3: "I²C error", 4: "unsupported",
                             5: "1D profile ready", 6: "1D profile waiting"}.get(
                                 value.state, "unknown")
                    if value.state == 4 and not value.proximity_supported:
                        label = "unsupported by this IC firmware (2D packages=0, Prox.Raw=off)"
                    self.matrix_details.set(
                        f"{label}   packets {value.packet_count}   "
                        f"last {value.read_us} µs   errors {value.errors}   "
                        f"Prox.Raw support {value.proximity_supported}")
            elif kind == "matrix" and self.matrix_checked.get():
                self.latest_matrix = value
                self.matrix_history.append(value)
                self.matrix_times.append(time.monotonic())
                matrix_changed = True
        if coordinate_changed and not self.paused:
            self.render_latest()
        if matrix_changed and not self.paused:
            self.render_matrix()
        if not self.stop.is_set():
            self.root.after(30, self.drain)

    def update_rate(self):
        now = time.monotonic()
        for samples in (self.read_times, self.update_times, self.matrix_times):
            while samples and samples[0] < now - 1.0:
                samples.popleft()
        matrix_rate = f"{len(self.matrix_times)} Hz" if self.matrix_checked.get() else "off"
        scan_rate = f"{self.sensor_scan_hz} Hz" if self.sensor_scan_hz is not None else "unavailable"
        self.rate.set(f"実測 I²C 取得: {len(self.read_times)} Hz   "
                      f"IC 走査: {scan_rate}   "
                      f"座標付き報告: {len(self.update_times)} Hz   "
                      f"マトリクス／分布: {matrix_rate}   （直近 1 秒）")
        if not self.stop.is_set():
            self.root.after(250, self.update_rate)

    def render_latest(self):
        if not self.history:
            return
        report = self.history[-1]
        positions = self.last_coordinates
        width = max(self.canvas.winfo_width(), 200)
        height = max(self.canvas.winfo_height(), 100)
        pad = 38
        plot_w, plot_h = width - 2 * pad, height - 2 * pad
        self.canvas.delete("all")
        self.canvas.create_rectangle(pad, pad, width-pad, height-pad,
                                     outline="#8094a8", width=2)
        for fraction in (0.25, 0.5, 0.75):
            x = pad + plot_w * fraction
            y = pad + plot_h * fraction
            self.canvas.create_line(x, pad, x, height-pad, fill="#314255")
            self.canvas.create_line(pad, y, width-pad, y, fill="#314255")
        if positions is not None:
            for point in positions.active:
                x = pad + plot_w * point.screen_x / max(positions.max_y-1, 1)
                y = pad + plot_h * point.screen_y / max(positions.max_x-1, 1)
                radius = area_radius(point.area)
                self.canvas.create_oval(x-radius, y-radius, x+radius, y+radius,
                                        fill=intensity_color(point.intensity),
                                        outline="white", width=2)
                label_right = x < width / 2
                self.canvas.create_text(
                    x + radius + 5 if label_right else x - radius - 5, y,
                    text=f"ID {point.slot}  A:{point.area}  I:{point.intensity}",
                    fill="white", anchor="w" if label_right else "e")
        self.metrics.set(
            f"Seq {report.sequence}   device time {report.timestamp_us/1000:.3f} ms   "
            f"I²C {report.read_us} µs   result {report.result} "
            f"(0=invalid, 1=no change, 2=updated)   gaps {self.gaps}   "
            f"saved {len(self.history)}/20000")
        variant = {1: "ST7121", 3: "ST7123"}.get(report.firmware, "ST712x")
        self.details.set(
            f"{variant} "
            f"FW {report.firmware}   raw range {report.max_x} × {report.max_y}   "
            f"slots {report.slots}   flags 0x{report.data[0]:02X}   "
            f"active {len(positions.active) if positions else '—'}"
            + ("   (last coordinate update)" if report.result == 1 else ""))
        for item in self.table.get_children():
            self.table.delete(item)
        for point in report.contacts:
            self.table.insert("", "end", values=(
                point.slot, "●" if point.valid and report.with_coordinates else "",
                point.raw_x, point.raw_y, point.screen_x, point.screen_y,
                point.area, point.intensity, f"0x{point.reserved:02X}"))
        lines = []
        for offset in range(0, len(report.data), 16):
            part = report.data[offset:offset+16]
            lines.append(f"{0x0010+offset:04X}:  " + " ".join(f"{byte:02X}" for byte in part))
        self.hex_view.configure(state="normal")
        self.hex_view.delete("1.0", "end")
        self.hex_view.insert("1.0", "\n".join(lines))
        self.hex_view.configure(state="disabled")

    def render_legend(self):
        canvas = self.legend_canvas
        canvas.delete("all")
        canvas.create_text(8, 20, text="Area  大きさ", fill="white", anchor="w")
        for value, x in ((0, 145), (128, 205), (255, 275)):
            radius = 3 + 13 * sqrt(value / 255)
            canvas.create_oval(x-radius, 20-radius, x+radius, 20+radius,
                               fill="#9aaaba", outline="white")
            canvas.create_text(x+radius+3, 20, text=str(value), fill="white", anchor="w")
        start = 365
        canvas.create_text(start, 20, text="Intensity  色", fill="white", anchor="w")
        start += 105
        for i in range(32):
            canvas.create_rectangle(start+i*5, 13, start+(i+1)*5, 27,
                                    fill=intensity_color(round(i*255/31)), outline="")
        canvas.create_text(start+170, 20, text="0 青 → 128 黄 → 255 赤",
                           fill="white", anchor="w")

    def render_matrix(self):
        self.matrix_canvas.delete("all")
        snapshot = self.latest_matrix if self.matrix_checked.get() else None
        if isinstance(snapshot, ProfileSnapshot):
            self.render_profile(snapshot)
            return
        if not snapshot or not snapshot.nodes:
            self.matrix_canvas.create_text(30, 30, anchor="nw", fill="white",
                                           text="Enable matrix acquisition and touch Tab5")
            return
        info = snapshot.info
        nodes = snapshot.nodes
        tx_min = min(x for x, _ in nodes)
        tx_max = max(x for x, _ in nodes)
        rx_min = min(y for _, y in nodes)
        rx_max = max(y for _, y in nodes)
        columns, rows = tx_max - tx_min + 1, rx_max - rx_min + 1
        width = max(self.matrix_canvas.winfo_width(), 200)
        height = max(self.matrix_canvas.winfo_height(), 100)
        cell = min((width-100)/columns, (height-100)/rows)
        left, top = 45, 45
        scale = max((abs(value) for value in nodes.values()), default=1) or 1
        for (tx, rx), value in nodes.items():
            fraction = min(abs(value) / scale, 1.0)
            if value >= 0:
                color = f"#{int(35+220*fraction):02x}{int(45+80*(1-fraction)):02x}40"
            else:
                color = f"#3040{int(55+200*fraction):02x}"
            x0 = left + (tx-tx_min)*cell
            y0 = top + (rx-rx_min)*cell
            self.matrix_canvas.create_rectangle(x0, y0, x0+cell, y0+cell,
                                                fill=color, outline="#344253")
        self.matrix_canvas.create_text(left, 20, anchor="w", fill="white",
                                       text=f"Tx {tx_min}–{tx_max}   Rx {rx_min}–{rx_max}   "
                                            f"range ±{scale}   seq {info.sequence}")
        self.matrix_canvas.create_text(left, top+rows*cell+12, anchor="nw", fill="white",
                                       text="Signed node difference; red=positive, blue=negative. "
                                            "Electrode position is not calibrated to screen pixels.")

    def render_profile(self, snapshot):
        values = snapshot.values
        split = max(1, min(71, self.profile_split.get())) if snapshot.mode else len(values)
        width = max(self.matrix_canvas.winfo_width(), 300)
        height = max(self.matrix_canvas.winfo_height(), 150)
        left, top = 50, 40
        plot_w, plot_h = width-90, height-100
        low, high = min(values), max(values)
        span = max(high-low, 1)
        self.matrix_canvas.create_text(left, 12, anchor="w", fill="white",
            text=f"Prox.Raw mode {snapshot.mode}; high-byte-first 16-bit values; "
                 f"min {low}, max {high}. Channel split is provisional.")
        self.matrix_canvas.create_line(left, top+plot_h, left+plot_w,
                                       top+plot_h, fill="#aabbcc")
        for index, value in enumerate(values):
            x = left + (index+0.5)*plot_w/len(values)
            bar_height = (value-low)*plot_h/span
            color = "#58d68d" if index < split else "#5dade2"
            self.matrix_canvas.create_line(x, top+plot_h, x,
                top+plot_h-bar_height, fill=color,
                width=max(2, int(plot_w/len(values)*0.7)))
        if snapshot.mode:
            x = left + split*plot_w/len(values)
            self.matrix_canvas.create_line(x, top, x, top+plot_h,
                                           fill="white", dash=(4, 3))
        self.matrix_canvas.create_text(left, top+plot_h+15, anchor="nw",
                                       fill="#58d68d", text=f"Y: 0–{split-1}")
        if snapshot.mode:
            self.matrix_canvas.create_text(left+170, top+plot_h+15, anchor="nw",
                                           fill="#5dade2", text=f"X: {split}–71")

    def toggle_pause(self):
        self.paused = not self.paused
        self.pause_button.configure(text="表示を再開" if self.paused else "表示を一時停止")
        if not self.paused:
            self.render_latest()
            self.render_matrix()

    def clear(self):
        self.history.clear()
        self.matrix_history.clear()
        self.gaps = 0
        self.last_seq = None
        self.last_coordinates = None
        self.latest_matrix = None
        self.metrics.set("Waiting for report")
        self.canvas.delete("all")
        self.matrix_canvas.delete("all")
        for item in self.table.get_children():
            self.table.delete(item)
        self.hex_view.configure(state="normal")
        self.hex_view.delete("1.0", "end")
        self.hex_view.configure(state="disabled")

    def save_csv(self):
        if not self.history:
            messagebox.showinfo("Tab5", "保存するレポートがありません。")
            return
        default = f"tab5_raw_{datetime.now():%Y%m%d_%H%M%S}.csv"
        path = filedialog.asksaveasfilename(defaultextension=".csv", initialfile=default,
                                            filetypes=(("CSV", "*.csv"),))
        if not path:
            return
        try:
            with Path(path).open("w", newline="", encoding="utf-8-sig") as stream:
                writer = csv.writer(stream)
                writer.writerow(CSV_HEADER)
                for report in self.history:
                    writer.writerows(csv_rows(report))
        except OSError as exc:
            messagebox.showerror("Tab5", str(exc))
            return
        self.status.set(f"Saved {len(self.history)} reports to {path}")

    def save_matrix_csv(self):
        if not self.matrix_history:
            messagebox.showinfo("Tab5", "保存するマトリクスがありません。")
            return
        default = f"tab5_matrix_{datetime.now():%Y%m%d_%H%M%S}.csv"
        path = filedialog.asksaveasfilename(defaultextension=".csv", initialfile=default,
                                            filetypes=(("CSV", "*.csv"),))
        if not path:
            return
        try:
            with Path(path).open("w", newline="", encoding="utf-8-sig") as stream:
                writer = csv.writer(stream)
                writer.writerow(("sequence", "timestamp_us", "mode", "tx", "rx",
                                 "axis", "channel", "value"))
                for snapshot in self.matrix_history:
                    if isinstance(snapshot, ProfileSnapshot):
                        split = max(1, min(71, self.profile_split.get())) if snapshot.mode else 72
                        for index, value in enumerate(snapshot.values):
                            writer.writerow((snapshot.info.sequence, snapshot.info.timestamp_us,
                                             "profile", "", "", "Y" if index < split else "X",
                                             index if index < split else index-split, value))
                    else:
                        for (tx, rx), value in sorted(snapshot.nodes.items()):
                            writer.writerow((snapshot.info.sequence, snapshot.info.timestamp_us,
                                             "2D difference", tx, rx, "", "", value))
        except OSError as exc:
            messagebox.showerror("Tab5", str(exc))

    def close(self):
        self.matrix_enabled.clear()
        self.stop.set()
        self.reader.join(timeout=0.5)
        self.root.destroy()


def main():
    if sys.platform != "win32":
        raise SystemExit("This GUI requires Windows and the Tab5 WinUSB interface")
    root = tk.Tk()
    App(root)
    root.mainloop()


if __name__ == "__main__":
    main()
