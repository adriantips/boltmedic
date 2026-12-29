// Everything a program could try against the medic. Each one must cost it only itself.
#include "bolt.h"
#define ASM __asm__ volatile

static long gate(long op, long a, long b) {
    long r;
    ASM("int $0x70" : "=a"(r) : "a"(op), "D"(a), "S"(b) : "memory");
    return r;
}
static int kept;
static void again(char *p) { char big[512]; big[0] = *p; again(big); }

void request(char *line) {
    char *cmd = word(&line);
    volatile long *kernel = (long *)0xFFFFFFFF80100000ul, *direct = (long *)0xFFFF800000100000ul;
    if (!strcmp(cmd, "KEEP")) { kept = atoi(line); say("kept %d", kept); return; }
    if (!strcmp(cmd, "KEPT")) { say("kept %d", kept); return; }
    switch (atoi(cmd)) {
    case 1: ASM("cli"); break;
    case 2: ASM("hlt"); break;
    case 3: ASM("outb %al, $0x64"); break;
    case 4: ASM("syscall" ::: "rcx", "r11"); break;
    case 5: ASM("int $0x71"); break;
    case 6: ASM("int $0x20"); break;
    case 7: *kernel = 0; break;
    case 8: say("%d", (int)*direct); break;
    case 9: gate(1, (long)kernel, 64); break;                       // answer with kernel memory
    case 10: gate(1, 0x7FFFFFFFF000, 1 << 20); break;
    case 11: gate(0, (long)kernel, 1024); break;                    // put the next request into the kernel
    case 12: gate(4, 2, (long)kernel); break;                       // last words from the kernel
    case 13: gate(99, 0, 0); break;
    case 14: gate(2, -1, 0); gate(2, 1l << 46, 0); say("no memory for me"); return;
    case 15: ASM("mov $0, %rsp; push %rax"); break;
    case 16: ASM("mov $0xFFFFFFFF80200000, %rsp; int $0x70"); break;
    case 17: ASM("std; ud2"); break;                                // leave the direction flag set
    case 18: ASM("pushf; orq $0x100, (%rsp); popf; nop; nop"); break;       // single step
    case 19: ASM("mov $0x8000000000000000, %rax; jmp *%rax"); break;
    case 20: again(line); break;
    case 21: for (;;) { } break;
    case 22: *(char *)request = 0; break;                           // rewrite its own code
    case 23: ((void (*)(void))line)(); break;                       // run data
    case 24: ASM("mov %%cr3, %%rax" ::: "rax"); break;
    case 25: ASM("mov $0x23, %%ax; mov %%ax, %%ds; mov $0x08, %%ax; mov %%ax, %%ds" ::: "rax"); break;
    case 26: ASM("lidt (%0)" :: "r"(line)); break;
    case 27: for (long i = 0; gate(2, gate(2, 0, 0) + 4096, 0) && i < 5000; i++) *(char *)(gate(2, 0, 0) - 1) = 1; say("ate everything"); return;
    default: say("still here"); return;
    }
    say("that worked?!");
}
