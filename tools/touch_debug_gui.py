"""Live Tab5 ST712x coordinate-register viewer. Run with Python 3 on Windows."""

import csv
from collections import deque
from datetime import datetime
from pathlib import Path
import queue
import sys
import threading
import time
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

from tabpad_usb import WinUSB
from touch_raw import CSV_HEADER, csv_rows, decode


class Reader(threading.Thread):
    def __init__(self, messages, stop):
        super().__init__(daemon=True)
        self.messages = messages
        self.stop = stop

    def emit(self, kind, value):
        try:
            self.messages.put_nowait((kind, value))
        except queue.Full:
            # The oldest display frame is expendable; the sequence shows gaps.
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
                    cursor = 0xffffffff  # Start at the newest report.
                    while not self.stop.is_set():
                        packet = device.touch_raw(cursor)
                        if packet is None:
                            self.stop.wait(0.005)
                            continue
                        report = decode(packet)
                        cursor = (report.sequence + 1) & 0xffffffff
                        self.emit("frame", report)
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
        root.geometry("1050x780")
        self.messages = queue.Queue(maxsize=1024)
        self.stop = threading.Event()
        self.history = deque(maxlen=20000)
        self.last_seq = None
        self.last_coordinates = None
        self.gaps = 0
        self.paused = False
        self.status = tk.StringVar(value="Connecting to Tab5…")
        self.metrics = tk.StringVar(value="Waiting for report")
        self.details = tk.StringVar(value="")

        bar = ttk.Frame(root, padding=8)
        bar.pack(fill="x")
        ttk.Label(bar, textvariable=self.status).pack(side="left")
        ttk.Button(bar, text="CSV 保存", command=self.save_csv).pack(side="right", padx=3)
        ttk.Button(bar, text="履歴消去", command=self.clear).pack(side="right", padx=3)
        self.pause_button = ttk.Button(bar, text="表示を一時停止", command=self.toggle_pause)
        self.pause_button.pack(side="right", padx=3)
        ttk.Label(root, textvariable=self.metrics, padding=(10, 0)).pack(anchor="w")

        self.canvas = tk.Canvas(root, background="#17212b", height=390,
                                highlightthickness=0)
        self.canvas.pack(fill="both", expand=True, padx=10, pady=8)
        self.canvas.bind("<Configure>", lambda _event: self.render_latest())

        ttk.Label(root, textvariable=self.details, padding=(10, 0)).pack(anchor="w")
        columns = ("slot", "valid", "raw_x", "raw_y", "screen_x", "screen_y", "extra")
        table = ttk.Treeview(root, columns=columns, show="headings", height=10)
        self.table = table
        for name, label, width in zip(columns,
                                      ("ID/slot", "Valid", "Raw X", "Raw Y",
                                       "画面 X", "画面 Y", "残り 3 バイト"),
                                      (85, 70, 90, 90, 90, 90, 180)):
            table.heading(name, text=label)
            table.column(name, width=width, anchor="center")
        table.pack(fill="x", padx=10)

        ttk.Label(root, text="0x0010 からのレジスタ値（16 進）", padding=(10, 5, 0, 0)).pack(anchor="w")
        self.hex_view = tk.Text(root, height=6, wrap="none", font=("Consolas", 10))
        self.hex_view.pack(fill="x", padx=10, pady=(0, 10))
        self.hex_view.configure(state="disabled")

        self.reader = Reader(self.messages, self.stop)
        self.reader.start()
        root.after(30, self.drain)
        root.protocol("WM_DELETE_WINDOW", self.close)

    def drain(self):
        changed = False
        for _ in range(300):
            try:
                kind, value = self.messages.get_nowait()
            except queue.Empty:
                break
            if kind == "status":
                self.status.set(value)
                if value.startswith("Disconnected"):
                    self.last_seq = None
                    self.last_coordinates = None
            else:
                if self.last_seq is not None and value.sequence > self.last_seq + 1:
                    self.gaps += value.sequence - self.last_seq - 1
                self.last_seq = value.sequence
                if value.result == 2 and value.with_coordinates:
                    self.last_coordinates = value
                self.history.append(value)
                changed = True
        if changed and not self.paused:
            self.render_latest()
        if not self.stop.is_set():
            self.root.after(30, self.drain)

    def render_latest(self):
        if not self.history:
            return
        report = self.history[-1]
        positions = self.last_coordinates
        width, height = max(self.canvas.winfo_width(), 200), max(self.canvas.winfo_height(), 100)
        pad = 25
        plot_w, plot_h = width - 2 * pad, height - 2 * pad
        self.canvas.delete("all")
        self.canvas.create_rectangle(pad, pad, width - pad, height - pad,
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
                self.canvas.create_oval(x-13, y-13, x+13, y+13,
                                        fill="#58d68d", outline="white", width=2)
                self.canvas.create_text(x+21, y-17, text=f"ID {point.slot}",
                                        fill="white", anchor="w")
        self.metrics.set(
            f"Seq {report.sequence}   device time {report.timestamp_us/1000:.3f} ms   "
            f"I²C {report.read_us} µs   result {report.result} "
            f"(0=invalid, 1=no change, 2=updated)   gaps {self.gaps}   "
            f"saved {len(self.history)}/20000")
        self.details.set(
            f"ST712x FW {report.firmware}   raw range {report.max_x} × {report.max_y}   "
            f"slots {report.slots}   flags 0x{report.data[0]:02X}   "
            f"active {len(positions.active) if positions else '—'}"
            + ("   (last coordinate update)" if report.result == 1 else ""))
        for item in self.table.get_children():
            self.table.delete(item)
        for point in report.contacts:
            self.table.insert("", "end", values=(
                point.slot, "●" if point.valid and report.with_coordinates else "",
                point.raw_x, point.raw_y, point.screen_x, point.screen_y,
                point.extra.hex(" ").upper()))
        lines = []
        for offset in range(0, len(report.data), 16):
            part = report.data[offset:offset+16]
            lines.append(f"{0x0010+offset:04X}:  " + " ".join(f"{byte:02X}" for byte in part))
        self.hex_view.configure(state="normal")
        self.hex_view.delete("1.0", "end")
        self.hex_view.insert("1.0", "\n".join(lines))
        self.hex_view.configure(state="disabled")

    def toggle_pause(self):
        self.paused = not self.paused
        self.pause_button.configure(text="表示を再開" if self.paused else "表示を一時停止")
        if not self.paused:
            self.render_latest()

    def clear(self):
        self.history.clear()
        self.gaps = 0
        self.last_seq = None
        self.last_coordinates = None
        self.metrics.set("Waiting for report")
        self.canvas.delete("all")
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
        path = filedialog.asksaveasfilename(defaultextension=".csv",
                                            initialfile=default,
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

    def close(self):
        self.stop.set()
        self.root.destroy()


def main():
    if sys.platform != "win32":
        raise SystemExit("This GUI requires Windows and the Tab5 WinUSB interface")
    root = tk.Tk()
    App(root)
    root.mainloop()


if __name__ == "__main__":
    main()
