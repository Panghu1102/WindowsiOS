#define _POSIX_C_SOURCE 200809L

#include "iso.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;

static void check(const char *name, int pass) {
    if (!pass) {
        fprintf(stderr, "FAIL %s\n", name);
        failures++;
    }
}

static void put_both32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
    p[4] = (uint8_t)(value >> 24);
    p[5] = (uint8_t)(value >> 16);
    p[6] = (uint8_t)(value >> 8);
    p[7] = (uint8_t)value;
}

static void put_both16(uint8_t *p, uint16_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static int make_iso(char *path, uint32_t sectors) {
    strcpy(path, "/tmp/winios-iso-test-XXXXXX");
    int fd = mkstemp(path);
    if (fd < 0 || ftruncate(fd, (off_t)sectors * HV_ISO_SECTOR_SIZE) != 0) {
        if (fd >= 0) close(fd);
        return -1;
    }
    uint8_t pvd[HV_ISO_SECTOR_SIZE] = {0};
    pvd[0] = 1;
    memcpy(pvd + 1, "CD001", 5);
    pvd[6] = 1;
    put_both32(pvd + 80, sectors);
    put_both16(pvd + 128, HV_ISO_SECTOR_SIZE);
    if (pwrite(fd, pvd, sizeof pvd, (off_t)16 * HV_ISO_SECTOR_SIZE) != sizeof pvd) {
        close(fd);
        unlink(path);
        return -1;
    }
    uint8_t sector[HV_ISO_SECTOR_SIZE];
    for (size_t i = 0; i < sizeof sector; i++) sector[i] = (uint8_t)(i * 13u + 7u);
    if (pwrite(fd, sector, sizeof sector, (off_t)(sectors - 1) * HV_ISO_SECTOR_SIZE) != sizeof sector) {
        close(fd);
        unlink(path);
        return -1;
    }
    return fd;
}

int main(void) {
    char path[64];
    int source_fd = make_iso(path, 64);
    check("create synthetic ISO", source_fd >= 0);
    if (source_fd < 0) return 1;
    close(source_fd);

    HvIso iso = {.fd = -1};
    check("open valid ISO", hv_iso_open(&iso, path) == 0);
    check("ISO sector count", iso.sectors == 64);
    check("ISO size", iso.size == 64u * HV_ISO_SECTOR_SIZE);
    check("backend opened read-only", iso.fd >= 0 && (fcntl(iso.fd, F_GETFL) & O_ACCMODE) == O_RDONLY);

    uint8_t sector[HV_ISO_SECTOR_SIZE];
    check("read PVD", hv_iso_read(&iso, 16, 1, sector) == 0 && !memcmp(sector + 1, "CD001", 5));
    check("read final sector", hv_iso_read(&iso, 63, 1, sector) == 0 && sector[0] == 7);
    check("reject sector past end", hv_iso_read(&iso, 64, 1, sector) != 0);
    check("reject crossing boundary", hv_iso_read(&iso, 63, 2, sector) != 0);
    check("zero-length read", hv_iso_read(&iso, 64, 0, sector) == 0);
    hv_iso_close(&iso);
    check("close clears descriptor", iso.fd == -1 && iso.sectors == 0);

    char invalid_path[] = "/tmp/winios-iso-invalid-XXXXXX";
    int invalid_fd = mkstemp(invalid_path);
    if (invalid_fd >= 0) {
        ftruncate(invalid_fd, (off_t)20 * HV_ISO_SECTOR_SIZE);
        close(invalid_fd);
        check("reject image without PVD", hv_iso_open(&iso, invalid_path) != 0 && iso.fd == -1);
        unlink(invalid_path);
    } else {
        check("create invalid image", 0);
    }

    char large_path[64];
    uint32_t large_sectors = (1u << 21) + 32u;
    int large_fd = make_iso(large_path, large_sectors);
    check("create sparse large ISO", large_fd >= 0);
    if (large_fd >= 0) {
        close(large_fd);
        check("open sparse large ISO", hv_iso_open(&iso, large_path) == 0);
        check("large ISO capacity", iso.sectors == large_sectors);
        check("random read near end", hv_iso_read(&iso, large_sectors - 1, 1, sector) == 0 && sector[0] == 7);
        hv_iso_close(&iso);
        unlink(large_path);
    }

    unlink(path);
    printf("ISO tests: %s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
