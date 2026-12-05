#include "ahci.h"

#include <stdlib.h>
#include <string.h>

#define AHCI_BAR_SIZE 0x1000u
#define AHCI_CAP 0x00u
#define AHCI_GHC 0x04u
#define AHCI_IS 0x08u
#define AHCI_PI 0x0cu
#define AHCI_VS 0x10u
#define AHCI_PORT_BASE 0x100u
#define AHCI_PX_CLB 0x00u
#define AHCI_PX_CLBU 0x04u
#define AHCI_PX_FB 0x08u
#define AHCI_PX_FBU 0x0cu
#define AHCI_PX_IS 0x10u
#define AHCI_PX_IE 0x14u
#define AHCI_PX_CMD 0x18u
#define AHCI_PX_TFD 0x20u
#define AHCI_PX_SIG 0x24u
#define AHCI_PX_SSTS 0x28u
#define AHCI_PX_SCTL 0x2cu
#define AHCI_PX_SERR 0x30u
#define AHCI_PX_SACT 0x34u
#define AHCI_PX_CI 0x38u
#define AHCI_GHC_IE (1u << 1)
#define AHCI_GHC_AE (1u << 31)
#define AHCI_PXIS_DHRS (1u << 0)
#define AHCI_PXIS_TFES (1u << 30)
#define AHCI_PXCMD_ST (1u << 0)
#define AHCI_PXCMD_FRE (1u << 4)
#define AHCI_PXCMD_FR (1u << 14)
#define AHCI_PXCMD_CR (1u << 15)
#define AHCI_MAX_PRDT 256u
#define AHCI_PRDT_OFF 0x80u

typedef struct AhciPrd {
    uint64_t address;
    uint32_t bytes;
} AhciPrd;

static uint16_t le16(const uint8_t *p) {
    return (uint16_t)p[0] | (uint16_t)p[1] << 8;
}

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t le64(const uint8_t *p) {
    return (uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32;
}

static uint16_t be16(const uint8_t *p) {
    return (uint16_t)p[0] << 8 | p[1];
}

static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void put_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void put_be64(uint8_t *p, uint64_t v) {
    put_be32(p, (uint32_t)(v >> 32));
    put_be32(p + 4, (uint32_t)v);
}

static void set_sense(HvAhci *a, uint8_t key, uint8_t asc, uint8_t ascq) {
    a->sense_key = key;
    a->sense_asc = asc;
    a->sense_ascq = ascq;
}

static void set_ata_string(uint8_t *identify, unsigned first_word, unsigned word_count,
                           const char *value) {
    size_t length = strlen(value);
    for (unsigned i = 0; i < word_count * 2; i++) {
        uint8_t c = i < length ? (uint8_t)value[i] : (uint8_t)' ';
        identify[first_word * 2 + (i ^ 1u)] = c;
    }
}

static void update_irq(HvAhci *a) {
    a->is = (a->port.is & a->port.ie) ? 1u : 0u;
    int active = (a->ghc & AHCI_GHC_IE) && a->is;
    hv_pci_set_intx(&a->pci, active);
}

static int prdt_copy_to_guest(HvAhci *a, const AhciPrd *prdt, uint16_t count,
                              uint64_t offset, const void *buffer, uint64_t length) {
    const uint8_t *src = buffer;
    for (uint16_t i = 0; i < count && length; i++) {
        if (offset >= prdt[i].bytes) {
            offset -= prdt[i].bytes;
            continue;
        }
        uint64_t available = prdt[i].bytes - offset;
        uint64_t chunk = length < available ? length : available;
        if (prdt[i].address > UINT64_MAX - offset) return -1;
        if (hv_phys_write(a->m, prdt[i].address + offset, src, (size_t)chunk) != 0) return -1;
        src += chunk;
        length -= chunk;
        offset = 0;
    }
    return length ? -1 : 0;
}

static int identify_packet(HvAhci *a, const AhciPrd *prdt, uint16_t nprd, uint64_t total,
                           uint32_t *transferred) {
    uint8_t identify[512] = {0};
    identify[0] = 0x80; /* ATAPI CD-ROM, removable, 12-byte command packets */
    identify[1] = 0x85;
    identify[98] = 0x00;
    identify[99] = 0x01; /* DMA supported */
    identify[126] = 0x01; /* Multiword DMA mode 0 supported */
    identify[176] = 0x01; /* Ultra DMA mode 0 supported */
    identify[106] = 0x04; /* Word 53: word 88 is valid */
    set_ata_string(identify, 10, 10, "WINIOS00000000000001");
    set_ata_string(identify, 23, 4, "1.0");
    set_ata_string(identify, 27, 20, "WINIOS VIRTUAL CD-ROM");
    if (total < sizeof identify || !nprd ||
        prdt_copy_to_guest(a, prdt, nprd, 0, identify, sizeof identify) != 0) return -1;
    *transferred = sizeof identify;
    return 0;
}

static int prdt_read(HvAhci *a, uint64_t table, uint16_t count, AhciPrd *prdt, uint64_t *total) {
    if (count > AHCI_MAX_PRDT) return -1;
    if (table > UINT64_MAX - AHCI_PRDT_OFF - (uint64_t)count * 16u) return -1;
    *total = 0;
    for (uint16_t i = 0; i < count; i++) {
        uint8_t raw[16];
        if (hv_phys_read(a->m, table + AHCI_PRDT_OFF + (uint64_t)i * 16u, raw, sizeof raw) != 0) return -1;
        prdt[i].address = le64(raw);
        prdt[i].bytes = (le32(raw + 12) & 0x3fffffu) + 1u;
        if (prdt[i].address & 1u) return -1;
        if (*total > UINT64_MAX - prdt[i].bytes) return -1;
        *total += prdt[i].bytes;
    }
    return 0;
}

static int send_response(HvAhci *a, const AhciPrd *prdt, uint16_t nprd, uint64_t total,
                         const uint8_t *response, uint32_t length, uint32_t *transferred) {
    if (length > total || (length && !nprd)) return -1;
    if (length && prdt_copy_to_guest(a, prdt, nprd, 0, response, length) != 0) return -1;
    *transferred = length;
    return 0;
}

static int read_iso_blocks(HvAhci *a, const AhciPrd *prdt, uint16_t nprd, uint64_t total,
                           uint64_t lba, uint32_t blocks, uint32_t *transferred) {
    if (lba > a->iso->sectors || (uint64_t)blocks > a->iso->sectors - lba) {
        set_sense(a, 0x05, 0x21, 0x00); /* Logical block address out of range */
        return -1;
    }
    uint64_t requested = (uint64_t)blocks * HV_ISO_SECTOR_SIZE;
    uint32_t transfer_blocks = blocks;
    if (requested > total) transfer_blocks = (uint32_t)(total / HV_ISO_SECTOR_SIZE);
    uint64_t bytes = (uint64_t)transfer_blocks * HV_ISO_SECTOR_SIZE;
    uint8_t sector[HV_ISO_SECTOR_SIZE];
    for (uint32_t i = 0; i < transfer_blocks; i++) {
        if (hv_iso_read(a->iso, lba + i, 1, sector) != 0 ||
            prdt_copy_to_guest(a, prdt, nprd, (uint64_t)i * HV_ISO_SECTOR_SIZE,
                               sector, sizeof sector) != 0) {
            set_sense(a, 0x03, 0x11, 0x00); /* Medium error: unrecovered read */
            return -1;
        }
    }
    *transferred = (uint32_t)bytes;
    return 0;
}

static int atapi_command(HvAhci *a, const uint8_t *cdb, const AhciPrd *prdt, uint16_t nprd,
                         uint64_t total, uint32_t *transferred) {
    uint8_t response[64] = {0};
    uint32_t length = 0;
    uint32_t allocation = UINT32_MAX;
    uint8_t opcode = cdb[0];
    *transferred = 0;

    switch (opcode) {
    case 0x00: /* TEST UNIT READY */
        return 0;
    case 0x03: /* REQUEST SENSE(6) */
        response[0] = 0x70;
        response[2] = a->sense_key;
        response[7] = 10;
        response[12] = a->sense_asc;
        response[13] = a->sense_ascq;
        length = 18;
        allocation = cdb[4];
        set_sense(a, 0, 0, 0);
        break;
    case 0x12: /* INQUIRY */
        response[0] = 0x05; /* CD/DVD device */
        response[1] = 0x80; /* Removable medium */
        response[2] = 0x05;
        response[3] = 0x02;
        response[4] = 31;
        memcpy(response + 8, "WINIOS  ", 8);
        memcpy(response + 16, "VIRTUAL CD-ROM  ", 16);
        memcpy(response + 32, "1.0 ", 4);
        length = 36;
        allocation = cdb[4];
        break;
    case 0x1b: /* START STOP UNIT: media stays mounted and cannot be ejected */
    case 0x1e: /* PREVENT/ALLOW MEDIUM REMOVAL */
        return 0;
    case 0x23: /* READ FORMAT CAPACITIES */
        put_be32(response, 8);
        put_be32(response + 4, (uint32_t)(a->iso->sectors > UINT32_MAX ? UINT32_MAX : a->iso->sectors));
        response[8] = 0x02; /* Formatted media */
        response[9] = 0;
        response[10] = 0x08;
        response[11] = 0x00;
        length = 12;
        allocation = be16(cdb + 7);
        break;
    case 0x25: /* READ CAPACITY(10) */
        put_be32(response, a->iso->sectors - 1 > UINT32_MAX ? UINT32_MAX : (uint32_t)(a->iso->sectors - 1));
        put_be32(response + 4, HV_ISO_SECTOR_SIZE);
        length = 8;
        break;
    case 0x28: /* READ(10) */
    case 0xa8: /* READ(12) */
    case 0x88: { /* READ(16) */
        uint64_t lba;
        uint32_t blocks;
        if (opcode == 0x28) {
            lba = be32(cdb + 2);
            blocks = be16(cdb + 7);
        } else if (opcode == 0xa8) {
            lba = be32(cdb + 2);
            blocks = be32(cdb + 6);
        } else {
            lba = ((uint64_t)be32(cdb + 2) << 32) | be32(cdb + 6);
            blocks = be32(cdb + 10);
        }
        return read_iso_blocks(a, prdt, nprd, total, lba, blocks, transferred);
    }
    case 0x43: /* READ TOC */
        if ((cdb[2] & 0x0f) > 1) goto illegal_command;
        put_be16(response, 10);
        response[2] = 1;
        response[3] = 1;
        response[5] = 0x14; /* ADR=1, data track */
        response[6] = 1;
        if (cdb[1] & 0x02) { /* MSF address for track 1 at LBA 0 */
            response[9] = 0;
            response[10] = 2;
            response[11] = 0;
        }
        length = 12;
        allocation = be16(cdb + 7);
        break;
    case 0x5a: /* MODE SENSE(10) */
        response[1] = 6;
        response[3] = 0x80; /* Read-only medium */
        length = 8;
        allocation = be16(cdb + 7);
        break;
    case 0x9e: /* SERVICE ACTION IN(16), READ CAPACITY(16) */
        if ((cdb[1] & 0x1f) != 0x10) goto illegal_command;
        put_be64(response, a->iso->sectors - 1);
        put_be32(response + 8, HV_ISO_SECTOR_SIZE);
        length = 32;
        allocation = be32(cdb + 10);
        break;
    case 0x08: { /* READ(6) */
        uint64_t lba = ((uint64_t)(cdb[1] & 0x1f) << 16) | be16(cdb + 2);
        uint32_t blocks = cdb[4] ? cdb[4] : 256;
        return read_iso_blocks(a, prdt, nprd, total, lba, blocks, transferred);
    }
    case 0x1a: /* MODE SENSE(6) */
        response[0] = 3;
        response[2] = 0x80;
        length = 4;
        allocation = cdb[4];
        break;
    case 0x2a: /* WRITE(10) */
    case 0xaa: /* WRITE(12) */
    case 0x8a: /* WRITE(16) */
        set_sense(a, 0x07, 0x27, 0x00); /* Data protect: write protected */
        return -1;
    default:
        goto illegal_command;
    }

    if (allocation < length) length = allocation;
    return send_response(a, prdt, nprd, total, response, length, transferred);

illegal_command:
    set_sense(a, 0x05, 0x20, 0x00); /* Illegal request: invalid command */
    return -1;
}

static void write_d2h_fis(HvAhci *a, int error) {
    if (!a->port.fb) return;
    uint8_t fis[20] = {0};
    fis[0] = 0x34; /* Register Device-to-Host FIS */
    fis[1] = 0x40; /* Interrupt */
    fis[2] = error ? 0x51 : 0x50;
    fis[3] = error ? 0x04 : 0;
    hv_phys_write(a->m, a->port.fb + 0x40, fis, sizeof fis);
}

static void complete_command(HvAhci *a, uint32_t bit, uint64_t header_pa,
                             uint32_t transferred, int error) {
    uint8_t count[4] = {
        (uint8_t)transferred, (uint8_t)(transferred >> 8),
        (uint8_t)(transferred >> 16), (uint8_t)(transferred >> 24)
    };
    hv_phys_write(a->m, header_pa + 4, count, sizeof count);
    a->port.ci &= ~bit;
    a->port.tfd = error ? 0x51u : 0x50u;
    a->port.is |= error ? AHCI_PXIS_TFES : AHCI_PXIS_DHRS;
    write_d2h_fis(a, error);
    update_irq(a);
}

static void process_command(HvAhci *a, uint32_t bit) {
    HvAhciPort *p = &a->port;
    uint32_t slot = 0;
    while (slot < 32 && !(bit & (1u << slot))) slot++;
    if (slot == 32) return;
    if (p->clb > UINT64_MAX - ((uint64_t)slot + 1u) * 32u) {
        p->ci &= ~bit;
        p->tfd = 0x51;
        p->is |= AHCI_PXIS_TFES;
        update_irq(a);
        return;
    }
    uint64_t header_pa = p->clb + (uint64_t)slot * 32u;
    uint8_t header[32];
    uint32_t transferred = 0;
    if (!(a->ghc & AHCI_GHC_AE) ||
        (p->cmd & (AHCI_PXCMD_ST | AHCI_PXCMD_FRE)) != (AHCI_PXCMD_ST | AHCI_PXCMD_FRE) ||
        !(le16(a->pci.config + 4) & 0x0004u) ||
        hv_phys_read(a->m, header_pa, header, sizeof header) != 0) {
        complete_command(a, bit, header_pa, 0, 1);
        return;
    }

    uint16_t flags = le16(header);
    uint16_t nprd = le16(header + 2);
    uint64_t table = le64(header + 8);
    uint8_t fis[64];
    int atapi = (flags & (1u << 5)) != 0;
    if ((flags & 0x1fu) != 5 || (flags & (1u << 6)) != 0 ||
        nprd > AHCI_MAX_PRDT || table == 0 || (table & 0x7fu) != 0 ||
        table > UINT64_MAX - 0x80u - (uint64_t)nprd * 16u ||
        hv_phys_read(a->m, table, fis, sizeof fis) != 0) {
        complete_command(a, bit, header_pa, 0, 1);
        return;
    }
    if (fis[0] != 0x27 || !(fis[1] & 0x80)) {
        complete_command(a, bit, header_pa, 0, 1);
        return;
    }
    AhciPrd prdt[AHCI_MAX_PRDT];
    uint64_t total = 0;
    if (prdt_read(a, table, nprd, prdt, &total) != 0) {
        complete_command(a, bit, header_pa, 0, 1);
        return;
    }
    int command_result;
    if (atapi && fis[2] == 0xa0) {
        uint8_t packet[16] = {0};
        if (hv_phys_read(a->m, table + 0x40, packet, sizeof packet) != 0) {
            complete_command(a, bit, header_pa, 0, 1);
            return;
        }
        command_result = atapi_command(a, packet, prdt, nprd, total, &transferred);
    } else if (!atapi && fis[2] == 0xa1) {
        command_result = identify_packet(a, prdt, nprd, total, &transferred);
    } else {
        command_result = -1;
    }
    if (command_result != 0) {
        complete_command(a, bit, header_pa, transferred, 1);
        return;
    }
    complete_command(a, bit, header_pa, transferred, 0);
}

static void reset_hba(HvAhci *a) {
    uint32_t ae = a->ghc & AHCI_GHC_AE;
    a->ghc = ae;
    a->is = 0;
    memset(&a->port, 0, sizeof a->port);
    a->port.tfd = 0x50;
    a->port.sig = 0xeb140101u; /* ATAPI device signature */
    a->port.ssts = 0x123u;     /* Device present, Gen2, active */
    set_sense(a, 0, 0, 0);
    update_irq(a);
}

static uint32_t port_read(HvAhciPort *p, uint32_t reg) {
    switch (reg) {
    case AHCI_PX_CLB: return (uint32_t)p->clb;
    case AHCI_PX_CLBU: return (uint32_t)(p->clb >> 32);
    case AHCI_PX_FB: return (uint32_t)p->fb;
    case AHCI_PX_FBU: return (uint32_t)(p->fb >> 32);
    case AHCI_PX_IS: return p->is;
    case AHCI_PX_IE: return p->ie;
    case AHCI_PX_CMD: return p->cmd;
    case AHCI_PX_TFD: return p->tfd;
    case AHCI_PX_SIG: return p->sig;
    case AHCI_PX_SSTS: return p->ssts;
    case AHCI_PX_SCTL: return p->sctl;
    case AHCI_PX_SERR: return p->serr;
    case AHCI_PX_SACT: return p->sact;
    case AHCI_PX_CI: return p->ci;
    default: return 0;
    }
}

static uint64_t ahci_bar_read(HvPciDev *pci, int bar, uint64_t off, unsigned size) {
    HvAhci *a = pci->opaque;
    if (bar != 5 || size != 4 || off > AHCI_BAR_SIZE - 4 || (off & 3)) return 0;
    pthread_mutex_lock(&a->mu);
    uint32_t value = 0;
    if (off == AHCI_CAP) value = 0x80200000u; /* Gen2, 64-bit DMA, one command slot, one port */
    else if (off == AHCI_GHC) value = a->ghc;
    else if (off == AHCI_IS) value = a->is;
    else if (off == AHCI_PI) value = 1;
    else if (off == AHCI_VS) value = 0x00010300u;
    else if (off >= AHCI_PORT_BASE && off < AHCI_PORT_BASE + 0x80u)
        value = port_read(&a->port, (uint32_t)(off - AHCI_PORT_BASE));
    pthread_mutex_unlock(&a->mu);
    return value;
}

static void ahci_bar_write(HvPciDev *pci, int bar, uint64_t off, uint64_t value, unsigned size) {
    HvAhci *a = pci->opaque;
    if (bar != 5 || size != 4 || off > AHCI_BAR_SIZE - 4 || (off & 3)) return;
    uint32_t v = (uint32_t)value;
    pthread_mutex_lock(&a->mu);
    if (off == AHCI_GHC) {
        if (v & 1u) reset_hba(a);
        a->ghc = (v & (AHCI_GHC_IE | AHCI_GHC_AE));
    } else if (off == AHCI_IS) {
        a->is &= ~v;
    } else if (off >= AHCI_PORT_BASE && off < AHCI_PORT_BASE + 0x80u) {
        uint32_t reg = (uint32_t)(off - AHCI_PORT_BASE);
        HvAhciPort *p = &a->port;
        switch (reg) {
        case AHCI_PX_CLB: p->clb = (p->clb & 0xffffffff00000000ull) | (v & ~0x3ffu); break;
        case AHCI_PX_CLBU: p->clb = (p->clb & 0xffffffffull) | (uint64_t)v << 32; break;
        case AHCI_PX_FB: p->fb = (p->fb & 0xffffffff00000000ull) | (v & ~0xffu); break;
        case AHCI_PX_FBU: p->fb = (p->fb & 0xffffffffull) | (uint64_t)v << 32; break;
        case AHCI_PX_IS: p->is &= ~v; break;
        case AHCI_PX_IE: p->ie = v; break;
        case AHCI_PX_CMD:
            p->cmd = (p->cmd & ~(AHCI_PXCMD_ST | AHCI_PXCMD_FRE)) |
                     (v & (AHCI_PXCMD_ST | AHCI_PXCMD_FRE));
            if (p->cmd & AHCI_PXCMD_ST) p->cmd |= AHCI_PXCMD_CR;
            else p->cmd &= ~AHCI_PXCMD_CR;
            if (p->cmd & AHCI_PXCMD_FRE) p->cmd |= AHCI_PXCMD_FR;
            else p->cmd &= ~AHCI_PXCMD_FR;
            break;
        case AHCI_PX_SCTL:
            p->sctl = v;
            if ((v & 0x0fu) == 1) {
                p->ssts = 1u;
                p->sig = 0;
            } else if ((v & 0x0fu) == 0) {
                p->ssts = 0x123u;
                p->sig = 0xeb140101u;
                p->tfd = 0x50;
            }
            break;
        case AHCI_PX_SERR: p->serr &= ~v; break;
        case AHCI_PX_SACT: p->sact = v; break;
        case AHCI_PX_CI:
            p->ci |= v;
            while (v) {
                uint32_t bit = v & (0u - v);
                v &= ~bit;
                process_command(a, bit);
            }
            break;
        default: break;
        }
    }
    update_irq(a);
    pthread_mutex_unlock(&a->mu);
}

HvAhci *hv_ahci_create(HvMachine *m, HvPcie *bus, HvIso *iso) {
    if (!m || !bus || !iso || iso->fd < 0 || iso->sectors == 0) return NULL;
    HvAhci *a = calloc(1, sizeof *a);
    if (!a) return NULL;
    a->m = m;
    a->iso = iso;
    if (pthread_mutex_init(&a->mu, NULL) != 0) {
        free(a);
        return NULL;
    }
    a->port.tfd = 0x50;
    a->port.sig = 0xeb140101u;
    a->port.ssts = 0x123u;
    hv_pci_init(&a->pci, 0x8086, 0x2922, 0x01060100u, 0x8086, 0x2922);
    hv_pci_add_bar(&a->pci, 5, AHCI_BAR_SIZE, 0);
    hv_pci_add_pcie_cap(&a->pci, 0x40);
    hv_pci_add_pm_cap(&a->pci, 0x80);
    a->pci.opaque = a;
    a->pci.bar_read = ahci_bar_read;
    a->pci.bar_write = ahci_bar_write;
    if (hv_pcie_attach(bus, &a->pci) < 0) {
        pthread_mutex_destroy(&a->mu);
        free(a);
        return NULL;
    }
    return a;
}

void hv_ahci_destroy(HvAhci *a) {
    if (!a) return;
    if (a->pci.bus && a->pci.slot >= 0 && a->pci.slot < HV_PCI_SLOTS)
        a->pci.bus->dev[a->pci.slot] = NULL;
    pthread_mutex_destroy(&a->mu);
    free(a);
}
