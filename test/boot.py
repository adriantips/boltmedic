#!/usr/bin/env python3
"""Boots the image the ways a PC might: old disk, SATA, USB 2, USB 3. Kills santa on each one."""
import json, os, shutil, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
IMG = f"{HERE}/../build/boltmedic.img"
QEMU = os.environ.get("QEMU") or shutil.which("qemu-system-x86_64")
STICK = ["-drive", f"if=none,id=u,file={IMG},format=raw,snapshot=on", "-device", "usb-storage,drive=u,bootindex=1"]
DISK = ["-drive", f"file={IMG},format=raw,snapshot=on"]
PCS = {"old disk": DISK, "sata disk": ["-M", "q35"] + DISK, "usb 2 stick": ["-device", "usb-ehci"] + STICK,
       "usb 3 stick": ["-M", "q35", "-device", "qemu-xhci"] + STICK, "8 GB, 4 cores": ["-m", "8G", "-smp", "4"] + DISK, "128 MB": ["-m", "128M"] + DISK}


def boot(args):
    with tempfile.TemporaryDirectory(dir="/tmp") as d:
        p = subprocess.Popen([QEMU, "-m", "256M", *args, "-display", "none", "-serial", f"file:{d}/log", "-qmp", f"unix:{d}/q,server,nowait"],
                             stderr=subprocess.DEVNULL)

        def wait(text, seconds):
            end = time.time() + seconds
            while time.time() < end:
                if os.path.exists(f"{d}/log"):
                    with open(f"{d}/log", errors="replace") as f:
                        if text in f.read():
                            return True
                time.sleep(0.1)
            return False
        try:
            if not wait("medic: up", 20):
                return "never got to the medic"
            time.sleep(6)
            with socket.socket(socket.AF_UNIX) as c:
                c.connect(f"{d}/q")
                f = c.makefile("rw")
                for cmd in [{"execute": "qmp_capabilities"}] + [{"execute": "send-key", "arguments": {"keys": [{"type": "qcode", "data": k}]}}
                                                               for k in [*"kill", "spc", *"santa", "ret"]]:
                    f.write(json.dumps(cmd) + "\n")
                    f.flush()
                    time.sleep(0.12)
                return "" if wait("santa is healed", 20) else "santa stayed dead"
        finally:
            p.kill()
            p.wait()


bad = 0
for name, args in PCS.items():
    why = boot(args)
    bad += bool(why)
    print(f"{'FAIL' if why else 'ok  '} {name} {why}", flush=True)
print("all good" if not bad else f"{bad} failed")
sys.exit(bool(bad))
