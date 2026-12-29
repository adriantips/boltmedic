# How patients are compiled. -O0 on purpose: nothing gets inlined, so every
# function can be swapped, and the backtrace is the truth.
BASE=(--target=x86_64-elf -ffreestanding -fno-pic -fno-pie -mno-red-zone -mno-sse -mno-mmx -mno-80387
      -fno-omit-frame-pointer -ffunction-sections -fdata-sections -fno-builtin -std=gnu11 -Wall -c)
PFLAGS=("${BASE[@]}" -O0 -g -fstack-protector-all -mstack-protector-guard=global)
RTFLAGS=("${BASE[@]}" -O1 -g -fno-stack-protector)
