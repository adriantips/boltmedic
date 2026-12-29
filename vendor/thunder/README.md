# Borrowed from ThunderOS

Network cards, Wi-Fi, USB, and the crypto for both Wi-Fi and TLS. I wrote all of it for ThunderOS and BoltOS, my other operating systems, before Hack-mas. Only the build for real PCs has it. The machines on the web page don't.

`medic/net/k.h` pretends to be ThunderOS's kernel, so most files are here as they were. These changed:

- `net/tls.c` only speaks TLS 1.3 now, and takes its random numbers from `net/crypto.c`.
- `net/x509.c` is stricter: everybody between the ward and a root we trust has to be allowed to sign, the dates count, and with no roots nobody gets in.
- `kernel/wifi.c` lost the part that reads networks from a disk and the one for `/sys`. A small one for the `wifi` command came in.
- `kernel/pci.c` only reads and writes. Finding cards moved to `medic/net/glue.c`.
- `kernel/usb.c` never keeps the rest waiting, and doesn't write reports.
- `net/wpa.c` lost what no card here needs.

## Firmware

Wi-Fi cards need a program of their own. `firmware/wifi.pack` holds the files from linux-firmware, unchanged, in one LZMA stream. `firmware/wifi.lst` has their checksums, `firmware/pack.py` made it. They belong to Intel and Realtek, under the licences next to them, not under this repo's.
