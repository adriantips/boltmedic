"""Turns a changed source file into a patch for the program that's already running.

Only functions whose machine code changed are linked in. Everything they call or
touch is pinned to the address it has in the running program, so the patched code
uses the same list of children the old code did.

  surgery.py old.c new.c running.elf out.rx
"""
import os, re, shutil, struct, subprocess, sys, tempfile, threading

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = 0x10000000           # patch k of a patient lives at BASE + k * SLOT
SLOT = 0x10000
DATA = 0x8000               # writable data starts here inside a slot
MOST = 48 * 1024
RUNTIME = "request setup"


class Refused(Exception):
    """The fix can't go in, and the message says why. The surgeon reads it."""


def tool(name):
    for n in (name, *(f"{name}-{v}" for v in range(24, 13, -1))):
        if shutil.which(n):
            return shutil.which(n)
    raise RuntimeError(f"{name} is not installed")


_few = threading.Semaphore(4)


def run(cmd, limit=20):
    """Compilers eat what strangers wrote, so they get little time, memory and disk, and no environment."""
    env = {"PATH": os.environ.get("PATH", ""), "LC_ALL": "C", "TMPDIR": tempfile.gettempdir()}
    box = "ulimit -t 15; ulimit -f 32768; ulimit -v 2000000 2>/dev/null; exec \"$@\""
    with _few:
        try:
            return subprocess.run(["sh", "-c", box, "sh", *cmd], capture_output=True, text=True, errors="replace", timeout=limit, env=env, stdin=subprocess.DEVNULL)
        except subprocess.TimeoutExpired:
            raise Refused("the compiler took too long")


def flags(which="PFLAGS"):
    r = subprocess.run(["bash", "-c", f'source "{ROOT}/patients/flags.sh"; printf "%s\\n" "${{{which}[@]}}"'], capture_output=True, text=True)
    return r.stdout.split()


def check_source(text):
    """Strangers write this. It gets one header and no way to read our files."""
    if len(text) > 32768:
        raise Refused("that's more than 32 KB of source")
    joined = re.sub(r"\\[ \t]*\r?\n", "", text.replace("??/", "\\"))
    # comments may hide between # and include, but a comment inside a string isn't one
    joined = re.sub(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|//[^\n]*|/\*.*?(?:\*/|\Z)', lambda m: " " if m[0][0] == "/" else m[0], joined, flags=re.S)
    for line in joined.splitlines():
        if re.search(r"(#|%:|\?\?=)\s*(include|include_next|import|embed)\b", line) and not re.fullmatch(r'\s*#\s*include\s*"bolt\.h"\s*', line):
            raise Refused('only #include "bolt.h" is allowed')
    if re.search(r"\b(__asm__|__asm|asm|_Pragma|__has_include|__has_embed)\b", joined) or re.search(r"(#|%:)\s*pragma", joined) or ".incbin" in joined:
        raise Refused("no assembly and no pragmas")


def compile_c(src, obj, checked=True):
    with open(src) as f:
        text = f.read()
    if checked:
        check_source(text)
    strict = ["-fno-gnu-inline-asm", "-nostdinc"] if checked else []
    r = run([tool("clang"), *flags(), *strict, "-MD", "-MF", obj + ".d", "-fno-color-diagnostics", "-ferror-limit=5", f"-I{ROOT}/patients", src, "-o", obj])
    if r.returncode:
        raise Refused("it doesn't compile:\n" + r.stderr.replace(os.path.dirname(src) + "/", "")[:1500])
    with open(obj + ".d") as f:                 # what did the compiler really open?
        opened = f.read().replace("\\\n", " ").split(":", 1)[1].split()
    if not {os.path.basename(p) for p in opened} <= {os.path.basename(src), "bolt.h"}:
        raise Refused("it reads files it shouldn't")
    o = Obj(obj)
    for n in [y["name"] for y in o.sym] + [s["name"] for s in o.sec]:
        if not re.fullmatch(r"[\w.$-]*", n, re.A):
            raise Refused("that's a strange name for something")


class Obj:
    """Just enough of an ELF reader."""
    def __init__(self, path):
        with open(path, "rb") as f:
            self.b = b = f.read()
        shoff, = struct.unpack_from("<Q", b, 40)
        shnum, stridx = struct.unpack_from("<HH", b, 60)
        raw = [struct.unpack_from("<IIQQQQIIQQ", b, shoff + i * 64) for i in range(shnum)]
        name = lambda tab, off: b[tab[4] + off:b.index(b"\0", tab[4] + off)].decode()
        self.sec = [dict(name=name(raw[stridx], s[0]), type=s[1], flags=s[2], addr=s[3], size=s[5], link=s[6], info=s[7],
                         data=b"" if s[1] == 8 else b[s[4]:s[4] + s[5]]) for s in raw]
        self.sym = []
        for i, s in enumerate(raw):
            if s[1] != 2:
                continue
            for o in range(s[4], s[4] + s[5], 24):
                n, info, _, shndx, val, size = struct.unpack_from("<IBBHQQ", b, o)
                self.sym.append(dict(name=name(raw[s[6]], n), type=info & 15, bind=info >> 4, sec=shndx, value=val, size=size))
        self.rel = {}
        for s in self.sec:
            if s["type"] == 4:
                self.rel[s["info"]] = [struct.unpack_from("<QQq", s["data"], o) for o in range(0, s["size"], 24)]

    def named(self, prefix):
        return {s["name"][len(prefix):]: i for i, s in enumerate(self.sec) if s["name"].startswith(prefix) and s["size"]}

    def shape(self, i):
        """A section's bytes with its relocations spelled out, so two builds can be compared."""
        rel = []
        for off, info, add in self.rel.get(i, []):
            y = self.sym[info >> 32]
            what = y["name"]
            if y["type"] == 3 or what.startswith(".L"):         # it points into a section
                s = self.sec[y["sec"]]
                what, at = s["name"], y["value"] + add
                if s["name"].startswith(".rodata"):
                    pc = 4 if (info & 0xffffffff) in (2, 4) else 0
                    what = s["data"][at + pc:].split(b"\0")[0] if s["flags"] & 0x20 else (at, self.shape(y["sec"]))
                    add = 0
            rel.append((off, info & 0xffffffff, what, add))
        return self.sec[i]["data"], sorted(rel, key=lambda r: r[0])


def globals_of(o):
    return {y["name"]: y["size"] for y in o.sym if y["type"] == 1 and y["sec"] and not y["name"].startswith(".")}


def cut(old_c, new_c, running, out, slot=0, checked=True):
    """Returns the names of the functions that changed."""
    with tempfile.TemporaryDirectory() as t:
        shutil.copy(old_c, f"{t}/old.c")
        shutil.copy(new_c, f"{t}/new.c")
        # same file name for both, or __FILE__ and friends would differ
        os.mkdir(f"{t}/a"); os.mkdir(f"{t}/b")
        os.rename(f"{t}/old.c", f"{t}/a/patient.c")
        os.rename(f"{t}/new.c", f"{t}/b/patient.c")
        compile_c(f"{t}/a/patient.c", f"{t}/a.o", checked=False)
        compile_c(f"{t}/b/patient.c", f"{t}/b.o", checked)
        a, b, live = Obj(f"{t}/a.o"), Obj(f"{t}/b.o"), Obj(running)

        addr = {}
        for y in live.sym:
            if y["name"] and y["sec"] and y["type"] in (0, 1, 2):
                addr[y["name"]] = (y["value"], y["size"])

        was, now = globals_of(a), globals_of(b)
        for n, size in was.items():
            if n not in now:
                raise Refused(f"the variable {n} is gone, but the running program still has it")
            if now[n] != size:
                raise Refused(f"{n} changed size from {size} to {now[n]} bytes. The running program's data can't change shape: "
                              "keep every global and struct as it is and fix the code instead")
        for n in was:
            for kind in (".data.", ".rodata."):
                i, j = a.named(kind).get(n), b.named(kind).get(n)
                if (i is None) != (j is None) or (i is not None and a.shape(i) != b.shape(j)):
                    raise Refused(f"{n} starts with a different value now, but the running program already has it")

        fa, fb = a.named(".text."), b.named(".text.")
        changed = [n for n in fb if n in fa and a.shape(fa[n]) != b.shape(fb[n])]
        added = [n for n in fb if n not in fa]
        if not changed:
            raise Refused("nothing changed: every function compiles to the same code as before")
        for n in changed:
            if n not in addr or addr[n][1] < 5:
                raise Refused(f"{n} is too small to patch")
        if len(changed) > 16:
            raise Refused("that changes more than 16 functions. Make a smaller fix")

        base = BASE + slot * SLOT
        take = changed + added
        keep = [n for n in fb if n not in take]
        fresh = [n for n in now if n not in was]
        consts = [n for n in b.named(".rodata.") if n not in was]       # strings, switch tables, local constants
        ld = ["SECTIONS {", f"  . = {base:#x};", "  .rx : { *(.text " + " ".join(f".text.{n}" for n in take) + ")",
              "         *(" + " ".join(f'".rodata.{n}"' for n in consts) + ") }" if consts else "  }",
              f"  . = {base + DATA:#x};",
              "  .rw : { " + (f"*({' '.join(f'.data.{n} .bss.{n}' for n in fresh)})" if fresh else "") + " }"]
        for n in keep:
            ld.append(f"  .keep.{n} {addr[n][0]:#x} (NOLOAD) : {{ *(.text.{n}) }}")
        for n in was:
            if n not in addr:
                raise Refused(f"{n} isn't in the running program")
            ld.append(f"  .keep.{n} {addr[n][0]:#x} (NOLOAD) : {{ *(.data.{n} .bss.{n} .rodata.{n}) }}")
        ld.append("  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.debug*) *(.llvm*) }\n}")
        for y in b.sym:
            if y["sec"] == 0 and y["name"]:
                if y["name"] not in addr:
                    raise Refused(f"there's no {y['name']}() here. Use only what bolt.h declares")
                ld.append(f"{y['name']} = {addr[y['name']][0]:#x};")
        with open(f"{t}/rx.ld", "w") as f:
            f.write("\n".join(ld) + "\n")
        r = run([tool("ld.lld"), "-m", "elf_x86_64", "--no-check-sections", "-z", "separate-code", "--build-id=none",
                 "-e", "0", "-T", f"{t}/rx.ld", "-o", f"{t}/rx.elf", f"{t}/b.o"])
        if r.returncode:
            raise Refused("it doesn't link: " + r.stderr[:600])

        x = Obj(f"{t}/rx.elf")
        sec = {s["name"]: s for s in x.sec}
        for n, s in sec.items():
            if s["flags"] & 2 and s["size"] and n not in (".rx", ".rw") and not n.startswith(".keep."):
                raise Refused(f"the fix needs a section I can't place: {n}")
        code, rw = sec[".rx"]["data"], sec.get(".rw")
        data = b"" if not rw or not rw["size"] else (rw["data"] or bytes(rw["size"]))
        if len(code) > DATA or DATA + len(data) > MOST:
            raise Refused("the fix is too big")
        to = {y["name"]: y["value"] for y in x.sym if y["type"] == 2}
        body = code + (bytes(DATA - len(code)) + data if data else b"")
        with open(out, "wb") as f:
            f.write(b"RX01" + struct.pack("<QIIII", base, len(code), DATA if data else 0, len(data), len(changed)))
            for n in changed:
                f.write(struct.pack("<QQ", addr[n][0], to[n]))
            f.write(body)
        return changed


def build(src, out, checked=True):
    """A whole patient, from C to an ELF the medic can admit."""
    with tempfile.TemporaryDirectory() as t:
        shutil.copy(src, f"{t}/patient.c")
        compile_c(f"{t}/patient.c", f"{t}/p.o", checked)
        r = run([tool("clang"), *flags("RTFLAGS"), f"-I{ROOT}/patients", f"{ROOT}/patients/rt.c", "-o", f"{t}/rt.o"])
        if r.returncode:
            raise RuntimeError(r.stderr)
        r = run([tool("ld.lld"), "-m", "elf_x86_64", "-T", f"{ROOT}/patients/patient.ld", "-o", f"{t}/p.elf", f"{t}/rt.o", f"{t}/p.o"])
        if r.returncode:
            m = re.findall(r"error: (.*)", r.stderr)
            raise Refused("it doesn't link: " + "; ".join(m)[:600])
        shutil.copy(f"{t}/p.elf", out)


if __name__ == "__main__":
    try:
        print("changed:", ", ".join(cut(*sys.argv[1:5], checked=False)))
    except Refused as e:
        sys.exit(f"refused: {e}")
