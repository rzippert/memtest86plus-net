// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Renato Zippert.
//
// Minimal polled driver for a few Intel gigabit Ethernet controllers, plus just
// enough IPv4/UDP to broadcast log lines and to receive short commands.
//
// The controller writes to memory on its own, while that memory is being tested.
// So everything it can ever write to (descriptor rings and receive buffers) comes
// from the heap, which is taken out of the memory map, and never moves when the
// program relocates itself. Interrupts are never enabled.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "net.h"

#if defined(__i386__) || defined(__x86_64__)

#include "heap.h"
#include "memrw.h"
#include "memsize.h"
#include "pci.h"
#include "vmem.h"

#include "string.h"
#include "unistd.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

#define MILLISEC            1000        // in microseconds

#define REG_CTRL            0x0000
#define REG_STATUS          0x0008
#define REG_CTRL_EXT        0x0018
#define REG_ICR             0x00c0
#define REG_IMC             0x00d8
#define REG_RCTL            0x0100
#define REG_TCTL            0x0400
#define REG_TIPG            0x0410
#define REG_RDBAL           0x2800
#define REG_RDBAH           0x2804
#define REG_RDLEN           0x2808
#define REG_RDH             0x2810
#define REG_RDT             0x2818
#define REG_RDTR            0x2820
#define REG_RXDCTL          0x2828
#define REG_TDBAL           0x3800
#define REG_TDBAH           0x3804
#define REG_TDLEN           0x3808
#define REG_TDH             0x3810
#define REG_TDT             0x3818
#define REG_TXDCTL          0x3828
#define REG_TARC0           0x3840
#define REG_MTA             0x5200
#define REG_RAL0            0x5400
#define REG_RAH0            0x5404
#define REG_WUC             0x5800
#define REG_FWSM            0x5b54

#define CTRL_FD             (1u << 0)
#define CTRL_LRST           (1u << 3)
#define CTRL_ASDE           (1u << 5)
#define CTRL_SLU            (1u << 6)
#define CTRL_FRCSPD         (1u << 11)
#define CTRL_FRCDPX         (1u << 12)
#define CTRL_RST            (1u << 26)

#define CTRL_EXT_DRV_LOAD   (1u << 28)

#define STATUS_LU           (1u << 1)

#define RCTL_EN             (1u << 1)
#define RCTL_BAM            (1u << 15)  // accept broadcasts
#define RCTL_SECRC          (1u << 26)  // strip the CRC; BSIZE = 0 selects 2048 byte buffers

#define TCTL_EN             (1u << 1)
#define TCTL_PSP            (1u << 3)
#define TCTL_CT_MASK        (0xffu << 4)
#define TCTL_CT             (0x0fu << 4)
#define TCTL_COLD_MASK      (0x3ffu << 12)
#define TCTL_COLD           (0x40u << 12)

#define TXDCTL_THRESH_MASK  0x003f3f3f
#define TXDCTL_PTHRESH_31   (31u << 0)
#define TXDCTL_WTHRESH_1    (1u << 16)
#define TXDCTL_RESERVED_22  (1u << 22)  // must be set on the PCIe parts
#define TXDCTL_GRAN         (1u << 24)

#define TARC0_PCH_BITS      (1u << 23 | 1u << 24 | 1u << 26 | 1u << 27)    // required by the PCH parts

#define RAH_AV              (1u << 31)

#define FWSM_PCIM2PCI       (1u << 24)  // the management engine is accessing the MAC

#define TX_CMD_EOP          (1u << 24)
#define TX_CMD_IFCS         (1u << 25)
#define TX_CMD_RS           (1u << 27)

#define DESC_STATUS_DD      (1u << 0)
#define RX_STATUS_EOP       (1u << 1)

#define MAX_NICS            4

#define NUM_TX_DESC         16
#define NUM_RX_DESC         8           // the smallest ring the hardware supports

#define TX_BUF_SIZE         512
#define RX_BUF_SIZE         2048

#define TX_RING_OFFSET      0
#define RX_RING_OFFSET      1024
#define TX_BUF_OFFSET       PAGE_SIZE
#define RX_BUF_OFFSET       (TX_BUF_OFFSET + NUM_TX_DESC * TX_BUF_SIZE)
#define DMA_AREA_SIZE       (RX_BUF_OFFSET + NUM_RX_DESC * RX_BUF_SIZE)

#define ETH_HDR_SIZE        14
#define IP_HDR_SIZE         20
#define UDP_HDR_SIZE        8
#define ALL_HDR_SIZE        (ETH_HDR_SIZE + IP_HDR_SIZE + UDP_HDR_SIZE)
#define ETH_MIN_SIZE        60

//------------------------------------------------------------------------------
// Types
//------------------------------------------------------------------------------

typedef struct {
    uint16_t    device_id;
    uint16_t    flags;
} nic_id_t;

#define NIC_PCIE    (1 << 0)
#define NIC_PCH     (1 << 1)    // MAC inside the chipset, shared with the management engine

typedef struct {
    int         bus;
    int         dev;
    int         func;
    uint16_t    flags;
} nic_t;

// Legacy descriptors, as four 32-bit words to control the access size and order.
// TX: address low, address high, length | command, status
// RX: address low, address high, length | checksum, status | errors | vlan tag
typedef struct {
    volatile uint32_t   word[4];
} desc_t;

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static const nic_id_t nic_ids[] = {
    { 0x100e, 0                  },     // 82540EM (QEMU e1000)
    { 0x100f, 0                  },     // 82545EM (VMware e1000)
    { 0x10d3, NIC_PCIE           },     // 82574L  (QEMU e1000e)
    { 0x1502, NIC_PCIE | NIC_PCH },     // 82579LM
    { 0x1503, NIC_PCIE | NIC_PCH },     // 82579V
};

static bool         nic_up    = false;
static uint16_t     nic_flags = 0;
static uintptr_t    nic_regs  = 0;

static uintptr_t    dma_phys  = 0;
static uintptr_t    dma_virt  = 0;

static uint8_t      mac_addr[6];
static char         mac_string[13] = "000000000000";

static uint16_t     udp_port  = NET_DEFAULT_PORT;
static uint16_t     ip_ident  = 0;

static int          tx_next   = 0;
static int          rx_next   = 0;

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

static inline void compiler_barrier(void)
{
    // x86 does not reorder stores with other stores, or loads with other loads.
    __asm__ __volatile__ ("" : : : "memory");
}

static uint32_t reg_read(int reg)
{
    return read32((const volatile uint32_t *)(nic_regs + reg));
}

static void reg_write(int reg, uint32_t value)
{
    if (nic_flags & NIC_PCH) {
        // A write that collides with a management engine access can be corrupted.
        for (int i = 0; i < 100 && (reg_read(REG_FWSM) & FWSM_PCIM2PCI); i++) {
            usleep(50);
        }
    }
    write32((volatile uint32_t *)(nic_regs + reg), value);
}

static desc_t *tx_desc(int i)
{
    return (desc_t *)(dma_virt + TX_RING_OFFSET) + i;
}

static desc_t *rx_desc(int i)
{
    return (desc_t *)(dma_virt + RX_RING_OFFSET) + i;
}

static void stop_dma(void)
{
    reg_write(REG_RCTL, 0);
    reg_write(REG_TCTL, reg_read(REG_TCTL) & ~TCTL_EN);
    (void)reg_read(REG_STATUS);
}

// Advance a tail pointer. A wrong value would make the controller follow stale
// descriptors, so give up on the network rather than risk stray DMA.
static void write_tail(int reg, int value)
{
    compiler_barrier();
    for (int i = 0; i < 3; i++) {
        reg_write(reg, value);
        if (reg_read(reg) == (uint32_t)value) {
            return;
        }
    }
    stop_dma();
    nic_up = false;
}

static void put_be16(uint8_t *p, uint16_t value)
{
    p[0] = value >> 8;
    p[1] = value & 0xff;
}

static uint16_t get_be16(const uint8_t *p)
{
    return (uint16_t)(p[0] << 8) | p[1];
}

static uint16_t ip_checksum(const uint8_t *header, int size)
{
    uint32_t sum = 0;
    for (int i = 0; i < size; i += 2) {
        sum += get_be16(header + i);
    }
    while (sum >> 16) {
        sum = (sum & 0xffff) + (sum >> 16);
    }
    return ~sum & 0xffff;
}

static void power_on(int bus, int dev, int func)
{
    if (!(pci_config_read16(bus, dev, func, 0x06) & 0x10)) {
        return;
    }
    uint8_t cap_ptr = pci_config_read8(bus, dev, func, 0x34) & 0xfc;
    for (int i = 0; i < 48 && cap_ptr != 0; i++) {
        if (pci_config_read8(bus, dev, func, cap_ptr) == 1) {
            if (pci_config_read16(bus, dev, func, cap_ptr + 4) & 0x3) {
                pci_config_write16(bus, dev, func, cap_ptr + 4, 0x8000);
                usleep(10 * MILLISEC);
            }
            return;
        }
        cap_ptr = pci_config_read8(bus, dev, func, cap_ptr + 1) & 0xfc;
    }
}

static bool read_mac_addr(void)
{
    uint32_t ral = reg_read(REG_RAL0);
    uint32_t rah = reg_read(REG_RAH0);
    if (ral == 0 || ral == 0xffffffff || (ral & 1)) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        mac_addr[i] = ral >> (8 * i);
    }
    mac_addr[4] = rah;
    mac_addr[5] = rah >> 8;
    return true;
}

static bool reset_nic(void)
{
    reg_write(REG_IMC, 0xffffffff);
    stop_dma();
    usleep(10 * MILLISEC);

    bool have_mac = read_mac_addr();

    // Reset the MAC only. The PHY has been set up by the firmware, and on the PCH parts
    // resetting it as well drops the link to 10 Mb/s unless it is then reconfigured from
    // the NVM. No register may be read for a while after this.
    write32((volatile uint32_t *)(nic_regs + REG_CTRL), reg_read(REG_CTRL) | CTRL_RST);
    usleep(20 * MILLISEC);
    for (int i = 0; i < 100 && (reg_read(REG_CTRL) & CTRL_RST); i++) {
        usleep(MILLISEC);
    }
    if (reg_read(REG_CTRL) & CTRL_RST) {        // also catches a dead device (all ones)
        return false;
    }

    reg_write(REG_IMC, 0xffffffff);
    (void)reg_read(REG_ICR);

    if (!have_mac && !read_mac_addr()) {
        return false;
    }
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 6; i++) {
        mac_string[2*i+0] = hex[mac_addr[i] >> 4];
        mac_string[2*i+1] = hex[mac_addr[i] & 15];
    }
    reg_write(REG_RAL0, mac_addr[0] | mac_addr[1] << 8 | mac_addr[2] << 16 | (uint32_t)mac_addr[3] << 24);
    reg_write(REG_RAH0, mac_addr[4] | mac_addr[5] << 8 | RAH_AV);

    if (nic_flags & NIC_PCH) {
        reg_write(REG_CTRL_EXT, reg_read(REG_CTRL_EXT) | CTRL_EXT_DRV_LOAD);
        reg_write(REG_WUC, 0);      // leave the wake-on-LAN configuration
    }

    uint32_t ctrl = reg_read(REG_CTRL);
    ctrl &= ~(CTRL_LRST | CTRL_FRCSPD | CTRL_FRCDPX);
    ctrl |= CTRL_SLU | CTRL_ASDE | CTRL_FD;
    reg_write(REG_CTRL, ctrl);
    return true;
}

static void start_dma(void)
{
    memset((void *)dma_virt, 0, DMA_AREA_SIZE);
    for (int i = 0; i < NUM_TX_DESC; i++) {
        tx_desc(i)->word[0] = dma_phys + TX_BUF_OFFSET + i * TX_BUF_SIZE;
        tx_desc(i)->word[3] = DESC_STATUS_DD;   // free
    }
    for (int i = 0; i < NUM_RX_DESC; i++) {
        rx_desc(i)->word[0] = dma_phys + RX_BUF_OFFSET + i * RX_BUF_SIZE;
    }
    tx_next = 0;
    rx_next = 0;

    reg_write(REG_TDBAL, dma_phys + TX_RING_OFFSET);
    reg_write(REG_TDBAH, 0);
    reg_write(REG_TDLEN, NUM_TX_DESC * sizeof(desc_t));
    reg_write(REG_TDH, 0);
    reg_write(REG_TDT, 0);
    // Only change what is necessary: the other bits have device specific reset values. In
    // particular, the 82579 never fetches a descriptor if the rest of TCTL is cleared.
    if (nic_flags & NIC_PCIE) {
        reg_write(REG_TXDCTL, (reg_read(REG_TXDCTL) & ~TXDCTL_THRESH_MASK)
                              | TXDCTL_GRAN | TXDCTL_RESERVED_22 | TXDCTL_WTHRESH_1 | TXDCTL_PTHRESH_31);
    } else {
        reg_write(REG_TIPG, 8 | 8 << 10 | 6 << 20);
    }
    if (nic_flags & NIC_PCH) {
        reg_write(REG_TARC0, reg_read(REG_TARC0) | TARC0_PCH_BITS);
    }
    reg_write(REG_TCTL, (reg_read(REG_TCTL) & ~(TCTL_CT_MASK | TCTL_COLD_MASK))
                        | TCTL_EN | TCTL_PSP | TCTL_CT | TCTL_COLD);

    for (int i = 0; i < ((nic_flags & NIC_PCH) ? 32 : 128); i++) {
        reg_write(REG_MTA + 4 * i, 0);          // no multicasts
    }
    reg_write(REG_RDBAL, dma_phys + RX_RING_OFFSET);
    reg_write(REG_RDBAH, 0);
    reg_write(REG_RDLEN, NUM_RX_DESC * sizeof(desc_t));
    reg_write(REG_RDH, 0);
    reg_write(REG_RDT, 0);
    reg_write(REG_RDTR, 0);

    // Don't let the controller loose unless it has the right rings.
    if (reg_read(REG_RDBAL) != dma_phys + RX_RING_OFFSET || reg_read(REG_RDBAH) != 0
    ||  reg_read(REG_TDBAL) != dma_phys + TX_RING_OFFSET || reg_read(REG_TDBAH) != 0
    ||  reg_read(REG_RDLEN) != NUM_RX_DESC * sizeof(desc_t)
    ||  reg_read(REG_TDLEN) != NUM_TX_DESC * sizeof(desc_t)) {
        stop_dma();
        return;
    }

    nic_up = true;
    reg_write(REG_RCTL, RCTL_EN | RCTL_BAM | RCTL_SECRC);
    write_tail(REG_RDT, NUM_RX_DESC - 1);
}

static int find_nics(nic_t nics[])
{
    int num_nics = 0;
    for (int bus = 0; bus < 256; bus++) {
        for (int dev = 0; dev < 32; dev++) {
            for (int func = 0; func < 8; func++) {
                uint16_t vendor_id = pci_config_read16(bus, dev, func, PCI_VID_REG);
                if (vendor_id == 0xffff) {
                    if (func == 0) break;
                    continue;
                }
                uint16_t device_id = pci_config_read16(bus, dev, func, PCI_DID_REG);
                for (size_t i = 0; vendor_id == PCI_VID_INTEL && i < sizeof(nic_ids) / sizeof(nic_ids[0]); i++) {
                    if (nic_ids[i].device_id == device_id && num_nics < MAX_NICS) {
                        nics[num_nics++] = (nic_t){ bus, dev, func, nic_ids[i].flags };
                    }
                }
                if (func == 0 && !(pci_config_read8(bus, dev, 0, 0x0e) & 0x80)) {
                    break;  // not a multi-function device
                }
            }
        }
    }
    return num_nics;
}

static bool start_nic(const nic_t *nic)
{
    int bus  = nic->bus;
    int dev  = nic->dev;
    int func = nic->func;

    nic_flags = nic->flags;

    power_on(bus, dev, func);

    uint32_t bar = pci_config_read32(bus, dev, func, 0x10);
    if ((bar & 1) || (bar & ~0xfu) == 0) {
        return false;
    }
    uintptr_t base_addr = bar & ~0xfu;
    if ((bar & 0x6) == 0x4) {
        uint32_t bar_high = pci_config_read32(bus, dev, func, 0x14);
#if (ARCH_BITS == 64)
        base_addr |= (uintptr_t)bar_high << 32;
#else
        if (bar_high != 0) return false;
#endif
    }
    nic_regs = map_region(base_addr, 0x20000, false);
    if (nic_regs == 0) {
        return false;
    }

    // Stop the controller before allowing it to access memory.
    uint16_t command = pci_config_read16(bus, dev, func, 0x04);
    pci_config_write16(bus, dev, func, 0x04, (command | 0x0402) & ~0x0004);
    if (!reset_nic()) {
        return false;
    }
    pci_config_write16(bus, dev, func, 0x04, command | 0x0406);

    if (dma_phys == 0) {
        uintptr_t mark = heap_mark(HEAP_TYPE_HM_1);
        dma_phys = heap_alloc(HEAP_TYPE_HM_1, DMA_AREA_SIZE, PAGE_SIZE);
        dma_virt = (dma_phys != 0) ? map_region(dma_phys, DMA_AREA_SIZE, false) : 0;
        if (dma_virt == 0) {
            heap_rewind(HEAP_TYPE_HM_1, mark);
            dma_phys = 0;
            return false;
        }
    }
    start_dma();
    return nic_up;
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

bool net_init(uint16_t port)
{
    udp_port = port;

    nic_t nics[MAX_NICS];
    int num_nics = find_nics(nics);

    // Autonegotiation takes two to three seconds.
    for (int i = 0; i < num_nics; i++) {
        if (!start_nic(&nics[i])) {
            continue;
        }
        for (int j = 0; j < 500 && !net_has_link(); j++) {
            usleep(10 * MILLISEC);
        }
        if (net_has_link() || num_nics == 1) {
            return nic_up;
        }
        stop_dma();
        nic_up = false;
        usleep(10 * MILLISEC);
    }

    // None has link yet. Use the first one that works, in case a cable is plugged in later.
    for (int i = 0; i < num_nics; i++) {
        if (start_nic(&nics[i])) {
            return true;
        }
    }
    return false;
}

bool net_is_up(void)
{
    return nic_up;
}

bool net_has_link(void)
{
    return nic_up && (reg_read(REG_STATUS) & STATUS_LU);
}

const char *net_mac_string(void)
{
    return mac_string;
}

void net_send(const char *payload, size_t length)
{
    if (!nic_up) {
        return;
    }
    if (length > NET_MAX_PAYLOAD) {
        length = NET_MAX_PAYLOAD;
    }

    // The ring only fills up during a burst, or while there is no link.
    desc_t *desc = tx_desc(tx_next);
    for (int i = 0; i < 20 && !(desc->word[3] & DESC_STATUS_DD); i++) {
        if (!net_has_link()) {
            return;
        }
        usleep(50);
    }
    if (!(desc->word[3] & DESC_STATUS_DD)) {
        return;
    }

    uint8_t *frame = (uint8_t *)(dma_virt + TX_BUF_OFFSET + tx_next * TX_BUF_SIZE);
    memset(frame, 0, ALL_HDR_SIZE + ETH_MIN_SIZE);

    memset(frame, 0xff, 6);
    memcpy(frame + 6, mac_addr, 6);
    put_be16(frame + 12, 0x0800);

    uint8_t *ip = frame + ETH_HDR_SIZE;
    ip[0] = 0x45;
    put_be16(ip + 2, IP_HDR_SIZE + UDP_HDR_SIZE + length);
    put_be16(ip + 4, ip_ident++);
    ip[8] = 1;                                  // TTL: stay on this network
    ip[9] = 17;                                 // UDP
    memset(ip + 16, 0xff, 4);                   // from 0.0.0.0 to 255.255.255.255
    put_be16(ip + 10, ip_checksum(ip, IP_HDR_SIZE));

    uint8_t *udp = ip + IP_HDR_SIZE;
    put_be16(udp + 0, udp_port);
    put_be16(udp + 2, udp_port);
    put_be16(udp + 4, UDP_HDR_SIZE + length);   // no checksum
    memcpy(udp + UDP_HDR_SIZE, payload, length);

    uint32_t size = ALL_HDR_SIZE + length;
    if (size < ETH_MIN_SIZE) {
        size = ETH_MIN_SIZE;
    }
    desc->word[3] = 0;
    desc->word[2] = size | TX_CMD_EOP | TX_CMD_IFCS | TX_CMD_RS;

    tx_next = (tx_next + 1) % NUM_TX_DESC;
    write_tail(REG_TDT, tx_next);
}

// Returns the payload size if this is a datagram for us, otherwise -1.
static int check_datagram(const uint8_t *frame, int size)
{
    static const uint8_t broadcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

    if (size < ALL_HDR_SIZE || size > RX_BUF_SIZE || get_be16(frame + 12) != 0x0800) {
        return -1;
    }
    if (memcmp(frame, broadcast, 6) != 0 && memcmp(frame, mac_addr, 6) != 0) {
        return -1;
    }
    const uint8_t *ip = frame + ETH_HDR_SIZE;
    int ip_size = get_be16(ip + 2);
    if (ip[0] != 0x45 || ip[9] != 17                            // no IP options
    ||  (get_be16(ip + 6) & 0x3fff) != 0                        // no fragments
    ||  ip_size < IP_HDR_SIZE + UDP_HDR_SIZE || ip_size > size - ETH_HDR_SIZE
    ||  ip_checksum(ip, IP_HDR_SIZE) != 0) {
        return -1;
    }
    const uint8_t *udp = ip + IP_HDR_SIZE;
    int udp_size = get_be16(udp + 4);
    if (get_be16(udp + 2) != udp_port || udp_size < UDP_HDR_SIZE || udp_size > ip_size - IP_HDR_SIZE) {
        return -1;
    }
    return udp_size - UDP_HDR_SIZE;
}

size_t net_receive(char *buffer, size_t size)
{
    // Look at each descriptor once at most, so a flood can't keep us here.
    for (int i = 0; nic_up && i < NUM_RX_DESC; i++) {
        desc_t *desc = rx_desc(rx_next);
        uint32_t status = desc->word[3];
        if (!(status & DESC_STATUS_DD)) {
            break;
        }
        compiler_barrier();

        size_t length = 0;
        if ((status & RX_STATUS_EOP) && (status & 0xff00) == 0) {
            const uint8_t *frame = (const uint8_t *)(dma_virt + RX_BUF_OFFSET + rx_next * RX_BUF_SIZE);
            int payload_size = check_datagram(frame, desc->word[2] & 0xffff);
            if (payload_size > 0) {
                length = (size_t)payload_size < size - 1 ? (size_t)payload_size : size - 1;
                memcpy(buffer, frame + ALL_HDR_SIZE, length);
                buffer[length] = '\0';
            }
        }

        // Hand the descriptor back. The address is rewritten, as this memory is untested.
        desc->word[0] = dma_phys + RX_BUF_OFFSET + rx_next * RX_BUF_SIZE;
        desc->word[1] = 0;
        desc->word[3] = 0;
        write_tail(REG_RDT, rx_next);
        rx_next = (rx_next + 1) % NUM_RX_DESC;

        if (length > 0) {
            return length;
        }
    }
    return 0;
}

void net_flush(void)
{
    for (int i = 0; i < NUM_TX_DESC; i++) {
        for (int j = 0; j < 100 && nic_up && !(tx_desc(i)->word[3] & DESC_STATUS_DD); j++) {
            usleep(MILLISEC);
        }
    }
}

#else // not x86

bool net_init(uint16_t port)                    { (void)port; return false; }
bool net_is_up(void)                            { return false; }
bool net_has_link(void)                         { return false; }
const char *net_mac_string(void)                { return ""; }
void net_send(const char *payload, size_t length) { (void)payload; (void)length; }
size_t net_receive(char *buffer, size_t size)   { (void)buffer; (void)size; return 0; }
void net_flush(void)                            { }

#endif
