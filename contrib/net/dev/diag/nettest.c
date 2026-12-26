// Runs system/net.c in user space on the real controller, and logs what happens.
// Needs: root, no kernel driver bound, no IOMMU, all RAM below 4 GB. Build once per NET_VARIANT.
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#define HEAP_H
#define MEMRW_H
#define MEMSIZE_H
#define PCI_H
#define VMEM_H
#define PAGE_SIZE 4096
#define HEAP_TYPE_HM_1 1
#define PCI_VID_REG 0
#define PCI_DID_REG 2
#define PCI_VID_INTEL 0x8086
static int trace;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void say(const char *f, ...) { va_list a; printf("%8.3f ", now()); va_start(a, f); vprintf(f, a); va_end(a); puts(""); fflush(stdout); }
static uintptr_t regs, dma_p; static void *dma_v; static char pci_dev[64];
static uint32_t read32(const volatile uint32_t *p) { return *p; }
static void write32(volatile uint32_t *p, uint32_t v) {
    if (trace && regs && (uintptr_t)p - regs < 0x20000 && (uintptr_t)p - regs != 0x5200) say("  w %05lx = %08x", (uintptr_t)p - regs, v);
    *p = v; }
static uint32_t cfg(int b, int d, int f, int r, int n, uint32_t *w) {
    char p[80]; uint32_t v = 0xffffffff; snprintf(p, 80, "/sys/bus/pci/devices/0000:%02x:%02x.%d/config", b, d, f);
    int fd = open(p, w ? O_RDWR : O_RDONLY); if (fd < 0) return v >> (32 - 8 * n);
    if (w) { say("  pci w %02x = %x", r, *w); if (pwrite(fd, w, n, r) != n) say("  pci write failed"); } else { v = 0; if (pread(fd, &v, n, r) != n) v = 0xffffffff; }
    snprintf(pci_dev, 64, "/sys/bus/pci/devices/0000:%02x:%02x.%d", b, d, f); close(fd); return v; }
static uint8_t  pci_config_read8 (int b, int d, int f, int r) { return cfg(b, d, f, r, 1, 0); }
static uint16_t pci_config_read16(int b, int d, int f, int r) { return cfg(b, d, f, r, 2, 0); }
static uint32_t pci_config_read32(int b, int d, int f, int r) { return cfg(b, d, f, r, 4, 0); }
static void pci_config_write16(int b, int d, int f, int r, uint16_t v) { uint32_t w = v; cfg(b, d, f, r, 2, &w); }
static uintptr_t heap_mark(int h) { (void)h; return 0; }
static void heap_rewind(int h, uintptr_t m) { (void)h; (void)m; }
static uintptr_t heap_alloc(int h, size_t s, uintptr_t a) { (void)h; (void)s; (void)a; return dma_p; }
static uintptr_t map_region(uintptr_t base, size_t size, bool x) {
    (void)x; if (base == dma_p) return (uintptr_t)dma_v;
    char p[96]; snprintf(p, 96, "%s/resource0", pci_dev); int fd = open(p, O_RDWR | O_SYNC);
    void *m = mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); close(fd);
    say("BAR0 at %lx: %s", base, m == MAP_FAILED ? "MAP FAILED" : "mapped"); return regs = m == MAP_FAILED ? 0 : (uintptr_t)m; }
#include "net_under_test.c"
static void dump(const char *w) {
    static const struct { const char *n; int r; } t[] = { {"CTRL",0},{"STATUS",8},{"CTRL_EXT",0x18},{"EXTCNF",0xf00},{"FWSM",0x5b54},{"RCTL",0x100},{"TCTL",0x400},
        {"TXDCTL",0x3828},{"TARC0",0x3840},{"TDH",0x3810},{"TDT",0x3818},{"RDH",0x2810},{"RDT",0x2818},{"RAL",0x5400},{"RAH",0x5404},{"WUC",0x5800},{"WUFC",0x5808},
        {"GPTC",0x4080},{"TPT",0x40d4},{"GPRC",0x4074},{"TPR",0x40d0},{"MPC",0x4010},{"CRCERR",0x4000},{"ICR",0xc0} };
    printf("%8.3f [%s]", now(), w); for (unsigned i = 0; i < sizeof t / sizeof *t; i++) printf(" %s=%x", t[i].n, *(volatile uint32_t *)(nic_regs + t[i].r));
    puts(""); fflush(stdout); }
int main(void) {
    dma_v = mmap(0, 2 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_HUGETLB | MAP_LOCKED, -1, 0);
    if (dma_v == MAP_FAILED) { say("no hugepage"); return 1; }
    memset(dma_v, 0, 2 << 20); uint64_t e = 0; int fd = open("/proc/self/pagemap", O_RDONLY);
    if (pread(fd, &e, 8, (uintptr_t)dma_v / 4096 * 8) != 8) return 1;
    dma_p = (e & ((1ull << 55) - 1)) * 4096; say("### variant %d, dma at %lx", NET_VARIANT, dma_p); if (!dma_p || dma_p >> 32) return 1;
    trace = 1; bool ok = net_init(6686); trace = 0; say("net_init = %d, link = %d, mac = %s", ok, net_has_link(), net_mac_string());
    if (!nic_regs) return 1;
    dump("after init"); int got = 0;
    for (int i = 0; i < 6 && ok; i++) {
        char m[200]; for (int k = 0; k < 2; k++) { int n = snprintf(m, 200, "MTLOG ts=%d.0 ev=diag variant=%d got=%d seq=%d mac=%s\n", i, NET_VARIANT, got, i * 2 + k, net_mac_string()); net_send(m, n); }
        for (int k = 0; k < 100; k++) { while (net_receive(m, sizeof m)) got++; usleep(10000); }
        dump("running"); }
#ifdef FAKE_FAIL
    tx_desc(3)->word[3] = 0;
#endif
    int dd = 0; for (int i = 0; i < NUM_TX_DESC; i++) dd += tx_desc(i)->word[3] & 1;
    say("RESULT variant %d: init=%d up=%d link=%d tx_done=%d/%d received=%d", NET_VARIANT, ok, net_is_up(), net_has_link(), dd, NUM_TX_DESC, got);
    // Never leave the controller able to write to memory that is about to be freed.
    stop_dma(); usleep(20000); *(volatile uint32_t *)nic_regs |= CTRL_RST; usleep(50000);
    return 0; }
