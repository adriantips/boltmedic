#!/usr/bin/env python3
"""The medic alone in QEMU: hostile programs, overlapping crashes, a thousand deaths each."""
import os, struct, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [ROOT + "/test", ROOT + "/ward"]
import surgery
from vm import VM

T, bad, n = f"{ROOT}/build/test", 0, 100
os.makedirs(T, exist_ok=True)


def check(what, ok, got=""):
    global bad
    bad += not ok
    print(("ok   " if ok else "FAIL ") + what, "" if ok else got, flush=True)


def ask(v, who, req, wait=15):
    global n
    n += 1
    me = n
    v.ask(me, who, req)
    return lambda: v.got("L", lambda j: j["id"] == me, wait)


def admit(v, name):
    surgery.build(f"{ROOT}/test/{name}.c", f"{T}/{name}.elf", checked=False)
    with open(f"{T}/{name}.elf", "rb") as f:
        v.send("A", name.encode() + b"\0" + f.read())
    return v.got("A", lambda j: j["name"] == name)["ok"]


def patch(v, case, name, slot, *subs):
    with open(f"{ROOT}/test/{name}.c") as f:
        s = f.read()
    for a, b in subs:
        assert a in s
        s = s.replace(a, b)
    with open(f"{T}/new.c", "w") as f:
        f.write(s)
    surgery.cut(f"{ROOT}/test/{name}.c", f"{T}/new.c", f"{T}/{name}.elf", f"{T}/rx", slot, checked=False)
    with open(f"{T}/rx", "rb") as f:
        v.send("P", struct.pack("<I", case) + b"test\0" + f.read())


with VM() as v:                                         # nobody on the line: everything ends in the pharmacy or refused
    v.wait("Eight small")
    check("hostile gets a bed", admit(v, "hostile"))
    ask(v, "hostile", "KEEP 42")()
    calm = {11: "", 14: "no memory for me", 27: "ate everything"}
    for i in range(1, 28):
        r = ask(v, "hostile", str(i))()
        if i == 11:                                     # it was waiting for this one, at an address in the kernel
            ask(v, "hostile", "lost")()
        k = ask(v, "hostile", "KEPT")()
        ok = r and k and k["reply"] == "kept 42" and (r["reply"] == calm[i] if i in calm else r["status"] == 500)
        check(f"hostile {i}: only hurt itself", ok, (r, k, v.log()[-300:]))
    ok = [ask(v, p, "x")() for p in ("santa", "cocoa", "sleigh", "elves", "cards", "lights", "gifts", "letters")]
    check("everybody else is fine", all(r and r["reply"].startswith("Try") for r in ok), ok)
    check("no panic", "panic" not in v.log().lower(), v.log()[-800:])

with VM() as v:                                         # a line, but the test is the surgeon
    v.wait("Eight small")
    v.send("B", b"\2")
    admit(v, "twobugs")
    one, two, three = ask(v, "twobugs", "DIV 0"), ask(v, "twobugs", "AT 2"), ask(v, "twobugs", "DIV 00")
    c = v.got("C")
    check("three crashes, three cases", ask(v, "twobugs", "HI")()["reply"] == "asked 1" and v.wait("is back after"), v.log()[-600:])
    zero = ('int by = atoi(line);', 'int by = atoi(line); if (!by) { say("no"); return; }')
    null = ('NULL; say', 'NULL; if (!p) { say("nowhere"); return; } say')
    patch(v, c["case"], "twobugs", 0, zero)
    check("the first is healed", (one() or {}).get("reply") == "no", v.log()[-600:])
    check("the same bug in another case goes with it", (three() or {}).get("reply") == "no", v.log()[-600:])
    c2 = v.got("C", lambda j: j["case"] != c["case"])
    check("the second one's chart names the patched function", c2 and "request" in c2["frames"][0]["in"], c2)
    patch(v, c2["case"], "twobugs", 1, zero, null)
    check("a second patch goes on top of the first", (two() or {}).get("reply") == "nowhere", v.log()[-600:])
    check("and it still counts from where it was", ask(v, "twobugs", "HI")()["reply"].startswith("asked "), "")

with VM(wire=False) as v:                               # a PC with no line at all
    v.wait("Eight small")
    rounds = int(sys.argv[1]) if len(sys.argv) > 1 else 1000
    v.type(f"stress {rounds}\n")
    v.wait("stress: ", 600)
    line = v.log()[v.log().find("| stress: ") + 2:].split("\n")[0]
    check(line, f"{rounds * 8} deaths" in line and " 0 wrong, 0 pages lost" in line)
    v.type("storm\n")
    healed = v.wait("lights is healed", 60)
    time.sleep(1)
    check("offline, the pharmacy heals all eight", healed and v.log().count("is healed") == 8, v.log()[-1500:])
print("all good" if not bad else f"{bad} failed")
sys.exit(bool(bad))
