#!/bin/bash
# Builds build/boltmedic.img. Needs clang, ld.lld, llvm-objcopy, nasm, python3.
set -e
cd "$(dirname "$0")"
[ -n "$TOOLS" ] && export PATH="$TOOLS:$PATH"
K=vendor/boltkernel O=build
mkdir -p $O/k $O/p $O/rx

CF=(--target=x86_64-elf -ffreestanding -fno-pic -fno-pie -mcmodel=kernel -mno-red-zone -msse -msse2 -mno-mmx -mno-80387
    -fstack-protector-strong -mstack-protector-guard=global -ffunction-sections -fdata-sections
    -Wall -Wextra -Os -std=gnu11 -I$K/include -c)

echo "[1/4] patients"
source patients/flags.sh
clang "${RTFLAGS[@]}" -Ipatients patients/rt.c -o $O/p/rt.o
PATIENTS=(santa cocoa sleigh elves cards lights gifts letters)
for p in "${PATIENTS[@]}"; do
    clang "${PFLAGS[@]}" -Ipatients patients/$p.c -o $O/p/$p.o
    ld.lld -m elf_x86_64 -T patients/patient.ld --defsym=dummy=0 -o $O/p/$p.elf $O/p/rt.o $O/p/$p.o
    llvm-objcopy --strip-debug $O/p/$p.elf $O/p/$p.bin
done

echo "[2/4] pharmacy"
RX=()
for p in "${PATIENTS[@]}"; do
    [ -f patients/rx/$p.c ] || continue
    python3 ward/surgery.py patients/$p.c patients/rx/$p.c $O/p/$p.elf $O/rx/$p.rx > /dev/null
    RX+=("$p")
done

echo "[3/4] kernel"
{
    echo 'section .rodata'
    echo 'global builtin_patients, builtin_rx'
    for p in "${PATIENTS[@]}"; do printf 'n_%s: db "%s", 0\nalign 16\np_%s: incbin "%s"\ne_%s:\n' $p $p $p $O/p/$p.bin $p; done
    for p in "${RX[@]}"; do printf 'align 16\nx_%s: incbin "%s"\ny_%s:\n' $p $O/rx/$p.rx $p; done
    echo 'align 8'; echo 'builtin_patients:'
    for p in "${PATIENTS[@]}"; do echo "dq n_$p, p_$p, e_$p"; done; echo 'dq 0, 0, 0'
    echo 'builtin_rx:'
    for p in "${RX[@]}"; do echo "dq n_$p, x_$p, y_$p"; done; echo 'dq 0, 0, 0'
} > $O/k/blobs.asm
nasm -f elf64 $O/k/blobs.asm -o $O/k/blobs.o
nasm -f bin $K/boot/stage1.asm -o $O/stage1.bin
# boltkernel's boot menu waits 5 seconds. Nobody has 5 seconds.
sed 's/^BOOT_MENU_SECS  equ 5/BOOT_MENU_SECS  equ 0/' $K/boot/stage2.asm > $O/k/stage2.asm
nasm -f bin -I$K/boot/ $O/k/stage2.asm -o $O/stage2.bin
nasm -f elf64 $K/kernel/boot.asm -o $O/k/boot.o
nasm -f elf64 $K/kernel/isr.asm  -o $O/k/isr.o
KSRC=(serial kprintf gdt idt interrupts pic pit timeout stackguard keymap kbdlayout font8x8 elf)
SRC=(); for s in "${KSRC[@]}"; do SRC+=($K/kernel/$s.c); done
SRC+=($K/mm/pmm.c $K/mm/vmm.c $K/drivers/keyboard.c $K/drivers/framebuffer.c
      $K/libc/string.c $K/libc/string_ext.c $K/libc/printf.c $K/libc/stdlib.c)
OBJ=($O/k/boot.o $O/k/isr.o $O/k/blobs.o)
for c in "${SRC[@]}" medic/*.c; do
    o=$O/k/$(basename "${c%.c}").o; [[ $c == medic/* ]] && o=$O/k/m_$(basename "${c%.c}").o
    clang "${CF[@]}" "$c" -o "$o" & OBJ+=("$o")
done
wait
ld.lld -m elf_x86_64 -T $K/linker.ld --gc-sections -o $O/kernel.elf "${OBJ[@]}"
llvm-objcopy -O binary $O/kernel.elf $O/kernel.bin

echo "[4/4] disk image"
SIZE=$(wc -c < $O/kernel.bin | tr -d ' ')
python3 - $O <<'PY'
import sys
o = sys.argv[1]
r = lambda n: open(f"{o}/{n}", "rb").read()
k = r("kernel.bin")
k += bytes(-len(k) % 512)
mbr = bytearray(r("stage1.bin").ljust(512, b"\0"))
assert not any(mbr[446:510])
size = max(2 << 20, 34 * 512 + len(k)) // 512      # smaller than a cylinder and some BIOSes won't touch it
mbr[446:462] = b"\x80\0\2\0\xda\xfe\xff\xff" + (1).to_bytes(4, "little") + (size - 1).to_bytes(4, "little")     # others want a partition to boot from
open(f"{o}/boltmedic.img", "wb").write((bytes(mbr) + r("stage2.bin").ljust(33 * 512, b"\0") + k).ljust(size * 512, b"\0"))
PY
python3 $K/mkboothdr.py $O/boltmedic.img 34 "$SIZE" > /dev/null
echo "OK: build/boltmedic.img, kernel $((SIZE / 1024)) KB"
