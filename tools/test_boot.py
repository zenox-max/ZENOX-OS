#!/usr/bin/env python3
"""Automated headless boot test for ZENOX OS.

Boots build/esp/EFI/BOOT/BOOTX64.EFI under QEMU + OVMF with no display,
drives the shell over the serial port and the PS/2 keyboard (via the QEMU
monitor), captures a framebuffer screenshot, and powers the machine off
through the shell's `poweroff` command.

Usage:  python tools/test_boot.py [--qemu PATH] [--memory MiB] [--iso]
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
import time
import zlib

from make_disk import create_image, DEFAULT_SECTORS
from make_fs_images import build_all as build_fs_images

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


class SerialConsole:
    """TCP serial chardev.

    QEMU's Windows stdio backend drops bytes from bursts written to a pipe,
    so the harness uses a TCP chardev and speaks to it over a socket.
    """

    def __init__(self, port, timeout=15.0):
        self.sock = None
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                self.sock = socket.create_connection(("127.0.0.1", port), timeout=1.0)
                break
            except OSError:
                time.sleep(0.1)
        if self.sock is None:
            raise TimeoutError("could not connect to the serial chardev on port %d" % port)
        self.sock.setblocking(False)
        self.buf = bytearray()
        self.closed = False

    def _pump(self):
        while True:
            try:
                chunk = self.sock.recv(65536)
            except BlockingIOError:
                return
            except OSError:
                self.closed = True
                return
            if not chunk:
                self.closed = True
                return
            self.buf += chunk

    def text(self):
        self._pump()
        return bytes(self.buf).decode("utf-8", errors="replace")

    def mark(self):
        self._pump()
        return len(self.buf)

    def since(self, mark):
        self._pump()
        return bytes(self.buf[mark:]).decode("utf-8", errors="replace")

    def send(self, data):
        self.sock.sendall(data)

    def wait_for(self, needle, mark=0, timeout=30.0, what=""):
        end = time.time() + timeout
        while time.time() < end:
            chunk = self.since(mark)
            idx = chunk.find(needle)
            if idx >= 0:
                return chunk[: idx + len(needle)]
            if self.closed:
                break
            time.sleep(0.01)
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


def parse_ppm(ppm_path):
    data = open(ppm_path, "rb").read()
    if not data.startswith(b"P6"):
        raise ValueError("not a binary PPM (P6) file")
    tokens = []
    pos = 2
    n = len(data)
    while len(tokens) < 3:
        while pos < n and data[pos:pos + 1].isspace():
            pos += 1
        if data[pos:pos + 1] == b"#":
            while pos < n and data[pos:pos + 1] != b"\n":
                pos += 1
            continue
        begin = pos
        while pos < n and not data[pos:pos + 1].isspace():
            pos += 1
        tokens.append(int(data[begin:pos]))
    pos += 1
    width, height, maxval = tokens
    if maxval != 255:
        raise ValueError("unsupported maxval %d" % maxval)
    rgb = data[pos:pos + width * height * 3]
    if len(rgb) != width * height * 3:
        raise ValueError("truncated PPM raster")
    return width, height, rgb


def ppm_color_counts(ppm_path, color, other):
    width, height, rgb = parse_ppm(ppm_path)
    target = bytes(color)
    alt = bytes(other)
    a = b = 0
    for i in range(0, len(rgb), 3):
        px = rgb[i:i + 3]
        if px == target:
            a += 1
        elif px == alt:
            b += 1
    return a, b, width * height


def ppm_pixel(ppm_path, x, y):
    width, height, rgb = parse_ppm(ppm_path)
    if x < 0 or y < 0 or x >= width or y >= height:
        return None
    o = (y * width + x) * 3
    return tuple(rgb[o:o + 3])


def white_centroid(ppm_path):
    """Centroid of exactly-white pixels: the pointer sprite is the only pure
    white element on the ZenoxOS screen."""
    width, height, rgb = parse_ppm(ppm_path)
    sx = sy = n = 0
    for i in range(0, len(rgb), 3):
        if rgb[i] == 0xFF and rgb[i + 1] == 0xFF and rgb[i + 2] == 0xFF:
            idx = i // 3
            sx += idx % width
            sy += idx // width
            n += 1
    return (sx // n, sy // n, n) if n else (None, None, 0)


def ppm_to_png(ppm_path, png_path):
    width, height, rgb = parse_ppm(ppm_path)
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


def find_ovmf_code(qemu):
    env = os.environ.get("ZENOX_OVMF_CODE")
    qemu_dir = os.path.dirname(qemu)
    candidates = [
        env,
        os.path.join(qemu_dir, "share", "edk2-x86_64-code.fd"),
        os.path.join(qemu_dir, "..", "share", "qemu", "edk2-x86_64-code.fd"),
        r"C:\Program Files\qemu\share\edk2-x86_64-code.fd",
    ]
    for c in candidates:
        if c and os.path.isfile(c):
            return os.path.abspath(c)
    raise SystemExit(
        "edk2-x86_64-code.fd not found next to QEMU; set ZENOX_OVMF_CODE to its path"
    )


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", default=None)
    ap.add_argument("--memory", type=int, default=256, help="guest RAM in MiB (default 256)")
    ap.add_argument("--smp", type=int, default=1, help="guest CPU count (default 1)")
    ap.add_argument("--cpu", default=None, help="QEMU CPU model or model+features, e.g. max or qemu64,-apic")
    ap.add_argument("--machine", default="q35", help="QEMU machine (default q35)")
    ap.add_argument("--qemu-arg", action="append", default=[],
                    help="extra QEMU argument, repeatable (pass as --qemu-arg=-no-acpi)")
    ap.add_argument("--monitor-port", type=int, default=4567)
    ap.add_argument("--serial-port", type=int, default=4568)
    ap.add_argument("--iso", action="store_true", help="boot build/zenox.iso from CD-ROM instead of the ESP directory")
    ap.add_argument("--boot-timeout", type=float, default=240.0)
    args = ap.parse_args()

    qemu = find_qemu(args.qemu)
    efi = os.path.join(ESP, "EFI", "BOOT", "BOOTX64.EFI")
    if not os.path.isfile(efi):
        raise SystemExit("missing %s - run build.ps1 first" % efi)
    code_fd = find_ovmf_code(qemu)
    # OVMF expects a 4 MiB pflash region; a blank VARS store is initialized on boot.
    vars_test = os.path.join(BUILD, "OVMF_VARS_test.fd")
    with open(vars_test, "wb") as f:
        f.write(b"\x00" * (4 * 1024 * 1024 - os.path.getsize(code_fd)))

    serial_log = os.path.join(BUILD, "serial.log")
    ppm_path = os.path.join(BUILD, "screen.ppm")
    png_path = os.path.join(BUILD, "screen.png")
    disk_path = os.path.join(BUILD, "storage-test.img")
    if os.path.exists(disk_path):
        os.remove(disk_path)
    create_image(disk_path, DEFAULT_SECTORS, force=True)
    build_fs_images(BUILD, force=True)
    disks = [disk_path,
             os.path.join(BUILD, "test-gpt.img"),
             os.path.join(BUILD, "test-mbr.img"),
             os.path.join(BUILD, "test-vectors.img")]
    for p in (ppm_path, png_path):
        if os.path.exists(p):
            os.remove(p)

    cmd = [
        qemu,
        "-m", "%dM" % args.memory,
        "-machine", args.machine,
        "-drive", "if=pflash,format=raw,readonly=on,file=%s" % code_fd,
        "-drive", "if=pflash,format=raw,file=%s" % vars_test,
    ]
    if args.iso:
        iso = os.path.join(BUILD, "zenox.iso")
        if not os.path.isfile(iso):
            raise SystemExit("missing %s - run python tools/make_iso.py first" % iso)
        cmd += ["-cdrom", iso]
    else:
        cmd += ["-drive", "format=raw,file=fat:rw:%s" % ESP]
    if args.smp > 1:
        cmd += ["-smp", str(args.smp)]
    if args.cpu:
        cmd += ["-cpu", args.cpu]
    cmd += args.qemu_arg
    cmd += [
        "-vga", "std",
        "-net", "none",
        "-display", "none",
        "-serial", "tcp:127.0.0.1:%d,server,nowait" % args.serial_port,
        "-monitor", "tcp:127.0.0.1:%d,server,nowait" % args.monitor_port,
    ]
    for i, path in enumerate(disks):
        cmd += ["-drive", "if=none,id=disk%d,file=%s,format=raw" % (i, path),
                "-device", "virtio-blk-pci,drive=disk%d" % i]
    cmd += ["-no-reboot"]
    print("QEMU:", qemu)
    t_launch = time.time()
    proc = subprocess.Popen(
        cmd,
        cwd=ROOT,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    try:
        ser = SerialConsole(args.serial_port)
    except Exception:
        proc.kill()
        proc.wait()
        raise
    failures = []
    checks = []

    def check(name, cond, detail=""):
        checks.append((name, bool(cond), detail))
        print("  [%s] %s%s" % ("PASS" if cond else "FAIL", name, (" - " + detail) if detail else ""))
        if not cond:
            failures.append(name)

    def run_cmd(cmd_str, timeout=30.0):
        mark = ser.mark()
        ser.send(cmd_str.encode("ascii") + b"\n")
        out = ser.wait_for(PROMPT, mark=mark, timeout=timeout, what="prompt after %r" % cmd_str)
        return out

    mon = None
    try:
        # ---- ring-3 user shell (auto-started at boot) ----
        ushell_seen = False
        try:
            ser.wait_for("zenox user shell", timeout=40)
            ushell_seen = True
        except TimeoutError:
            pass
        check("user shell starts at boot", ushell_seen)
        print("  boot to ring-3 shell: %.1f s" % (time.time() - t_launch))
        if ushell_seen:
            shell_cases = [
                ("echo hello world", "hello world"),
                ("pwd", "/"),
                ("ls", "HELLO.TXT"),
                ("cat /HELLO.TXT", "Hello from"),
                ('echo "two words"', "two words"),
                ("nosuchcmd", "cannot execute"),
                ("/HELLO.ELF", "ZENOX user"),
                ("ps", "pid ppid"),
                ("uname", "ZenoxOS"),
                ("mkdir /TMPD", None),
                ("ls /", "TMPD"),
                ("rmdir /TMPD", None),
                ("stat /HELLO.TXT", "size="),
                ("SHMTEST.ELF", "shmtest: all checks passed"),
                ("ARGS.ELF p1 | CAT.ELF", 'argv[1]="p1"'),
                ("ARGS.ELF p2 | CAT.ELF | CAT.ELF", 'argv[1]="p2"'),
                ("echo hi |", "syntax error"),
                ("| echo hi", "syntax error"),
                ("MISSING.ELF | CAT.ELF", "cannot execute"),
                ("CAT.ELF | CAT.ELF | CAT.ELF | CAT.ELF | CAT.ELF", "too many stages"),
            ]
            for cmd, expect in shell_cases:
                def mouse_apply(dx, dy):
                    """Moves in <=100 px steps: PS/2 packets are 8-bit and larger
                    deltas set the overflow flag, which the driver discards."""
                    while dx != 0 or dy != 0:
                        sx = max(-20, min(20, dx))
                        sy = max(-20, min(20, dy))
                        compmon.command("mouse_move %d %d" % (sx, sy))
                        time.sleep(0.03)  # let the guest drain each packet
                        dx -= sx
                        dy -= sy
                        ptr[0] = min(max(ptr[0] + sx, 0), 1280 - 8)
                        ptr[1] = min(max(ptr[1] + sy, 0), 720 - 12)

                def inject(actions):
                    for act in actions:
                        if act[0] == "reset":
                            for _ in range(20):
                                mouse_apply(-100, -100)  # clamp at the origin
                        elif act[0] == "to":
                            mouse_apply(act[1] - ptr[0], act[2] - ptr[1])
                        elif act[0] == "click":
                            compmon.command("mouse_button 1")
                            time.sleep(3.0)
                            compmon.command("mouse_button 0")
                        elif act[0] == "key":
                            compmon.command("sendkey " + act[1])
                    time.sleep(0.5)
                mark = ser.mark()
                ser.send(cmd.encode() + b"\n")
                if expect:
                    try:
                        ser.wait_for(expect, mark=mark, timeout=25)
                        ok = True
                    except TimeoutError:
                        ok = False
                    check("user shell: %s" % cmd, ok)
                else:
                    time.sleep(0.4)
            mark = ser.mark()
            ser.send(b"ps\necho PS_DONE\n")
            ser.wait_for("PS_DONE", mark=mark, timeout=20)
            ps_text = ser.since(mark)
            check("no pipeline children left behind", "child" not in ps_text)

            # ---- user-space compositor with one application surface ----
            compmon = QemuMonitor(args.monitor_port)
            try:
                surf_ppm = os.path.join(BUILD, "surf.ppm")

                mark = ser.mark()
                ser.send(b"SURFTEST.ELF\n")
                out = ser.wait_for("surftest: presented buffer 1 damage", mark=mark, timeout=120)
                cm = re.search(r"created surface (\d+) at (\d+),(\d+)", out)
                compmon.command("screendump " + surf_ppm.replace("\\", "/"))
                if cm and os.path.isfile(surf_ppm):
                    wx, wy = int(cm.group(2)), int(cm.group(3))
                    base_px = ppm_pixel(surf_ppm, wx + 10, wy + 10)
                    dmg_px = ppm_pixel(surf_ppm, wx + 110, wy + 70)
                    check("compositor surface rendered",
                          base_px == (0x60, 0x60, 0x60) and dmg_px == (0xA0, 0xA0, 0xA0),
                          "base=%r damage=%r" % (base_px, dmg_px))
                else:
                    check("compositor surface rendered", False, "no surface position or screenshot")
                ser.wait_for("surftest: all checks passed", mark=mark, timeout=120)
                check("compositor client completed", True)

                mark = ser.mark()
                ser.send(b"SURFTEST.ELF\n")
                ser.wait_for("surftest: all checks passed", mark=mark, timeout=120)
                check("compositor restarted cleanly", True)

                mark = ser.mark()
                ser.send(b"SURFTEST.ELF abort\n")
                ser.wait_for("surftest: aborting", mark=mark, timeout=120)

                mark = ser.mark()
                ser.send(b"SURFTEST.ELF\n")
                ser.wait_for("surftest: all checks passed", mark=mark, timeout=120)
                check("compositor recovered after client crash", True)
                # ---- bounded multi-window compositor demo with input routing ----
                # Composition is verified from pixels; input routing is verified
                # from the compositor's reported state (pointer, focus, z-order)
                # because client indicator repaints lag behind under TCG.
                demo_phases = [
                    (0, [(320, 220, 0x40), (450, 320, 0x40)], None),
                    (1, [(450, 320, 0x70)], None),
                    (2, [(450, 320, 0xA0), (520, 380, 0xA0)], None),
                    (3, [(950, 150, 0x30)], None),
                    (4, [(950, 150, 0x30)], None),
                    (5, [(450, 320, 0x40)], None),
                    (6, [(520, 380, 0x70), (560, 350, 0xA0)], None),
                    (7, [(560, 350, 0x00)], None),
                    (8, [(560, 350, 0x00), (720, 420, 0xA0), (450, 320, 0x40)], None),
                    (9, [], [("to", 330, 215)]),                # pointer into A
                    (10, [], [("to", 450, 320)]),               # pointer into the overlap
                    (11, [], [("to", 330, 215), ("click",)]),   # click A
                    (12, [], [("to", 520, 280), ("click",)]),   # click B -> focus B
                    (13, [], [("key", "delete")]),                   # key to the focused B
                    (14, [], [("to", 1000, 600)]),              # outside every window
                    (15, [(450, 320, 0x40)], None),             # hide focused B -> A
                    (16, [], [("to", 720, 420), ("click",)]),   # click C
                    (17, [(720, 420, 0x00)], None),             # destroy C -> A
                    (18, [], None),                            # destroy hidden B
                    (19, [(320, 220, 0x00)], None),             # crash A -> D
                    (20, [(950, 150, 0x00)], None),             # destroy D
                ]
                # Expected compositor state right after each phase:
                #   focus window id and z-order (front first, window slots)
                state_checks = {
                    0: (256, ["0"]),
                    5: (256, ["0", "3", "2", "1"]),
                    6: (256, ["0", "3", "1", "2"]),
                    13: (257, ["1", "0", "3", "2"]),
                    15: (256, ["0", "1", "3", "2"]),
                    17: (256, ["0", "1", "3"]),
                    18: (256, ["0", "3"]),
                    19: (259, ["3"]),
                    20: (0, []),
                }
                artifacts = {
                    3: "01-initial-multi-window.png",
                    10: "02-pointer-overlap.png",
                    11: "03-focus-window-a.png",
                    12: "04-focus-window-b.png",
                    13: "05-keyboard-delivery.png",
                    15: "06-hidden-window-focus.png",
                    19: "07-client-exit-focus.png",
                    20: "08-final-desktop-state.png",
                }
                shot_dir = os.path.join(ROOT, "artifacts", "M7.3.4", "screenshots")
                os.makedirs(shot_dir, exist_ok=True)
                demo_ppm = os.path.join(BUILD, "demo.ppm")
                ptr = [0, 0]

                def mouse_apply(dx, dy):
                    while dx != 0 or dy != 0:
                        sx = max(-20, min(20, dx))
                        sy = max(-20, min(20, dy))
                        compmon.command("mouse_move %d %d" % (sx, sy))
                        time.sleep(0.03)  # let the guest drain each packet
                        dx -= sx
                        dy -= sy
                        ptr[0] = min(max(ptr[0] + sx, 0), 1280 - 8)
                        ptr[1] = min(max(ptr[1] + sy, 0), 720 - 12)

                def inject(actions):
                    for act in actions:
                        if act[0] == "to":
                            mouse_apply(act[1] - ptr[0], act[2] - ptr[1])
                        elif act[0] == "click":
                            compmon.command("mouse_button 1")
                            time.sleep(0.12)
                            compmon.command("mouse_button 0")
                        elif act[0] == "key":
                            compmon.command("sendkey " + act[1])
                    time.sleep(3.0)  # PS/2 queue and client repaint settle

                mark = ser.mark()
                ser.send(b"COMPOSITOR.ELF --demo /WINCLIENT.ELF /WINCLIENT.ELF /WINCLIENT.ELF /WINCLIENT.ELF /WINCLIENT.ELF\n")
                for idx, points, actions in demo_phases:
                    out = ser.wait_for("compositor: phase %d " % idx, mark=mark, timeout=180)
                    reported = re.findall(r"ptr (\d+),(\d+)", out)
                    if reported:
                        ptr[0], ptr[1] = int(reported[-1][0]), int(reported[-1][1])
                    if actions:
                        inject(actions)
                    time.sleep(0.4)  # clients repaint asynchronously
                    compmon.command("screendump " + demo_ppm.replace("\\", "/"))
                    if idx in artifacts:
                        ppm_to_png(demo_ppm, os.path.join(shot_dir, artifacts[idx]))
                    bad = []
                    for (px, py, gray) in points:
                        got = ppm_pixel(demo_ppm, px, py)
                        if got != (gray, gray, gray):
                            bad.append("(%d,%d)=%r want %02x" % (px, py, got, gray))
                    if points:
                        check("compositor composition phase %d" % idx, not bad, "; ".join(bad))
                    if idx in state_checks:
                        st = re.search(r"ptr \d+,\d+ focus (\d+) order([\d ]*)", out)
                        want_focus, want_order = state_checks[idx]
                        ok = (st is not None and int(st.group(1)) == want_focus and
                              st.group(2).split() == want_order)
                        check("compositor routing state %d" % idx, ok,
                              "focus=%s order=%s want focus=%d order=%s" % (
                                  st.group(1) if st else "?", st.group(2).strip() if st else "?",
                                  want_focus, " ".join(want_order)))
                    mark = ser.mark()
                    compmon.command("sendkey up")
                ser.wait_for("compositor: demo complete", mark=mark, timeout=180)
                check("compositor demo completed", True)
                for _ in range(25):
                    compmon.command("sendkey down")  # unwind the recalled history line
            finally:
                compmon.close()

            # ---- native desktop session ----
            desk_dir = os.path.join(ROOT, "artifacts", "M7.3.5.1", "screenshots")
            os.makedirs(desk_dir, exist_ok=True)
            deskmon = QemuMonitor(args.monitor_port)
            desk_ptr = [0, 0]

            def desk_move(dx, dy):
                while dx != 0 or dy != 0:
                    sx = max(-8, min(8, dx))  # small deltas: no PS/2 overflow, no coalescing loss
                    sy = max(-8, min(8, dy))
                    deskmon.command("mouse_move %d %d" % (sx, sy))
                    time.sleep(0.02)
                    dx -= sx
                    dy -= sy
                    desk_ptr[0] = min(max(desk_ptr[0] + sx, 0), 1280 - 8)
                    desk_ptr[1] = min(max(desk_ptr[1] + sy, 0), 720 - 12)

            def desk_click(x, y, expect=True, tries=8):
                """Clicks at (x, y). When `expect` is set the desktop must report
                the click; its coordinates re-synchronize the pointer tracker.
                Returns True when the target was reached (or was not checkable)."""
                for _ in range(tries):
                    desk_move(x - desk_ptr[0], y - desk_ptr[1])
                    mark2 = ser.mark()
                    deskmon.command("mouse_button 1")
                    time.sleep(0.12)
                    deskmon.command("mouse_button 0")
                    if not expect:
                        time.sleep(0.2)
                        return True
                    try:
                        ser.wait_for("desktop: click", mark=mark2, timeout=10)
                    except TimeoutError:
                        return False
                    m2 = re.search(r"desktop: click (\d+),(\d+)", ser.since(mark2))
                    if not m2:
                        return False
                    desk_ptr[0], desk_ptr[1] = int(m2.group(1)), int(m2.group(2))
                    if abs(desk_ptr[0] - x) <= 8 and abs(desk_ptr[1] - y) <= 8:  # UI targets are >= 22 px
                        return True
                return False

            def desk_shot(name):
                tmp = os.path.join(BUILD, "desk.ppm")
                dest = os.path.join(desk_dir, name)
                deskmon.command("screendump " + tmp.replace("\\", "/"))
                if not os.path.isfile(tmp):
                    return False
                width, height, _rgb = parse_ppm(tmp)
                ppm_to_png(tmp, dest)
                return width == 1280 and height == 720 and os.path.getsize(dest) > 0

            mark = ser.mark()
            ser.send(b"DESKTOP.ELF\n")
            try:
                ser.wait_for("desktop: session started", mark=mark, timeout=120)
                session_ok = True
            except TimeoutError:
                session_ok = False
            check("desktop session starts", session_ok)

            if session_ok:
                time.sleep(1.0)
                for _ in range(40):
                    desk_move(-24, -24)  # deterministic pointer origin
                results = []
                results.append(("01-desktop-initial.png", desk_shot("01-desktop-initial.png")))

                ok = desk_click(160, 17)  # APPS
                time.sleep(0.4)
                results.append(("02-launcher-open.png", ok and desk_shot("02-launcher-open.png")))
                desk_move(152 - desk_ptr[0], 86 - desk_ptr[1])  # hover the app entry
                time.sleep(0.4)
                results.append(("03-launcher-applications.png", desk_shot("03-launcher-applications.png")))

                ok = desk_click(152, 86)  # launch the app
                time.sleep(0.8)
                results.append(("07-application-launch.png", ok and desk_shot("07-application-launch.png")))

                ok = desk_click(400, 320, expect=False)  # focus the app window
                time.sleep(0.4)
                results.append(("04-window-focused.png", ok and desk_shot("04-window-focused.png")))

                ok = desk_click(900, 600)  # click the desktop: unfocus
                time.sleep(0.4)
                results.append(("05-window-unfocused.png", ok and desk_shot("05-window-unfocused.png")))

                ok = desk_click(160, 17) and desk_click(152, 86)  # second window
                time.sleep(0.8)
                results.append(("06-window-decorations.png", ok and desk_shot("06-window-decorations.png")))

                ok = desk_click(540, 240, expect=False)  # close the first window
                time.sleep(0.6)
                results.append(("08-window-close.png", ok and desk_shot("08-window-close.png")))
                results.append(("09-desktop-recovered.png", desk_shot("09-desktop-recovered.png")))

                desk_click(590, 290, expect=False)  # close the second window
                time.sleep(0.6)
                results.append(("10-final-desktop.png", desk_shot("10-final-desktop.png")))

                for name, ok in results:
                    check("screenshot " + name, ok)

                mark = ser.mark()
                deskmon.command("sendkey q")  # keyboard quit path
                try:
                    ser.wait_for("desktop: session ended", mark=mark, timeout=60)
                    check("desktop session ended cleanly", True)
                except TimeoutError:
                    check("desktop session ended cleanly", False, "no end marker")
                ser.send(b"clear\n")
                time.sleep(0.5)
            deskmon.close()

            # ---- pointer + input integration through the QEMU monitor ----
            inmon = QemuMonitor(args.monitor_port)
            try:
                mark = ser.mark()
                ser.send(b"/INPTEST.ELF\n")
                time.sleep(0.6)
                before_ppm = os.path.join(BUILD, "ptr_before.ppm")
                after_ppm = os.path.join(BUILD, "ptr_after.ppm")
                inmon.command("screendump " + before_ppm.replace("\\", "/"))
                inmon.command("mouse_move 40 20")
                time.sleep(0.3)
                inmon.command("mouse_button 1")
                time.sleep(0.3)
                inmon.command("mouse_button 0")
                time.sleep(0.3)
                inmon.command("sendkey a")
                time.sleep(0.2)
                ser.send(b"\x7f")  # erase the stray echo once the shell resumes
                try:
                    ser.wait_for("errors=", mark=mark, timeout=45)  # end of the summary line
                    out = ser.since(mark)
                    m = re.search(r"key=(\d+) move=(\d+) button=(\d+) x=(-?\d+) y=(-?\d+) errors=(\d+)", out)
                    check("ring-3 input test reports events",
                          m is not None and int(m.group(1)) >= 1 and int(m.group(2)) >= 1 and
                          int(m.group(3)) >= 2 and int(m.group(6)) == 0,
                          m.group(0) if m else "no summary")
                    inmon.command("screendump " + after_ppm.replace("\\", "/"))
                    if m is not None and os.path.isfile(before_ppm) and os.path.isfile(after_ppm):
                        bx, by, bn = white_centroid(before_ppm)
                        ax, ay, an = white_centroid(after_ppm)
                        ex = 40  # the injected pointer delta
                        ey = 20
                        ok = (bn > 0 and an > 0 and abs((ax - bx) - ex) <= 2 and abs((ay - by) - ey) <= 2)
                        check("pointer rendered at the reported position", ok,
                              "moved (%d,%d) expected (%d,%d)" % (ax - bx, ay - by, ex, ey))
                    else:
                        check("pointer rendered at the reported position", False, "no screenshot or summary")
                except TimeoutError:
                    check("ring-3 input test reports events", False, "no summary")
            finally:
                inmon.close()

            ser.send(b"exit\n")
            try:
                ser.wait_for(PROMPT, timeout=40)
                exited = True
            except TimeoutError:
                exited = False
            check("user shell exits back to the kernel shell", exited)

        print("Waiting for the ZENOX shell prompt (OVMF + kernel boot) ...")
        t_prompt = time.time()
        try:
            first = ser.wait_for(PROMPT, mark=0, timeout=args.boot_timeout, what="first prompt")
        except TimeoutError as e:
            raise SystemExit("Boot failed: %s" % e)

        check("boots to shell prompt", PROMPT in first)
        print("  boot to kernel shell: %.1f s" % (time.time() - t_launch))
        check("serial boot log shows framebuffer init", "framebuffer" in first and "[  ok  ]" in first)
        check("serial boot log shows GDT/IDT/PIC", "8259 PIC remapped" in first)
        check("serial boot log shows timer/keyboard/serial", "COM1 (IRQ4)" in first)
        check("paging active with W^X", "paging:" in first and "W^X" in first and "guard page" in first)

        out = run_cmd("help")
        check("help lists commands", "ZENOX shell commands" in out and "selftest" in out and "poweroff" in out)

        out = run_cmd("about")
        check("about reports version + firmware", "ZENOX OS v0.1.0" in out and "Firmware" in out and "UEFI" in out)

        out = run_cmd("cpu")
        check("cpu reports vendor/brand/features", "Vendor" in out and "Brand" in out and "Features" in out and "TSC" in out)

        out = run_cmd("mem")
        check("mem reports allocator statistics", "Physical memory" in out and "Conventional RAM" in out and "Free" in out)

        out = run_cmd("uptime")
        check("uptime works", "Uptime" in out and "timer ticks" in out)

        out = run_cmd("date")
        check("RTC date plausible", re.search(r"CMOS RTC \(UTC\): 20\d\d-\d\d-\d\d \d\d:\d\d:\d\d", out) is not None)

        out = run_cmd("acpi")
        check("acpi reports validated tables", "RSDP revision" in out and "FADT" in out and "MADT" in out)

        out = run_cmd("irq")
        check("irq reports vectors and controller", "Interrupt architecture" in out and "Vector registry" in out and "lapic-timer" in out)

        out = run_cmd("cpus")
        check("cpus reports processor topology", "Processor topology" in out and "BSP" in out)

        out = run_cmd("procs")
        check("procs reports process table", "Processes" in out and "address-space switches" in out)

        out = run_cmd("run")
        check("run command reports usage", "usage" in out)

        out = run_cmd("rename")
        check("rename command reports usage", "usage" in out)

        out = run_cmd("gfxbench")
        check("gfxbench runs and validates", "Rendering benchmark" in out and "INVALID" not in out)
        for bench_line in out.splitlines():
            if any(k in bench_line for k in ("pixel", "fill", "hline", "vline", "line diag", "outline",
                                             "blit", "blend", "glyph", "terminal", "present", "damage", "live")):
                print("   " + bench_line.strip())

        out = run_cmd("block")
        check("block reports the virtio disk", "vblk0" in out and "sectors" in out and "virtio-blk" in out)

        out = run_cmd("echo hello zenox")
        check("echo returns text", "\nhello zenox" in out.replace("\r\n", "\n"))

        out = run_cmd("logo")
        check("logo prints banner", "ZENOX OS v0.1.0" in out and "_____" in out)

        out = run_cmd("selftest", timeout=300.0)
        clean = out.replace("\r\n", "\n")
        check("selftest: all suites passed", "SELFTEST COMPLETE:" in clean and " 0 failed" in clean and "[ FAIL ]" not in clean)
        m = re.search(r"SELFTEST COMPLETE: (\d+) passed, (\d+) failed", clean)
        if m:
            print("    selftest summary: %s passed, %s failed" % (m.group(1), m.group(2)))

        mark = ser.mark()
        ser.send(b"run /ARGS.ELF alpha beta\n")
        ser.wait_for(PROMPT, mark=mark, timeout=30)
        try:
            ser.wait_for('argv[1]="alpha"', mark=mark, timeout=10)
            check("run passes arguments to the program", True)
        except TimeoutError:
            check("run passes arguments to the program", False, "no argv echo")

        mark = ser.mark()
        ser.send(b'run /ARGS.ELF "two words"\n')
        ser.wait_for(PROMPT, mark=mark, timeout=30)
        try:
            ser.wait_for('argv[1]="two words"', mark=mark, timeout=10)
            check("run supports quoted arguments", True)
        except TimeoutError:
            check("run supports quoted arguments", False, "no quoted argv echo")

        # ---- PS/2 keyboard path via the QEMU monitor (sendkey) ----
        mon = QemuMonitor(args.monitor_port)
        kbd_mark = ser.mark()
        for key in ["h", "e", "l", "p", "ret"]:
            mon.command("sendkey " + key)
            time.sleep(0.12)
        try:
            kbd_out = ser.wait_for(PROMPT, mark=kbd_mark, timeout=15.0, what="keyboard-driven help")
            kbd_clean = kbd_out.replace("\r\n", "\n")
            check("PS/2 keyboard input reaches shell", "help" in kbd_clean and "ZENOX shell commands" in kbd_clean)
        except TimeoutError as e:
            check("PS/2 keyboard input reaches shell", False, str(e)[:200])

        # Leave something colourful for the screenshot
        run_cmd("logo")
        run_cmd("echo Screenshot captured from QEMU GOP framebuffer")

        # ---- framebuffer screenshot via QEMU monitor ----
        run_cmd("clear")  # full repaint so the color check sees the console, not desktop leftovers
        ppm_fwd = ppm_path.replace("\\", "/")
        mon.command("screendump " + ppm_fwd)
        if os.path.isfile(ppm_path):
            w, h = ppm_to_png(ppm_path, png_path)
            check("framebuffer screenshot captured", w >= 1024 and h >= 700, "%dx%d -> build/screen.png" % (w, h))
            good, swapped, total = ppm_color_counts(ppm_path, (0x0A, 0x0F, 0x1C), (0x1C, 0x0F, 0x0A))
            check("framebuffer colors correct (background RGB)",
                  good > swapped and good > total // 2,
                  "%d correct vs %d swapped pixels" % (good, swapped))
        else:
            check("framebuffer screenshot captured", False, "screen.ppm was not written")

        # ---- power off through ACPI ----
        off_mark = ser.mark()
        ser.send(b"poweroff\n")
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
