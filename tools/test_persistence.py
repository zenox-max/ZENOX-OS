#!/usr/bin/env python3
"""Same-image reboot persistence test for ZenoxOS.

Boots ZenoxOS twice against the exact same writable GPT disk image:

  boot 1: run `init` -> creates /PERSIST.TXT and writes a deterministic payload
  boot 2: run `init` -> reopens the file and verifies the payload byte for byte

The image is never recreated between the boots. A clean guest power-off is used.
This proves ordinary persistence across a clean reboot; it does not prove
crash consistency (there is no journal and no flush/barrier in the storage
layer).
"""
import hashlib
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build")
sys.path.insert(0, os.path.join(ROOT, "tools"))
from test_boot import PROMPT, SerialConsole, find_ovmf_code, find_qemu  # noqa: E402
from make_fs_images import build_all  # noqa: E402

DISK = os.path.join(BUILD, "persist-gpt.img")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def prepare_image():
    build_all(BUILD, force=True)
    src = os.path.join(BUILD, "test-gpt.img")
    shutil.copyfile(src, DISK)
    print("prepared persistence image: %s (%d bytes, sha256 %s)"
          % (DISK, os.path.getsize(DISK), sha256(DISK)[:16]))


def boot_and_run_init(port, expect, timeout=180):
    qemu = find_qemu(None)
    code_fd = find_ovmf_code(qemu)
    vars_path = os.path.join(BUILD, "persist-VARS.fd")
    with open(vars_path, "wb") as f:
        f.write(b"\x00" * (4 * 1024 * 1024 - os.path.getsize(code_fd)))
    esp = os.path.join(BUILD, "esp")

    cmd = [
        qemu, "-m", "256M", "-machine", "q35",
        "-drive", "if=pflash,format=raw,readonly=on,file=%s" % code_fd,
        "-drive", "if=pflash,format=raw,file=%s" % vars_path,
        "-drive", "format=raw,file=fat:rw:%s" % esp,
        "-drive", "if=none,id=disk0,file=%s,format=raw" % DISK,
        "-device", "virtio-blk-pci,drive=disk0",
        "-vga", "std", "-net", "none", "-display", "none",
        "-serial", "tcp:127.0.0.1:%d,server,nowait" % port,
        "-monitor", "none", "-no-reboot",
    ]
    proc = subprocess.Popen(cmd, cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        ser = SerialConsole(port)
        # The ring-3 shell starts at boot; leave it for the kernel shell.
        try:
            ser.wait_for("zenox user shell", timeout=60)
            ser.send(b"exit\n")
        except TimeoutError:
            pass
        ser.wait_for(PROMPT, timeout=timeout)
        mark = ser.mark()
        ser.send(b"init\n")
        out = ser.wait_for(expect, mark=mark, timeout=timeout, what="init marker")
        print("  boot output: %r" % out.strip().splitlines()[-1] if out.strip() else "")
        ser.send(b"poweroff\n")
        try:
            proc.wait(timeout=30)
            clean = True
        except subprocess.TimeoutExpired:
            clean = False
        return ser.text(), clean
    finally:
        if proc.poll() is None:
            proc.kill()
        proc.wait()


def main():
    prepare_image()
    before = sha256(DISK)

    print("boot 1: expecting init to create the file")
    text1, clean1 = boot_and_run_init(4601, "init: created ZENOX-PERSIST-42")
    mid = sha256(DISK)
    print("boot 2: expecting init to verify the file on the same image")
    text2, clean2 = boot_and_run_init(4602, "init: verified ZENOX-PERSIST-42")
    ok1 = "init: created ZENOX-PERSIST-42" in text1
    ok2 = ("init: verified ZENOX-PERSIST-42" in text2 and
           "init: removed ZDEL.TXT" in text2 and
           "init: renamed ZREN.TXT" in text2 and
           "init: lfn verified" in text2 and
           "init: truncated" in text2)
    after = sha256(DISK)

    print()
    print("image identity : %s" % DISK)
    print("sha256 boot 0  : %s" % before)
    print("sha256 boot 1  : %s" % mid)
    print("sha256 boot 2  : %s" % after)
    print("clean poweroff : boot1=%s boot2=%s" % (clean1, clean2))
    print("create marker  : %s" % ("PASS" if ok1 else "FAIL"))
    print("verify marker  : %s" % ("PASS" if ok2 else "FAIL"))
    print("delete marker  : %s" % ("PASS" if "init: removed ZDEL.TXT" in text2 else "FAIL"))
    print("rename marker  : %s" % ("PASS" if "init: renamed ZREN.TXT" in text2 else "FAIL"))
    print("lfn marker     : %s" % ("PASS" if "init: lfn verified" in text2 else "FAIL"))
    print("truncate marker: %s" % ("PASS" if "init: truncated" in text2 else "FAIL"))

    if ok1 and ok2 and clean1 and clean2:
        print("PERSISTENCE TEST PASSED (same image, byte-verified payload)")
        return 0
    print("PERSISTENCE TEST FAILED")
    return 1


if __name__ == "__main__":
    sys.exit(main())
