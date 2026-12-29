"""One BoltMedic in QEMU: types keys, takes pictures, speaks the wire protocol."""
import json, mmap, os, shutil, socket, struct, subprocess, tempfile, threading, time, zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
QEMU = os.environ.get("QEMU") or shutil.which("qemu-system-x86_64") or "qemu-system-x86_64"
KEYS = {" ": "spc", "\n": "ret", "-": "minus", ".": "dot", ",": "comma", "/": "slash", "\t": "tab"}


class VM:
    def __init__(self, wire=True, ram=64, image=None):
        self.dir = tempfile.mkdtemp(prefix="bm", dir="/tmp")    # socket paths are short
        self.serial, self.frames, self.lock = b"", [], threading.Lock()
        image = image or f"{ROOT}/build/boltmedic.img"
        self.ram = f"{self.dir}/ram"
        cmd = [QEMU, "-object", f"memory-backend-file,id=ram,size={ram}M,mem-path={self.ram},share=on",
               "-machine", "memory-backend=ram", "-m", str(ram), "-display", "none", "-vga", "std", "-no-reboot", "-net", "none",
               "-drive", f"file={image},format=raw,if=ide,snapshot=on",
               "-serial", f"file:{self.dir}/log", "-qmp", f"unix:{self.dir}/qmp,server,nowait"]
        if wire:
            cmd += ["-serial", f"unix:{self.dir}/wire,server,nowait"]
        self.p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        self.q = self._connect("qmp")
        self.qf = self.q.makefile("rw")
        self.qf.readline()
        self.qmp("qmp_capabilities")
        self.w = None
        if wire:
            self.w = self._connect("wire")
            threading.Thread(target=self._read, daemon=True).start()
            while not self.got("H", wait=0.2):          # it stays quiet until spoken to
                self.send("S")

    def _connect(self, name):
        for _ in range(200):
            s = socket.socket(socket.AF_UNIX)
            try:
                s.connect(f"{self.dir}/{name}")
                return s
            except OSError:
                s.close()
                if self.p.poll() is not None:
                    raise SystemExit(self.p.stderr.read().decode())
                time.sleep(0.05)
        raise SystemExit(f"no {name} socket")

    def qmp(self, cmd, **args):
        self.qf.write(json.dumps({"execute": cmd, "arguments": args}) + "\n")
        self.qf.flush()
        while True:
            r = json.loads(self.qf.readline())
            if "event" not in r:
                return r

    def _read(self):
        buf = b""
        while True:
            try:
                d = self.w.recv(65536)
            except OSError:
                return
            if not d:
                return
            buf += d
            while True:
                i = buf.find(b"\xb0\x17")
                if i < 0 or len(buf) < i + 6:
                    break
                n = int.from_bytes(buf[i + 3:i + 6], "little")
                if len(buf) < i + 6 + n:
                    break
                with self.lock:
                    self.frames.append((chr(buf[i + 2]), buf[i + 6:i + 6 + n]))
                buf = buf[i + 6 + n:]

    def send(self, kind, body=b""):
        self.w.sendall(b"\xb0\x17" + kind.encode() + len(body).to_bytes(3, "little") + body)

    def ask(self, id, who, req):
        self.send("R", struct.pack("<I", id) + who.encode() + b"\0" + (req if isinstance(req, bytes) else req.encode()))

    def got(self, kind, want=lambda j: True, wait=10):
        """The first JSON frame of a kind that matches."""
        end = time.time() + wait
        while time.time() < end:
            with self.lock:
                for k, b in self.frames:
                    if k == kind:
                        j = json.loads(b)
                        if want(j):
                            return j
            time.sleep(0.02)
        return None

    def type(self, text):
        for c in text:
            keys = [KEYS.get(c, c.lower())]
            if c.isupper():
                keys.insert(0, "shift")
            self.qmp("send-key", keys=[{"type": "qcode", "data": k} for k in keys], **{"hold-time": 20})
            time.sleep(0.045)

    def log(self):
        with open(f"{self.dir}/log", "rb") as f:
            return f.read().decode("latin1")

    def wait(self, text, secs=15):
        end = time.time() + secs
        while time.time() < end:
            if text in self.log():
                return True
            time.sleep(0.05)
        return False

    def shot(self, path):
        ppm = f"{self.dir}/s.ppm"
        self.qmp("screendump", filename=ppm)
        with open(ppm, "rb") as f:
            d = f.read()
        head, i = [], 0
        while len(head) < 4:
            j = i
            while d[j] not in b" \n\t":
                j += 1
            head.append(d[i:j])
            i = j + 1
        w, h = int(head[1]), int(head[2])
        raw = b"".join(b"\0" + d[i + y * w * 3:i + (y + 1) * w * 3] for y in range(h))
        chunk = lambda t, b: struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b))
        with open(path, "wb") as f:
            f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
                    chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))

    def screen(self):
        """What's on it, as text, read out of the machine's own memory."""
        h = self.got("H")
        with open(self.ram, "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
            c = m[h["cells"]:h["cells"] + h["cols"] * h["rows"] * 2]
        w = h["cols"] * 2
        return "\n".join("".join(chr(b) if 32 <= b < 127 else "~" if 0xA0 < b < 0xA7 else " " if b == 0xA0 else "#" for b in c[y:y + w:2]).rstrip()
                         for y in range(0, len(c), w))

    def close(self):
        self.p.kill()
        self.p.wait()
        shutil.rmtree(self.dir, ignore_errors=True)

    __enter__ = lambda s: s
    __exit__ = lambda s, *a: s.close()
