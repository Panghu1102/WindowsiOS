#define _POSIX_C_SOURCE 200809L

#include "ahci.h"
#include "machine.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define AHCI_GHC 0x04u
#define AHCI_PI 0x0cu
#define AHCI_PX_CLB 0x00u
#define AHCI_PX_FB 0x08u
#define AHCI_PX_IS 0x10u
#define AHCI_PX_IE 0x14u
#define AHCI_PX_CMD 0x18u
#define AHCI_PX_SIG 0x24u
#define AHCI_PX_SSTS 0x28u
#define AHCI_PX_SCTL 0x2cu
#define AHCI_PX_CI 0x38u

static int failures;
static uint8_t guest_ram[1u << 20];
static HvMachine machine;
static HvPcie bus;

void hv_gicv3_set_irq(HvGic *g, int intid, int level) {
    (void)g;
    (void)intid;
    (void)level;
}

void hv_gicv3_its_msi(HvGicIts *its, uint32_t device_id, uint32_t event_id) {
    (void)its;
    (void)device_id;
    (void)event_id;
}

void hv_gicv3_pend(HvGic *g, int intid) {
    (void)g;
    (void)intid;
}

int hv_machine_add_mmio(HvMachine *m, uint64_t pa, uint64_t size, void *opaque,
                        uint64_t (*read)(void *, uint64_t, unsigned),
                        void (*write)(void *, uint64_t, uint64_t, unsigned), const char *name) {
    (void)m;
    (void)pa;
    (void)size;
    (void)opaque;
    (void)read;
    (void)write;
    (void)name;
    return 0;
}

int hv_phys_read(HvMachine *m, uint64_t pa, void *buf, unsigned len) {
    (void)m;
    if (pa < 0x100000 || pa - 0x100000 > sizeof guest_ram ||
        len > sizeof guest_ram - (size_t)(pa - 0x100000)) return -1;
    memcpy(buf, guest_ram + (pa - 0x100000), len);
    return 0;
}

int hv_phys_write(HvMachine *m, uint64_t pa, const void *buf, unsigned len) {
    (void)m;
    if (pa < 0x100000 || pa - 0x100000 > sizeof guest_ram ||
        len > sizeof guest_ram - (size_t)(pa - 0x100000)) return -1;
    memcpy(guest_ram + (pa - 0x100000), buf, len);
    return 0;
}

static void check(const char *what, int pass) {
    if (!pass) {
        fprintf(stderr, "FAIL %s\n", what);
        failures++;
    }
}

static void put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put_le64(uint8_t *p, uint64_t v) {
    put_le32(p, (uint32_t)v);
    put_le32(p + 4, (uint32_t)(v >> 32));
}

static void put_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static uint32_t get_le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint32_t get_be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static int make_iso(char *path) {
    strcpy(path, "/tmp/winios-ahci-test-XXXXXX");
    int fd = mkstemp(path);
    if (fd < 0 || ftruncate(fd, 32 * HV_ISO_SECTOR_SIZE) != 0) {
        if (fd >= 0) close(fd);
        return -1;
    }
    uint8_t pvd[HV_ISO_SECTOR_SIZE] = {0};
    pvd[0] = 1;
    memcpy(pvd + 1, "CD001", 5);
    pvd[6] = 1;
    pvd[80] = 32;
    pvd[84] = 0;
    pvd[85] = 0;
    pvd[86] = 0;
    pvd[87] = 32;
    pvd[128] = 0;
    pvd[129] = 8;
    pvd[130] = 8;
    pvd[131] = 0;
    uint8_t data[HV_ISO_SECTOR_SIZE];
    memset(data, 0x5a, sizeof data);
    if (pwrite(fd, pvd, sizeof pvd, 16 * HV_ISO_SECTOR_SIZE) != sizeof pvd ||
        pwrite(fd, data, sizeof data, 7 * HV_ISO_SECTOR_SIZE) != sizeof data) {
        close(fd);
        unlink(path);
        return -1;
    }
    return fd;
}

static uint32_t bar_read(HvAhci *a, uint32_t reg) {
    return (uint32_t)a->pci.bar_read(&a->pci, 5, reg, 4);
}

static void bar_write(HvAhci *a, uint32_t reg, uint32_t value) {
    a->pci.bar_write(&a->pci, 5, reg, value, 4);
}

static void issue_packet(HvAhci *a, const uint8_t *cdb, uint8_t cdb_len,
                         uint64_t data_pa, uint32_t data_len) {
    const uint64_t clb = 0x101000;
    const uint64_t fb = 0x102000;
    const uint64_t table = 0x103000;
    memset(guest_ram + (clb - 0x100000), 0, 0x1000);
    memset(guest_ram + (table - 0x100000), 0, 0x1000);
    uint8_t *header = guest_ram + (clb - 0x100000);
    put_le16(header, (uint16_t)(5 | (1u << 5))); /* CFL=5, ATAPI */
    put_le16(header + 2, data_len ? 1 : 0);
    put_le64(header + 8, table);
    uint8_t *fis = guest_ram + (table - 0x100000);
    fis[0] = 0x27;
    fis[1] = 0x80;
    fis[2] = 0xa0;
    uint8_t *packet = fis + 0x40;
    memcpy(packet, cdb, cdb_len);
    if (data_len) {
        uint8_t *prd = guest_ram + (table - 0x100000) + 0x80;
        put_le64(prd, data_pa);
        put_le32(prd + 12, data_len - 1);
    }
    bar_write(a, 0x100 + AHCI_PX_CLB, (uint32_t)clb);
    bar_write(a, 0x100 + AHCI_PX_FB, (uint32_t)fb);
    bar_write(a, 0x100 + AHCI_PX_CI, 1);
}

static void issue_identify_packet(HvAhci *a, uint64_t data_pa, uint32_t data_len) {
    const uint64_t clb = 0x101000;
    const uint64_t fb = 0x102000;
    const uint64_t table = 0x103000;
    memset(guest_ram + (clb - 0x100000), 0, 0x1000);
    memset(guest_ram + (table - 0x100000), 0, 0x1000);
    uint8_t *header = guest_ram + (clb - 0x100000);
    put_le16(header, 5); /* CFL=5, ATA command (not an ATAPI packet) */
    put_le16(header + 2, 1);
    put_le64(header + 8, table);
    uint8_t *fis = guest_ram + (table - 0x100000);
    fis[0] = 0x27;
    fis[1] = 0x80;
    fis[2] = 0xa1; /* IDENTIFY PACKET DEVICE */
    uint8_t *prd = guest_ram + (table - 0x100000) + 0x80;
    put_le64(prd, data_pa);
    put_le32(prd + 12, data_len - 1);
    bar_write(a, 0x100 + AHCI_PX_CLB, (uint32_t)clb);
    bar_write(a, 0x100 + AHCI_PX_FB, (uint32_t)fb);
    bar_write(a, 0x100 + AHCI_PX_CI, 1);
}

int main(void) {
    char path[64];
    int fd = make_iso(path);
    check("create ISO", fd >= 0);
    if (fd < 0) return 1;
    close(fd);

    HvIso iso = {.fd = -1};
    check("open ISO", hv_iso_open(&iso, path) == 0);
    memset(&machine, 0, sizeof machine);
    memset(&bus, 0, sizeof bus);
    memset(guest_ram, 0, sizeof guest_ram);
    HvAhci *a = hv_ahci_create(&machine, &bus, &iso);
    check("create AHCI CD-ROM", a != NULL && bus.dev[0] == &a->pci);
    if (!a) {
        hv_iso_close(&iso);
        unlink(path);
        return 1;
    }
    check("PCI AHCI class code", a->pci.config[0x0b] == 1 && a->pci.config[0x0a] == 6 &&
          a->pci.config[0x09] == 1);
    check("one active port", bar_read(a, AHCI_PI) == 1);
    check("advertised link generation matches port", ((bar_read(a, 0) >> 20) & 0xf) == 2);
    check("ATAPI signature", bar_read(a, 0x100 + AHCI_PX_SIG) == 0xeb140101u);
    check("optical link online", bar_read(a, 0x100 + AHCI_PX_SSTS) == 0x123u);

    a->pci.config[4] = 0x06; /* PCI memory + bus mastering */
    bar_write(a, AHCI_GHC, 0x80000002u);
    bar_write(a, 0x100 + AHCI_PX_IE, 0xffffffffu);
    uint8_t cdb[16] = {0x12, 0, 0, 0, 36};
    issue_packet(a, cdb, 12, 0x105000, 2048);
    check("stopped port rejects command", (bar_read(a, 0x100 + AHCI_PX_IS) & (1u << 30)) != 0);
    bar_write(a, 0x100 + AHCI_PX_IS, 0xffffffffu);
    bar_write(a, 0x100 + AHCI_PX_CMD, (1u << 0) | (1u << 4));
    issue_identify_packet(a, 0x105000, 512);
    uint8_t *inquiry = guest_ram + (0x105000 - 0x100000);
    check("identify packet reports removable CD-ROM and 12-byte packets",
          inquiry[0] == 0x80 && inquiry[1] == 0x85);
    check("identify packet reports model string",
          inquiry[54] == 'I' && inquiry[55] == 'W' &&
          inquiry[56] == 'I' && inquiry[57] == 'N');
    check("identify packet reports 512 bytes transferred",
          get_le32(guest_ram + (0x101004 - 0x100000)) == 512);

    issue_packet(a, cdb, 12, 0x105000, 2048);
    check("inquiry identifies CD-ROM", inquiry[0] == 5 && (inquiry[1] & 0x80) &&
          !memcmp(inquiry + 8, "WINIOS", 6));
    check("command slot completed", bar_read(a, 0x100 + AHCI_PX_CI) == 0);
    check("interrupt status set", (bar_read(a, 0x100 + AHCI_PX_IS) & 1) != 0);
    check("PRDBC reports response length", get_le32(guest_ram + (0x101004 - 0x100000)) == 36);

    memset(inquiry, 0, 2048);
    memset(cdb, 0, sizeof cdb);
    cdb[0] = 0x28; /* READ(10), LBA 7, one sector */
    cdb[5] = 7;
    put_be16(cdb + 7, 1);
    issue_packet(a, cdb, 12, 0x105000, 2048);
    check("read command returns ISO sector", inquiry[0] == 0x5a && inquiry[2047] == 0x5a);

    memset(cdb, 0, sizeof cdb);
    cdb[0] = 0x25; /* READ CAPACITY(10) */
    issue_packet(a, cdb, 12, 0x105000, 2048);
    check("capacity reports last LBA", get_be32(inquiry) == 31);
    check("capacity reports 2048-byte sectors", get_be32(inquiry + 4) == 2048);

    memset(cdb, 0, sizeof cdb);
    cdb[0] = 0x28; /* Request two blocks with room for one complete block plus a tail */
    cdb[5] = 7;
    cdb[8] = 2;
    bar_write(a, 0x100 + AHCI_PX_IS, 0xffffffffu);
    issue_packet(a, cdb, 12, 0x105000, 3072);
    check("short PRDT transfers whole optical sectors only",
          get_le32(guest_ram + (0x101004 - 0x100000)) == 2048 && inquiry[0] == 0x5a);

    memset(cdb, 0, sizeof cdb);
    cdb[0] = 0x43; /* READ TOC in MSF format */
    cdb[1] = 0x02;
    cdb[7] = 0;
    cdb[8] = 12;
    bar_write(a, 0x100 + AHCI_PX_IS, 0xffffffffu);
    issue_packet(a, cdb, 12, 0x105000, 2048);
    check("TOC reports track 1 in MSF", inquiry[6] == 1 && inquiry[9] == 0 &&
          inquiry[10] == 2 && inquiry[11] == 0);

    memset(cdb, 0, sizeof cdb);
    cdb[0] = 0x28;
    cdb[5] = 31;
    cdb[8] = 2;
    bar_write(a, 0x100 + AHCI_PX_IS, 0xffffffffu);
    issue_packet(a, cdb, 12, 0x105000, 4096);
    check("out-of-range read signals check condition",
          (bar_read(a, 0x100 + AHCI_PX_IS) & (1u << 30)) != 0);
    memset(cdb, 0, sizeof cdb);
    cdb[0] = 0x03;
    cdb[4] = 18;
    issue_packet(a, cdb, 12, 0x105000, 2048);
    check("out-of-range sense is illegal LBA", inquiry[2] == 0x05 && inquiry[12] == 0x21);

    memset(cdb, 0, sizeof cdb);
    cdb[0] = 0x2a; /* WRITE(10) is rejected */
    bar_write(a, 0x100 + AHCI_PX_IS, 0xffffffffu);
    issue_packet(a, cdb, 12, 0x105000, 2048);
    check("write command sets task-file error", (bar_read(a, 0x100 + AHCI_PX_IS) & (1u << 30)) != 0);
    memset(cdb, 0, sizeof cdb);
    cdb[0] = 0x03; /* REQUEST SENSE reports DATA PROTECT */
    cdb[4] = 18;
    issue_packet(a, cdb, 12, 0x105000, 2048);
    check("sense reports read-only media", inquiry[2] == 0x07 && inquiry[12] == 0x27);

    bar_write(a, 0x100 + AHCI_PX_SCTL, 1);
    check("COMRESET drops the optical link", bar_read(a, 0x100 + AHCI_PX_SSTS) == 1);
    bar_write(a, 0x100 + AHCI_PX_SCTL, 0);
    check("link reset rediscovers the ATAPI device",
          bar_read(a, 0x100 + AHCI_PX_SIG) == 0xeb140101u);

    hv_ahci_destroy(a);
    check("device removed from PCIe bus", bus.dev[0] == NULL);
    hv_iso_close(&iso);
    unlink(path);
    printf("AHCI/ATAPI tests: %s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
