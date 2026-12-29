#!/usr/bin/env python3
"""The ward. Gives every visitor a BoltMedic of their own, shows its screen in the
browser, compiles fixes, and answers the surgeon's questions.

Holds no keys and starts no connections to the internet. The surgeon works in
another Sprite and calls in on the theatre port.
"""
import base64, collections, hashlib, json, mmap, os, queue, re, secrets, shutil, signal, socket, struct, subprocess, sys
import tempfile, threading, time, traceback, urllib.request, zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pc, surgery

ROOT = surgery.ROOT
PORT = int(os.environ.get("PORT", "8080"))
THEATRE_PORT = int(os.environ.get("THEATRE_PORT", "8081"))
THEATRE_HOST = os.environ.get("THEATRE_HOST", "127.0.0.1")   # 0.0.0.0 on a Sprite, where only a grant gets you in
BELL = os.environ.get("BELL", "")               # the surgeon's doorbell, e.g. http://bell--brain.sprite.internal/
MACHINES = int(os.environ.get("MACHINES", "6"))
EACH = 2                                        # machines per visitor
PCS = int(os.environ.get("PCS", "12"))          # real ones, they cost nearly nothing
PHARMACY = os.environ.get("PHARMACY", "1") != "0"
QEMU = os.environ.get("QEMU") or shutil.which("qemu-system-x86_64") or "qemu-system-x86_64"
RAM = 64
BUILTIN = ("santa", "cocoa", "sleigh", "elves", "cards", "lights", "gifts", "letters")
AWAY = 45                                       # seconds without a viewer before a machine is switched off
OLDEST = 40 * 60                                # and nobody keeps one forever while others wait
FORGOTTEN = int(os.environ.get("FORGOTTEN", "900"))     # an open tab nobody touches doesn't get to keep two Sprites awake

DAY, MONTH = float(os.environ.get("DAY_DOLLARS", "0.40")), float(os.environ.get("MONTH_DOLLARS", "4.00"))
METER = os.path.join(os.environ["STATE"], "meter.json") if os.environ.get("STATE") else ""
CPU_HOUR, GIB_HOUR, AWAKE_GIB = 0.0385, 0.021875, 1.6     # Fly's prices, and what both Sprites use while somebody's here

machines, lock = {}, threading.RLock()
wake = threading.Condition(lock)                # something for the surgeon
surgeon_open = False


def read(path, mode="r"):
    with open(path, mode) as f:
        return f.read()


class Machine:
    real = False                                # one of ours, in QEMU

    def __init__(self, owner):
        self.blank(owner)
        self.power_on()

    def blank(self, owner):
        self.owner = owner
        self.id = secrets.token_urlsafe(9)
        self.born = self.used = time.time()
        self.dir = tempfile.mkdtemp(prefix="bm", dir="/dev/shm" if os.path.isdir("/dev/shm") else "/tmp")
        self.viewers, self.dead = set(), False
        self.hello = threading.Event()
        self.waiting, self.next_id = {}, 1      # request id -> queue
        self.memory, self.admitted = queue.Queue(), queue.Queue()
        self.cases = {}                         # every chart so far, the closed ones too
        self.source = {p: read(f"{ROOT}/patients/{p}.c") for p in BUILTIN}
        self.original = dict(self.source)
        self.elf = {p: f"{ROOT}/build/p/{p}.elf" for p in BUILTIN}
        self.patches, self.healed = collections.Counter(), {}
        self.send_lock, self.op = threading.Lock(), threading.Lock()
        self.cells = b""
        self.linked = None

    def power_on(self):
        ram = f"{self.dir}/ram"
        cmd = [QEMU, "-accel", "kvm", "-accel", "tcg,tb-size=32", "-object", f"memory-backend-file,id=ram,size={RAM}M,mem-path={ram},share=on",
               "-machine", "memory-backend=ram", "-m", str(RAM), "-display", "none", "-vga", "std", "-net", "none", "-no-reboot",
               "-drive", f"file={ROOT}/build/boltmedic.img,format=raw,if=ide,snapshot=on", "-serial", "null",
               "-serial", f"unix:{self.dir}/wire,server,nowait", "-monitor", "none"]
        if sys.platform.startswith("linux"):
            cmd += ["-sandbox", "on,obsolete=deny,elevateprivileges=deny,spawn=deny,resourcecontrol=deny"]
        self.p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.w = self._wire()
        threading.Thread(target=self._listen, daemon=True).start()
        threading.Thread(target=self._watch, daemon=True).start()

    def _wire(self):
        for _ in range(300):
            s = socket.socket(socket.AF_UNIX)
            try:
                s.connect(f"{self.dir}/wire")
                return s
            except OSError:
                s.close()
                if self.p.poll() is not None:
                    raise RuntimeError("the machine didn't start")
                time.sleep(0.02)
        raise RuntimeError("the machine doesn't answer")

    def send(self, kind, body=b""):
        try:
            with self.send_lock:
                self.w.sendall(b"\xb0\x17" + kind.encode() + len(body).to_bytes(3, "little") + body)
        except OSError:
            pass

    def _listen(self):
        buf = b""
        while not self.dead:
            try:
                d = self.w.recv(65536)
            except OSError:
                d = b""
            if not d:
                break
            buf += d
            while True:
                i = buf.find(b"\xb0\x17")
                if i < 0 or len(buf) < i + 6:
                    break
                n = int.from_bytes(buf[i + 3:i + 6], "little")
                if len(buf) < i + 6 + n:
                    break
                kind, body, buf = chr(buf[i + 2]), buf[i + 6:i + 6 + n], buf[i + 6 + n:]
                try:
                    self._frame(kind, json.loads(body))
                except Exception:
                    traceback.print_exc()
        self.close()

    def _frame(self, kind, j):
        if kind == "H":
            self.info = j
            self.hello.set()
        elif kind == "L":
            q = self.waiting.pop(j["id"], None)
            if q:
                q.put(j)
        elif kind == "C":
            j["seen"] = False
            j["tries"] = 0
            j["open"] = True
            j["verdicts"] = queue.Queue()
            with wake:
                self.cases[j["case"]] = j
                wake.notify_all()
        elif kind == "V":
            c = self.cases.get(j["case"])
            if j["ok"]:
                who = c and c["patient"]
                if who:
                    self.patches[who] += 1
                    self.healed[who] = (time.time(), j)
                    if j["source"] == 1:
                        self.source[who] = c["trying"]
                    else:                               # the pharmacy got there first
                        self.source[who] = read(f"{ROOT}/patients/rx/{who}.c")
            if c:
                c["open"] = c["open"] and not j["ok"]
                c["verdicts"].put(j)
        elif kind == "X":
            if j["case"] in self.cases:
                self.cases[j["case"]]["open"] = False
        elif kind == "M":
            self.memory.put(j)
        elif kind == "A":
            self.admitted.put(j)

    def _watch(self):
        """Reads the screen out of the machine's memory, and sends what changed."""
        while not self.hello.wait(0.1):
            if self.dead:
                return
            self.send("S", b"\1")                       # hello, and no need to draw on a monitor
        self.link()
        h = self.info
        size = h["cols"] * h["rows"] * 2
        with open(f"{self.dir}/ram", "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
            self.look = base64.b64encode(m[h["font"]:h["font"] + 4096] + m[h["palette"]:h["palette"] + 64]).decode()
            while not self.dead:
                now = m[h["cells"]:h["cells"] + size]
                if now != self.cells:
                    with lock:
                        old, self.cells = self.cells, now
                        msg = "d" + pack(diff(old, now)) if old else "f" + pack(now)
                        for q in list(self.viewers):
                            if q.qsize() > 60:          # a slow line gets whole pictures, less often
                                while not q.empty():
                                    q.get_nowait()
                                q.put("f" + pack(now))
                            else:
                                q.put(msg)
                time.sleep(0.04 if self.viewers else 0.25)

    def link(self):
        if not self.hello.is_set():
            return
        state = 1 if surgeon_near() else 0
        if state and not PHARMACY:
            state = 2
        if state != self.linked:
            self.linked = state
            self.send("B", bytes([state]))

    def ask(self, who, req, wait=100):
        q = queue.Queue()
        with lock:
            id, self.next_id = self.next_id, self.next_id + 1
        self.waiting[id] = q
        self.used = time.time()
        self.send("R", struct.pack("<I", id) + who.encode() + b"\0" + req)
        try:
            return q.get(timeout=wait)
        except queue.Empty:
            self.waiting.pop(id, None)
            return {"status": 504, "reply": "No answer."}

    def say(self, text, colour=5):
        for line in text.splitlines()[:4]:
            self.send("T", bytes([colour]) + line[:240].encode("ascii", "replace"))

    def close(self):
        with lock:
            if self.dead:
                return
            self.dead = True
            machines.pop(self.id, None)
            for q in self.viewers:
                q.put(None)
            for q in self.waiting.values():             # nobody gets left on hold
                q.put({"status": 503, "reply": "The machine was switched off."})
        self.power_off()
        shutil.rmtree(self.dir, ignore_errors=True)

    def power_off(self):
        self.p.kill()
        self.p.wait()
        try:
            self.w.close()
        except OSError:
            pass

    def broken(self):
        return self.p.poll() is not None


class PC(Machine):
    """A real one, somewhere. It runs its programs itself, we only sew. What it says about itself
    can't be trusted, so nothing it does ends up in a pull request or in the surgeon's notes."""
    real = True
    sewn = collections.OrderedDict()            # PC -> what we sewed on, for when the line drops

    def __init__(self, owner, sock, stream):
        self.blank(owner)
        self.sock, self.stream, self.lost, self.name, self.code = sock, stream, set(), None, 1001
        self.elf = {p: f"{pc.HERE}/{p}.elf" for p in BUILTIN}

    def frame(self, op, body):
        n = len(body)
        head = bytes([0x80 | op, n]) if n < 126 else bytes([0x80 | op, 126]) + n.to_bytes(2, "big") if n < 65536 else bytes([0x80 | op, 127]) + n.to_bytes(8, "big")
        try:
            with self.send_lock:
                self.sock.sendall(head + body)
        except OSError:
            pass

    def send(self, kind, body=b""):
        self.frame(2, b"\xb0\x17" + kind.encode() + len(body).to_bytes(3, "little") + body)

    def talk(self):
        buf = b""
        self.send("S", b"\0")
        while not self.dead:
            a, b = self.stream.read(2)
            n = b & 127
            if n > 125:
                n = int.from_bytes(self.stream.read(2 if n == 126 else 8), "big")
            if not b & 128 or n > 65536 or len(buf) > 1 << 17:
                return
            mask, body = self.stream.read(4), self.stream.read(n)
            if len(body) < n:
                return
            body = (int.from_bytes(body, "big") ^ int.from_bytes((mask * (n // 4 + 1))[:n], "big")).to_bytes(n, "big")
            op = a & 15
            if op == 8:
                return
            if op == 9:
                self.frame(10, body)
            if op > 2:
                continue
            buf += body                                 # it's a stream, so who cares about the frames
            while len(buf) >= 6:
                n = int.from_bytes(buf[3:6], "little")
                if buf[:2] != b"\xb0\x17" or n > 48 * 1024:
                    return
                if len(buf) < 6 + n:
                    break
                kind, body, buf = chr(buf[2]), buf[6:6 + n], buf[6 + n:]
                self._frame(kind, json.loads(body))

    def _frame(self, kind, j):
        if kind == "H" and not self.hello.is_set():
            if j["build"] != pc.build():
                self.say("This BoltMedic is from another build than the ward, so the surgeon can't help it. There's a newer one on GitHub.", 6)
                self.code = 4001
                return self.close()
            self.name = str(j["pc"])[:32]
            with lock:
                for m in list(machines.values()):
                    if m.real and m is not self and m.name == self.name:
                        m.close()                       # the line it lost a moment ago
                mine = self.sewn.get(self.name, {})
            for who, how in j["fixes"].items():
                if not how or who not in BUILTIN:
                    continue
                self.patches[who] = len(how)
                if how[-1] == "2":
                    self.source[who] = read(f"{ROOT}/patients/rx/{who}.c")
                elif mine.get(who, (0, ""))[0] == len(how):
                    self.source[who] = mine[who][1]
                else:
                    self.lost.add(who)
            super()._frame(kind, j)
            self.link()
        elif not self.hello.is_set() or len(self.cases) > 200:
            return
        elif kind == "C":
            who = j["patient"]
            if who not in BUILTIN or type(j["case"]) is not int:
                return
            self.used = time.time()
            if who in self.lost:
                self.say(f"  the ward forgot what it did to {who}, so it won't sew on top of that")
                return self.send("G", struct.pack("<I", j["case"]))
            j["remote"], j["builtin"] = True, True
            super()._frame(kind, j)
        elif kind in "VXM":
            super()._frame(kind, j)
            who = (self.cases.get(j["case"]) or {}).get("patient")
            if kind == "V" and j["ok"] and who:
                self.lost.discard(who)
                with lock:
                    self.sewn.setdefault(self.name, {})[who] = (self.patches[who], self.source[who])
                    self.sewn.move_to_end(self.name)
                    while len(self.sewn) > 200:
                        self.sewn.popitem(last=False)

    def power_off(self):
        self.frame(8, (4000 if time.time() - self.used > FORGOTTEN else self.code).to_bytes(2, "big"))
        try:
            self.sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass

    def broken(self):
        return False


def pack(b):
    return base64.b64encode(zlib.compress(b, 6)).decode()


def diff(a, b):
    """Where the screen changed: cell number, count, cells."""
    out, n, i = bytearray(), len(b) // 2, 0
    x, y = memoryview(a).cast("H"), memoryview(b).cast("H")
    while i < n:
        if x[i] == y[i]:
            i += 1
            continue
        j = last = i
        while j < n and j - last < 4:
            if x[j] != y[j]:
                last = j
            j += 1
        out += struct.pack("<HH", i, last + 1 - i) + b[i * 2:(last + 1) * 2]
        i = last + 1
    return bytes(out)


# ---- the surgeon
def surgeon_near():
    return surgeon_open


def bell():
    """While somebody's here, holds a line open to the surgeon's Sprite. That wakes it,
    keeps it awake, and tells us every few seconds whether it's taking patients."""
    global surgeon_open
    while True:
        time.sleep(0.3)
        if not machines:
            continue
        try:
            with urllib.request.urlopen(urllib.request.Request(BELL, data=b"{}", method="POST"), timeout=30) as r:
                while machines:
                    line = r.readline()
                    if not line:
                        break
                    surgeon_open = bool(json.loads(line).get("open"))
                    for m in list(machines.values()):
                        m.link()
        except Exception as e:
            print("bell:", e, flush=True)
            time.sleep(5)
        surgeon_open = False
        for m in list(machines.values()):
            m.link()


class Meter:
    """The free credit is $5 a month and going over it bills the whole month, so there's a fuse."""
    def __init__(self):
        try:
            self.days = json.loads(read(METER))
        except (OSError, ValueError):
            self.days = {}

    def cpu(self):
        try:
            t = read("/proc/stat").split("\n", 1)[0].split()[1:]
            return (sum(map(int, t[:3])) + sum(map(int, t[5:7]))) / os.sysconf("SC_CLK_TCK")
        except OSError:
            return 0

    def blown(self):
        today = time.time() // 86400
        return self.days.get(str(int(today)), 0) >= DAY or sum(d for k, d in self.days.items() if int(k) > today - 31) >= MONTH

    def run(self):
        was, then = self.cpu(), time.time()
        while True:
            time.sleep(10)
            now, cpu, k = time.time(), self.cpu(), str(int(time.time() // 86400))
            spent = max(0, cpu - was) * CPU_HOUR / 3600 + min(now - then, 15) * AWAKE_GIB * GIB_HOUR / 3600     # asleep is free
            was, then = cpu, now
            self.days[k] = self.days.get(k, 0) + spent
            if METER:
                with open(METER + ".new", "w") as f:
                    json.dump(self.days, f)
                os.replace(METER + ".new", METER)
            if self.blown():
                with lock:
                    left = list(machines.values())
                for m in left:
                    m.close()


meter = Meter()


def janitor():
    while True:
        time.sleep(5)
        now = time.time()
        with lock:
            crowded = sum(not m.real for m in machines.values()) >= MACHINES
            old = [m for m in machines.values() if (not m.real and not m.viewers and not m.waiting and now - m.used > AWAY) or now - m.used > FORGOTTEN or (crowded and not m.real and now - m.born > OLDEST)
                   or m.broken()]
        for m in old:
            m.close()


def lines_for(m, chart):
    """Adds file and line to a backtrace, where the running code still matches the source."""
    who = chart["patient"]
    tool = next((shutil.which(n) for n in ("llvm-symbolizer", *(f"llvm-symbolizer-{v}" for v in range(24, 13, -1))) if shutil.which(n)), None)
    out = []
    for i, f in enumerate(chart["frames"]):
        at = int(f["at"], 16) - (1 if i else 0)
        text = f["in"].split("+")[0]
        if tool and at < surgery.BASE and not m.patches[who]:
            r = subprocess.run([tool, "--obj=" + m.elf[who], hex(at)], capture_output=True, text=True, timeout=10).stdout.splitlines()
            if len(r) > 1 and r[1].count(":") >= 2 and r[1].split(":")[-2] not in ("0", "?"):
                text += f"  {os.path.basename(r[1].rsplit(':', 1)[0])}"
        out.append(text)
    return out


def try_fix(m, c, label, source):
    who = c["patient"]
    with m.op, tempfile.TemporaryDirectory() as t:
        if not c["open"]:
            return {"ok": False, "stage": "closed", "why": "that case is closed"}
        with open(f"{t}/old.c", "w") as f:
            f.write(m.original[who])                    # patches are always against what was loaded
        with open(f"{t}/new.c", "w") as f:
            f.write(source)
        try:
            changed = surgery.cut(f"{t}/old.c", f"{t}/new.c", m.elf[who], f"{t}/rx", slot=m.patches[who])
        except surgery.Refused as e:
            c["tries"] += 1
            m.say(f"  no: {str(e).splitlines()[0]}")
            return {"ok": False, "stage": "compile", "why": str(e)}
        while not c["verdicts"].empty():
            c["verdicts"].get_nowait()
        c["trying"] = source
        c["tries"] += 1
        label = re.sub(r"[^ -~]", " ", label)[:60]
        for _ in range(100):
            m.send("P", struct.pack("<I", c["case"]) + label.encode() + b"\0" + read(f"{t}/rx", "rb"))
            try:
                v = c["verdicts"].get(timeout=60)
            except queue.Empty:
                v = {"ok": False, "stage": "time", "why": "the trials took too long"}
            if v.get("why") != "the table is taken":        # by the pharmacy
                break
            time.sleep(0.2)
        v["changed_functions"] = changed
        return v


class Quiet(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    timeout = 120
    log_message = lambda *a: None

    def body(self, most=65536):
        n = int(self.headers.get("Content-Length") or 0)
        if n > most:
            self.close_connection = True
            raise ValueError("too big")
        return self.rfile.read(n)

    def out(self, code, body=b"", kind="application/json", **more):
        if isinstance(body, (dict, list)):
            body = json.dumps(body).encode()
        elif isinstance(body, str):
            body = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        for k, v in more.items():
            self.send_header(k.replace("_", "-"), v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def handle_one_request(self):
        try:
            super().handle_one_request()
        except (ConnectionError, TimeoutError):
            self.close_connection = True


class Theatre(Quiet):
    """Only the surgeon can reach this port."""
    def do_POST(self):
        try:
            j = json.loads(self.body(262144) or b"{}")
            if self.path == "/next":
                return self.next(min(float(j.get("wait", 20)), 50))
            m = machines.get(j.get("machine", ""))
            c = m.cases.get(j.get("case")) if m else None
            if not c or not (c["open"] or self.path == "/say"):      # the pull request comes after the healing
                return self.out(410, {"ok": False, "stage": "closed", "why": "that case is closed"})
            if self.path == "/try":
                return self.out(200, try_fix(m, c, str(j["label"]), str(j["source"])))
            if self.path == "/memory":
                with m.op:
                    m.send("M", struct.pack("<IQI", c["case"], int(j["at"]) & (1 << 64) - 1, min(int(j.get("length", 64)), 256)))
                    return self.out(200, m.memory.get(timeout=10))
            if self.path == "/disassemble":
                r = subprocess.run([surgery.tool("llvm-objdump"), "-d", "--no-show-raw-insn", "-M", "intel",
                                    "--disassemble-symbols=" + re.sub(r"\W", "", str(j["function"])), m.elf[c["patient"]]],
                                   capture_output=True, text=True, timeout=10)
                return self.out(200, {"code": r.stdout[-6000:]})
            if self.path == "/say":
                m.say(str(j["text"]), 9 if j.get("link") else 5)
                return self.out(200, {})
            if self.path == "/giveup":
                m.send("G", struct.pack("<I", c["case"]))
                return self.out(200, {})
            self.out(404, {})
        except (KeyError, ValueError, TypeError, queue.Empty, subprocess.SubprocessError) as e:
            self.out(400, {"ok": False, "why": f"bad call: {e!r}"})

    def next(self, wait):
        end = time.time() + wait
        with wake:
            while True:
                m, c = next(((m, c) for m in machines.values() for c in m.cases.values() if c["open"] and not c["seen"]), (0, 0))
                if c:
                    c["seen"] = True
                else:
                    left = end - time.time()
                    if left <= 0:
                        return self.out(204)
                    wake.wait(left)
                    continue
                break
        chart = {k: v for k, v in c.items() if k not in ("seen", "tries", "trying", "open", "verdicts")}
        chart["frames"] = lines_for(m, c)
        self.out(200, {"machine": m.id, "chart": chart, "source": m.source[c["patient"]], "header": read(f"{ROOT}/patients/bolt.h")})


class Web(Quiet):
    def machine(self):
        m = machines.get(self.path.split("/")[2] if self.path.count("/") > 1 else "")
        if not m or m.real:                             # somebody's own PC isn't for the web
            self.out(404, {"error": "That machine is off."})
            return None
        return m

    def do_GET(self):
        path = self.path.split("?")[0]
        if path == "/":
            return self.out(200, read(f"{ROOT}/ward/index.html", "rb"), "text/html; charset=utf-8", Cache_Control="no-store",
                            Content_Security_Policy="default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
                                                    "connect-src 'self'; frame-ancestors 'none'", X_Content_Type_Options="nosniff")
        if path == "/health":
            return self.out(200, {"machines": len(machines), "surgeon": surgeon_near()})
        if path == "/line":
            return self.line()
        if path.startswith("/screen/"):
            m = self.machine()
            return m and self.stream(m)
        self.out(404, {"error": "Nothing here."})

    def line(self):
        """A real PC calls. From here on it's a WebSocket with the wire in it."""
        key = self.headers.get("Sec-WebSocket-Key", "")
        if "websocket" not in self.headers.get("Upgrade", "").lower() or len(key) != 24 or self.headers.get("Origin"):
            return self.out(426, {"error": "This one is for BoltMedic itself."})
        if meter.blown():
            return self.out(503, {"error": "The ward lives on free credit and today's is used up. Back after midnight UTC."})
        with lock:
            real = [m for m in machines.values() if m.real]
            if len(real) >= PCS or self.visitor() and sum(m.owner == self.visitor() for m in real) > EACH:
                return self.out(503, {"error": "The ward is full. Trying again in two minutes."})
            m = PC(self.visitor(), self.connection, self.rfile)
            machines[m.id] = m
        self.close_connection = True
        self.send_response(101)
        for k, v in (("Upgrade", "websocket"), ("Connection", "Upgrade"),
                     ("Sec-WebSocket-Accept", base64.b64encode(hashlib.sha1(key.encode() + b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest()).decode())):
            self.send_header(k, v)
        self.end_headers()
        try:
            m.talk()
        except (OSError, ValueError, KeyError, TypeError, AttributeError):      # hung up, or talks nonsense
            pass
        finally:
            m.close()

    def visitor(self):
        return self.headers.get("Fly-Client-IP") or (self.headers.get("X-Forwarded-For") or "").split(",")[0].strip()

    def stream(self, m):
        if not m.hello.wait(15) or m.dead:
            return self.out(503, {"error": "The machine didn't start."})
        while not hasattr(m, "look") or not m.cells:
            time.sleep(0.02)
        q = queue.Queue()
        with lock:
            m.viewers.add(q)
            q.put("f" + pack(m.cells))
        self.send_response(200)
        for k, v in (("Content-Type", "text/event-stream"), ("Cache-Control", "no-store"), ("X-Accel-Buffering", "no"), ("Connection", "close")):
            self.send_header(k, v)
        self.end_headers()
        self.close_connection = True
        try:
            self.wfile.write(f"data: h{json.dumps({'cols': m.info['cols'], 'rows': m.info['rows'], 'look': m.look})}\n\n".encode())
            while True:
                try:
                    msg = q.get(timeout=15)
                except queue.Empty:
                    msg = ""                            # still here?
                if msg is None:
                    self.wfile.write(b"data: x\n\n")
                    return
                self.wfile.write(f"data: {msg}\n\n".encode() if msg else b":\n\n")
                self.wfile.flush()
        except OSError:
            pass
        finally:
            with lock:
                m.viewers.discard(q)
                m.used = time.time()

    def do_POST(self):
        try:
            if self.path == "/start":
                return self.start()
            m = self.machine()
            if not m:
                return
            what = self.path.split("/")
            m.used = time.time()
            if what[1] == "keys":
                m.send("K", self.body(512))
                return self.out(204)
            if what[1] == "ask" and len(what) == 4:             # curl .../ask/MACHINE/santa -d "COUNT"
                who, began, more = re.sub(r"\W", "", what[3])[:15], time.time(), {}
                r = m.ask(who, self.body(1000))
                at, v = m.healed.get(who, (0, None))
                if at > began:
                    more["X_BoltMedic"] = f"crashed, healed by the {'surgeon' if v['source'] == 1 else 'pharmacy'} in {v['ms'] / 1000:.1f} s, fix {v['fix']}"
                return self.out(r["status"], r["reply"] + "\n", "text/plain; charset=utf-8", **more)
            if what[1] == "admit":
                return self.admit(m)
            self.out(404, {"error": "Nothing here."})
        except ValueError as e:
            self.out(400, {"error": str(e)})

    def start(self):
        self.body()
        if meter.blown():
            return self.out(503, {"error": "BoltMedic lives on free credit, and today's is used up. It's back after midnight UTC. Until then: github.com/adriantips/boltmedic"})
        who = self.visitor()
        with lock:
            ours = [m for m in machines.values() if not m.real]
            mine = [m for m in ours if who and m.owner == who]
            if len(mine) >= EACH:
                idle = [m for m in mine if not m.viewers]
                if not idle:
                    return self.out(200, {"machine": mine[-1].id, "watching": False})
                idle[0].close()
            if len(ours) >= MACHINES:                           # full: watch somebody else's
                m = max(ours, key=lambda m: len(m.viewers))
                return self.out(200, {"machine": m.id, "watching": True})
            try:
                m = Machine(who)
            except RuntimeError as e:
                return self.out(503, {"error": str(e)})
            machines[m.id] = m
        self.out(200, {"machine": m.id, "watching": False})

    def admit(self, m):
        j = json.loads(self.body())
        name = re.sub(r"[^a-z0-9]", "", str(j.get("name", "")).lower())[:12] or "guest"
        if name in BUILTIN:
            return self.out(400, {"error": f"{name} is taken."})
        source = str(j.get("source", ""))
        with m.op:
            src = f"{m.dir}/{name}.c"
            with open(src, "w") as f:
                f.write(source)
            try:
                surgery.build(src, f"{m.dir}/{name}.elf")
            except surgery.Refused as e:
                return self.out(400, {"error": str(e)})
            slim = f"{m.dir}/{name}.bin"
            surgery.run([surgery.tool("llvm-objcopy"), "--strip-debug", f"{m.dir}/{name}.elf", slim])
            while not m.admitted.empty():
                m.admitted.get_nowait()
            m.source[name] = m.original[name] = source
            m.elf[name] = f"{m.dir}/{name}.elf"
            m.patches[name] = 0
            m.send("A", name.encode() + b"\0" + read(slim, "rb"))
            try:
                ok = m.admitted.get(timeout=10)["ok"]
            except queue.Empty:
                ok = False
        self.out(200 if ok else 400, {"name": name} if ok else {"error": "It died in setup(), or the bed isn't free yet."})


class Server(ThreadingHTTPServer):
    daemon_threads = True
    request_queue_size = 64


def main():
    signal.signal(signal.SIGTERM, lambda *a: sys.exit(0))
    if METER:
        os.makedirs(os.path.dirname(METER), exist_ok=True)
    threading.Thread(target=janitor, daemon=True).start()
    threading.Thread(target=meter.run, daemon=True).start()
    if BELL:
        threading.Thread(target=bell, daemon=True).start()
    threading.Thread(target=Server((THEATRE_HOST, THEATRE_PORT), Theatre).serve_forever, daemon=True).start()
    print(f"ward on :{PORT}, theatre on {THEATRE_HOST}:{THEATRE_PORT}", flush=True)
    try:
        Server(("", PORT), Web).serve_forever()
    finally:
        for m in list(machines.values()):
            m.close()


if __name__ == "__main__":
    main()
