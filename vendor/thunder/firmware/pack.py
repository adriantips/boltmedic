"""Packs the Wi-Fi cards' firmware into one file.   pack.py FOLDER
FOLDER holds the files as linux-firmware ships them. Nothing in them is changed, and wifi.lst says what came out."""
import hashlib, lzma, os, struct, sys

# relatives next to each other, so they can share
ORDER = """iwlwifi-7260-17.ucode iwlwifi-3168-29.ucode iwlwifi-7265D-29.ucode iwlwifi-8000C-36.ucode iwlwifi-8265-36.ucode
iwlwifi-9000-pu-b0-jf-b0-46.ucode iwlwifi-9260-th-b0-jf-b0-46.ucode iwlwifi-cc-a0-77.ucode iwlwifi-Qu-c0-hr-b0-77.ucode
iwlwifi-QuZ-a0-hr-b0-77.ucode iwlwifi-so-a0-hr-b0-89.ucode iwlwifi-so-a0-gf-a0-89.ucode iwlwifi-so-a0-gf-a0.pnvm rtw8821c_fw.bin""".split()
here = os.path.dirname(os.path.abspath(__file__))
data = [open(os.path.join(sys.argv[1], n), "rb").read() for n in ORDER]
head = struct.pack("<4sI", b"FWPK", len(ORDER)) + b"".join(struct.pack("<48sI", n.encode(), len(d)) for n, d in zip(ORDER, data))
how = [{"id": lzma.FILTER_LZMA1, "dict_size": 32 << 20, "lc": 2, "lp": 1, "pb": 1, "nice_len": 273, "mf": lzma.MF_BT4, "depth": 1000}]
with open(f"{here}/wifi.pack", "wb") as f:
    f.write(head + lzma.compress(b"".join(data), format=lzma.FORMAT_ALONE, filters=how))
with open(f"{here}/wifi.lst", "w") as f:
    f.writelines(f"{hashlib.sha256(d).hexdigest()}  {n}\n" for n, d in zip(ORDER, data))
