#define _POSIX_C_SOURCE 200809L

#include "iso.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static uint16_t get_le16(const uint8_t *p) {
    return (uint16_t)p[0] | (uint16_t)p[1] << 8;
}

static uint16_t get_be16(const uint8_t *p) {
    return (uint16_t)p[0] << 8 | p[1];
}

static uint32_t get_le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint32_t get_be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static int read_exact(int fd, void *buffer, size_t length, uint64_t offset) {
    uint8_t *p = buffer;
    while (length) {
        ssize_t n = pread(fd, p, length, (off_t)offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        p += n;
        offset += (uint64_t)n;
        length -= (size_t)n;
    }
    return 0;
}

int hv_iso_open(HvIso *iso, const char *path) {
    if (!iso || !path || !*path) return -1;
    iso->fd = -1;
    iso->size = 0;
    iso->sectors = 0;

    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;

    struct stat st;
    uint8_t descriptor[HV_ISO_SECTOR_SIZE];
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < (off_t)(17u * HV_ISO_SECTOR_SIZE)) {
        close(fd);
        return -1;
    }

    uint64_t file_sectors = (uint64_t)st.st_size / HV_ISO_SECTOR_SIZE;
    uint64_t pvd_sector_count = 0;
    int found_pvd = 0;
    for (uint64_t lba = 16; lba < file_sectors && lba < 272; lba++) {
        if (read_exact(fd, descriptor, sizeof descriptor, lba * HV_ISO_SECTOR_SIZE) != 0) break;
        if (memcmp(descriptor + 1, "CD001", 5) != 0 || descriptor[6] != 1) break;
        if (descriptor[0] == 1) {
            uint32_t blocks_le = get_le32(descriptor + 80);
            uint32_t blocks_be = get_be32(descriptor + 84);
            if (blocks_le != blocks_be ||
                get_le16(descriptor + 128) != HV_ISO_SECTOR_SIZE ||
                get_be16(descriptor + 130) != HV_ISO_SECTOR_SIZE ||
                blocks_le <= lba || blocks_le > file_sectors) {
                close(fd);
                return -1;
            }
            pvd_sector_count = blocks_le;
            found_pvd = 1;
            break;
        }
        if (descriptor[0] == 255) break;
    }
    if (!found_pvd) {
        close(fd);
        return -1;
    }

    iso->fd = fd;
    iso->size = pvd_sector_count * HV_ISO_SECTOR_SIZE;
    iso->sectors = pvd_sector_count;
    return 0;
}

void hv_iso_close(HvIso *iso) {
    if (!iso) return;
    if (iso->fd >= 0) close(iso->fd);
    iso->fd = -1;
    iso->size = 0;
    iso->sectors = 0;
}

int hv_iso_read(HvIso *iso, uint64_t lba, uint32_t sectors, void *buffer) {
    if (!iso || iso->fd < 0 || (!buffer && sectors) ||
        lba > iso->sectors || (uint64_t)sectors > iso->sectors - lba) return -1;
    if (!sectors) return 0;
    uint64_t offset = lba * HV_ISO_SECTOR_SIZE;
    size_t length = (size_t)sectors * HV_ISO_SECTOR_SIZE;
    return read_exact(iso->fd, buffer, length, offset);
}
