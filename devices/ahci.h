#ifndef HENGEVM_AHCI_H
#define HENGEVM_AHCI_H

#include <pthread.h>

#include "iso.h"
#include "pcie.h"

typedef struct HvAhciPort {
    uint64_t clb;
    uint64_t fb;
    uint32_t is;
    uint32_t ie;
    uint32_t cmd;
    uint32_t tfd;
    uint32_t sig;
    uint32_t ssts;
    uint32_t sctl;
    uint32_t serr;
    uint32_t sact;
    uint32_t ci;
} HvAhciPort;

typedef struct HvAhci {
    HvPciDev pci;
    HvMachine *m;
    HvIso *iso;
    pthread_mutex_t mu;
    uint32_t ghc;
    uint32_t is;
    uint8_t sense_key;
    uint8_t sense_asc;
    uint8_t sense_ascq;
    HvAhciPort port;
} HvAhci;

HvAhci *hv_ahci_create(HvMachine *m, HvPcie *bus, HvIso *iso);
void hv_ahci_destroy(HvAhci *ahci);

#endif
