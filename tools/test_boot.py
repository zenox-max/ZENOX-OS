#!/usr/bin/env python3
"""Automated headless boot test for ZENOX OS.

Boots build/esp/EFI/BOOT/BOOTX64.EFI under QEMU + OVMF with no display,
drives the shell over the serial port and the PS/2 keyboard (via the QEMU
monitor), captures a framebuffer screenshot, and powers the machine off
through the shell's `poweroff` command.

Usage:  python tools/test_boot.py [--qemu PATH]
Outputs: build/serial.log, build/screen.ppm, build/screen.png
"""
import argparse
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build")
ESP = os.path.join(BUILD, "esp")
PROMPT = "zenox> "


def find_qemu(arg):
    candidates = [
        arg,
        os.environ.get("ZENOX_QEMU"),
        r"C:\Program Files\qemu\qemu-system-x86_64.exe",
        r"C:\Program Files (x86)\qemu\qemu-system-x86_64.exe",
        shutil.which("qemu-system-x86_64"),
    ]
    for c in candidates:
        if c and os.path.isfile(c):
            return c
    raise SystemExit("qemu-system-x86_64 not found; pass --qemu PATH")


class SerialProcess:
    def __init__(self, proc):
        self.proc = proc
        self.lock = threading.Lock()
        self.buf = bytearray()
        self.closed = False
        self.reader = threading.Thread(target=self._read_loop, daemon=True)
        self.reader.start()

    def _read_loop(self):
        fd = self.proc.stdout.fileno()
        while True:
            try:
                chunk = os.read(fd, 4096)
            except OSError:
                break
            if not chunk:
                break
            with self.lock:
                self.buf += chunk
        self.closed = True

    def text(self):
        with self.lock:
            return self.buf.decode("utf-8", errors="replace")

    def mark(self):
        with self.lock:
            return len(self.buf)

    def since(self, mark):
        with self.lock:
            return bytes(self.buf[mark:]).decode("utf-8", errors="replace")

    def send(self, data):
        self.proc.stdin.write(data)
        self.proc.stdin.flush()

    def wait_for(self, needle, mark=0, timeout=30.0, what=""):
        end = time.time() + timeout
        while time.time() < end:
            chunk = self.since(mark)
            idx = chunk.find(needle)
            if idx >= 0:
                return chunk[: idx + len(needle)]
            if self.closed and self.proc.poll() is not None:
                break
            time.sleep(0.02)
        got = self.since(mark)
        raise TimeoutError(
            "Timed out waiting for %r%s. Output since mark:\n%s"
            % (needle, (" (" + what + ")") if what else "", got[-3000:])
        )


class QemuMonitor:
    def __init__(self, port, timeout=10.0):
        self.sock = None
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                self.sock = socket.create_connection(("127.0.0.1", port), timeout=1.0)
                break
            except OSError:
                time.sleep(0.1)
        if self.sock is None:
            raise TimeoutError("could not connect to the QEMU monitor on port %d" % port)
        self.sock.settimeout(0.25)
        self.buf = b""
        self._read_prompt(5.0)  # banner

    def _read_prompt(self, timeout):
        end = time.time() + timeout
        while time.time() < end:
            try:
                chunk = self.sock.recv(4096)
                if not chunk:
                    break
                self.buf += chunk
            except socket.timeout:
                pass
            if self.buf.endswith(b"(qemu) "):
                text = self.buf[: -len(b"(qemu) ")].decode("utf-8", errors="replace")
                self.buf = b""
                return text
        raise TimeoutError("QEMU monitor did not return a prompt; got %r" % self.buf[-300:])

    def command(self, cmd, timeout=5.0):
        self.buf = b""
        self.sock.sendall(cmd.encode("ascii") + b"\n")
        return self._read_prompt(timeout)

    def close(self):
        if self.sock:
            try:
                self.sock.close()
            except OSError:
                pass


def ppm_to_png(ppm_path, png_path):
    data = open(ppm_path, "rb").read()
    if not data.startswith(b"P6"):
        raise ValueError("not a binary PPM (P6) file")
    tokens = []
    pos = 2
    n = len(data)
    while len(tokens) < 3:
        while pos < n and data[pos : pos + 1].isspace():
            pos += 1
        if data[pos : pos + 1] == b"#":
            while pos < n and data[pos : pos + 1] != b"\n":
                pos += 1
            continue
        start = pos
        while pos < n and not data[pos : pos + 1].isspace():
            pos += 1
        tokens.append(int(data[start:pos]))
    pos += 1  # single whitespace byte before the raster
    width, height, maxval = tokens
    if maxval != 255:
        raise ValueError("unsupported maxval %d" % maxval)
    rgb = data[pos : pos + width * height * 3]
    if len(rgb) != width * height * 3:
        raise ValueError("truncated PPM raster")

    stride = width * 3
    raw = bytearray()
    for y in range(height):
        raw.append(0)
        raw += rgb[y * stride : (y + 1) * stride]

    def chunk(tag, payload):
        return (
            struct.pack(">I", len(payload))
            + tag
            + payload
            + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)
        )

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(bytes(raw), 6))
        + chunk(b"IEND", b"")
    )
    with open(png_path, "wb") as f:
        f.write(png)
    return width, height


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", default=None)
    ap.add_argument("--monitor-port", type=int, default=4567)
    ap.add_argument("--boot-timeout", type=float, default=120.0)
    args = ap.parse_args()

    qemu = find_qemu(args.qemu)
    efi = os.path.join(ESP, "EFI", "BOOT", "BOOTX64.EFI")
    if not os.path.isfile(efi):
        raise SystemExit("missing %s - run build.ps1 first" % efi)
    ovmf_dir = os.path.join(ROOT, "tools", "ovmf")
    code_fd = os.path.join(ovmf_dir, "RELEASEX64_OVMF_CODE.fd")
    vars_src = os.path.join(ovmf_dir, "RELEASEX64_OVMF_VARS.fd")
    for p in (code_fd, vars_src):
        if not os.path.isfile(p):
            raise SystemExit("missing OVMF firmware %s - run tools/fetch-tools.ps1" % p)
    vars_test = os.path.join(BUILD, "OVMF_VARS_test.fd")
    shutil.copyfile(vars_src, vars_test)

    serial_log = os.path.join(BUILD, "serial.log")
    ppm_path = os.path.join(BUILD, "screen.ppm")
    png_path = os.path.join(BUILD, "screen.png")
    for p in (ppm_path, png_path):
        if os.path.exists(p):
            os.remove(p)

    cmd = [
        qemu,
        "-m", "256M",
        "-drive", "if=pflash,format=raw,readonly=on,file=%s" % code_fd,
        "-drive", "if=pflash,format=raw,file=%s" % vars_test,
        "-drive", "format=raw,file=fat:rw:%s" % ESP,
        "-vga", "std",
        "-net", "none",
        "-display", "none",
        "-serial", "stdio",
        "-monitor", "tcp:127.0.0.1:%d,server,nowait" % args.monitor_port,
        "-no-reboot",
    ]
    print("QEMU:", qemu)
    proc = subprocess.Popen(
        cmd,
        cwd=ROOT,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    ser = SerialProcess(proc)
    failures = []
    checks = []

    def check(name, cond, detail=""):
        checks.append((name, bool(cond), detail))
        print("  [%s] %s%s" % ("PASS" if cond else "FAIL", name, (" - " + detail) if detail else ""))
        if not cond:
            failures.append(name)

    def run_cmd(cmd_str, timeout=30.0):
        mark = ser.mark()
        ser.send(cmd_str.encode("ascii") + b"\r")
        out = ser.wait_for(PROMPT, mark=mark, timeout=timeout, what="prompt after %r" % cmd_str)
        return out

    mon = None
    try:
        print("Waiting for the ZENOX shell prompt (OVMF + kernel boot) ...")
        try:
            first = ser.wait_for(PROMPT, mark=0, timeout=args.boot_timeout, what="first prompt")
        except TimeoutError as e:
            raise SystemExit("Boot failed: %s" % e)

        check("boots to shell prompt", PROMPT in first)
        check("serial boot log shows framebuffer init", "framebuffer" in first and "[  ok  ]" in first)
        check("serial boot log shows GDT/IDT/PIC", "8259 PIC remapped" in first)
        check("serial boot log shows timer/keyboard/serial", "COM1 (IRQ4)" in first)

        out = run_cmd("help")
        check("help lists commands", "ZENOX shell commands" in out and "selftest" in out and "poweroff" in out)

        out = run_cmd("about")
        check("about reports version + firmware", "ZENOX OS v0.1.0" in out and "Firmware" in out and "UEFI" in out)

        out = run_cmd("cpu")
        check("cpu reports vendor/brand/features", "Vendor" in out and "Brand" in out and "Features" in out and "TSC" in out)

        out = run_cmd("mem")
        check("mem reports allocator statistics", "Physical memory" in out and "Conventional RAM" in out and "Free" in out)

        out = run_cmd("uptime")
        check("uptime works", "Uptime" in out and "PIT ticks" in out)

        out = run_cmd("date")
        check("RTC date plausible", re.search(r"20\d\d-\d\d-\d\d \d\d:\d\d:\d\d UTC", out) is not None)

        out = run_cmd("echo hello zenox")
        check("echo returns text", "\nhello zenox" in out.replace("\r\n", "\n"))

        out = run_cmd("logo")
        check("logo prints banner", "ZENOX OS v0.1.0" in out and "_____" in out)

        out = run_cmd("selftest", timeout=30.0)
        clean = out.replace("\r\n", "\n")
        check("selftest: all suites passed", "SELFTEST COMPLETE:" in clean and " 0 failed" in clean and "[ FAIL ]" not in clean)
        m = re.search(r"SELFTEST COMPLETE: (\d+) passed, (\d+) failed", clean)
        if m:
            print("    selftest summary: %s passed, %s failed" % (m.group(1), m.group(2)))

        # ---- PS/2 keyboard path via the QEMU monitor (sendkey) ----
        mon = QemuMonitor(args.monitor_port)
        kbd_mark = ser.mark()
        for key in ["h", "e", "l", "p", "ret"]:
            mon.command("sendkey " + key)
            time.sleep(0.12)
        try:
            kbd_out = ser.wait_for(PROMPT, mark=kbd_mark, timeout=15.0, what="keyboard-driven help")
            kbd_clean = kbd_out.replace("\r\n", "\n")
            check("PS/2 keyboard input reaches shell", "zenox> help" in kbd_clean and "ZENOX shell commands" in kbd_clean)
        except TimeoutError as e:
            check("PS/2 keyboard input reaches shell", False, str(e)[:200])

        # Leave something colourful for the screenshot
        run_cmd("logo")
        run_cmd("echo Screenshot captured from QEMU GOP framebuffer")

        # ---- framebuffer screenshot via QEMU monitor ----
        ppm_fwd = ppm_path.replace("\\", "/")
        mon.command("screendump " + ppm_fwd)
        if os.path.isfile(ppm_path):
            w, h = ppm_to_png(ppm_path, png_path)
            check("framebuffer screenshot captured", w >= 1024 and h >= 700, "%dx%d -> build/screen.png" % (w, h))
        else:
            check("framebuffer screenshot captured", False, "screen.ppm was not written")

        # ---- power off through ACPI ----
        off_mark = ser.mark()
        ser.send(b"poweroff\r")
        try:
            rc = proc.wait(timeout=15.0)
            check("poweroff command stops QEMU (ACPI S5)", True, "exit code %s" % rc)
        except subprocess.TimeoutExpired:
            check("poweroff command stops QEMU (ACPI S5)", False, "QEMU is still running")
    finally:
        if mon:
            mon.close()
        try:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
        except OSError:
            pass
        with open(serial_log, "w", encoding="utf-8") as f:
            f.write(ser.text())
        print("Serial log written to build/serial.log")

    passed = sum(1 for _, ok, _ in checks if ok)
    print("\n%d/%d checks passed" % (passed, len(checks)))
    if failures:
        print("FAILED: " + ", ".join(failures))
        return 1
    print("ALL CHECKS PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
