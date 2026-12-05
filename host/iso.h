#ifndef HENGEVM_ISO_H
#define HENGEVM_ISO_H

#include <stdint.h>

#define HV_ISO_SECTOR_SIZE 2048u

typedef struct HvIso {
    int fd;
    uint64_t size;
    uint64_t sectors;
} HvIso;

/* Opens a regular ISO-9660 image read-only and validates its primary volume descriptor. */
int hv_iso_open(HvIso *iso, const char *path);
void hv_iso_close(HvIso *iso);
/* Reads whole 2048-byte sectors. Returns -1 for invalid ranges or I/O errors. */
int hv_iso_read(HvIso *iso, uint64_t lba, uint32_t sectors, void *buffer);

#endif
