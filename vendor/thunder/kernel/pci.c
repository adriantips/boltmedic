#include <stdint.h>
#include "hw.h"
#include "io.h"
#include "mm.h"
#include "vmm.h"
#include "kprintf.h"

#define PCI_ADDR 0xCF8
#define PCI_DATA 0xCFC

static uint32_t cfg_addr(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off) {
    return (uint32_t)((1u << 31) | ((uint32_t)bus << 16) |
                      ((uint32_t)slot << 11) | ((uint32_t)func << 8) |
                      (off & 0xFC));
}

uint32_t pci_cfg_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off) {
    outl(PCI_ADDR, cfg_addr(bus, slot, func, off));
    return inl(PCI_DATA);
}
void pci_cfg_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint32_t v) {
    outl(PCI_ADDR, cfg_addr(bus, slot, func, off));
    outl(PCI_DATA, v);
}
uint16_t pci_cfg_read16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off) {
    uint32_t d = pci_cfg_read32(bus, slot, func, off);
    return (uint16_t)(d >> ((off & 2) * 8));
}
uint8_t pci_cfg_read8(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off) {
    uint32_t d = pci_cfg_read32(bus, slot, func, off);
    return (uint8_t)(d >> ((off & 3) * 8));
}
void pci_cfg_write16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint16_t v) {
    uint32_t d = pci_cfg_read32(bus, slot, func, off);
    int sh = (off & 2) * 8;
    d = (d & ~(0xFFFFu << sh)) | ((uint32_t)v << sh);
    pci_cfg_write32(bus, slot, func, off, d);
}
void pci_cfg_write8(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint8_t v) {
    uint32_t d = pci_cfg_read32(bus, slot, func, off);
    int sh = (off & 3) * 8;
    d = (d & ~(0xFFu << sh)) | ((uint32_t)v << sh);
    pci_cfg_write32(bus, slot, func, off, d);
}

uint32_t pci_read32(const struct pci_dev *d, uint8_t off) {
    return pci_cfg_read32(d->bus, d->slot, d->func, off);
}
uint16_t pci_read16(const struct pci_dev *d, uint8_t off) {
    return pci_cfg_read16(d->bus, d->slot, d->func, off);
}
void pci_write32(const struct pci_dev *d, uint8_t off, uint32_t v) {
    pci_cfg_write32(d->bus, d->slot, d->func, off, v);
}
void pci_write16(const struct pci_dev *d, uint8_t off, uint16_t v) {
    pci_cfg_write16(d->bus, d->slot, d->func, off, v);
}

int pci_find_by_id(uint16_t vendor, uint16_t device, struct pci_dev *out) {
    struct pci_dev buf[128];
    int n = pci_scan(buf, 128);
    for (int i = 0; i < n; i++)
        if (buf[i].vendor == vendor && buf[i].device == device) { *out = buf[i]; return 1; }
    return 0;
}

int pci_find_by_class(uint8_t cls, uint8_t subclass, struct pci_dev *out) {
    struct pci_dev buf[128];
    int n = pci_scan(buf, 128);
    for (int i = 0; i < n; i++)
        if (buf[i].class == cls && (subclass == 0xFF || buf[i].subclass == subclass)) {
            *out = buf[i]; return 1;
        }
    return 0;
}

#define PCI_CMD        0x04
#define PCI_CMD_IO     0x0001
#define PCI_CMD_MEM    0x0002
#define PCI_CMD_MASTER 0x0004
#define PCI_BAR0       0x10
#define PCI_INTLINE    0x3C

int pci_bar(const struct pci_dev *d, int idx, struct pci_bar *out) {
    if (idx < 0 || idx > 5) return -1;
    uint8_t off = (uint8_t)(PCI_BAR0 + idx * 4);
    uint32_t lo = pci_read32(d, off);
    if (lo == 0) return -1;

    uint16_t cmd = pci_read16(d, PCI_CMD);
    pci_cfg_write16(d->bus, d->slot, d->func, PCI_CMD,
                    (uint16_t)(cmd & ~(PCI_CMD_IO | PCI_CMD_MEM)));

    for (int i = 0; i < (int)sizeof(*out); i++) ((uint8_t *)out)[i] = 0;

    if (lo & 0x1) {
        out->is_mmio = 0;
        out->phys = lo & ~0x3u;
        out->port = (uint16_t)out->phys;
        pci_write32((struct pci_dev *)d, off, 0xFFFFFFFFu);
        uint32_t mask = pci_read32(d, off) & ~0x3u;
        out->size = mask ? ((uint64_t)(~mask) + 1) & 0xFFFF : 0;
        pci_write32((struct pci_dev *)d, off, lo);
    } else {
        out->is_mmio  = 1;
        out->prefetch = (lo >> 3) & 1;
        int type = (lo >> 1) & 0x3;
        uint32_t hi = 0;
        out->is_64bit = (type == 2);
        out->phys = lo & ~0xFu;
        if (out->is_64bit) {
            hi = pci_read32(d, (uint8_t)(off + 4));
            out->phys |= (uint64_t)hi << 32;
        }
        pci_write32((struct pci_dev *)d, off, 0xFFFFFFFFu);
        uint32_t szlo = pci_read32(d, off) & ~0xFu;
        uint64_t szmask = szlo;
        if (out->is_64bit) {
            pci_write32((struct pci_dev *)d, (uint8_t)(off + 4), 0xFFFFFFFFu);
            uint32_t szhi = pci_read32(d, (uint8_t)(off + 4));
            szmask |= (uint64_t)szhi << 32;
            pci_write32((struct pci_dev *)d, (uint8_t)(off + 4), hi);
        } else {
            szmask |= 0xFFFFFFFF00000000ull;
        }
        out->size = ~szmask + 1;
        pci_write32((struct pci_dev *)d, off, lo);
    }

    pci_cfg_write16(d->bus, d->slot, d->func, PCI_CMD, cmd);
    return 0;
}

static uint64_t mmio_next = MMIO_BASE;

static volatile void *mmio_map(uint64_t phys, uint64_t size) {
    uint64_t base = phys & ~(PAGE_SIZE - 1);
    uint64_t off  = phys - base;
    uint64_t len  = (off + size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    if (!len) len = PAGE_SIZE;

    uint64_t virt = mmio_next;
    for (uint64_t i = 0; i < len; i += PAGE_SIZE) {
        if (vmm_map(vmm_kernel_pml4(), virt + i, base + i,
                    PTE_WRITE | PTE_PCD | PTE_PWT) != 0) {
            kprintf("[pci] could not map MMIO 0x%lx (+0x%lx)\n", base, i);
            return 0;
        }
    }
    mmio_next += len;
    return (volatile void *)(virt + off);
}

volatile void *pci_map_bar(struct pci_bar *bar) {
    if (!bar->is_mmio) return 0;
    if (bar->phys < 0x100000000ull) {
        bar->virt = (volatile void *)P2V(bar->phys);
        return bar->virt;
    }
    bar->virt = mmio_map(bar->phys, bar->size ? bar->size : PAGE_SIZE);
    if (bar->virt)
        kprintf("[pci] BAR 0x%lx is above the direct map; mapped at 0x%lx\n",
                bar->phys, (uint64_t)bar->virt);
    return bar->virt;
}

void pci_enable_bus_master(const struct pci_dev *d) {
    uint16_t cmd = pci_read16(d, PCI_CMD);
    cmd |= PCI_CMD_IO | PCI_CMD_MEM | PCI_CMD_MASTER;
    pci_cfg_write16(d->bus, d->slot, d->func, PCI_CMD, cmd);
}

uint8_t pci_interrupt_line(const struct pci_dev *d) {
    return pci_cfg_read8(d->bus, d->slot, d->func, PCI_INTLINE);
}
