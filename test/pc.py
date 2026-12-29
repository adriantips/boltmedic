#!/usr/bin/env python3
"""A real PC, or QEMU doing its best to look like one, calls a ward on this machine: over a network card, with TLS and all.
    pc.py [bios] [CARD]"""
import json, os, shutil, socket, ssl, subprocess, sys, tempfile, threading, time, urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT + "/test")
import fakes
from vm import QEMU, VM

bios = "bios" in sys.argv
card = next((a for a in sys.argv[1:] if a not in ("bios", "-v")), "e1000e")
bad = 0


def check(what, ok, got=""):
    global bad
    bad += not ok
    print(("ok   " if ok else "FAIL ") + what, "" if ok else got, flush=True)


class PC(VM):
    def __init__(self, image, uefi=True, extra=(), qemu=QEMU, ram=512):
        self.dir, self.frames, self.lock = tempfile.mkdtemp(prefix="bm", dir="/tmp"), [], threading.Lock()
        cmd = [qemu, "-m", str(ram), "-display", "none", "-vga", "std", "-no-reboot", "-serial", f"file:{self.dir}/log",
               "-drive", f"file={image},format=raw,if=ide,snapshot=on", "-qmp", f"unix:{self.dir}/qmp,server,nowait", *extra]
        if uefi:                                        # OVMF=... or the one that comes with QEMU, unpacked into build/
            shutil.copy(f"{ROOT}/build/ovmf-vars.fd", f"{self.dir}/vars")
            cmd += ["-machine", "q35", "-drive", f"if=pflash,format=raw,readonly=on,file={ROOT}/build/ovmf.fd", "-drive", f"if=pflash,format=raw,file={self.dir}/vars"]
        self.p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        self.q = self._connect("qmp")
        self.qf = self.q.makefile("rw")
        self.qf.readline()
        self.qmp("qmp_capabilities")


def certificate(d):
    """A root of our own, and a ward it vouches for."""
    run = lambda *a: subprocess.run(["openssl", *a], check=True, capture_output=True, cwd=d)
    with open(f"{d}/x", "w") as f:
        f.write("basicConstraints=critical,CA:TRUE\n")
    with open(f"{d}/y", "w") as f:
        f.write("subjectAltName=DNS:ward.test\n")
    for n, name, ext, by in (("ca", "Test Root", "x", None), ("ward", "ward.test", "y", "ca")):
        run("ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", f"{n}.key")
        run("req", "-new", "-key", f"{n}.key", "-subj", f"/CN={name}", "-out", f"{n}.csr")
        run("x509", "-req", "-in", f"{n}.csr", "-days", "30", "-extfile", ext, "-out", f"{n}.pem",
            *(["-CA", f"{by}.pem", "-CAkey", f"{by}.key", "-CAcreateserial"] if by else ["-signkey", f"{n}.key"]))
    run("x509", "-in", "ca.pem", "-outform", "der", "-out", "ca.der")


calls = []


def front(d, port):
    """What Fly does in front of the real ward."""
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_3
    ctx.load_cert_chain(f"{d}/ward.pem", f"{d}/ward.key")
    s = socket.create_server(("127.0.0.1", port))

    def pipe(a, b):
        try:
            while (x := a.recv(65536)):
                b.sendall(x)
        except OSError:
            pass
        for c in (a, b):
            try:
                c.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def one(c):
        try:
            c = ctx.wrap_socket(c, server_side=True)
        except OSError as e:
            return print("tls:", e)
        calls.append(c)
        w = socket.create_connection(("127.0.0.1", 18080))
        threading.Thread(target=pipe, args=(w, c), daemon=True).start()
        pipe(c, w)
    while True:
        threading.Thread(target=one, args=(s.accept()[0],), daemon=True).start()


def ward(state, flags="", extra="", **more):
    """A ward, a surgeon, stand-ins for the rest, and an image that knows where they are."""
    certificate(state)
    subprocess.run([f"{ROOT}/build.sh", "pc"], check=True, stdout=subprocess.DEVNULL, env={
        **os.environ, "WARD_ROOT": f"{state}/ca.der", "WARD_EXTRA": extra, "WARD_FLAGS": '-DWARD_HOST="ward.test" -DWARD_PORT=18443 -DWARD_IP=0x0A000202 ' + flags})
    env = {**os.environ, "PORT": "18080", "THEATRE_PORT": "18081", "BELL": "http://127.0.0.1:18082/", "WARD": "http://127.0.0.1:18081", "PHARMACY": "0",
           "BELL_PORT": "18082", "MODEL_URL": "http://127.0.0.1:18083/v1", "GITHUB_URL": "http://127.0.0.1:18083", "REPO": "example/boltmedic", "STATE": state, "PAID": "1", **more}
    fakes.serve(18083)
    out = open(state + "/log", "w")
    ps = [subprocess.Popen([sys.executable, f"{ROOT}/{p}"], env=env, stdout=out, stderr=out) for p in ("brain/agent.py", "ward/gateway.py")]
    threading.Thread(target=front, args=(state, 18443), daemon=True).start()
    return ps


if __name__ == "__main__":
    state = tempfile.mkdtemp()
    ps = ward(state, FORGOTTEN="40")
    v = PC(f"{ROOT}/build/boltmedic-pc-test.img", not bios, ["-netdev", "user,id=n", "-device", f"{card},netdev=n"])
    try:
        check("it starts", v.wait("Try: kill santa", 90), v.log()[-1500:])
        check("the cable gets an address", v.wait("On the network through cable", 40), v.log()[-1500:])
        end = time.time() + 30
        while not calls and time.time() < end:
            time.sleep(0.1)
        time.sleep(3)
        v.type("status\n")
        check("the surgeon is on the line", v.wait("surgeon on the line", 10), v.log()[-1500:])
        for who in ("santa", "cocoa", "gifts"):
            v.type(f"kill {who}\n")
            check(f"{who}: a wrong fix fails, the right one goes in", v.wait(f"{who} is healed", 60) or v.wait(f"{who}: healed", 1), v.log()[-2500:])
        check("a PC's word is not enough for a pull request", not fakes.pulls)
        calls[-1].shutdown(socket.SHUT_RDWR)
        n = len(calls)
        end = time.time() + 40
        while len(calls) == n and time.time() < end:
            time.sleep(0.1)
        check("the line drops, and it calls again", len(calls) > n)
        time.sleep(3)
        v.type("kill lights\n")
        check("and the surgeon still helps", v.wait("lights is healed", 60) or v.wait("lights: healed", 1), v.log()[-2500:])
        time.sleep(50)
        n = len(calls)
        v.type("status\n")
        check("nothing happens for a while, so the ward hangs up", v.wait("surgeon on call", 5) and len(calls) == n, v.log()[-800:])
        v.type("kill sleigh\n")
        check("the next crash calls it back", (v.wait("sleigh is healed", 60) or v.wait("sleigh: healed", 1)) and len(calls) == n + 1, v.log()[-2500:])
        v.shot(f"{ROOT}/build/pc.png")
    finally:
        if bad or "-v" in sys.argv:
            print(v.log()[-6000:])
            with open(state + "/log") as f:
                print(f.read()[-4000:])
        v.close()
        for p in ps:
            p.terminate()
    print("all good" if not bad else f"{bad} failed")
    sys.exit(bool(bad))
