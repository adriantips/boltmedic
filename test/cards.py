#!/usr/bin/env python3
"""Every network card there's a real or a pretend one of in an emulator: each gets on the network, calls the ward and has santa healed.
    cards.py [NAME...]      PRETEND=a QEMU with ThunderOS's pretend chips, or only QEMU's own cards get a turn"""
import concurrent.futures, os, re, sys, tempfile, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pc

PRETEND, SIM = os.environ.get("PRETEND"), os.environ.get("WLSIM")
OWN = "e1000 e1000-82544gc e1000-82545em e1000e igb i82550 i82557b i82559c i82801 tulip rtl8139 pcnet ne2k_pci virtio-net-pci usb-net".split()
WIRED = "rtl8169 rtl8168c rtl8168h rtl8125b ar8151 e2200 bcm5755 bcm57765 88e8053 88e8056 rhine100 dp83815-100 sis900-100 3c900-100 3c905-100 3c905c-100 bcm4401 88e8001 vt6122 ip100a".split()
USB = ["usb-" + k for k in "ncm eem rndis ax772 ax179 smsc dm".split()]
WIFI = "7260 7265d 3168 8260 8265 9260 9560 ax200 ax201 ax201c ax211 ax201so 9485 9462 9462b 9565 9380 9580 9280 9280o 9285 9285e 9287".split()
STICK = "8811cu 8821cu 8821cu4 8811cd".split()
ONLY24 = ("9485", "9565", "9280o", "9285", "9285e", "9287")
IMAGE = f"{pc.ROOT}/build/boltmedic-pc-test.img"


def card(name):
    q, dev, air, net = PRETEND, [], None, ["-netdev", "user,id=n"]
    if name in OWN:
        q, dev = pc.QEMU, ["-device", f"{name},netdev=n"]
    elif name in WIRED:
        dev = ["-device", f"nic-pretend,chip={name},netdev=n"]
    elif name in USB:
        dev = ["-device", f"usb-pretend,chip={name[4:]},netdev=n,bus=x.0"]
    elif name in WIFI + STICK:
        air = "Pretend 2" if name in ONLY24 else "Pretend 5"
        dev = ["-device", f"stick-pretend,chip={name},netdev=n,bus=x.0" if name in STICK else f"nic-pretend,chip={name},netdev=n"]
    elif name == "wpa2":
        q, dev, air = pc.QEMU, ["-device", "e1000,netdev=n"], "ThunderTest"
    # A keyboard on USB and nothing in the old socket, like any PC you can buy
    v, t = pc.PC(IMAGE, True, [*net, "-machine", "i8042=off", "-device", "qemu-xhci,id=x", "-device", "usb-kbd,bus=x.0", "-nic", "none", *dev], q), time.time()
    try:
        if not v.wait("Try: kill santa", 150):
            return name, "doesn't start", v.log()
        if air:
            if air == "ThunderTest":
                time.sleep(8)
            elif not v.wait("Type wifi to pick", 90):
                return name, "no Wi-Fi card", v.log()
            if air == "ThunderTest":
                v.type(f"wifi {air}\n")
                time.sleep(1)
                v.type("not the password\n")
                if not v.wait("That password is wrong", 40):
                    return name, "didn't notice the wrong password", v.log()
            v.type(f"wifi {air}\n")
            time.sleep(1)
            v.type("hunter2 hunter2\n" if air == "ThunderTest" else "\n")
        if not v.wait("On the network through", 90):
            return name, "no address", v.log()
        for _ in range(20):
            v.type("status\n")
            if v.wait("surgeon on the line", 3):
                break
        else:
            return name, "no line to the surgeon", v.log()
        v.type("kill santa\n")
        if not v.wait("santa is healed", 60):
            return name, "santa isn't healed", v.log()
        if "hunter2" in v.log():
            return name, "it told everybody the password", v.log()
        return name, "", f"{time.time() - t:.0f} s"
    finally:
        v.close()


if __name__ == "__main__":
    names = [a for a in sys.argv[1:] if a != "-v"] or [*OWN, *(WIRED + USB + WIFI + STICK if PRETEND else []), *(["wpa2"] if SIM else [])]
    sim = "wpa2" in names
    if sim:                                             # ThunderOS's access points made of nothing. Here they live next to other headers
        with open(SIM) as f:
            c = f.read()
        for cut in (r"#(define|undef) netif[^\n]*\n", r"static long c_wr\(.*?\n}\n", r"for \(int i = 1; i < NIFS.*?;(?= *\n)", r"static const struct fops.*?d_put\(k\); }"):
            c = re.sub(cut, "", c, flags=re.S)
        c = c.replace("struct boltnif", "struct netif").replace("../kernel/net.h", "k.h").replace("../kernel/", "").replace("krand()", "rnd()")
        SIM = tempfile.mkdtemp() + "/wlsim.c"
        with open(SIM, "w") as f:
            f.write('#include "k.h"\nstatic u32 rnd(void) { u32 v; krand_bytes(&v, 4); return v; }\n' + c)
    ps = pc.ward(tempfile.mkdtemp(), '-DCMDLINE="wifisim"' if sim else "", SIM or "", PCS="99")
    bad = 0
    try:
        with concurrent.futures.ThreadPoolExecutor(int(os.environ.get("JOBS", "4"))) as pool:
            for name, wrong, log in pool.map(card, names):
                bad += bool(wrong)
                print(f"{'FAIL' if wrong else 'ok  '} {name:15} {wrong or log}", flush=True)
                if wrong or "-v" in sys.argv:
                    print("     " + "\n     ".join(log.splitlines()[-25:]), flush=True)
    finally:
        for p in ps:
            p.terminate()
    print("all good" if not bad else f"{bad} failed")
    sys.exit(bool(bad))
