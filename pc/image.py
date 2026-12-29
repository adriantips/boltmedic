"""One image for old and new PCs.   image.py FOLDER OUT
Old ones start the first sector, and the kernel behind it. New ones look for a FAT partition with EFI/BOOT/BOOTX64.EFI in it."""
import struct, sys

SEC = 512
def read(n): return open(f"{sys.argv[1]}/{n}", "rb").read()
def up(n, to): return -(-n // to) * to

def fat16(files, label=b"BOLTMEDIC  "):
    """files: {"EFI/BOOT/BOOTX64.EFI": bytes}, short names only."""
    per, tree = 4, {}
    for path, data in files.items():
        at = tree
        *dirs, name = path.split("/")
        for d in dirs:
            at = at.setdefault(d, {})
        at[name] = data
    size = max(sum(len(d) for d in files.values()) + (1 << 20), 9 << 20)      # less than 4085 clusters and it would be FAT12
    total = up(size // SEC, 2048)
    clusters = (total - 33) // per
    nfat = up((clusters + 2) * 2, SEC) // SEC
    fat, room = [0xFFF8, 0xFFFF], bytearray()
    def store(b):
        first, n = len(fat), max(1, up(len(b), per * SEC) // (per * SEC))
        fat.extend([*range(first + 1, first + n), 0xFFFF])
        room.extend(b.ljust(n * per * SEC, b"\0"))
        return first
    def entry(name, attr, first, size=0):
        base, _, ext = name.partition(".")
        raw = name.encode() if name in (".", "..") else base.ljust(8).encode() + ext.ljust(3).encode()
        return struct.pack("<11sB8xH4xHI", raw.ljust(11), attr, 0, first, size)[:26] + struct.pack("<HI", first, size)
    def folder(t, parent):
        me = store(bytes(per * SEC))                    # its own number first, the children want to know it
        rows = entry(".", 16, me) + entry("..", 16, parent)
        for n, v in t.items():
            rows += entry(n, 16, folder(v, me)) if isinstance(v, dict) else entry(n, 32, store(v), len(v))
        room[(me - 2) * per * SEC:(me - 2) * per * SEC + len(rows)] = rows
        return me
    root = label + b"\x08" + bytes(20)
    for n, v in tree.items():
        root += entry(n, 16, folder(v, 0)) if isinstance(v, dict) else entry(n, 32, store(v), len(v))
    boot = b"\xeb\x3c\x90BOLTMED " + struct.pack("<HBHBHHBHHHII", SEC, per, 1, 2, 512, total if total < 65536 else 0, 0xF8, nfat, 63, 255, 0, total if total >= 65536 else 0)
    boot += struct.pack("<BBBI11s8s", 0x80, 0, 0x29, 0xB017CEDC, label, b"FAT16   ")
    f = struct.pack(f"<{len(fat)}H", *fat).ljust(nfat * SEC, b"\0")
    return (boot.ljust(510, b"\0") + b"\x55\xaa" + f + f + root.ljust(32 * SEC, b"\0") + room).ljust(total * SEC, b"\0")

if __name__ == "__main__":
    k = read("kernel.bin")
    old = up(34 * SEC + len(k), 1 << 20)
    esp = fat16({"EFI/BOOT/BOOTX64.EFI": read("BOOTX64.EFI")})
    mbr = bytearray(read("stage1.bin").ljust(SEC, b"\0"))
    assert not any(mbr[446:510])
    part = lambda boot, kind, first, n: struct.pack("<B3sB3sII", boot, b"\xfe\xff\xff", kind, b"\xfe\xff\xff", first, n)
    mbr[446:478] = part(0x80, 0xDA, 1, old // SEC - 1) + part(0, 0xEF, old // SEC, len(esp) // SEC)
    with open(sys.argv[2], "wb") as f:
        f.write((bytes(mbr) + read("stage2.bin").ljust(33 * SEC, b"\0") + k).ljust(old, b"\0") + esp)
